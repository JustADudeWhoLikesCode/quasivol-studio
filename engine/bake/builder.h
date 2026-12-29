// Sparse volume construction.
//
// Index space: voxel (i,j,k) has its centre at fractal coordinate (i,j,k)*h, so
// the fractal origin is voxel (0,0,0) and the bulb is centred in Blender.
// The volume is produced directly in OpenVDB's tree layout (5-4-3 tree:
// 4096^3 root children -> 128^3 internal nodes -> 8^3 leaves):
//
//  1. scan     one distance-estimate probe per 32^3 brick discards empty space
//  2. evaluate bricks run in parallel; inside each brick, leaves are probed,
//              solid interior blocks are detected from their shells
//              (Mariani-Silver style) and stored as constant tiles, and only
//              surface leaves are evaluated voxel by voxel
//  3. commit   finished 128^3 nodes are encoded (half/float, zlib) and appended
//              in file order, so memory stays small and writing is a copy.
#pragma once

#include <atomic>
#include <climits>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "params.h"
#include "spill.h"
#include "threadpool.h"

namespace mb {

struct VolumeGeometry {
  double h = 0.01;                // voxel size (fractal units)
  int32_t imin[3] = {0, 0, 0};    // inclusive voxel index range
  int32_t imax[3] = {0, 0, 0};
  double bmin[3] = {0, 0, 0};     // fitted bounds (fractal units, informational)
  double bmax[3] = {0, 0, 0};
  bool markCorners = false;       // keep the 8 corner voxels active (value 0), so every frame has the same box
  uint64_t dim(int a) const { return uint64_t(int64_t(imax[a]) - imin[a] + 1); }
  double denseVoxels() const { return double(dim(0)) * double(dim(1)) * double(dim(2)); }
  int maxDim() const;
};

struct LeafMask {
  uint64_t w[8];
};

// Topology of one 128^3 internal node (OpenVDB InternalNode<..., 4>) for one grid.
struct Node4Topo {
  int32_t origin[3];
  uint64_t childMask[64];
  uint64_t valueMask[64];
  std::vector<LeafMask> leafMasks;  // one per child leaf, in offset order
  std::vector<float> tileValues;    // one per active tile, in offset order
};

struct GridStats {
  uint64_t activeVoxels = 0, leaves = 0, tiles = 0, nodes4 = 0;
  int32_t bbmin[3] = {INT32_MAX, INT32_MAX, INT32_MAX};
  int32_t bbmax[3] = {INT32_MIN, INT32_MIN, INT32_MIN};
  double sum = 0;
  float minV = 0, maxV = 0;
  bool hasValues = false;
  void addValue(float v, uint64_t count) {
    if (!hasValues) {
      minV = maxV = v;
      hasValues = true;
    }
    minV = std::min(minV, v);
    maxV = std::max(maxV, v);
    sum += double(v) * double(count);
  }
  void addBox(int32_t x0, int32_t y0, int32_t z0, int32_t x1, int32_t y1, int32_t z1) {
    bbmin[0] = std::min(bbmin[0], x0);
    bbmin[1] = std::min(bbmin[1], y0);
    bbmin[2] = std::min(bbmin[2], z0);
    bbmax[0] = std::max(bbmax[0], x1);
    bbmax[1] = std::max(bbmax[1], y1);
    bbmax[2] = std::max(bbmax[2], z1);
  }
  void merge(const GridStats& o);
};

struct GridOutput {
  GridKind kind = GRID_DENSITY;
  int number = 0;                // of the effect it belongs to
  double voxel = 0;              // voxel size in the file, if it isn't that of the volume
  std::vector<Node4Topo> nodes;  // in OpenVDB file order
  SpillStream buffers;           // the grid's leaf-buffer section, already encoded
  GridStats stats;
  std::string merged;            // names of the effects that are part of it, with spaces between them
  int32_t ownMin[3] = {}, ownMax[3] = {};  // then: the box without them
  std::string name() const { return kind >= GRID_COUNT ? gridName(kind) + (number > 1 ? std::to_string(number) : std::string()) : gridName(kind); }
};

// Answers whether a voxel of a finished grid holds something.
class ActiveVoxels {
 public:
  explicit ActiveVoxels(const GridOutput& g);
  bool operator()(int x, int y, int z) const;

 private:
  static uint64_t place(int x, int y, int z) { return uint64_t((x >> 7) & 0x1fffff) << 42 | uint64_t((y >> 7) & 0x1fffff) << 21 | uint64_t((z >> 7) & 0x1fffff); }
  std::unordered_map<uint64_t, const Node4Topo*> nodes_;
};

// Counters read by the UI thread while a frame is computed.
struct LiveProgress {
  std::atomic<int> phase{0};  // 1 = scan, 2 = evaluate
  std::atomic<uint64_t> nodesTotal{0}, nodesScanned{0};
  std::atomic<uint64_t> bricksTotal{0}, bricksActive{0}, bricksDone{0};
  std::atomic<uint64_t> samples{0}, iterations{0};
  std::atomic<uint64_t> leaves{0}, tiles{0}, activeVoxels{0}, bytesOut{0};
  std::atomic<uint64_t> spilledBytes{0};
  double phaseStart = 0;
};

struct BuildOptions {
  bool measureOnly = false;        // estimate runs: encode but discard data
  uint64_t memoryLimit = 2000000000ull;
  std::string spillDir = ".";
  std::string spillPrefix = "mandelbulb";
  LiveProgress* live = nullptr;
  std::function<void()> tick;      // called ~10x per second from the calling thread
};

struct BuildStats {
  uint64_t nodes = 0, bricksTotal = 0, bricksActive = 0;
  uint64_t samples = 0, iterations = 0;
  double scanSeconds = 0, evalSeconds = 0;
  bool fastPath = false;
};

class VolumeBuilder {
 public:
  explicit VolumeBuilder(ThreadPool& pool) : pool_(pool) {}
  // Returns false if interrupted or on an I/O error (err is set).
  bool build(const FrameParams& fp, const VolumeGeometry& geo, const BuildOptions& opt,
             std::vector<GridOutput>& grids, BuildStats& stats, std::string& err);

 private:
  ThreadPool& pool_;
};

}  // namespace mb
