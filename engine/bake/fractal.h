// Batched Mandelbulb evaluator.
//
// Points are processed in structure-of-arrays batches. Lanes that escape are
// removed from the batch each iteration, so the work done is proportional to
// the real number of iterations. Whole-number powers 2..16 use an exact,
// trig-free complex-power formulation that the compiler vectorises; other
// powers use Apple Accelerate's vectorised transcendental functions on macOS
// and the C math library elsewhere.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "params.h"

namespace mb {

class KernelClient;

// Per-voxel result. density == 1 means "inside the fractal".
struct Sample {
  float density;  // [0,1] with an anti-aliased falloff of `edge` voxels outside the surface
  float glow;     // exp(-distance / glow_radius), 1 inside
  float trap;     // orbit-trap distance
  float iter;     // smooth escape iteration / max iterations, 1 inside
};

struct FractalSetup {
  double power = 8, iterations = 12, bailout = 2;
  double thetaPhase = 0, phiPhase = 0;  // radians
  double juliaMix = 0, jx = 0, jy = 0, jz = 0;
  Formula formula = Formula::Standard;
  TrapMode trap = TrapMode::Origin;
  double trapRadius = 0.5;
  std::vector<std::pair<std::string, double>> inputs;  // of a formula file
  double edgeWidth = 0;      // fractal units
  double glowRadius = 0.05;  // fractal units
  bool rotated = false;
  double toLocal[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};  // volume axes -> the fractal's own axes

  std::shared_ptr<const Fractalizer> mesh;  // Fractalize: used instead of the formula

  static FractalSetup from(const FrameParams& fp, double voxelSize);
};

class Evaluator {
 public:
  static constexpr int kBatch = 1024;

  explicit Evaluator(const FractalSetup& setup);
  ~Evaluator();
  Evaluator(const Evaluator&) = delete;
  Evaluator& operator=(const Evaluator&) = delete;

  // Evaluates n points (volume axes, in fractal units). If `dist` is given it receives the
  // estimated distance to the visible surface (0 for inside points).
  void eval(const double* px, const double* py, const double* pz, int n, Sample* out, float* dist = nullptr);

  uint64_t iterations() const { return iters_; }
  uint64_t samples() const { return samples_; }
  bool fastPath() const { return intPower_ > 0; }

  struct Lanes;
  struct StepConst {
    double p, drAdd;
    double ct, st, cp, sp;  // cos/sin of the phase offsets
    double th0, ph0;
  };
  using StepFn = void (*)(Lanes&, const StepConst&, int);

 private:
  void evalMesh(int n, Sample* out, float* dist);
  void evalExternal(int n, Sample* out, float* dist);
  void finish(int step, double r2, double dr, double trap, Sample& s, float* dist) const;
  void evalChunk(const double* px, const double* py, const double* pz, int n, Sample* out, float* dist);

  FractalSetup s_;
  std::unique_ptr<Lanes> lanes_;
  std::unique_ptr<KernelClient> kernel_;  // set when the formula runs in Python, Lean or a custom file
  StepConst k_{};
  StepFn step_ = nullptr;
  int intPower_ = 0;
  int maxIter_ = 12;  // ceil(iterations)
  double bailout2_ = 4, lnB_ = 0, invLnP_ = 0;
  bool smoothIter_ = true;
  double pe_[512];  // pow(power, e - iterations) for every escape iteration e
  uint64_t iters_ = 0, samples_ = 0;
};

// Fractalize: how far the surface may move, where the mesh is 2 long.
double meshReach(const FrameParams& fp);

// Distance beyond which a voxel can no longer be active in any requested grid.
double influenceDistance(const FrameParams& fp, double voxelSize);

}  // namespace mb
