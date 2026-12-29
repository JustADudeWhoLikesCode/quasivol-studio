// Builds a search tree over a mesh and answers how far a point is from it, on which side, and
// where it was in the reference frame.
#include "mesh_field.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <unordered_map>

#include "../bake/threadpool.h"
#include "../platform/platform.h"

namespace mb {
namespace {

ThreadPool* g_pool = nullptr;

void spread(size_t count, size_t grain, const std::function<void(size_t, size_t)>& fn) {
  if (g_pool && count > grain) parallelFor(*g_pool, count, grain, [&](size_t b, size_t e, int) { fn(b, e); });
  else if (count) fn(0, count);
}

inline Vec3f least(const Vec3f& a, const Vec3f& b) { return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)}; }
inline Vec3f most(const Vec3f& a, const Vec3f& b) { return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}; }
inline float boxDistance2(const Vec3f& p, const Vec3f& lo, const Vec3f& hi) {
  const float x = std::max({lo.x - p.x, 0.0f, p.x - hi.x}), y = std::max({lo.y - p.y, 0.0f, p.y - hi.y}), z = std::max({lo.z - p.z, 0.0f, p.z - hi.z});
  return x * x + y * y + z * z;
}

// The nearest point of a triangle (Ericson, Real-Time Collision Detection, 5.1.5).
Vec3f onTriangle(const Vec3f& p, const Vec3f& a, const Vec3f& b, const Vec3f& c, Vec3f& w) {
  const Vec3f ab = b - a, ac = c - a, ap = p - a;
  const float d1 = dot(ab, ap), d2 = dot(ac, ap);
  if (d1 <= 0 && d2 <= 0) return w = {1, 0, 0}, a;
  const Vec3f bp = p - b;
  const float d3 = dot(ab, bp), d4 = dot(ac, bp);
  if (d3 >= 0 && d4 <= d3) return w = {0, 1, 0}, b;
  const float vc = d1 * d4 - d3 * d2;
  if (vc <= 0 && d1 >= 0 && d3 <= 0) {
    const float v = d1 - d3 > 0 ? d1 / (d1 - d3) : 0;
    return w = {1 - v, v, 0}, a + ab * v;
  }
  const Vec3f cp = p - c;
  const float d5 = dot(ab, cp), d6 = dot(ac, cp);
  if (d6 >= 0 && d5 <= d6) return w = {0, 0, 1}, c;
  const float vb = d5 * d2 - d1 * d6;
  if (vb <= 0 && d2 >= 0 && d6 <= 0) {
    const float v = d2 - d6 > 0 ? d2 / (d2 - d6) : 0;
    return w = {1 - v, 0, v}, a + ac * v;
  }
  const float va = d3 * d6 - d5 * d4;
  if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) {
    const float n = (d4 - d3) + (d5 - d6), v = n > 0 ? (d4 - d3) / n : 0;
    return w = {0, 1 - v, v}, b + (c - b) * v;
  }
  const float sum = va + vb + vc;
  if (!(sum > 0)) return w = {1, 0, 0}, a;
  const float v = vb / sum, u = vc / sum;
  return w = {1 - v - u, v, u}, a + ab * v + ac * u;
}

float solidAngle(const Vec3f& p, const Vec3f& A, const Vec3f& B, const Vec3f& C) {
  const Vec3f a = A - p, b = B - p, c = C - p;
  const float la = length(a), lb = length(b), lc = length(c);
  const float num = dot(a, cross(b, c)), den = la * lb * lc + dot(a, b) * lc + dot(b, c) * la + dot(c, a) * lb;
  return num == 0 && den == 0 ? 0 : 2 * std::atan2(num, den);
}

// Closed? Then every edge has a partner that goes the other way.
bool hasHoles(const std::vector<uint32_t>& tris) {
  std::vector<uint64_t> e;  // both points, and the direction in the lowest bit
  e.reserve(tris.size());
  for (size_t t = 0; t < tris.size(); t += 3)
    for (size_t k = 0; k < 3; ++k) {
      const uint64_t a = tris[t + k], b = tris[t + (k + 1) % 3];
      if (a != b) e.push_back(std::min(a, b) << 33 | std::max(a, b) << 1 | uint64_t(a < b));
    }
  std::sort(e.begin(), e.end());
  for (size_t i = 0; i < e.size();) {
    int sum = 0;
    const uint64_t edge = e[i] >> 1;
    for (; i < e.size() && e[i] >> 1 == edge; ++i) sum += e[i] & 1 ? 1 : -1;
    if (sum) return true;
  }
  return false;
}

}  // namespace

// From the Euler characteristic of each part: V - E + F = 2 - 2 handles - edges around holes.
int handlesOf(const std::vector<Vec3f>& points, const std::vector<uint32_t>& tris) {
  std::vector<uint32_t> order(points.size()), at(points.size());
  for (uint32_t i = 0; i < order.size(); ++i) order[i] = i;
  auto key = [&](uint32_t i) { return std::array<float, 3>{points[i].x, points[i].y, points[i].z}; };
  std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return key(a) < key(b); });
  uint32_t n = 0;
  for (size_t i = 0; i < order.size(); ++i) {
    if (i && key(order[i]) != key(order[i - 1])) ++n;
    at[order[i]] = n;
  }
  if (!order.empty()) ++n;
  std::vector<uint32_t> root(n);
  for (uint32_t i = 0; i < n; ++i) root[i] = i;
  auto find = [&](uint32_t i) {
    while (root[i] != i) i = root[i] = root[root[i]];
    return i;
  };
  std::unordered_map<uint64_t, int> edges;
  std::vector<uint8_t> used(n, 0);
  long faces = 0;
  for (size_t t = 0; t + 2 < tris.size(); t += 3) {
    const uint32_t c[3] = {at[tris[t]], at[tris[t + 1]], at[tris[t + 2]]};
    if (c[0] == c[1] || c[1] == c[2] || c[0] == c[2]) continue;
    ++faces;
    for (int k = 0; k < 3; ++k) {
      const uint32_t a = c[k], b = c[(k + 1) % 3];
      used[a] = 1, root[find(a)] = find(b), ++edges[uint64_t(std::min(a, b)) << 32 | std::max(a, b)];
    }
  }
  long V = 0, parts = 0;
  for (uint32_t i = 0; i < n; ++i)
    if (used[i]) ++V, parts += find(i) == i;
  // The edges around holes form loops; each loop is a group of points joined by such edges.
  std::vector<uint32_t> ring(n);
  for (uint32_t i = 0; i < n; ++i) ring[i] = i;
  auto top = [&](uint32_t i) {
    while (ring[i] != i) i = ring[i] = ring[ring[i]];
    return i;
  };
  std::vector<uint8_t> rim(n, 0);
  for (const auto& e : edges)
    if (e.second == 1) {
      const uint32_t a = uint32_t(e.first >> 32), b = uint32_t(e.first & 0xFFFFFFFFu);
      rim[a] = rim[b] = 1, ring[top(a)] = top(b);
    }
  long loops = 0;
  for (uint32_t i = 0; i < n; ++i) loops += rim[i] && top(i) == i;
  const long chi = V - long(edges.size()) + faces;
  return int(std::max(0L, (2 * parts - loops - chi) / 2));
}

// ---------------------------------------------------------------- tree

// Sorts the triangles into boxes inside boxes, always halving the longest side.
void MeshTree::build(const std::vector<Vec3f>& points, const std::vector<uint32_t>& tris) {
  const uint32_t n = uint32_t(tris.size() / 3);
  order.resize(n), nodes.clear(), nodes.reserve(n);
  std::vector<Vec3f> mid(n);
  for (uint32_t t = 0; t < n; ++t) order[t] = t, mid[t] = (points[tris[t * 3]] + points[tris[t * 3 + 1]] + points[tris[t * 3 + 2]]) * (1 / 3.0f);
  struct Job {
    uint32_t node, first, count;
  };
  std::vector<Job> todo{{0, 0, n}};
  nodes.emplace_back();
  while (!todo.empty()) {
    const Job j = todo.back();
    todo.pop_back();
    if (j.count <= 4) {
      nodes[j.node].first = j.first, nodes[j.node].count = j.count;
      continue;
    }
    Vec3f lo{1e30f, 1e30f, 1e30f}, hi = lo * -1;
    for (uint32_t i = j.first; i < j.first + j.count; ++i) lo = least(lo, mid[order[i]]), hi = most(hi, mid[order[i]]);
    const Vec3f e = hi - lo;
    const int a = e.x >= e.y && e.x >= e.z ? 0 : e.y >= e.z ? 1 : 2;
    const uint32_t half = j.count / 2;
    std::nth_element(order.begin() + j.first, order.begin() + j.first + half, order.begin() + j.first + j.count, [&](uint32_t x, uint32_t y) { return mid[x][a] < mid[y][a]; });
    const uint32_t k = uint32_t(nodes.size());
    nodes.emplace_back(), nodes.emplace_back();
    nodes[j.node].first = k, nodes[j.node].count = 0;
    todo.push_back({k, j.first, half});
    todo.push_back({k + 1, j.first + half, j.count - half});
  }
  refit(points, tris);
}

// New sizes for the same boxes, when the points have moved. Much faster than building them again.
void MeshTree::refit(const std::vector<Vec3f>& points, const std::vector<uint32_t>& tris) {
  corners.resize(order.size() * 3);
  for (size_t i = 0; i < order.size(); ++i)
    for (size_t k = 0; k < 3; ++k) corners[i * 3 + k] = points[tris[order[i] * 3 + k]];
  std::vector<float> area(nodes.size());
  for (size_t i = nodes.size(); i-- > 0;) {  // children come after their parent
    Node& n = nodes[i];
    n.lo = {1e30f, 1e30f, 1e30f}, n.hi = n.lo * -1, n.normal = {}, n.centre = {};
    float A = 0;
    if (n.count) {
      for (size_t t = n.first; t < n.first + n.count; ++t) {
        const Vec3f &a = corners[t * 3], &b = corners[t * 3 + 1], &c = corners[t * 3 + 2];
        for (const Vec3f* p : {&a, &b, &c}) n.lo = least(n.lo, *p), n.hi = most(n.hi, *p);
        const Vec3f N = cross(b - a, c - a) * 0.5f;
        const float s = length(N);
        n.normal = n.normal + N, n.centre = n.centre + (a + b + c) * (s / 3), A += s;
      }
    } else {
      for (const uint32_t k : {n.first, n.first + 1}) {
        const Node& c = nodes[k];
        n.lo = least(n.lo, c.lo), n.hi = most(n.hi, c.hi), n.normal = n.normal + c.normal;
        n.centre = n.centre + c.centre * area[k], A += area[k];
      }
    }
    area[i] = A;
    n.centre = A > 0 ? n.centre * (1 / A) : (n.lo + n.hi) * 0.5f;
    n.radius = length(most(n.hi - n.centre, n.centre - n.lo));
  }
}

// The nearest triangle: the nearer box first, and boxes that are farther than the best so far not at all.
void MeshTree::nearest(const Vec3f& p, Hit& best) const {
  if (nodes.empty()) return;
  struct Entry {
    uint32_t node;
    float d2;
  } stack[96];
  int top = 0;
  stack[top++] = {0, boxDistance2(p, nodes[0].lo, nodes[0].hi)};
  while (top) {
    const Entry e = stack[--top];
    if (e.d2 >= best.d2) continue;
    const Node& n = nodes[e.node];
    if (n.count) {
      for (uint32_t t = n.first; t < n.first + n.count; ++t) {
        Vec3f w;
        const Vec3f q = onTriangle(p, corners[size_t(t) * 3], corners[size_t(t) * 3 + 1], corners[size_t(t) * 3 + 2], w), r = p - q;
        const float d2 = dot(r, r);
        if (d2 < best.d2) best = {d2, int(t), q, w};
      }
      continue;
    }
    Entry a{n.first, boxDistance2(p, nodes[n.first].lo, nodes[n.first].hi)}, b{n.first + 1, boxDistance2(p, nodes[n.first + 1].lo, nodes[n.first + 1].hi)};
    if (a.d2 < b.d2) std::swap(a, b);
    if (a.d2 < best.d2) stack[top++] = a;
    if (b.d2 < best.d2) stack[top++] = b;
  }
}

// All triangles within a radius. False if there are too many.
bool MeshTree::around(const Vec3f& p, float radius, std::vector<uint32_t>& slots, size_t most) const {
  slots.clear();
  Hit h;
  nearest(p, h);
  const float limit = std::sqrt(h.d2) + 2 * radius, l2 = limit * limit;
  uint32_t stack[96];
  int top = 0;
  stack[top++] = 0;
  while (top) {
    const Node& n = nodes[stack[--top]];
    if (boxDistance2(p, n.lo, n.hi) > l2) continue;
    if (!n.count) {
      stack[top++] = n.first, stack[top++] = n.first + 1;
      continue;
    }
    for (uint32_t t = n.first; t < n.first + n.count; ++t) {
      Vec3f w;
      const Vec3f r = p - onTriangle(p, corners[size_t(t) * 3], corners[size_t(t) * 3 + 1], corners[size_t(t) * 3 + 2], w);
      if (dot(r, r) > l2) continue;
      if (slots.size() == most) return false;
      slots.push_back(t);
    }
  }
  return true;
}
void MeshTree::nearest(const Vec3f& p, Hit& best, const std::vector<uint32_t>& slots) const {
  for (const uint32_t t : slots) {
    Vec3f w;
    const Vec3f q = onTriangle(p, corners[size_t(t) * 3], corners[size_t(t) * 3 + 1], corners[size_t(t) * 3 + 2], w), r = p - q;
    const float d2 = dot(r, r);
    if (d2 < best.d2) best = {d2, int(t), q, w};
  }
}

// Fast winding numbers (Barill et al. 2018), with one dipole per box.
float MeshTree::winding(const Vec3f& p) const {
  if (nodes.empty()) return 0;
  uint32_t stack[96];
  int top = 0;
  stack[top++] = 0;
  float sum = 0;
  while (top) {
    const Node& n = nodes[stack[--top]];
    const Vec3f r = n.centre - p;
    const float d2 = dot(r, r);
    if (d2 > 5.3f * n.radius * n.radius) {
      sum += dot(n.normal, r) / (d2 * std::sqrt(d2));
    } else if (n.count) {
      for (uint32_t t = n.first; t < n.first + n.count; ++t) sum += solidAngle(p, corners[size_t(t) * 3], corners[size_t(t) * 3 + 1], corners[size_t(t) * 3 + 2]);
    } else {
      stack[top++] = n.first, stack[top++] = n.first + 1;
    }
  }
  return sum * float(1 / (4 * M_PI));
}

void Surface::look() {
  const MeshTree& all = whole ? *whole : tree;
  const size_t n = tree.order.size(), step = std::max<size_t>(1, n / 400);
  facing = 0;
  int out = 0, in = 0;
  for (size_t t = 0; t < n; t += step) {
    const Vec3f &a = tree.corners[t * 3], &b = tree.corners[t * 3 + 1], &c = tree.corners[t * 3 + 2], N = cross(b - a, c - a);
    const float l = length(N);
    if (!(l > 1e-12f)) continue;
    const Vec3f p = (a + b + c) * (1 / 3.0f), o = N * (1e-3f / l);
    const bool front = std::fabs(all.winding(p + o)) > 0.5f, back = std::fabs(all.winding(p - o)) > 0.5f;
    if (front == back) return;
    ++(back ? out : in);
  }
  if (!in || !out) facing = out ? 1 : -1;
}

// ---------------------------------------------------------------- boxes of numbers

// Between eight stored distances, with the slope.
float DenseField::sample(const Vec3f& p) const {
  Vec3f g;
  return sample(p, g);
}
float DenseField::sample(const Vec3f& p, Vec3f& g) const {
  float f[3], out2 = 0;
  int i[3];
  Vec3f off;
  for (int a = 0; a < 3; ++a) {
    const float t = (p[a] - lo[a]) / cell, top = float(n[a] - 1);
    const float c = std::clamp(t, 0.0f, top);
    off[a] = (t - c) * cell, out2 += off[a] * off[a];
    i[a] = std::min(int(c), n[a] - 2), f[a] = c - float(i[a]);
  }
  const size_t sy = size_t(n[2]), sx = size_t(n[1]) * sy, at0 = size_t(i[0]) * sx + size_t(i[1]) * sy + size_t(i[2]);
  const float* q = &v[at0];
  const float c00 = q[0] + (q[1] - q[0]) * f[2], c01 = q[sy] + (q[sy + 1] - q[sy]) * f[2];
  const float c10 = q[sx] + (q[sx + 1] - q[sx]) * f[2], c11 = q[sx + sy] + (q[sx + sy + 1] - q[sx + sy]) * f[2];
  const float c0 = c00 + (c01 - c00) * f[1], c1 = c10 + (c11 - c10) * f[1];
  g.x = (c1 - c0) / cell;
  g.y = ((c01 - c00) * (1 - f[0]) + (c11 - c10) * f[0]) / cell;
  g.z = (((q[1] - q[0]) * (1 - f[1]) + (q[sy + 1] - q[sy]) * f[1]) * (1 - f[0]) + ((q[sx + 1] - q[sx]) * (1 - f[1]) + (q[sx + sy + 1] - q[sx + sy]) * f[1]) * f[0]) / cell;
  float d = c0 + (c1 - c0) * f[0];
  if (out2 > 0) {
    const float l = std::sqrt(out2);
    d += l, g = off * (1 / l);
  }
  return d;
}

// Distance to the mesh in this frame, and where that place was in the reference frame.
bool MeshFrame::sample(const Vec3f& p, float& distance, Vec3f& rest) const {
  int c[3] = {}, k[3] = {};
  float f[3] = {};
  bool in = true;
  for (int a = 0; a < 3; ++a) {
    const float t = (p[a] - far_.lo[a]) / cell_;
    if (!(t >= 0 && t < float((far_.n[a] - 1) * 8))) {
      in = false;
      break;
    }
    const int i = int(t);
    c[a] = i >> 3, k[a] = i & 7, f[a] = t - float(i);
  }
  const int32_t brick = in ? index_[(size_t(c[0]) * size_t(far_.n[1] - 1) + size_t(c[1])) * size_t(far_.n[2] - 1) + size_t(c[2])] : -1;
  if (brick < 0) {
    distance = far_.sample(p), rest = p;
    return false;
  }
  const size_t W = size_t(width_), sz = W, sy = 9 * sz, sx = 9 * sy;
  const float* q = &values_[size_t(brick) * 729 * W + size_t(k[0]) * sx + size_t(k[1]) * sy + size_t(k[2]) * sz];
  auto mix = [&](size_t o) {
    const float* r = q + o;
    const float a = r[0] + (r[sz] - r[0]) * f[2], b = r[sy] + (r[sy + sz] - r[sy]) * f[2];
    const float e = r[sx] + (r[sx + sz] - r[sx]) * f[2], g = r[sx + sy] + (r[sx + sy + sz] - r[sx + sy]) * f[2];
    const float h = a + (b - a) * f[1], i = e + (g - e) * f[1];
    return h + (i - h) * f[0];
  };
  distance = mix(0);
  if (W == 1) {
    rest = p;
    return true;
  }
  // Halfway between two parts of the surface the place jumps from one to the other: don't mix them.
  Vec3f lo{1e30f, 1e30f, 1e30f}, hi = lo * -1;
  for (const size_t o : {size_t(0), sz, sy, sy + sz, sx, sx + sz, sx + sy, sx + sy + sz}) {
    const Vec3f v{q[o + 1], q[o + 2], q[o + 3]};
    lo = least(lo, v), hi = most(hi, v);
  }
  if (const Vec3f e = hi - lo; std::max({e.x, e.y, e.z}) > 6 * cell_) {
    const float* r = q + (f[0] > 0.5f ? sx : 0) + (f[1] > 0.5f ? sy : 0) + (f[2] > 0.5f ? sz : 0);
    rest = {r[1], r[2], r[3]};
  } else {
    rest = {mix(1), mix(2), mix(3)};
  }
  return true;
}

// ---------------------------------------------------------------- the mesh

void MeshShape::setPool(ThreadPool* pool) { g_pool = pool; }
ThreadPool* MeshShape::pool() { return g_pool; }

std::shared_ptr<const MeshShape> MeshShape::get(const MeshSettings& s) {
  static std::mutex m;
  static std::vector<std::pair<MeshSettings, std::shared_ptr<const MeshShape>>> kept;
  std::lock_guard<std::mutex> l(m);
  for (const auto& k : kept)
    if (k.first == s) return k.second;
  std::shared_ptr<const MeshShape> shape(new MeshShape(s));
  kept.emplace_back(s, shape);
  if (kept.size() > 2) kept.erase(kept.begin());
  return shape;
}

// Loads the mesh, moves it to its usual size and place, and finds out whether it is closed.
MeshShape::MeshShape(const MeshSettings& s) : s_(s) {
  source = MeshSource::open(s.source.empty() ? s.path : s.source);
  Mesh m = source->at(s.rest);
  const bool yUp = s.up == 1 || (s.up == 0 && source->yUp);
  Vec3f lo{1e30f, 1e30f, 1e30f}, hi = lo * -1;
  for (auto& p : m.points) {
    if (yUp) p = {p.x, -p.z, p.y};
    lo = least(lo, p), hi = most(hi, p);
  }
  const Vec3f e = hi - lo;
  const float size = std::max({e.x, e.y, e.z});
  if (!(size > 0) || !std::isfinite(size)) throw std::runtime_error(qv::fileName(s.path) + ": the mesh has no size in its first frame. Choose another frame for the pattern");
  centre = (lo + hi) * 0.5f, scale = 2 / size;

  // Points at the same place become one. Files repeat them where colours or normals change.
  if (source->matched) {
    struct Key {
      int32_t x, y, z;
      bool operator==(const Key&) const = default;
    };
    struct Hash {
      size_t operator()(const Key& k) const { return (uint32_t(k.x) * 0x9E3779B97F4A7C15ull) ^ (uint32_t(k.y) * 0xC2B2AE3D27D4EB4Full) ^ (uint32_t(k.z) * 0x165667B19E3779F9ull); }
    };
    std::unordered_map<Key, uint32_t, Hash> at;
    at.reserve(m.points.size());
    join_.resize(m.points.size());
    for (size_t i = 0; i < m.points.size(); ++i) {
      const Vec3f p = (m.points[i] - centre) * scale * 4e6f;
      join_[i] = at.emplace(Key{int32_t(std::lround(p.x)), int32_t(std::lround(p.y)), int32_t(std::lround(p.z))}, uint32_t(at.size())).first->second;
    }
    joined_ = at.size();
  }
  m = posed(s.rest);
  if (source->guided) {
    Mesh g = source->guide(s.rest);
    place(g.points);
    guide_ = std::move(g.points), guideTris_ = std::move(g.corners);
  }
  points_ = m.points, tris_ = m.corners;
  if (m.uv.size() == tris_.size() * 2 && std::all_of(m.uv.begin(), m.uv.end(), [](float v) { return std::fabs(v) < 1e6f; })) uv_ = m.uv;
  triangles = tris_.size() / 3;
  if (tris_.empty()) throw std::runtime_error(qv::fileName(s.path) + ": all of its faces are flat");

  open = hasHoles(tris_);
  handles = handlesOf(points_, tris_);
  surface_.tree.build(points_, tris_);
  surface_.open = open;

  sheet = s.fill == 2;
  if (s.fill == 0 && open) {
    // Does it enclose anything? A plane or a piece of cloth doesn't.
    size_t in = 0, tried = 0;
    for (int x = 0; x < 24; ++x)
      for (int y = 0; y < 24; ++y)
        for (int z = 0; z < 24; ++z, ++tried) {
          const Vec3f p{(x + 0.5f) / 12 - 1, (y + 0.5f) / 12 - 1, (z + 0.5f) / 12 - 1};
          in += std::fabs(surface_.tree.winding(p)) > 0.5f;
        }
    const Vec3f d = e * scale;
    const double share = double(in) / double(tried) * 8 / std::max(1e-9, double(std::max(d.x, 0.02f) * std::max(d.y, 0.02f) * std::max(d.z, 0.02f)));
    sheet = share < 0.02;
  }
  half_ = sheet ? float(std::clamp(s.thickness, 0.001, 0.5)) : 0;
  if (!sheet) dropHidden(surface_, points_, tris_);

  if (!sheet) surface_.look();
  distance.cell = 2.0f / 56;
  const float pad = 0.25f;
  Vec3f a{1e30f, 1e30f, 1e30f}, b = a * -1;
  for (const auto& p : points_) a = least(a, p), b = most(b, p);
  for (int k = 0; k < 3; ++k) {
    distance.lo[k] = a[k] - pad;
    distance.n[k] = int(std::ceil((b[k] - a[k] + 2 * pad) / distance.cell)) + 1;
  }
  fill(surface_, distance, {});
  measure();
}

void MeshShape::place(std::vector<Vec3f>& points) const {
  const bool yUp = s_.up == 1 || (s_.up == 0 && source->yUp);
  for (auto& p : points) {
    if (yUp) p = {p.x, -p.z, p.y};
    p = (p - centre) * scale;
  }
}

// The mesh as it is at a time, between two stored frames if need be.
Mesh MeshShape::posed(double at) const {
  Mesh m = source->at(at);
  place(m.points);
  if (source->matched) {
    std::vector<Vec3f> pts(joined_);
    for (size_t i = 0; i < join_.size(); ++i) pts[join_[i]] = m.points[i];
    m.points = std::move(pts);
    for (auto& c : m.corners) c = join_[c];
  }
  // Triangles without area say nothing. In an animation they stay, because the list must stay the same.
  if (!source->matched || source->frames == 1) {
    std::vector<uint32_t> keep;
    std::vector<float> uv;
    const bool mapped = m.uv.size() == m.corners.size() * 2;
    keep.reserve(m.corners.size());
    for (size_t t = 0; t + 2 < m.corners.size(); t += 3)
      if (m.corners[t] != m.corners[t + 1] && m.corners[t + 1] != m.corners[t + 2] && m.corners[t] != m.corners[t + 2]) {
        keep.insert(keep.end(), {m.corners[t], m.corners[t + 1], m.corners[t + 2]});
        if (mapped) uv.insert(uv.end(), m.uv.begin() + long(t * 2), m.uv.begin() + long(t * 2 + 6));
      }
    m.corners = std::move(keep), m.uv = std::move(uv);
  }
  return m;
}

// Where parts of a model overlap, the walls inside them aren't its surface. Leaves them out, and
// cuts triangles that are only partly inside.
void MeshShape::dropHidden(Surface& s, const std::vector<Vec3f>& points, const std::vector<uint32_t>& tris) const {
  const size_t n = tris.size() / 3;
  const MeshTree& tree = s.tree;
  auto hiddenAt = [&](const Vec3f& a, const Vec3f& b, const Vec3f& c, float u, float v) {
    const Vec3f N = cross(b - a, c - a);
    const float l = length(N);
    if (!(l > 0)) return true;
    const Vec3f p = a * (1 - u - v) + b * u + c * v, o = N * (2e-3f / l);
    return std::fabs(tree.winding(p + o)) > 0.5f && std::fabs(tree.winding(p - o)) > 0.5f;
  };
  std::vector<uint8_t> hidden(n, 0);
  spread(n, 256, [&](size_t from, size_t to) {
    for (size_t t = from; t < to; ++t) hidden[t] = hiddenAt(points[tris[t * 3]], points[tris[t * 3 + 1]], points[tris[t * 3 + 2]], 1 / 3.0f, 1 / 3.0f);
  });
  const size_t count = size_t(std::count(hidden.begin(), hidden.end(), 1));
  if (count < 1 + n / 2000 || count == n) return;
  struct Piece {
    uint32_t t;
    Vec3f w[3];
  };
  std::vector<Piece> all;
  std::mutex m;
  spread(n, 64, [&](size_t from, size_t to) {
    std::vector<Piece> mine;
    for (size_t t = from; t < to; ++t) {
      const Vec3f A = points[tris[t * 3]], B = points[tris[t * 3 + 1]], C = points[tris[t * 3 + 2]];
      auto pos = [&](const Vec3f& w) { return A * w.x + B * w.y + C * w.z; };
      auto cut = [&](auto& self, const Vec3f& wa, const Vec3f& wb, const Vec3f& wc, int depth) -> void {
        const Vec3f a = pos(wa), b = pos(wb), c = pos(wc);
        static const float at[7][2] = {{1 / 3.0f, 1 / 3.0f}, {0.05f, 0.05f}, {0.9f, 0.05f}, {0.05f, 0.9f}, {0.475f, 0.05f}, {0.05f, 0.475f}, {0.475f, 0.475f}};
        int in = 0;
        for (const auto& w : at) in += hiddenAt(a, b, c, w[0], w[1]);
        if (in == 7) return;
        if (in == 0 || depth == 6 || std::max({length(b - a), length(c - b), length(a - c)}) < 0.012f) return mine.push_back({uint32_t(t), {wa, wb, wc}});
        const Vec3f ab = (wa + wb) * 0.5f, bc = (wb + wc) * 0.5f, ca = (wc + wa) * 0.5f;
        self(self, wa, ab, ca, depth + 1), self(self, ab, wb, bc, depth + 1), self(self, ca, bc, wc, depth + 1), self(self, ab, bc, ca, depth + 1);
      };
      cut(cut, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 0);
    }
    std::lock_guard<std::mutex> l(m);
    all.insert(all.end(), mine.begin(), mine.end());
  });
  if (all.empty()) return;
  // The same order every time, whichever thread was faster.
  std::stable_sort(all.begin(), all.end(), [](const Piece& a, const Piece& b) { return a.t < b.t; });
  std::vector<Vec3f> P;
  std::vector<uint32_t> T;
  Surface out;
  // The walls that were left out still tell inside from outside, so the whole mesh is asked about that.
  out.open = s.open;
  for (const Piece& p : all) {
    out.from.push_back(p.t);
    for (const Vec3f& w : p.w) {
      out.bary.push_back(w);
      T.push_back(uint32_t(P.size()));
      P.push_back(points[tris[size_t(p.t) * 3]] * w.x + points[tris[size_t(p.t) * 3 + 1]] * w.y + points[tris[size_t(p.t) * 3 + 2]] * w.z);
    }
  }
  out.tree.build(P, T);
  out.whole = std::make_shared<MeshTree>(std::move(s.tree));
  s = std::move(out);
}

namespace {

// Walks along a line of points, using what is known about the last one.
struct Walker {
  const Surface& s;
  float half, step;
  MeshTree::Hit hit;
  const std::vector<uint32_t>* few = nullptr;  // only these triangles matter here
  bool inside = false, sure = false;
  Walker(const Surface& surface, float sheet, float cell) : s(surface), half(sheet), step(cell) {}
  float ask(const Vec3f& p) {
    const MeshTree& t = s.tree;
    MeshTree::Hit h;
    if (hit.slot >= 0) {
      const size_t c = size_t(hit.slot) * 3;
      h.slot = hit.slot, h.at = onTriangle(p, t.corners[c], t.corners[c + 1], t.corners[c + 2], h.bary);
      h.d2 = dot(p - h.at, p - h.at) * 1.000001f;
    }
    if (few) t.nearest(p, h, *few);
    else t.nearest(p, h);
    const float d = std::sqrt(h.d2);
    const bool keep = sure && !s.open && std::sqrt(hit.d2) > step * 1.01f;
    hit = h;
    if (half > 0) return d - half;
    if (!keep && s.facing && !s.open && d > 1e-6f && std::min({h.bary.x, h.bary.y, h.bary.z}) > 1e-3f) {
      // Straight above or below a triangle: its front tells the side.
      const size_t c = size_t(h.slot) * 3;
      const float side = dot(p - h.at, cross(t.corners[c + 1] - t.corners[c], t.corners[c + 2] - t.corners[c]));
      inside = side * float(s.facing) < 0, sure = true;
    } else if (!keep) inside = std::fabs((s.whole ? *s.whole : t).winding(p)) > 0.5f, sure = true;
    return inside ? -d : d;
  }
  void restart() { sure = false; }
};

// Over a hole the sign changes without a surface. Puts one there.
bool closeHoles(DenseField& f) {
  bool any = false;
  const int X = f.n[0], Y = f.n[1], Z = f.n[2];
  auto id = [&](int x, int y, int z) { return (size_t(x) * size_t(Y) + size_t(y)) * size_t(Z) + size_t(z); };
  std::vector<uint8_t> seed(f.v.size(), 0);
  for (int x = 0; x < X; ++x)
    for (int y = 0; y < Y; ++y)
      for (int z = 0; z < Z; ++z) {
        const size_t i = id(x, y, z);
        for (const size_t j : {x + 1 < X ? id(x + 1, y, z) : i, y + 1 < Y ? id(x, y + 1, z) : i, z + 1 < Z ? id(x, y, z + 1) : i})
          if ((f.v[i] < 0) != (f.v[j] < 0) && std::fabs(f.v[i]) + std::fabs(f.v[j]) > 1.6f * f.cell) seed[i] = seed[j] = 1, any = true;
      }
  if (!any) return false;
  for (size_t i = 0; i < seed.size(); ++i)
    if (seed[i]) f.v[i] = std::copysign(std::min(std::fabs(f.v[i]), 0.5f * f.cell), f.v[i]);
  for (int pass = 0; pass < 4; ++pass) {
    const bool back = pass & 1;
    for (int a = 0; a < X; ++a)
      for (int b = 0; b < Y; ++b)
        for (int c = 0; c < Z; ++c) {
          const int x = back ? X - 1 - a : a, y = back ? Y - 1 - b : b, z = back ? Z - 1 - c : c, s = back ? 1 : -1;
          float& v = f.v[id(x, y, z)];
          float d = std::fabs(v);
          for (int k = 1; k < 8; ++k) {
            const int i = x + (k & 1 ? s : 0), j = y + (k & 2 ? s : 0), l = z + (k & 4 ? s : 0);
            if (i < 0 || j < 0 || l < 0 || i >= X || j >= Y || l >= Z) continue;
            const float w = f.v[id(i, j, l)];
            if ((w < 0) == (v < 0)) d = std::min(d, std::fabs(w) + f.cell * (k == 7 ? 1.732f : k == 3 || k == 5 || k == 6 ? 1.414f : 1.0f));
          }
          v = std::copysign(d, v);
        }
  }
  return true;
}

struct Turn {
  float x = 0, y = 0, z = 0, w = 1, size = 1;  // from this pose to the starting pose
};
Vec3f turned(const Turn& q, const Vec3f& v) {
  const Vec3f u{q.x, q.y, q.z}, t = cross(u, v) * 2;
  return (v + t * q.w + cross(u, t)) * q.size;
}

// The turn that fits best (Horn 1987): the largest eigenvector of a 4x4 matrix, found by repetition.
Turn fit(const double C[3][3]) {
  const double xx = C[0][0], xy = C[0][1], xz = C[0][2], yx = C[1][0], yy = C[1][1], yz = C[1][2], zx = C[2][0], zy = C[2][1], zz = C[2][2];
  double N[4][4] = {{xx + yy + zz, yz - zy, zx - xz, xy - yx}, {yz - zy, xx - yy - zz, xy + yx, zx + xz}, {zx - xz, xy + yx, yy - xx - zz, yz + zy}, {xy - yx, zx + xz, yz + zy, zz - xx - yy}};
  double top = 0;
  for (const auto& r : N) top = std::max(top, std::fabs(r[0]) + std::fabs(r[1]) + std::fabs(r[2]) + std::fabs(r[3]));
  if (!(top > 0)) return {};
  for (int i = 0; i < 4; ++i) N[i][i] += top;
  for (int k = 0; k < 6; ++k) {  // squaring: 2^6 steps of the power method
    double S[4][4], m = 0;
    for (int i = 0; i < 4; ++i)
      for (int j = 0; j < 4; ++j) {
        S[i][j] = 0;
        for (int l = 0; l < 4; ++l) S[i][j] += N[i][l] * N[l][j];
        m = std::max(m, std::fabs(S[i][j]));
      }
    for (int i = 0; i < 4; ++i)
      for (int j = 0; j < 4; ++j) N[i][j] = S[i][j] / m;
  }
  int best = 0;
  for (int i = 1; i < 4; ++i)
    if (N[i][i] > N[best][best]) best = i;
  double q[4], l = 0;
  for (int i = 0; i < 4; ++i) q[i] = N[i][best], l += q[i] * q[i];
  l = std::sqrt(l);
  if (!(l > 0)) return {};
  return {float(q[1] / l), float(q[2] / l), float(q[3] / l), float(q[0] / l), 1};
}

// How the surface around every point turned and grew since the starting pose.
std::vector<Turn> turns(const std::vector<Vec3f>& now, const std::vector<Vec3f>& rest, const std::vector<uint32_t>& tris) {
  struct Sum {
    double C[3][3] = {}, a = 0, b = 0;
  };
  std::vector<Sum> s(now.size());
  for (size_t t = 0; t < tris.size(); t += 3) {
    const uint32_t i[3] = {tris[t], tris[t + 1], tris[t + 2]};
    const Vec3f e[2][2] = {{now[i[1]] - now[i[0]], rest[i[1]] - rest[i[0]]}, {now[i[2]] - now[i[0]], rest[i[2]] - rest[i[0]]}};
    Vec3f n = cross(e[0][0], e[1][0]), r = cross(e[0][1], e[1][1]);
    const float ln = length(n), lr = length(r);
    if (!(ln > 0) || !(lr > 0)) continue;
    // The normal, as long as the edges are, says which way is out.
    n = n * (1 / std::sqrt(ln)), r = r * (1 / std::sqrt(lr));
    const Vec3f third[2] = {now[i[2]] - now[i[1]], rest[i[2]] - rest[i[1]]};
    for (const uint32_t p : i) {
      Sum& o = s[p];
      for (const auto& pair : {std::pair{e[0][0], e[0][1]}, std::pair{e[1][0], e[1][1]}, std::pair{third[0], third[1]}, std::pair{n, r}})
        for (int a = 0; a < 3; ++a)
          for (int b = 0; b < 3; ++b) o.C[a][b] += double(pair.first[a]) * double(pair.second[b]);
      o.a += double(ln), o.b += double(lr);
    }
  }
  std::vector<Turn> out(now.size());
  spread(now.size(), 512, [&](size_t from, size_t to) {
    for (size_t i = from; i < to; ++i) {
      out[i] = fit(s[i].C);
      if (s[i].a > 0) out[i].size = float(std::clamp(std::sqrt(s[i].b / s[i].a), 0.02, 50.0));
    }
  });
  return out;
}

}  // namespace

// Stores the distance in a coarse grid that covers the whole mesh.
bool MeshShape::fill(Surface& s, DenseField& f, const std::function<float(const MeshTree::Hit&)>& scale) const {
  const size_t X = size_t(f.n[0]), Y = size_t(f.n[1]), Z = size_t(f.n[2]);
  f.v.resize(X * Y * Z);
  spread(X, 1, [&](size_t from, size_t to) {
    Walker w(s, half_, f.cell);
    for (size_t x = from; x < to; ++x)
      for (size_t y = 0; y < Y; ++y) {
        w.restart();
        for (size_t z = 0; z < Z; ++z) {
          const Vec3f p{f.lo.x + float(x) * f.cell, f.lo.y + float(y) * f.cell, f.lo.z + float(z) * f.cell};
          const float d = w.ask(p);
          f.v[(x * Y + y) * Z + z] = scale ? d * scale(w.hit) : d;
        }
      }
  });
  return s.open && !sheet && closeHoles(f);
}

// Where to look at the shape from, how it looks from there, and how thick its parts are.
void MeshShape::measure() {
  const DenseField& D = distance;
  float best = 1e30f;
  for (int x = 0; x < D.n[0]; ++x)
    for (int y = 0; y < D.n[1]; ++y)
      for (int z = 0; z < D.n[2]; ++z) {
        const Vec3f p{D.lo.x + float(x) * D.cell, D.lo.y + float(y) * D.cell, D.lo.z + float(z) * D.cell};
        const float v = D.at(x, y, z) + 0.12f * length(p);  // of two equally deep places, the more central one
        if (v < best) best = v, heart = p;
      }
  outer = 0;
  for (const auto& p : points_) outer = std::max(outer, length(p - heart));
  outer = std::max(outer, 0.05f);
  constexpr int N = 4096;
  std::vector<float> logs(N);
  spread(N, 64, [&](size_t from, size_t to) {
    for (size_t i = from; i < to; ++i) {
      const float z = 1 - (2 * float(i) + 1) / N, r = std::sqrt(1 - z * z), a = float(i) * 2.39996323f;
      const Vec3f u{r * std::cos(a), r * std::sin(a), z};
      float t = outer;
      for (; t > 0.02f * outer; t -= D.cell * 0.5f)
        if (D.sample(heart + u * t) < 0) break;
      logs[i] = std::log(std::max(t / outer, 0.02f));
    }
  });
  double sum = 0;
  for (const float v : logs) sum += v;
  logMean = float(sum / N);
  std::sort(logs.begin(), logs.end());
  logSpread = 0.5f * (logs[size_t(N * 0.95)] - logs[size_t(N * 0.05)]);

  room.cell = D.cell * 2, room.lo = D.lo;
  for (int a = 0; a < 3; ++a) room.n[a] = (D.n[a] + 1) / 2 + 1;
  room.v.resize(size_t(room.n[0]) * size_t(room.n[1]) * size_t(room.n[2]));
  const size_t Y = size_t(room.n[1]), Z = size_t(room.n[2]);
  spread(size_t(room.n[0]), 1, [&](size_t from, size_t to) {
    for (size_t x = from; x < to; ++x)
      for (size_t y = 0; y < Y; ++y)
        for (size_t z = 0; z < Z; ++z) {
          Vec3f p{room.lo.x + float(x) * room.cell, room.lo.y + float(y) * room.cell, room.lo.z + float(z) * room.cell}, g;
          float d = D.sample(p, g);
          float l = length(g);
          if (l > 0) p = p - g * (d / l);  // to the surface, then straight in for as long as it gets deeper
          float deepest = 0;
          for (int k = 0; k < 64; ++k) {
            d = D.sample(p, g), l = length(g);
            if (-d < deepest && k > 1) break;
            deepest = std::max(deepest, -d);
            if (!(l > 0.2f)) break;
            p = p - g * (D.cell / l);
          }
          room.v[(x * Y + y) * Z + z] = std::max(deepest, sheet ? half_ : D.cell * 0.5f);
        }
  });
  for (int pass = 0; pass < 2; ++pass) {  // no sudden changes
    const std::vector<float> old = room.v;
    for (int x = 1; x + 1 < room.n[0]; ++x)
      for (int y = 1; y + 1 < room.n[1]; ++y)
        for (int z = 1; z + 1 < room.n[2]; ++z) {
          const size_t i = (size_t(x) * Y + size_t(y)) * Z + size_t(z);
          room.v[i] = 0.4f * old[i] + 0.1f * (old[i - 1] + old[i + 1] + old[i - Z] + old[i + Z] + old[i - Y * Z] + old[i + Y * Z]);
        }
  }
}

void MeshShape::bounds(double at, Vec3f& lo, Vec3f& hi) const {
  Mesh m = source->at(at);
  place(m.points);
  lo = {1e30f, 1e30f, 1e30f}, hi = lo * -1;
  for (const Vec3f& p : m.points) lo = least(lo, p), hi = most(hi, p);
  const Vec3f h{half_, half_, half_};
  lo = lo - h, hi = hi + h;
}

// Everything about one frame: a coarse grid for all of space, and fine blocks near the surface.
std::shared_ptr<const MeshFrame> MeshShape::frame(double at, float cell, float reach) const {
  if (source->frames == 1) at = s_.rest;
  at = std::clamp(at, 0.0, double(source->frames - 1));
  std::lock_guard<std::mutex> l(m_);
  for (const auto& k : kept_)
    if (k.at == at && k.cell == cell && k.reach >= reach) return k.frame;

  auto out = std::make_shared<MeshFrame>();
  MeshFrame& F = *out;
  const bool still = source->frames == 1 || at == s_.rest;
  Mesh m;
  Surface moved;
  if (still) moved = surface_;
  std::vector<Turn> turn;
  Surface guide;  // follows the movement when the mesh itself can't
  Vec3f shift;
  if (!still) {
    m = posed(at);
    if (source->matched) {
      moved.tree = surface_.whole ? *surface_.whole : surface_.tree;
      moved.tree.refit(m.points, m.corners);
      moved.open = open;
      turn = turns(m.points, points_, tris_);
    } else {
      // Other points in every frame: the pattern at least follows the middle of the mesh.
      moved.tree.build(m.points, m.corners);
      moved.open = hasHoles(m.corners);
      if (source->guided) {
        std::vector<Vec3f> g = source->guide(at).points;
        place(g);
        guide.tree.build(g, guideTris_);
        turn = turns(g, guide_, guideTris_);
      }
      shift = surface_.tree.nodes[0].centre - moved.tree.nodes[0].centre;
    }
    if (!sheet) dropHidden(moved, m.points, m.corners), moved.look();
  }
  Surface& S = moved;
  const std::vector<uint32_t>& tris = still ? tris_ : m.corners;
  F.reach = reach, F.width_ = still ? 1 : 4, F.cell_ = cell;
  const MeshTree::Node& root = (S.whole ? *S.whole : S.tree).nodes[0];
  F.lo = root.lo, F.hi = root.hi;
  const bool guided = !guide.tree.nodes.empty();
  const std::vector<Vec3f>& start = guided ? guide_ : points_;
  const std::vector<uint32_t>& list3 = guided ? guideTris_ : tris;
  auto turnAt = [&](const MeshTree::Hit& h, Vec3f* rest) {
    Vec3f w;
    const uint32_t t = (guided ? guide : S).place(h, w);
    const uint32_t i[3] = {list3[size_t(t) * 3], list3[size_t(t) * 3 + 1], list3[size_t(t) * 3 + 2]};
    if (rest) *rest = start[i[0]] * w.x + start[i[1]] * w.y + start[i[2]] * w.z;
    Turn q{0, 0, 0, 0, 0};
    const Turn& a = turn[i[0]];
    for (int k = 0; k < 3; ++k) {
      const Turn& b = turn[i[k]];
      const float s = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0 ? -w[k] : w[k];
      q.x += b.x * s, q.y += b.y * s, q.z += b.z * s, q.w += b.w * s, q.size += b.size * w[k];
    }
    const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (n > 0) q.x /= n, q.y /= n, q.z /= n, q.w /= n;
    return q;
  };
  float smallest = 1;
  for (const auto& t : turn) smallest = std::min(smallest, t.size);
  smallest = std::max(smallest, 0.1f);

  DenseField& C = F.far_;
  C.cell = F.cell_ * 8;
  const float pad = reach / smallest + half_ + C.cell;
  for (int a = 0; a < 3; ++a) {
    C.lo[a] = F.lo[a] - pad;
    const float cells = std::ceil((F.hi[a] - F.lo[a] + 2 * pad) / C.cell);
    if (!(cells < 4096)) throw std::runtime_error("in one frame the mesh is far too large compared with the others. Is a point of it damaged?");
    C.n[a] = std::max(2, int(cells) + 1);
  }
  if (double(C.n[0]) * C.n[1] * C.n[2] > 5e8) throw std::runtime_error("in one frame the mesh is far too large compared with the others. Is a point of it damaged?");
  auto onGuide = [&](const MeshTree::Hit& h, const Vec3f& p) {
    if (!guided) return h;
    MeshTree::Hit g;
    guide.tree.nearest(p, g);
    return g;
  };
  const std::function<float(const MeshTree::Hit&)> scaled = [&](const MeshTree::Hit& h) { return turnAt(onGuide(h, h.at), nullptr).size; };
  const bool capped = fill(S, C, turn.empty() ? std::function<float(const MeshTree::Hit&)>() : scaled);

  S.open = capped;  // without holes that let the outside in, neighbours are on the same side
  const size_t bx = size_t(C.n[0] - 1), by = size_t(C.n[1] - 1), bz = size_t(C.n[2] - 1);
  F.index_.assign(bx * by * bz, -1);
  std::vector<uint8_t> near(F.index_.size(), 0);
  spread(bx, 1, [&](size_t from, size_t to) {
    for (size_t x = from; x < to; ++x)
      for (size_t y = 0; y < by; ++y)
        for (size_t z = 0; z < bz; ++z) {
          const float limit = reach / smallest + half_ + F.cell_ * 7.5f;
          MeshTree::Hit h;
          h.d2 = limit * limit;
          const Vec3f p{C.lo.x + (float(x) + 0.5f) * C.cell, C.lo.y + (float(y) + 0.5f) * C.cell, C.lo.z + (float(z) + 0.5f) * C.cell};
          S.tree.nearest(p, h);
          bool yes = h.slot >= 0;
          if (yes && !turn.empty()) yes = std::sqrt(h.d2) - half_ - F.cell_ * 7.5f <= reach / std::max(0.1f, scaled(h));
          if (!yes && capped) yes = std::fabs(C.sample(p)) < limit;
          near[(x * by + y) * bz + z] = yes;
        }
  });
  std::vector<uint32_t> list;
  for (size_t i = 0; i < near.size(); ++i)
    if (near[i]) F.index_[i] = int32_t(list.size()), list.push_back(uint32_t(i));
  const size_t W = size_t(F.width_);
  F.values_.resize(list.size() * 729 * W);
  spread(list.size(), 8, [&](size_t from, size_t to) {
    Walker w(S, half_, F.cell_);
    std::vector<uint32_t> few;
    for (size_t b = from; b < to; ++b) {
      const size_t i = list[b], x = i / (by * bz), y = i / bz % by, z = i % bz;
      const Vec3f o{C.lo.x + float(x) * C.cell, C.lo.y + float(y) * C.cell, C.lo.z + float(z) * C.cell};
      float* v = &F.values_[b * 729 * W];
      const float h4 = 4 * F.cell_;
      w.few = S.tree.around(o + Vec3f{h4, h4, h4}, h4 * 1.7321f, few, 40) ? &few : nullptr;
      w.hit.slot = -1;
      for (int a = 0; a < 9; ++a)
        for (int c = 0; c < 9; ++c) {
          w.restart();
          for (int e = 0; e < 9; ++e, v += W) {
            const Vec3f p{o.x + float(a) * F.cell_, o.y + float(c) * F.cell_, o.z + float(e) * F.cell_};
            float d = w.ask(p);
            if (turn.empty()) {
              if (capped) d = std::copysign(std::min(std::fabs(d), std::fabs(C.sample(p)) + F.cell_), d);
              v[0] = d;
              if (W == 4) v[1] = p.x + shift.x, v[2] = p.y + shift.y, v[3] = p.z + shift.z;
              continue;
            }
            Vec3f r;
            const MeshTree::Hit h = onGuide(w.hit, p);
            const Turn q = turnAt(h, &r);
            r = r + turned(q, p - h.at);
            d *= q.size;
            if (capped) d = std::copysign(std::min(std::fabs(d), std::fabs(C.sample(p)) + F.cell_), d);
            v[0] = d, v[1] = r.x, v[2] = r.y, v[3] = r.z;
          }
        }
    }
  });
  kept_.push_back({at, cell, reach, out});
  if (kept_.size() > 3) kept_.erase(kept_.begin());
  return out;
}

}  // namespace mb
