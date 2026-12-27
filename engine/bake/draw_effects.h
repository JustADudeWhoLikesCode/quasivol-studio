// Draws all effects of a frame, for a bake, and single ones as small files for the live view.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "builder.h"
#include "params.h"

namespace mb {

// What the effects need to know about the fractal at one frame. It is worked out when it is first asked for.
class FractalShape {
 public:
  double lo[3] = {}, hi[3] = {};  // its box, in the units of the file
  // How to find out whether there is something at a point. Called once for each thing that is worked out,
  // because it can mean loading the volume.
  std::function<Filled()> look;

  const Surroundings& surface();
  const SolidMap& solid(double inset);

 private:
  std::unique_ptr<Surroundings> surface_;
  std::unique_ptr<SolidMap> solid_;
  double inset_ = 0;
};

// Adds a grid for every effect. markBox keeps the corners of its box, so that all frames of a file cover the same space.
void drawEffects(const FrameParams& p, FractalShape& shape, bool markBox, bool half, int zipLevel, std::vector<GridOutput>& grids);
// The same for a volume that was just built, whose first grid is the fractal.
void addEffects(const FrameParams& p, const VolumeGeometry& geo, bool half, int zipLevel, std::vector<GridOutput>& grids);
std::vector<std::string> effectNames(const FrameParams& p);  // of the grids, in their order

// The same as a small VDB file in memory.
std::vector<uint8_t> effectsFile(const FrameParams& p, FractalShape& shape);

}  // namespace mb
