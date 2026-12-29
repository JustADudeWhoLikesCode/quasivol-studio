// Parameters: defaults, config-file parsing, command-line overrides, keyframes
// and per-frame evaluation into a concrete FrameParams.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../mesh/fractalize.h"
#include "drip.h"
#include "expr.h"
#include "inputs.h"
#include "lightning.h"
#include "smoke.h"

namespace mb {

enum class Formula { Standard, Latitude };
enum class TrapMode { Origin, PlaneX, PlaneY, PlaneZ, Sphere };

enum GridKind : int { GRID_DENSITY = 0, GRID_TRAP = 1, GRID_ITERATION = 2, GRID_GLOW = 3, GRID_COUNT = 4,
                      GRID_LIGHTNING = 4, GRID_DRIP = 5, GRID_SMOKE = 6 };  // drawn by themselves, not voxel by voxel like the others
const char* gridName(GridKind k);

// The in-house effects. There can be several of each: "drip_size" is a setting of the first, "drip3_size" of the third.
enum class EffectKind { Lightning, Drip, Smoke };
std::string effectName(EffectKind kind, int number, const char* setting = "");
bool isEffect(const std::string& name, EffectKind& kind, int& number, std::string& setting);  // takes such a name apart

// Everything needed to compute and write one frame.
struct FrameParams {
  int frame = 1;

  // Fractal
  double power = 8;
  double iterations = 12;
  double bailout = 2;
  double thetaPhase = 0;  // degrees
  double phiPhase = 0;    // degrees
  double juliaMix = 0;
  double juliaX = 0, juliaY = 0, juliaZ = 0;
  double rotX = 0, rotY = 0, rotZ = 0;  // degrees, XYZ order as in Blender, within ±180
  Formula formula = Formula::Standard;
  TrapMode trap = TrapMode::Origin;
  double trapRadius = 0.5;
  std::vector<std::pair<std::string, double>> inputs;  // values for what a formula file declares, as far as they are set

  // Fractalize: used instead of the formula when mesh.path isn't empty
  MeshSettings mesh;
  double meshAt = 0;     // frame of the mesh, from 0
  double freedom = 0.35, meshLimit = 0;
  bool protectThin = true, meshFit = true;
  bool mandelbox = false;  // in the boxes of the mesh, instead of relief and holes
  MandelboxSettings box;
  ReliefSettings relief;
  ReliefLayout reliefLayout = ReliefLayout::Around;
  double reliefSeam = 2, reliefTiles = 3;
  Weights reliefWeights;  // where the relief and the holes go
  double reliefNumber = 12, reliefSize = 1, reliefVary = 0.3;
  int reliefSeed = 1;
  bool reliefTurned = true;
  ReliefSide reliefSide = ReliefSide::Raise;
  int holes = 0;  // 1: spread evenly, 2: in every triangle of the mesh
  int holeNumber = 60;
  double holeLevels = 3, holeSize = 1, holeDepth = 4;
  bool holeHollow = true;

  // The effects that are switched on
  std::vector<LightningEffect> lightning;
  std::vector<DripEffect> drip;
  std::vector<SmokeEffect> smoke;
  bool mergeEffects = true;  // drips and smoke become part of the density
  bool merges() const { return mergeEffects && hasGrid(GRID_DENSITY); }

  // Density / extra grids
  double edge = 1.0;  // voxels
  double glowRadius = 0.05;
  double densityScale = 1.0;
  double threshold = 0.001;

  // Volume
  int resolution = 512;
  double voxelSize = 0;  // 0 = derived from resolution
  bool autoBounds = true;
  double bmin[3] = {-1.5, -1.5, -1.5};
  double bmax[3] = {1.5, 1.5, 1.5};
  bool cube = true;    // same cube in every frame, with its corners marked
  double padding = 2;  // voxels
  double scale = 1.0;  // Blender units per fractal unit

  // Output
  std::vector<GridKind> grids{GRID_DENSITY};
  bool half = true;
  bool zip = true;
  int zipLevel = 6;

  // Performance
  int threads = 0;
  bool exactInterior = false;
  double deSafety = 0.5;
  double memoryLimitGB = 2.0;

  bool hasGrid(GridKind k) const;
  bool operator==(const FrameParams&) const = default;
};

enum class PType { Number, Integer, Bool, Choice, Text };

struct ParamSpec {
  const char* name;
  const char* aliases;  // space separated
  PType type;
  bool animatable;
  const char* def;
  const char* choices;  // '|' separated, for Choice
  const char* group;
  const char* help;
};

enum class Interp { Constant, Linear, EaseIn, EaseOut, EaseInOut, Smooth, Smoother, Sine, Spline };
const char* interpName(Interp i);

class ParamSet {
 public:
  enum Source { kDefault = 0, kConfig = 1, kCommandLine = 2 };

  ParamSet();

  bool set(const std::string& name, const std::string& value, Source src, std::string& err);
  bool addKey(double frame, const std::string& name, const std::string& value,
              const std::string& interp, std::string& err);
  bool loadFile(const std::string& path, std::string& err);

  // Resolves frame range, validates every frame. Call after all set()/loadFile().
  bool finalize(std::string& err);

  FrameParams evaluate(int frame) const;
  std::vector<int> frameList() const;
  bool isAnimation() const { return end_ > start_; }
  int frameStart() const { return start_; }
  int frameEnd() const { return end_; }
  double fps() const { return fps_; }
  bool boolean(const std::string& name) const;
  double constant(const std::string& name) const;  // a number that isn't animated
  double valueAt(const std::string& name, int frame) const { return number(name, contextFor(frame)); }
  std::string text(const std::string& name) const;

  std::string outputPath(int frame) const;
  std::string outputPattern() const;
  std::string reportPath() const;
  // Output folder and name without the frame number, e.g. "renders/a/bulb".
  std::string outputStem() const;
  std::string zipPath(int firstFrame, int lastFrame) const;  // <stem>_0001-0050.zip

  bool isAnimated(const std::string& name) const;
  std::vector<std::string> animatedNames() const;
  std::string describe(const std::string& name) const;

  static const std::vector<ParamSpec>& specs();
  // Also knows the inputs of formula files, which can have any name after "in_".
  static const ParamSpec* findSpec(const std::string& name);
  static void printHelp(bool full);

  std::vector<std::string> warnings;
  int meshFrames = 0;  // of the mesh, once it is known: frames after its last one hold or repeat

 private:
  struct Keyframe {
    double frame;
    std::shared_ptr<const Expr> value;
    Interp interp;
  };
  struct State {
    const ParamSpec* spec = nullptr;
    std::string raw;
    std::shared_ptr<const Expr> expr;
    std::vector<Keyframe> keys;
    Source source = kDefault;
  };

  ExprContext contextFor(double frame) const;
  double number(const std::string& name, const ExprContext& ctx) const;
  double interpolate(const State& st, const ExprContext& ctx) const;
  const State& state(const std::string& name) const;
  void reset(const ParamSpec& spec);  // to its default
  bool prepareEffects(std::string& err);
  bool weightsNamed(const std::string& name, std::shared_ptr<const WeightMap>& out, std::string& err) const;

  std::map<std::string, State> states_;
  // The values of the effects over the animation, by their number.
  std::map<int, Track<LightningSettings>> lightning_;
  std::map<int, Track<DripSettings>> drip_;
  std::map<int, Track<SmokeSettings>> smoke_;
  Weights reliefWeights_;
  int start_ = 1, end_ = 1, step_ = 1;
  double fps_ = 24;
};

std::string framePath(const std::string& pattern, int frame);  // "a_####.vdb", 7 -> "a_0007.vdb"

}  // namespace mb
