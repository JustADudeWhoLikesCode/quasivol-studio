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

P3 inside(const SolidMap* solid, const P3& p) {
  if (!solid) return p;
  double q[3] = {p.x, p.y, p.z};
  solid->pullIn(q);
  return {q[0], q[1], q[2]};
}

// One arm: `breaks` bends on the way along an axis, each bend with a finer jitter inside.
void addArm(std::vector<Piece>& out, Dice& d, const LightningSettings& s, P3 start, P3 axis, double len, int breaks, int branches, double radius, double light, double before, int depth, const SolidMap* solid) {
  const double wander = (1 - std::clamp(s.straightness, 0.0, 1.0)) * len;
  const int n = std::max(1, breaks);
  std::vector<P3> path{start};
  P3 drift;  // how far the bolt has left its axis
  for (int i = 1; i <= n; i++) {
    const double t = double(i) / n, room = 0.24 * wander;
    const P3 side = sideways(axis, d);
    drift = drift * 0.75 + side * (wander * 0.75 / std::sqrt(double(n)) * d.between(0.3, 1));
    if (const double l = length(drift); l > room && l > 0) drift = drift * (room / l);
    path.push_back(inside(solid, start + axis * (len * t) + drift));
  }
  // A bend in the middle of every piece makes it look torn instead of drawn with a ruler.
  std::vector<P3> fine{path[0]};
  for (size_t i = 1; i < path.size(); i++) {
    const double l = length(path[i] - path[i - 1]);
    fine.push_back(inside(solid, (path[i] + path[i - 1]) * 0.5 + anyDirection(d) * (0.16 * l * (1 - s.straightness))));
    fine.push_back(path[i]);
  }
  double along = 0, all = 0;
  for (size_t i = 1; i < fine.size(); i++) all += length(fine[i] - fine[i - 1]);
  std::vector<double> at{0};
  for (size_t i = 1; i < fine.size(); i++) {
    const double l = length(fine[i] - fine[i - 1]), next = along + l, thin = 1 - std::clamp(s.taper, 0.0, 1.0) * next / std::max(all, 1e-12);
    out.push_back({fine[i - 1], fine[i], before + along, before + next, radius * thin, light});
    at.push_back(along = next);
  }
  // Side arms leave at bends, forward and to the side, shorter and darker than where they come from.
  for (int b = 0; b < branches && fine.size() > 2; b++) {
    const size_t i = 1 + std::min(size_t(d.next() * double(fine.size() - 2)), fine.size() - 3);
    const P3 way = unit(fine[i + 1] - fine[i - 1]), side = sideways(way, d);
    const P3 dir = unit(way + side * d.between(0.5, 1.1));
    const double l = (all - at[i]) * d.between(0.3, 0.75), dim = light * d.between(0.35, 0.65);
    addArm(out, d, s, fine[i], dir, l, std::max(2, int(std::lround(n * l / std::max(len, 1e-12)))), depth ? 0 : branches / 3, radius * 0.6, dim, before + at[i], depth + 1, solid);
  }
}

// Collects voxels in 8^3 blocks; neighbouring flashes add up, pieces of one bolt don't.
class Canvas {
 public:
  Canvas(double voxel, const SolidMap* solid) : h_(voxel), solid_(solid) {}
  void startFlash() { now_.clear(); }
  void endFlash() {
    for (auto& [key, block] : now_) {
      auto& sum = out.blocks[key];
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
            double v = light * std::exp(-q * q);
            if (solid_) {
              // Hidden: nothing shines outside the allowed space, with a soft edge.
              const double w[3] = {p.x * h_, p.y * h_, p.z * h_};
              v *= std::max(0.0, 1 - solid_->outside(w) / solid_->cell());
              if (v <= 0) continue;
            }
            if (!block) block = &SparseBlocks::in(now_, bx, by, bz);
            float& have = (*block)[size_t(i)];
            have = std::max(have, float(v));
          }
        }
  }
  SparseBlocks out;

 private:
  static double away(const P3& p, const P3& a, const P3& ab, double l2) {
    const double t = l2 > 0 ? std::clamp(dot(p - a, ab) / l2, 0.0, 1.0) : 0;
    return length(p - (a + ab * t));
  }
  double h_;
  const SolidMap* solid_;
  SparseBlocks::Blocks now_;
};

}  // namespace

// Marks the solid cells, measures how deep each is, and from that how far it is to the part that is deep enough.
SolidMap::SolidMap(const double lo[3], const double hi[3], double inset, const std::function<bool(const double p[3])>& filled) {
  const double side = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2], 1e-9});
  cell_ = side / 128;
  // One empty cell all around, so that the sides of the box count as surface.
  for (int a = 0; a < 3; a++) n_[a] = std::max(1, int(std::ceil((hi[a] - lo[a]) / cell_ - 1e-6))) + 2, lo_[a] = lo[a] - 0.5 * cell_;
  std::vector<float> deep(size_t(n_[0]) * size_t(n_[1]) * size_t(n_[2]), 0);
  for (int x = 1; x < n_[0] - 1; x++)
    for (int y = 1; y < n_[1] - 1; y++)
      for (int z = 1; z < n_[2] - 1; z++) {
        const double p[3] = {lo_[0] + x * cell_, lo_[1] + y * cell_, lo_[2] + z * cell_};
        if (filled(p)) deep[at(x, y, z)] = 1e12f;
      }
  distances(deep, n_);
  const double deepest = double(*std::max_element(deep.begin(), deep.end()));
  if (deepest <= 0) return;
  empty_ = false;
  // At least two cells: gaps finer than a cell are not seen here, and nothing should shine out of them.
  const float need = float(std::min(std::max(inset * side / cell_, 2.0), 0.8 * deepest));
  away_.resize(deep.size());
  for (size_t i = 0; i < deep.size(); i++) away_[i] = deep[i] >= need ? 0 : 1e12f;
  distances(away_, n_);
}
double SolidMap::outside(const double p[3]) const {
  // Between the middles of eight cells.
  int i[3];
  double f[3];
  for (int a = 0; a < 3; a++) {
    const double g = std::clamp((p[a] - lo_[a]) / cell_, 0.0, n_[a] - 1.0);
    i[a] = std::min(int(g), n_[a] - 2), f[a] = g - i[a];
  }
  double sum = 0;
  for (int c = 0; c < 8; c++) {
    const int x = c & 1, y = c >> 1 & 1, z = c >> 2;
    sum += (x ? f[0] : 1 - f[0]) * (y ? f[1] : 1 - f[1]) * (z ? f[2] : 1 - f[2]) * double(away_[at(i[0] + x, i[1] + y, i[2] + z)]);
  }
  return sum * cell_;
}
void SolidMap::pullIn(double p[3]) const {
  // Down the slope of the distance. Between two equally near places a few more steps are needed.
  for (int tries = 0; tries < 16; tries++) {
    const double d = outside(p);
    if (d < 0.05 * cell_) return;
    double slope[3], l = 0;
    for (int a = 0; a < 3; a++) {
      double q[3] = {p[0], p[1], p[2]};
      q[a] += 0.5 * cell_;
      slope[a] = outside(q);
      q[a] -= cell_;
      slope[a] -= outside(q), l += slope[a] * slope[a];
    }
    l = std::sqrt(l);
    if (l < 0.2 * cell_) break;
    for (int a = 0; a < 3; a++) p[a] -= slope[a] / l * d;
  }
  if (outside(p) < cell_) return;
  // Stuck: look at every cell.
  double best = 1e300, to[3] = {p[0], p[1], p[2]};
  for (int x = 0; x < n_[0]; x++)
    for (int y = 0; y < n_[1]; y++)
      for (int z = 0; z < n_[2]; z++) {
        if (away_[at(x, y, z)] > 0) continue;
        const double q[3] = {lo_[0] + x * cell_, lo_[1] + y * cell_, lo_[2] + z * cell_};
        const double d = (q[0] - p[0]) * (q[0] - p[0]) + (q[1] - p[1]) * (q[1] - p[1]) + (q[2] - p[2]) * (q[2] - p[2]);
        if (d < best) best = d, std::copy(q, q + 3, to);
      }
  std::copy(to, to + 3, p);
}

// Every flash has its own dice, so its start and brightness are the same whichever frame is asked for.
std::vector<Flash> flashesAt(const Track<LightningSettings>& track, int frame, int first, int last) {
  std::vector<Flash> out;
  const LightningSettings& now = track.at(frame);
  if (!now.on || (!track.moves() && now.rate <= 0)) return out;
  // Without an animation the flashes are shown fully grown and at their brightest.
  const bool still = last <= first;
  if (now.part) {
    if (frame < now.from || frame > now.to) return out;
    first = now.from, last = now.to;
  }
  const int64_t frames = int64_t(std::max(last, first)) - first + 1;
  // How many flashes have begun by a frame, if their rate changes.
  auto begun = [&](int64_t f) {
    const int64_t i = f - track.first, n = int64_t(track.sum.size());
    return i < 0 ? double(i + 1) * track.of.front().rate : i < n ? track.sum[size_t(i)] : track.sum.back() + double(i - n + 1) * track.of.back().rate;
  };
  const double before = track.moves() ? begun(int64_t(first) - 1) : 0, all = track.moves() ? begun(std::max(last, first)) - before : now.rate * double(frames);
  if (all <= 0) return out;
  const int64_t count = std::max<int64_t>(1, std::llround(all));
  for (int64_t i = 0; i < count; i++) {
    Dice d(uint64_t(now.seed), uint64_t(i), 0);
    Flash f;
    f.index = int(i);
    const double when = d.next();
    int64_t start = first;
    if (track.moves()) {
      int64_t lo = first, hi = std::max(last, first);
      while (lo < hi) {
        const int64_t mid = lo + (hi - lo) / 2;
        if (begun(mid) - before > when * all) hi = mid;
        else lo = mid + 1;
      }
      start = lo;
    }
    f.look = track.at(int(start));
    const LightningSettings& s = f.look;
    const double linger = std::max(s.linger, 1.0);
    const double light = d.between(std::min(s.minLight, s.maxLight), std::max(s.minLight, s.maxLight));
    f.bolt = s.shape == FlashShape::Bolt || (s.shape == FlashShape::Both && d.next() < 0.5);
    // It grows first, then fades.
    const double size = std::max(s.length, 1e-6), steps = f.bolt ? std::max(std::ceil(size / std::max(s.growth, 1e-6) - 1e-9), 1.0) : 1;
    // In a part of the animation, flashes start early enough to be gone at its end.
    const int64_t room = s.part ? std::max<int64_t>(1, frames - int64_t(std::ceil(steps - 1 + linger)) + 1) : frames;
    if (track.moves()) start = std::min(start, first + room - 1);
    else start = first + std::min(int64_t(when * double(room)), room - 1);
    const int64_t age = still ? 0 : int64_t(frame) - start;
    if (age < 0) continue;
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

// Gives each flash its place and form, and draws as much of it as has grown.
void drawFlashes(const LightningSettings& now, const std::vector<Flash>& flashes, const double lo[3], const double hi[3], bool markBox, bool half, int zipLevel, GridOutput& out, const SolidMap* solid, const Surroundings* surface) {
  if (solid && solid->empty()) solid = nullptr;
  const double side = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2], 1e-9});
  // Large points don't need small voxels.
  double voxel = side / std::clamp(now.detail, 32, 2048);
  double spot = 1e300;
  for (const Flash& f : flashes)
    if (!f.bolt) spot = std::min(spot, std::max(f.look.pointSize, 1e-5) * side / 2);
  if (spot < 1e300) voxel = std::max(voxel, spot / 32);
  out.kind = GRID_LIGHTNING;
  out.voxel = voxel;

  const P3 middle{(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2}, half_{(hi[0] - lo[0]) / 2, (hi[1] - lo[1]) / 2, (hi[2] - lo[2]) / 2};
  Canvas canvas(voxel, solid);
  for (const Flash& f : flashes) {
    const LightningSettings& s = f.look;
    const double thick = std::max(s.width, 1e-5) * side / 2, spot = std::max(s.pointSize, 1e-5) * side / 2;
    // The form depends only on the number of the flash, so it stays the same while it shines.
    Dice d(uint64_t(s.seed), uint64_t(f.index), 1);
    P3 out_ = anyDirection(d);
    const double inner = std::clamp(s.hollow, 0.0, 1.0), far = s.area * std::cbrt(d.between(inner * inner * inner, 1));
    P3 start = middle + P3{out_.x * half_.x, out_.y * half_.y, out_.z * half_.z} * far;
    if (s.weights && surface) {
      if (surface->empty() || !surface->pick(Dice(uint64_t(s.seed), uint64_t(f.index), 2), s.weights, start)) continue;
      // A little above it, or half of the light would be inside.
      out_ = surface->outward(start, 3 * surface->cell());
      start = start + out_ * std::max(surface->cell(), f.bolt ? thick : 0);
    }
    start = inside(solid, start);
    canvas.startFlash();
    // The light is spread over the way through the flash, so that thick and thin ones look equally bright.
    if (!f.bolt) {
      canvas.line(start, start, spot, f.light / (1.77 * std::max(spot, voxel * 0.7)));
    } else {
      // Along the surface and a little inward: straight through the middle nobody would see it.
      const P3 side_ = sideways(out_, d), axis = unit(side_ + out_ * d.between(-0.7, 0));
      std::vector<Piece> pieces;
      addArm(pieces, d, s, start, axis, s.length * side, std::clamp(s.breaks, 1, 200), std::clamp(s.branches, 0, 60), thick, 1, 0, 0, solid);
      double all = 0;
      for (const Piece& p : pieces) all = std::max(all, p.to);
      const double reached = all * f.grown;
      for (const Piece& p : pieces) {
        if (p.from >= reached) continue;
        const double part = std::min(1.0, (reached - p.from) / std::max(p.to - p.from, 1e-12));
        // Where a bolt is thinner than a voxel, less light stands for less thickness.
        const double drawn = std::max(p.radius, voxel * 0.7), light = f.light * p.light * (p.radius / thick) / (1.77 * drawn);
        if (light > 0) canvas.line(p.a, p.a + (p.b - p.a) * part, p.radius, light);
      }
    }
    canvas.endFlash();
  }
  if (markBox) canvas.out.markBox(lo, hi, voxel);
  canvas.out.write(half, zipLevel, out);
}

}  // namespace mb
