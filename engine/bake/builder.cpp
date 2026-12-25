// Builds the sparse volume: skips empty space, calculates the bricks near the surface on all
// cores, and hands them to the VDB writer.
#include "builder.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <utility>

#include "common.h"
#include "fractal.h"
#include "vdb.h"

namespace mb {

int VolumeGeometry::maxDim() const { return int(std::max({dim(0), dim(1), dim(2)})); }

// Adds up the counts of two parts of a grid.
void GridStats::merge(const GridStats& o) {
  activeVoxels += o.activeVoxels;
  leaves += o.leaves;
  tiles += o.tiles;
  nodes4 += o.nodes4;
  for (int a = 0; a < 3; ++a) {
    bbmin[a] = std::min(bbmin[a], o.bbmin[a]);
    bbmax[a] = std::max(bbmax[a], o.bbmax[a]);
  }
  if (o.hasValues) {
    if (!hasValues) {
      minV = o.minV;
      maxV = o.maxV;
      hasValues = true;
    } else {
      minV = std::min(minV, o.minV);
      maxV = std::max(maxV, o.maxV);
    }
  }
  sum += o.sum;
}

namespace {

constexpr int kBrickVoxels = 32 * 32 * 32;
enum : uint8_t { L_EMPTY = 0, L_INSIDE = 1, L_MIXED = 2 };

inline int leafIndex(int a, int b, int c) { return (a << 4) | (b << 2) | c; }
inline int cacheIndex(int x, int y, int z) { return (x << 10) | (y << 5) | z; }
inline uint16_t leafSlot(const int32_t g[3]) {
  return uint16_t((((g[0] & 127) >> 3) << 8) | (((g[1] & 127) >> 3) << 4) | ((g[2] & 127) >> 3));
}

// A finished leaf (or solid 8^3 tile) of one brick, for every requested grid.
struct LeafRec {
  uint16_t slot = 0;  // position inside its 128^3 node
  uint8_t tile = 0;
  float tileVal[GRID_COUNT] = {};
  uint32_t off[GRID_COUNT] = {};  // encoded leaf buffer in BrickOut::bytes
  uint32_t len[GRID_COUNT] = {};
  LeafMask mask[GRID_COUNT];
};

struct BrickOut {
  std::vector<LeafRec> recs;
  std::vector<uint8_t> bytes;
  GridStats stats[GRID_COUNT];
  uint64_t leaves = 0, tiles = 0, active = 0;
};

struct WorkerCtx {
  std::unique_ptr<Evaluator> eval;
  std::vector<Sample> cache;   // 32^3 brick-local results
  std::vector<uint8_t> have;   // evaluated flags for `cache`
  std::vector<int> pending;
  std::vector<double> px, py, pz;
  std::vector<Sample> sbuf;
  std::unique_ptr<ZipCompressor> zip;
  std::vector<float> vals[GRID_COUNT];
  std::vector<uint16_t> halfScratch;
  int lo[3] = {0, 0, 0}, hi[3] = {31, 31, 31};  // clip range of the current brick
  uint64_t reportedSamples = 0, reportedIters = 0;
};

struct NodeState {
  int32_t o[3] = {0, 0, 0};
  uint64_t domainMask = 0;  // bricks overlapping the volume bounds
  uint64_t activeMask = 0;  // bricks that survived the scan
  std::atomic<int> remaining{0};
  std::unique_ptr<BrickOut> outs[64];
};

// One frame: finds the bricks near the fractal, evaluates them on all cores, and puts them in the order of the
// file.
class BuildJob {
 public:
  BuildJob(ThreadPool& pool, const FrameParams& fp, const VolumeGeometry& geo, const BuildOptions& opt,
           std::vector<GridOutput>& grids);
  bool run(BuildStats& stats, std::string& err);

 private:
  void setupNodes();
  void scan();
  void evaluate();
  void processBrick(WorkerCtx& W, const NodeState& node, int local, BrickOut& out);
  void processBlock(WorkerCtx& W, const int32_t o[3], int bx, int by, int bz, int S, const uint8_t* state,
                    const uint8_t* partial, BrickOut& out);
  bool shellInside(WorkerCtx& W, const int32_t o[3], int bx, int by, int bz, int S);
  void evalIndices(WorkerCtx& W, const int32_t o[3], const int* idx, int n);
  void evalLeaf(WorkerCtx& W, const int32_t o[3], int bx, int by, int bz);
  void emitTile(WorkerCtx& W, const int32_t o[3], int leaf, BrickOut& out);
  void pushTile(const int32_t g[3], float trapMean, float levelMean, BrickOut& out);
  void emitLeaf(WorkerCtx& W, const int32_t o[3], int leaf, bool partial, BrickOut& out);
  void tryCommit();
  void commitNode(uint32_t ni);
  void flushCounters(WorkerCtx& W);
  // True if the box [g, g+size) holds one of the marked corner voxels.
  bool hasCorner(const int32_t g[3], int size) const {
    if (!geo_.markCorners) return false;
    for (int a = 0; a < 3; ++a) {
      const bool lo = geo_.imin[a] >= g[a] && geo_.imin[a] < g[a] + size;
      const bool hi = geo_.imax[a] >= g[a] && geo_.imax[a] < g[a] + size;
      if (!lo && !hi) return false;
    }
    return true;
  }

  ThreadPool& pool_;
  const FrameParams& fp_;
  const VolumeGeometry& geo_;
  const BuildOptions& opt_;
  std::vector<GridOutput>& grids_;
  std::vector<GridKind> kinds_;
  FractalSetup setup_;
  double h_ = 0, influence_ = 0, safety_ = 0.5, brickHalfDiag_ = 0, leafHalfDiag_ = 0;
  bool needTrap_ = false;

  std::unique_ptr<NodeState[]> nodes_;
  uint32_t numNodes_ = 0;
  struct Task {
    uint32_t node;
    uint8_t local;
  };
  std::vector<Task> tasks_;
  std::vector<std::unique_ptr<WorkerCtx>> workers_;

  std::mutex commitMutex_;
  std::atomic<uint32_t> commitPtr_{0};
  std::vector<int32_t> slotMap_;     // guarded by commitMutex_
  std::vector<uint16_t> occupied_;  // guarded by commitMutex_
  std::atomic<bool> ioFailed_{false};
  std::string ioError_;

  LiveProgress ownLive_;
  LiveProgress* live_;
};

BuildJob::BuildJob(ThreadPool& pool, const FrameParams& fp, const VolumeGeometry& geo, const BuildOptions& opt,
                   std::vector<GridOutput>& grids)
    : pool_(pool), fp_(fp), geo_(geo), opt_(opt), grids_(grids) {
  kinds_ = fp.grids;
  h_ = geo.h;
  setup_ = FractalSetup::from(fp, h_);
  influence_ = influenceDistance(fp, h_);
  safety_ = fp.deSafety;
  brickHalfDiag_ = 15.5 * std::sqrt(3.0) * h_;  // brick centre to its farthest voxel centre
  leafHalfDiag_ = 3.5 * std::sqrt(3.0) * h_;
  needTrap_ = fp.hasGrid(GRID_TRAP);
  live_ = opt.live ? opt.live : &ownLive_;

  grids_.clear();
  grids_.resize(kinds_.size());
  const uint64_t cap = opt.memoryLimit / std::max<size_t>(1, kinds_.size());
  for (size_t gi = 0; gi < kinds_.size(); ++gi) {
    grids_[gi].kind = kinds_[gi];
    grids_[gi].buffers.configure(opt.measureOnly, cap, opt.spillDir,
                                 opt.spillPrefix + "." + gridName(kinds_[gi]));
  }
}

// Divides the box into nodes of 128 voxels, sorted as they come in the file, each with 64 bricks.
void BuildJob::setupNodes() {
  const int32_t n0[3] = {geo_.imin[0] >> 7, geo_.imin[1] >> 7, geo_.imin[2] >> 7};
  const int32_t n1[3] = {geo_.imax[0] >> 7, geo_.imax[1] >> 7, geo_.imax[2] >> 7};
  std::vector<std::array<int32_t, 3>> list;
  for (int32_t X = n0[0]; X <= n1[0]; ++X)
    for (int32_t Y = n0[1]; Y <= n1[1]; ++Y)
      for (int32_t Z = n0[2]; Z <= n1[2]; ++Z) list.push_back({X * 128, Y * 128, Z * 128});
  // OpenVDB file order: root child (4096^3, lexicographic), then offset inside it.
  auto key = [](const std::array<int32_t, 3>& o) {
    return std::array<int32_t, 6>{o[0] >> 12, o[1] >> 12, o[2] >> 12, (o[0] >> 7) & 31, (o[1] >> 7) & 31,
                                  (o[2] >> 7) & 31};
  };
  std::sort(list.begin(), list.end(), [&](const auto& a, const auto& b) { return key(a) < key(b); });

  numNodes_ = uint32_t(list.size());
  nodes_.reset(new NodeState[numNodes_]);
  uint64_t bricks = 0;
  for (uint32_t i = 0; i < numNodes_; ++i) {
    NodeState& n = nodes_[i];
    for (int a = 0; a < 3; ++a) n.o[a] = list[i][a];
    for (int local = 0; local < 64; ++local) {
      const int32_t b[3] = {n.o[0] + ((local >> 4) & 3) * 32, n.o[1] + ((local >> 2) & 3) * 32,
                            n.o[2] + (local & 3) * 32};
      bool overlap = true;
      for (int a = 0; a < 3; ++a) overlap &= b[a] <= geo_.imax[a] && b[a] + 31 >= geo_.imin[a];
      if (overlap) n.domainMask |= uint64_t(1) << local;
    }
    bricks += uint64_t(std::popcount(n.domainMask));
  }
  live_->nodesTotal = numNodes_;
  live_->bricksTotal = bricks;
}

void BuildJob::flushCounters(WorkerCtx& W) {
  const uint64_t s = W.eval->samples(), it = W.eval->iterations();
  live_->samples.fetch_add(s - W.reportedSamples, std::memory_order_relaxed);
  live_->iterations.fetch_add(it - W.reportedIters, std::memory_order_relaxed);
  W.reportedSamples = s;
  W.reportedIters = it;
}

// Phase 1: one distance-estimate probe per brick discards empty space.
void BuildJob::scan() {
  live_->phase = 1;
  live_->phaseStart = nowSeconds();
  parallelFor(
      pool_, numNodes_, 2,
      [&](size_t b, size_t e, int wi) {
        WorkerCtx& W = *workers_[wi];
        double px[64], py[64], pz[64];
        Sample s[64];
        float d[64];
        int locals[64];
        for (size_t ni = b; ni < e; ++ni) {
          if (g_interrupted.load(std::memory_order_relaxed)) return;
          NodeState& n = nodes_[ni];
          int cnt = 0;
          for (int local = 0; local < 64; ++local) {
            if (!(n.domainMask >> local & 1)) continue;
            px[cnt] = (n.o[0] + ((local >> 4) & 3) * 32 + 15.5) * h_;
            py[cnt] = (n.o[1] + ((local >> 2) & 3) * 32 + 15.5) * h_;
            pz[cnt] = (n.o[2] + (local & 3) * 32 + 15.5) * h_;
            locals[cnt++] = local;
          }
          uint64_t act = 0;
          if (cnt > 0) {
            W.eval->eval(px, py, pz, cnt, s, d);
            for (int i = 0; i < cnt; ++i) {
              const bool inside = s[i].density >= 1.0f;
              const int l = locals[i];
              const int32_t o[3] = {n.o[0] + ((l >> 4) & 3) * 32, n.o[1] + ((l >> 2) & 3) * 32, n.o[2] + (l & 3) * 32};
              if (inside || double(d[i]) * safety_ - brickHalfDiag_ < influence_ || hasCorner(o, 32))
                act |= uint64_t(1) << l;
            }
          }
          n.activeMask = act;
          n.remaining.store(std::popcount(act), std::memory_order_relaxed);
          live_->nodesScanned.fetch_add(1, std::memory_order_relaxed);
        }
        flushCounters(W);
      },
      opt_.tick);

  tasks_.clear();
  for (uint32_t ni = 0; ni < numNodes_; ++ni) {
    uint64_t m = nodes_[ni].activeMask;
    while (m) {
      const int local = std::countr_zero(m);
      m &= m - 1;
      tasks_.push_back(Task{ni, uint8_t(local)});
    }
  }
  live_->bricksActive = tasks_.size();
}

// Phase 2: evaluate bricks in file order on every core; finished nodes are committed in order.
void BuildJob::evaluate() {
  live_->phase = 2;
  live_->phaseStart = nowSeconds();
  slotMap_.assign(4096, -1);
  std::atomic<size_t> next{0};
  pool_.run(
      [&](int wi) {
        WorkerCtx& W = *workers_[wi];
        for (;;) {
          if (g_interrupted.load(std::memory_order_relaxed) || ioFailed_.load(std::memory_order_relaxed)) break;
          const size_t t = next.fetch_add(1, std::memory_order_relaxed);
          if (t >= tasks_.size()) break;
          const Task task = tasks_[t];
          NodeState& node = nodes_[task.node];
          auto out = std::make_unique<BrickOut>();
          processBrick(W, node, task.local, *out);
          flushCounters(W);
          live_->leaves.fetch_add(out->leaves, std::memory_order_relaxed);
          live_->tiles.fetch_add(out->tiles, std::memory_order_relaxed);
          live_->activeVoxels.fetch_add(out->active, std::memory_order_relaxed);
          if (!out->recs.empty()) node.outs[task.local] = std::move(out);
          live_->bricksDone.fetch_add(1, std::memory_order_relaxed);
          if (node.remaining.fetch_sub(1, std::memory_order_acq_rel) == 1) tryCommit();
        }
      },
      opt_.tick);
  if (!g_interrupted.load()) {
    std::lock_guard<std::mutex> lk(commitMutex_);
    uint32_t p = commitPtr_.load();
    while (p < numNodes_ && nodes_[p].remaining.load(std::memory_order_acquire) == 0) commitNode(p++);
    commitPtr_.store(p);
  }
}

// Writes every node that is finished, in order. Whoever gets the lock does it for the others.
void BuildJob::tryCommit() {
  for (;;) {
    {
      std::unique_lock<std::mutex> lk(commitMutex_, std::try_to_lock);
      if (!lk.owns_lock()) return;
      uint32_t p = commitPtr_.load(std::memory_order_relaxed);
      while (p < numNodes_ && nodes_[p].remaining.load(std::memory_order_acquire) == 0) {
        commitNode(p);
        commitPtr_.store(++p, std::memory_order_release);
      }
    }
    // A brick may have completed the head node while we held the lock.
    const uint32_t p = commitPtr_.load(std::memory_order_acquire);
    if (p >= numNodes_ || nodes_[p].remaining.load(std::memory_order_acquire) != 0) return;
  }
}

// Appends one finished 128^3 node to every grid: topology in memory, encoded leaves to the stream.
void BuildJob::commitNode(uint32_t ni) {
  NodeState& n = nodes_[ni];
  bool any = false;
  for (int local = 0; local < 64; ++local) {
    if (!n.outs[local]) continue;
    any = true;
    const auto& recs = n.outs[local]->recs;
    for (size_t r = 0; r < recs.size(); ++r) slotMap_[recs[r].slot] = int32_t((local << 16) | int(r));
  }
  if (!any) return;

  // Occupied slots in file order, so each grid's pass (and the exact
  // reservation of its per-node arrays) only touches what exists.
  occupied_.clear();
  for (int slot = 0; slot < 4096; ++slot)
    if (slotMap_[slot] >= 0) occupied_.push_back(uint16_t(slot));

  for (size_t gi = 0; gi < kinds_.size(); ++gi) {
    GridOutput& go = grids_[gi];
    Node4Topo topo{};
    for (int a = 0; a < 3; ++a) topo.origin[a] = n.o[a];
    size_t nLeaves = 0, nTiles = 0;
    for (const uint16_t slot : occupied_) {
      const int32_t m = slotMap_[slot];
      const LeafRec& rec = n.outs[m >> 16]->recs[m & 0xffff];
      if (rec.tile) ++nTiles;
      else if (rec.len[gi]) ++nLeaves;
    }
    topo.leafMasks.reserve(nLeaves);
    topo.tileValues.reserve(nTiles);
    bool has = false;
    for (const uint16_t slot : occupied_) {
      const int32_t m = slotMap_[slot];
      const BrickOut& bo = *n.outs[m >> 16];
      const LeafRec& rec = bo.recs[m & 0xffff];
      const uint64_t bit = uint64_t(1) << (slot & 63);
      if (rec.tile) {
        topo.valueMask[slot >> 6] |= bit;
        topo.tileValues.push_back(rec.tileVal[gi]);
        has = true;
      } else if (rec.len[gi]) {
        topo.childMask[slot >> 6] |= bit;
        topo.leafMasks.push_back(rec.mask[gi]);
        go.buffers.append(bo.bytes.data() + rec.off[gi], rec.len[gi]);
        live_->bytesOut.fetch_add(rec.len[gi], std::memory_order_relaxed);
        has = true;
      }
    }
    if (has) {
      go.nodes.push_back(std::move(topo));
      go.stats.nodes4++;
    }
    if (go.buffers.failed() && !ioFailed_.exchange(true)) ioError_ = go.buffers.error();
  }
  uint64_t spilled = 0;
  for (auto& go : grids_) spilled += go.buffers.bytesOnDisk();
  live_->spilledBytes.store(spilled, std::memory_order_relaxed);

  for (int local = 0; local < 64; ++local) {
    if (!n.outs[local]) continue;
    for (size_t gi = 0; gi < kinds_.size(); ++gi) grids_[gi].stats.merge(n.outs[local]->stats[gi]);
    for (const LeafRec& rec : n.outs[local]->recs) slotMap_[rec.slot] = -1;
    n.outs[local].reset();
  }
}

// A brick of 32 voxels: a look at the middle of each leaf tells which are empty, solid or in between.
void BuildJob::processBrick(WorkerCtx& W, const NodeState& node, int local, BrickOut& out) {
  const int32_t o[3] = {node.o[0] + ((local >> 4) & 3) * 32, node.o[1] + ((local >> 2) & 3) * 32,
                        node.o[2] + (local & 3) * 32};
  for (int a = 0; a < 3; ++a) {
    W.lo[a] = std::max(0, geo_.imin[a] - o[a]);
    W.hi[a] = std::min(31, geo_.imax[a] - o[a]);
  }
  std::memset(W.have.data(), 0, kBrickVoxels);

  // Probe every leaf centre: empty-space skipping and solid-interior candidates.
  double px[64], py[64], pz[64];
  Sample ps[64];
  float pd[64];
  for (int l = 0; l < 64; ++l) {
    const int a = l >> 4, b = (l >> 2) & 3, c = l & 3;
    px[l] = (o[0] + 8 * a + 3.5) * h_;
    py[l] = (o[1] + 8 * b + 3.5) * h_;
    pz[l] = (o[2] + 8 * c + 3.5) * h_;
  }
  W.eval->eval(px, py, pz, 64, ps, pd);

  uint8_t state[64], partial[64];
  for (int l = 0; l < 64; ++l) {
    const int x0 = 8 * (l >> 4), y0 = 8 * ((l >> 2) & 3), z0 = 8 * (l & 3);
    const bool overlap = x0 <= W.hi[0] && x0 + 7 >= W.lo[0] && y0 <= W.hi[1] && y0 + 7 >= W.lo[1] &&
                         z0 <= W.hi[2] && z0 + 7 >= W.lo[2];
    const bool full = x0 >= W.lo[0] && x0 + 7 <= W.hi[0] && y0 >= W.lo[1] && y0 + 7 <= W.hi[1] &&
                      z0 >= W.lo[2] && z0 + 7 <= W.hi[2];
    partial[l] = !full;
    if (!overlap) state[l] = L_EMPTY;
    else if (ps[l].density >= 1.0f) state[l] = full ? L_INSIDE : L_MIXED;
    else if (const int32_t g[3] = {o[0] + x0, o[1] + y0, o[2] + z0};
             double(pd[l]) * safety_ - leafHalfDiag_ >= influence_ && !hasCorner(g, 8))
      state[l] = L_EMPTY;
    else state[l] = L_MIXED;
  }
  processBlock(W, o, 0, 0, 0, 32, state, partial, out);
}

// Recursive solid-block detection: if a block's whole shell is inside the
// fractal, the block is solid and becomes constant tiles; otherwise split.
void BuildJob::processBlock(WorkerCtx& W, const int32_t o[3], int bx, int by, int bz, int S, const uint8_t* state,
                            const uint8_t* partial, BrickOut& out) {
  if (S > 8) {
    const int n = S / 8, la = bx / 8, lb = by / 8, lc = bz / 8;
    bool allInside = !fp_.exactInterior;
    for (int a = 0; a < n && allInside; ++a)
      for (int b = 0; b < n && allInside; ++b)
        for (int c = 0; c < n && allInside; ++c) allInside = state[leafIndex(la + a, lb + b, lc + c)] == L_INSIDE;
    if (allInside && shellInside(W, o, bx, by, bz, S)) {
      for (int a = 0; a < n; ++a)
        for (int b = 0; b < n; ++b)
          for (int c = 0; c < n; ++c) emitTile(W, o, leafIndex(la + a, lb + b, lc + c), out);
      return;
    }
    const int h = S / 2;
    for (int dx = 0; dx < S; dx += h)
      for (int dy = 0; dy < S; dy += h)
        for (int dz = 0; dz < S; dz += h) processBlock(W, o, bx + dx, by + dy, bz + dz, h, state, partial, out);
    return;
  }
  const int l = leafIndex(bx / 8, by / 8, bz / 8);
  if (state[l] == L_EMPTY) return;
  if (state[l] == L_INSIDE && !fp_.exactInterior && shellInside(W, o, bx, by, bz, 8)) {
    emitTile(W, o, l, out);
    return;
  }
  evalLeaf(W, o, bx, by, bz);
  emitLeaf(W, o, l, partial[l] != 0, out);
}

// True if every voxel on the outside of a block is inside the fractal.
bool BuildJob::shellInside(WorkerCtx& W, const int32_t o[3], int bx, int by, int bz, int S) {
  std::vector<int>& pend = W.pending;
  pend.clear();
  const int x1 = bx + S - 1, y1 = by + S - 1, z1 = bz + S - 1;
  auto visit = [&](int x, int y, int z) -> bool {
    const int i = cacheIndex(x, y, z);
    if (W.have[i]) return W.cache[i].density >= 1.0f;
    pend.push_back(i);
    return true;
  };
  for (int x = bx; x <= x1; ++x) {
    const bool xe = (x == bx || x == x1);
    for (int y = by; y <= y1; ++y) {
      if (xe || y == by || y == y1) {
        for (int z = bz; z <= z1; ++z)
          if (!visit(x, y, z)) return false;
      } else {
        if (!visit(x, y, bz) || !visit(x, y, z1)) return false;
      }
    }
  }
  // Evaluate in small chunks so a non-solid block is rejected early.
  for (size_t s = 0; s < pend.size(); s += 256) {
    const int cnt = int(std::min<size_t>(256, pend.size() - s));
    evalIndices(W, o, pend.data() + s, cnt);
    for (int j = 0; j < cnt; ++j)
      if (W.cache[pend[s + j]].density < 1.0f) return false;
  }
  return true;
}

void BuildJob::evalIndices(WorkerCtx& W, const int32_t o[3], const int* idx, int n) {
  for (int j = 0; j < n; ++j) {
    const int i = idx[j];
    W.px[j] = (o[0] + (i >> 10)) * h_;
    W.py[j] = (o[1] + ((i >> 5) & 31)) * h_;
    W.pz[j] = (o[2] + (i & 31)) * h_;
  }
  W.eval->eval(W.px.data(), W.py.data(), W.pz.data(), n, W.sbuf.data());
  for (int j = 0; j < n; ++j) {
    W.cache[idx[j]] = W.sbuf[j];
    W.have[idx[j]] = 1;
  }
}

void BuildJob::evalLeaf(WorkerCtx& W, const int32_t o[3], int bx, int by, int bz) {
  std::vector<int>& pend = W.pending;
  pend.clear();
  for (int x = bx; x < bx + 8; ++x)
    for (int y = by; y < by + 8; ++y)
      for (int z = bz; z < bz + 8; ++z) {
        const int i = cacheIndex(x, y, z);
        if (!W.have[i]) pend.push_back(i);
      }
  if (!pend.empty()) evalIndices(W, o, pend.data(), int(pend.size()));
}

// Adds a solid leaf as a single value.
void BuildJob::pushTile(const int32_t g[3], float trapMean, float levelMean, BrickOut& out) {
  LeafRec rec;
  rec.slot = leafSlot(g);
  rec.tile = 1;
  for (size_t gi = 0; gi < kinds_.size(); ++gi) {
    float v = 1.0f;
    switch (kinds_[gi]) {
      case GRID_DENSITY: v = float(fp_.densityScale); break;
      case GRID_TRAP: v = trapMean; break;
      case GRID_ITERATION: v = levelMean; break;
      case GRID_GLOW: v = 1.0f; break;
      default: break;
    }
    rec.tileVal[gi] = v;
    GridStats& st = out.stats[gi];
    st.tiles++;
    st.activeVoxels += 512;
    st.addValue(v, 512);
    st.addBox(g[0], g[1], g[2], g[0] + 7, g[1] + 7, g[2] + 7);
  }
  out.recs.push_back(rec);
  out.tiles++;
  out.active += 512;
}

// The same for a leaf that wasn't evaluated voxel by voxel, with the mean of what is known of it.
void BuildJob::emitTile(WorkerCtx& W, const int32_t o[3], int leaf, BrickOut& out) {
  const int a = leaf >> 4, b = (leaf >> 2) & 3, c = leaf & 3;
  const int32_t g[3] = {o[0] + 8 * a, o[1] + 8 * b, o[2] + 8 * c};
  float trapMean = 0.0f, levelMean = 1.0f;
  if (needTrap_ || !fp_.mesh.path.empty()) {
    // Solid interior: the trap value only matters for translucent renders; use the mean of what we evaluated.
    double sum = 0, levels = 0;
    int cnt = 0;
    for (int x = 8 * a; x < 8 * a + 8; ++x)
      for (int y = 8 * b; y < 8 * b + 8; ++y)
        for (int z = 8 * c; z < 8 * c + 8; ++z) {
          const int i = cacheIndex(x, y, z);
          if (W.have[i]) {
            sum += W.cache[i].trap, levels += W.cache[i].iter;
            ++cnt;
          }
        }
    if (cnt == 0) {
      const int i = cacheIndex(8 * a + 3, 8 * b + 3, 8 * c + 3);
      evalIndices(W, o, &i, 1);
      sum = W.cache[i].trap, levels = W.cache[i].iter;
      cnt = 1;
    }
    trapMean = float(sum / cnt);
    if (!fp_.mesh.path.empty()) levelMean = float(levels / cnt);
  }
  pushTile(g, trapMean, levelMean, out);
}

// Adds a leaf of 512 voxels to each grid, with a mask of those that hold something.
void BuildJob::emitLeaf(WorkerCtx& W, const int32_t o[3], int leaf, bool partial, BrickOut& out) {
  const int a = leaf >> 4, b = (leaf >> 2) & 3, c = leaf & 3;
  const int32_t g[3] = {o[0] + 8 * a, o[1] + 8 * b, o[2] + 8 * c};
  const int G = int(kinds_.size());
  LeafRec rec;
  rec.slot = leafSlot(g);
  uint32_t cnt[GRID_COUNT] = {0, 0, 0, 0};
  int bmin[GRID_COUNT][3], bmax[GRID_COUNT][3];
  for (int gi = 0; gi < G; ++gi) {
    std::memset(rec.mask[gi].w, 0, sizeof rec.mask[gi].w);
    for (int k = 0; k < 3; ++k) {
      bmin[gi][k] = 8;
      bmax[gi][k] = -1;
    }
  }
  const float thr = float(fp_.threshold), dscale = float(fp_.densityScale);
  const bool cornerLeaf = hasCorner(g, 8);
  bool allInside = !partial;
  double trapSum = 0;
  for (int v = 0; v < 512; ++v) {
    const int x = v >> 6, y = (v >> 3) & 7, z = v & 7;
    const int lx = 8 * a + x, ly = 8 * b + y, lz = 8 * c + z;
    if (partial && (lx < W.lo[0] || lx > W.hi[0] || ly < W.lo[1] || ly > W.hi[1] || lz < W.lo[2] || lz > W.hi[2])) {
      allInside = false;
      continue;
    }
    const Sample& s = W.cache[cacheIndex(lx, ly, lz)];
    if (s.density < 1.0f) allInside = false;
    trapSum += s.trap;
    const bool dAct = s.density > thr, gAct = s.glow > thr;
    const int32_t vg[3] = {g[0] + x, g[1] + y, g[2] + z};
    const bool corner = cornerLeaf && hasCorner(vg, 1);
    for (int gi = 0; gi < G; ++gi) {
      bool act = dAct;
      float val = 0;
      switch (kinds_[gi]) {
        case GRID_DENSITY: val = s.density * dscale; break;
        case GRID_TRAP: val = s.trap; break;
        case GRID_ITERATION: val = s.iter; break;
        case GRID_GLOW:
          act = gAct;
          val = s.glow;
          break;
        default: break;
      }
      if (!act) {
        if (!corner) continue;
        val = 0;  // an empty voxel kept active only to mark the corner of the box
      }
      rec.mask[gi].w[v >> 6] |= uint64_t(1) << (v & 63);
      W.vals[gi][cnt[gi]++] = val;
      bmin[gi][0] = std::min(bmin[gi][0], x);
      bmin[gi][1] = std::min(bmin[gi][1], y);
      bmin[gi][2] = std::min(bmin[gi][2], z);
      bmax[gi][0] = std::max(bmax[gi][0], x);
      bmax[gi][1] = std::max(bmax[gi][1], y);
      bmax[gi][2] = std::max(bmax[gi][2], z);
    }
  }
  if (allInside) {  // fully solid leaf: store as a tile, like openvdb::tools::prune
    float levels = 1.0f;
    if (!fp_.mesh.path.empty()) {
      double sum = 0;
      for (int x = 8 * a; x < 8 * a + 8; ++x)
        for (int y = 8 * b; y < 8 * b + 8; ++y)
          for (int z = 8 * c; z < 8 * c + 8; ++z) sum += double(W.cache[cacheIndex(x, y, z)].iter);
      levels = float(sum / 512);
    }
    pushTile(g, float(trapSum / 512.0), levels, out);
    return;
  }

  bool anyGrid = false;
  for (int gi = 0; gi < G; ++gi) {
    if (!cnt[gi]) continue;
    rec.off[gi] = uint32_t(out.bytes.size());
    const uint8_t* mp = reinterpret_cast<const uint8_t*>(rec.mask[gi].w);
    out.bytes.insert(out.bytes.end(), mp, mp + 64);  // value mask (LeafNode::writeBuffers)
    out.bytes.push_back(0);                          // NO_MASK_OR_INACTIVE_VALS
    encodeValues(W.vals[gi].data(), cnt[gi], fp_.half, fp_.zip ? W.zip.get() : nullptr, out.bytes, W.halfScratch);
    rec.len[gi] = uint32_t(out.bytes.size() - rec.off[gi]);

    GridStats& st = out.stats[gi];
    st.leaves++;
    st.activeVoxels += cnt[gi];
    float mn = W.vals[gi][0], mx = mn;
    double sum = 0;
    for (uint32_t i = 0; i < cnt[gi]; ++i) {
      const float v = W.vals[gi][i];
      mn = std::min(mn, v);
      mx = std::max(mx, v);
      sum += v;
    }
    if (!st.hasValues) {
      st.minV = mn;
      st.maxV = mx;
      st.hasValues = true;
    }
    st.minV = std::min(st.minV, mn);
    st.maxV = std::max(st.maxV, mx);
    st.sum += sum;
    st.addBox(g[0] + bmin[gi][0], g[1] + bmin[gi][1], g[2] + bmin[gi][2], g[0] + bmax[gi][0], g[1] + bmax[gi][1],
              g[2] + bmax[gi][2]);
    anyGrid = true;
  }
  if (anyGrid) {
    out.recs.push_back(rec);
    out.leaves++;
    out.active += cnt[0];
  }
}

// Scans, evaluates, and sums up what the workers did.
bool BuildJob::run(BuildStats& stats, std::string& err) {
  workers_.clear();
  for (int i = 0; i < pool_.size(); ++i) {
    auto W = std::make_unique<WorkerCtx>();
    W->eval = std::make_unique<Evaluator>(setup_);
    W->cache.resize(kBrickVoxels);
    W->have.resize(kBrickVoxels);
    W->px.resize(1024);
    W->py.resize(1024);
    W->pz.resize(1024);
    W->sbuf.resize(1024);
    if (fp_.zip) W->zip = std::make_unique<ZipCompressor>(fp_.zipLevel);
    for (auto& v : W->vals) v.resize(512);
    workers_.push_back(std::move(W));
  }
  setupNodes();

  double t0 = nowSeconds();
  scan();
  stats.scanSeconds = nowSeconds() - t0;
  if (g_interrupted.load()) {
    err = "interrupted";
    return false;
  }
  t0 = nowSeconds();
  evaluate();
  stats.evalSeconds = nowSeconds() - t0;
  if (g_interrupted.load()) {
    err = "interrupted";
    return false;
  }
  if (ioFailed_.load()) {
    err = ioError_;
    return false;
  }

  stats.nodes = numNodes_;
  stats.bricksTotal = live_->bricksTotal.load();
  stats.bricksActive = tasks_.size();
  stats.samples = stats.iterations = 0;
  for (auto& W : workers_) {
    stats.samples += W->eval->samples();
    stats.iterations += W->eval->iterations();
  }
  stats.fastPath = workers_.empty() ? false : workers_[0]->eval->fastPath();
  workers_.clear();
  return true;
}

}  // namespace

bool VolumeBuilder::build(const FrameParams& fp, const VolumeGeometry& geo, const BuildOptions& opt,
                          std::vector<GridOutput>& grids, BuildStats& stats, std::string& err) {
  BuildJob job(pool_, fp, geo, opt, grids);
  return job.run(stats, err);
}

ActiveVoxels::ActiveVoxels(const GridOutput& g) {
  for (const Node4Topo& n : g.nodes) nodes_[place(n.origin[0], n.origin[1], n.origin[2])] = &n;
}
bool ActiveVoxels::operator()(int x, int y, int z) const {
  const auto it = nodes_.find(place(x, y, z));
  if (it == nodes_.end()) return false;
  const Node4Topo& n = *it->second;
  const uint32_t block = uint32_t((x >> 3 & 15) << 8 | (y >> 3 & 15) << 4 | (z >> 3 & 15)), voxel = uint32_t((x & 7) << 6 | (y & 7) << 3 | (z & 7));
  const uint64_t bit = uint64_t(1) << (block & 63);
  if (n.valueMask[block >> 6] & bit) return true;
  if (!(n.childMask[block >> 6] & bit)) return false;
  // The masks of the blocks are stored one after another, without the missing ones.
  size_t before = size_t(std::popcount(n.childMask[block >> 6] & (bit - 1)));
  for (uint32_t w = 0; w < block >> 6; ++w) before += size_t(std::popcount(n.childMask[w]));
  return n.leafMasks[before].w[voxel >> 6] >> (voxel & 63) & 1;
}

}  // namespace mb
