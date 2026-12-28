// Cuts meshes made of rectangular faces into boxes, and calculates a Mandelbox in each.
#include "mandelbox.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <mutex>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace mb {
namespace {

inline Vec3f least(const Vec3f& a, const Vec3f& b) { return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)}; }
inline Vec3f most(const Vec3f& a, const Vec3f& b) { return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}; }

// The faces that are connected with each other.
std::vector<std::vector<uint32_t>> connected(const std::vector<uint32_t>& tris, size_t points) {
  std::vector<uint32_t> up(points);
  std::iota(up.begin(), up.end(), 0u);
  auto root = [&](uint32_t i) {
    while (up[i] != i) i = up[i] = up[up[i]];
    return i;
  };
  for (size_t t = 0; t + 2 < tris.size(); t += 3)
    for (size_t k = 1; k < 3; ++k) up[root(tris[t])] = root(tris[t + k]);
  std::vector<int> number(points, -1);
  std::vector<std::vector<uint32_t>> out;
  for (size_t t = 0; t + 2 < tris.size(); t += 3) {
    int& n = number[root(tris[t])];
    if (n < 0) n = int(out.size()), out.emplace_back();
    for (size_t k = 0; k < 3; ++k) out[size_t(n)].push_back(tris[t + k]);
  }
  return out;
}

// The three directions of a part's faces. False: it has other ones too.
bool directions(const std::vector<Vec3f>& P, const std::vector<uint32_t>& T, Vec3f axis[3]) {
  std::vector<std::pair<float, Vec3f>> faces;
  float all = 0;
  for (size_t t = 0; t < T.size(); t += 3) {
    const Vec3f n = cross(P[T[t + 1]] - P[T[t]], P[T[t + 2]] - P[T[t]]);
    const float a = length(n);
    if (a > 1e-12f) faces.emplace_back(a, n * (1 / a)), all += a;
  }
  if (faces.empty()) return false;
  axis[0] = std::max_element(faces.begin(), faces.end(), [](const auto& a, const auto& b) { return a.first < b.first; })->second;
  float best = 0;
  for (const auto& [a, n] : faces)
    if (std::fabs(dot(n, axis[0])) < 0.05f && a > best) best = a, axis[1] = n;
  if (best <= 0) return false;
  axis[1] = axis[1] - axis[0] * dot(axis[1], axis[0]);
  axis[1] = axis[1] * (1 / length(axis[1])), axis[2] = cross(axis[0], axis[1]);
  // Rounded corners of a model from elsewhere may be tiny, but not a face that anyone would see.
  float wrong = 0;
  for (const auto& [a, n] : faces)
    if (std::max({std::fabs(dot(n, axis[0])), std::fabs(dot(n, axis[1])), std::fabs(dot(n, axis[2]))}) < 0.9995f) wrong += a;
  return wrong <= all * 1e-4f;
}

}  // namespace

void BoxParts::count(const std::vector<Vec3f>& points, const std::vector<uint32_t>& corners, int& boxes, int& others) {
  boxes = others = 0;
  Vec3f lo{1e30f, 1e30f, 1e30f}, hi = lo * -1;
  for (const auto& p : points) lo = least(lo, p), hi = most(hi, p);
  const float size = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z});
  if (points.empty() || !(size > 0) || !std::isfinite(size)) return;
  // Files repeat points where colours or normals change.
  std::map<std::array<int32_t, 3>, uint32_t> at;
  std::vector<Vec3f> P;
  std::vector<uint32_t> T, to(points.size());
  for (size_t i = 0; i < points.size(); ++i) {
    const Vec3f p = (points[i] - lo) * (1 / size);
    const auto [it, first] = at.emplace(std::array<int32_t, 3>{int32_t(std::lround(p.x * 1e6f)), int32_t(std::lround(p.y * 1e6f)), int32_t(std::lround(p.z * 1e6f))}, uint32_t(P.size()));
    if (first) P.push_back(p);
    to[i] = it->second;
  }
  for (const uint32_t c : corners) T.push_back(to[c]);
  for (const auto& part : connected(T, P.size())) {
    Vec3f axis[3];
    ++(directions(P, part, axis) ? boxes : others);
  }
}

std::shared_ptr<const BoxParts> BoxParts::get(const std::shared_ptr<const MeshShape>& shape) {
  static std::mutex mutex;
  static std::vector<std::pair<std::shared_ptr<const MeshShape>, std::shared_ptr<const BoxParts>>> kept;
  std::lock_guard<std::mutex> lock(mutex);
  for (const auto& k : kept)
    if (k.first == shape) return k.second;
  const std::vector<Vec3f>& P = shape->points();
  auto out = std::make_shared<BoxParts>();
  double cells = 0;
  for (const std::vector<uint32_t>& T : connected(shape->corners(), P.size())) {
    Part part;
    if (!directions(P, T, part.axis)) {
      out->others++;
      continue;
    }
    part.lo = {1e30f, 1e30f, 1e30f}, part.hi = part.lo * -1;
    for (const uint32_t i : T) part.lo = least(part.lo, P[i]), part.hi = most(part.hi, P[i]);
    // Every plane with a face in it is a cut. Planes closer together than this are the same.
    const float same = 2e-4f;
    for (int a = 0; a < 3; ++a) {
      std::vector<float> v;
      for (size_t t = 0; t < T.size(); t += 3) {
        const Vec3f n = cross(P[T[t + 1]] - P[T[t]], P[T[t + 2]] - P[T[t]]);
        if (std::fabs(dot(n, part.axis[a])) > 0.9f * length(n) && length(n) > 1e-12f) v.push_back(dot(P[T[t]], part.axis[a]));
      }
      std::sort(v.begin(), v.end());
      for (const float x : v)
        if (part.cut[a].empty() || x - part.cut[a].back() > same) part.cut[a].push_back(x);
    }
    const size_t n[3] = {part.cut[0].size() - 1, part.cut[1].size() - 1, part.cut[2].size() - 1};
    if (part.cut[0].size() < 2 || part.cut[1].size() < 2 || part.cut[2].size() < 2) {
      out->others++;  // a flat face encloses nothing
      continue;
    }
    cells += double(n[0]) * double(n[1]) * double(n[2]);
    if (cells > 2e6) throw std::runtime_error("the mesh has too many different faces to fill it with Mandelboxes. Use a simpler one, or a relief");
    // Which cells are inside.
    MeshTree tree;
    tree.build(P, T);
    part.box.assign(n[0] * n[1] * n[2], -2);
    auto cell = [&](size_t x, size_t y, size_t z) -> int32_t& { return part.box[(x * n[1] + y) * n[2] + z]; };
    auto middle = [&](int a, size_t i) { return (part.cut[a][i] + part.cut[a][i + 1]) * 0.5f; };
    bool any = false;
    for (size_t x = 0; x < n[0]; ++x)
      for (size_t y = 0; y < n[1]; ++y)
        for (size_t z = 0; z < n[2]; ++z)
          if (std::fabs(tree.winding(part.axis[0] * middle(0, x) + part.axis[1] * middle(1, y) + part.axis[2] * middle(2, z))) > 0.5f) cell(x, y, z) = -1, any = true;
    if (!any) {
      out->others++;
      continue;
    }
    // Joins cells to the largest boxes that can grow from each of them.
    static const int orders[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
    for (size_t x = 0; x < n[0]; ++x)
      for (size_t y = 0; y < n[1]; ++y)
        for (size_t z = 0; z < n[2]; ++z) {
          if (cell(x, y, z) != -1) continue;
          std::array<size_t, 3> from{x, y, z}, best{x + 1, y + 1, z + 1};
          float most = 0;
          for (const auto& order : orders) {
            std::array<size_t, 3> to{x + 1, y + 1, z + 1};
            for (const int a : order) {
              while (to[size_t(a)] < n[a]) {
                std::array<size_t, 3> lo = from, hi = to;
                lo[size_t(a)] = to[size_t(a)], hi[size_t(a)] = to[size_t(a)] + 1;
                bool free = true;
                for (size_t i = lo[0]; i < hi[0] && free; ++i)
                  for (size_t j = lo[1]; j < hi[1] && free; ++j)
                    for (size_t k = lo[2]; k < hi[2] && free; ++k) free = cell(i, j, k) == -1;
                if (!free) break;
                ++to[size_t(a)];
              }
            }
            float volume = 1;
            for (size_t a = 0; a < 3; ++a) volume *= part.cut[a][to[a]] - part.cut[a][from[a]];
            if (volume > most) most = volume, best = to;
          }
          for (size_t i = from[0]; i < best[0]; ++i)
            for (size_t j = from[1]; j < best[1]; ++j)
              for (size_t k = from[2]; k < best[2]; ++k) cell(i, j, k) = int32_t(out->boxes.size());
          out->boxes.push_back({{part.cut[0][x], part.cut[1][y], part.cut[2][z]}, {part.cut[0][best[0]], part.cut[1][best[1]], part.cut[2][best[2]]}});
        }
    out->parts.push_back(std::move(part));
  }
  kept.emplace_back(shape, out);
  if (kept.size() > 4) kept.erase(kept.begin());
  return out;
}

Mandelbox::Mandelbox(const MandelboxSettings& s, std::shared_ptr<const BoxParts> parts, double voxel) : s_(s), parts_(std::move(parts)), voxel_(voxel) {
  // A corner of the Mandelbox comes back to itself. With a negative scale it is where the first fold ends.
  size_ = s_.scale > 0 ? 2 * s_.fold * (s_.scale + 1) / (s_.scale - 1) : 2 * s_.fold;
  for (const auto& b : parts_->boxes) {
    const Vec3f e = b.hi - b.lo;
    const float side = std::min({e.x, e.y, e.z}) / float(s_.number);
    Tiles t;
    for (int a = 0; a < 3; ++a) t.n[a] = s_.stretch ? int(std::lround(s_.number)) : std::clamp(int(std::lround(e[a] / side)), 1, 4096);
    tiles_.push_back(t);
  }
}

// One Mandelbox. local: from its middle; half: from there to its sides.
MandelboxPoint Mandelbox::one(const Vec3f& local, const Vec3f& half) const {
  const double k[3] = {size_ / double(half.x), size_ / double(half.y), size_ / double(half.z)}, unit = 1 / std::max({k[0], k[1], k[2]});
  const double c[3] = {local.x * k[0], local.y * k[1], local.z * k[2]}, S = s_.scale, L = s_.fold, in2 = s_.inner * s_.inner, out2 = s_.outer * s_.outer;
  const double co = std::cos(s_.turn), si = std::sin(s_.turn), room = s_.turn != 0 ? size_ * 1.42 : size_;
  double z[3] = {c[0], c[1], c[2]}, dr = 1, nearest = 1e30;
  // Every step leaves out what has moved outside. Before the first one it is the plain box.
  double d = std::max({std::fabs(z[0]), std::fabs(z[1]), std::fabs(z[2])}) - size_;
  const int most = int(std::ceil(s_.iterations));
  MandelboxPoint o;
  int i = 0;
  for (; i < most; ++i) {
    for (double& v : z) v = v > L ? 2 * L - v : v < -L ? -2 * L - v : v;
    const double r2 = z[0] * z[0] + z[1] * z[1] + z[2] * z[2];
    nearest = std::min(nearest, r2);
    const double m = r2 < in2 ? out2 / in2 : r2 < out2 ? out2 / r2 : 1;
    if (s_.turn != 0) {
      const double x = z[0] * co - z[1] * si;
      z[1] = z[0] * si + z[1] * co, z[0] = x;
    }
    for (int a = 0; a < 3; ++a) z[a] = z[a] * m * S + c[a];
    dr = dr * m * std::fabs(S) + 1;
    const double now = (std::max({std::fabs(z[0]), std::fabs(z[1]), std::fabs(z[2])}) - room) / dr;
    if (now > d) d = d + (now - d) * std::min(1.0, s_.iterations - i);
    // What follows is smaller than a voxel, or far away from the fractal.
    if (size_ / dr * unit < 0.35 * voxel_ || now * dr > 40 * size_) break;
  }
  o.work = i + 1;
  o.seen = o.distance = float(d * unit);
  o.trap = float(std::clamp(std::sqrt(nearest) / (1.2 * s_.outer), 0.0, 1.0)), o.level = float(1 - std::clamp(double(i) / std::max(1, most), 0.0, 1.0));
  return o;
}

bool Mandelbox::at(const Vec3f& p, float slack, MandelboxPoint& out) const {
  bool found = false;
  for (const auto& part : parts_->parts) {
    if (p.x < part.lo.x - slack || p.y < part.lo.y - slack || p.z < part.lo.z - slack || p.x > part.hi.x + slack || p.y > part.hi.y + slack || p.z > part.hi.z + slack) continue;
    Vec3f q = part.to(p);
    size_t at[3];
    bool beside = false;
    for (int a = 0; a < 3; ++a) {
      const auto& cut = part.cut[a];
      if (q[a] < cut.front() - slack || q[a] > cut.back() + slack) beside = true;
      q[a] = std::clamp(q[a], cut.front(), cut.back());
      at[a] = std::clamp<size_t>(size_t(std::upper_bound(cut.begin(), cut.end(), q[a]) - cut.begin()), 1, cut.size() - 1) - 1;
    }
    if (beside) continue;
    const size_t ny = part.cut[1].size() - 1, nz = part.cut[2].size() - 1;
    auto cell = [&](const size_t i[3]) { return part.box[(i[0] * ny + i[1]) * nz + i[2]]; };
    int32_t box = cell(at);
    // Just outside: the neighbour behind the nearest side.
    for (int a = 0; a < 3 && box < 0; ++a)
      for (int side = 0; side < 2 && box < 0; ++side) {
        const float away = side ? part.cut[a][at[a] + 1] - q[a] : q[a] - part.cut[a][at[a]];
        size_t next[3] = {at[0], at[1], at[2]};
        if (away > slack || (side ? next[a] + 2 >= part.cut[a].size() : next[a] == 0)) continue;
        next[a] = side ? next[a] + 1 : next[a] - 1;
        if ((box = cell(next)) >= 0) q[a] = side ? part.cut[a][at[a] + 1] : part.cut[a][at[a]];
      }
    if (box < 0) continue;
    const BoxParts::Box& b = parts_->boxes[size_t(box)];
    const Tiles& t = tiles_[size_t(box)];
    Vec3f half, local;
    float border = 1e30f;
    for (int a = 0; a < 3; ++a) {
      const float side = (b.hi[a] - b.lo[a]) / float(t.n[a]);
      const int i = std::clamp(int(std::floor((q[a] - b.lo[a]) / side)), 0, t.n[a] - 1);
      half[a] = side * 0.5f, local[a] = q[a] - (b.lo[a] + (float(i) + 0.5f) * side);
      border = std::min(border, half[a] - std::fabs(local[a]));
    }
    MandelboxPoint o = one(local, half);
    const Vec3f moved = part.to(p) - q;
    o.beside = length(moved);
    // The next Mandelbox may begin right behind the border.
    const float limit = std::max(border, 0.0f) + float(0.5 * voxel_);
    o.distance = std::clamp(o.distance, -limit, limit);
    if (!found || o.seen + o.beside < out.seen + out.beside) {
      const float d = found ? std::min(out.distance, o.distance) : o.distance;
      out = o, out.distance = d;
    }
    found = true;
  }
  return found;
}

}  // namespace mb
