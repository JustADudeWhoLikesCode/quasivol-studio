// Triangle meshes, still or animated, for Fractalize.
//
// Read directly: OBJ, STL, PLY and glTF/GLB (with its skeletons, shape keys and
// moving objects). Numbered OBJ, STL and PLY files are one animation. Everything
// Blender opens (.blend, FBX, Alembic, USD, Collada) arrives as a .qvmesh file
// that integrations/blender/read_mesh.py writes.
#pragma once

#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mb {

struct Vec3f {
  float x = 0, y = 0, z = 0;
  Vec3f operator+(const Vec3f& o) const { return {x + o.x, y + o.y, z + o.z}; }
  Vec3f operator-(const Vec3f& o) const { return {x - o.x, y - o.y, z - o.z}; }
  Vec3f operator*(float s) const { return {x * s, y * s, z * s}; }
  float operator[](int a) const { return (&x)[a]; }
  float& operator[](int a) { return (&x)[a]; }
};
inline float dot(const Vec3f& a, const Vec3f& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float length(const Vec3f& a) { return std::sqrt(dot(a, a)); }
inline Vec3f cross(const Vec3f& a, const Vec3f& b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

struct Mesh {
  std::vector<Vec3f> points;
  std::vector<uint32_t> corners;  // three per triangle
  std::vector<float> uv;          // two per corner, or empty; only known for the first frame if the points change
  size_t triangles() const { return corners.size() / 3; }
};

class MeshSource {
 public:
  virtual ~MeshSource() = default;
  // Opens a file. Throws std::runtime_error with a sentence for people.
  static std::shared_ptr<MeshSource> open(const std::string& path);

  int frames = 1;       // 1: it doesn't move
  double fps = 24;
  bool yUp = false;     // the file format's usual direction; Blender's is Z up
  bool matched = true;  // the same points in every frame, so the pattern can follow them
  std::string kind;     // "glTF", "OBJ", ...

  bool guided = false;  // not matched, but guide() is: it tells how the mesh moves
  virtual Mesh guide(double) const { return {}; }

  // The mesh at a position counted in frames from 0, between two frames if matched. Safe from any thread.
  virtual Mesh at(double frame) const = 0;
};

// Every frame as one .qvmesh file, for a project to carry. With `turn`, meshes with Y up are turned to Z up.
void writeMesh(const MeshSource& s, const std::string& path, bool turn);

bool readsDirectly(const std::string& path);   // without Blender
bool readsWithBlender(const std::string& path);

std::shared_ptr<MeshSource> openGltf(const std::string& path);

}  // namespace mb
