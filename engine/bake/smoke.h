// Smoke, an in-house effect: wisps rise from the surface of the fractal, straight out of it, and dissolve.
#pragma once

#include "effects.h"

namespace mb {

// What the user chooses. Lengths are parts of the volume's longest side, times are frames.
struct SmokeSettings {
  bool on = false;
  double sources = 60;      // places on the surface it comes from
  double size = 0.07;       // width of a puff when it leaves
  double amount = 1;        // how thick it is
  double speed = 0.008;     // how far it goes in a frame at first
  double rise = 0.4;        // how much of the speed also goes upwards
  double growth = 0.5;      // how much wider it gets
  double dissolve = 0.04;   // the part that is lost in each frame
  double extend = 0.4;      // how much larger the box gets on every side
  double noise = 0.6, grain = 0.12;  // how torn the wisps are, and how large a tear is
  bool part = false;        // only from frame `from` to `to`
  int from = 0, to = 0;
  int seed = 1, detail = 144;
  Weights weights;          // where on the surface it comes from
  bool operator==(const SmokeSettings&) const = default;
};

// What left all sources at one moment, as it is now.
struct Breath {
  int born = 0;
  float age = 0;
  float gone = 0, risen = 0;       // how far it has come, away from the surface and upwards
  float width = 0, amount = 0;
  bool operator==(const Breath&) const = default;
};
struct SmokeEffect {
  int number = 1;
  SmokeSettings settings;
  std::vector<Breath> breaths;
  bool operator==(const SmokeEffect&) const = default;
};

std::vector<Breath> breathsAt(const Track<SmokeSettings>& s, int frame, int first, int last);

// Draws them into a grid of its own, in the fractal's box (in the units of the file) and around it.
void drawSmoke(const SmokeSettings& s, const std::vector<Breath>& breaths, const double lo[3], const double hi[3], bool markBox,
               bool half, int zipLevel, GridOutput& out, const Surroundings& surface);

}  // namespace mb
