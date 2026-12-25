// Circles inside circles, a flat fractal for the relief on a mesh.
//
// With Fractalize a mesh, a formula is asked in the plane z = 0, and its lines become the relief.
// Every step folds the plane into one square and turns it inside out at a circle. Power sets how
// strongly: try 2 to 3. The trap can be used as the height too (Height follows: The color pattern).
//
// input: float line_width = 0.004 [0, 0.05] How wide the lines are.
//
// suggested: power=2.4, iterations=9
#include "quasivol_kernel.h"

using namespace quasivol;

static Orbit iterate(const Settings& p, double x, double y, double z) {
  double size = 1, near = 1e30;
  for (int i = 0; i < p.max_steps; i++) {
    // ---- the formula: change this part
    x -= 2 * std::nearbyint(x / 2), y -= 2 * std::nearbyint(y / 2);
    const double r2 = std::max(x * x + y * y, 1e-9), k = p.power / 2 / r2;
    x *= k, y *= k, size *= k;
    near = std::min(near, r2);
  }
  const double line = std::min(std::fabs(x), std::fabs(y)) / size / 2;
  const double plate = std::max(line, std::fabs(z) - 0.1);  // without a mesh it is a plate
  return fromDistance(p, plate - p["line_width"], std::min(std::sqrt(near), 1.0));
}

int main() { return run("Circles in circles (flat, C++)", iterate, 2); }
