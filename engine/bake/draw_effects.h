// Draws all effects of a frame, for a bake, and single ones as small files for the live view.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "builder.h"
#include "merge.h"
#include "params.h"
#include "threadpool.h"

namespace mb {

using FindLasting = std::function<std::shared_ptr<const LastingShape>(int from, int to)>;

// What the effects need to know about the fractal at one frame. It is worked out when it is first asked for.
class FractalShape {
 public:
  double lo[3] = {}, hi[3] = {};  // its box, in the units of the file
  // How to find out whether there is something at a point. Called once for each thing that is worked out,
  // because it can mean loading the volume.
  std::function<Filled()> look;

  // Its shape on the whole over some frames, for effects that would jump otherwise. Null: it doesn't move, or that isn't known.
  FindLasting lasting;
  int first = 0, last = 0;  // the animation, for effects that aren't limited to a part of it

  const Surroundings& surface();
  const SolidMap& solid(double inset);

 private:
  std::unique_ptr<Surroundings> surface_;
  std::unique_ptr<SolidMap> solid_;
  double inset_ = 0;
};

// Adds a grid for every effect. markBox keeps the corners of its box, so that all frames of a file cover the same space.
// merge: drips and smoke go there instead.
void drawEffects(const FrameParams& p, FractalShape& shape, bool markBox, bool half, int zipLevel, std::vector<GridOutput>& grids, MergeInput* merge = nullptr);
// The same for a volume that was just built, whose first grid is the fractal.
// `shapes` keeps what it has found out about the animation from one frame to the next.
class ShapesOfBake {
 public:
  ShapesOfBake(ThreadPool& pool, const ParamSet& params, const VolumeGeometry& geo) : pool_(pool), params_(params), geo_(geo) {}
  std::shared_ptr<const LastingShape> find(int from, int to);
  const ParamSet& params() const { return params_; }

 private:
  Cells look(int frame);
  ThreadPool& pool_;
  const ParamSet& params_;
  const VolumeGeometry geo_;
  std::map<std::pair<int, int>, std::shared_ptr<const LastingShape>> found_;
};
// Drips and smoke become part of the density, or grids of their own (see merge_effects). For the first, the density is written
// again, for which this says how much memory it may use and where a temporary file can go.
struct MergeRoom {
  uint64_t memoryLimit = 2000000000ull;
  std::string dir, prefix;
  bool apart = false;  // for an estimate: a grid with only the effects, whose sizes count
};
bool addEffects(const FrameParams& p, const VolumeGeometry& geo, std::vector<GridOutput>& grids, std::string& err, const MergeRoom& room, ShapesOfBake* shapes = nullptr);
std::vector<std::string> effectNames(const FrameParams& p);  // of their own grids, in their order
std::string mergedNames(const FrameParams& p);               // of those that are part of the density, with spaces between them

// The same as a small VDB file in memory.
std::vector<uint8_t> effectsFile(const FrameParams& p, FractalShape& shape);

}  // namespace mb
