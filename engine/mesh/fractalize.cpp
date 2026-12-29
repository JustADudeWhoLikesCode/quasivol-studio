// Puts the relief and the holes onto the distance field of a mesh, and answers the bake's
// questions about points.
#include "fractalize.h"

#include <algorithm>
#include <cmath>

namespace mb {
namespace {

inline float smooth(float a, float b, float x) {
  const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3 - 2 * t);
}

// The way out of the mesh, without the steps between the field's cells.
Vec3f outwards(const DenseField& f, const Vec3f& p) {
  const float h = f.cell;
  return {f.sample({p.x + h, p.y, p.z}) - f.sample({p.x - h, p.y, p.z}), f.sample({p.x, p.y + h, p.z}) - f.sample({p.x, p.y - h, p.z}), f.sample({p.x, p.y, p.z + h}) - f.sample({p.x, p.y, p.z - h})};
}

}  // namespace

// Prepares what stays the same in every frame: the pictures of the fractal and where they lie.
Fractalizer::Fractalizer(const FractalizeSetup& s) : s_(s) {
  if (s_.box) return;
  if (s_.layout != ReliefLayout::Separate) {
    if ((!s_.map && s_.layout != ReliefLayout::Around) || !s_.picture || s_.limit < 1e-4 || !(s_.tiles > 0)) s_.picture.reset();
    return;
  }
  if (!s_.picture || !s_.spots || s_.spots->spots.empty() || s_.limit < 1e-4 || s_.number <= 0) {
    s_.picture.reset();
    return;
  }
  const auto& all = s_.spots->spots;
  const size_t top = std::min(all.size(), size_t(std::ceil(s_.number - 1e-9)));
  // Between two whole numbers the last one grows, and the others shrink to their new size.
  const float part = float(std::clamp(s_.number - double(top - 1), 0.0, 1.0)), last = all[top - 1].cover, before = top > 1 ? all[top - 2].cover : last;
  const float cover = before + (last - before) * part;
  float largest = 0;
  smallest_ = 1e30f;
  for (size_t i = 0; i < top; ++i) {
    const auto& q = all[i];
    Sticker k;
    k.at = q.at, k.up = q.up, k.press = s_.side == ReliefSide::Press || (s_.side == ReliefSide::Both && i % 2 == 1);
    const float turn = s_.turned ? q.chance * float(2 * M_PI) : 0, c = std::cos(turn), n = std::sin(turn);
    const Vec3f other = cross(q.up, q.side);
    k.a = q.side * c + other * n, k.b = other * c - q.side * n;
    k.radius = std::clamp(cover * 0.85f * float(s_.size) * (1 - float(s_.vary) * std::fmod(q.chance * 7.31f, 1.0f)), 0.01f, 3.0f);
    k.strength = i + 1 == top ? part : 1;
    largest = std::max(largest, k.radius), smallest_ = std::min(smallest_, k.radius);
    stickers_.push_back(k);
  }
  cell_ = std::max(largest * 0.4f, 0.06f), lo_ = s_.shape->distance.lo;
  for (int a = 0; a < 3; ++a) n_[a] = std::max(1, int(std::ceil(float(s_.shape->distance.n[a]) * s_.shape->distance.cell / cell_)));
  std::vector<std::vector<uint32_t>> in(size_t(n_[0]) * size_t(n_[1]) * size_t(n_[2]));
  for (uint32_t i = 0; i < stickers_.size(); ++i) {
    const Sticker& k = stickers_[i];
    int from[3], to[3];
    for (int a = 0; a < 3; ++a) from[a] = std::clamp(int(std::floor((k.at[a] - k.radius - lo_[a]) / cell_)), 0, n_[a] - 1), to[a] = std::clamp(int(std::floor((k.at[a] + k.radius - lo_[a]) / cell_)), 0, n_[a] - 1);
    for (int x = from[0]; x <= to[0]; ++x)
      for (int y = from[1]; y <= to[1]; ++y)
        for (int z = from[2]; z <= to[2]; ++z) in[(size_t(x) * size_t(n_[1]) + size_t(y)) * size_t(n_[2]) + size_t(z)].push_back(i);
  }
  first_.push_back(0);
  for (const auto& l : in) list_.insert(list_.end(), l.begin(), l.end()), first_.push_back(uint32_t(list_.size()));
}

// The height at a point of the surface, from every fractal that covers it.
float Fractalizer::relief(const Vec3f& on, const Vec3f& out, float& colour, float& slope) const {
  size_t c = 0;
  for (int a = 0; a < 3; ++a) c = c * size_t(n_[a]) + size_t(std::clamp(int(std::floor((on[a] - lo_[a]) / cell_)), 0, n_[a] - 1));
  float up = 0, down = 0, best = 0;
  colour = 1, slope = 0;
  for (uint32_t i = first_[c]; i < first_[c + 1]; ++i) {
    const Sticker& k = stickers_[list_[i]];
    const Vec3f y = on - k.at;
    const float r = length(y) / k.radius;
    if (r >= 1) continue;
    float facing = dot(out, k.up);
    if (s_.shape->sheet) facing = std::fabs(facing);
    const float seen = smooth(-0.1f, 0.35f, facing) * (1 - smooth(0.72f, 1, r)) * k.strength;
    if (seen <= 0) continue;
    // As far from the middle as on the surface, in the direction seen from above.
    float u = dot(y, k.a), v = dot(y, k.b);
    const float flat = std::sqrt(u * u + v * v), wide = flat > 1e-9f ? r / flat : 0;
    float h, t, g;
    s_.picture->at(u * wide, v * wide, float(s_.detail) / k.radius, h, t, g);
    h *= seen;
    float& side = k.press ? down : up;
    if (h > side) {
      side = h;
      if (h > best) best = h, colour = t, slope = (g * seen + 3 * h) / k.radius;
    }
  }
  return up - down;
}

// The same for a relief that is laid by a UV map or around the whole mesh.
float Fractalizer::mapped(const Vec3f& on, float& colour, float& slope) const {
  const SurfaceMap& M = *s_.map;
  MeshTree::Hit hit;
  M.tree.nearest(on, hit);
  const size_t t = size_t(hit.slot) * 3;
  Vec3f a = M.at[t] * hit.bary.x + M.at[t + 1] * hit.bary.y + M.at[t + 2] * hit.bary.z;
  float h, steep = M.stretch[size_t(hit.slot)];
  // Details much finer than the relief is high would be loose spikes.
  const float blur = std::max(0.08f * float(s_.limit), float(s_.detail)) * (M.corner[t] * hit.bary.x + M.corner[t + 1] * hit.bary.y + M.corner[t + 2] * hit.bary.z) * (s_.layout == ReliefLayout::Whole ? 1.0f : 2.0f);
  if (s_.layout == ReliefLayout::Whole) {
    a = a * (1 / std::max(length(a), 1e-6f));
    if (a.z <= 0) s_.picture->at(a.x / (1 - a.z), a.y / (1 - a.z), blur, h, colour, slope);
    else s_.far->at(a.x / (1 + a.z), -a.y / (1 + a.z), blur, h, colour, slope);
  } else {
    s_.picture->at(mirrored(a.x), mirrored(a.y), blur, h, colour, slope);
    steep *= 2;
    if (!M.seams.nodes.empty() && s_.seam > 0) {
      MeshTree::Hit cut;
      M.seams.nearest(on, cut);
      const float seen = smooth(0, float(s_.seam), std::sqrt(cut.d2));
      slope = slope * steep * seen + h * (seen < 1 ? 1.5f / float(s_.seam) : 0), steep = 1, h *= seen;
    }
  }
  slope *= steep;
  return sided(h);
}

float Fractalizer::sided(float h) const { return s_.side == ReliefSide::Press ? -h : s_.side == ReliefSide::Both ? 2 * h - 1 : h; }

// The fractal as seen from the front, the side and from above, each repeated mirrored. A place shows the
// view it faces most. Where it faces between two of them, the higher relief wins, so that two fractals
// don't mix into a blur, and the change is still smooth.
float Fractalizer::around(const Vec3f& on, const Vec3f& out, float& colour, float& slope) const {
  const float per = float(s_.tiles);  // units of the picture in one normalised unit; a picture is 2 wide
  const float blur = std::max(0.08f * float(s_.limit), float(s_.detail)) * per;
  // Seen from the side, up stays up. Each view starts at another place of the picture, so that they don't
  // meet as mirror images.
  static constexpr int U[3] = {1, 0, 0}, V[3] = {2, 2, 1};
  static constexpr float shift[3][2] = {{0.37f, 0.11f}, {0.71f, 0.53f}, {0.19f, 0.83f}};
  float w[3], h[3] = {}, c[3] = {}, g[3] = {}, score[3], sum = 0, top = -1e30f;
  for (int a = 0; a < 3; ++a) {
    const float n = out[a] * out[a];
    sum += w[a] = n * n;
  }
  for (int a = 0; a < 3; ++a) {
    w[a] /= std::max(sum, 1e-12f);
    if (w[a] > 0.01f) {
      const float u = on[U[a]] * (out[a] < 0 ? -0.5f : 0.5f) * per + shift[a][0], v = on[V[a]] * 0.5f * per + shift[a][1];
      s_.picture->at(mirrored(u), mirrored(v), blur, h[a], c[a], g[a]);
    }
    score[a] = h[a] + 3 * w[a], top = std::max(top, score[a]);
  }
  float W = 0, H = 0, C = 0, G = 0;
  for (int a = 0; a < 3; ++a) {
    const float k = std::max(score[a] - top + 0.25f, 0.0f) * smooth(0.01f, 0.06f, w[a]);
    W += k, H += k * h[a], C += k * c[a], G += k * g[a];
  }
  W = std::max(W, 1e-6f);
  colour = C / W, slope = G / W * per * 1.5f;
  return sided(H / W);
}

// One point of space: its distance to the mesh, moved by the relief, with the holes cut out.
FractalizeResult Fractalizer::at(double X, double Y, double Z) const {
  const Vec3f p{float((X - s_.offset[0]) * s_.toMesh), float((Y - s_.offset[1]) * s_.toMesh), float((Z - s_.offset[2]) * s_.toMesh)};
  const float unit = float(1 / s_.toMesh), most = s_.picture ? float(s_.limit) : 0, D = float(s_.depth);
  const bool holes = bool(s_.net);
  float d;
  Vec3f rest;
  const bool fine = s_.frame->sample(p, d, rest);
  if (s_.box) {
    if (!fine) return {(d > 0 ? d : -0.01f) * unit, d * unit, 0, 1};
    if (d >= float(s_.margin)) return {d * unit, d * unit, 0, 1};
    if (-d > float(s_.core)) return {-0.01f * unit, -0.01f * unit, 0, 1};
    MandelboxPoint o;
    if (!s_.box->at(rest, float(s_.margin) + 0.01f, o)) return {d * unit, d * unit, 0, 1};
    float near = o.distance + (o.distance > 0 ? o.beside : std::max(0.0f, o.beside + o.distance)), look = std::max(o.seen, 0.0f) + o.beside;
    if (o.beside <= 0) look = o.seen;
    else near = std::max(near, 0.7f * o.beside);
    if (s_.box->others() && o.beside > 0 && d < look) return {d * unit, d * unit, 0, 1};
    // A solid core comes nearer from below.
    if (s_.core < 1e8) near = std::min(near, std::max(0.0f, float(s_.core) + d) + 0.002f), look = std::min(look, std::max(0.0f, float(s_.core) + d));
    return {near * unit, look * unit, o.level, o.trap, o.work};
  }
  if (!s_.picture && !holes) return {d * unit, d * unit, 0, 1};
  const float deep = std::max(most, holes ? D : 0);
  if (!fine) {
    if (d > 0) return {std::max(d - most, 0.3f * d) * unit, d * unit, 0, 1};
    if (holes && s_.hollow) return {std::max(-d - deep, -0.3f * d) * unit, -d * unit, 0, 1};
    return {std::min(d + deep, 0.3f * d) * unit, d * unit, 0, 1};
  }
  float in = most, out = most;
  if (s_.protect && s_.picture) {  // thin parts change less, and their neighbourhood too
    const float r = s_.shape->room.sample(rest);
    in = std::min(in, 0.5f * r), out = std::min(out, 0.35f * out + 1.1f * r);
  }
  if (d >= out + float(s_.margin)) return {std::max(d - out, 0.02f * out) * unit, d * unit, 0, 1};
  if (d <= -std::max(in, holes ? D : 0) - float(s_.margin) && !(holes && s_.hollow)) return {-0.01f * unit, -0.01f * unit, 0, 1};
  // The place on the surface below this one.
  Vec3f g = outwards(s_.shape->distance, rest);
  const float lg = length(g);
  Vec3f on = rest;
  if (lg > 1e-6f) g = g * (1 / lg), on = rest - g * d;
  float f = d, colour = 1, slope = 0, level = 0;
  float safe = 1, seen = 1, weight = 1;
  if (s_.weight) {
    const double q[3] = {rest.x / s_.toMesh + s_.offset[0], rest.y / s_.toMesh + s_.offset[1], rest.z / s_.toMesh + s_.offset[2]};
    weight = float(std::clamp(s_.weight(q), 0.0, 1.0));
  }
  if (s_.picture) {
    float h = s_.layout == ReliefLayout::Separate ? relief(on, g, colour, slope) : s_.layout == ReliefLayout::Around ? around(on, g, colour, slope) : mapped(on, colour, slope);
    h *= weight, slope *= weight;
    const float high = h > 0 ? out : in;
    f = d - h * high, level = std::fabs(h);
    const float s = slope * high, top = (s_.picture->steepest + 3) * (s_.layout == ReliefLayout::Around ? float(s_.tiles) * 2 : s_.map ? s_.map->most * 1.5f : 1 / smallest_) * high;
    seen = 1 / std::sqrt(1 + s * s), safe = std::max(0.08f, 1 / std::sqrt(1 + top * top));
  }
  float near = f * safe, look = f * seen;
  if (holes) {
    float hole = -1e30f, edge = 0;
    if (!s_.net->tree.nodes.empty()) {
      MeshTree::Hit h;
      s_.net->tree.nearest(on, h);
      hole = std::min(sierpinski(s_.net->where(h), s_.net->height[size_t(h.slot)], s_.holeLevels, s_.holeSize), s_.net->reach - std::sqrt(h.d2));
    }
    if (s_.weight) hole = std::min(hole, (weight - 0.5f) * 0.2f);  // only where it is painted
    edge = std::exp(-std::fabs(hole) * 25);  // brightest along the edges of the holes, so that small ones stand out
    const float wall = -(d + D);  // above 0: deeper than the wall is thick
    if (!s_.hollow) hole = std::min(hole, -wall);
    else hole = std::max(hole, wall);
    near = std::max(near, hole * 0.6f), look = std::max(look, hole);
    if (edge > level) level = edge, colour = std::min(colour, 1 - 0.8f * edge);
  }
  return {near * unit, look * unit, level, colour, 4};
}

}  // namespace mb
