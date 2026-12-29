// What the in-house effects (lightning, drip, smoke) share: values that change over time, random numbers,
// the surface of the fractal, and a sparse grid to draw into.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace mb {

struct GridOutput;
class SparseBlocks;
// Where an effect is drawn.
struct Canvas3 {
  SparseBlocks& blocks;
  double voxel = 0;               // the size of the voxels. 0: that of its own setting, which is put here
  double lo[3] = {}, hi[3] = {};  // the box it stays in, filled in by the effect
};

constexpr int kMostEffects = 12;  // of each kind

// The settings of an effect over an animation. What an effect throws out keeps the values of the frame it began in.
template <class S>
struct Track {
  int first = 0;
  std::vector<S> of{S{}};   // one for each frame, or a single one if nothing moves
  std::vector<double> sum;  // of its rate, up to and with each frame; only if something moves
  bool moves() const { return of.size() > 1; }
  const S& at(int frame) const { return of[size_t(std::clamp<int64_t>(int64_t(frame) - first, 0, int64_t(of.size()) - 1))]; }
};

// Random numbers that are the same on every system. Each is drawn in a statement of its own,
// because the order inside an expression differs between compilers.
struct Dice {
  uint64_t state;
  Dice(uint64_t seed, uint64_t what, uint64_t purpose) : state(seed * 0x9E3779B97F4A7C15ull ^ (what + 1) * 0xD1B54A32D192ED03ull ^ (purpose + 1) * 0xA24BAED4963EE407ull) {}
  double next() {
    uint64_t z = (state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return double((z ^ (z >> 31)) >> 11) * 0x1.0p-53;
  }
  double between(double a, double b) { return a + (b - a) * next(); }
};

struct P3 {
  double x = 0, y = 0, z = 0;
  P3 operator+(const P3& o) const { return {x + o.x, y + o.y, z + o.z}; }
  P3 operator-(const P3& o) const { return {x - o.x, y - o.y, z - o.z}; }
  P3 operator*(double s) const { return {x * s, y * s, z * s}; }
  double& operator[](int i) { return i == 0 ? x : i == 1 ? y : z; }
  double operator[](int i) const { return i == 0 ? x : i == 1 ? y : z; }
};
inline double dot(const P3& a, const P3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline double length(const P3& a) { return std::sqrt(dot(a, a)); }
inline P3 unit(const P3& a) {
  const double l = length(a);
  return l > 1e-12 ? a * (1 / l) : P3{0, 0, 1};
}
inline P3 cross(const P3& a, const P3& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

double smoothNoise(const P3& p, uint32_t seed);  // 0 to 1, one bump per unit
double cloudNoise(const P3& p, uint32_t seed);   // the same with finer bumps on it
double slopeNoise(const P3& p, uint32_t seed);   // about -1 to 1 around 0, without the boxes that show in the first
inline double smoothStep(double x) { return x = std::clamp(x, 0.0, 1.0), x * x * (3 - 2 * x); }

// Calls f(0) ... f(n - 1) on all cores.
void onAllCores(int n, const std::function<void(int)>& f);
// From every cell to the nearest one that holds 0, in cells. Cells that are none hold 1e12.
void distances(std::vector<float>& f, const int n[3]);

// Weights painted on a fractal: a box of cells, each 0 to 1, in the units of the file.
class WeightMap {
 public:
  // "x,y,z,cell,nx,ny,nz:data", where x, y, z is the middle of the first cell. The data has a part for
  // each of the nx layers, with dots between them. A part is base64 of runs: 0-63 is that many zeros and
  // one more, 64-127 the same with a second byte below it, 128-255 the number of values that follow, less
  // 127. The cells go along z first, then y. What is missing at the end of a part is zero.
  static std::shared_ptr<const WeightMap> read(const std::string& text, std::string& err);
  double at(const P3& p) const;

 private:
  int n_[3] = {};
  double lo_[3] = {}, cell_ = 1;
  std::vector<uint8_t> v_;
};
// Which weights an effect uses, and whether it wants the places without paint instead.
struct Weights {
  std::shared_ptr<const WeightMap> map;
  bool inverted = false;
  explicit operator bool() const { return !!map; }
  double at(const P3& p) const { return inverted ? 1 - map->at(p) : map->at(p); }
  bool operator==(const Weights&) const = default;
};

using Filled = std::function<bool(const double p[3])>;  // whether there is something at a point; asked from many threads

// Which cells of a box the fractal fills. A cell is a 128th of the box's longest side, and around the box lies
// a row of empty ones. They go along z first, then y.
struct Cells {
  int n[3] = {};
  double lo[3] = {}, hi[3] = {}, first[3] = {}, cell = 1;  // the box, and the middle of cell 0
  std::vector<uint8_t> in;
  Cells() = default;
  Cells(const double lo[3], const double hi[3]);                        // all empty
  Cells(const double lo[3], const double hi[3], const Filled& filled);
  size_t at(int x, int y, int z) const { return (size_t(x) * size_t(n[1]) + size_t(y)) * size_t(n[2]) + size_t(z); }
  P3 middle(int x, int y, int z) const { return {first[0] + x * cell, first[1] + y * cell, first[2] + z * cell}; }
  bool has(const P3& p) const;
  bool centre(P3& c) const;  // of what is filled. False: nothing is
};

// How far every place is from the surface of the fractal, in cells.
class Surroundings {
 public:
  Surroundings() = default;
  explicit Surroundings(const Cells& cells);
  Surroundings(const double lo[3], const double hi[3], const Filled& filled) : Surroundings(Cells(lo, hi, filled)) {}
  const P3& centre() const { return centre_; }    // of what is filled
  bool empty() const { return empty_; }
  double cell() const { return cell_; }
  double distance(const P3& p) const;             // negative inside
  P3 outward(const P3& p, double reach) const;    // the way away from the fractal, smoothed over `reach`
  P3 onSurface(P3 p) const;                       // the nearest place on it, about
  // Seen along an axis from the outside (sign: from which end), how far out the fractal reaches beside
  // a place. Moves the place to where there is something, and by `gather` cells towards parts farther out.
  double farthest(int axis, int sign, P3& p, double gather) const;
  // A random place on the surface; the higher the weight of a place, the likelier it is. False: all weights are 0.
  // Painting somewhere else leaves the place where it is, and so does a slightly different surface.
  bool pick(Dice d, const Weights& w, P3& p) const;

 private:
  size_t at(int x, int y, int z) const { return (size_t(x) * size_t(n_[1]) + size_t(y)) * size_t(n_[2]) + size_t(z); }
  void findEnds(int axis, int sign) const;
  void findSkin() const;
  int n_[3] = {};
  double lo_[3] = {}, cell_ = 1;  // lo_: the middle of cell 0
  bool empty_ = true;
  P3 centre_;
  std::vector<float> d_;
  mutable std::vector<float> ends_;  // for one axis and sign: the last filled cell of each column, or -1e9
  mutable int endsOf_ = 0;
  mutable std::vector<uint32_t> skin_;  // the empty cells that touch the fractal
};

// The shape a moving fractal has on the whole. What flows or rises from it keeps to this one, and is only laid
// onto the surface as it is in a frame. If its way were looked for anew in every frame, it would jump: the
// smallest change of the surface sends a liquid somewhere else.
class LastingShape {
 public:
  // look: the filled cells at a frame. Null if the fractal is the same in all of them.
  static std::shared_ptr<const LastingShape> of(int from, int to, const std::function<Cells(int)>& look);
  static std::vector<int> framesOf(int from, int to);  // those that are looked at

  Surroundings shape;
  P3 centre;                     // the middle of the fractal's centres in all frames, which are laid over each other
  P3 centreAt(double frame) const;
  // How far along n the surface is from a place, now. there: 1 if it was found, down to 0 if there is none near.
  static double toSurface(const Surroundings& now, const P3& p, const P3& n, double most, double& there);
  // The same for a single place on the lasting shape: where it is now.
  P3 settle(const Surroundings& now, const P3& p, double& there) const;

 private:
  std::vector<std::pair<double, P3>> centres_;
};
// The fractal for an effect: as it is in a frame, and on the whole if it moves.
struct Ground {
  const Surroundings& now;
  const LastingShape* all = nullptr;
  int frame = 0;
  const Surroundings& shape() const { return all ? all->shape : now; }
};

// Voxels in blocks of 8^3, as they are in an OpenVDB file.
class SparseBlocks {
 public:
  using Block = std::array<float, 512>;
  using Blocks = std::map<std::array<int, 3>, std::unique_ptr<Block>>;
  Blocks blocks;  // by their place divided by 8
  static Block& in(Blocks& b, int x, int y, int z) {
    auto& p = b[{x, y, z}];
    if (!p) p = std::make_unique<Block>(), p->fill(0);
    return *p;
  }
  // Keeps the voxels at the corners of a box, so that every frame of a file covers the same space.
  void markBox(const double lo[3], const double hi[3], double voxel);
  void write(bool half, int zipLevel, GridOutput& out) const;
  const std::vector<std::array<int, 3>>& marks() const { return marks_; }

 private:
  std::vector<std::array<int, 3>> marks_;
};

}  // namespace mb
