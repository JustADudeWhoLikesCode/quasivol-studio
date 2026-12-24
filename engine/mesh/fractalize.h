// Fractalize: a fractal that keeps the form of a mesh.
//
// Three ways of making it, all calculated in the mesh's starting pose:
//
//  wrap    The fractal of the formula, wrapped around the mesh. A place near the surface becomes
//          a direction, seen from the deepest point of the mesh, and a height above the surface.
//          The height picks a radius in the shell where the fractal has its detail, and the
//          formula is asked about that place. Along long parts the direction hardly changes, so
//          it is also turned with the logarithm of the distance: like z^(m + ik), it winds the
//          pattern into spirals. Works with every formula, also with your own.
//  copies  Small copies of the mesh stand on its surface, with smaller ones on them.
//  sponge  The holes of a Menger sponge, cut as deep as is allowed.
//
// "Freedom" is how far the surface may move. Farther out nothing is ever solid, and deeper inside
// everything is, so the result always keeps the form of the mesh.
//
// That a distance field can steer a fractal's radius is also the idea of A. L. Schor and T. Kim,
// "A Shape Modulus for Fractal Geometry Generation" (2023); the method here is a different one.
#pragma once

#include <memory>

#include "mesh_field.h"

namespace mb {

enum class MeshStyle { Wrap, Copies, Sponge };

struct FractalizeSetup {
  std::shared_ptr<const MeshShape> shape;
  std::shared_ptr<const MeshFrame> frame;
  MeshStyle style = MeshStyle::Wrap;
  double limit = 0.07;      // how far the surface may move, in normalised units
  double levels = 3;
  double roughness = 0.5;   // how strong the finer levels are
  double growth = 0;        // -1: only carve, 1: only grow
  double detail = 0.3;      // size of the largest details (copies, sponge)
  double spiral = 0.5;      // wrap
  bool even = true;         // wrap: repeated all over the surface instead of once around the middle
  double shell[2] = {0.7, 1.1};  // wrap: the radii between which the fractal has its surface
  bool protect = true;      // thin parts move less
  double turnA = 0, turnB = 0;  // radians, from one level to the next
  double voxel = 0.01;      // normalised: finer details than this aren't calculated
  double toMesh = 1;        // fractal units -> normalised
  double offset[3] = {0, 0, 0};
};

struct FractalizeResult {
  float distance;  // signed, in fractal units; an estimate that isn't too large
  float seen;      // the same, but as close as possible: for the soft edge
  float level;     // 0..1: which level decided
  float trap;      // for colours
  int work = 1;
  // Set when the formula decides: where to ask it, and how its distances compare with those here.
  bool ask = false;
  float x = 0, y = 0, z = 0, safeScale = 1, seenScale = 1;
};

class Fractalizer {
 public:
  explicit Fractalizer(const FractalizeSetup& s) : s_(s) {}
  // A point in fractal units.
  FractalizeResult at(double x, double y, double z) const;

 private:
  struct Value {
    float seen, safe, level, trap;
  };
  FractalizeResult tiled(const Vec3f& rest, float d, float in, float out) const;
  Value copies(const Vec3f& rest, float d, float out) const;
  Value sponge(const Vec3f& rest, float d, float in) const;
  FractalizeSetup s_;
};

}  // namespace mb
