// Drip, an in-house effect: the fractal melts. Liquid runs down its surface, gathers where that hangs over,
// and falls along an axis, in drops or in streams.
#pragma once

#include "effects.h"

namespace mb {

// What the user chooses. Lengths are parts of the volume's longest side, times are frames.
struct DripSettings {
  bool on = false;
  int axis = 2;
  bool up = false;          // towards the upper end of the axis
  double points = 12;       // places it drips from; with a fraction the last one is growing
  double spread = 1;        // 0: all from the farthest point, 1: from the whole side
  double run = 0.2;         // how far it runs along the surface before it falls
  double size = 0.11, vary = 0.5;
  double every = 16;        // frames from one drop to the next
  double stream = 0.3;     // how much of the gap between two drops is filled. 1: an unbroken stream
  double speed = 0.004, gravity = 0.0006;  // per frame, and how much faster in each frame
  double dissolve = 0.012;  // the part that is lost in each frame. 0: never dissolves
  double extend = 0.8;      // how much longer the box gets
  double wobble = 0.3;
  double density = 1;
  double rough = 0.45, grain = 0.45;  // bumps on the liquid, and how large they are in widths of a drop
  bool part = false;        // only from frame `from` to `to`
  int from = 0, to = 0;
  double ease = 12;         // with a part: its first frames, in which it swells, and its last, in which it dries up
  int seed = 1, detail = 256;
  Weights weights;          // where it comes from, instead of `spread`
  bool operator==(const DripSettings&) const = default;
};

// A drop as it is at one frame. Number -1 is the wet trail of a source, down to `fallen`.
struct Drop {
  int source = 0;
  int64_t index = 0;            // which one of its source
  float fallen = 0, above = 0;  // how far it and the drop after it have come
  float size = 0;               // of the full one it was meant to be, 0 to 1: a new one is growing
  float left = 1;               // what hasn't dissolved yet
  float narrow = 1;             // how much thinner its tail has got by falling faster
  float width = 0, stream = 0, density = 1;
  bool operator==(const Drop&) const = default;
};
struct DripEffect {
  int number = 1;
  DripSettings settings;
  std::vector<Drop> drops;
  bool operator==(const DripEffect&) const = default;
};

std::vector<Drop> dropsAt(const Track<DripSettings>& s, int frame, int first, int last);

// Draws them below the fractal's box (in the units of the file) and in it.
void drawDrops(const DripSettings& s, const std::vector<Drop>& drops, const double lo[3], const double hi[3], Canvas3& out, const Ground& ground);

}  // namespace mb
