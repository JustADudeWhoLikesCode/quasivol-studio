// Lightning, an in-house effect: random flashes in and around a fractal, as points or branching bolts.
// The live view and the bake draw them with the same code, so both show the same flashes.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mb {

struct GridOutput;

enum class FlashShape { Bolt, Point, Both };

// What the user chooses. Lengths are parts of the volume's longest side.
struct LightningSettings {
  bool on = false;
  FlashShape shape = FlashShape::Bolt;
  double minLight = 20, maxLight = 80;  // brightness where a flash is brightest; 1 is white
  double rate = 0.5;                   // flashes per frame; times the number of frames gives all of them
  double linger = 6;                   // frames a flash takes to fade, once it is fully grown
  double pointSize = 0.08;
  int breaks = 12, branches = 5;
  double straightness = 0.5;           // 1: along its axis, 0: wanders as far as it can
  double length = 0.6, growth = 0.3;   // growth: length per frame
  double width = 0.008;
  double flicker = 0.3;
  double area = 0.85, hollow = 0.7;       // where flashes start: up to the box, and not nearer to the middle than this
  int seed = 1, detail = 256;
  bool operator==(const LightningSettings&) const = default;
};

// A flash as it is at one frame.
struct Flash {
  int index = 0;      // which one of all flashes, decides its form
  float light = 0;    // brightness now
  float grown = 1;    // how much of the bolt's length is there, 0 to 1
  bool bolt = true;
  bool operator==(const Flash&) const = default;
};

// The flashes that shine at a frame of an animation from `first` to `last`.
std::vector<Flash> flashesAt(const LightningSettings& s, int frame, int first, int last);

// Draws them into a grid of its own. The box is the fractal's, in the units of the file.
// markBox keeps the corners of the box, so that all grids of a file cover the same space.
void drawFlashes(const LightningSettings& s, const std::vector<Flash>& flashes, const double lo[3], const double hi[3], bool markBox,
                 bool half, int zipLevel, GridOutput& out);

// The same as a small VDB file in memory, for the live view and renders.
std::vector<uint8_t> flashesFile(const LightningSettings& s, const std::vector<Flash>& flashes, const double lo[3], const double hi[3]);

}  // namespace mb
