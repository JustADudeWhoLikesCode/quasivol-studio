// Lightning, an in-house effect: random flashes in and around a fractal, as points or branching bolts.
// The live view and the bake draw them with the same code, so both show the same flashes.
#pragma once

#include <cstdint>
#include <functional>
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
  double width = 0.008, taper = 0.65;  // taper: how much of the width is gone at a bolt's end
  double flicker = 0.3;
  double area = 0.85, hollow = 0.7;       // where flashes start: up to the box, and not nearer to the middle than this
  bool hidden = false;                    // only inside the fractal, and
  double inset = 0.03;                    // at least this far below its surface
  bool part = false;                      // only from frame `from` to `to`
  int from = 0, to = 0;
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

// One of the effects of a frame. A project can have several, each with settings and a grid of its own.
constexpr int kMostLightning = 12;
struct LightningEffect {
  int number = 1;
  LightningSettings settings;
  std::vector<Flash> flashes;  // that shine in this frame
  bool operator==(const LightningEffect&) const = default;
};

// The flashes that shine at a frame of an animation from `first` to `last`.
std::vector<Flash> flashesAt(const LightningSettings& s, int frame, int first, int last);

// Where the fractal is solid, in cells of a 128th of the longest side. Hidden lightning asks it how to stay inside.
class SolidMap {
 public:
  // filled: whether there is something at a point of the box. inset: a part of the longest side; made smaller
  // if the fractal is too thin for it, so that some room is always left.
  SolidMap(const double lo[3], const double hi[3], double inset, const std::function<bool(const double p[3])>& filled);
  bool empty() const { return empty_; }                      // there is nothing to hide in
  double outside(const double p[3]) const;                   // how far it is to the allowed space, 0 within it
  void pullIn(double p[3]) const;                            // moves a point to the nearest allowed place
  double cell() const { return cell_; }

 private:
  size_t at(int x, int y, int z) const { return (size_t(x) * size_t(n_[1]) + size_t(y)) * size_t(n_[2]) + size_t(z); }
  int n_[3] = {};
  double lo_[3] = {}, cell_ = 1;  // lo_: the middle of cell 0
  bool empty_ = true;
  std::vector<float> away_;  // from the allowed space, in cells
};

// Draws them into a grid of its own. The box is the fractal's, in the units of the file.
// markBox keeps the corners of the box, so that all grids of a file cover the same space.
void drawFlashes(const LightningSettings& s, const std::vector<Flash>& flashes, const double lo[3], const double hi[3], bool markBox,
                 bool half, int zipLevel, GridOutput& out, const SolidMap* solid = nullptr);

// The same as a small VDB file in memory, for the live view and renders.
std::vector<uint8_t> flashesFile(const LightningSettings& s, const std::vector<Flash>& flashes, const double lo[3], const double hi[3], const SolidMap* solid = nullptr);

}  // namespace mb
