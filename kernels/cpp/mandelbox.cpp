// The Mandelbox: space is folded like paper, turned inside out at a ball, and made larger, again and again.
//
// The lines below that begin with "input:" become settings in the app, with the type, first value and
// range given here. Each can be changed there, and get keyframes, without touching this file.
//
// input: float scale = -2.2 [-3, 3] How much larger every step is. Negative values turn the shape inside out.
// input: float fold = 1 [0.2, 2] Where space is folded back.
// input: float inner = 0.3 [0.01, 1.5] Points nearer to the middle than this are all pushed out equally.
// input: float outer = 1 [0.1, 2] The size of the ball at which space is turned inside out.
// input: vector shift = 0, 0, 0 [-1, 1] Moves the shape a little at every step, which bends it.
// input: choice folding = box [box, box without corners, none] How space is folded.
//
// suggested: iterations=10, power=2
#include "quasivol_kernel.h"

using namespace quasivol;

// Read once for every frame: finding a name for every point would take longer than the formula.
static double scale, fold, inner, outer, sx, sy, sz, size;
static int folding;
static void prepare(const Settings& p) {
  scale = p["scale"], fold = p["fold"], inner = p["inner"], outer = p["outer"];
  sx = p["shift_x"], sy = p["shift_y"], sz = p["shift_z"], folding = int(p["folding"]);
  const double grows = std::fabs(scale);
  size = (scale < 0 ? 2 : grows > 1.2 ? 2 * (grows + 1) / (grows - 1) : 12) * fold / 1.2;  // so that it fits
}

static Orbit iterate(const Settings& p, double x, double y, double z) {
  x *= size, y *= size, z *= size;
  const double cx = x + sx, cy = y + sy, cz = z + sz, inner2 = inner * inner, outer2 = std::max(outer * outer, inner2);
  double grown = 1, near = 1e30, r2 = 0;
  for (int i = 0; i < p.max_steps; i++) {
    // ---- the formula: change this part
    if (folding < 2) {
      const int out = (std::fabs(x) > fold) + (std::fabs(y) > fold) + (std::fabs(z) > fold);
      if (folding == 0 || out < 3) {
        x = std::clamp(x, -fold, fold) * 2 - x;
        y = std::clamp(y, -fold, fold) * 2 - y;
        z = std::clamp(z, -fold, fold) * 2 - z;
      }
    }
    r2 = x * x + y * y + z * z;
    near = std::min(near, r2);
    const double k = scale * (r2 < inner2 ? outer2 / inner2 : r2 < outer2 ? outer2 / r2 : 1);
    x = x * k + cx, y = y * k + cy, z = z * k + cz;
    grown = grown * std::fabs(k) + 1;
    r2 = x * x + y * y + z * z;
    if (r2 > 1e6) return fromDistance(p, std::sqrt(r2) / grown / size, std::min(std::sqrt(near), 1.0));
  }
  return fromDistance(p, r2 > 100 * size * size ? std::sqrt(r2) / grown / size : 0, std::min(std::sqrt(near), 1.0));
}

int main() { return run("Mandelbox (C++)", iterate, 2, prepare); }
