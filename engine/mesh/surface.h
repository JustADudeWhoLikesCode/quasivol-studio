// Turns a volume into a mesh: finds the surface, smooths it, takes out loose pieces, and
// leaves out triangles that make no difference.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "../volume/vt_core.h"
#include "mesh.h"

namespace mb {

struct TriMesh {
  std::vector<Vec3f> points;
  std::vector<uint32_t> corners;  // three per triangle, counterclockwise from outside
  size_t found = 0;  // triangles before any were left out
  size_t triangles() const { return corners.size() / 3; }
};

struct SurfaceSettings {
  double cell = 1;    // size of one step, in voxels; 1 or more. Larger steps average what is in them.
  double level = 0.5; // the surface is where the density has this part of its largest value
  double blur = 0;    // of the density first, in cells
  int smooth = 0;     // rounds of smoothing that keep the size
  bool hollows = true;      // fills closed hollows inside, which nobody sees
  double tiny = 0;          // leaves out loose pieces smaller than this, in % of the longest side
  double keep = 100;        // % of the triangles to keep; flat places lose theirs first
  uint64_t most = 80000000; // more triangles than this are an error
  int threads = 1;
};

// Says what it is doing and how far it is, and may throw to stop.
using SurfaceProgress = std::function<void(const char* phase, double fraction)>;

// Points are in voxels of the grid: the middle of voxel (i, j, k) is at (i, j, k).
TriMesh findSurface(const VTGridData& grid, const SurfaceSettings& s, const SurfaceProgress& progress);

std::vector<Vec3f> normalsOf(const TriMesh& s);

}  // namespace mb
