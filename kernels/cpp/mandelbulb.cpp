// The Mandelbulb as a stand-alone C++ kernel: a starting point for your own formulas.
// The engine has a much faster built-in version of this one.
#include "quasivol_kernel.h"

using namespace quasivol;

static Orbit iterate(const Settings& p, double x, double y, double z) {
  const double m = p.julia_mix;
  const double cx = (1 - m) * x + m * p.julia_x, cy = (1 - m) * y + m * p.julia_y, cz = (1 - m) * z + m * p.julia_z;
  Orbit o;
  o.trap = 1e300;
  for (int i = 0;; i++) {
    const double r = std::sqrt(x * x + y * y + z * z);
    o.radius = r;
    o.trap = std::min(o.trap, p.trapValue(x, y, z));
    if (r > p.bailout) {
      o.step = i;
      return o;
    }
    if (i == p.max_steps) return o;

    // ---- the formula: change this part
    const double rho = std::sqrt(x * x + y * y);
    const double theta = p.power * (p.formula == "standard" ? std::atan2(rho, z) : std::atan2(z, rho)) + p.theta_phase;
    const double phi = p.power * std::atan2(y, x) + p.phi_phase;
    const double s = std::pow(r, p.power);
    const double flat = p.formula == "standard" ? std::sin(theta) : std::cos(theta);
    const double up = p.formula == "standard" ? std::cos(theta) : std::sin(theta);
    o.derivative = std::min(p.power * std::pow(r, p.power - 1) * o.derivative + (1 - m), 1e300);
    x = s * flat * std::cos(phi) + cx;
    y = s * flat * std::sin(phi) + cy;
    z = s * up + cz;
  }
}

int main() { return run("Mandelbulb (C++ kernel)", iterate); }
