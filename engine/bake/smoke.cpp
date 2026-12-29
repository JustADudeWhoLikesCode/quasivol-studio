// Lets puffs leave the surface, moves them with a little turbulence, and adds them up in a sparse grid.
#include "smoke.h"

#include "builder.h"

namespace mb {

std::vector<Breath> breathsAt(const Track<SmokeSettings>& track, int frame, int first, int last) {
  std::vector<Breath> out;
  const SmokeSettings& now = track.at(frame);
  if (!now.on || now.sources <= 0) return out;
  // Without a part it has been smoking forever, so that the first frame already shows it.
  if (now.part && frame < now.from) return out;
  constexpr double drag = 0.02;  // the air slows it down
  constexpr int kLongest = 600;  // frames that a puff is followed
  // Slow smoke needs fewer puffs to look unbroken. Counted from frame 0, so that the same ones are there in every frame.
  double slowest = 1e300, thinnest = 1e300;
  for (const SmokeSettings& s : track.of) slowest = std::min(slowest, 0.3 * s.size / std::max(s.speed * (1 + s.rise), 1e-9)), thinnest = std::min(thinnest, 0.5 / std::max(s.dissolve, 1e-9));
  const int step = std::clamp(int(std::min(slowest, thinnest / 6)), 1, 12);
  int missed = 0;
  for (int born = frame - ((frame % step) + step) % step; frame - born <= kLongest && missed < 3; born -= step) {
    if (now.part && born < now.from) break;
    if (now.part && born > now.to) continue;
    const SmokeSettings& s = track.at(born);
    const double age = frame - born, left = std::exp(-std::max(s.dissolve, 0.0) * 1.2 * age);
    const double fresh = std::min(1.0, (age + 1) / (step + 2.0)), wide = s.size * (1 + std::max(s.growth, 0.0) * 0.07 * age);
    // Wider puffs hold the same amount, so they are thinner. Those that leave close together share it.
    const double thick = s.amount * left * fresh * std::pow(s.size / std::max(wide, 1e-9), 1.3) * std::clamp(2.2 * s.speed * step / std::max(s.size, 1e-9), 0.05, 1.0);
    if (left < 0.012 || thick <= 1e-5) {
      missed += left < 0.012;
      continue;
    }
    Breath b;
    b.born = born, b.age = float(age);
    b.gone = float(s.speed * (1 - std::exp(-drag * age)) / drag), b.risen = float(s.speed * s.rise * age);
    b.width = float(wide), b.amount = float(thick);
    out.push_back(b);
  }
  return out;
}

void drawSmoke(const SmokeSettings& s, const std::vector<Breath>& breaths, const double lo[3], const double hi[3], bool markBox, bool half, int zipLevel, GridOutput& out, const Ground& ground) {
  const Surroundings &surface = ground.now, &shape = ground.shape();  // the places are found on the lasting shape
  const double side = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2], 1e-9}), voxel = side / std::clamp(s.detail, 32, 1024), extra = std::max(0.0, s.extend) * side;
  out.kind = GRID_SMOKE;
  out.voxel = voxel;
  double l[3], h[3];
  for (int a = 0; a < 3; a++) l[a] = lo[a] - extra, h[a] = hi[a] + extra;
  SparseBlocks grid;

  struct Puff {
    P3 at;        // in voxels
    double r, light;
  };
  const uint32_t noise = uint32_t(s.seed) * 7919u;
  const int sources = surface.empty() ? 0 : int(std::ceil(std::min(s.sources, 5000.0) - 1e-9));
  std::vector<std::vector<Puff>> made(static_cast<size_t>(sources));
  if (P3 any; s.weights && sources) shape.pick(Dice(1, 1, 1), s.weights, any);  // finds the surface once, before many threads ask for it
  onAllCores(sources, [&](int i) {
    Dice d(uint64_t(s.seed), uint64_t(i), 30);
    P3 p;
    for (int a = 0; a < 3; a++) p[a] = d.between(lo[a], hi[a]);
    const double faster = d.between(0.65, 1.35), larger = d.between(0.7, 1.3), late = d.next(), part = std::min(1.0, s.sources - i);
    if (!s.weights) p = shape.onSurface(p);
    else if (!shape.pick(Dice(uint64_t(s.seed), uint64_t(i), 31), s.weights, p)) return;
    // The way out: that of the surface around, so that a rough one doesn't send it back in.
    const P3 out_ = unit(shape.outward(p, 5 * shape.cell()) + shape.outward(p, 2 * shape.cell()) * 0.5);
    double there = 1;
    if (ground.all) p = ground.all->settle(surface, p, there);
    if (there <= 0) return;
    for (const Breath& b : breaths) {
      Dice own(uint64_t(s.seed), uint64_t(i), uint64_t(1000000 + int64_t(b.born)));
      const double age = b.age + late, torn = s.noise * side * 0.16 * smoothStep(age / 40);
      P3 q = p + out_ * (b.gone * faster * side);
      q.z += b.risen * faster * side;
      const P3 w = q * (1 / (side * std::max(s.grain, 1e-3) * 2.4));
      const double flow = double(b.born) * 0.035;  // the air changes while the smoke goes on
      P3 push;
      for (int a = 0; a < 3; a++) push[a] = 2 * smoothNoise(w + P3{flow + 31.7 * a, 17.3 * a, flow}, noise + 3) - 1;
      for (int a = 0; a < 3; a++) push[a] += 0.35 * own.between(-1, 1);
      q = q + push * torn;
      const double r = std::max(b.width * larger * side / 2 / voxel, 1.2);
      made[size_t(i)].push_back({q * (1 / voxel), r, b.amount * part * there});
    }
  });
  // Bricks of 32^3 voxels, each with the puffs that reach into it.
  std::map<std::array<int, 3>, std::vector<Puff>> bricks;
  for (const auto& list : made)
    for (const Puff& p : list) {
      int a0[3], a1[3];
      bool in = true;
      for (int a = 0; a < 3; a++) {
        a0[a] = int(std::floor(std::max(p.at[a] - p.r, l[a] / voxel))) >> 5, a1[a] = int(std::ceil(std::min(p.at[a] + p.r, h[a] / voxel))) >> 5;
        in &= a0[a] <= a1[a] && p.at[a] + p.r >= l[a] / voxel && p.at[a] - p.r <= h[a] / voxel;
      }
      if (!in) continue;
      for (int x = a0[0]; x <= a1[0]; x++)
        for (int y = a0[1]; y <= a1[1]; y++)
          for (int z = a0[2]; z <= a1[2]; z++) bricks[{x, y, z}].push_back(p);
    }
  std::vector<std::pair<std::array<int, 3>, const std::vector<Puff>*>> list;
  for (const auto& [k, v] : bricks) list.push_back({k, &v});
  std::vector<SparseBlocks::Blocks> parts(list.size());
  const double time = breaths.empty() ? 0 : breaths.front().born + breaths.front().age, tear = 1 / (side * std::max(s.grain, 1e-3)), strength = std::clamp(s.noise, 0.0, 1.0);
  onAllCores(int(list.size()), [&](int n) {
    const auto& [k, puffs] = list[size_t(n)];
    std::vector<float> sum(32768, 0);
    const int o[3] = {k[0] * 32, k[1] * 32, k[2] * 32};
    for (const Puff& p : *puffs) {
      int a0[3], a1[3];
      for (int a = 0; a < 3; a++) a0[a] = std::max(0, int(std::ceil(p.at[a] - p.r)) - o[a]), a1[a] = std::min(31, int(std::floor(p.at[a] + p.r)) - o[a]);
      const float rr = float(1 / (p.r * p.r)), light = float(p.light);
      for (int x = a0[0]; x <= a1[0]; x++)
        for (int y = a0[1]; y <= a1[1]; y++) {
          const float dx = float(x + o[0] - p.at.x), dy = float(y + o[1] - p.at.y), xy = 1 - (dx * dx + dy * dy) * rr;
          if (xy <= 0) continue;
          float* row = &sum[size_t(x) << 10 | size_t(y) << 5];
          const float z0 = float(o[2] - p.at.z);
          for (int z = a0[2]; z <= a1[2]; z++) {
            const float dz = z0 + float(z), q = std::max(0.f, xy - dz * dz * rr);
            row[z] += light * q * q;
          }
        }
    }
    for (int i = 0; i < 32768; i++) {
      double v = sum[size_t(i)];
      if (v <= 1e-3) continue;
      const int x = o[0] + (i >> 10), y = o[1] + (i >> 5 & 31), z = o[2] + (i & 31);
      const P3 p{x * voxel, y * voxel, z * voxel};
      double edge = 1e300;
      for (int a = 0; a < 3; a++) edge = std::min(edge, std::min(p[a] - l[a], h[a] - p[a]));
      v *= smoothStep(edge / (0.2 * extra + 2 * voxel));
      if (v <= 1e-3 || surface.distance(p) < -2.5 * surface.cell()) continue;
      if (strength > 0) {
        // Threads instead of clouds: thick where the noise passes its middle.
        const P3 w = p * tear + P3{0, 0, -time * 0.05};
        const double a = smoothNoise(w, noise + 5), b = smoothNoise(w * 2.1 + P3{time * 0.02, 0, 0}, noise + 6), c = smoothNoise(w * 4.3, noise + 7);
        const double thread = 1 - std::fabs(2 * (a * 0.6 + b * 0.28 + c * 0.12) - 1) * 2.6;
        v *= 1 - strength + strength * 2 * smoothStep(thread);
        if (v <= 1e-3) continue;
      }
      SparseBlocks::in(parts[size_t(n)], x >> 3, y >> 3, z >> 3)[size_t((x & 7) << 6 | (y & 7) << 3 | (z & 7))] = float(v);
    }
  });
  // Bricks don't share blocks.
  for (auto& part : parts) grid.blocks.merge(part);
  if (markBox) grid.markBox(l, h, voxel);
  grid.write(half, zipLevel, out);
}

}  // namespace mb
