// Fractalize: flat fractals as height pictures, and where they lie on a mesh.
#pragma once

#include <cmath>
#include <functional>
#include <memory>
#include <vector>

#include "mesh_field.h"

namespace mb {

enum class ReliefKind { None, Mandelbrot, Julia, BurningShip, Tricorn, Newton, Rings, Formula };
enum class ReliefProfile { Slopes, Terraces, Pattern };

struct ReliefSettings {
  ReliefKind kind = ReliefKind::Julia;
  double power = 2, juliaX = -0.8, juliaY = 0.156, iterations = 120;
  double x = 0, y = 0, zoom = 1, turn = 0;  // the part of the plane; radians
  int repeat = 1;       // around the sphere
  ReliefProfile profile = ReliefProfile::Slopes;
  double width = 0.15;  // of the slopes, as part of the picture's radius
  double steps = 6;     // terraces
  bool operator==(const ReliefSettings&) const = default;
};

// What a formula says about one place of the plane.
struct PlanePoint {
  bool inside = false;
  float distance = 0;  // to the fractal, in units of the plane
  float steps = 0;     // smooth number of steps until it escaped
  float trap = 0;
};
// Asks a formula of the person's own: n places, from the worker with this number.
using PlaneFormula = std::function<void(int worker, const double* x, const double* y, int n, PlanePoint* out)>;

// Which places a picture shows. Circle: one part of the plane. Near and Far: together the whole plane
// with infinity, as the two halves of a sphere (Far shows 1/w).
enum class ReliefPart { Circle, Near, Far, Tile };

// A square of heights from 0 to 1. Circle, Near and Far use the circle in it, whose radius is 1. Tile is laid
// side by side, mirrored, so a fractal that has an edge, like the carpet, is shown closer and fills all of it.
class ReliefPicture {
 public:
  ReliefPicture(const ReliefSettings& s, ReliefPart part, int size, const PlaneFormula& formula);
  // Height and colour, and how steep it is there. blur: how wide the smallest details may be, in units of the picture.
  void at(float u, float v, float blur, float& height, float& colour, float& slope) const;
  float steepest = 0;
  int size() const { return n_; }

 private:
  void look(size_t level, float u, float v, float out[3]) const;
  int n_;
  std::vector<float> v_;  // three per place
  struct Level {
    int n;
    std::vector<float> v;
  };
  std::vector<Level> smaller_;  // each half as large as the one before
};

// Points spread evenly over the surface in its starting pose. More points leave the first ones where they are.
struct ReliefSpots {
  struct Spot {
    Vec3f at, up, side;  // side: at right angles to up
    float chance;        // 0..1, the same for the same spot
    float cover;         // with the spots up to this one, no place is farther away than this
  };
  std::vector<Spot> spots;
  static std::shared_ptr<const ReliefSpots> get(const std::shared_ptr<const MeshShape>& shape, int count, int seed);
};

// Every place of the surface has one on a sphere (whole) or in the mesh's own UV map.
struct SurfaceMap {
  MeshTree tree;
  std::vector<Vec3f> at;        // three per triangle, in the order of the tree's slots: directions, or u, v, 0
  std::vector<float> stretch;   // of each triangle: how much longer things are in the map
  std::vector<float> corner;    // the same for each of its corners, without steps between neighbours
  float most = 1;               // the largest usual stretch
  MeshTree seams;               // cuts of the UV map, as triangles without area
  static std::shared_ptr<const SurfaceMap> whole(const std::shared_ptr<const MeshShape>& shape);
  static std::shared_ptr<const SurfaceMap> own(const std::shared_ptr<const MeshShape>& shape);  // null: the mesh has no UV map
};

// Beyond its edge a picture goes on mirrored: any place of a UV map -> -1..1.
inline float mirrored(float v) { return 2 * std::fabs(v - 2 * std::floor(v * 0.5f + 0.5f)) - 1; }

// Large triangles over the surface, for the holes of a Sierpinski triangle in each of them.
struct HoleNet {
  MeshTree tree;
  // In the order of the tree's slots. The tree's triangles are pieces of the large ones, bent to the surface.
  std::vector<Vec3f> height;  // of the large triangle, above its three sides
  std::vector<Vec3f> place;   // where the three corners of the piece are in the large one
  Vec3f where(const MeshTree::Hit& h) const {
    const size_t s = size_t(h.slot) * 3;
    return place[s] * h.bary.x + place[s + 1] * h.bary.y + place[s + 2] * h.bary.z;
  }
  float reach = 0;            // farther from the triangles than this there are no holes
  static std::shared_ptr<const HoleNet> get(const std::shared_ptr<const MeshShape>& shape, int count, bool faces);
};

// Above 0: inside a hole, this far from its edge.
float sierpinski(const Vec3f& bary, const Vec3f& height, double levels, double size);

}  // namespace mb
