// OpenVDB file reader and sparse GPU grid encoder.
//
// Reads the .vdb container directly (no OpenVDB dependency) and turns each
// scalar channel into three flat tables the GPU can walk with at most three
// memory reads per voxel. Leaves are decoded and encoded in parallel straight
// into page-aligned memory that Metal wraps without copying.

#include "vt_core.h"

#include "../platform/half.h"
#include "../platform/platform.h"
#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

struct Error : std::runtime_error {
  using std::runtime_error::runtime_error;
};
struct Cancelled {};

std::string fmt(const char* f, ...) {
  char b[400];
  va_list a;
  va_start(a, f);
  vsnprintf(b, sizeof b, f, a);
  va_end(a);
  return b;
}

void setErr(char* err, const std::string& s) {
  if (err) snprintf(err, VT_ERR_LEN, "%s", s.c_str());
}

// ---------------------------------------------------------------- byte cursor

// Reads through the file and stops with an error at its end, never past it.
struct Cursor {
  const uint8_t* p;
  size_t n;
  size_t o = 0;

  const uint8_t* take(size_t k) {
    if (k > n || o > n - k) throw Error("The VDB file ends unexpectedly; it may be incomplete.");
    const uint8_t* r = p + o;
    o += k;
    return r;
  }
  template <class T>
  T get() {
    T v;
    memcpy(&v, take(sizeof(T)), sizeof(T));
    return v;
  }
  std::string str() {
    uint32_t k = get<uint32_t>();
    if (k > (1u << 20)) throw Error("The VDB file contains an invalid string.");
    const uint8_t* s = take(k);
    return std::string(reinterpret_cast<const char*>(s), k);
  }
};

// ---------------------------------------------------------------- decompression

enum { COMPRESS_ZIP = 1, COMPRESS_ACTIVE_MASK = 2, COMPRESS_BLOSC = 4 };

// LZ4, which Blosc uses. False if the data is damaged.
bool lz4Decode(const uint8_t* s, size_t sn, uint8_t* d, size_t dn) {
  const uint8_t *se = s + sn, *d0 = d, *de = d + dn;
  while (s < se) {
    unsigned tok = *s++;
    size_t lit = tok >> 4;
    if (lit == 15) {
      unsigned b;
      do {
        if (s >= se) return false;
        b = *s++;
        lit += b;
      } while (b == 255);
    }
    if (lit > size_t(se - s) || lit > size_t(de - d)) return false;
    memcpy(d, s, lit);
    s += lit;
    d += lit;
    if (s >= se) break;
    if (se - s < 2) return false;
    size_t off = s[0] | (s[1] << 8);
    s += 2;
    size_t len = tok & 15;
    if (len == 15) {
      unsigned b;
      do {
        if (s >= se) return false;
        b = *s++;
        len += b;
      } while (b == 255);
    }
    len += 4;
    if (off == 0 || off > size_t(d - d0) || len > size_t(de - d)) return false;
    const uint8_t* m = d - off;
    if (off >= len) {
      memcpy(d, m, len);
      d += len;
    } else {
      while (len--) *d++ = *m++;
    }
  }
  return d == de;
}

bool blosclzDecode(const uint8_t* s, size_t sn, uint8_t* d, size_t dn) {
  // FastLZ-derived format used by the "blosclz" codec.
  const uint8_t *ip = s, *ie = s + sn;
  uint8_t *op = d, *oe = d + dn;
  if (sn == 0) return dn == 0;
  uint32_t ctrl = (*ip++) & 31;
  for (;;) {
    if (ctrl >= 32) {
      int64_t len = (ctrl >> 5) - 1;
      int64_t ofs = (ctrl & 31) << 8;
      uint8_t code;
      if (len == 6) do {
          if (ip >= ie) return false;
          code = *ip++;
          len += code;
        } while (code == 255);
      if (ip >= ie) return false;
      code = *ip++;
      ofs += code;
      if (code == 255 && ofs == (31 << 8) + 255) {
        if (ie - ip < 2) return false;
        ofs = (ip[0] << 8) + ip[1] + 8191;
        ip += 2;
      }
      len += 3;
      ofs += 1;
      if (ofs > op - d || len > oe - op) return false;
      const uint8_t* ref = op - ofs;
      while (len--) *op++ = *ref++;
    } else {
      size_t k = ctrl + 1;
      if (k > size_t(ie - ip) || k > size_t(oe - op)) return false;
      memcpy(op, ip, k);
      ip += k;
      op += k;
    }
    if (ip >= ie) break;
    ctrl = *ip++;
  }
  return op == oe;
}

// Blosc: blocks, each of which may be split and shuffled, with one of several codecs.
void bloscDecode(const uint8_t* s, size_t sn, uint8_t* out, size_t outN, std::vector<uint8_t>& tmp) {
  auto bad = [] { return Error("A Blosc-compressed block in the VDB file is damaged."); };
  if (sn < 16) throw bad();
  uint8_t flags = s[2];
  size_t typesize = s[3] ? s[3] : 1;
  uint32_t nbytes, blocksize, cbytes;
  memcpy(&nbytes, s + 4, 4);
  memcpy(&blocksize, s + 8, 4);
  memcpy(&cbytes, s + 12, 4);
  if (nbytes != outN || cbytes > sn) throw bad();
  if (nbytes == 0) return;
  if (flags & 2) {
    if (sn < 16 + size_t(nbytes)) throw bad();
    memcpy(out, s + 16, nbytes);
    return;
  }
  if (blocksize == 0) throw bad();
  if (flags & 4) throw Error("This VDB uses Blosc bit-shuffle compression, which is not supported.");
  int codec = flags >> 5;
  size_t nblocks = (nbytes + size_t(blocksize) - 1) / blocksize;
  if (16 + nblocks * 4 > sn) throw bad();
  bool shuffle = (flags & 1) && typesize > 1;
  if (tmp.size() < blocksize) tmp.resize(blocksize);
  for (size_t b = 0; b < nblocks; b++) {
    uint32_t start;
    memcpy(&start, s + 16 + b * 4, 4);
    size_t bs = std::min<size_t>(blocksize, nbytes - b * blocksize);
    bool leftover = bs != blocksize;
    bool split = typesize <= 16 && blocksize / typesize >= 128 && !leftover && !(flags & 0x10);
    size_t ns = split ? typesize : 1, part = bs / ns, o = start;
    uint8_t* dst = shuffle ? tmp.data() : out + b * blocksize;
    for (size_t k = 0; k < ns; k++) {
      int32_t c;
      if (o + 4 > sn) throw bad();
      memcpy(&c, s + o, 4);
      o += 4;
      if (c < 0 || o + size_t(c) > sn) throw bad();
      bool ok;
      if (size_t(c) == part) {
        memcpy(dst + k * part, s + o, part);
        ok = true;
      } else if (codec == 1) {
        ok = lz4Decode(s + o, c, dst + k * part, part);
      } else if (codec == 0) {
        ok = blosclzDecode(s + o, c, dst + k * part, part);
      } else if (codec == 3) {
        uLongf dl = part;
        ok = uncompress(dst + k * part, &dl, s + o, c) == Z_OK && dl == part;
      } else {
        throw Error("This VDB uses a Blosc codec that is not supported (only LZ4, BloscLZ and zlib are).");
      }
      if (!ok) throw bad();
      o += c;
    }
    if (shuffle) {
      size_t ne = bs / typesize;
      uint8_t* q = out + b * blocksize;
      for (size_t t = 0; t < typesize; t++) {
        const uint8_t* src = tmp.data() + t * ne;
        for (size_t i = 0; i < ne; i++) q[i * typesize + t] = src[i];
      }
      memcpy(q + ne * typesize, tmp.data() + ne * typesize, bs - ne * typesize);
    }
  }
}

// ---------------------------------------------------------------- value types

enum class VT { Float, Half, Double, Int32, Int64, Bool, Mask, Vec3f, Vec3d, Vec3i, Unsupported };

struct TypeInfo {
  VT type = VT::Unsupported;
  int channels = 1;
  size_t size = 4;        // in-memory size of one value
  size_t storedSize = 4;  // size inside compressed value blocks
  bool half = false;      // blocks store 16-bit floats
};

// One number out of a value of any type.
float loadComponent(const TypeInfo& t, const uint8_t* p, bool stored, int ch) {
  switch (t.type) {
    case VT::Float:
    case VT::Vec3f:
    case VT::Double:
    case VT::Vec3d:
      if (stored && t.half) {
        qv::Half h;
        memcpy(&h, p + ch * 2, 2);
        return h;
      }
      if (t.type == VT::Float || t.type == VT::Vec3f) {
        float f;
        memcpy(&f, p + ch * 4, 4);
        return f;
      } else {
        double d;
        memcpy(&d, p + ch * 8, 8);
        return float(d);
      }
    case VT::Half: {
      qv::Half h;
      memcpy(&h, p, 2);
      return h;
    }
    case VT::Int32:
    case VT::Vec3i: {
      int32_t i;
      memcpy(&i, p + ch * 4, 4);
      return float(i);
    }
    case VT::Int64: {
      int64_t i;
      memcpy(&i, p, 8);
      return float(i);
    }
    case VT::Bool:
    case VT::Mask:
      return *p ? 1.f : 0.f;
    default:
      return 0;
  }
}

inline bool bitOn(const uint8_t* m, uint32_t i) { return (m[i >> 3] >> (i & 7)) & 1; }

int popcount(const uint8_t* m, int bytes) {
  int c = 0;
  for (int i = 0; i < bytes; i += 8) {
    uint64_t w;
    memcpy(&w, m + i, 8);
    c += __builtin_popcountll(w);
  }
  return c;
}

// What the file says about a grid, and where its parts are.
struct Grid {
  std::string name, type, gridClass, parent, message;
  TypeInfo ti;
  bool supported = false;
  bool levelSet = false;
  uint32_t compression = 0;
  size_t gridPos = 0, blockPos = 0, endPos = 0, treePos = 0;
  size_t offsetsAt = 0;  // where those first three are stored in the file
  int64_t activeVoxels = -1, memBytes = -1;
  int32_t bmin[3] = {0, 0, 0}, bmax[3] = {0, 0, 0};
  bool hasBBox = false;
  double m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  double baked[3] = {0, 0, 0};
  bool ownFile = false;
  std::string merged;
  int32_t ownMin[3] = {0, 0, 0}, ownMax[3] = {0, 0, 0};
};

// One compressed block of values (node table or leaf).
struct Block {
  int8_t meta = 6;
  const uint8_t* sel = nullptr;
  uint8_t in0[24] = {}, in1[24] = {};
  int count = 0;
  int64_t stored = 0;  // >0 compressed size, <=0 raw
  const uint8_t* data = nullptr;
};

// Reads the values of nodes and leaves, which leave out those that are all the same.
struct TreeReader {
  const TypeInfo& ti;
  uint32_t compression;
  uint8_t bg[24] = {}, nbg[24] = {};

  // Inactive voxels may stand for the background or its negative.
  void setBackground(const uint8_t* p) {
    memcpy(bg, p, ti.size);
    memcpy(nbg, p, ti.size);
    auto neg = [&](auto tag, int n) {
      using T = decltype(tag);
      for (int i = 0; i < n; i++) {
        T v;
        memcpy(&v, bg + i * sizeof(T), sizeof(T));
        v = T(-v);
        memcpy(nbg + i * sizeof(T), &v, sizeof(T));
      }
    };
    switch (ti.type) {
      case VT::Float: neg(float(), 1); break;
      case VT::Half: neg(qv::Half(0.f), 1); break;
      case VT::Double: neg(double(), 1); break;
      case VT::Vec3f: neg(float(), 3); break;
      case VT::Vec3d: neg(double(), 3); break;
      case VT::Int32: neg(int32_t(), 1); break;
      case VT::Vec3i: neg(int32_t(), 3); break;
      case VT::Int64: neg(int64_t(), 1); break;
      default: break;
    }
  }

  // The bytes in front of a block of values: which are missing, and how the rest is packed.
  Block header(Cursor& c, const uint8_t* mask, int total, int maskBytes) const {
    Block b;
    b.meta = c.get<int8_t>();
    if (b.meta < 0 || b.meta > 6) throw Error("The VDB file contains an invalid value block.");
    memcpy(b.in1, bg, ti.size);
    memcpy(b.in0, b.meta == 0 ? bg : nbg, ti.size);
    if (b.meta == 2 || b.meta == 4 || b.meta == 5) {
      memcpy(b.in0, c.take(ti.size), ti.size);
      if (b.meta == 5) memcpy(b.in1, c.take(ti.size), ti.size);
    }
    if (b.meta >= 3 && b.meta <= 5) b.sel = c.take(maskBytes);
    bool masked = (compression & COMPRESS_ACTIVE_MASK) && b.meta != 6;
    b.count = masked ? popcount(mask, maskBytes) : total;
    if (ti.half && b.count == 0) return b;
    if (compression & (COMPRESS_ZIP | COMPRESS_BLOSC)) {
      b.stored = c.get<int64_t>();
      size_t n = b.stored > 0 ? size_t(b.stored) : size_t(-b.stored);
      if (b.stored <= 0 && n != size_t(b.count) * ti.storedSize)
        throw Error("The VDB file contains a value block with the wrong size.");
      b.data = c.take(n);
    } else {
      b.data = c.take(size_t(b.count) * ti.storedSize);
    }
    return b;
  }

  // Expands a block into one float per slot for the requested channel.
  void decode(const Block& b, const uint8_t* mask, int total, int ch, float* out,
              std::vector<uint8_t>& raw, std::vector<uint8_t>& tmp) const {
    size_t need = size_t(b.count) * ti.storedSize;
    const uint8_t* src = b.data;
    if (b.stored > 0) {
      if (raw.size() < need) raw.resize(need);
      if (compression & COMPRESS_BLOSC) {
        bloscDecode(b.data, size_t(b.stored), raw.data(), need, tmp);
      } else {
        uLongf dl = need;
        if (uncompress(raw.data(), &dl, b.data, uLong(b.stored)) != Z_OK || dl != need)
          throw Error("A zlib-compressed block in the VDB file is damaged.");
      }
      src = raw.data();
    }
    if (b.count == total) {
      if (ti.channels == 1 && ti.half) {
        const qv::Half* h = reinterpret_cast<const qv::Half*>(src);
        if ((uintptr_t(src) & 1) == 0) {
          for (int i = 0; i < total; i++) out[i] = h[i];
          return;
        }
      }
      if (ti.type == VT::Float && !ti.half) {
        memcpy(out, src, size_t(total) * 4);
        return;
      }
      for (int i = 0; i < total; i++) out[i] = loadComponent(ti, src + i * ti.storedSize, true, ch);
      return;
    }
    float v0 = loadComponent(ti, b.in0, false, ch), v1 = loadComponent(ti, b.in1, false, ch);
    size_t k = 0;
    for (int w = 0; w < total; w += 64) {
      uint64_t on, sel = 0;
      memcpy(&on, mask + w / 8, 8);
      if (b.sel) memcpy(&sel, b.sel + w / 8, 8);
      for (int i = 0; i < 64; i++) {
        if ((on >> i) & 1)
          out[w + i] = loadComponent(ti, src + (k++) * ti.storedSize, true, ch);
        else
          out[w + i] = (sel >> i) & 1 ? v1 : v0;
      }
    }
  }
};

// ---------------------------------------------------------------- memory

size_t pageRound(size_t n) {
  const size_t p = qv::pageSize();
  return (std::max<size_t>(n, 1) + p - 1) / p * p;
}

void* mapPages(size_t n) {
  void* p = qv::allocPages(n);
  if (!p) throw Error("Not enough memory to load this volume.");
  return p;
}

// Two of them in one number, as the shaders read them.
uint32_t packHalf(float lo, float hi) { return qv::floatToHalf(lo) | (uint32_t(qv::floatToHalf(hi)) << 16); }
float halfLo(uint32_t y) { return qv::halfToFloat(uint16_t(y)); }
float halfHi(uint32_t y) { return qv::halfToFloat(uint16_t(y >> 16)); }
// Largest half that is <= f.
float halfFloor(float f) {
  qv::Half h = f;
  if (float(h) > f) {
    uint16_t u;
    memcpy(&u, &h, 2);
    u = uint16_t(float(h) > 0 ? u - 1 : float(h) < 0 ? u + 1 : 0x8001);
    memcpy(&h, &u, 2);
  }
  return h;
}
float halfCeil(float f) { return -halfFloor(-f); }

struct Entry {
  uint32_t x, y;
};
Entry constantEntry(float v) { return {0, packHalf(v, v)}; }

// Runs fn on so many threads, and passes on the first error.
void parallel(int threads, const std::function<void(int)>& fn) {
  std::vector<std::thread> pool;
  std::exception_ptr first;
  std::mutex mu;
  for (int t = 0; t < threads; t++)
    pool.emplace_back([&, t] {
      qv::preferFastCores();
      try {
        fn(t);
      } catch (...) {
        std::lock_guard<std::mutex> l(mu);
        if (!first) first = std::current_exception();
      }
    });
  for (auto& t : pool) t.join();
  if (first) std::rethrow_exception(first);
}

struct LeafRef {
  size_t offset;
  uint32_t node;
  uint32_t slot;
};
struct NodeRef {
  int32_t c[3];  // origin / 128
  const uint8_t *childMask, *valueMask;
  Block tiles;
};
struct TopTile {
  int32_t c[3];
  float value;
};

}  // namespace

struct VTFile {
  const uint8_t* data;
  size_t size;
  uint32_t version = 0;
  std::vector<Grid> grids;
};

namespace {

// The grid's metadata: class, size, and what this app adds.
void readMeta(Cursor& c, Grid& g) {
  uint32_t n = c.get<uint32_t>();
  if (n > 100000) throw Error("The VDB file contains invalid metadata.");
  for (uint32_t i = 0; i < n; i++) {
    std::string k = c.str(), t = c.str();
    uint32_t len = c.get<uint32_t>();
    const uint8_t* v = c.take(len);
    if (t == "string") {
      std::string s(reinterpret_cast<const char*>(v), len);
      if (k == "class") g.gridClass = s;
      if (k == "creator") g.ownFile = s.rfind("QuasiVol Studio", 0) == 0 || s.rfind("BulbC++", 0) == 0;
      if (k == "name" && g.name.empty()) g.name = s;
      if (k == "quasivol_merged") g.merged = s;
    } else if (t == "int64" && len == 8) {
      if (k == "file_voxel_count") memcpy(&g.activeVoxels, v, 8);
      if (k == "file_mem_bytes") memcpy(&g.memBytes, v, 8);
    } else if (t == "vec3i" && len == 12) {
      if (k == "file_bbox_min") memcpy(g.bmin, v, 12), g.hasBBox = true;
      if (k == "file_bbox_max") memcpy(g.bmax, v, 12);
      if (k == "quasivol_own_min") memcpy(g.ownMin, v, 12);
      if (k == "quasivol_own_max") memcpy(g.ownMax, v, 12);
    } else if (t == "double" && len == 8 && k.rfind("mandelbulb_rotation_", 0) == 0 && k.size() == 21) {
      int axis = k[20] - 'x';
      double a;
      memcpy(&a, v, 8);
      if (axis >= 0 && axis < 3 && std::isfinite(a)) g.baked[axis] = a;
    }
  }
}

// From voxels to the volume's own space.
void readTransform(Cursor& c, Grid& g) {
  std::string type = c.str();
  auto d = [&] { return c.get<double>(); };
  double* m = g.m;
  if (type == "UniformScaleMap" || type == "ScaleMap") {
    for (int i = 0; i < 3; i++) m[i * 5] = d();
    c.take(12 * 8);
  } else if (type == "TranslationMap") {
    for (int i = 0; i < 3; i++) m[12 + i] = d();
  } else if (type == "UniformScaleTranslateMap" || type == "ScaleTranslateMap") {
    for (int i = 0; i < 3; i++) m[12 + i] = d();
    for (int i = 0; i < 3; i++) m[i * 5] = d();
    c.take(12 * 8);
  } else if (type == "AffineMap" || type == "UnitaryMap") {
    // Stored row-major for row vectors, which is column-major for column vectors.
    for (int i = 0; i < 16; i++) m[i] = d();
  } else {
    throw Error("it uses a " + type + " transform, which is not supported");
  }
}

// Whether this grid can be shown, and if not, why.
void classify(Grid& g) {
  std::string t = g.type;
  bool half = false;
  const std::string hs = "_HalfFloat";
  if (t.size() > hs.size() && t.compare(t.size() - hs.size(), hs.size(), hs) == 0) {
    half = true;
    t.resize(t.size() - hs.size());
  }
  if (t.rfind("Tree_", 0) != 0) {
    g.message = "unknown grid type " + g.type;
    return;
  }
  t = t.substr(5);
  const std::string cfg = "_5_4_3";
  if (t.size() < cfg.size() || t.compare(t.size() - cfg.size(), cfg.size(), cfg) != 0) {
    g.message = "unsupported grid layout " + g.type;
    return;
  }
  t.resize(t.size() - cfg.size());
  g.type = t;
  TypeInfo& i = g.ti;
  auto set = [&](VT v, int ch, size_t sz, bool canHalf) {
    i.type = v;
    i.channels = ch;
    i.size = sz;
    i.half = half && canHalf;
    i.storedSize = i.half ? size_t(ch) * 2 : sz;
  };
  if (t == "float") set(VT::Float, 1, 4, true);
  else if (t == "half") set(VT::Half, 1, 2, false);
  else if (t == "double") set(VT::Double, 1, 8, true);
  else if (t == "int32") set(VT::Int32, 1, 4, false);
  else if (t == "int64") set(VT::Int64, 1, 8, false);
  else if (t == "bool") set(VT::Bool, 1, 1, false);
  else if (t == "mask") set(VT::Mask, 1, 1, false);
  else if (t == "vec3s") set(VT::Vec3f, 3, 12, true);
  else if (t == "vec3d") set(VT::Vec3d, 3, 24, true);
  else if (t == "vec3i") set(VT::Vec3i, 3, 12, false);
  else {
    g.message = t.rfind("ptdata", 0) == 0 ? "point grids cannot be rendered as volumes"
                                          : "unsupported value type " + t;
    return;
  }
  g.supported = true;
}

}  // namespace

// Reads the header and the list of grids, but no voxels yet.
VTFile* vt_vdb_open(const uint8_t* data, size_t size, char* err) {
  try {
    auto f = std::make_unique<VTFile>();
    f->data = data;
    f->size = size;
    Cursor c{data, size};
    if (size < 32 || c.get<int64_t>() != 0x56444220) throw Error("This is not a VDB file.");
    f->version = c.get<uint32_t>();
    if (f->version < 222)
      throw Error(fmt("This VDB uses file version %u. Version 222 or newer (OpenVDB 2.0+) is required.", f->version));
    c.take(8);
    if (!c.get<uint8_t>()) throw Error("This VDB has no grid offsets, so it cannot be read.");
    c.take(36);
    Grid scratch;
    readMeta(c, scratch);
    uint32_t n = c.get<uint32_t>();
    if (n > 10000) throw Error("The VDB file has an invalid grid count.");
    for (uint32_t i = 0; i < n; i++) {
      Grid g;
      g.name = c.str();
      size_t sep = g.name.find('\x1e');  // unique-name suffix
      if (sep != std::string::npos) g.name.resize(sep);
      g.type = c.str();
      g.parent = c.str();
      g.offsetsAt = c.o;
      g.gridPos = size_t(c.get<int64_t>());
      g.blockPos = size_t(c.get<int64_t>());
      g.endPos = size_t(c.get<int64_t>());
      if (g.gridPos > size || g.endPos > size || g.endPos < g.gridPos)
        throw Error("The VDB file is incomplete (a grid extends past the end of the file).");
      classify(g);
      Cursor q{data, size, g.gridPos};
      g.compression = q.get<uint32_t>();
      readMeta(q, g);
      try {
        readTransform(q, g);
      } catch (Error& e) {
        if (g.supported) g.supported = false, g.message = e.what();
      }
      g.treePos = q.o;
      g.levelSet = g.gridClass == "level set";
      if (!g.parent.empty() && g.supported) {
        // Instanced grids share another grid's tree.
        std::string p = g.parent.substr(0, g.parent.find('\x1e'));
        bool found = false;
        for (auto& o : f->grids)
          if (o.name == p) {
            g.treePos = o.treePos, g.blockPos = o.blockPos, g.endPos = o.endPos;
            g.compression = o.compression;
            found = true;
          }
        if (!found) g.supported = false, g.message = "its source grid is missing";
      }
      c.o = std::max(c.o, g.endPos);
      f->grids.push_back(std::move(g));
    }
    return f.release();
  } catch (std::exception& e) {
    setErr(err, e.what());
    return nullptr;
  }
}

void vt_vdb_close(VTFile* f) { delete f; }
int32_t vt_vdb_grid_count(const VTFile* f) { return int32_t(f->grids.size()); }

// The same facts for other parts of the program.
void vt_vdb_grid_info(const VTFile* f, int32_t i, VTGridInfo* o) {
  const Grid& g = f->grids[size_t(i)];
  memset(o, 0, sizeof *o);
  snprintf(o->name, sizeof o->name, "%s", g.name.c_str());
  snprintf(o->type, sizeof o->type, "%s", g.type.c_str());
  snprintf(o->gridClass, sizeof o->gridClass, "%s", g.gridClass.c_str());
  snprintf(o->message, sizeof o->message, "%s", g.message.c_str());
  o->supported = g.supported;
  o->channels = g.ti.channels;
  o->halfFloat = g.ti.half || g.ti.type == VT::Half;
  o->isLevelSet = g.levelSet;
  o->activeVoxels = g.activeVoxels;
  o->memBytes = g.memBytes;
  memcpy(o->bboxMin, g.bmin, 12);
  memcpy(o->bboxMax, g.bmax, 12);
  o->hasBBox = g.hasBBox;
  memcpy(o->indexToWorld, g.m, sizeof g.m);
  memcpy(o->bakedRotation, g.baked, sizeof g.baked);
  o->ownFile = g.ownFile;
  snprintf(o->merged, sizeof o->merged, "%s", g.merged.c_str());
  const bool apart = !g.merged.empty() && g.ownMin[0] <= g.ownMax[0] && g.ownMin[1] <= g.ownMax[1] && g.ownMin[2] <= g.ownMax[2];
  memcpy(o->ownMin, apart ? g.ownMin : g.bmin, 12);
  memcpy(o->ownMax, apart ? g.ownMax : g.bmax, 12);
}

int32_t vt_grid_load(const VTFile* f, int32_t gi, int32_t channel, int32_t precision, size_t budget,
                     int32_t threads, const volatile int32_t* cancel, VTProgress progress, void* user,
                     VTGridData* out, char* err) {
  memset(out, 0, sizeof *out);
  void* heap = nullptr;
  size_t heapSize = 0;
  try {
    const Grid& g = f->grids.at(size_t(gi));
    if (!g.supported) throw Error("Grid \"" + g.name + "\" can't be loaded: " + g.message + ".");
    if (threads < 1) threads = int(std::max(1u, std::thread::hardware_concurrency()));
    const TypeInfo& ti = g.ti;
    TreeReader tr{ti, g.compression};
    auto checkCancel = [&] {
      if (cancel && *cancel) throw Cancelled{};
    };

    // ---- topology
    Cursor c{f->data, f->size, g.treePos};
    if (c.get<int32_t>() != 1) throw Error("The VDB file has an unsupported tree header.");
    tr.setBackground(c.take(ti.size));
    float rawBg = loadComponent(ti, tr.bg, false, channel);
    uint32_t nTiles = c.get<uint32_t>(), nKids = c.get<uint32_t>();
    if (nTiles > (1u << 24) || nKids > (1u << 24)) throw Error("The VDB file has an invalid root node.");

    // Level sets become fog: solid inside, fading out across the narrow band.
    const bool ls = g.levelSet && ti.channels == 1;
    const float lsScale = ls && rawBg != 0 ? 1.f / std::fabs(rawBg) : 1.f;
    auto convert = [&](float v) {
      if (ls) v = std::clamp(-v * lsScale, 0.f, 1.f);
      return std::isfinite(v) ? v : 0.f;
    };
    const float bg = convert(rawBg);

    std::vector<TopTile> topTiles;
    std::vector<NodeRef> nodes;
    std::vector<LeafRef> leaves;
    std::vector<uint8_t> raw, tmp;
    std::vector<float> vals(32768);

    for (uint32_t i = 0; i < nTiles; i++) {
      int32_t o[3];
      for (int& v : o) v = c.get<int32_t>();
      float v = convert(loadComponent(ti, c.take(ti.size), false, channel));
      c.get<uint8_t>();
      if (v == bg) continue;
      for (int x = 0; x < 32; x++)
        for (int y = 0; y < 32; y++)
          for (int z = 0; z < 32; z++) topTiles.push_back({{(o[0] >> 7) + x, (o[1] >> 7) + y, (o[2] >> 7) + z}, v});
    }
    for (uint32_t i = 0; i < nKids; i++) {
      int32_t o[3];
      for (int& v : o) v = c.get<int32_t>();
      const uint8_t *cm = c.take(4096), *vm = c.take(4096);
      Block b = tr.header(c, vm, 32768, 4096);
      tr.decode(b, vm, 32768, channel, vals.data(), raw, tmp);
      for (uint32_t s = 0; s < 32768; s++) {
        int32_t k[3] = {(o[0] >> 7) + int(s >> 10), (o[1] >> 7) + int((s >> 5) & 31), (o[2] >> 7) + int(s & 31)};
        if (bitOn(cm, s)) {
          NodeRef n;
          memcpy(n.c, k, 12);
          n.childMask = c.take(512);
          n.valueMask = c.take(512);
          n.tiles = tr.header(c, n.valueMask, 4096, 512);
          size_t kids = size_t(popcount(n.childMask, 512));
          uint32_t ni = uint32_t(nodes.size());
          for (uint32_t w = 0; w < 4096; w += 64) {
            uint64_t bits;
            memcpy(&bits, n.childMask + w / 8, 8);
            while (bits) {
              leaves.push_back({0, ni, w + uint32_t(__builtin_ctzll(bits))});
              bits &= bits - 1;
            }
          }
          c.take(kids * 64);  // leaf masks are repeated with the values
          nodes.push_back(n);
        } else {
          float v = convert(vals[s]);
          if (v != bg) topTiles.push_back({{k[0], k[1], k[2]}, v});
        }
      }
      checkCancel();
    }
    if (nodes.size() >= (1u << 29)) throw Error("This volume has too many nodes to load.");

    // ---- leaf offsets
    c.o = g.blockPos;
    const bool boolLeaf = ti.type == VT::Bool, maskLeaf = ti.type == VT::Mask;
    for (size_t i = 0; i < leaves.size(); i++) {
      leaves[i].offset = c.o;
      const uint8_t* mask = c.take(64);
      if (boolLeaf) c.take(12 + 64);
      else if (!maskLeaf) tr.header(c, mask, 512, 64);
      if ((i & 0xffff) == 0) checkCancel();
    }

    auto readLeaf = [&](const LeafRef& l, float* v, std::vector<uint8_t>& r, std::vector<uint8_t>& t) -> int {
      Cursor q{f->data, f->size, l.offset};
      const uint8_t* mask = q.take(64);
      if (boolLeaf || maskLeaf) {
        const uint8_t* bits = mask;
        if (boolLeaf) q.take(12), bits = q.take(64);
        for (uint32_t i = 0; i < 512; i++) v[i] = bitOn(bits, i);
      } else {
        Block b = tr.header(q, mask, 512, 64);
        tr.decode(b, mask, 512, channel, v, r, t);
        for (int i = 0; i < 512; i++) v[i] = std::isfinite(v[i]) ? v[i] : 0.f;
        if (ls)
          for (int i = 0; i < 512; i++) v[i] = std::clamp(-v[i] * lsScale, 0.f, 1.f);
      }
      return popcount(mask, 64);
    };
    auto isBinary = [](const float* v, float lo, float hi) {
      int bad = 0;
      for (int i = 0; i < 512; i++) bad += (v[i] != lo) & (v[i] != hi);
      return bad == 0;
    };
    auto range = [](const float* v, float& lo, float& hi) {
      lo = hi = v[0];
      for (int i = 1; i < 512; i++) lo = std::min(lo, v[i]), hi = std::max(hi, v[i]);
    };

    // ---- sample leaves to choose an encoding and value scale
    float peak = 0;
    for (auto& t : topTiles) peak = std::max(peak, std::fabs(t.value));
    double sampledWide = 0, sampled = 0;
    {
      size_t step = std::max<size_t>(1, leaves.size() / 20000);
      std::atomic<size_t> next{0};
      std::mutex mu;
      parallel(threads, [&](int) {
        std::vector<uint8_t> r, t;
        float v[512], pk = 0;
        double w = 0, n = 0;
        for (;;) {
          size_t i = next.fetch_add(1) * step;
          if (i >= leaves.size()) break;
          readLeaf(leaves[i], v, r, t);
          float lo, hi;
          range(v, lo, hi);
          pk = std::max(pk, std::max(std::fabs(lo), std::fabs(hi)));
          n++;
          if (!isBinary(v, lo, hi)) w++;
        }
        std::lock_guard<std::mutex> l(mu);
        peak = std::max(peak, pk);
        sampledWide += w;
        sampled += n;
      });
    }
    double losslessBytes = sampled > 0 ? sampledWide / sampled * double(leaves.size()) * 1024 : 0;
    bool compact = precision == VT_PRECISION_COMPACT ||
                   (precision == VT_PRECISION_AUTO && budget > 0 && losslessBytes > double(budget));
    // Half floats top out at 65504; keep a margin because the peak is sampled.
    float scale = peak > 16000.f ? peak / 16000.f : 1.f;
    float inv = 1.f / scale;

    // ---- node tables
    out->nodeCount = uint32_t(nodes.size());
    out->nodeBytes = pageRound(nodes.size() * 4096 * sizeof(Entry));
    out->nodes = mapPages(out->nodeBytes);
    Entry* table = static_cast<Entry*>(out->nodes);
    std::atomic<uint64_t> tiles{0};
    struct Bounds {
      int32_t lo[3] = {INT32_MAX, INT32_MAX, INT32_MAX}, hi[3] = {INT32_MIN, INT32_MIN, INT32_MIN};
      void add(const int32_t* o, int32_t s) {
        for (int k = 0; k < 3; k++) lo[k] = std::min(lo[k], o[k]), hi[k] = std::max(hi[k], o[k] + s);
      }
      void add(const Bounds& b) {
        for (int k = 0; k < 3; k++) lo[k] = std::min(lo[k], b.lo[k]), hi[k] = std::max(hi[k], b.hi[k]);
      }
    } bounds;
    float vmin = bg, vmax = bg;
    std::mutex mu;
    {
      std::atomic<size_t> next{0};
      parallel(threads, [&](int) {
        std::vector<uint8_t> r, t;
        std::vector<float> v(4096);
        Bounds b;
        float mn = bg, mx = bg;
        uint64_t nt = 0;
        for (;;) {
          size_t i = next.fetch_add(1);
          if (i >= nodes.size()) break;
          const NodeRef& n = nodes[i];
          tr.decode(n.tiles, n.valueMask, 4096, channel, v.data(), r, t);
          Entry* e = table + i * 4096;
          for (uint32_t s = 0; s < 4096; s++) {
            if (bitOn(n.childMask, s)) continue;
            float x = convert(v[s]);
            e[s] = constantEntry(x * inv);
            if (x != bg) {
              int32_t o[3] = {n.c[0] * 128 + int(s >> 8) * 8, n.c[1] * 128 + int((s >> 4) & 15) * 8,
                              n.c[2] * 128 + int(s & 15) * 8};
              b.add(o, 8);
              mn = std::min(mn, x), mx = std::max(mx, x);
              nt++;
            }
          }
        }
        std::lock_guard<std::mutex> l(mu);
        bounds.add(b);
        vmin = std::min(vmin, mn), vmax = std::max(vmax, mx);
        tiles += nt;
      });
    }
    checkCancel();

    // ---- leaves. Address space is reserved for the worst case; only pages
    // that are written use memory, and the unused tail is returned.
    constexpr size_t kChunk = 1 << 20;
    heapSize = pageRound(leaves.size() * 1024 + size_t(threads) * kChunk * 2);
    heap = mapPages(heapSize);
    uint8_t* H = static_cast<uint8_t*>(heap);
    std::atomic<size_t> heapTop{0}, next{0}, doneLeaves{0};
    std::atomic<uint64_t> active{0};
    uint64_t codes[5] = {};
    double maxErr = 0;
    std::atomic<bool> stop{false};
    const float tol4 = peak * inv / 2048.f;

    parallel(threads, [&](int tid) {
      std::vector<uint8_t> r, t;
      float v[512];
      size_t cur = 0, end = 0;
      uint64_t cc[5] = {}, act = 0;
      Bounds b;
      float mn = bg, mx = bg;
      double me = 0;
      auto alloc = [&](size_t n) {
        if (cur + n > end) {
          cur = heapTop.fetch_add(kChunk);
          end = cur + kChunk;
          if (end > heapSize) throw Error("Internal error: leaf memory overflow.");
        }
        size_t o = cur;
        cur += n;
        return o;
      };
      try {
        while (!stop) {
          size_t i0 = next.fetch_add(1024);
          if (i0 >= leaves.size()) break;
          size_t i1 = std::min(i0 + 1024, leaves.size());
          if (cancel && *cancel) throw Cancelled{};
          for (size_t i = i0; i < i1; i++) {
            const LeafRef& l = leaves[i];
            act += uint64_t(readLeaf(l, v, r, t));
            float lo, hi;
            range(v, lo, hi);
            mn = std::min(mn, lo), mx = std::max(mx, hi);
            if (lo != bg || hi != bg) {
              const NodeRef& n = nodes[l.node];
              int32_t o[3] = {n.c[0] * 128 + int(l.slot >> 8) * 8, n.c[1] * 128 + int((l.slot >> 4) & 15) * 8,
                              n.c[2] * 128 + int(l.slot & 15) * 8};
              b.add(o, 8);
            }
            if (scale != 1.f) {
              for (float& x : v) x *= inv;
              lo *= inv, hi *= inv;
            }
            Entry e;
            if (lo == hi) {
              e = constantEntry(lo);
              cc[0]++;
            } else if (isBinary(v, lo, hi)) {
              size_t o = alloc(64);
              uint32_t* w = reinterpret_cast<uint32_t*>(H + o);
              for (int k = 0; k < 16; k++) {
                uint32_t m = 0;
                for (int q = 0; q < 32; q++) m |= uint32_t(v[k * 32 + q] == hi) << q;
                w[k] = m;
              }
              e = {(1u << 29) | uint32_t(o >> 6), packHalf(lo, hi)};
              cc[1]++;
            } else if (!compact) {
              size_t o = alloc(1024);
              qv::Half* w = reinterpret_cast<qv::Half*>(H + o);
              for (int k = 0; k < 512; k++) w[k] = v[k];
              e = {(4u << 29) | uint32_t(o >> 6), packHalf(halfFloor(lo), halfCeil(hi))};
              cc[4]++;
            } else {
              float a = halfFloor(lo), z = halfCeil(hi), d = z - a;
              bool four = d / 30.f <= tol4;
              float levels = four ? 15.f : 255.f, k1 = levels / d;
              size_t o = alloc(four ? 256 : 512);
              uint8_t* w = H + o;
              if (four) {
                for (int k = 0; k < 256; k++) {
                  int p = int((v[k * 2] - a) * k1 + .5f), q = int((v[k * 2 + 1] - a) * k1 + .5f);
                  w[k] = uint8_t(p | (q << 4));
                }
              } else {
                for (int k = 0; k < 512; k++) w[k] = uint8_t((v[k] - a) * k1 + .5f);
              }
              me = std::max(me, double(d) / levels * .5 * scale);
              int code = four ? 2 : 3;
              e = {(uint32_t(code) << 29) | uint32_t(o >> 6), packHalf(a, z)};
              cc[code]++;
            }
            table[size_t(l.node) * 4096 + l.slot] = e;
          }
          size_t dn = doneLeaves.fetch_add(i1 - i0) + (i1 - i0);
          if (tid == 0 && progress) progress(user, double(dn) / double(leaves.size()));
        }
      } catch (...) {
        stop = true;
        throw;
      }
      std::lock_guard<std::mutex> l(mu);
      bounds.add(b);
      vmin = std::min(vmin, mn), vmax = std::max(vmax, mx);
      for (int k = 0; k < 5; k++) codes[k] += cc[k];
      active += act;
      maxErr = std::max(maxErr, me);
    });
    if (vmax * inv > 65000.f || vmin * inv < -65000.f)
      throw Error("Grid \"" + g.name + "\" has values too large to represent.");

    size_t used = pageRound(std::min(heapTop.load(), heapSize));
    qv::trimPages(H, heapSize, used);
    out->leaves = heap;
    out->leafBytes = used;
    heap = nullptr;

    // ---- top table
    for (auto& t : topTiles) {
      int32_t o[3] = {t.c[0] * 128, t.c[1] * 128, t.c[2] * 128};
      bounds.add(o, 128);
      vmin = std::min(vmin, t.value), vmax = std::max(vmax, t.value);
    }
    if (bounds.lo[0] > bounds.hi[0])
      for (int k = 0; k < 3; k++) bounds.lo[k] = 0, bounds.hi[k] = 8;
    size_t total = 1;
    for (int k = 0; k < 3; k++) {
      out->bboxMin[k] = bounds.lo[k], out->bboxMax[k] = bounds.hi[k];
      out->topMin[k] = bounds.lo[k] >> 7;
      out->topDim[k] = ((bounds.hi[k] + 127) >> 7) - out->topMin[k];
      total *= size_t(out->topDim[k]);
      if (out->topDim[k] > 4096 || total > (size_t(1) << 25))
        throw Error("This volume's bounds are too large (over 32768 voxels across with sparse outliers).");
    }
    out->topBytes = pageRound(total * sizeof(Entry));
    out->top = mapPages(out->topBytes);
    Entry* top = static_cast<Entry*>(out->top);
    Entry be = constantEntry(bg * inv);
    std::fill(top, top + total, be);
    auto topIndex = [&](const int32_t* k) -> int64_t {
      int64_t x = k[0] - out->topMin[0], y = k[1] - out->topMin[1], z = k[2] - out->topMin[2];
      if (x < 0 || y < 0 || z < 0 || x >= out->topDim[0] || y >= out->topDim[1] || z >= out->topDim[2]) return -1;
      return (x * out->topDim[1] + y) * out->topDim[2] + z;
    };
    for (auto& t : topTiles)
      if (int64_t i = topIndex(t.c); i >= 0) top[i] = constantEntry(t.value * inv);
    for (size_t n = 0; n < nodes.size(); n++) {
      int64_t i = topIndex(nodes[n].c);
      if (i < 0) continue;
      Entry* e = table + n * 4096;
      float lo = INFINITY, hi = -INFINITY;
      for (int s = 0; s < 4096; s++) lo = std::min(lo, halfLo(e[s].y)), hi = std::max(hi, halfHi(e[s].y));
      top[i] = lo == hi ? constantEntry(lo) : Entry{(7u << 29) | uint32_t(n), packHalf(lo, hi)};
    }

    out->leafCount = leaves.size();
    out->tileCount = tiles + topTiles.size();
    out->activeVoxels = active;
    memcpy(out->codeCounts, codes, sizeof codes);
    out->minValue = vmin, out->maxValue = vmax;
    out->background = bg;
    out->valueScale = scale;
    out->usedCompact = compact;
    out->maxError = maxErr;
    if (progress) progress(user, 1);
    return 1;
  } catch (Cancelled&) {
    setErr(err, "Cancelled");
  } catch (std::exception& e) {
    setErr(err, e.what());
  }
  if (heap) qv::freePages(heap, heapSize);
  vt_grid_free(out);
  return 0;
}

void vt_grid_free(VTGridData* d) {
  if (d->top) qv::freePages(d->top, d->topBytes);
  if (d->nodes) qv::freePages(d->nodes, d->nodeBytes);
  if (d->leaves) qv::freePages(d->leaves, d->leafBytes);
  d->top = d->nodes = d->leaves = nullptr;
}

int32_t vt_grid_outline(const VTGridData* d, int32_t n, const double* dir, double* out) {
  // Filled: more than a hundredth of the way from the background to the farthest value.
  const float bg = d->background / d->valueScale, far = std::max(std::fabs(d->maxValue / d->valueScale - bg), std::fabs(d->minValue / d->valueScale - bg)) * 0.01f;
  auto filled = [&](const Entry& e) { return std::fabs(halfLo(e.y) - bg) > far || std::fabs(halfHi(e.y) - bg) > far; };
  std::vector<double> best(size_t(n), -INFINITY);
  auto put = [&](double x, double y, double z, double size) {
    for (int i = 0; i < n; i++) {
      const double* v = dir + i * 3;
      const double p[3] = {v[0] > 0 ? x + size : x, v[1] > 0 ? y + size : y, v[2] > 0 ? z + size : z}, k = p[0] * v[0] + p[1] * v[1] + p[2] * v[2];
      if (k > best[size_t(i)]) best[size_t(i)] = k, out[i * 3] = p[0], out[i * 3 + 1] = p[1], out[i * 3 + 2] = p[2];
    }
  };
  const Entry *top = static_cast<const Entry*>(d->top), *nodes = static_cast<const Entry*>(d->nodes);
  for (int x = 0; x < d->topDim[0]; x++)
    for (int y = 0; y < d->topDim[1]; y++)
      for (int z = 0; z < d->topDim[2]; z++) {
        const Entry& t = top[(size_t(x) * size_t(d->topDim[1]) + size_t(y)) * size_t(d->topDim[2]) + size_t(z)];
        if (!filled(t)) continue;
        const double o[3] = {(x + d->topMin[0]) * 128.0 - 0.5, (y + d->topMin[1]) * 128.0 - 0.5, (z + d->topMin[2]) * 128.0 - 0.5};
        if (t.x >> 29 != 7) {
          put(o[0], o[1], o[2], 128);
          continue;
        }
        const Entry* e = nodes + size_t(t.x & 0x1fffffff) * 4096;
        // Only the ends of each row can be farthest.
        for (int i = 0; i < 256; i++) {
          int a = 0, b = 15;
          while (a < 16 && !filled(e[i * 16 + a])) a++;
          if (a == 16) continue;
          while (!filled(e[i * 16 + b])) b--;
          put(o[0] + (i >> 4) * 8, o[1] + (i & 15) * 8, o[2] + a * 8, 8);
          if (b > a) put(o[0] + (i >> 4) * 8, o[1] + (i & 15) * 8, o[2] + b * 8, 8);
        }
      }
  return n > 0 && best[0] > -INFINITY;
}

float vt_grid_value(const VTGridData* d, int32_t x, int32_t y, int32_t z) {
  const int t[3] = {(x >> 7) - d->topMin[0], (y >> 7) - d->topMin[1], (z >> 7) - d->topMin[2]};
  for (int a = 0; a < 3; a++)
    if (t[a] < 0 || t[a] >= d->topDim[a]) return d->background;
  Entry e = static_cast<const Entry*>(d->top)[(size_t(t[0]) * size_t(d->topDim[1]) + size_t(t[1])) * size_t(d->topDim[2]) + size_t(t[2])];
  if (e.x >> 29 == 7) e = static_cast<const Entry*>(d->nodes)[(size_t(e.x & 0x1fffffff) << 12) + size_t((x >> 3 & 15) << 8 | (y >> 3 & 15) << 4 | (z >> 3 & 15))];
  const uint32_t code = e.x >> 29;
  const float lo = halfLo(e.y), hi = halfHi(e.y);
  if (code == 0) return lo * d->valueScale;
  const uint32_t bits = code == 1 ? 1 : 2u << (code - 1), most = (1u << bits) - 1, at = uint32_t((x & 7) << 6 | (y & 7) << 3 | (z & 7)) * bits;
  const uint32_t w = (static_cast<const uint32_t*>(d->leaves) + (size_t(e.x & 0x1fffffff) << 4))[at >> 5] >> (at & 31) & most;
  return d->valueScale * (code == 4 ? halfLo(w) : lo + (hi - lo) * (float(w) / float(most)));
}

// ---------------------------------------------------------------- repacking

int32_t vt_vdb_repack(const VTFile* f, int32_t levels, int32_t expand, int32_t threads, const volatile int32_t* cancel,
                      VTProgress progress, void* user, VTSink sink, void* sinkUser, double* maxError, char* err) {
  try {
    if (threads < 1) threads = qv::cpuCount();
    auto stop = [&] { if (cancel && *cancel) throw Cancelled{}; };
    auto put = [&](const void* p, size_t n) {
      if (n && !sink(sinkUser, p, n)) throw Error("Not enough disk space.");
    };
    // The values of each grid are rewritten; everything else is copied. First
    // find how long the new values are, because the offsets come before them.
    struct Part {
      size_t begin, end;  // the leaf values in the old file
      std::vector<size_t> leaf;
      const Grid* g;
      float step = 0;
    };
    std::vector<Part> parts;
    for (const Grid& g : f->grids) {
      if (!g.supported || g.ti.type == VT::Bool || g.ti.type == VT::Mask) continue;
      const bool shared = std::any_of(parts.begin(), parts.end(), [&](const Part& p) { return p.g->blockPos == g.blockPos; });
      if (shared || !(g.compression & (COMPRESS_ZIP | COMPRESS_BLOSC))) continue;
      Part p{g.blockPos, 0, {}, &g};
      TreeReader tr{g.ti, g.compression};
      Cursor c{f->data, f->size, g.treePos};
      c.take(4);
      tr.setBackground(c.take(g.ti.size));
      const uint32_t tiles = c.get<uint32_t>(), kids = c.get<uint32_t>();
      c.take(size_t(tiles) * (12 + g.ti.size + 1));
      size_t leaves = 0;
      for (uint32_t i = 0; i < kids; i++) {
        c.take(12);
        const uint8_t *cm = c.take(4096), *vm = c.take(4096);
        tr.header(c, vm, 32768, 4096);
        for (int n = popcount(cm, 4096); n > 0; n--) {
          const uint8_t *cm2 = c.take(512), *vm2 = c.take(512);
          tr.header(c, vm2, 4096, 512);
          const size_t k = size_t(popcount(cm2, 512));
          c.take(k * 64);
          leaves += k;
        }
        stop();
      }
      c.o = g.blockPos;
      p.leaf.reserve(leaves);
      for (size_t i = 0; i < leaves; i++) {
        p.leaf.push_back(c.o);
        const uint8_t* mask = c.take(64);
        tr.header(c, mask, 512, 64);
      }
      p.end = c.o;
      parts.push_back(std::move(p));
    }
    std::sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.begin < b.begin; });
    size_t all = 1, done = 0;
    for (const Part& p : parts) all += p.leaf.size();

    // Largest value of each grid, for the rounding step.
    if (levels > 0)
      for (Part& p : parts) {
        const TypeInfo& ti = p.g->ti;
        if (ti.type == VT::Int32 || ti.type == VT::Int64 || ti.type == VT::Vec3i) continue;
        TreeReader tr{ti, p.g->compression};
        std::atomic<size_t> next{0};
        std::mutex mu;
        float peak = 0;
        parallel(threads, [&](int) {
          std::vector<uint8_t> r, t;
          std::vector<float> v(512);
          float m = 0;
          for (size_t i; (i = next.fetch_add(1)) < p.leaf.size();) {
            Cursor c{f->data, f->size, p.leaf[i]};
            const uint8_t* mask = c.take(64);
            const Block b = tr.header(c, mask, 512, 64);
            for (int ch = 0; ch < ti.channels; ch++) {
              tr.decode(b, mask, 512, ch, v.data(), r, t);
              for (float x : v)
                if (std::isfinite(x)) m = std::max(m, std::fabs(x));
            }
          }
          const std::lock_guard<std::mutex> l(mu);
          peak = std::max(peak, m);
        });
        p.step = peak / float(levels);
        stop();
      }

    // New leaves are made in parallel, in batches that are written in order.
    struct Piece {
      std::vector<uint8_t> bytes;
    };
    std::vector<uint64_t> newSize(parts.size(), 0);
    double worst = 0;
    std::mutex mu;
    constexpr size_t kRun = 256;
    auto make = [&](const Part& p, size_t from, size_t to, std::vector<uint8_t>& out) {
      const Grid& g = *p.g;
      const TypeInfo& ti = g.ti;
      TreeReader tr{ti, g.compression};
      std::vector<uint8_t> raw, tmp, z;
      double e = 0;
      for (size_t i = from; i < to; i++) {
        Cursor c{f->data, f->size, p.leaf[i]};
        const uint8_t* start = f->data + p.leaf[i];
        const uint8_t* mask = c.take(64);
        const Block b = tr.header(c, mask, 512, 64);
        const size_t need = size_t(b.count) * ti.storedSize;
        const bool sized = !(ti.half && b.count == 0);
        const size_t head = size_t(b.data ? b.data - start : f->data + c.o - start) - (sized ? 8 : 0);
        out.insert(out.end(), start, start + head);
        if (!sized) continue;
        if (raw.size() < need) raw.resize(need);
        if (b.stored > 0 && (g.compression & COMPRESS_BLOSC)) bloscDecode(b.data, size_t(b.stored), raw.data(), need, tmp);
        else if (b.stored > 0) {
          uLongf n = uLongf(need);
          if (uncompress(raw.data(), &n, b.data, uLong(b.stored)) != Z_OK || n != need) throw Error("A zlib-compressed block in the VDB file is damaged.");
        } else if (need) memcpy(raw.data(), b.data, need);
        if (p.step > 0) {
          auto round = [&](auto tag, size_t count) {
            using T = decltype(tag);
            for (size_t k = 0; k < count; k++) {
              T v;
              memcpy(&v, raw.data() + k * sizeof(T), sizeof(T));
              const double x = double(v), r = std::isfinite(x) ? std::nearbyint(x / double(p.step)) * double(p.step) : x;
              v = T(r);
              if (std::isfinite(x)) e = std::max(e, std::fabs(double(v) - x));
              memcpy(raw.data() + k * sizeof(T), &v, sizeof(T));
            }
          };
          const size_t n = size_t(b.count) * size_t(ti.channels);
          if (ti.half || ti.type == VT::Half) round(qv::Half(0.f), n);
          else if (ti.type == VT::Double || ti.type == VT::Vec3d) round(double(), n);
          else round(float(), n);
        }
        const uint8_t* data = raw.data();
        int64_t size = -int64_t(need);
        if (!expand && need && !(g.compression & COMPRESS_BLOSC)) {
          uLongf n = compressBound(uLong(need));
          z.resize(n);
          if (compress2(z.data(), &n, raw.data(), uLong(need), 9) == Z_OK && n < need) data = z.data(), size = int64_t(n);
        }
        const uint8_t* s = reinterpret_cast<const uint8_t*>(&size);
        out.insert(out.end(), s, s + 8);
        out.insert(out.end(), data, data + (size < 0 ? -size : size));
      }
      const std::lock_guard<std::mutex> l(mu);
      worst = std::max(worst, e);
    };
    auto run = [&](const Part& p, const std::function<void(const std::vector<uint8_t>&)>& take) {
      const size_t batch = size_t(threads) * 4 * kRun;
      for (size_t from = 0; from < p.leaf.size(); from += batch) {
        stop();
        const size_t to = std::min(p.leaf.size(), from + batch), n = (to - from + kRun - 1) / kRun;
        std::vector<Piece> piece(n);
        std::atomic<size_t> next{0};
        parallel(threads, [&](int) {
          for (size_t i; (i = next.fetch_add(1)) < n;) make(p, from + i * kRun, std::min(to, from + (i + 1) * kRun), piece[i].bytes);
        });
        for (const Piece& q : piece) take(q.bytes);
        done += to - from;
        if (progress) progress(user, double(done) / double(all) / 2);
      }
    };
    // Expanded values have a known size; compressed ones are made twice.
    for (size_t i = 0; i < parts.size(); i++) run(parts[i], [&](const std::vector<uint8_t>& b) { newSize[i] += b.size(); });
    auto moved = [&](size_t old) {
      int64_t shift = 0;
      for (size_t i = 0; i < parts.size(); i++)
        if (old >= parts[i].end) shift += int64_t(newSize[i]) - int64_t(parts[i].end - parts[i].begin);
      return int64_t(old) + shift;
    };
    // Copies old bytes [a, b), replacing the offsets among them.
    auto copy = [&](size_t a, size_t b) {
      for (const Grid& g : f->grids) {
        if (g.offsetsAt < a || g.offsetsAt >= b) continue;
        put(f->data + a, g.offsetsAt - a);
        int64_t o[3];
        memcpy(o, f->data + g.offsetsAt, 24);
        for (int64_t& x : o) x = moved(size_t(x));
        put(o, 24);
        a = g.offsetsAt + 24;
      }
      put(f->data + a, b - a);
    };
    size_t at = 0;
    for (size_t i = 0; i < parts.size(); i++) {
      copy(at, parts[i].begin);
      run(parts[i], [&](const std::vector<uint8_t>& b) { put(b.data(), b.size()); });
      at = parts[i].end;
    }
    copy(at, f->size);
    if (maxError) *maxError = worst;
    return 1;
  } catch (Cancelled&) {
    setErr(err, "Stopped.");
  } catch (std::exception& e) {
    setErr(err, e.what());
  }
  return 0;
}
