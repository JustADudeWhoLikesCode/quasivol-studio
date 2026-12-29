// Puts what drips from a fractal and the smoke around it into the grid of the fractal itself, so that every
// program that opens the volume shows them.
#pragma once

#include <cstdint>
#include <string>

#include "builder.h"
#include "effects.h"

namespace mb {

// The usual materials take smoke ten times as thick as its grid says, and a fractal forty times.
constexpr float kMergedSmoke = 0.25f;

struct MergeInput {
  SparseBlocks drops;        // in the voxels of the volume. Its marks become voxels that hold 0
  SparseBlocks smoke;        // in voxels of its own
  double smokeVoxel = 0;     // their size, or 0 without smoke
  double voxel = 1;          // that of the volume, in the units of the file
  double full = 1;           // the density inside the fractal
};

// Writes the grid anew, one node of 128^3 voxels after the other, so that little of it is in memory at once.
// memoryLimit, dir, prefix: as for the bake (see SpillStream). countOnly: only the sizes are wanted.
bool mergeEffects(GridOutput& grid, const MergeInput& in, bool half, bool zip, int zipLevel, uint64_t memoryLimit, const std::string& dir, const std::string& prefix, bool countOnly, std::string& err);

}  // namespace mb
