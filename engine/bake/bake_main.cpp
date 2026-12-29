// quasivol bake: computes fractal volumes and writes OpenVDB files.
#include "../platform/posix.h"

#include <csignal>
#include <filesystem>
#include <system_error>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "../studio/json.h"
#include "analysis.h"
#include "builder.h"
#include "common.h"
#include "console.h"
#include "draw_effects.h"
#include "fractal.h"
#include "kernel.h"
#include "params.h"
#include "bake_main.h"
#include "threadpool.h"
#include "vdb.h"
#include "zipper.h"

using namespace mb;

namespace {

#ifdef __APPLE__
constexpr const char* kMachineWord = "Mac";
#else
constexpr const char* kMachineWord = "computer";
#endif
#if defined(__APPLE__) && !defined(MB_NO_ACCELERATE)
constexpr const char* kGeneralPathName = "general-power (Accelerate)";
#else
constexpr const char* kGeneralPathName = "general-power (libm)";
#endif

void onSignal(int sig) {
  std::signal(sig, onSignal);
  if (g_interrupted.exchange(true)) _exit(130);
  static const char msg[] =
      "\n  interrupt: stopping after the current brick and removing temp files (Ctrl-C again to force quit)\n";
  (void)!px::write(STDERR_FILENO, msg, sizeof msg - 1);
}

// With --events, one JSON object per line (after an '@') tells the app what is happening.
bool gEvents = false;
void event(const char* name, qv::Json j = qv::Json::object()) {
  if (!gEvents) return;
  j.members().insert(j.members().begin(), {"event", qv::Json(name)});
  const std::string s = "@" + j.dump() + "\n";
  std::fputs(s.c_str(), stdout);
  std::fflush(stdout);
}

// A kernel that fails stops the bake the same way Ctrl-C does.
int stopped(const std::string& what) {
  const std::string k = kernelError();
  con.error(k.empty() ? what : k);
  event("error", qv::Json::object().set("message", k.empty() ? "Stopped." : k).set("stopped", k.empty()));
  return k.empty() ? 130 : 1;
}
int failed(const std::string& what) {
  con.error(what);
  event("error", qv::Json::object().set("message", what));
  return 1;
}

struct Cli {
  std::vector<std::string> configs;
  std::vector<std::pair<std::string, std::string>> sets;
  bool help = false, helpParams = false, version = false, estimateOnly = false;
  bool quiet = false, verbose = false, noColor = false;
  bool hasFrame = false;
  bool ownBox = false;
  int frame = 0;
  std::string referenceDump;
};

// Splits the command line into settings for the bake and options for this program.
bool parseCli(int argc, char** argv, Cli& cli, std::string& err) {
  auto value = [&](int& i, const std::string& opt, std::string& out) {
    if (i + 1 >= argc) {
      err = opt + " needs a value";
      return false;
    }
    out = argv[++i];
    return true;
  };
  static const std::pair<const char*, const char*> shortOpts[] = {
      {"-o", "output"}, {"-r", "resolution"}, {"-p", "power"},  {"-i", "iterations"},
      {"-f", "frames"}, {"-j", "threads"},    {"-b", "bailout"},
  };
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    std::string v;
    if (a == "-h" || a == "--help") { cli.help = true; continue; }
    if (a == "--help-params" || a == "--params") { cli.helpParams = true; continue; }
    if (a == "--version") { cli.version = true; continue; }
    if (a == "-c" || a == "--config") {
      if (!value(i, a, v)) return false;
      cli.configs.push_back(v);
      continue;
    }
    if (a == "--frame") {
      long long f;
      if (!value(i, a, v)) return false;
      if (!parseInteger(v, f)) {
        err = "--frame needs a whole number";
        return false;
      }
      cli.hasFrame = true;
      cli.frame = int(f);
      continue;
    }
    if (a == "--estimate" || a == "--estimate-only" || a == "--dry-run") { cli.estimateOnly = true; continue; }
    if (a == "--own-box") { cli.ownBox = true; continue; }  // drafts: only as much space as this frame needs
    if (a == "--events") { gEvents = true; continue; }
    if (a == "-q" || a == "--quiet") { cli.quiet = true; continue; }
    if (a == "-v" || a == "--verbose") { cli.verbose = true; continue; }
    if (a == "--no-color" || a == "--no-colour") { cli.noColor = true; continue; }
    if (a == "--reference-dump") {
      if (!value(i, a, v)) return false;
      cli.referenceDump = v;
      continue;
    }
    if (a == "--half") { cli.sets.emplace_back("precision", "half"); continue; }
    if (a == "--float") { cli.sets.emplace_back("precision", "float"); continue; }
    if (a == "--julia") { cli.sets.emplace_back("julia", "on"); continue; }
    bool matched = false;
    for (const auto& [s, name] : shortOpts) {
      if (a == s) {
        if (!value(i, a, v)) return false;
        cli.sets.emplace_back(name, v);
        matched = true;
      }
    }
    if (matched) continue;
    if (a.rfind("--", 0) == 0) {
      std::string body = a.substr(2), name = body, val;
      bool hasValue = false;
      const size_t eq = body.find('=');
      if (eq != std::string::npos) {
        name = body.substr(0, eq);
        val = body.substr(eq + 1);
        hasValue = true;
      }
      const ParamSpec* spec = ParamSet::findSpec(name);
      if (!spec && name.rfind("no-", 0) == 0 && !hasValue) {
        const ParamSpec* neg = ParamSet::findSpec(name.substr(3));
        if (neg && neg->type == PType::Bool) {
          cli.sets.emplace_back(neg->name, "off");
          continue;
        }
      }
      if (!spec) {
        ParamSet probe;
        probe.set(name, "", ParamSet::kCommandLine, err);
        err = "unknown option '" + a + "': " + (err.empty() ? "it belongs to an older version of Fractalize; see --relief and --holes" : err);
        return false;
      }
      if (!hasValue) {
        bool b;
        if (spec->type == PType::Bool) {
          if (i + 1 < argc && parseBoolean(argv[i + 1], b)) val = argv[++i];
          else val = "on";
        } else if (!value(i, a, val)) {
          return false;
        }
      }
      cli.sets.emplace_back(spec->name, val);
      continue;
    }
    if (fileExists(a)) {
      cli.configs.push_back(a);
      continue;
    }
    err = "unexpected argument '" + a + "'";
    return false;
  }
  return true;
}

std::string joinDot(const std::vector<std::string>& parts) {
  std::string s;
  for (const auto& p : parts) {
    if (p.empty()) continue;
    if (!s.empty()) s += con.dim(" · ");
    s += p;
  }
  return s;
}

std::string label(const char* name) { return "  " + con.dim(sfmt("%-11s", name)); }

std::string gridSummary(const FrameParams& fp) {
  std::string g;
  for (GridKind k : fp.grids) g += (g.empty() ? "" : ", ") + std::string(gridName(k));
  for (const std::string& name : effectNames(fp)) g += ", " + name;
  return g + con.dim(sfmt("  (%s, %s)", fp.half ? "16-bit half" : "32-bit float",
                          fp.zip ? sfmt("zip level %d", fp.zipLevel).c_str() : "uncompressed"));
}

// One line that says which shape is baked.
std::string fractalSummary(const FrameParams& fp) {
  std::vector<std::string> p = {
      "power " + fmtNum(fp.power), "iterations " + fmtNum(fp.iterations), "bailout " + fmtNum(fp.bailout),
      fp.formula == Formula::Latitude ? "latitude formula" : "standard formula"};
  if (fp.thetaPhase != 0 || fp.phiPhase != 0)
    p.push_back("phase θ " + fmtNum(fp.thetaPhase, 2) + "° φ " + fmtNum(fp.phiPhase, 2) + "°");
  if (fp.juliaMix >= 1.0)
    p.push_back(sfmt("Julia c=(%s, %s, %s)", fmtNum(fp.juliaX).c_str(), fmtNum(fp.juliaY).c_str(),
                     fmtNum(fp.juliaZ).c_str()));
  else if (fp.juliaMix > 0)
    p.push_back("Mandelbulb→Julia mix " + fmtNum(fp.juliaMix, 3));
  else
    p.push_back("Mandelbulb");
  if (fp.rotX != 0 || fp.rotY != 0 || fp.rotZ != 0)
    p.push_back(sfmt("rotated %s°, %s°, %s°", fmtNum(fp.rotX, 2).c_str(), fmtNum(fp.rotY, 2).c_str(),
                     fmtNum(fp.rotZ, 2).c_str()));
  return joinDot(p);
}

void printBanner(const SystemInfo& sys, int threads) {
  con.print("");
  con.print("  " + con.bold(con.magenta("◆ QuasiVol Studio · bake")) + con.dim(std::string("  v") + kVersion));
  std::string cores = sfmt("%d cores", sys.logicalCores);
  if (sys.perfCores > 0 && sys.effCores > 0)
    cores += sfmt(" (%d performance + %d efficiency)", sys.perfCores, sys.effCores);
  // RAM in binary gigabytes, the way macOS and Linux report it ("16 GB").
  const std::string ram = fmtNum(double(sys.ramBytes) / double(1ull << 30), 1) + " GB RAM";
  con.print(label("machine") + joinDot({sys.cpu, cores, ram,
                                        sfmt("%d worker threads", threads)}));
}

// The list of settings at the start, with where each value came from.
void printSettings(const ParamSet& params, const FrameParams& fp, const std::vector<int>& frames) {
  con.print(label("fractal") + fractalSummary(fp));
  con.print(label("density") +
            joinDot({"edge " + fmtNum(fp.edge) + " voxel" + (fp.edge == 1 ? "" : "s"),
                     "threshold " + fmtNum(fp.threshold, 5), "density scale " + fmtNum(fp.densityScale),
                     fp.hasGrid(GRID_GLOW) ? "glow radius " + fmtNum(fp.glowRadius) : "",
                     fp.hasGrid(GRID_TRAP) ? std::string("trap ") + params.text("trap") : ""}));
  con.print(label("grids") + gridSummary(fp));
  con.print(label("output") + params.outputPattern());
  if (params.isAnimation()) {
    std::string range = sfmt("%d–%d", params.frameStart(), params.frameEnd());
    con.print(label("frames") + joinDot({range + " @ " + fmtNum(params.fps()) + " fps",
                                         sfmt("%zu frame%s to render", frames.size(), frames.size() == 1 ? "" : "s"),
                                         params.boolean("resume") ? "resume on" : ""}));
    const double zipN = params.constant("zip_every"), zipGB = params.constant("zip_every_gb");
    if ((zipN > 0 || zipGB > 0) && frames.size() > 1)
      con.print(label("zips") +
                joinDot({"a new one " + (zipN > 0 ? "every " + fmtNum(zipN) + (zipN == 1 ? " frame" : " frames") : "") +
                             (zipN > 0 && zipGB > 0 ? " or " : "") +
                             (zipGB > 0 ? "before it passes " + fmtNum(zipGB) + " GB" : ""),
                         params.text("zip_repeats") == "copy" ? "repeated frames stored in full" : "",
                         params.boolean("zip_delete") ? "the .vdb files are deleted once their zip is checked"
                                                      : "the .vdb files are kept"}));
    const auto names = params.animatedNames();
    if (names.empty()) con.print(label("animated") + con.dim("nothing (every frame is identical)"));
    for (size_t i = 0; i < names.size(); ++i)
      con.print(label(i == 0 ? "animated" : "") + con.cyan(names[i]) + "  " + params.describe(names[i]));
  }
}

double maxOver(const std::vector<FrameParams>& v, double FrameParams::*m) {
  double r = 0;
  for (const auto& f : v) r = std::max(r, f.*m);
  return r;
}

// Fits bounds (union over frames) and builds the voxel grid.
bool computeGeometry(ThreadPool& pool, const ParamSet& params, const std::vector<int>& boundFrames,
                     VolumeGeometry& geo, std::string& err) {
  std::vector<FrameParams> fps;
  for (int f : boundFrames) fps.push_back(params.evaluate(f));
  const FrameParams& f0 = fps.front();
  double bmin[3], bmax[3];
  const double t0 = nowSeconds();
  if (f0.autoBounds) {
    bool any = false;
    for (int a = 0; a < 3; ++a) {
      bmin[a] = 1e300;
      bmax[a] = -1e300;
    }
    // One frame: spread its probes over every core. Many frames: fit whole
    // frames in parallel, one per worker.
    std::vector<std::array<double, 6>> box(fps.size());
    std::vector<uint8_t> ok(fps.size(), 0);
    if (fps.size() == 1) {
      ok[0] = fitBounds(pool, fps[0], box[0].data(), box[0].data() + 3);
    } else {
      std::atomic<size_t> done{0};
      parallelFor(
          pool, fps.size(), 1,
          [&](size_t b, size_t e, int) {
            for (size_t i = b; i < e && !g_interrupted.load(std::memory_order_relaxed); ++i) {
              ok[i] = fitBoundsInline(fps[i], box[i].data(), box[i].data() + 3);
              done.fetch_add(1, std::memory_order_relaxed);
            }
          },
          [&] {
            const size_t d = done.load();
            con.live({"  " + con.cyan("bounds  "), con.bar(double(d) / double(fps.size()), 24),
                      sfmt("fitting the union of %zu frames (%zu done)", fps.size(), d)});
          });
    }
    con.endLive();
    if (g_interrupted.load()) {
      err = "interrupted";
      return false;
    }
    for (size_t i = 0; i < fps.size(); ++i) {
      if (!ok[i]) continue;
      any = true;
      for (int a = 0; a < 3; ++a) {
        bmin[a] = std::min(bmin[a], box[i][size_t(a)]);
        bmax[a] = std::max(bmax[a], box[i][size_t(3 + a)]);
      }
    }
    if (!any) {
      err = "nothing is visible with these settings, because every point escapes. Check the power, the escape distance (bailout) and the Julia values";
      return false;
    }
  } else {
    for (int a = 0; a < 3; ++a) {
      bmin[a] = f0.bmin[a];
      bmax[a] = f0.bmax[a];
    }
  }
  if (f0.autoBounds && f0.cube) {
    double r = 0;
    for (int a = 0; a < 3; ++a) r = std::max({r, std::fabs(bmin[a]), std::fabs(bmax[a])});
    for (int a = 0; a < 3; ++a) {
      bmin[a] = -r;
      bmax[a] = r;
    }
  }
  const double maxEdge = maxOver(fps, &FrameParams::edge);
  if (!makeGeometry(f0, bmin, bmax, maxEdge, geo, err)) return false;

  const double s = f0.scale;
  con.print(label("bounds") +
            joinDot({sfmt("x %s…%s", fmtNum(bmin[0], 3).c_str(), fmtNum(bmax[0], 3).c_str()),
                     sfmt("y %s…%s", fmtNum(bmin[1], 3).c_str(), fmtNum(bmax[1], 3).c_str()),
                     sfmt("z %s…%s", fmtNum(bmin[2], 3).c_str(), fmtNum(bmax[2], 3).c_str()),
                     f0.autoBounds ? std::string(f0.cube ? "auto cube" : "auto") +
                                         (fps.size() > 1 ? sfmt(", union of %zu different frames", fps.size()) : ", fitted")
                                   : std::string(f0.cube ? "explicit, the same box in every frame" : "explicit (cropped)")}) +
            con.dim(sfmt("  %.2fs", nowSeconds() - t0)));
  const double dense = geo.denseVoxels();
  con.print(label("grid") + joinDot({sfmt("%llu × %llu × %llu voxels", (unsigned long long)geo.dim(0),
                                          (unsigned long long)geo.dim(1), (unsigned long long)geo.dim(2)),
                                     "voxel size " + fmtNum(geo.h * s, 6) + " Blender units",
                                     fmtCount(dense) + " cells (dense float32 would be " + fmtBytes(dense * 4) + ")"}));
  con.print(label("in blender") +
            joinDot({sfmt("%s × %s × %s units, centred on the object origin", fmtNum(geo.dim(0) * geo.h * s, 3).c_str(),
                          fmtNum(geo.dim(1) * geo.h * s, 3).c_str(), fmtNum(geo.dim(2) * geo.h * s, 3).c_str()),
                     "Z up"}));
  return true;
}

// How big a zip is compared with the .vdb files in it (measured on this program's output).
constexpr double kZipRatio = 0.75;

// Estimates for a whole run: one frame, or for animations several sampled
// frames, since sizes can change a lot along the way.
struct RunEstimate {
  Estimate first;  // first sampled frame (detail lines)
  int sampled = 0;
  std::vector<int> sampleFrames;
  std::vector<int> thinFrames;  // sampled frames with almost nothing solid in them
  double fileMin = 0, fileMax = 0, fileMean = 0;
  double secMin = 0, secMax = 0, secMean = 0;
  double peakMax = 0, blenderMax = 0, trialSeconds = 0;
  std::vector<double> costs;  // seconds that each different frame will take
  double total() const {
    double t = 0;
    for (double c : costs) t += c;
    return t;
  }
};

// A frame that was tried thoroughly.
struct Tried {
  size_t index;
  double work, effects;  // iterations, and seconds for the in-house effects
};

// How long every frame will take. A few frames were tried thoroughly; of as many of the others as fit into a
// few seconds a tiny one is made, which tells how much work each is compared with them.
void estimateCosts(ThreadPool& pool, const ParamSet& params, const std::vector<int>& frames, const VolumeGeometry& geo,
                   const std::vector<Tried>& tried, RunEstimate& r) {
  const size_t n = frames.size();
  // One speed for all: other work on the computer slows down now this trial, now that one.
  double pace = 0, work = 0;
  for (const Tried& t : tried) work += t.work, pace += t.effects;
  pace = work > 0 ? std::max(0.0, r.secMean * double(tried.size()) - pace) / work : 0;
  const double start = nowSeconds(), budget = std::clamp(0.03 * r.secMean * double(n), 1.0, 6.0);
  std::vector<double> small(n, -1);  // work of the tiny ones
  size_t done = 0;
  auto look = [&](size_t i) {
    if (small[i] >= 0) return;
    con.live({"  " + con.cyan("estimate"), sfmt("comparing frames (%zu/%zu) …", ++done, n)});
    small[i] = quickCost(pool, params.evaluate(frames[i]), geo);
  };
  for (const Tried& t : tried) look(t.index);
  // Coarse steps first, so that whatever is left out lies between two that were looked at.
  size_t stride = 1;
  while (stride < n) stride *= 2;
  for (bool time = true; time && stride >= 1; stride /= 2)
    for (size_t i = 0; i < n && time; i += stride) look(i), time = nowSeconds() - start < budget && !g_interrupted.load();
  con.endLive();
  // Between those that are known, in a straight line.
  auto fill = [&](std::vector<double>& v) {
    size_t before = n;
    for (size_t i = 0; i < n; ++i) {
      if (v[i] < 0) continue;
      for (size_t k = before == n ? 0 : before + 1; k < i; ++k) v[k] = before == n ? v[i] : v[before] + (v[i] - v[before]) * double(k - before) / double(i - before);
      before = i;
    }
    for (size_t k = before == n ? 0 : before + 1; k < n; ++k) v[k] = before == n ? 0 : v[before];
  };
  std::vector<double> scale(n, -1), effects(n, -1);  // from a tiny one to the real one
  for (const Tried& t : tried) {
    if (small[t.index] > 0) scale[t.index] = t.work / small[t.index];
    effects[t.index] = t.effects;
  }
  fill(small), fill(scale), fill(effects);
  r.costs.resize(n);
  for (size_t i = 0; i < n; ++i) r.costs[i] = std::max(1e-3, small[i] * scale[i] * pace + effects[i]);
}

RunEstimate estimateRun(ThreadPool& pool, const ParamSet& params, const std::vector<int>& frames,
                        const VolumeGeometry& geo) {
  RunEstimate r;
  // Up to 9 evenly spaced frames (first and last included): sizes can peak
  // anywhere along an animation, not only at its ends.
  std::vector<size_t> pick = {0};
  if (frames.size() > 1) {
    const size_t n = std::min<size_t>(9, frames.size());
    pick.clear();
    // Evenly spread but off a regular beat: in a loop with pauses, evenly spaced
    // frames could all land on the pauses.
    for (size_t i = 0; i < n; ++i) {
      double at = double(i);
      if (i > 0 && i + 1 < n && frames.size() >= 4 * n) at += std::fmod(double(i) * 0.6180339887, 1.0) - 0.5;
      pick.push_back(size_t(at * double(frames.size() - 1) / double(n - 1)));
    }
  }
  std::vector<Tried> tried;
  for (size_t i = 0; i < pick.size(); ++i) {
    const int frame = frames[pick[i]];
    const FrameParams fp = params.evaluate(frame);
    const std::string which = pick.size() > 1 ? sfmt("frame %d (%zu/%zu): ", frame, i + 1, pick.size()) : "";
    const Estimate e = estimateFrame(pool, fp, geo, currentMemoryBytes(), [&](const std::string& st) {
      con.live({"  " + con.cyan("estimate"), which + st + " …"});
    });
    con.endLive();
    if (!e.valid || g_interrupted.load()) break;
    if (r.sampled == 0) {
      r.first = e;
      r.fileMin = r.fileMax = e.fileBytes;
      r.secMin = r.secMax = e.seconds;
    }
    ++r.sampled;
    r.sampleFrames.push_back(frame);
    tried.push_back({pick[i], e.iterations, e.effectSeconds});
    // Almost no solid 8³ blocks, and an edge too narrow to see: the render would look empty.
    // A Mandelbox has holes everywhere, but walls that are thick enough to be seen.
    const bool walls = fp.mandelbox && !fp.mesh.path.empty() && e.activeVoxels > 0.04 * geo.denseVoxels();
    if (!walls && e.tiles * 512 < 0.001 * geo.denseVoxels() && fp.edge * geo.h < 0.02) r.thinFrames.push_back(frame);
    r.fileMin = std::min(r.fileMin, e.fileBytes);
    r.fileMax = std::max(r.fileMax, e.fileBytes);
    r.secMin = std::min(r.secMin, e.seconds);
    r.secMax = std::max(r.secMax, e.seconds);
    r.fileMean += e.fileBytes;
    r.secMean += e.seconds;
    r.peakMax = std::max(r.peakMax, e.toolPeakBytes);
    r.blenderMax = std::max(r.blenderMax, e.blenderBytes);
    r.trialSeconds += e.trialSeconds;
  }
  if (r.sampled) {
    r.fileMean /= r.sampled;
    r.secMean /= r.sampled;
  }
  if (frames.size() == 1) r.costs = {r.secMean};
  else if ((r.sampled || !frames.empty()) && !g_interrupted.load()) {
    if (!r.sampled) {
      // Too small for a thorough trial: a tiny one in the real size is quick enough.
      const double t0 = nowSeconds();
      const size_t middle = frames.size() / 2;
      quickCost(pool, params.evaluate(frames[middle]), geo, geo.maxDim());
      tried.push_back({middle, 1, 0});
      r.secMean = nowSeconds() - t0 + 0.01;
    }
    estimateCosts(pool, params, frames, geo, tried, r);
    if (r.sampled && !r.costs.empty()) {
      r.secMin = *std::min_element(r.costs.begin(), r.costs.end()), r.secMax = *std::max_element(r.costs.begin(), r.costs.end());
      r.secMean = r.total() / double(r.costs.size());
    }
  }
  return r;
}

std::string range(double lo, double hi, const std::function<std::string(double)>& f) {
  const std::string a = f(lo), b = f(hi);
  return a == b ? a : a + "–" + b;
}

// frameCount: frames in the run; rendered: those that differ (the rest are links).
// What each frame takes, for the page: [seconds, ...]. Frames that repeat an earlier one take nothing.
qv::Json costsOf(const RunEstimate& r, const std::vector<int>& frames, const std::vector<size_t>& groupOf) {
  qv::Json list = qv::Json::array();
  std::vector<bool> seen(r.costs.size());
  for (size_t i = 0; i < frames.size(); ++i) {
    const size_t g = groupOf[i];
    list.push(seen[g] ? 0.0 : std::strtod(sfmt("%.3g", r.costs[g]).c_str(), nullptr));
    seen[g] = true;
  }
  return qv::Json::object().set("first", frames.front()).set("step", frames.size() > 1 ? frames[1] - frames[0] : 1).set("seconds", list);
}

void printEstimate(const RunEstimate& r, const FrameParams& fp, const std::vector<int>& frames, size_t rendered,
                   const SystemInfo& sys, const ParamSet& params, const std::vector<size_t>& groupOf) {
  const size_t frameCount = frames.size();
  if (!r.sampled) return;
  const Estimate& e = r.first;
  std::string src = sfmt("from %d³ and %d³ trial renders", e.trialRes[0], e.trialRes[1]);
  if (r.sampled > 1) {
    src += sfmt(" of %d frames (", r.sampled);
    for (size_t i = 0; i < r.sampleFrames.size(); ++i) src += (i ? ", " : "") + std::to_string(r.sampleFrames[i]);
    src += ")";
  }
  con.print(label("estimate") + con.dim(src + sfmt(" (%.1fs) · surface dimension %.2f · typically within ±10%%",
                                                   r.trialSeconds, e.dimension)));
  std::string per;
  for (size_t gi = 0; gi < fp.grids.size() && fp.grids.size() > 1; ++gi)
    per += std::string(per.empty() ? "" : ", ") + gridName(fp.grids[gi]) + " " + fmtBytes(e.gridBytes[gi]);
  con.print(label("") + joinDot({"active voxels ~" + fmtCount(e.activeVoxels), "leaves ~" + fmtCount(e.leaves),
                                 "solid tiles ~" + fmtCount(e.tiles)}) +
            (r.sampled > 1 ? con.dim(sfmt("  (frame %d)", r.sampleFrames.front())) : ""));
  const auto bytes = [](double v) { return fmtBytes(v); };
  const auto dur = [](double v) { return fmtDuration(v); };
  if (frameCount > 1) {
    const double total = r.fileMean * double(rendered);
    std::string fileLine = "file size ~" + con.bold(range(r.fileMin, r.fileMax, bytes)) + " per frame";
    if (r.sampled == 1 && !per.empty()) fileLine += con.dim(" (" + per + ")");
    fileLine += con.dim(" · ") + "animation total ~" + con.bold(fmtBytes(total)) +
                con.dim(rendered < frameCount ? sfmt(" for the %zu different frames", rendered)
                                              : sfmt(" for %zu frames", frameCount));
    con.print(label("") + fileLine);
  } else {
    std::string fileLine = "file size ~" + con.bold(fmtBytes(e.fileBytes));
    if (!per.empty()) fileLine += con.dim(" (" + per + ")");
    con.print(label("") + fileLine);
  }
  con.print(label("") + joinDot({"RAM here ~" + fmtBytes(r.peakMax) + " peak",
                                 "Blender ~" + fmtBytes(r.blenderMax) + " RAM when loaded (float32 in memory)"}));
  std::string timeLine = "compute ~" + range(r.secMin, r.secMax, dur) + (frameCount > 1 ? " per frame" : "");
  if (frameCount > 1) timeLine += con.dim(" · ") + "animation ~" + con.bold(fmtDuration(r.secMean * double(rendered)));
  if (r.costs.size() > 2) {
    const size_t worst = size_t(std::max_element(r.costs.begin(), r.costs.end()) - r.costs.begin());
    size_t at = 0;
    while (at < groupOf.size() && groupOf[at] != worst) ++at;
    if (r.costs[worst] > 1.15 * r.secMean && at < frames.size()) timeLine += con.dim(" · ") + sfmt("frame %d takes longest", frames[at]);
  }
  con.print(label("") + timeLine + con.dim(sfmt(" · ~%s fractal iterations", fmtCount(e.iterations).c_str())) +
            (frameCount > 1 ? con.dim(" (first frame)") : ""));
  const double ramGB = double(sys.ramBytes) / double(1ull << 30);
  if (r.blenderMax > 0.6 * double(sys.ramBytes))
    con.warn(sfmt("Blender may need ~%s to load this, which is close to or above this %s's %s GB RAM. "
                  "Precision does not change this (Blender holds every value as 32-bit float); a lower "
                  "resolution does: 3/4 of it needs about half the RAM.",
                  fmtBytes(r.blenderMax).c_str(), kMachineWord, fmtNum(ramGB, 1).c_str()));
  if (!r.thinFrames.empty()) {
    std::string which = "this shape has";
    if (frameCount > 1) {
      which = r.thinFrames.size() > 1 ? "frames " : "frame ";
      for (size_t i = 0; i < r.thinFrames.size(); ++i) which += (i ? ", " : "") + std::to_string(r.thinFrames[i]);
      which += r.thinFrames.size() > 1 ? " have" : " has";
    }
    con.warn(which + std::string(" almost nothing solid, only a thin film, and would look nearly empty in a render. ") +
                     (fp.mandelbox && !fp.mesh.path.empty() ? "A lower box_iterations, a box_scale near 2 or -1.5, or a box_depth below 100 make it more solid." : "Fewer iterations or Julia values closer to 0 make the shape solid."));
  }
  // Disk space: the frames, plus the zips, which hold one full copy of each different frame they contain.
  double frameBytes = r.fileMean * double(rendered), zipBytes = 0;
  const double zipN = params.constant("zip_every"), zipGB = params.constant("zip_every_gb");
  if (frameCount > 1 && (zipN > 0 || zipGB > 0)) {
    const bool copies = params.text("zip_repeats") == "copy";
    const double each = r.fileMean * kZipRatio;
    std::set<size_t> in;
    double held = 0, biggest = 0;
    size_t count = 0, zips = 0;
    for (size_t g : groupOf) {
      const double add = copies || !in.count(g) ? each : 0;
      if (count && ((zipN > 0 && double(count) >= zipN) || (zipGB > 0 && held + add > zipGB * 1e9))) {
        biggest = std::max(biggest, held);
        in.clear();
        held = 0;
        count = 0;
      }
      if (count++ == 0) ++zips;
      const double put = copies || in.insert(g).second ? each : 0;
      held += put;
      zipBytes += put;
    }
    biggest = std::max(biggest, held);
    con.print(label("") + joinDot({sfmt("~%zu zip%s", zips, zips == 1 ? "" : "s"), "~" + fmtBytes(biggest) + " for the largest",
                                   "~" + con.bold(fmtBytes(zipBytes)) + " in total"}));
    if (params.boolean("zip_delete")) frameBytes = biggest / kZipRatio;  // only the frames not zipped yet
  }
  const double need = frameBytes + zipBytes, have = freeDiskBytes(params.outputPattern());
  if (have >= 0 && need > have)
    con.warn(sfmt("this needs about %s of disk space%s, and only %s is free", fmtBytes(need).c_str(),
                  zipBytes > 0 ? sfmt(" (%s frames, %s zips)", fmtBytes(frameBytes).c_str(), fmtBytes(zipBytes).c_str()).c_str() : "",
                  fmtBytes(have).c_str()));
  else if (need > 200e9)
    con.warn("the animation will need about " + fmtBytes(need) + " of disk space");
  event("estimate", qv::Json::object()
                        .set("frames", int(frameCount)).set("different", int(rendered)).set("tried", r.sampled)
                        .set("fileMin", r.fileMin).set("fileMax", r.fileMax).set("files", r.fileMean * double(rendered)).set("zips", zipBytes)
                        .set("disk", need).set("free", double(have))
                        .set("secondsMin", r.secMin).set("secondsMax", r.secMax).set("seconds", r.secMean * double(rendered))
                        .set("ram", double(r.peakMax)).set("ramOpen", double(r.blenderMax)).set("ramHere", double(sys.ramBytes))
                        .set("voxels", double(e.activeVoxels))
                        .set("costs", frameCount > 1 && !r.costs.empty() ? costsOf(r, frames, groupOf) : qv::Json()));
}

// Learns from the frames that are done how good the estimate is, and says how long the rest will take.
struct Forecast {
  const std::vector<double>* costs = nullptr;  // of every different frame, or null without an estimate
  double expected = 0, took = 0;               // of the finished ones
  double rest = 0;                             // expected for those after the one that is being baked
  double now = 0;                              // and for that one
  // seconds and share: what the current frame has taken, and how much of it is done.
  double left(double seconds, double share) const {
    // Until something is known, the estimate counts as much as two frames.
    const double trust = 2 * (expected + rest + now) / double(std::max<size_t>(1, costs->size()));
    const double pace = (took + trust + (share > 0.25 ? seconds : 0)) / std::max(1e-9, expected + trust + (share > 0.25 ? now * share : 0));
    const double own = share > 0.25 ? seconds * (1 - share) / share : std::max(0.0, now * pace - seconds);
    return own + rest * pace;
  }
};

struct FrameOutcome {
  bool ok = false, skipped = false;
  LinkKind link = LinkKind::Failed;  // set when the frame repeats an earlier one
  std::string path;
  double seconds = 0;
  uint64_t fileBytes = 0, active = 0, leaves = 0, tiles = 0, samples = 0, iterations = 0;
  std::vector<uint64_t> gridBytes;
};

// same: an earlier frame of this run with identical settings (or null); its file is
// linked instead of computing it again. left: frames still to compute after this one.
FrameOutcome renderFrame(ThreadPool& pool, ShapesOfBake& shapes, const ParamSet& params, const FrameParams& fp, const VolumeGeometry& geo,
                         size_t index, size_t count, size_t left, const FrameOutcome* same, double animStart,
                         double animDone, const Forecast& forecast, std::string& err) {
  FrameOutcome out;
  out.path = params.outputPath(fp.frame);
  const bool anim = count > 1;
  if (params.boolean("resume") && fileExists(out.path)) {
    out.ok = out.skipped = true;
    con.print("  " + con.dim(sfmt("↷ frame %d exists, skipped (resume): %s", fp.frame, out.path.c_str())));
    return out;
  }
  if (!ensureParentDir(out.path, err)) return out;
  if (same && fileExists(same->path)) {
    std::string why;  // if linking fails, the frame is simply rendered
    const LinkKind k = linkOrCopyFile(same->path, out.path, why);
    if (k != LinkKind::Failed) {
      const std::string path = out.path;
      out = *same;
      out.path = path;
      out.link = k;
      out.seconds = 0;
      con.print("  " + con.green("=") + " " + con.bold(sfmt("frame %d", fp.frame)) +
                con.dim(sfmt("  [%zu/%zu]  same as %s, %s", index + 1, count, baseName(same->path).c_str(),
                             k == LinkKind::Linked ? "linked (no extra disk space)" : "copied")));
      return out;
    }
  }

  // Header line with the values of animated parameters.
  std::string head = "  " + con.bold(con.cyan("▶ frame " + std::to_string(fp.frame)));
  if (anim) head += con.dim(sfmt("  [%zu/%zu]", index + 1, count));
  std::vector<std::string> vals;
  for (const auto& n : params.animatedNames()) {
    const double v = n == "rotation_x" ? fp.rotX : n == "rotation_y" ? fp.rotY : n == "rotation_z" ? fp.rotZ : params.valueAt(n, fp.frame);
    vals.push_back(n + " " + fmtNum(v, 4));
  }
  if (!vals.empty()) head += "  " + joinDot(vals);
  else if (!anim) head += "  " + fractalSummary(fp);
  // Animations print one line per frame (the full breakdown with -v).
  const bool compact = anim && !con.verbose;
  if (!compact) con.print(head);
  const std::string frameTag = sfmt("frame %d [%zu/%zu]", fp.frame, index + 1, count);

  const double t0 = nowSeconds();
  LiveProgress live;
  BuildOptions opt;
  opt.live = &live;
  opt.memoryLimit = uint64_t(fp.memoryLimitGB * 1e9);
  opt.spillDir = dirName(out.path);
  opt.spillPrefix = baseName(out.path);
  double lastEvent = 0;
  opt.tick = [&] {
    const int ph = live.phase.load();
    const double el = nowSeconds() - live.phaseStart;
    if (gEvents && (ph == 1 || ph == 2) && nowSeconds() - lastEvent > 0.2) {
      lastEvent = nowSeconds();
      const double all = ph == 1 ? double(live.nodesTotal) : double(live.bricksActive.load());
      const double f = all > 0 ? (ph == 1 ? double(live.nodesScanned) : double(live.bricksDone.load())) / all : 0;
      qv::Json j = qv::Json::object();
      j.set("frame", fp.frame).set("index", int(index) + 1).set("count", int(count)).set("phase", ph == 1 ? "scan" : "evaluate").set("fraction", f);
      const double eta = ph == 2 && f > 0.003 ? el * (1 - f) / f : -1;
      if (forecast.costs) {
        j.set("eta", forecast.left(nowSeconds() - t0, ph == 2 ? f : 0));
      } else if (eta >= 0) {
        const double perFrame = animDone > 0 ? (nowSeconds() - el - animStart) / animDone : el + eta;
        j.set("eta", eta + double(left) * perFrame);
      }
      j.set("ram", double(currentMemoryBytes()));
      event("progress", j);
    }
    if (ph == 1) {
      const double f = live.nodesTotal ? double(live.nodesScanned) / double(live.nodesTotal) : 0;
      con.live({"    " + con.cyan(compact ? frameTag + "  scan" : "scan    "), con.bar(f, 24), sfmt("%3.0f%%", f * 100),
                sfmt("%s/%s nodes", fmtCount(double(live.nodesScanned)).c_str(),
                     fmtCount(double(live.nodesTotal)).c_str())});
    } else if (ph == 2) {
      const double act = double(live.bricksActive.load()), done = double(live.bricksDone.load());
      const double f = act > 0 ? done / act : 1.0;
      const double eta = f > 0.003 ? el * (1 - f) / f : NAN;
      std::vector<std::string> seg = {
          "    " + con.cyan(compact ? frameTag : "evaluate"), con.bar(f, 24), sfmt("%5.1f%%", f * 100),
          "ETA " + con.bold(fmtDuration(eta)),
          sfmt("bricks %s/%s", fmtCount(done).c_str(), fmtCount(act).c_str()),
          fmtCount(double(live.samples) / std::max(el, 1e-3)) + "vox/s",
          "leaves " + fmtCount(double(live.leaves)), "tiles " + fmtCount(double(live.tiles)),
          "out " + fmtBytes(double(live.bytesOut)), "RAM " + fmtBytes(double(currentMemoryBytes()))};
      if (anim && forecast.costs) {
        seg.insert(seg.begin() + 4, "animation ETA " + con.bold(fmtDuration(forecast.left(nowSeconds() - t0, f))));
      } else if (anim && animDone > 0) {
        // Remaining frames at the average pace so far, plus this frame's ETA.
        const double perFrame = (nowSeconds() - el - animStart) / animDone;
        if (std::isfinite(eta))
          seg.insert(seg.begin() + 4, "animation ETA " + con.bold(fmtDuration(eta + double(left) * perFrame)));
      }
      con.live(seg);
    }
  };

  VolumeBuilder builder(pool);
  std::vector<GridOutput> grids;
  BuildStats bs;
  if (!builder.build(fp, geo, opt, grids, bs, err)) {
    con.endLive();
    return out;
  }
  con.endLive();
  if (!addEffects(fp, geo, grids, err, {opt.memoryLimit, opt.spillDir, opt.spillPrefix}, params.isAnimation() ? &shapes : nullptr)) return out;

  uint64_t active = 0, leaves = 0, tiles = 0;
  if (!grids.empty()) {
    active = grids[0].stats.activeVoxels;
    leaves = grids[0].stats.leaves;
    tiles = grids[0].stats.tiles;
  }
  const double occ = bs.bricksTotal ? 100.0 * double(bs.bricksActive) / double(bs.bricksTotal) : 0;
  if (!compact) con.print("    " + con.cyan("scan      ") +
            joinDot({sfmt("%s bricks of 32³ → %s near the fractal (%.1f%%)", fmtCount(double(bs.bricksTotal)).c_str(),
                          fmtCount(double(bs.bricksActive)).c_str(), occ)}) +
            con.dim(sfmt("  %.2fs", bs.scanSeconds)));
  if (!compact) con.print("    " + con.cyan("evaluate  ") +
            joinDot({fmtCount(double(bs.samples)) + " voxel samples", fmtCount(double(bs.iterations)) + " iterations",
                     fmtCount(double(leaves)) + " leaves", fmtCount(double(tiles)) + " solid tiles",
                     fmtCount(double(active)) + " active voxels"}) +
            con.dim(sfmt("  %.2fs", bs.evalSeconds)));
  if (con.verbose) {
    con.detail(sfmt("              %s path · %.0f M samples/s · %.0f M iterations/s · %.1f iterations per sample",
                    bs.fastPath ? "fast integer-power" : kGeneralPathName,
                    bs.samples / std::max(bs.evalSeconds, 1e-6) / 1e6,
                    bs.iterations / std::max(bs.evalSeconds, 1e-6) / 1e6,
                    bs.samples ? double(bs.iterations) / double(bs.samples) : 0.0));
    for (const auto& g : grids) {
      const double mean = g.stats.activeVoxels ? g.stats.sum / double(g.stats.activeVoxels) : 0;
      con.detail(sfmt("              grid %-9s %s leaves · %s tiles · %s nodes · values %.4g…%.4g (mean %.4g) · "
                      "bbox [%d,%d,%d]…[%d,%d,%d] · %s buffered (%s spilled to disk)",
                      g.name().c_str(), fmtCount(double(g.stats.leaves)).c_str(),
                      fmtCount(double(g.stats.tiles)).c_str(), fmtCount(double(g.stats.nodes4)).c_str(),
                      double(g.stats.minV), double(g.stats.maxV), mean, g.stats.bbmin[0], g.stats.bbmin[1],
                      g.stats.bbmin[2], g.stats.bbmax[0], g.stats.bbmax[1], g.stats.bbmax[2],
                      fmtBytes(double(g.buffers.size())).c_str(), fmtBytes(double(g.buffers.bytesOnDisk())).c_str()));
    }
  }
  if (active <= (geo.markCorners ? 8u : 0u)) con.warn("this frame has no active voxels (the file will be empty)");

  // Write the file.
  const double tw = nowSeconds();
  con.live({"    " + con.cyan(compact ? frameTag + "  write" : "write   "), "writing " + out.path + " …"});
  VdbWriteResult wr;
  if (!writeVdbFile(out.path, grids, geo, fp, wr, err)) {
    con.endLive();
    return out;
  }
  con.endLive();
  const double writeSec = nowSeconds() - tw;
  std::string per;
  for (size_t gi = 0; gi < grids.size(); ++gi)
    per += std::string(per.empty() ? "" : ", ") + grids[gi].name() + " " + fmtBytes(double(wr.gridBytes[gi]));
  if (!compact) con.print("    " + con.cyan("write     ") + con.bold(fmtBytes(double(wr.fileBytes))) + " → " + out.path +
            con.dim("  (" + per + sfmt(", %.0f MB/s)", wr.fileBytes / std::max(writeSec, 1e-6) / 1e6)) +
            con.dim(sfmt("  %.2fs", writeSec)));

  uint64_t blender = 0;
  for (const auto& g : grids) blender += openvdbMemoryBytes(g.stats.leaves, g.stats.nodes4, 1);
  out.seconds = nowSeconds() - t0;
  out.ok = true;
  out.fileBytes = wr.fileBytes;
  out.gridBytes = wr.gridBytes;
  out.active = active;
  out.leaves = leaves;
  out.tiles = tiles;
  out.samples = bs.samples;
  out.iterations = bs.iterations;

  std::vector<std::string> done = {fmtDuration(out.seconds), "peak RAM " + fmtBytes(double(peakMemoryBytes())),
                                   "Blender ≈ " + fmtBytes(double(blender)) + " when loaded"};
  if (anim) {
    const double framesDone = animDone + 1;
    const double avg = (nowSeconds() - animStart) / framesDone;
    done.push_back(sfmt("animation %zu/%zu", index + 1, count));
    if (left > 0) done.push_back("ETA " + con.bold(fmtDuration(forecast.costs ? forecast.rest * (forecast.took + out.seconds + 2 * avg) / (forecast.expected + forecast.now + 2 * avg) : avg * double(left))));
  }
  if (compact) {
    std::string line = "  " + con.green("✔") + " " + con.bold(sfmt("frame %d", fp.frame)) +
                       con.dim(sfmt("  [%zu/%zu]  ", index + 1, count));
    if (!vals.empty()) line += joinDot(vals) + con.dim("  ·  ");
    std::vector<std::string> seg = {con.bold(fmtBytes(double(wr.fileBytes))), fmtCount(double(active)) + " voxels",
                                    fmtDuration(out.seconds)};
    for (size_t i = 4; i < done.size(); ++i) seg.push_back(done[i]);  // animation ETA
    con.print(line + joinDot(seg));
  } else {
    con.print("    " + con.green("✔ done    ") + joinDot(done));
  }
  return out;
}

// Brute-force dense evaluation of the density grid (no culling, no tiles) for testing.
bool referenceDump(ThreadPool& pool, const FrameParams& fp, const VolumeGeometry& geo, const std::string& path,
                   std::string& err) {
  const uint64_t nx = geo.dim(0), ny = geo.dim(1), nz = geo.dim(2);
  if (double(nx) * ny * nz > 600.0 * 600 * 600) {
    err = "reference dump is limited to ~600^3 voxels";
    return false;
  }
  std::vector<float> data(size_t(nx * ny * nz), 0.0f);
  const FractalSetup setup = FractalSetup::from(fp, geo.h);
  std::vector<std::unique_ptr<Evaluator>> evals;
  for (int i = 0; i < pool.size(); ++i) evals.push_back(std::make_unique<Evaluator>(setup));
  parallelFor(pool, size_t(nx), 1, [&](size_t b, size_t e, int wi) {
    std::vector<double> px(nz), py(nz), pz(nz);
    std::vector<Sample> s(nz);
    for (size_t i = b; i < e; ++i)
      for (uint64_t j = 0; j < ny; ++j) {
        for (uint64_t k = 0; k < nz; ++k) {
          px[k] = (geo.imin[0] + double(i)) * geo.h;
          py[k] = (geo.imin[1] + double(j)) * geo.h;
          pz[k] = (geo.imin[2] + double(k)) * geo.h;
        }
        evals[size_t(wi)]->eval(px.data(), py.data(), pz.data(), int(nz), s.data());
        for (uint64_t k = 0; k < nz; ++k) {
          const float d = s[k].density;
          data[size_t((i * ny + j) * nz + k)] = d > float(fp.threshold) ? d * float(fp.densityScale) : 0.0f;
        }
      }
  });
  FILE* f = px::openFile(path.c_str(), "wb");
  if (!f) {
    err = "cannot write " + path;
    return false;
  }
  std::fwrite(data.data(), 4, data.size(), f);
  std::fclose(f);
  std::ofstream js(px::pathOf(path + ".json"));
  js << "{\"imin\": [" << geo.imin[0] << ", " << geo.imin[1] << ", " << geo.imin[2] << "], \"dims\": [" << nx
     << ", " << ny << ", " << nz << "], \"voxel_size\": " << sfmt("%.17g", geo.h) << "}\n";
  double sum = 0;
  uint64_t active = 0;
  for (float v : data) {
    sum += v;
    active += v > 0;
  }
  con.print(sfmt("  reference dump: %s (%llu active, sum %.6f)", path.c_str(), (unsigned long long)active, sum));
  return true;
}

// Per-frame CSV report, one row per frame sorted by frame number. It is
// rewritten after every frame, so it is complete even if the run is stopped,
// and a resumed run replaces the rows of the frames it renders again.
class CsvReport {
 public:
  // Starts the table. Rows of an earlier, stopped bake are kept if the columns are the same.
  bool open(const std::string& path, const FrameParams& fp, bool keepExisting) {
    path_ = path;
    header_ = "frame,file,seconds,file_bytes";
    for (GridKind k : fp.grids) header_ += std::string(",") + gridName(k) + "_bytes";
    for (const std::string& name : effectNames(fp)) header_ += "," + name + "_bytes";
    header_ += ",active_voxels,leaves,solid_tiles,voxel_samples,iterations_computed,power,iterations,bailout,"
               "theta_phase,phi_phase,julia_mix,julia_x,julia_y,julia_z,edge,density_scale";
    const std::string before = header_;  // reports from before rotation was added
    header_ += ",rotation_x,rotation_y,rotation_z";
    if (keepExisting) {
      std::ifstream in(px::pathOf(path));
      std::string line;
      if (in && std::getline(in, line) && (line == header_ || line == before)) {
        const std::string pad = line == before ? ",0,0,0" : "";
        while (std::getline(in, line)) {
          long long f = 0;
          if (!line.empty() && parseInteger(line.substr(0, line.find(',')), f)) rows_[int(f)] = line + pad;
        }
      }
    }
    std::string err;
    active_ = ensureParentDir(path, err);
    return active_;
  }
  explicit operator bool() const { return active_; }
  void add(int frame, const std::string& row) {
    rows_[frame] = row;
    const std::string tmp = path_ + ".part";
    {
      std::ofstream out(px::pathOf(tmp), std::ios::trunc);
      out << header_ << "\n";
      for (const auto& [f, r] : rows_) out << r << "\n";
      if (!out) return;
    }
    px::rename(tmp.c_str(), path_.c_str());
  }

 private:
  std::string path_, header_;
  std::map<int, std::string> rows_;
  bool active_ = false;
};

// Packs finished frames into zips next to them: a new zip every N frames and/or
// before one passes a size limit. Each zip is complete in itself.
class FrameZips {
 public:
  FrameZips(ThreadPool& pool, const ParamSet& params, bool animation)
      : pool_(pool), params_(params), every_(size_t(params.constant("zip_every"))),
        limit_(params.constant("zip_every_gb") * 1e9), delete_(params.boolean("zip_delete")),
        copies_(params.text("zip_repeats") == "copy") {
    on_ = animation && (every_ > 0 || limit_ > 0);
    if (animation && (on_ || params.boolean("resume"))) findOld();
  }
  ~FrameZips() { deleteZipped(""); }  // a stopped run may still hold one for the next frame
  bool on() const { return on_; }
  bool deletes() const { return on_ && delete_; }
  size_t zips() const { return zips_; }
  uint64_t bytes() const { return bytes_; }
  size_t oldZips() const { return old_.size(); }

  // The zip from an earlier run that already holds this frame, or null.
  const std::string* find(int frame) const {
    const auto it = packed_.find(baseName(params_.outputPath(frame)));
    return it == packed_.end() ? nullptr : &it->second;
  }

  // group: frames with the same group were computed from the same settings. source: the file
  // this frame was linked from, if it was. keep: a file later frames still need.
  bool add(int frame, const std::string& path, size_t group, const std::string& source, const std::string& keep,
           std::string& err) {
    for (bool retry : {false, true}) {
      if (!zip_.isOpen()) {
        first_ = frame;
        if (!zip_.open(params_.outputStem() + sfmt("_%04d.zip.part", frame), err)) return false;
      }
      const std::string name = baseName(path);
      const auto it = full_.find(group);
      const bool repeat = !copies_ && it != full_.end() &&
                          ((!source.empty() && it->second.same.count(source)) || sameContents(it->second.path, path));
      if (repeat) {
        if (!zip_.addLink(name, baseName(it->second.path), err)) return false;
      } else if (!zip_.addFile(pool_, path, name, [&](double f) { live(sfmt("adding frame %d", frame), f); }, err)) {
        con.endLive();
        return false;
      }
      con.endLive();
      if (!retry && limit_ > 0 && zip_.count() > 1 && double(zip_.bytes()) > limit_) {
        // Doesn't fit: close this zip without the frame and put it in the next one.
        zip_.removeLast();
        if (!finish(keep, err)) return false;
        continue;
      }
      if (repeat) it->second.same.insert(path);
      else full_[group] = {path, {path}};
      files_.push_back(path);
      last_ = frame;
      break;
    }
    if (limit_ > 0 && double(zip_.bytes()) > limit_)
      con.warn(sfmt("frame %d alone is %s zipped, more than zip_every_gb", frame, fmtBytes(double(zip_.bytes())).c_str()));
    return every_ == 0 || zip_.count() < every_ || finish(keep, err);
  }

  // Closes the open ZIP file, checks it, and only then deletes what is in it.
  bool finish(const std::string& keep, std::string& err) {
    if (!zip_.isOpen()) {
      deleteZipped(keep);
      return true;
    }
    const std::string path = params_.zipPath(first_, last_);
    const size_t n = zip_.count();
    const uint64_t size = zip_.bytes();
    live("saving", 0);
    if (!zip_.finish(pool_, path, delete_, [&](double f) { live("checking", f); }, err)) {
      con.endLive();
      return false;
    }
    con.endLive();
    ++zips_;
    bytes_ += size;
    full_.clear();
    if (delete_) done_.insert(files_.begin(), files_.end());
    files_.clear();
    const bool deleted = deleteZipped(keep);
    con.print("  " + con.magenta("▣") + " " + con.bold(baseName(path)) + con.dim("  ·  ") +
              joinDot({sfmt("%zu frame%s", n, n == 1 ? "" : "s"), con.bold(fmtBytes(double(size))),
                       delete_ && deleted ? "checked, .vdb files deleted" : ""}));
    return true;
  }

 private:
  struct Full {
    std::string path;            // stored in full in the open zip
    std::set<std::string> same;  // files known to be identical to it
  };

  // Deletes the frames that are safely in a finished zip, except `keep`.
  bool deleteZipped(const std::string& keep) {
    bool ok = true;
    for (auto it = done_.begin(); it != done_.end();) {
      if (*it == keep) {
        ++it;
        continue;
      }
      if (px::unlink(it->c_str()) != 0 && errno != ENOENT) {
        con.warn("cannot delete '" + *it + "': " + std::strerror(errno));
        ok = false;
      }
      it = done_.erase(it);
    }
    return ok;
  }

  void live(const std::string& what, double f) {
    con.live({"    " + con.cyan("zip"), con.bar(f, 24), sfmt("%5.1f%%", f * 100), what,
              sfmt("%zu in this zip", zip_.count()), fmtBytes(double(zip_.bytes()))});
  }

  // Zips of this output name from earlier runs, and the frames in them.
  void findOld() {
    const std::string stem = params_.outputStem(), dir = dirName(stem), prefix = baseName(stem) + "_";
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(std::filesystem::path(reinterpret_cast<const char8_t*>(dir.c_str())), ec)) {
      const auto u = e.path().filename().u8string();
      const std::string name(reinterpret_cast<const char*>(u.data()), u.size());
      if (name.rfind(prefix, 0) != 0 || name.size() < 4 || name.substr(name.size() - 4) != ".zip") continue;
      std::vector<std::string> names;
      if (!zipNames(dir + "/" + name, names)) continue;
      bool ours = false;
      for (int f : params_.frameList()) ours |= names.end() != std::find(names.begin(), names.end(), baseName(params_.outputPath(f)));
      if (ours) old_.insert(name);
      for (const auto& n : names) packed_[n] = name;
    }
  }

  ThreadPool& pool_;
  const ParamSet& params_;
  size_t every_;
  double limit_;
  bool delete_, copies_, on_ = false;
  ZipWriter zip_;
  int first_ = 0, last_ = 0;
  std::map<size_t, Full> full_;      // per group, in the open zip
  std::vector<std::string> files_;   // frames in the open zip
  std::set<std::string> done_;       // zipped, checked, and waiting to be deleted
  std::map<std::string, std::string> packed_;  // frame file -> old zip holding it
  std::set<std::string> old_;
  size_t zips_ = 0;
  uint64_t bytes_ = 0;
};

// The whole bake: read the settings, find the box, estimate, then one frame after another.
int runBake(int argc, char** argv, FrameTaker* taker);

}  // namespace

int bakeMain(int argc, char** argv, FrameTaker* taker) {
  try {
    return runBake(argc, argv, taker);
  } catch (const std::exception& e) {  // such as a mesh file that is missing in the middle of an animation
    con.endLive();
    return failed(e.what());
  }
}

namespace {
int runBake(int argc, char** argv, FrameTaker* taker) {
  qv::onStopRequest(onSignal);

  Cli cli;
  std::string err;
  if (!parseCli(argc, argv, cli, err)) {
    con.init(false);
    con.error(err);
    std::fprintf(stderr, "Run with --help for usage.\n");
    return 2;
  }
  con.init(cli.noColor);
  con.quiet = cli.quiet;
  con.verbose = cli.verbose;
  if (cli.help) {
    ParamSet::printHelp(false);
    return 0;
  }
  if (cli.helpParams) {
    ParamSet::printHelp(true);
    return 0;
  }
  if (cli.version) {
    std::printf("quasivol bake %s\n", kVersion);
    return 0;
  }

  ParamSet params;
  for (const auto& cfg : cli.configs)
    if (!params.loadFile(cfg, err)) {
      failed(err);
      return 2;
    }
  for (const auto& [name, value] : cli.sets)
    if (!params.set(name, value, ParamSet::kCommandLine, err)) {
      failed(err);
      return 2;
    }
  if (!params.finalize(err)) {
    failed(err);
    return 2;
  }
  for (const auto& w : params.warnings) con.warn(w);

  std::vector<int> frames = params.frameList();
  if (cli.hasFrame) {
    if (params.isAnimation() && (cli.frame < params.frameStart() || cli.frame > params.frameEnd()))
      con.warn(sfmt("frame %d is outside the range %d-%d; parameters are extrapolated", cli.frame,
                    params.frameStart(), params.frameEnd()));
    frames = {cli.frame};
  }
  FrameParams first = params.evaluate(frames.front());
  const SystemInfo sys = querySystem();
  const int threads = first.threads > 0 ? first.threads : sys.logicalCores;
  ThreadPool pool(threads);
  const double runStart = nowSeconds();

  MeshShape::setPool(&pool);
  KernelChoice kernel{params.text("engine"), params.text("kernel"), params.text("kernel_tool")};
  std::shared_ptr<const MeshShape> mesh;
  if (!first.mesh.path.empty()) {
    if (first.relief.kind != ReliefKind::Formula) kernel = {};
    try {
      params.meshFrames = MeshSource::open(first.mesh.path)->frames;
      mesh = MeshShape::get(params.evaluate(frames.front()).mesh);
      if (first.relief.kind != ReliefKind::None && first.reliefLayout == ReliefLayout::Own && mesh->uv().empty())
        return failed(baseName(first.mesh.path) + " has no UV map. Choose another layout, or unwrap the mesh and export it with its UVs");
    } catch (const std::exception& e) {
      return failed(e.what());
    }
  }
  std::string kernelName;
  if (!prepareKernel(kernel, kernelName, err)) return failed(err);

  if (mesh) first = params.evaluate(frames.front());
  printBanner(sys, threads);
  printSettings(params, first, frames);
  if (kernelActive()) con.print(label("formula") + kernelName);
  if (mesh)
    con.print(label("mesh") + joinDot({baseName(first.mesh.path), fmtCount(double(mesh->triangles)) + " triangles", mesh->source->frames > 1 ? sfmt("%d frames", mesh->source->frames) : "still",
                                       mesh->sheet ? "a sheet" : mesh->open ? "has holes, filled" : "closed"}));
  event("start", qv::Json::object().set("frames", int(frames.size())).set("first", frames.front()).set("last", frames.back()).set("kernel", kernelName));

  // Frames with exactly the same settings (a paused shape, a loop) give exactly
  // the same volume, so only the first of them is rendered; the rest are linked.
  std::vector<int> distinct;                // first frame of each group of identical frames
  std::vector<size_t> groupOf;              // per entry of `frames`: index into `distinct`
  const std::vector<int> boundFrames = params.isAnimation() && !cli.ownBox ? params.frameList() : frames;
  std::vector<int> boundDistinct;
  // Frames whose settings are all equal are calculated once and linked.
  auto findDistinct = [&](const std::vector<int>& list, std::vector<int>& firsts, std::vector<size_t>* group) {
    std::vector<FrameParams> seen;
    for (int f : list) {
      FrameParams p = params.evaluate(f);
      p.frame = 0;
      size_t k = 0;
      while (k < seen.size() && !(seen[k] == p)) ++k;
      if (k == seen.size()) {
        seen.push_back(p);
        firsts.push_back(f);
      }
      if (group) group->push_back(k);
    }
  };
  findDistinct(frames, distinct, &groupOf);
  findDistinct(boundFrames, boundDistinct, nullptr);
  if (distinct.size() < frames.size())
    con.print(label("repeats") + joinDot({sfmt("%zu of %zu frames are different", distinct.size(), frames.size()),
                                          sfmt("the other %zu repeat one exactly and are linked, not rendered",
                                               frames.size() - distinct.size())}));

  // Bounds: for animations use the union over every frame so the voxel grid
  // (and therefore the object in Blender) stays fixed for the whole sequence.
  VolumeGeometry geo;
  if (!computeGeometry(pool, params, boundDistinct, geo, err)) return g_interrupted.load() ? stopped(err) : failed(err);

  if (!cli.referenceDump.empty()) {
    if (!referenceDump(pool, first, geo, cli.referenceDump, err)) {
      con.error(err);
      return 1;
    }
  }

  RunEstimate est;
  if (params.boolean("preflight") || cli.estimateOnly) {
    est = estimateRun(pool, params, distinct, geo);
    if (g_interrupted.load()) {
      return stopped("interrupted");
    }
    if (est.sampled) printEstimate(est, first, frames, distinct.size(), sys, params, groupOf);
    else if (cli.estimateOnly) {
      con.print(label("estimate") + "volume is small; it renders in moments, no estimate needed");
      event("estimate", qv::Json::object().set("small", true).set("frames", int(frames.size())).set("different", int(distinct.size())).set("seconds", est.total()).set("costs", frames.size() > 1 && !est.costs.empty() ? costsOf(est, frames, groupOf) : qv::Json()));
    } else if (frames.size() > 1 && !est.costs.empty()) {
      event("costs", costsOf(est, frames, groupOf));
    }
  }
  if (cli.estimateOnly) return 0;

  // CSV report.
  CsvReport report;
  if (params.boolean("report") && frames.size() > 1)
    report.open(params.reportPath(), first, params.boolean("resume"));

  FrameZips zips(pool, params, frames.size() > 1);
  if (!zips.on() && frames.size() == 1 && (params.constant("zip_every") > 0 || params.constant("zip_every_gb") > 0))
    con.warn("zip_every and zip_every_gb only apply to animations; this frame is not zipped");
  const bool resume = params.boolean("resume");
  if (zips.on() && !resume && zips.oldZips())
    con.warn(sfmt("%zu zip%s from an earlier run %s in the output folder. Only those covering the same frames are replaced.",
                  zips.oldZips(), zips.oldZips() == 1 ? "" : "s", zips.oldZips() == 1 ? "is" : "are"));

  con.print("");
  const double animStart = nowSeconds();
  double framesRendered = 0;
  uint64_t totalBytes = 0, totalActive = 0;
  size_t written = 0, skipped = 0, linked = 0, copied = 0;
  std::vector<FrameOutcome> rendered(distinct.size());  // filled as each group's first frame is rendered
  size_t started = 0;                                   // groups reached so far
  Forecast forecast;
  ShapesOfBake shapes(pool, params, geo);
  for (size_t i = 0; i < frames.size(); ++i) {
    if (g_interrupted.load()) break;
    const FrameParams fp = params.evaluate(frames[i]);
    FrameOutcome& group = rendered[groupOf[i]];
    started = std::max(started, groupOf[i] + 1);
    if (taker && group.ok) {  // its file is gone already
      const std::string path = params.outputPath(fp.frame);
      if (!taker->repeat(fp.frame, path, group.path, err)) return failed(sfmt("frame %d: %s", fp.frame, err.c_str()));
      event("frame", qv::Json::object().set("frame", fp.frame).set("index", int(i)).set("path", path).set("bytes", double(group.fileBytes)).set("voxels", double(group.active)).set("seconds", 0));
      ++written, ++linked;
      continue;
    }
    // Of the files already written, only the one the next frame repeats is still needed.
    auto keep = [&] {
      return i + 1 < frames.size() && rendered[groupOf[i + 1]].ok ? rendered[groupOf[i + 1]].path : std::string();
    };
    auto zipFailed = [&] {
      con.error(g_interrupted.load() ? "interrupted; the unfinished zip was removed, its .vdb files are kept"
                                     : err + ". The finished .vdb files are kept; run again with --resume on to continue");
      return g_interrupted.load() ? 130 : 1;
    };
    if (const std::string* zip = resume ? zips.find(frames[i]) : nullptr) {
      con.print("  " + con.dim(sfmt("↷ frame %d is already in %s, skipped (resume)", frames[i], zip->c_str())));
      ++skipped;
      if (!zips.finish(keep(), err)) return zipFailed();  // keeps each zip to one run of frames
      continue;
    }
    if (!est.costs.empty()) {
      forecast.costs = &est.costs, forecast.now = est.costs[groupOf[i]], forecast.rest = 0;
      for (size_t k = started; k < est.costs.size(); ++k) forecast.rest += est.costs[k];
    }
    FrameOutcome r = renderFrame(pool, shapes, params, fp, geo, i, frames.size(), distinct.size() - started,
                                 group.ok ? &group : nullptr, animStart, framesRendered, forecast, err);
    if (!r.ok) {
      if (g_interrupted.load()) {
        return stopped("interrupted; frame " + std::to_string(fp.frame) + " was not written (temp files removed)");
      }
      return failed(sfmt("frame %d: %s", fp.frame, err.c_str()));
    }
    event("frame", qv::Json::object().set("frame", fp.frame).set("index", int(i)).set("path", r.path).set("bytes", double(r.fileBytes)).set("voxels", double(r.active)).set("seconds", r.seconds).set("skipped", r.skipped));
    if (r.skipped) {
      ++skipped;
      if (zips.on() && !zips.add(fp.frame, r.path, groupOf[i], "", keep(), err)) return zipFailed();
      continue;
    }
    ++written;
    if (r.link == LinkKind::Failed) {
      group = r;
      framesRendered += 1;
      if (forecast.costs) forecast.expected += forecast.now, forecast.took += r.seconds;
      totalActive += r.active;
    }
    linked += r.link == LinkKind::Linked;
    copied += r.link == LinkKind::Copied;
    if (r.link != LinkKind::Linked) totalBytes += r.fileBytes;
    if (report) {
      std::string row = sfmt("%d,%s,%.3f,%llu", fp.frame, r.path.c_str(), r.seconds, (unsigned long long)r.fileBytes);
      for (uint64_t gb : r.gridBytes) row += sfmt(",%llu", (unsigned long long)gb);
      row += sfmt(",%llu,%llu,%llu,%llu,%llu,", (unsigned long long)r.active, (unsigned long long)r.leaves,
                  (unsigned long long)r.tiles, (unsigned long long)r.samples, (unsigned long long)r.iterations);
      row += sfmt("%.6g,%.6g,%.6g,%.6g,%.6g,%.6g,%.6g,%.6g,%.6g,%.6g,%.6g,%.6g,%.6g,%.6g", fp.power, fp.iterations, fp.bailout,
                  fp.thetaPhase, fp.phiPhase, fp.juliaMix, fp.juliaX, fp.juliaY, fp.juliaZ, fp.edge, fp.densityScale,
                  fp.rotX, fp.rotY, fp.rotZ);
      report.add(fp.frame, row);
    }
    if (taker && !taker->take(fp.frame, int(frames.size()), r.path, err)) return g_interrupted.load() ? stopped("interrupted") : failed(sfmt("frame %d: %s", fp.frame, err.c_str()));
    if (zips.on()) {
      const std::string source = r.link == LinkKind::Failed ? "" : group.path;
      if (!zips.add(fp.frame, r.path, groupOf[i], source, keep(), err)) return zipFailed();
    }
  }
  if (!g_interrupted.load() && zips.on() && !zips.finish("", err)) {
    con.error(err + ". The finished .vdb files are kept");
    return 1;
  }
  if (g_interrupted.load()) {
    return stopped("interrupted");
  }

  const double total = nowSeconds() - runStart;
  qv::Json finished = qv::Json::object();
  finished.set("path", frames.size() > 1 ? params.outputPattern() : params.outputPath(frames.front())).set("frames", int(frames.size())).set("bytes", double(totalBytes)).set("seconds", total);
  if (framesRendered > 0) finished.set("voxels", double(totalActive));  // 0: nothing of the fractal is in there
  event("done", finished);
  const bool wasQuiet = con.quiet;
  con.quiet = false;
  con.print("");
  if (frames.size() > 1) {
    std::vector<std::string> s = {sfmt("%zu frame%s written", written, written == 1 ? "" : "s")};
    if (linked) s.push_back(sfmt("%zu of them linked repeats", linked));
    if (copied) s.push_back(sfmt("%zu of them copied repeats (this disk can't link files)", copied));
    if (skipped) s.push_back(sfmt("%zu skipped", skipped));
    s.push_back(fmtBytes(double(totalBytes)) + (zips.deletes() ? " of frames" : " on disk"));
    if (zips.zips()) s.push_back(sfmt("%zu zip%s, ", zips.zips(), zips.zips() == 1 ? "" : "s") + fmtBytes(double(zips.bytes())));
    if (framesRendered > 0)
      s.push_back("avg " + fmtDuration((nowSeconds() - animStart) / framesRendered) + " and " +
                  fmtBytes(double(totalBytes) / (framesRendered + double(copied))) + " per rendered frame");
    s.push_back("total " + fmtDuration(total));
    con.print("  " + con.green(con.bold("✔ animation complete  ")) + joinDot(s));
    if (report) con.print(label("report") + params.reportPath());
    con.print(label("blender") + (zips.deletes() ? "unpack every zip into one folder, then " : "") +
              "Add → Volume → Import OpenVDB, pick the first frame; Blender detects the sequence");
  } else {
    con.print("  " + con.green(con.bold("✔ complete  ")) +
              joinDot({params.outputPath(frames.front()), fmtBytes(double(totalBytes)),
                       fmtCount(double(totalActive)) + " active voxels", "total " + fmtDuration(total)}));
    con.print(label("blender") + "Add → Volume → Import OpenVDB (grid name: density)");
  }
  con.quiet = wasQuiet;
  return 0;
}
}  // namespace
