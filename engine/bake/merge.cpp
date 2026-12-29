// Reads the blocks of a finished grid, adds the effects to those they touch, and writes them again.
#include "merge.h"

#include <atomic>
#include <bit>
#include <climits>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <vector>

#include "../platform/half.h"
#include "common.h"
#include "vdb.h"

namespace mb {
namespace {

using Values = std::array<float, 512>;

// Nodes in the order of an OpenVDB file: first the 4096^3 parts of space, then the nodes in one of them.
struct NodePlace {
  std::array<int, 3> o;  // divided by 128
  std::array<int, 4> key() const { return {o[0] >> 5, o[1] >> 5, o[2] >> 5, (o[0] & 31) << 10 | (o[1] & 31) << 5 | (o[2] & 31)}; }
  bool operator<(const NodePlace& b) const { return key() < b.key(); }
};

// The smoke has larger voxels than the volume. Between them it is mixed, so that no steps show.
class Smoke {
 public:
  Smoke(const SparseBlocks& from, double itsVoxel, double voxel) : from_(from), ratio_(voxel / std::max(itsVoxel, 1e-300)) {}
  // The values of a block of the volume. False: there is no smoke in it.
  bool block(int bx, int by, int bz, Values& out) const {
    const int b[3] = {bx, by, bz};
    int lo[3], n[3];
    double at[3][8];
    for (int a = 0; a < 3; a++) {
      for (int i = 0; i < 8; i++) at[a][i] = (b[a] * 8 + i) * ratio_;
      lo[a] = int(std::floor(at[a][0])), n[a] = int(std::floor(at[a][7])) + 2 - lo[a];
    }
    bool any = false;
    for (int x = lo[0] >> 3; x <= (lo[0] + n[0] - 1) >> 3 && !any; x++)
      for (int y = lo[1] >> 3; y <= (lo[1] + n[1] - 1) >> 3 && !any; y++)
        for (int z = lo[2] >> 3; z <= (lo[2] + n[2] - 1) >> 3 && !any; z++) any = from_.blocks.count({x, y, z}) > 0;
    if (!any) return false;
    thread_local std::vector<float> box;
    box.assign(size_t(n[0]) * size_t(n[1]) * size_t(n[2]), 0);
    any = false;
    std::array<int, 3> have{INT32_MIN, 0, 0};
    const SparseBlocks::Block* p = nullptr;
    for (int x = 0; x < n[0]; x++)
      for (int y = 0; y < n[1]; y++)
        for (int z = 0; z < n[2]; z++) {
          const int g[3] = {lo[0] + x, lo[1] + y, lo[2] + z};
          if (const std::array<int, 3> k{g[0] >> 3, g[1] >> 3, g[2] >> 3}; k != have) {
            have = k;
            const auto i = from_.blocks.find(k);
            p = i == from_.blocks.end() ? nullptr : i->second.get();
          }
          if (!p) continue;
          const float v = (*p)[size_t((g[0] & 7) << 6 | (g[1] & 7) << 3 | (g[2] & 7))];
          box[(size_t(x) * size_t(n[1]) + size_t(y)) * size_t(n[2]) + size_t(z)] = v, any |= v > 0;
        }
    if (!any) return false;
    int i[3][8];
    float f[3][8];
    for (int a = 0; a < 3; a++)
      for (int k = 0; k < 8; k++) i[a][k] = int(std::floor(at[a][k])) - lo[a], f[a][k] = float(at[a][k] - std::floor(at[a][k]));
    auto v = [&](int x, int y, int z) { return box[(size_t(x) * size_t(n[1]) + size_t(y)) * size_t(n[2]) + size_t(z)]; };
    auto mix = [](float a, float b, float t) { return a + (b - a) * t; };
    for (int x = 0; x < 8; x++)
      for (int y = 0; y < 8; y++)
        for (int z = 0; z < 8; z++) {
          const int X = i[0][x], Y = i[1][y], Z = i[2][z];
          const float u = f[0][x], w = f[1][y], t = f[2][z];
          out[size_t(x << 6 | y << 3 | z)] = mix(mix(mix(v(X, Y, Z), v(X, Y, Z + 1), t), mix(v(X, Y + 1, Z), v(X, Y + 1, Z + 1), t), w), mix(mix(v(X + 1, Y, Z), v(X + 1, Y, Z + 1), t), mix(v(X + 1, Y + 1, Z), v(X + 1, Y + 1, Z + 1), t), w), u);
        }
    return true;
  }
  // The nodes it reaches into.
  void nodes(std::set<NodePlace>& all) const {
    for (const auto& [k, block] : from_.blocks) {
      int a0[3], a1[3];
      for (int a = 0; a < 3; a++) a0[a] = int(std::floor((k[size_t(a)] * 8 - 1) / ratio_)) >> 7, a1[a] = int(std::ceil((k[size_t(a)] * 8 + 8) / ratio_)) >> 7;
      for (int x = a0[0]; x <= a1[0]; x++)
        for (int y = a0[1]; y <= a1[1]; y++)
          for (int z = a0[2]; z <= a1[2]; z++) all.insert({{x, y, z}});
    }
  }

 private:
  const SparseBlocks& from_;
  double ratio_;  // of the smoke's voxels in one of the volume
};

// One block of the finished grid as it was written: its mask, a byte, and the values of the active voxels.
bool decode(const std::vector<uint8_t>& raw, bool half, bool zip, Values& v, LeafMask& mask) {
  std::memcpy(mask.w, raw.data(), 64);
  uint32_t count = 0;
  for (const uint64_t w : mask.w) count += uint32_t(std::popcount(w));
  const size_t size = half ? 2 : 4, want = count * size;
  std::vector<uint8_t> bytes(want);
  if (!zip) {
    if (raw.size() != 65 + want) return false;
    std::memcpy(bytes.data(), raw.data() + 65, want);
  } else {
    int64_t n = 0;
    std::memcpy(&n, raw.data() + 65, 8);
    if (n > 0) {
      uLongf got = uLongf(want);
      if (uncompress(bytes.data(), &got, raw.data() + 73, uLong(n)) != Z_OK || got != want) return false;
    } else {
      if (size_t(-n) != want) return false;
      std::memcpy(bytes.data(), raw.data() + 73, want);
    }
  }
  v.fill(0);
  size_t k = 0;
  for (size_t i = 0; i < 512; i++) {
    if (!(mask.w[i >> 6] >> (i & 63) & 1)) continue;
    if (half) {
      uint16_t h;
      std::memcpy(&h, &bytes[k * 2], 2), v[i] = qv::halfToFloat(h);
    } else {
      std::memcpy(&v[i], &bytes[k * 4], 4);
    }
    k++;
  }
  return true;
}

// What becomes of one of the 4096 places of a node.
struct Slot {
  enum { Nothing, Tile, Block } kind = Nothing;
  float tile = 0;
  std::vector<uint8_t> bytes;  // of a block, encoded
  LeafMask mask{};
  // How the statistics change
  int64_t voxels = 0, blocks = 0, tiles = 0;
  double sum = 0;
  float low = 1e30f, high = -1e30f;
  int lo[3] = {INT32_MAX, INT32_MAX, INT32_MAX}, hi[3] = {INT32_MIN, INT32_MIN, INT32_MIN};
};

}  // namespace

bool mergeEffects(GridOutput& g, const MergeInput& in, bool half, bool zip, int zipLevel, uint64_t memoryLimit, const std::string& dir, const std::string& prefix, bool countOnly, std::string& err) {
  const Smoke smoke(in.smoke, in.smokeVoxel, in.voxel);
  const bool smokes = in.smokeVoxel > 0 && !in.smoke.blocks.empty();
  std::map<NodePlace, const Node4Topo*> old;
  std::set<NodePlace> all;
  for (const Node4Topo& n : g.nodes) {
    const NodePlace p{{n.origin[0] >> 7, n.origin[1] >> 7, n.origin[2] >> 7}};
    old[p] = &n, all.insert(p);
  }
  for (const auto& [k, block] : in.drops.blocks) all.insert({{k[0] >> 4, k[1] >> 4, k[2] >> 4}});
  if (smokes) smoke.nodes(all);
  std::map<std::array<int, 3>, std::vector<int>> marks;
  for (const auto& m : in.drops.marks()) marks[{m[0] >> 3, m[1] >> 3, m[2] >> 3}].push_back((m[0] & 7) << 6 | (m[1] & 7) << 3 | (m[2] & 7));

  GridOutput out;
  out.kind = g.kind, out.number = g.number, out.voxel = g.voxel, out.stats = g.stats;
  // Both the old and the new values are there for a while.
  out.buffers.configure(countOnly, g.buffers.size() * 2 > memoryLimit ? std::max<uint64_t>(memoryLimit / 4, 64u << 20) : memoryLimit, dir, prefix);
  SpillStream::Reader from(g.buffers);
  std::vector<Slot> slots(4096);
  std::vector<std::vector<uint8_t>> raw(4096);
  const float full = float(in.full), least = std::max(1e-3f * full, 1e-6f);
  std::atomic<bool> broken{false};
  for (const NodePlace& place : all) {
    if (g_interrupted.load()) return err = "interrupted", false;
    const auto found = old.find(place);
    const Node4Topo* was = found == old.end() ? nullptr : found->second;
    // Its blocks follow each other in the stream.
    std::vector<float> tile(4096, 0);
    if (was) {
      size_t leaf = 0, t = 0;
      for (size_t s = 0; s < 4096; s++) {
        raw[s].clear();
        const uint64_t bit = uint64_t(1) << (s & 63);
        if (was->valueMask[s >> 6] & bit) tile[s] = was->tileValues[t++];
        if (!(was->childMask[s >> 6] & bit)) continue;
        uint32_t count = 0;
        for (const uint64_t w : was->leafMasks[leaf++].w) count += uint32_t(std::popcount(w));
        size_t need = 65 + (zip ? 8 : count * (half ? 2 : 4));
        raw[s].resize(need);
        if (!from.read(raw[s].data(), need, err)) return false;
        if (zip) {
          int64_t n = 0;
          std::memcpy(&n, raw[s].data() + 65, 8);
          const size_t more = size_t(n < 0 ? -n : n);
          raw[s].resize(need + more);
          if (!from.read(raw[s].data() + need, more, err)) return false;
        }
      }
    }
    constexpr int kParts = 64;
    onAllCores(kParts, [&](int part) {
      ZipCompressor press(std::max(zipLevel, 1));
      std::vector<uint16_t> scratch;
      for (size_t s = size_t(part) * (4096 / kParts); s < size_t(part + 1) * (4096 / kParts); s++) {
        Slot& r = slots[s];
        r = Slot();
        const bool isTile = was && (was->valueMask[s >> 6] >> (s & 63) & 1), isBlock = was && (was->childMask[s >> 6] >> (s & 63) & 1);
        auto keep = [&] {
          if (isTile) r.kind = Slot::Tile, r.tile = tile[s];
          if (isBlock) r.kind = Slot::Block, std::memcpy(r.mask.w, raw[s].data(), 64), r.bytes.swap(raw[s]);
        };
        const int b[3] = {place.o[0] * 16 + int(s >> 8), place.o[1] * 16 + int(s >> 4 & 15), place.o[2] * 16 + int(s & 15)};
        const auto drop = in.drops.blocks.find({b[0], b[1], b[2]});
        const auto mark = marks.find({b[0], b[1], b[2]});
        Values cloud;
        const bool solid = isTile && tile[s] >= 0.999f * full, foggy = !solid && smokes && smoke.block(b[0], b[1], b[2], cloud);
        if (solid || (drop == in.drops.blocks.end() && mark == marks.end() && !foggy)) {
          keep();
          continue;
        }
        Values v;
        LeafMask before{};
        if (isBlock) {
          if (!decode(raw[s], half, zip, v, before)) {
            broken = true;
            return;
          }
        } else {
          v.fill(isTile ? tile[s] : 0);
          if (isTile) std::fill(std::begin(before.w), std::end(before.w), ~uint64_t(0));
        }
        LeafMask now{};
        Values active;
        uint32_t count = 0;
        double sumBefore = 0, sum = 0;
        for (size_t i = 0; i < 512; i++) {
          const bool had = before.w[i >> 6] >> (i & 63) & 1;
          float x = v[i];
          if (had) sumBefore += double(x);
          if (drop != in.drops.blocks.end()) x = std::max(x, (*drop->second)[i] * full);
          if (foggy && cloud[i] > 0) {
            const float more = cloud[i] * kMergedSmoke * full * (1 - std::min(1.f, x / full));
            // In even steps, which makes the file much smaller.
            if (more > 0) x = x > 0 ? x + more : std::round(more / full * 512) / 512 * full;
          }
          if (!had && x < least) continue;
          now.w[i >> 6] |= uint64_t(1) << (i & 63);
          active[count++] = x, sum += double(x);
          r.low = std::min(r.low, x), r.high = std::max(r.high, x);
        }
        if (mark != marks.end())
          for (const int i : mark->second)
            if (!(now.w[i >> 6] >> (i & 63) & 1)) {
              // Values follow the order of the voxels, so this one is put between them.
              size_t before_ = 0;
              for (int k = 0; k < i; k++) before_ += now.w[k >> 6] >> (k & 63) & 1;
              std::copy_backward(active.begin() + std::ptrdiff_t(before_), active.begin() + std::ptrdiff_t(count), active.begin() + std::ptrdiff_t(count) + 1);
              active[before_] = 0, count++, r.low = std::min(r.low, 0.f), r.high = std::max(r.high, 0.f);
              now.w[i >> 6] |= uint64_t(1) << (i & 63);
            }
        if (!count) {
          keep();
          continue;
        }
        uint32_t had = 0;
        for (const uint64_t w : before.w) had += uint32_t(std::popcount(w));
        r.kind = Slot::Block, r.mask = now, r.voxels = int64_t(count) - int64_t(had), r.sum = sum - sumBefore, r.blocks = isBlock ? 0 : 1, r.tiles = isTile ? -1 : 0;
        for (int i = 0; i < 512; i++)
          if (now.w[i >> 6] >> (i & 63) & 1) {
            const int at[3] = {b[0] * 8 + (i >> 6), b[1] * 8 + (i >> 3 & 7), b[2] * 8 + (i & 7)};
            for (int a = 0; a < 3; a++) r.lo[a] = std::min(r.lo[a], at[a]), r.hi[a] = std::max(r.hi[a], at[a]);
          }
        r.bytes.resize(65);
        std::memcpy(r.bytes.data(), now.w, 64), r.bytes[64] = 0;
        encodeValues(active.data(), count, half, zip ? &press : nullptr, r.bytes, scratch);
      }
    });
    if (broken) return err = "the blocks of the volume can't be read again", false;
    Node4Topo topo{};
    for (int a = 0; a < 3; a++) topo.origin[a] = place.o[a] * 128;
    bool any = false;
    for (size_t s = 0; s < 4096; s++) {
      Slot& r = slots[s];
      if (r.kind == Slot::Nothing) continue;
      any = true;
      const uint64_t bit = uint64_t(1) << (s & 63);
      if (r.kind == Slot::Tile) {
        topo.valueMask[s >> 6] |= bit, topo.tileValues.push_back(r.tile);
        continue;
      }
      topo.childMask[s >> 6] |= bit, topo.leafMasks.push_back(r.mask);
      if (!out.buffers.append(r.bytes.data(), r.bytes.size())) return err = out.buffers.error(), false;
      out.stats.activeVoxels += uint64_t(r.voxels), out.stats.leaves += uint64_t(r.blocks), out.stats.tiles += uint64_t(r.tiles), out.stats.sum += r.sum;
      if (r.hi[0] >= r.lo[0]) {
        out.stats.addBox(r.lo[0], r.lo[1], r.lo[2], r.hi[0], r.hi[1], r.hi[2]);
        if (!out.stats.hasValues) out.stats.minV = r.low, out.stats.maxV = r.high, out.stats.hasValues = true;
        out.stats.minV = std::min(out.stats.minV, r.low), out.stats.maxV = std::max(out.stats.maxV, r.high);
      }
    }
    if (!any) continue;
    if (!was) out.stats.nodes4++;
    out.nodes.push_back(std::move(topo));
  }
  g = std::move(out);
  return true;
}

}  // namespace mb
