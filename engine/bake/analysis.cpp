// Finds the box a fractal fits in, and predicts the size, memory and time of a bake from a few
// small samples.
#include "analysis.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <mutex>

#include "common.h"
#include "draw_effects.h"
#include "fractal.h"
#include "vdb.h"

namespace mb {

namespace {

// Runs rows of lattice probes either across the pool (one frame) or inline on
// the calling worker (many frames fitted in parallel, one per worker).
struct BoundsRunner {
  virtual ~BoundsRunner() = default;
  virtual void setup(const FractalSetup& s) = 0;
  virtual void rows(size_t count, const std::function<void(size_t, size_t, Evaluator&)>& fn) = 0;
};

struct PoolRunner final : BoundsRunner {
  ThreadPool& pool;
  std::vector<std::unique_ptr<Evaluator>> evals;
  explicit PoolRunner(ThreadPool& p) : pool(p), evals(size_t(p.size())) {}
  void setup(const FractalSetup& s) override {
    for (auto& e : evals) e = std::make_unique<Evaluator>(s);
  }
  void rows(size_t count, const std::function<void(size_t, size_t, Evaluator&)>& fn) override {
    parallelFor(pool, count, 4, [&](size_t b, size_t e, int wi) { fn(b, e, *evals[size_t(wi)]); });
  }
};

struct InlineRunner final : BoundsRunner {
  std::unique_ptr<Evaluator> ev;
  void setup(const FractalSetup& s) override { ev = std::make_unique<Evaluator>(s); }
  void rows(size_t count, const std::function<void(size_t, size_t, Evaluator&)>& fn) override { fn(0, count, *ev); }
};

bool fitBoundsWith(BoundsRunner& run, const FrameParams& fp, double outMin[3], double outMax[3]) {
  if (!fp.mesh.path.empty()) {
    // The mesh's own box, as far as the surface may move, turned with the volume.
    const auto shape = MeshShape::get(fp.mesh);
    Vec3f a, b;
    shape->bounds(fp.meshAt, a, b);
    const double unit = fp.meshFit ? 1 : 1 / double(shape->scale), reach = meshReach(fp);
    double glow = fp.hasGrid(GRID_GLOW) ? fp.glowRadius * std::log(1.0 / std::max(fp.threshold, 1e-6)) : 0.0;
    FrameParams turn = fp;
    turn.mesh.path.clear();
    const FractalSetup s = FractalSetup::from(turn, 1);
    for (int k = 0; k < 3; ++k) outMin[k] = 1e300, outMax[k] = -1e300;
    for (int c = 0; c < 8; ++c) {
      double q[3];
      for (int k = 0; k < 3; ++k) q[k] = ((c >> k & 1 ? double(b[k]) + reach : double(a[k]) - reach)) * unit + (fp.meshFit ? 0 : double(shape->centre[k]));
      for (int k = 0; k < 3; ++k) {
        const double v = s.toLocal[0][k] * q[0] + s.toLocal[1][k] * q[1] + s.toLocal[2][k] * q[2];
        outMin[k] = std::min(outMin[k], v - glow), outMax[k] = std::max(outMax[k], v + glow);
      }
    }
    return true;
  }
  const double p = fp.power;
  const double escape = p > 1.05 ? std::pow(2.0, 1.0 / (p - 1.0)) : 64.0;
  const double jmag = std::fabs(fp.juliaMix) * std::sqrt(fp.juliaX * fp.juliaX + fp.juliaY * fp.juliaY +
                                                         fp.juliaZ * fp.juliaZ);
  const double glowCut =
      fp.hasGrid(GRID_GLOW) ? fp.glowRadius * std::log(1.0 / std::max(fp.threshold, 1e-6)) : 0.0;
  const double R = std::min(fp.bailout, std::max(2.0, escape) + jmag) * 1.02 + glowCut;

  double lo[3] = {-R, -R, -R}, hi[3] = {R, R, R};

  // Two lattice passes (64 cells over the escape cube, then 128 over the
  // first result). Each finds the extent of occupied cells by sweeping slabs
  // in from the six faces and stopping at the first occupied one, so the
  // expensive interior is never evaluated; the result equals a full scan.
  for (int pass = 0; pass < 2; ++pass) {
    const int nmax = pass == 0 ? 64 : 128;
    double cell[3];
    int n[3];
    const double maxExt = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]});
    for (int a = 0; a < 3; ++a) {
      n[a] = std::max(8, int(std::ceil(nmax * (hi[a] - lo[a]) / maxExt)));
      cell[a] = (hi[a] - lo[a]) / n[a];
    }
    const double halfDiag = 0.5 * std::sqrt(cell[0] * cell[0] + cell[1] * cell[1] + cell[2] * cell[2]);
    const double hEst = maxExt / std::max(8, fp.resolution);
    const double influence = influenceDistance(fp, hEst);
    const FractalSetup setup = FractalSetup::from(fp, hEst);
    run.setup(setup);

    int rlo[3] = {0, 0, 0}, rhi[3] = {n[0] - 1, n[1] - 1, n[2] - 1};
    // Is any cell of the slab {index[ax] == k} inside the current ranges occupied?
    auto slabOccupied = [&](int ax, int k) {
      const int a1 = (ax + 1) % 3, a2 = (ax + 2) % 3;
      const int rows = rhi[a1] - rlo[a1] + 1, cols = rhi[a2] - rlo[a2] + 1;
      std::atomic<bool> hit{false};
      run.rows(size_t(rows), [&](size_t b, size_t e, Evaluator& ev) {
        const size_t nc = static_cast<size_t>(cols);
        std::vector<double> pt[3] = {std::vector<double>(nc), std::vector<double>(nc), std::vector<double>(nc)};
        std::vector<Sample> smp(nc);
        std::vector<float> dist(nc);
        for (size_t r = b; r < e && !hit.load(std::memory_order_relaxed); ++r) {
          for (int c = 0; c < cols; ++c) {
            int idx[3];
            idx[ax] = k;
            idx[a1] = rlo[a1] + int(r);
            idx[a2] = rlo[a2] + c;
            for (int a = 0; a < 3; ++a) pt[a][size_t(c)] = lo[a] + (idx[a] + 0.5) * cell[a];
          }
          ev.eval(pt[0].data(), pt[1].data(), pt[2].data(), cols, smp.data(), dist.data());
          for (size_t c = 0; c < nc; ++c)
            if (smp[c].density >= 1.0f || double(dist[c]) * fp.deSafety < halfDiag + influence) {
              hit.store(true, std::memory_order_relaxed);
              break;
            }
        }
      });
      return hit.load();
    };
    for (int ax = 0; ax < 3; ++ax) {
      int k = rlo[ax];
      while (k <= rhi[ax] && !slabOccupied(ax, k)) ++k;
      if (k > rhi[ax]) return false;  // nothing visible
      int m = rhi[ax];
      while (m > k && !slabOccupied(ax, m)) --m;
      rlo[ax] = k;
      rhi[ax] = m;
      if (g_interrupted.load()) return false;
    }
    const double margin = pass == 0 ? 1.0 : 0.0;  // the first pass is coarse: keep one extra cell
    double nlo[3], nhi[3];
    for (int a = 0; a < 3; ++a) {
      nlo[a] = lo[a] + (rlo[a] - margin) * cell[a];
      nhi[a] = lo[a] + (rhi[a] + 1 + margin) * cell[a];
    }
    for (int a = 0; a < 3; ++a) {
      lo[a] = nlo[a];
      hi[a] = nhi[a];
    }
  }
  for (int a = 0; a < 3; ++a) {
    outMin[a] = lo[a];
    outMax[a] = hi[a];
  }
  return true;
}

}  // namespace

bool fitBounds(ThreadPool& pool, const FrameParams& fp, double outMin[3], double outMax[3]) {
  PoolRunner run(pool);
  return fitBoundsWith(run, fp, outMin, outMax);
}

bool fitBoundsInline(const FrameParams& fp, double outMin[3], double outMax[3]) {
  InlineRunner run;
  return fitBoundsWith(run, fp, outMin, outMax);
}

bool makeGeometry(const FrameParams& fp, const double bmin[3], const double bmax[3], double maxEdge,
                  VolumeGeometry& geo, std::string& err) {
  const double maxExt = std::max({bmax[0] - bmin[0], bmax[1] - bmin[1], bmax[2] - bmin[2]});
  geo.h = fp.voxelSize > 0 ? fp.voxelSize : maxExt / fp.resolution;
  if (!(geo.h > 0) || !std::isfinite(geo.h)) {
    err = "invalid voxel size";
    return false;
  }
  for (int a = 0; a < 3; ++a) {
    geo.bmin[a] = bmin[a];
    geo.bmax[a] = bmax[a];
    double lo, hi;
    if (fp.autoBounds) {
      const double pad = (fp.padding + maxEdge) * geo.h;
      lo = std::floor((bmin[a] - pad) / geo.h);
      hi = std::ceil((bmax[a] + pad) / geo.h);
    } else {
      lo = std::ceil(bmin[a] / geo.h - 1e-9);
      hi = std::floor(bmax[a] / geo.h + 1e-9);
    }
    if (hi - lo > 65536 || std::fabs(lo) > 1e9 || std::fabs(hi) > 1e9) {
      err = "volume is too large (more than 65536 voxels on an axis); lower resolution or raise voxel_size";
      return false;
    }
    if (hi < lo) hi = lo;
    geo.imin[a] = int32_t(lo);
    geo.imax[a] = int32_t(hi);
  }
  geo.markCorners = fp.cube;
  return true;
}

namespace {

struct TrialResult {
  bool ok = false;
  double seconds = 0, iterations = 0;
  double effectSeconds = 0, effectBytes = 0;  // these have voxels of their own, so they don't grow with the volume
  double mergedBytes = 0, mergedLeaves = 0;   // but drips and smoke that become part of the fractal do
  std::vector<double> leaves, tiles, active, bufBytes, nodes4;
};

// Bakes the same shape with fewer voxels and keeps only the counts. Two of these show how everything grows.
TrialResult runTrial(ThreadPool& pool, const FrameParams& fp, const VolumeGeometry& geo, int fullRes, int res, bool effects = false) {
  TrialResult tr;
  VolumeGeometry g = geo;
  g.h = geo.h * double(fullRes) / double(res);
  g.markCorners = false;  // 8 voxels at any size: leave them out of what gets extrapolated
  for (int a = 0; a < 3; ++a) {
    g.imin[a] = int32_t(std::floor(geo.imin[a] * geo.h / g.h));
    g.imax[a] = int32_t(std::ceil(geo.imax[a] * geo.h / g.h));
  }
  BuildOptions opt;
  opt.measureOnly = true;
  LiveProgress live;
  opt.live = &live;
  VolumeBuilder builder(pool);
  std::vector<GridOutput> grids;
  BuildStats bs;
  std::string err;
  const double t0 = nowSeconds();
  if (!builder.build(fp, g, opt, grids, bs, err)) return tr;
  tr.seconds = nowSeconds() - t0;
  tr.iterations = double(bs.iterations);
  for (const auto& go : grids) {
    tr.leaves.push_back(double(go.stats.leaves));
    tr.tiles.push_back(double(go.stats.tiles));
    tr.active.push_back(double(go.stats.activeVoxels));
    tr.bufBytes.push_back(double(go.buffers.size()));
    tr.nodes4.push_back(double(go.stats.nodes4));
  }
  if (effects) {
    const size_t own = grids.size();
    const double t1 = nowSeconds();
    MergeRoom room;
    room.apart = true;
    if (!addEffects(fp, g, grids, err, room)) return tr;
    tr.effectSeconds = grids.size() > own ? nowSeconds() - t1 : 0;
    for (size_t i = own; i < grids.size(); ++i) {
      const double bytes = double(grids[i].buffers.size()) + double(grids[i].stats.leaves) * 64;
      if (grids[i].kind == GRID_DENSITY) tr.mergedBytes += bytes, tr.mergedLeaves += double(grids[i].stats.leaves);
      else tr.effectBytes += bytes;
    }
  }
  tr.ok = true;
  return tr;
}

}  // namespace

Estimate estimateFrame(ThreadPool& pool, const FrameParams& fp, const VolumeGeometry& geo, uint64_t baseMemory,
                       const std::function<void(const std::string&)>& status) {
  Estimate est;
  const int N = geo.maxDim();
  if (N < kMinEstimateSize) return est;
  const double t0 = nowSeconds();

  // A tiny render first, only to time this frame's settings.
  const int r0 = std::clamp(N / 4, 48, 128);
  if (status) status(sfmt("timing trial at %d voxels", r0));
  const TrialResult a = runTrial(pool, fp, geo, N, r0);
  if (!a.ok || g_interrupted.load()) return est;

  // Then the two largest trials that fit a small share of the predicted
  // render time: counts measured closer to full size extrapolate better.
  auto cost = [&](double r) { return std::max(a.seconds, 2e-3) * std::pow(r / r0, 2.6); };
  const double budget = std::clamp(0.04 * cost(N), 0.4, 8.0);
  int r2 = std::min(N / 2, 768);
  while (r2 > 2 * r0 && cost(r2) + cost(r2 / 2) > budget) r2 = int(r2 * 0.875);
  r2 = std::max(r2, 2 * r0);
  const int r1 = r2 / 2;
  TrialResult b = a;
  if (r1 != r0) {
    if (status) status(sfmt("trial render at %d voxels", r1));
    b = runTrial(pool, fp, geo, N, r1);
    if (!b.ok || g_interrupted.load()) return est;
  }
  if (status) status(sfmt("trial render at %d voxels", r2));
  const TrialResult c = runTrial(pool, fp, geo, N, r2, true);
  if (!c.ok || g_interrupted.load()) return est;
  est.trialSeconds = nowSeconds() - t0;
  est.trialRes[0] = r1;
  est.trialRes[1] = r2;

  const double s = double(N) / r2;      // scale from the larger trial to full size
  const double ratio = double(r2) / r1;  // scale between the two trials
  const double X = double(N) / r1;       // scale from the smaller trial to full size
  const double domainNodes = std::ceil(geo.dim(0) / 128.0 + 1) * std::ceil(geo.dim(1) / 128.0 + 1) *
                             std::ceil(geo.dim(2) / 128.0 + 1);
  const size_t G = fp.grids.size();
  est.gridBytes.assign(G, 0);
  double blender = 0, topoRam = 0;
  for (size_t gi = 0; gi < G; ++gi) {
    // Leaves sit on the surface: they grow with its box-counting dimension.
    const double L1 = std::max(1.0, b.leaves[gi]), L2 = std::max(1.0, c.leaves[gi]);
    const double D = std::clamp(std::log(L2 / L1) / std::log(ratio), 1.5, 3.0);
    // Finer detail keeps resolving as the voxels shrink, so the measured
    // dimension creeps up by ~0.03 per doubling (fitted on renders from 128
    // to 2048); use the value midway along the extrapolation.
    const double Dx = std::min(3.0, D + 0.03 * std::log2(std::max(1.0, s)));
    const double L = L2 * std::pow(s, Dx);
    // Solid tiles fill the interior minus a shell about one leaf thick:
    // T(r) = A r^3 - B r^D, solved from the two trials.
    double T = c.tiles[gi] * s * s * s;
    const double k3 = ratio * ratio * ratio, kD = std::pow(ratio, D);
    if (k3 - kD > 1e-6) {
      const double B = (c.tiles[gi] - k3 * b.tiles[gi]) / (k3 - kD);
      const double A = b.tiles[gi] + B;
      if (B >= 0 && A > 0) T = A * X * X * X - B * std::pow(X, D);
    }
    T = std::max(T, 0.0);
    // Leaves fill up a little as resolution grows (the surface flattens out
    // relative to one leaf), so per-leaf amounts get their own mild trend.
    auto perLeaf = [&](double q1, double q2) {
      const double v1 = q1 / L1, v2 = q2 / L2;
      if (v1 <= 0 || v2 <= 0) return v2;
      return v2 * std::pow(s, std::clamp(std::log(v2 / v1) / std::log(ratio), 0.0, 0.2));
    };
    const double perLeafVox = perLeaf(std::max(0.0, b.active[gi] - 512.0 * b.tiles[gi]),
                                      std::max(0.0, c.active[gi] - 512.0 * c.tiles[gi]));
    const double perLeafBytes = perLeaf(b.bufBytes[gi], c.bufBytes[gi]);
    const double n4 = std::min(domainNodes, std::max(1.0, c.nodes4[gi] * std::pow(s, Dx)));
    const double valueBytes = fp.half ? 2.0 : 4.0;
    const double topoBytes = L * 64 + T * valueBytes * (fp.zip ? 0.05 : 1.0) + n4 * (1024 + 16) + 8300;
    est.gridBytes[gi] = L * perLeafBytes + topoBytes;
    est.fileBytes += est.gridBytes[gi];
    blender += double(openvdbMemoryBytes(uint64_t(L), uint64_t(n4), 1));
    // Node structures (leaf masks, tile values) kept until the file is written.
    topoRam += L * 68 + n4 * 1100 + T * 4;
    if (gi == 0) {
      est.dimension = D;
      est.leaves = L;
      est.tiles = T;
      est.activeVoxels = L * perLeafVox + 512.0 * T;
      est.nodes4 = n4;
    }
  }
  const double Dw = std::clamp(std::log(std::max(1.0, c.iterations) / std::max(1.0, b.iterations)) /
                                   std::log(ratio), 2.0, 3.2);
  est.iterations = c.iterations * std::pow(s, Dw);
  const double rate = c.iterations / std::max(1e-3, c.seconds);
  // Plus writing the file and the fixed per-frame setup.
  est.fileBytes += c.effectBytes;
  est.effectSeconds = c.effectSeconds;
  if (c.mergedLeaves > 0) {
    // Smoke fills the space it is in, drops have more of a surface.
    const double grows = std::pow(s, fp.smoke.empty() ? 2.5 : 2.9);
    est.fileBytes += c.mergedBytes * grows;
    if (!est.gridBytes.empty()) est.gridBytes[0] += c.mergedBytes * grows;
    est.effectSeconds *= std::pow(s, 2.3);
    blender += double(openvdbMemoryBytes(uint64_t(c.mergedLeaves * grows), 1, 1));
    est.leaves += c.mergedLeaves * grows, est.activeVoxels += c.mergedLeaves * grows * 400;
  }
  est.seconds = est.iterations / std::max(1.0, rate) + est.fileBytes / 2e9 + 0.01 + est.effectSeconds;
  // Leaf data stays in RAM (4 MB chunks) until it is copied into the file,
  // up to memory_limit; beyond that it goes to a temporary file.
  const double inFlight = std::min(est.fileBytes, fp.memoryLimitGB * 1e9) + double(G) * 4e6;
  // ~1 MB per worker (brick cache, evaluator lanes, zlib state) and ~8 MB of
  // measured process overhead (allocator, thread stacks, resident libraries).
  est.toolPeakBytes = double(baseMemory) + 8e6 + topoRam + inFlight + double(pool.size()) * 1.05e6 +
                      domainNodes * 600;
  est.blenderBytes = blender;
  est.valid = true;
  return est;
}

double quickCost(ThreadPool& pool, const FrameParams& fp, const VolumeGeometry& geo, int size) {
  const TrialResult t = runTrial(pool, fp, geo, geo.maxDim(), size > 0 ? size : std::clamp(geo.maxDim() / 4, 24, 56), size > 0);
  return t.ok ? std::max(1.0, t.iterations) : 0;
}

}  // namespace mb
