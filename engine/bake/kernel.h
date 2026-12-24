// Fractal formulas that run outside this program: Python, Lean or C++ files.
//
// A kernel is a small program that answers requests on stdin/stdout (see
// docs/KERNELS.md). Every worker thread talks to its own copy. The kernel only
// iterates the formula; the engine turns its answer into density, glow and the
// other grids, so all languages give the same volume.
#pragma once

#include <memory>
#include <string>

namespace mb {

struct FractalSetup;

struct KernelChoice {
  std::string language = "cpp";  // cpp, python, lean
  std::string file;              // empty: the formula that ships with the program
  std::string tool;              // python, compiler or lean program to use; empty: find one
  bool builtIn() const { return language == "cpp" && file.empty(); }
};

// Finds the interpreter, or compiles the kernel (once, cached). Call before baking.
bool prepareKernel(const KernelChoice& c, std::string& description, std::string& err);
bool kernelActive();
std::string kernelError();  // set when a kernel failed while baking

class KernelClient {
 public:
  // Null when the kernel can't be started; kernelError() says why.
  static std::unique_ptr<KernelClient> connect(const FractalSetup& s, double& degree);
  ~KernelClient();
  // step (-1: never escaped), radius, derivative and trap for n points.
  bool eval(const double* x, const double* y, const double* z, int n, double* step, double* radius, double* derivative, double* trap);

 private:
  struct Impl;
  std::unique_ptr<Impl> d_;
};

}  // namespace mb
