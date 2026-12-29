// The distance to a mesh, signed (negative inside), and where every point near
// the surface was when the mesh was in its starting pose.
//
// Fractalize calculates its pattern in the starting pose, so the pattern is
// fixed to the surface: it moves, turns and bends with the mesh.
//
// All coordinates here are normalised: the mesh in its starting pose is centred
// on the origin, and its longest side goes from -1 to 1.
#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "mesh.h"

namespace mb {

class ThreadPool;

struct MeshSettings {
  std::string path;    // the file the person chose
  std::string source;  // what is really read: the same, or a .qvmesh made from it
  int up = 0;          // 0: as usual for the file, 1: Y, 2: Z
  double rest = 0;     // frame whose pose the pattern belongs to
  int fill = 0;        // 0: decide, 1: solid, 2: only the surface, as a sheet
  double thickness = 0.02;  // of a sheet, as part of the mesh's size
  bool operator==(const MeshSettings&) const = default;
};

// How many handles a surface has: the hole of a ring or of the letter O is one, a ball has none.
// Points at the same place count as one.
int handlesOf(const std::vector<Vec3f>& points, const std::vector<uint32_t>& tris);

// A mesh ready for questions: a tree of boxes over its triangles.
struct MeshTree {
  struct Node {
    Vec3f lo, hi;
    uint32_t first = 0, count = 0;  // count 0: children are first and first + 1
    Vec3f centre, normal;           // for the winding number: area-weighted
    float radius = 0;
  };
  std::vector<Node> nodes;
  std::vector<uint32_t> order;  // triangles, as the leaves list them
  std::vector<Vec3f> corners;   // three per triangle, in that order

  void build(const std::vector<Vec3f>& points, const std::vector<uint32_t>& tris);
  void refit(const std::vector<Vec3f>& points, const std::vector<uint32_t>& tris);  // same triangles, moved
  struct Hit {
    float d2 = 1e30f;
    int slot = -1;  // place in `order`
    Vec3f at, bary;
  };
  void nearest(const Vec3f& p, Hit& best) const;  // improves `best`
  // Triangles that may be the nearest for some point within `radius` of `p`. False: more than `most`.
  bool around(const Vec3f& p, float radius, std::vector<uint32_t>& slots, size_t most) const;
  void nearest(const Vec3f& p, Hit& best, const std::vector<uint32_t>& slots) const;
  float winding(const Vec3f& p) const;            // about 1 inside, 0 outside
};

// The surface in one pose. Where parts of a model overlap, the walls inside are left out;
// then the triangles are pieces of the mesh's own.
struct Surface {
  MeshTree tree;
  std::vector<uint32_t> from;  // piece -> triangle of the mesh; empty when nothing was cut
  std::vector<Vec3f> bary;     // three per piece: its corners inside that triangle
  std::shared_ptr<MeshTree> whole;  // everything, when pieces were left out: it knows what is inside
  int facing = 0;              // 1: all triangles face outwards, -1: inwards, 0: mixed
  void look();                 // finds `facing`
  bool open = false;           // the inside has to be found by winding numbers alone
  // The triangle of the mesh and the place in it.
  uint32_t place(const MeshTree::Hit& h, Vec3f& w) const {
    const uint32_t t = tree.order[size_t(h.slot)];
    if (from.empty()) return w = h.bary, t;
    w = bary[size_t(t) * 3] * h.bary.x + bary[size_t(t) * 3 + 1] * h.bary.y + bary[size_t(t) * 3 + 2] * h.bary.z;
    return from[t];
  }
};

// A box of numbers with smooth values in between.
struct DenseField {
  int n[3] = {0, 0, 0};
  Vec3f lo;
  float cell = 1;
  std::vector<float> v;
  float at(int x, int y, int z) const { return v[(size_t(x) * size_t(n[1]) + size_t(y)) * size_t(n[2]) + size_t(z)]; }
  float sample(const Vec3f& p) const;                  // outside the box: plus the distance to it
  float sample(const Vec3f& p, Vec3f& gradient) const;
};

class MeshShape;

// The mesh at one moment.
class MeshFrame {
 public:
  Vec3f lo, hi;       // of its points
  float reach = 0;    // fine values exist up to this far from the surface
  // Distance in the starting pose's scale, and the place in the starting pose. False: too far away, only the distance is known.
  bool sample(const Vec3f& p, float& distance, Vec3f& rest) const;
  size_t bytes() const { return values_.size() * 4 + index_.size() * 4 + far_.v.size() * 4; }

 private:
  friend class MeshShape;
  DenseField far_;
  std::vector<int32_t> index_;  // brick of each coarse cell, or -1
  std::vector<float> values_;   // 9^3 corners of 8^3 cells each, one or four numbers
  int width_ = 1;
  float cell_ = 0.01f;
};

class MeshShape {
 public:
  // The last ones used are kept. Throws std::runtime_error.
  static std::shared_ptr<const MeshShape> get(const MeshSettings& s);
  static void setPool(ThreadPool* pool);  // for the calculations; not to be used from inside its own jobs

  std::shared_ptr<const MeshSource> source;
  bool sheet = false;       // calculated as a sheet with a thickness
  bool open = false;        // the mesh has holes
  int handles = 0;          // holes through it, like the one of the letter O (handlesOf)
  size_t triangles = 0;
  Vec3f centre;             // of the starting pose, in the file's units (Z up)
  float scale = 1;          // normalised = (point - centre) * scale

  DenseField distance;      // starting pose
  DenseField room;          // how thick the mesh is around here: half of it
  Vec3f heart;              // the deepest point inside
  float outer = 1;          // from there to the farthest point
  float logMean = 0, logSpread = 1;  // of ln(radius / outer), seen from the heart

  // Fine values every `cell`, up to `reach` from the surface.
  std::shared_ptr<const MeshFrame> frame(double at, float cell, float reach) const;
  void bounds(double at, Vec3f& lo, Vec3f& hi) const;

  // The starting pose, normalised.
  const std::vector<Vec3f>& points() const { return points_; }
  const std::vector<uint32_t>& corners() const { return tris_; }
  const std::vector<float>& uv() const { return uv_; }  // two per corner, or empty
  float halfThickness() const { return half_; }  // of a sheet, otherwise 0
  static ThreadPool* pool();

 private:
  explicit MeshShape(const MeshSettings& s);
  Mesh posed(double at) const;  // normalised, points joined
  void place(std::vector<Vec3f>& points) const;  // from the file's units
  void dropHidden(Surface& s, const std::vector<Vec3f>& points, const std::vector<uint32_t>& tris) const;
  bool fill(Surface& s, DenseField& f, const std::function<float(const MeshTree::Hit&)>& scale) const;
  void measure();

  MeshSettings s_;
  std::vector<uint32_t> join_;  // point of the file -> joined point
  size_t joined_ = 0;
  std::vector<uint32_t> tris_;  // of the starting pose, joined
  std::vector<float> uv_;
  std::vector<Vec3f> points_;   // starting pose
  Surface surface_;
  std::vector<Vec3f> guide_;    // points and triangles of the guide in the starting pose, if there is one
  std::vector<uint32_t> guideTris_;
  float half_ = 0;              // of a sheet's thickness
  struct Kept {
    double at;
    float cell, reach;
    std::shared_ptr<const MeshFrame> frame;
  };
  mutable std::mutex m_;
  mutable std::vector<Kept> kept_;
};

}  // namespace mb
