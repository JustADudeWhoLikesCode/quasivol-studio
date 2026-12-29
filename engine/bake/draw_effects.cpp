// Finds out about the fractal what the effects need to know, and lets each draw its grid.
#include "draw_effects.h"

#include <algorithm>
#include <cmath>
#include <memory>

#include "fractal.h"
#include "vdb.h"

namespace mb {

const Surroundings& FractalShape::surface() {
  if (!surface_) surface_ = std::make_unique<Surroundings>(lo, hi, look());
  return *surface_;
}
const SolidMap& FractalShape::solid(double inset) {
  if (!solid_ || inset != inset_) solid_ = std::make_unique<SolidMap>(lo, hi, inset, look()), inset_ = inset;
  return *solid_;
}

void drawEffects(const FrameParams& p, FractalShape& shape, bool markBox, bool half, int zipLevel, std::vector<GridOutput>& grids, MergeInput* merge) {
  auto add = [&](GridKind kind, int number) -> GridOutput& {
    grids.emplace_back();
    grids.back().kind = kind, grids.back().number = number;
    return grids.back();
  };
  // Where nothing is drawn, the fractal isn't looked at.
  static const Surroundings none;
  for (const LightningEffect& l : p.lightning)
    drawFlashes(l.settings, l.flashes, shape.lo, shape.hi, markBox, half, zipLevel, add(GRID_LIGHTNING, l.number), l.settings.hidden && !l.flashes.empty() ? &shape.solid(l.settings.inset) : nullptr, l.settings.weights && !l.flashes.empty() ? &shape.surface() : nullptr);
  auto ground = [&](const auto& settings, bool nothing) -> std::pair<const Surroundings*, std::shared_ptr<const LastingShape>> {
    if (nothing) return {&none, nullptr};
    return {&shape.surface(), shape.lasting ? settings.part ? shape.lasting(settings.from, settings.to) : shape.lasting(shape.first, shape.last) : nullptr};
  };
  // Into a grid of its own, or to the others that become part of the fractal.
  auto keep = [&](GridKind kind, int number, SparseBlocks& blocks, const Canvas3& c, SparseBlocks* together) {
    if (merge) {
      for (auto& [key, block] : blocks.blocks) {
        auto& have = together->blocks[key];
        if (!have) have = std::move(block);
        else
          for (size_t i = 0; i < 512; i++) (*have)[i] = kind == GRID_SMOKE ? (*have)[i] + (*block)[i] : std::max((*have)[i], (*block)[i]);
      }
      if (markBox) merge->drops.markBox(c.lo, c.hi, merge->voxel);
      return;
    }
    GridOutput& out = add(kind, number);
    out.voxel = c.voxel;
    if (markBox) blocks.markBox(c.lo, c.hi, c.voxel);
    blocks.write(half, zipLevel, out);
  };
  for (const DripEffect& d : p.drip) {
    const auto [now, all] = ground(d.settings, d.drops.empty());
    SparseBlocks blocks;
    Canvas3 c{blocks, merge ? merge->voxel : 0};
    drawDrops(d.settings, d.drops, shape.lo, shape.hi, c, {*now, all.get(), p.frame});
    keep(GRID_DRIP, d.number, blocks, c, merge ? &merge->drops : nullptr);
  }
  if (merge && !p.smoke.empty()) {
    // All of it in the finest voxels that one of them asks for.
    int detail = 32;
    for (const SmokeEffect& s : p.smoke) detail = std::max(detail, std::min(s.settings.detail, 1024));
    merge->smokeVoxel = std::max({shape.hi[0] - shape.lo[0], shape.hi[1] - shape.lo[1], shape.hi[2] - shape.lo[2], 1e-9}) / detail;
  }
  for (const SmokeEffect& s : p.smoke) {
    const auto [now, all] = ground(s.settings, s.breaths.empty());
    SparseBlocks blocks;
    Canvas3 c{blocks, merge ? merge->smokeVoxel : 0};
    drawSmoke(s.settings, s.breaths, shape.lo, shape.hi, c, {*now, all.get(), p.frame});
    keep(GRID_SMOKE, s.number, blocks, c, merge ? &merge->smoke : nullptr);
  }
}

// A small version of a frame: only whether there is something.
Cells ShapesOfBake::look(int frame) {
  const FrameParams p = params_.evaluate(frame);
  double lo[3], hi[3];
  for (int a = 0; a < 3; ++a) lo[a] = geo_.imin[a] * geo_.h * p.scale, hi[a] = geo_.imax[a] * geo_.h * p.scale;
  Cells c(lo, hi);
  const FractalSetup setup = FractalSetup::from(p, geo_.h);
  std::vector<std::unique_ptr<Evaluator>> evals(size_t(pool_.size()));
  parallelFor(pool_, size_t(c.n[0] - 2), 1, [&](size_t from, size_t to, int worker) {
    auto& eval = evals[size_t(worker)];
    if (!eval) eval = std::make_unique<Evaluator>(setup);
    const size_t n = size_t(c.n[2]);
    std::vector<double> x(n), y(n), z(n);
    std::vector<Sample> s(n);
    for (size_t i = from + 1; i < to + 1; ++i)
      for (int j = 1; j < c.n[1] - 1; ++j) {
        for (size_t k = 0; k < n; ++k) {
          const P3 q = c.middle(int(i), j, int(k)) * (1 / p.scale);
          x[k] = q.x, y[k] = q.y, z[k] = q.z;
        }
        eval->eval(x.data(), y.data(), z.data(), int(n), s.data());
        for (size_t k = 1; k + 1 < n; ++k) c.in[c.at(int(i), j, int(k))] = s[k].density > 0.001f;
      }
  });
  return c;
}
std::shared_ptr<const LastingShape> ShapesOfBake::find(int from, int to) {
  if (const auto i = found_.find({from, to}); i != found_.end()) return i->second;
  // Whether it moves at all, apart from its effects.
  bool moves = false;
  FrameParams first;
  for (const int f : LastingShape::framesOf(from, to)) {
    FrameParams p = params_.evaluate(f);
    p.frame = 0, p.lightning.clear(), p.drip.clear(), p.smoke.clear();
    if (f == from) first = p;
    else moves |= !(p == first);
  }
  return found_[{from, to}] = moves ? LastingShape::of(from, to, [&](int f) { return look(f); }) : nullptr;
}

bool addEffects(const FrameParams& p, const VolumeGeometry& geo, std::vector<GridOutput>& grids, std::string& err, const MergeRoom& room, ShapesOfBake* shapes) {
  if (grids.empty() || (p.lightning.empty() && p.drip.empty() && p.smoke.empty())) return true;
  // The box and the solid part come from the finished grid, as they do in the live view.
  const double voxel = geo.h * p.scale;
  FractalShape shape;
  const bool any = grids[0].stats.activeVoxels > (geo.markCorners ? 8u : 0u);
  const int32_t *a0 = any ? grids[0].stats.bbmin : geo.imin, *a1 = any ? grids[0].stats.bbmax : geo.imax;
  for (int a = 0; a < 3; ++a) shape.lo[a] = a0[a] * voxel, shape.hi[a] = a1[a] * voxel;
  grids.reserve(grids.size() + p.lightning.size() + p.drip.size() + p.smoke.size());  // `has` looks at the first one
  const ActiveVoxels has(grids[0]);
  const bool marked = geo.markCorners;
  shape.look = [&]() -> Filled { return [&](const double q[3]) {
    int v[3];
    bool corner = marked;
    for (int a = 0; a < 3; ++a) v[a] = int(std::lround(q[a] / voxel)), corner &= v[a] == geo.imin[a] || v[a] == geo.imax[a];
    return !corner && has(v[0], v[1], v[2]);
  }; };
  if (shapes) {
    shape.first = shapes->params().frameStart(), shape.last = shapes->params().frameEnd();
    shape.lasting = [shapes](int from, int to) { return shapes->find(from, to); };
  }
  const std::string merged = mergedNames(p);
  MergeInput into;
  into.voxel = voxel, into.full = p.densityScale;
  drawEffects(p, shape, geo.markCorners, p.half, p.zip ? p.zipLevel : 0, grids, merged.empty() ? nullptr : &into);
  if (merged.empty()) return true;
  GridOutput& main = *std::find_if(grids.begin(), grids.end(), [](const GridOutput& g) { return g.kind == GRID_DENSITY; });
  // The next frame may have some, so it is noted in each of them.
  int32_t own[2][3];
  for (int a = 0; a < 3; ++a) own[0][a] = a0[a], own[1][a] = a1[a];
  if (!into.drops.blocks.empty() || !into.smoke.blocks.empty()) {
    if (room.apart) {  // an estimate: only what comes to it
      GridOutput alone;
      alone.kind = GRID_DENSITY;
      alone.buffers.configure(true, 0, "", "");
      if (!mergeEffects(alone, into, p.half, p.zip, p.zipLevel, room.memoryLimit, room.dir, room.prefix, true, err)) return false;
      grids.push_back(std::move(alone));
      return true;
    }
    if (!mergeEffects(main, into, p.half, p.zip, p.zipLevel, room.memoryLimit, room.dir, room.prefix, false, err)) return false;
  }
  main.merged = merged;
  for (int a = 0; a < 3; ++a) main.ownMin[a] = own[0][a], main.ownMax[a] = own[1][a];
  return true;
}
std::vector<std::string> effectNames(const FrameParams& p) {
  std::vector<std::string> out;
  for (const LightningEffect& l : p.lightning) out.push_back(effectName(EffectKind::Lightning, l.number));
  if (p.merges()) return out;
  for (const DripEffect& d : p.drip) out.push_back(effectName(EffectKind::Drip, d.number));
  for (const SmokeEffect& s : p.smoke) out.push_back(effectName(EffectKind::Smoke, s.number));
  return out;
}

std::string mergedNames(const FrameParams& p) {
  std::string out;
  if (!p.merges()) return out;
  for (const DripEffect& d : p.drip) out += (out.empty() ? "" : " ") + effectName(EffectKind::Drip, d.number);
  for (const SmokeEffect& s : p.smoke) out += (out.empty() ? "" : " ") + effectName(EffectKind::Smoke, s.number);
  return out;
}

std::vector<uint8_t> effectsFile(const FrameParams& p, FractalShape& shape) {
  std::vector<GridOutput> grids;
  drawEffects(p, shape, false, true, 0, grids);
  FrameParams plain;
  plain.zip = false;
  return vdbBytes(grids, VolumeGeometry{}, plain);
}

}  // namespace mb
