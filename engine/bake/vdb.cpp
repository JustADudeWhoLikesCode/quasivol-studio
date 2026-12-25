// Writes OpenVDB files without the OpenVDB library: header, grids, tree and compressed voxels.
#include "vdb.h"

#include "../platform/posix.h"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <utility>

#include "builder.h"
#include "common.h"
#include "params.h"

namespace mb {

// ---------------------------------------------------------------------------
// Half floats (IEEE 754 binary16, round-to-nearest-even like Imath::half).

uint16_t floatToHalf(float f) {
#if defined(__FLT16_MANT_DIG__) && defined(__APPLE__)  // GCC 12 on x86 lacks _Float16 in C++
  const _Float16 h = static_cast<_Float16>(f);
  uint16_t u;
  std::memcpy(&u, &h, 2);
  return u;
#else
  uint32_t x;
  std::memcpy(&x, &f, 4);
  const uint32_t sign = (x >> 16) & 0x8000u;
  const uint32_t fexp = (x >> 23) & 0xffu;
  uint32_t mant = x & 0x7fffffu;
  if (fexp == 0xff) return uint16_t(sign | 0x7c00u | (mant ? 0x200u : 0u));
  const int32_t e = int32_t(fexp) - 127 + 15;
  if (e >= 31) return uint16_t(sign | 0x7c00u);
  if (e <= 0) {
    if (e < -10) return uint16_t(sign);
    mant |= 0x800000u;
    const uint32_t shift = uint32_t(14 - e);
    uint32_t hm = mant >> shift;
    const uint32_t rem = mant & ((1u << shift) - 1u), mid = 1u << (shift - 1u);
    if (rem > mid || (rem == mid && (hm & 1u))) ++hm;
    return uint16_t(sign | hm);
  }
  uint32_t hv = (uint32_t(e) << 10) | (mant >> 13);
  const uint32_t rem = mant & 0x1fffu;
  if (rem > 0x1000u || (rem == 0x1000u && (hv & 1u))) ++hv;
  return uint16_t(sign | hv);
#endif
}

float halfToFloat(uint16_t h) {
#if defined(__FLT16_MANT_DIG__) && defined(__APPLE__)  // GCC 12 on x86 lacks _Float16 in C++
  _Float16 v;
  std::memcpy(&v, &h, 2);
  return float(v);
#else
  const uint32_t sign = uint32_t(h & 0x8000u) << 16;
  uint32_t e = (h >> 10) & 0x1fu, m = h & 0x3ffu;
  uint32_t out;
  if (e == 0) {
    if (m == 0) {
      out = sign;
    } else {
      e = 127 - 15 + 1;
      while (!(m & 0x400u)) {
        m <<= 1;
        --e;
      }
      out = sign | (e << 23) | ((m & 0x3ffu) << 13);
    }
  } else if (e == 31) {
    out = sign | 0x7f800000u | (m << 13);
  } else {
    out = sign | ((e - 15 + 127) << 23) | (m << 13);
  }
  float f;
  std::memcpy(&f, &out, 4);
  return f;
#endif
}

// ---------------------------------------------------------------------------
// zlib chunks

ZipCompressor::ZipCompressor(int level) { ok_ = deflateInit(&zs_, level) == Z_OK; }

ZipCompressor::~ZipCompressor() {
  if (ok_) deflateEnd(&zs_);
}

void ZipCompressor::appendChunk(const uint8_t* data, size_t n, std::vector<uint8_t>& out) {
  size_t produced = SIZE_MAX;
  if (ok_ && n > 0) {
    deflateReset(&zs_);
    const uLong bound = deflateBound(&zs_, uLong(n));
    if (tmp_.size() < bound) tmp_.resize(bound);
    zs_.next_in = const_cast<Bytef*>(data);
    zs_.avail_in = uInt(n);
    zs_.next_out = tmp_.data();
    zs_.avail_out = uInt(tmp_.size());
    if (deflate(&zs_, Z_FINISH) == Z_STREAM_END) produced = size_t(zs_.total_out);
  }
  int64_t header;
  const uint8_t* payload;
  size_t len;
  if (produced < n) {  // same rule as openvdb::io::zipToStream
    header = int64_t(produced);
    payload = tmp_.data();
    len = produced;
  } else {
    header = -int64_t(n);
    payload = data;
    len = n;
  }
  const uint8_t* hp = reinterpret_cast<const uint8_t*>(&header);
  out.insert(out.end(), hp, hp + 8);
  if (len) out.insert(out.end(), payload, payload + len);
}

void encodeValues(const float* values, uint32_t count, bool half, ZipCompressor* zip, std::vector<uint8_t>& out,
                  std::vector<uint16_t>& scratch) {
  if (half) {
    if (count == 0) return;  // HalfWriter writes nothing for an empty array
    scratch.resize(count);
    for (uint32_t i = 0; i < count; ++i) scratch[i] = floatToHalf(values[i]);
    const uint8_t* p = reinterpret_cast<const uint8_t*>(scratch.data());
    if (zip) zip->appendChunk(p, size_t(count) * 2, out);
    else out.insert(out.end(), p, p + size_t(count) * 2);
  } else {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(values);
    if (zip) zip->appendChunk(p, size_t(count) * 4, out);  // an empty array still gets a header
    else if (count) out.insert(out.end(), p, p + size_t(count) * 4);
  }
}

uint64_t openvdbMemoryBytes(uint64_t leaves, uint64_t nodes4, uint64_t nodes5) {
  const uint64_t leafBytes = 96 + 512 * 4;
  const uint64_t node4Bytes = 4096 * 8 + 2 * 512 + 64;
  const uint64_t node5Bytes = 32768 * 8 + 2 * 4096 + 64;
  return 1024 + leaves * leafBytes + nodes4 * node4Bytes + nodes5 * (node5Bytes + 64);
}

namespace {

// Where the finished bytes go: a file, or memory.
struct Target {
  FILE* file = nullptr;
  std::vector<uint8_t> memory;
  bool write(const void* p, size_t n) {
    if (file) return std::fwrite(p, 1, n, file) == n;
    memory.insert(memory.end(), static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n);
    return true;
  }
  // Replaces bytes that were written before.
  bool patch(uint64_t at, const void* p, size_t n) {
    if (file) return px::seekFile(file, int64_t(at), SEEK_SET) == 0 && std::fwrite(p, 1, n, file) == n && px::seekFile(file, 0, SEEK_END) == 0;
    std::memcpy(memory.data() + at, p, n);
    return true;
  }
};

struct ByteWriter {
  std::vector<uint8_t> b;
  // Optional streaming: drain() moves the bytes gathered so far to `sink`
  // once they pass a threshold, so large sections never sit in RAM whole.
  Target* sink = nullptr;
  uint64_t drained = 0;
  bool failed = false;
  uint64_t size() const { return drained + b.size(); }
  void drain(size_t threshold = size_t(1) << 20) {
    if (!sink || b.size() < threshold) return;
    if (!failed && !sink->write(b.data(), b.size())) failed = true;
    drained += b.size();
    b.clear();
  }
  template <class T>
  void put(T v) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(&v);
    b.insert(b.end(), p, p + sizeof(T));
  }
  void bytes(const void* p, size_t n) {
    const uint8_t* q = static_cast<const uint8_t*>(p);
    b.insert(b.end(), q, q + n);
  }
  void zeros(size_t n) { b.insert(b.end(), n, 0); }
  void str(const std::string& s) {
    put<uint32_t>(uint32_t(s.size()));
    bytes(s.data(), s.size());
  }
};

// Typed metadata, written as: name, type name, byte count, value.
struct MetaValue {
  std::string type;
  std::vector<uint8_t> bytes;
};
using MetaMap = std::map<std::string, MetaValue>;

template <class T>
MetaValue metaPod(const char* type, const T& v) {
  MetaValue m;
  m.type = type;
  const uint8_t* p = reinterpret_cast<const uint8_t*>(&v);
  m.bytes.assign(p, p + sizeof(T));
  return m;
}
MetaValue metaString(const std::string& s) {
  MetaValue m;
  m.type = "string";
  m.bytes.assign(s.begin(), s.end());
  return m;
}
MetaValue metaVec3i(const int32_t v[3]) {
  MetaValue m;
  m.type = "vec3i";
  const uint8_t* p = reinterpret_cast<const uint8_t*>(v);
  m.bytes.assign(p, p + 12);
  return m;
}

void writeMeta(ByteWriter& w, const MetaMap& meta) {
  w.put<uint32_t>(uint32_t(meta.size()));
  for (const auto& [name, v] : meta) {
    w.str(name);
    w.str(v.type);
    w.put<uint32_t>(uint32_t(v.bytes.size()));
    w.bytes(v.bytes.data(), v.bytes.size());
  }
}

std::string makeUuid() {
  std::random_device rd;
  std::mt19937_64 rng((uint64_t(rd()) << 32) ^ rd() ^ uint64_t(nowSeconds() * 1e9));
  uint8_t u[16];
  for (int i = 0; i < 16; i += 8) {
    const uint64_t r = rng();
    std::memcpy(u + i, &r, 8);
  }
  u[6] = uint8_t((u[6] & 0x0f) | 0x40);  // version 4
  u[8] = uint8_t((u[8] & 0x3f) | 0x80);  // RFC 4122 variant
  std::string s;
  static const char* hex = "0123456789abcdef";
  for (int i = 0; i < 16; ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) s += '-';
    s += hex[u[i] >> 4];
    s += hex[u[i] & 15];
  }
  return s;  // 36 characters
}

inline bool sameRoot(const Node4Topo& a, const Node4Topo& b) {
  return (a.origin[0] >> 12) == (b.origin[0] >> 12) && (a.origin[1] >> 12) == (b.origin[1] >> 12) &&
         (a.origin[2] >> 12) == (b.origin[2] >> 12);
}

inline uint32_t node5Offset(const int32_t o[3]) {
  return (uint32_t((o[0] >> 7) & 31) << 10) | (uint32_t((o[1] >> 7) & 31) << 5) | uint32_t((o[2] >> 7) & 31);
}

size_t countRoots(const GridOutput& g) {
  size_t n = 0;
  for (size_t i = 0; i < g.nodes.size(); ++i)
    if (i == 0 || !sameRoot(g.nodes[i - 1], g.nodes[i])) ++n;
  return n;
}

// Tree topology exactly as Tree::writeTopology / RootNode / InternalNode / LeafNode write it.
uint64_t writeTopology(ByteWriter& w, const GridOutput& g, bool half, ZipCompressor* zip,
                       std::vector<uint16_t>& scratch) {
  w.put<int32_t>(1);     // buffer count
  w.put<float>(0.0f);    // background value
  std::vector<std::pair<size_t, size_t>> groups;
  for (size_t i = 0; i < g.nodes.size();) {
    size_t j = i + 1;
    while (j < g.nodes.size() && sameRoot(g.nodes[i], g.nodes[j])) ++j;
    groups.emplace_back(i, j);
    i = j;
  }
  w.put<uint32_t>(0);                        // root tiles
  w.put<uint32_t>(uint32_t(groups.size()));  // root children (InternalNode<.., 5>)
  std::vector<uint64_t> mask5(512);
  for (const auto& [b, e] : groups) {
    const Node4Topo& first = g.nodes[b];
    for (int a = 0; a < 3; ++a) w.put<int32_t>(first.origin[a] & ~int32_t(4095));
    std::fill(mask5.begin(), mask5.end(), 0);
    for (size_t i = b; i < e; ++i) {
      const uint32_t off = node5Offset(g.nodes[i].origin);
      mask5[off >> 6] |= uint64_t(1) << (off & 63);
    }
    w.bytes(mask5.data(), 4096);  // child mask
    w.zeros(4096);                // value mask (no active tiles at this level)
    w.put<int8_t>(0);             // NO_MASK_OR_INACTIVE_VALS
    encodeValues(nullptr, 0, half, zip, w.b, scratch);
    for (size_t i = b; i < e; ++i) {
      const Node4Topo& n = g.nodes[i];
      w.bytes(n.childMask, 512);
      w.bytes(n.valueMask, 512);
      w.put<int8_t>(0);
      encodeValues(n.tileValues.data(), uint32_t(n.tileValues.size()), half, zip, w.b, scratch);
      for (const LeafMask& lm : n.leafMasks) w.bytes(lm.w, 64);
      w.drain();
    }
  }
  return groups.size();
}

bool writeGrids(Target& out, std::vector<GridOutput>& grids, const VolumeGeometry& geo, const FrameParams& fp, VdbWriteResult& result, std::string& err) {
  const uint32_t compression = VDB_COMPRESS_ACTIVE_MASK | (fp.zip ? VDB_COMPRESS_ZIP : 0u);
  ZipCompressor zc(fp.zipLevel);
  ZipCompressor* zip = fp.zip ? &zc : nullptr;
  std::vector<uint16_t> scratch;
  auto failed = [&] {
    err = std::string("write failed: ") + std::strerror(errno);
    return false;
  };

  // File header.
  ByteWriter hdr;
  hdr.put<int64_t>(0x56444220);  // magic " BDV"
  hdr.put<uint32_t>(224);        // file format version
  hdr.put<uint32_t>(11);         // library major version
  hdr.put<uint32_t>(0);          // library minor version
  hdr.put<uint8_t>(1);           // has grid offsets
  const std::string uuid = makeUuid();
  hdr.bytes(uuid.data(), uuid.size());
  MetaMap fileMeta;
  fileMeta["creator"] = metaString(std::string("QuasiVol Studio ") + kVersion);
  writeMeta(hdr, fileMeta);
  hdr.put<int32_t>(int32_t(grids.size()));
  if (!out.write(hdr.b.data(), hdr.b.size())) return failed();
  uint64_t pos = hdr.b.size();

  // Each grid: descriptor (name, type, three stream offsets), then compression
  // flags, metadata, transform and topology, then the leaf buffers. Offsets are
  // patched in once the grid is written, so nothing large is held in memory.
  result.gridBytes.assign(grids.size(), 0);
  for (size_t gi = 0; gi < grids.size(); ++gi) {
    GridOutput& g = grids[gi];
    const uint64_t start = pos;
    ByteWriter d;
    d.str(gridName(g.kind));
    d.str(fp.half ? "Tree_float_5_4_3_HalfFloat" : "Tree_float_5_4_3");
    d.str("");  // instance parent
    const uint64_t offsetsAt = pos + d.b.size();
    d.zeros(24);  // gridPos, blockPos, endPos (patched below)
    if (!out.write(d.b.data(), d.b.size())) return failed();
    pos += d.b.size();
    const uint64_t gridPos = pos;

    const double s = g.voxel > 0 ? g.voxel : geo.h * fp.scale;  // world size of one voxel
    ByteWriter w;
    w.put<uint32_t>(compression);
    MetaMap meta;
    const bool fog = g.kind == GRID_DENSITY || g.kind == GRID_GLOW || g.kind == GRID_LIGHTNING;
    meta["class"] = metaString(fog ? "fog volume" : "unknown");
    meta["creator"] = metaString(std::string("QuasiVol Studio ") + kVersion);
    meta["name"] = metaString(gridName(g.kind));
    meta["file_compression"] = metaString(fp.zip ? "zip + active values" : "active values");
    meta["is_saved_as_half_float"] = metaPod<uint8_t>("bool", fp.half ? 1 : 0);
    meta["file_bbox_min"] = metaVec3i(g.stats.bbmin);
    meta["file_bbox_max"] = metaVec3i(g.stats.bbmax);
    meta["file_voxel_count"] = metaPod<int64_t>("int64", int64_t(g.stats.activeVoxels));
    meta["file_mem_bytes"] =
        metaPod<int64_t>("int64", int64_t(openvdbMemoryBytes(g.stats.leaves, g.stats.nodes4, countRoots(g))));
    meta["mandelbulb_frame"] = metaPod<int32_t>("int32", fp.frame);
    meta["mandelbulb_power"] = metaPod<double>("double", fp.power);
    meta["mandelbulb_iterations"] = metaPod<double>("double", fp.iterations);
    meta["mandelbulb_bailout"] = metaPod<double>("double", fp.bailout);
    meta["mandelbulb_julia_mix"] = metaPod<double>("double", fp.juliaMix);
    meta["mandelbulb_voxel_size"] = metaPod<double>("double", geo.h);
    // The rotation already in the voxels (degrees, XYZ order). VolTracer reads it so it never turns them twice.
    meta["mandelbulb_rotation_x"] = metaPod<double>("double", fp.rotX);
    meta["mandelbulb_rotation_y"] = metaPod<double>("double", fp.rotY);
    meta["mandelbulb_rotation_z"] = metaPod<double>("double", fp.rotZ);
    writeMeta(w, meta);

    // math::Transform with a UniformScaleTranslateMap (ScaleTranslateMap layout).
    w.str("UniformScaleTranslateMap");
    auto vec3 = [&](double v) {
      w.put<double>(v);
      w.put<double>(v);
      w.put<double>(v);
    };
    vec3(0.0);                // translation
    vec3(s);                  // scale values
    vec3(s);                  // voxel size
    vec3(1.0 / s);            // inverse scale
    vec3(1.0 / (s * s));      // inverse scale squared
    vec3(0.5 / s);            // inverse twice scale
    w.sink = &out;
    writeTopology(w, g, fp.half, zip, scratch);
    w.drain(0);
    if (w.failed) return failed();
    pos += w.size();
    const uint64_t blockPos = pos;

    if (!g.buffers.copyTo([&](const void* p, size_t n) { return out.write(p, n); }, err)) return false;
    pos += g.buffers.size();
    const uint64_t endPos = pos;

    const int64_t offs[3] = {int64_t(gridPos), int64_t(blockPos), int64_t(endPos)};
    if (!out.patch(offsetsAt, offs, sizeof offs)) return failed();
    result.gridBytes[gi] = endPos - start;
  }
  result.fileBytes = pos;
  return true;
}

}  // namespace

std::vector<uint8_t> vdbBytes(std::vector<GridOutput>& grids, const VolumeGeometry& geo, const FrameParams& fp) {
  Target out;
  VdbWriteResult result;
  std::string err;
  writeGrids(out, grids, geo, fp, result, err);
  return std::move(out.memory);
}

bool writeVdbFile(const std::string& path, std::vector<GridOutput>& grids, const VolumeGeometry& geo,
                  const FrameParams& fp, VdbWriteResult& result, std::string& err) {
  if (!ensureParentDir(path, err)) return false;
  const std::string tmp = path + ".part";
  Target out;
  FILE* f = out.file = px::openFile(tmp.c_str(), "wb");
  if (!f) {
    err = "cannot write '" + tmp + "': " + std::strerror(errno);
    return false;
  }
  std::setvbuf(f, nullptr, _IOFBF, 4u << 20);
  if (!writeGrids(out, grids, geo, fp, result, err)) {
    std::fclose(f);
    px::unlink(tmp.c_str());
    return false;
  }
  if (std::fflush(f) != 0) {
    err = "writing '" + tmp + "' failed: " + std::strerror(errno);
    std::fclose(f);
    px::unlink(tmp.c_str());
    return false;
  }
  if (std::fclose(f) != 0) {
    px::unlink(tmp.c_str());
    err = "writing '" + tmp + "' failed: " + std::strerror(errno);
    return false;
  }
  if (px::rename(tmp.c_str(), path.c_str()) != 0) {
    err = "cannot rename '" + tmp + "' to '" + path + "': " + std::strerror(errno);
    px::unlink(tmp.c_str());
    return false;
  }
  return true;
}

}  // namespace mb
