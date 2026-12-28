// Fractalize as a Mandelbox: for meshes made of rectangular faces.
//
// A closed body with only rectangular faces (or faces whose corners are all right angles) can be cut
// into boxes. Each box is filled with a Mandelbox that is exactly as large, so its flat sides lie in
// the faces of the mesh. Long boxes get several in a row. Everything is calculated in the mesh's
// starting pose, so the fractal moves with it.
#pragma once

#include <memory>
#include <vector>

#include "mesh_field.h"

namespace mb {

struct MandelboxSettings {
  double scale = 2.5, fold = 1, inner = 0.5, outer = 1;  // the formula's numbers
  double iterations = 12;
  double turn = 0;       // radians, in every step
  double number = 1;     // Mandelboxes along the shortest side of each box
  bool stretch = false;  // one per box, however long it is
  double depth = 1;      // how deep it reaches: 1 is to the middle, less leaves a solid core
  bool operator==(const MandelboxSettings&) const = default;
};

// The boxes that a mesh consists of.
struct BoxParts {
  struct Part {  // connected faces
    Vec3f axis[3];
    std::vector<float> cut[3];  // where its faces are, along each axis
    std::vector<int32_t> box;   // of each cell between the cuts, or -1
    Vec3f lo, hi;               // in the mesh's own directions
    Vec3f to(const Vec3f& p) const { return {dot(p, axis[0]), dot(p, axis[1]), dot(p, axis[2])}; }
  };
  struct Box {
    Vec3f lo, hi;  // along the part's axes
  };
  std::vector<Part> parts;
  std::vector<Box> boxes;
  int others = 0;  // connected parts with other faces; they stay as they are
  static std::shared_ptr<const BoxParts> get(const std::shared_ptr<const MeshShape>& shape);
  // A quick look at a file's mesh: how many connected parts could be boxes, and how many can't.
  static void count(const std::vector<Vec3f>& points, const std::vector<uint32_t>& corners, int& boxes, int& others);
};

struct MandelboxPoint {
  float distance = 1e30f;  // to the fractal, negative inside; not too large
  float seen = 1e30f;      // as close as possible
  float trap = 1, level = 0;
  float beside = 0;        // so far outside of the boxes the point is; not part of the distances
  int work = 0;
};

class Mandelbox {
 public:
  Mandelbox(const MandelboxSettings& s, std::shared_ptr<const BoxParts> parts, double voxel);
  // p: in the starting pose. False: it is more than `slack` away from all of the boxes.
  bool at(const Vec3f& p, float slack, MandelboxPoint& out) const;
  bool others() const { return parts_->others > 0; }

 private:
  MandelboxPoint one(const Vec3f& local, const Vec3f& half) const;
  MandelboxSettings s_;
  std::shared_ptr<const BoxParts> parts_;
  double voxel_, size_ = 6;  // size_: from the middle of a Mandelbox to its sides, in its own units
  struct Tiles {
    int n[3];
  };
  std::vector<Tiles> tiles_;
};

}  // namespace mb
