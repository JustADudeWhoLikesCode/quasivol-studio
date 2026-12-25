// Talks to QuasiVol Studio, so a C++ kernel only has to contain the maths.
//
//   #include "quasivol_kernel.h"
//   static quasivol::Orbit iterate(const quasivol::Settings& p, double x, double y, double z) { ... }
//   int main() { return quasivol::run("My formula", iterate); }
//
// QuasiVol Studio compiles the file with your C++ compiler the first time it is used.
// See docs/KERNELS.md.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace quasivol {

struct Settings {
  double power = 8, iterations = 12, bailout = 2;
  int max_steps = 12;
  double theta_phase = 0, phi_phase = 0;  // radians
  double julia_mix = 0, julia_x = 0, julia_y = 0, julia_z = 0;
  std::string formula = "standard", trap = "origin";
  double trap_radius = 0.5;
  std::vector<std::pair<std::string, double>> inputs;  // what the file declares with "input:"

  // An input by its name, such as p["scale"].
  double operator[](const char* name) const {
    for (const auto& i : inputs)
      if (i.first == name) return i.second;
    std::fprintf(stderr, "There is no input called %s. Declare it in a comment: input: float %s = 1\n", name, name);
    std::exit(1);
  }

  // Distance that the orbit trap measures at this step.
  double trapValue(double x, double y, double z) const {
    if (trap == "x") return std::fabs(x);
    if (trap == "y") return std::fabs(y);
    if (trap == "z") return std::fabs(z);
    const double r = std::sqrt(x * x + y * y + z * z);
    return trap == "sphere" ? std::fabs(r - trap_radius) : r;
  }
};

struct Orbit {
  double step = -1;       // when it escaped; -1 = never
  double radius = 0;      // distance from the origin at that step
  double derivative = 1;  // running derivative, for the distance estimate
  double trap = 0;
};

// For formulas that know how far a point is from their lines, such as folded patterns.
// distance: 0 or less is inside. trap: colours, or the height of a relief, from 0 to 1.
inline Orbit fromDistance(const Settings& p, double distance, double trap) {
  Orbit o;
  // Just far enough out that the app works out this distance again.
  o.step = distance <= 0 ? -1 : 0, o.radius = p.bailout * 2.718281828459045, o.derivative = o.radius / 2 / std::max(distance, 1e-12), o.trap = trap;
  return o;
}

// The answers go through a copy of standard output. The usual one leads to the
// messages, so printf and std::cout in a formula can't get between the numbers.
inline std::FILE* answers() {
#ifdef _WIN32
  static std::FILE* f = [] {
    const int d = _dup(1);
    _setmode(d, _O_BINARY);  // the "b" below doesn't do that here
    std::FILE* c = _fdopen(d, "wb");
    _dup2(2, 1);
    return c;
  }();
#else
  static std::FILE* f = [] {
    std::FILE* c = fdopen(dup(1), "wb");
    dup2(2, 1);
    return c;
  }();
#endif
  return f;
}
inline std::FILE* const answersReady = answers();  // before main() begins

using Iterate = Orbit (*)(const Settings&, double x, double y, double z);

// degree: how fast orbits grow (2 for z^2). 0 uses the Power setting.
// prepare: called whenever the settings change, before any point: the place to read inputs once.
inline int run(const char* name, Iterate iterate, double degree = 0, void (*prepare)(const Settings&) = nullptr) {
#ifdef _WIN32
  _setmode(0, _O_BINARY);
#endif
  std::FILE* sink = answers();
  Settings p;
  std::vector<double> in, out;
  auto read = [](void* d, size_t n) { return std::fread(d, 1, n, stdin) == n; };
  char kind;
  uint32_t n;
  while (read(&kind, 1) && read(&n, 4)) {
    if (kind == 'S') {
      std::string t(n, '\0');
      p.inputs.clear();
      if (!read(&t[0], n)) break;
      for (size_t a = 0; a < t.size();) {
        const size_t b = std::min(t.find('\n', a), t.size()), e = t.find('=', a);
        if (e != std::string::npos && e < b) {
          const std::string k = t.substr(a, e - a), v = t.substr(e + 1, b - e - 1);
          const double x = std::atof(v.c_str());
          if (k == "power") p.power = x;
          else if (k == "iterations") p.iterations = x;
          else if (k == "max_steps") p.max_steps = int(x);
          else if (k == "bailout") p.bailout = x;
          else if (k == "theta_phase") p.theta_phase = x;
          else if (k == "phi_phase") p.phi_phase = x;
          else if (k == "julia_mix") p.julia_mix = x;
          else if (k == "julia_x") p.julia_x = x;
          else if (k == "julia_y") p.julia_y = x;
          else if (k == "julia_z") p.julia_z = x;
          else if (k == "trap_radius") p.trap_radius = x;
          else if (k == "formula") p.formula = v;
          else if (k == "trap") p.trap = v;
          else p.inputs.emplace_back(k, x);
        }
        a = b + 1;
      }
      if (prepare) prepare(p);
      std::string r = std::string("ok=1\nname=") + name + "\n";
      if (degree > 0) r += "degree=" + std::to_string(degree) + "\n";
      const uint32_t m = uint32_t(r.size());
      std::fwrite(&m, 4, 1, sink);
      std::fwrite(r.data(), 1, m, sink);
    } else if (kind == 'E') {
      in.resize(size_t(n) * 3);
      out.resize(size_t(n) * 4);
      if (!read(in.data(), in.size() * 8)) break;
      for (size_t i = 0; i < n; i++) {
        const Orbit o = iterate(p, in[i], in[n + i], in[2 * size_t(n) + i]);
        out[i] = o.step;
        out[n + i] = o.radius;
        out[2 * size_t(n) + i] = o.derivative;
        out[3 * size_t(n) + i] = o.trap;
      }
      std::fwrite(out.data(), 8, out.size(), sink);
    } else {
      break;
    }
    std::fflush(sink);
  }
  return 0;
}

}  // namespace quasivol
