// Bounds fitting and output-size / memory / time estimation.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "builder.h"
#include "params.h"
#include "threadpool.h"

namespace mb {

// Conservative box (fractal units) containing every voxel that can be non-zero
// for this frame. Returns false if nothing is visible.
bool fitBounds(ThreadPool& pool, const FrameParams& fp, double bmin[3], double bmax[3]);
// Same, on the calling thread only (for fitting many frames in parallel).
bool fitBoundsInline(const FrameParams& fp, double bmin[3], double bmax[3]);

// Voxel size and index range for the given bounds.
bool makeGeometry(const FrameParams& fp, const double bmin[3], const double bmax[3], double maxEdge,
                  VolumeGeometry& geo, std::string& err);

// Volumes smaller than this (largest axis, voxels) render in moments, so no
// trial renders are made for them.
constexpr int kMinEstimateSize = 192;

struct Estimate {
  bool valid = false;
  int trialRes[2] = {0, 0};
  double dimension = 0;  // measured box-counting dimension of the surface
  double leaves = 0, tiles = 0, activeVoxels = 0, nodes4 = 0;
  std::vector<double> gridBytes;
  double fileBytes = 0;
  double iterations = 0, seconds = 0;
  double effectSeconds = 0;  // the part of it for the in-house effects
  double toolPeakBytes = 0, blenderBytes = 0;
  double trialSeconds = 0;
};

// Renders small trial versions of the frame (sized to a few percent of the
// predicted render time) and extrapolates their counts to full size.
Estimate estimateFrame(ThreadPool& pool, const FrameParams& fp, const VolumeGeometry& geo, uint64_t baseMemory,
                       const std::function<void(const std::string&)>& status);

// How much work a frame is compared with others, from a tiny version of it.
double quickCost(ThreadPool& pool, const FrameParams& fp, const VolumeGeometry& geo, int size = 0);

}  // namespace mb
