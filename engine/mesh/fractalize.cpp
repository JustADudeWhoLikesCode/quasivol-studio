#include "fractalize.h"

#include <algorithm>
#include <cmath>

namespace mb {
namespace {

inline float length(const Vec3f& a) { return std::sqrt(dot(a, a)); }

inline uint32_t mixed(int x, int y, int z) {
  uint32_t h = uint32_t(x) * 0x8DA6B343u ^ uint32_t(y) * 0xD8163841u ^ uint32_t(z) * 0xCB1AB31Fu;
  h ^= h >> 13, h *= 0x5BD1E995u, h ^= h >> 15;
  return h;
}

}  // namespace

Fractalizer::Value Fractalizer::copies(const Vec3f& rest, float d, float out) const {
  const MeshShape& M = *s_.shape;
  const bool carve = s_.growth < -0.01;
  Vec3f x = rest;
  float own = d, size = 1, best = d, level = 0, trap = 1;
  const int top = std::max(1, int(std::ceil(s_.levels - 1e-6)));
  const float ca = float(std::cos(s_.turnA)), sa = float(std::sin(s_.turnA));
  float radius = out, spacing = out * std::max(1.3f, 5.6f * float(s_.detail));
  for (int i = 1; i <= top; ++i) {
    if (radius * size < 0.6f * float(s_.voxel)) break;
    const float full = i == top ? std::clamp(float(s_.levels) - float(top - 1), 0.05f, 1.0f) : 1.0f;
    const float rad = radius * full;
    if (own > 2.2f * rad || own < -2.2f * rad) break;
    int c0[3];
    for (int a = 0; a < 3; ++a) c0[a] = int(std::floor(x[a] / spacing - 0.5f));
    float near = 1e9f, chosen = rad * 0.95f;
    Vec3f next;
    for (int k = 0; k < 8; ++k) {
      const int cx = c0[0] + (k & 1), cy = c0[1] + (k >> 1 & 1), cz = c0[2] + (k >> 2 & 1);
      const uint32_t h = mixed(cx + i * 57, cy, cz);
      auto jit = [&](int s) { return (float(h >> s & 255) / 255 - 0.5f) * 0.4f; };
      Vec3f a{(float(cx) + 0.5f + jit(0)) * spacing, (float(cy) + 0.5f + jit(8)) * spacing, (float(cz) + 0.5f + jit(16)) * spacing}, g;
      const float da = M.distance.sample(a, g), gl = length(g);
      if (std::fabs(da) > 0.6f * spacing || !(gl > 0.3f)) continue;
      const Vec3f up = g * (1 / gl);
      a = a - up * (da / gl);
      const Vec3f y = x - a;
      if (dot(y, y) > 9 * rad * rad) {
        near = std::min(near, length(y) - 1.8f * rad);
        continue;
      }
      // Stands on the surface: its up is the way out there, turned at random around it.
      const Vec3f helper = std::fabs(up.z) < 0.9f ? Vec3f{0, 0, 1} : Vec3f{1, 0, 0};
      Vec3f t1 = cross(helper, up);
      t1 = t1 * (1 / length(t1));
      const Vec3f t2 = cross(up, t1);
      const float turn = float(s_.turnB) + float(h >> 24) * float(2 * M_PI / 256), ct = std::cos(turn), st = std::sin(turn);
      float X = dot(y, t1), Y = dot(y, t2), Z = dot(y, up);
      const float X2 = X * ct - Y * st, Y2 = X * st + Y * ct;
      X = X2 * ca - Z * sa, Z = X2 * sa + Z * ca;
      // Different sizes, or neighbours of a flat mesh would merge into one layer.
      const float mine = rad * 0.95f * (0.55f + 0.45f * float((h >> 5) % 97) / 96), scale = 1 / mine;
      const Vec3f local{X * scale, Y2 * scale, Z * scale};
      const float dc = M.distance.sample(local) / scale;
      if (dc < near) near = dc, next = local, chosen = mine;
    }
    if (near > 1e8f) break;
    if (near * size < best) best = std::min(best, near * size), level = float(i) / float(top), trap = 1 - 0.75f * level;
    if (near > 1.5f * rad) break;
    x = next, own = near / chosen, size *= chosen;
    radius = std::clamp(0.12f + 0.5f * float(s_.roughness), 0.1f, 0.6f) * 0.8f;
    spacing = std::max(radius * 2.4f, 0.4f);
  }
  if (carve) {
    // The copies are pressed in instead: as deep as they would stand out.
    best = d > -0.02f ? std::max(d, -(best < d ? best : 1.0f)) : d;
    if (best > d) return {best, best * 0.7f, level, trap};
    best = d;
  }
  return {best, best * 0.7f, level, trap};
}

Fractalizer::Value Fractalizer::sponge(const Vec3f& rest, float d, float in) const {
  const float ca = float(std::cos(s_.turnA)), sa = float(std::sin(s_.turnA)), cb = float(std::cos(s_.turnB)), sb = float(std::sin(s_.turnB));
  float size = std::max(0.02f, float(s_.detail)) * 0.5f, best = d, level = 0, trap = 1;
  Vec3f p = rest;
  const int top = std::max(1, int(std::ceil(s_.levels - 1e-6)));
  const float edge = 1 + 1.4f * (0.5f - float(s_.roughness));  // rougher: wider holes
  for (int i = 1; i <= top; ++i) {
    const float full = i == top ? std::clamp(float(s_.levels) - float(top - 1), 0.0f, 1.0f) : 1.0f;
    float r[3];
    for (int a = 0; a < 3; ++a) {
      const float t = p[a] / size;
      r[a] = std::fabs(1 - 3 * std::fabs(t - 2 * std::floor(t * 0.5f) - 1));
    }
    const float c = std::min({std::max(r[0], r[1]), std::max(r[1], r[2]), std::max(r[2], r[0])});
    const float hole = (std::clamp(edge * full, 0.0f, 1.9f) - c) * size / 3;  // above 0: in a hole
    const float cut = std::min(hole, d + in);
    trap = std::min(trap, std::fabs(hole) / size * 3);
    if (cut > best) best = cut, level = float(i) / float(top);
    size /= 3;
    if (size < 0.8f * float(s_.voxel)) break;
    p = {p.x * cb - p.y * sb, p.x * sb + p.y * cb, p.z};
    p = {p.x, p.y * ca - p.z * sa, p.y * sa + p.z * ca};
  }
  return {best, best, level, trap};
}

// Space in cells that mirror each other, so that nothing breaks where they meet. In each of them
// the fractal is looked at from the middle. The cells are turned against the axes, because
// flat faces of a mesh would otherwise lie along them.
FractalizeResult Fractalizer::tiled(const Vec3f& rest, float d, float in, float out) const {
  const float unit = float(1 / s_.toMesh), size = float(s_.detail) * 0.75f;
  const float c1 = 0.8253f, s1 = 0.5647f, c2 = 0.7317f, s2 = 0.6816f;
  Vec3f p{rest.x * c1 - rest.y * s1, rest.x * s1 + rest.y * c1, rest.z};
  p = {p.x, p.y * c2 - p.z * s2, p.y * s2 + p.z * c2};
  Vec3f q;
  for (int a = 0; a < 3; ++a) {
    const float t = p[a] / size + 0.37f * float(a + 1);
    q[a] = 2 * std::fabs(t - 2 * std::floor(t * 0.5f) - 1) - 1;  // -1..1
  }
  const float r = std::max(length(q), 1e-3f);
  const float a = float(s_.shell[0]), b = float(s_.shell[1]), radial = (b - a) / (in + out), R = a + (d + in) * radial;
  const float around = R / r * 2 / size;
  FractalizeResult o{0, 0, 0, 0, 2};
  o.ask = true;
  o.x = R * q.x / r, o.y = R * q.y / r, o.z = R * q.z / r;
  o.safeScale = unit / std::max(radial, around);
  o.seenScale = unit / std::sqrt(0.5f * (radial * radial + around * around));
  return o;
}

FractalizeResult Fractalizer::at(double X, double Y, double Z) const {
  const Vec3f p{float((X - s_.offset[0]) * s_.toMesh), float((Y - s_.offset[1]) * s_.toMesh), float((Z - s_.offset[2]) * s_.toMesh)};
  const float unit = float(1 / s_.toMesh), most = float(s_.limit);
  float d;
  Vec3f rest;
  const bool fine = s_.frame->sample(p, d, rest);
  if ((s_.levels <= 0 && s_.style != MeshStyle::Wrap) || most < 1e-4f) return {d * unit, d * unit, 0, 1};
  if (!fine) return {(d > 0 ? std::max(d - most, 0.3f * d) : d + most) * unit, d * unit, d > 0 ? 0.0f : 1.0f, 1};
  float in = most, out = most;
  if (s_.protect) {  // thin parts change less, and their neighbourhood too
    const float r = s_.shape->room.sample(rest);
    in = std::min(in, 0.55f * r), out = std::min(out, 0.35f * out + 1.1f * r);
  }
  if (s_.style == MeshStyle::Wrap) in *= float(std::min(1.0, 1 - s_.growth)) + 1e-3f, out *= float(std::min(1.0, 1 + s_.growth)) + 1e-3f;
  if (d >= out) return {std::max(d - out, 0.02f * out) * unit, d * unit, 0, 1};
  if (d <= -in) return {std::min(d + in, -0.02f * in) * unit, d * unit, 1, 1};
  if (s_.style != MeshStyle::Wrap) {
    const float grown = d - float(s_.growth) * (s_.growth > 0 ? out * 0.5f : 0.0f);
    const Value v = s_.style == MeshStyle::Copies ? copies(rest, d, out / 1.3f) : sponge(rest, grown, in);
    return {std::min(v.safe, d + in) * unit, std::min(v.seen, d + in) * unit, v.level, v.trap, 2 + int(s_.levels)};
  }
  if (s_.even) return tiled(rest, d, in, out);
  const Vec3f v = rest - s_.shape->heart;
  const float r = std::max(length(v), 1e-4f), m = std::max(1.0f, float(std::lround(1 / s_.detail))), k = float(s_.spiral) * m;
  const float ct = std::clamp(v.z / r, -1.0f, 1.0f), wind = k * std::log(r);
  const float t = m * std::acos(ct) + wind, f = m * std::atan2(v.y, v.x) + wind, st = std::sin(t);
  const float a = float(s_.shell[0]), b = float(s_.shell[1]), radial = (b - a) / (in + out), R = a + (d + in) * radial;
  // One step here is this much in front of the formula: up and down, and along the surface.
  const float around = R / r * std::sqrt(m * m + k * k) * std::max(1.0f, std::fabs(st) / std::max(std::sqrt(std::max(0.0f, 1 - ct * ct)), 0.1f));
  FractalizeResult o{0, 0, 0, 0, 2};
  o.ask = true;
  o.x = R * st * std::cos(f), o.y = R * st * std::sin(f), o.z = R * std::cos(t);
  o.safeScale = unit / std::max(radial, around);
  o.seenScale = unit / std::sqrt(0.5f * (radial * radial + around * around));
  return o;
}

}  // namespace mb
