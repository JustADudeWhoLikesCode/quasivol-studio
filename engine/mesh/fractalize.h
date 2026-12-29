// Fractalize: a mesh with flat fractals laid on its surface as a relief, and with the
// holes of Sierpinski triangles.
//
// A flat fractal becomes a picture of heights (relief.h). Many of these lie on the mesh like
// stickers: each has a spot on the surface, and a place near it finds its place in the picture by
// going along the surface from there. Towards its edge every picture fades out, so there are no
// seams. Where several lie on top of each other, the highest counts.
//
// Or the fractal goes all around: seen from the front, the side and above, it is repeated mirrored, so
// it has no edge, and every place of the surface shows it as seen from where it faces most. Between
// two such views the higher relief wins. This works for every mesh, also for one with holes through it.
//
// Or one fractal goes around everything. The plane with infinity is a sphere, on which Julia sets
// and Newton fractals have no edge, and the surface of the mesh is laid around that sphere. A mesh
// with a hole through it can't be laid around a sphere; it gets the fractal all around instead. Or the
// mesh brings its own UV map; then the relief fades out at the cuts of the map.
//
// Painted weights say where the relief and the holes go.
//
// Everything is calculated in the mesh's starting pose, so the pattern moves and bends with it.
#pragma once

#include <functional>
#include <memory>

#include "mandelbox.h"
#include "mesh_field.h"
#include "relief.h"

namespace mb {

enum class ReliefLayout { Separate, Whole, Own, Around };
enum class ReliefSide { Raise, Press, Both };

struct FractalizeSetup {
  std::shared_ptr<const MeshShape> shape;
  std::shared_ptr<const MeshFrame> frame;
  double limit = 0.07;  // height of the relief, in normalised units
  bool protect = true;  // thin parts move less
  double margin = 0.02; // so far above the surface colours are still needed
  double toMesh = 1;    // fractal units -> normalised
  double offset[3] = {0, 0, 0};

  std::shared_ptr<const ReliefPicture> picture;  // null: no relief
  ReliefLayout layout = ReliefLayout::Separate;
  std::shared_ptr<const ReliefPicture> far;  // whole: the other half of the sphere
  std::shared_ptr<const SurfaceMap> map;     // whole, own
  double seam = 0.04;   // own: the relief fades out this near to a cut of the UV map
  double tiles = 3;     // around: how often the fractal fits across the mesh
  double detail = 0;    // the smallest details, in normalised units: smaller ones would only be noise
  std::shared_ptr<const ReliefSpots> spots;
  double number = 12;
  double size = 1;      // 1: they cover the surface
  double vary = 0.3;    // how different their sizes are
  bool turned = true;   // each in another direction
  ReliefSide side = ReliefSide::Raise;

  std::shared_ptr<const HoleNet> net;  // null: no holes
  double holeLevels = 3, holeSize = 1;
  double depth = 0.08;  // of the holes; of the wall when it is hollow
  bool hollow = false;

  // 0..1: how much of the relief and the holes a place of the starting pose has, in fractal units. Empty: everywhere.
  std::function<double(const double p[3])> weight;

  std::shared_ptr<const Mandelbox> box;  // instead of relief and holes
  double core = 1e9;    // deeper inside than this it is solid
};

struct FractalizeResult {
  float distance;  // signed, in fractal units; an estimate that isn't too large
  float seen;      // the same, but as close as possible: for the soft edge
  float level;     // 0..1: height of the relief
  float trap;      // for colours
  int work = 1;
};

class Fractalizer {
 public:
  explicit Fractalizer(const FractalizeSetup& s);
  // A point in fractal units.
  FractalizeResult at(double x, double y, double z) const;

 private:
  struct Sticker {
    Vec3f at, up, a, b;
    float radius, strength;
    bool press;
  };
  // Height of the relief, from -1 to 1.
  float relief(const Vec3f& on, const Vec3f& out, float& colour, float& slope) const;
  float mapped(const Vec3f& on, float& colour, float& slope) const;
  float around(const Vec3f& on, const Vec3f& out, float& colour, float& slope) const;
  float sided(float h) const;  // 0..1 -> raised, pressed in or both
  FractalizeSetup s_;
  std::vector<Sticker> stickers_;
  // Which stickers reach into a box.
  Vec3f lo_;
  float cell_ = 1, smallest_ = 1;
  int n_[3] = {0, 0, 0};
  std::vector<uint32_t> first_, list_;
};

}  // namespace mb
