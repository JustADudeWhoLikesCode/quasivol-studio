// Finds out about the fractal what the effects need to know, and lets each draw its grid.
#include "draw_effects.h"

#include <algorithm>
#include <cmath>
#include <memory>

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

void drawEffects(const FrameParams& p, FractalShape& shape, bool markBox, bool half, int zipLevel, std::vector<GridOutput>& grids) {
  auto add = [&](int number) -> GridOutput& {
    grids.emplace_back();
    grids.back().number = number;
    return grids.back();
  };
  // Where nothing is drawn, the fractal isn't looked at.
  static const Surroundings none;
  for (const LightningEffect& l : p.lightning)
    drawFlashes(l.settings, l.flashes, shape.lo, shape.hi, markBox, half, zipLevel, add(l.number), l.settings.hidden && !l.flashes.empty() ? &shape.solid(l.settings.inset) : nullptr, l.settings.weights && !l.flashes.empty() ? &shape.surface() : nullptr);
  for (const DripEffect& d : p.drip) drawDrops(d.settings, d.drops, shape.lo, shape.hi, markBox, half, zipLevel, add(d.number), d.drops.empty() ? none : shape.surface());
  for (const SmokeEffect& s : p.smoke) drawSmoke(s.settings, s.breaths, shape.lo, shape.hi, markBox, half, zipLevel, add(s.number), s.breaths.empty() ? none : shape.surface());
}

void addEffects(const FrameParams& p, const VolumeGeometry& geo, bool half, int zipLevel, std::vector<GridOutput>& grids) {
  if (grids.empty() || (p.lightning.empty() && p.drip.empty() && p.smoke.empty())) return;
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
  drawEffects(p, shape, geo.markCorners, half, zipLevel, grids);
}
std::vector<std::string> effectNames(const FrameParams& p) {
  std::vector<std::string> out;
  for (const LightningEffect& l : p.lightning) out.push_back(effectName(EffectKind::Lightning, l.number));
  for (const DripEffect& d : p.drip) out.push_back(effectName(EffectKind::Drip, d.number));
  for (const SmokeEffect& s : p.smoke) out.push_back(effectName(EffectKind::Smoke, s.number));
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
