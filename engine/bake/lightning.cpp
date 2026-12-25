// Decides when flashes appear, gives every bolt its form, and draws both into a sparse grid.
#include "lightning.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>

#include "builder.h"
#include "vdb.h"

namespace mb {
namespace {

// Random numbers that are the same on every system. Each is drawn in a statement of its own,
// because the order inside an expression differs between compilers.
struct Dice {
  uint64_t state;
  Dice(uint64_t seed, uint64_t what, uint64_t purpose) : state(seed * 0x9E3779B97F4A7C15ull ^ (what + 1) * 0xD1B54A32D192ED03ull ^ (purpose + 1) * 0xA24BAED4963EE407ull) {}
  double next() {
    uint64_t z = (state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return double((z ^ (z >> 31)) >> 11) * 0x1.0p-53;
  }
  double between(double a, double b) { return a + (b - a) * next(); }
};

struct P3 {
  double x = 0, y = 0, z = 0;
  P3 operator+(const P3& o) const { return {x + o.x, y + o.y, z + o.z}; }
  P3 operator-(const P3& o) const { return {x - o.x, y - o.y, z - o.z}; }
  P3 operator*(double s) const { return {x * s, y * s, z * s}; }
};
double dot(const P3& a, const P3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double length(const P3& a) { return std::sqrt(dot(a, a)); }
P3 unit(const P3& a) {
  const double l = length(a);
  return l > 1e-12 ? a * (1 / l) : P3{0, 0, 1};
}
P3 cross(const P3& a, const P3& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
P3 anyDirection(Dice& d) {
  const double z = d.between(-1, 1), a = d.between(0, 6.283185307179586), r = std::sqrt(1 - z * z);
  return {r * std::cos(a), r * std::sin(a), z};
}
P3 sideways(const P3& axis, Dice& d) { return unit(cross(axis, anyDirection(d))); }

// A straight piece of a bolt. `from` and `to` are its distance from the start along the bolt.
struct Piece {
  P3 a, b;
  double from = 0, to = 0, radius = 0, light = 1;
};

// One arm: `breaks` bends on the way along an axis, each bend with a finer jitter inside.
void addArm(std::vector<Piece>& out, Dice& d, const LightningSettings& s, P3 start, P3 axis, double len, int breaks, int branches, double radius, double light, double before, int depth) {
  const double wander = (1 - std::clamp(s.straightness, 0.0, 1.0)) * len;
  const int n = std::max(1, breaks);
  std::vector<P3> path{start};
  P3 drift;  // how far the bolt has left its axis
  for (int i = 1; i <= n; i++) {
    const double t = double(i) / n, room = 0.24 * wander;
    const P3 side = sideways(axis, d);
    drift = drift * 0.75 + side * (wander * 0.75 / std::sqrt(double(n)) * d.between(0.3, 1));
    if (const double l = length(drift); l > room && l > 0) drift = drift * (room / l);
    path.push_back(start + axis * (len * t) + drift);
  }
  // A bend in the middle of every piece makes it look torn instead of drawn with a ruler.
  std::vector<P3> fine{path[0]};
  for (size_t i = 1; i < path.size(); i++) {
    const double l = length(path[i] - path[i - 1]);
    fine.push_back((path[i] + path[i - 1]) * 0.5 + anyDirection(d) * (0.16 * l * (1 - s.straightness)));
    fine.push_back(path[i]);
  }
  double along = 0, all = 0;
  for (size_t i = 1; i < fine.size(); i++) all += length(fine[i] - fine[i - 1]);
  std::vector<double> at{0};
  for (size_t i = 1; i < fine.size(); i++) {
    const double l = length(fine[i] - fine[i - 1]), next = along + l, thin = 1 - 0.65 * next / std::max(all, 1e-12);
    out.push_back({fine[i - 1], fine[i], before + along, before + next, radius * thin, light});
    at.push_back(along = next);
  }
  // Side arms leave at bends, forward and to the side, shorter and darker than where they come from.
  for (int b = 0; b < branches && fine.size() > 2; b++) {
    const size_t i = 1 + std::min(size_t(d.next() * double(fine.size() - 2)), fine.size() - 3);
    const P3 way = unit(fine[i + 1] - fine[i - 1]), side = sideways(way, d);
    const P3 dir = unit(way + side * d.between(0.5, 1.1));
    const double l = (all - at[i]) * d.between(0.3, 0.75), dim = light * d.between(0.35, 0.65);
    addArm(out, d, s, fine[i], dir, l, std::max(2, int(std::lround(n * l / std::max(len, 1e-12)))), depth ? 0 : branches / 3, radius * 0.6, dim, before + at[i], depth + 1);
  }
}

// Collects voxels in 8^3 blocks; neighbouring flashes add up, pieces of one bolt don't.
class Canvas {
 public:
  explicit Canvas(double voxel) : h_(voxel) {}
  void startFlash() { now_.clear(); }
  void endFlash() {
    for (auto& [key, block] : now_) {
      auto& sum = blocks_[key];
      if (!sum) sum = std::move(block);
      else
        for (int i = 0; i < 512; i++) (*sum)[size_t(i)] += (*block)[size_t(i)];
    }
    now_.clear();
  }
  // Light that is strongest on the line from a to b and fades around it.
  void line(P3 a, P3 b, double radius, double light) {
    a = a * (1 / h_), b = b * (1 / h_);
    const double r = std::max(radius / h_, 0.7), reach = r * 2.2;
    const P3 ab = b - a;
    const double l2 = dot(ab, ab);
    int lo[3], hi[3];
    const double pa[3] = {a.x, a.y, a.z}, pb[3] = {b.x, b.y, b.z};
    for (int k = 0; k < 3; k++) lo[k] = int(std::floor(std::min(pa[k], pb[k]) - reach)), hi[k] = int(std::ceil(std::max(pa[k], pb[k]) + reach));
    for (int bx = lo[0] >> 3; bx <= hi[0] >> 3; bx++)
      for (int by = lo[1] >> 3; by <= hi[1] >> 3; by++)
        for (int bz = lo[2] >> 3; bz <= hi[2] >> 3; bz++) {
          // Blocks the line doesn't come near are left out.
          const P3 mid{bx * 8 + 3.5, by * 8 + 3.5, bz * 8 + 3.5};
          if (away(mid, a, ab, l2) > reach + 6.1) continue;
          std::array<float, 512>* block = nullptr;
          for (int i = 0; i < 512; i++) {
            const P3 p{double(bx * 8 + (i >> 6)), double(by * 8 + (i >> 3 & 7)), double(bz * 8 + (i & 7))};
            const double q = away(p, a, ab, l2) / r;
            if (q > 2.2) continue;
            const float v = float(light * std::exp(-q * q));
            if (!block) block = &at(now_, bx, by, bz);
            float& have = (*block)[size_t(i)];
            have = std::max(have, v);
          }
        }
  }
  void mark(int x, int y, int z) { at(blocks_, x >> 3, y >> 3, z >> 3), marks_.push_back({x, y, z}); }

  // Into the tree of an OpenVDB file: blocks in the order of the file, grouped by node.
  void write(bool half, int zipLevel, GridOutput& out) const {
    std::map<std::array<int, 6>, const std::array<float, 512>*> sorted;  // root (4096), node (128), block (8)
    std::map<std::array<int, 6>, std::array<int, 3>> origins;
    for (const auto& [k, block] : blocks_) {
      const int o[3] = {k[0] * 8, k[1] * 8, k[2] * 8};
      const std::array<int, 6> place{o[0] >> 12, o[1] >> 12, o[2] >> 12, ((o[0] >> 7 & 31) << 10) | ((o[1] >> 7 & 31) << 5) | (o[2] >> 7 & 31), ((o[0] >> 3 & 15) << 8) | ((o[1] >> 3 & 15) << 4) | (o[2] >> 3 & 15), 0};
      sorted[place] = block.get();
      origins[place] = {o[0], o[1], o[2]};
    }
    ZipCompressor zip(std::max(zipLevel, 1));
    std::vector<uint8_t> bytes;
    std::vector<uint16_t> scratch;
    std::array<int, 4> node{};
    out.buffers.configure(false, UINT64_MAX, "", "");
    for (const auto& [place, block] : sorted) {
      const std::array<int, 3>& o = origins[place];
      LeafMask mask{};
      float values[512];
      uint32_t n = 0;
      for (int i = 0; i < 512; i++) {
        const std::array<int, 3> at{o[0] + (i >> 6), o[1] + (i >> 3 & 7), o[2] + (i & 7)};
        const float v = std::min((*block)[size_t(i)], 60000.f);  // the largest a 16-bit number can be is 65504
        if (v <= 1e-3f && std::find(marks_.begin(), marks_.end(), at) == marks_.end()) continue;
        mask.w[i >> 6] |= uint64_t(1) << (i & 63);
        values[n++] = v;
        out.stats.addValue(v, 1);
        out.stats.addBox(at[0], at[1], at[2], at[0], at[1], at[2]);
      }
      if (!n) continue;
      if (const std::array<int, 4> here{place[0], place[1], place[2], place[3]}; out.nodes.empty() || here != node) {
        node = here;
        Node4Topo t{};
        for (int k = 0; k < 3; k++) t.origin[k] = o[size_t(k)] & ~127;
        out.nodes.push_back(std::move(t));
        out.stats.nodes4++;
      }
      Node4Topo& t = out.nodes.back();
      t.childMask[place[4] >> 6] |= uint64_t(1) << (place[4] & 63);
      t.leafMasks.push_back(mask);
      bytes.assign(reinterpret_cast<const uint8_t*>(mask.w), reinterpret_cast<const uint8_t*>(mask.w) + 64);
      bytes.push_back(0);
      encodeValues(values, n, half, zipLevel > 0 ? &zip : nullptr, bytes, scratch);
      out.buffers.append(bytes.data(), bytes.size());
      out.stats.leaves++, out.stats.activeVoxels += n;
    }
  }

 private:
  using Blocks = std::map<std::array<int, 3>, std::unique_ptr<std::array<float, 512>>>;
  static std::array<float, 512>& at(Blocks& b, int x, int y, int z) {
    auto& p = b[{x, y, z}];
    if (!p) p = std::make_unique<std::array<float, 512>>(), p->fill(0);
    return *p;
  }
  static double away(const P3& p, const P3& a, const P3& ab, double l2) {
    const double t = l2 > 0 ? std::clamp(dot(p - a, ab) / l2, 0.0, 1.0) : 0;
    return length(p - (a + ab * t));
  }
  double h_;
  Blocks blocks_, now_;
  std::vector<std::array<int, 3>> marks_;
};

}  // namespace

std::vector<Flash> flashesAt(const LightningSettings& s, int frame, int first, int last) {
  std::vector<Flash> out;
  if (!s.on || s.rate <= 0) return out;
  const int64_t frames = int64_t(std::max(last, first)) - first + 1, count = std::max<int64_t>(1, std::llround(s.rate * double(frames)));
  // Without an animation the flashes are shown fully grown and at their brightest.
  const bool still = frames == 1;
  const double linger = std::max(s.linger, 1.0);
  for (int64_t i = 0; i < count; i++) {
    Dice d(uint64_t(s.seed), uint64_t(i), 0);
    Flash f;
    f.index = int(i);
    const int64_t start = first + std::min(int64_t(d.next() * double(frames)), frames - 1);
    const double light = d.between(std::min(s.minLight, s.maxLight), std::max(s.minLight, s.maxLight));
    f.bolt = s.shape == FlashShape::Bolt || (s.shape == FlashShape::Both && d.next() < 0.5);
    const int64_t age = int64_t(frame) - start;
    if (age < 0) continue;
    // It grows first, then fades.
    const double size = std::max(s.length, 1e-6), steps = f.bolt ? std::max(std::ceil(size / std::max(s.growth, 1e-6) - 1e-9), 1.0) : 1;
    double fade = 1;
    if (!still) {
      const double old = double(age) - (steps - 1);
      if (old >= linger) continue;
      if (old > 0) fade = std::pow(1 - old / linger, 1.5);
      f.grown = float(std::min(1.0, double(age + 1) / steps));
    }
    Dice wink(uint64_t(s.seed), uint64_t(i), uint64_t(1000 + age));
    f.light = float(light * fade * (still ? 1 : 1 - std::clamp(s.flicker, 0.0, 1.0) * wink.next()));
    if (f.light > 0) out.push_back(f);
  }
  return out;
}

void drawFlashes(const LightningSettings& s, const std::vector<Flash>& flashes, const double lo[3], const double hi[3], bool markBox, bool half, int zipLevel, GridOutput& out) {
  const double side = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2], 1e-9});
  const double thick = std::max(s.width, 1e-5) * side / 2, spot = std::max(s.pointSize, 1e-5) * side / 2;
  // Large points don't need small voxels.
  double voxel = side / std::clamp(s.detail, 32, 2048);
  if (std::any_of(flashes.begin(), flashes.end(), [](const Flash& f) { return !f.bolt; })) voxel = std::max(voxel, spot / 32);
  out.kind = GRID_LIGHTNING;
  out.voxel = voxel;

  const P3 middle{(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2}, half_{(hi[0] - lo[0]) / 2, (hi[1] - lo[1]) / 2, (hi[2] - lo[2]) / 2};
  Canvas canvas(voxel);
  for (const Flash& f : flashes) {
    // The form depends only on the number of the flash, so it stays the same while it shines.
    Dice d(uint64_t(s.seed), uint64_t(f.index), 1);
    const P3 out_ = anyDirection(d);
    const double inner = std::clamp(s.hollow, 0.0, 1.0), far = s.area * std::cbrt(d.between(inner * inner * inner, 1));
    const P3 start = middle + P3{out_.x * half_.x, out_.y * half_.y, out_.z * half_.z} * far;
    canvas.startFlash();
    // The light is spread over the way through the flash, so that thick and thin ones look equally bright.
    if (!f.bolt) {
      canvas.line(start, start, spot, f.light / (1.77 * std::max(spot, voxel * 0.7)));
    } else {
      // Along the surface and a little inward: straight through the middle nobody would see it.
      const P3 side_ = sideways(out_, d), axis = unit(side_ + out_ * d.between(-0.7, 0));
      std::vector<Piece> pieces;
      addArm(pieces, d, s, start, axis, s.length * side, std::clamp(s.breaks, 1, 200), std::clamp(s.branches, 0, 60), thick, 1, 0, 0);
      double all = 0;
      for (const Piece& p : pieces) all = std::max(all, p.to);
      const double reached = all * f.grown;
      for (const Piece& p : pieces) {
        if (p.from >= reached) continue;
        const double part = std::min(1.0, (reached - p.from) / std::max(p.to - p.from, 1e-12));
        canvas.line(p.a, p.a + (p.b - p.a) * part, p.radius, f.light * p.light / (1.77 * std::max(thick, voxel * 0.7)));
      }
    }
    canvas.endFlash();
  }
  if (markBox)
    for (int c = 0; c < 8; c++) canvas.mark(int(std::lround((c & 1 ? hi : lo)[0] / voxel)), int(std::lround((c & 2 ? hi : lo)[1] / voxel)), int(std::lround((c & 4 ? hi : lo)[2] / voxel)));
  canvas.write(half, zipLevel, out);
}

std::vector<uint8_t> flashesFile(const LightningSettings& s, const std::vector<Flash>& flashes, const double lo[3], const double hi[3]) {
  std::vector<GridOutput> grids(1);
  drawFlashes(s, flashes, lo, hi, false, true, 0, grids[0]);
  FrameParams p;
  p.zip = false;
  return vdbBytes(grids, VolumeGeometry{}, p);
}

}  // namespace mb
