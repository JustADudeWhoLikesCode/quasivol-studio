// Double precision vectors and affine matrices for placing volumes.
#pragma once

#include <cmath>

#include "gpu.h"

namespace qv {

// Plain numbers and not a Clang vector: those want 32-byte alignment, which objects made with
// make_shared don't get on Windows.
struct double3 {
  double x, y, z;
  double operator[](int i) const { return i == 0 ? x : i == 1 ? y : z; }
  double3 operator-() const { return {-x, -y, -z}; }
#define QV_D3(op)                                                                                        \
  friend double3 operator op(double3 a, double3 b) { return {a.x op b.x, a.y op b.y, a.z op b.z}; }      \
  friend double3 operator op(double3 a, double b) { return {a.x op b, a.y op b, a.z op b}; }             \
  friend double3 operator op(double a, double3 b) { return {a op b.x, a op b.y, a op b.z}; }             \
  double3& operator op##=(double3 b) { return *this = *this op b; }                                      \
  double3& operator op##=(double b) { return *this = *this op b; }
  QV_D3(+) QV_D3(-) QV_D3(*) QV_D3(/)
#undef QV_D3
};
inline double3 d3(double x, double y, double z) { return {x, y, z}; }
inline double3 d3(double x) { return d3(x, x, x); }
inline double3 d3(float3 v) { return d3(double(v.x), double(v.y), double(v.z)); }
inline double3 lower(double3 a, double3 b) { return d3(std::fmin(a.x, b.x), std::fmin(a.y, b.y), std::fmin(a.z, b.z)); }
inline double3 upper(double3 a, double3 b) { return d3(std::fmax(a.x, b.x), std::fmax(a.y, b.y), std::fmax(a.z, b.z)); }
inline double dot(double3 a, double3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline double length(double3 a) { return std::sqrt(dot(a, a)); }
inline double3 cross(double3 a, double3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float3 f3(double3 v) { return msl::vec<float3>(float(v.x), float(v.y), float(v.z)); }

struct Affine {
  double3 x = d3(1, 0, 0), y = d3(0, 1, 0), z = d3(0, 0, 1), t = d3(0);
  static Affine translate(double3 v) { Affine a; a.t = v; return a; }
  static Affine scale(double s) { Affine a; a.x *= s, a.y *= s, a.z *= s; return a; }
  static Affine from(const double* m) {  // 16 numbers, column by column
    return {d3(m[0], m[1], m[2]), d3(m[4], m[5], m[6]), d3(m[8], m[9], m[10]), d3(m[12], m[13], m[14])};
  }
  static Affine from(const msl::float4x4& m) { return {d3(m[0].xyz), d3(m[1].xyz), d3(m[2].xyz), d3(m[3].xyz)}; }
  double3 dir(double3 v) const { return x * v.x + y * v.y + z * v.z; }
  double3 point(double3 v) const { return dir(v) + t; }
  Affine operator*(const Affine& b) const { return {dir(b.x), dir(b.y), dir(b.z), point(b.t)}; }
  double determinant() const { return dot(x, cross(y, z)); }
  double meanScale() const { return std::cbrt(std::fabs(determinant())); }
  Affine inverse() const {
    const double k = 1 / determinant();
    const double3 a = cross(y, z) * k, b = cross(z, x) * k, c = cross(x, y) * k;
    Affine r{d3(a.x, b.x, c.x), d3(a.y, b.y, c.y), d3(a.z, b.z, c.z), d3(0)};
    r.t = -r.dir(t);
    return r;
  }
  msl::float4x4 single() const {
    msl::float4x4 m;
    m[0] = msl::vec<float4>(f3(x), 0.f), m[1] = msl::vec<float4>(f3(y), 0.f), m[2] = msl::vec<float4>(f3(z), 0.f), m[3] = msl::vec<float4>(f3(t), 1.f);
    return m;
  }
  void box(double3 lo, double3 hi, double3& a, double3& b) const {
    a = d3(INFINITY), b = d3(-INFINITY);
    for (int i = 0; i < 8; i++) {
      const double3 p = point(d3(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z));
      a = lower(a, p), b = upper(b, p);
    }
  }
};

}  // namespace qv
