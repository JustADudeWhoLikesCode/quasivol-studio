// Finds the surface in a volume, smooths and simplifies it, and removes loose pieces and closed
// hollows.
#include "surface.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <memory>
#include <stdexcept>

#include "../bake/threadpool.h"
#include "../platform/half.h"

namespace mb {
namespace {

float halfAt(uint32_t bits) {
  qv::Half h;
  const uint16_t b = uint16_t(bits);
  std::memcpy(static_cast<void*>(&h), &b, 2);
  return float(h);
}

void parallel(ThreadPool& pool, size_t n, size_t step, const std::function<void(size_t, size_t)>& f) {
  std::atomic<size_t> next{0};
  pool.run([&](int) {
    for (size_t a; (a = next.fetch_add(step)) < n;) f(a, std::min(n, a + step));
  });
}

// The density in steps of `cell` voxels, one slice along x after the other. Every value is the
// average of the voxels in its box, so nothing is skipped however large the steps are.
class Slices {
 public:
  int nx, ny, nz;  // with an empty border, so that every surface is closed
  double cell, first[3];  // the middle of value 0, in voxels

  Slices(const VTGridData& g, double c, int border, ThreadPool& pool) : cell(c), g_(g), pool_(pool) {
    for (int a = 0; a < 3; ++a) {
      size_[a] = std::max(1, g.bboxMax[a] - g.bboxMin[a]);
      n_[a] = std::max(1, int(std::ceil(size_[a] / c - 1e-9)));
      // The steps lie evenly around the middle of the volume.
      from_[a] = 0.5 * (size_[a] - n_[a] * c);
      first[a] = g.bboxMin[a] - 0.5 + from_[a] + (0.5 - border) * c;
    }
    border_ = border;
    nx = n_[0] + 2 * border, ny = n_[1] + 2 * border, nz = n_[2] + 2 * border;
    slab_.resize(size_t(8) * size_t(size_[1]) * size_t(size_[2]));
    rows_.resize(size_t(size_[1]) * size_t(n_[2]));
    loaded_ = INT32_MIN;
  }
  void slice(int i, std::vector<float>& out) {
    out.assign(size_t(ny) * size_t(nz), 0.0f);
    i -= border_;
    if (i < 0 || i >= n_[0]) return;
    const double a = from_[0] + i * cell, b = a + cell;
    for (int x = std::max(0, int(std::floor(a))); x < std::min(size_[0], int(std::ceil(b - 1e-9))); ++x) {
      const double w = (std::min(b, x + 1.0) - std::max(a, double(x))) / cell;
      if (w > 1e-9) add(x, float(w), out);
    }
  }

 private:
  // Weight of voxel v for the step from a to a + cell.
  void add(int x, float weight, std::vector<float>& out) {
    const int X = x + g_.bboxMin[0];
    if ((X >> 3) != loaded_) load(X >> 3);
    const size_t Y = size_t(size_[1]), Z = size_t(size_[2]), CZ = size_t(n_[2]);
    const float* layer = &slab_[size_t(X & 7) * Y * Z];
    if (used_.empty()) return;
    parallel(pool_, Y, 32, [&](size_t p, size_t q) {
      for (size_t y = p; y < q; ++y) {
        const float* v = layer + y * Z;
        float* r = &rows_[y * CZ];
        if (cell == 1) {
          std::memcpy(r, v, Z * 4);
          continue;
        }
        for (size_t k = 0; k < CZ; ++k) {
          const double a = from_[2] + double(k) * cell, b = a + cell;
          double sum = 0;
          for (int z = std::max(0, int(a)); z < std::min(int(Z), int(std::ceil(b - 1e-9))); ++z) sum += double(v[z]) * (std::min(b, z + 1.0) - std::max(a, double(z)));
          r[k] = float(sum / cell);
        }
      }
    });
    parallel(pool_, size_t(n_[1]), 16, [&](size_t p, size_t q) {
      for (size_t j = p; j < q; ++j) {
        const double a = from_[1] + double(j) * cell, b = a + cell;
        float* o = &out[(j + size_t(border_)) * size_t(nz) + size_t(border_)];
        for (int y = std::max(0, int(std::floor(a))); y < std::min(int(Y), int(std::ceil(b - 1e-9))); ++y) {
          const float w = weight * float((std::min(b, y + 1.0) - std::max(a, double(y))) / cell);
          if (w <= 1e-9f) continue;
          const float* r = &rows_[size_t(y) * CZ];
          for (size_t k = 0; k < CZ; ++k) o[k] += r[k] * w;
        }
      }
    });
  }
  // Eight layers of voxels.
  void load(int bx) {
    loaded_ = bx, used_.clear();
    const int by0 = g_.bboxMin[1] >> 3, by1 = (g_.bboxMax[1] - 1) >> 3;
    std::vector<uint8_t> any(size_t(by1 - by0 + 1), 0);
    parallel(pool_, any.size(), 2, [&](size_t p, size_t q) {
      for (size_t r = p; r < q; ++r) any[r] = loadRow(bx, by0 + int(r));
    });
    if (std::any_of(any.begin(), any.end(), [](uint8_t a) { return a; })) used_.push_back(1);
  }
  bool loadRow(int bx, int by) {
    const size_t Y = size_t(size_[1]), Z = size_t(size_[2]);
    const int y0 = std::max(by * 8, g_.bboxMin[1]), y1 = std::min(by * 8 + 8, g_.bboxMax[1]);
    const uint32_t *top = static_cast<const uint32_t*>(g_.top), *nodes = static_cast<const uint32_t*>(g_.nodes), *leaves = static_cast<const uint32_t*>(g_.leaves);
    bool any = false;
    for (int bz = g_.bboxMin[2] >> 3; bz <= (g_.bboxMax[2] - 1) >> 3; ++bz) {
      const int z0 = std::max(bz * 8, g_.bboxMin[2]), z1 = std::min(bz * 8 + 8, g_.bboxMax[2]);
      const int t[3] = {(bx >> 4) - g_.topMin[0], (by >> 4) - g_.topMin[1], (bz >> 4) - g_.topMin[2]};
      uint32_t e[2] = {0, 0};
      bool outside = false;
      for (int a = 0; a < 3; ++a) outside |= t[a] < 0 || t[a] >= g_.topDim[a];
      if (!outside) {
        std::memcpy(e, top + 2 * ((size_t(t[0]) * size_t(g_.topDim[1]) + size_t(t[1])) * size_t(g_.topDim[2]) + size_t(t[2])), 8);
        if (e[0] >> 29 == 7) std::memcpy(e, nodes + 2 * ((size_t(e[0] & 0x1fffffffu) << 12) + size_t((bx & 15) << 8 | (by & 15) << 4 | (bz & 15))), 8);
      }
      const uint32_t code = e[0] >> 29;
      const float lo = halfAt(e[1] & 0xffff), hi = halfAt(e[1] >> 16), scale = g_.valueScale;
      const uint32_t bits = code <= 1 ? 1 : 2u << (code - 1), most = (1u << std::min(bits, 16u)) - 1;
      const uint32_t* data = leaves + (size_t(e[0] & 0x1fffffffu) << 4);
      any |= code != 0 || lo != 0;
      for (int x = 0; x < 8; ++x)
        for (int y = y0; y < y1; ++y) {
          float* o = &slab_[(size_t(x) * Y + size_t(y - g_.bboxMin[1])) * Z + size_t(z0 - g_.bboxMin[2])];
          if (code == 0) {
            std::fill(o, o + (z1 - z0), outside ? g_.background : lo * scale);
            continue;
          }
          for (int z = z0; z < z1; ++z) {
            const uint32_t at = uint32_t(x << 6 | (y & 7) << 3 | (z & 7)) * bits, w = data[at >> 5] >> (at & 31);
            o[z - z0] = scale * (code == 4 ? halfAt(w & 0xffff) : lo + (hi - lo) * (float(w & most) / float(most)));
          }
        }
    }
    return any;
  }

  const VTGridData& g_;
  ThreadPool& pool_;
  int size_[3], n_[3], border_ = 1, loaded_;
  double from_[3];
  std::vector<float> slab_, rows_;
  std::vector<int> used_;
};

// The same with every value blurred into its neighbours.
class Blurred {
 public:
  Blurred(Slices& s, double amount, ThreadPool& pool) : s_(s), pool_(pool) {
    r_ = amount > 0.05 ? std::max(1, int(std::ceil(amount * 2.5))) : 0;
    float sum = 0;
    for (int i = -r_; i <= r_; ++i) weight_.push_back(r_ ? float(std::exp(-0.5 * i * i / (amount * amount))) : 1.0f), sum += weight_.back();
    for (float& w : weight_) w /= sum;
  }
  static int border(double amount) { return 1 + (amount > 0.05 ? std::max(1, int(std::ceil(amount * 2.5))) : 0); }
  void slice(int i, std::vector<float>& out) {  // in order
    if (!r_) return s_.slice(i, out);
    while (next_ <= i + r_) {
      window_.emplace_back();
      if (next_ < s_.nx) s_.slice(next_, window_.back()), flat(window_.back());
      else window_.back().assign(size_t(s_.ny) * size_t(s_.nz), 0.0f);
      if (int(window_.size()) > 2 * r_ + 1) window_.pop_front();
      ++next_;
    }
    out.assign(size_t(s_.ny) * size_t(s_.nz), 0.0f);
    parallel(pool_, size_t(s_.ny), 16, [&](size_t a, size_t b) {
      for (size_t n = 0; n < window_.size(); ++n) {
        const float w = weight_[weight_.size() - window_.size() + n], *v = window_[n].data();
        for (size_t k = a * size_t(s_.nz); k < b * size_t(s_.nz); ++k) out[k] += w * v[k];
      }
    });
  }

 private:
  void flat(std::vector<float>& v) {
    const size_t J = size_t(s_.ny), K = size_t(s_.nz);
    std::vector<float> t(v.size(), 0.0f);
    parallel(pool_, J, 16, [&](size_t a, size_t b) {
      for (size_t j = a; j < b; ++j)
        for (size_t k = size_t(r_); k + size_t(r_) < K; ++k) {
          float sum = 0;
          for (int d = -r_; d <= r_; ++d) sum += weight_[size_t(d + r_)] * v[j * K + size_t(int(k) + d)];
          t[j * K + k] = sum;
        }
    });
    std::fill(v.begin(), v.end(), 0.0f);
    parallel(pool_, J, 16, [&](size_t a, size_t b) {
      for (size_t j = std::max(a, size_t(r_)); j < std::min(b, J - size_t(r_)); ++j)
        for (int d = -r_; d <= r_; ++d) {
          const float w = weight_[size_t(d + r_)], *from = &t[size_t(int(j) + d) * K];
          float* o = &v[j * K];
          for (size_t k = 0; k < K; ++k) o[k] += w * from[k];
        }
    });
  }
  Slices& s_;
  ThreadPool& pool_;
  int r_ = 0, next_ = 0;
  std::vector<float> weight_;
  std::deque<std::vector<float>> window_;
};

// TriMesh nets: one point in every step that the surface passes through, in the middle of where it
// cuts the edges, and a quad around every cut edge.
TriMesh extract(Slices& s, double blur, float level, uint64_t most, ThreadPool& pool, const SurfaceProgress& progress) {
  TriMesh out;
  Blurred slices(s, blur, pool);
  const size_t J = size_t(s.ny), K = size_t(s.nz);
  std::vector<float> A, B;
  std::vector<uint8_t> inA(J * K), inB(J * K);
  std::vector<uint32_t> before(J * K, UINT32_MAX), now(J * K, UINT32_MAX);
  auto mark = [&](const std::vector<float>& v, std::vector<uint8_t>& in) {
    parallel(pool, J * K, 1 << 16, [&](size_t a, size_t b) {
      for (size_t i = a; i < b; ++i) in[i] = v[i] >= level;
    });
  };
  auto quad = [&](uint32_t a, uint32_t b, uint32_t c, uint32_t d, bool turned) {
    if (turned) std::swap(b, d);
    const Vec3f ac = out.points[a] - out.points[c], bd = out.points[b] - out.points[d];
    if (dot(ac, ac) <= dot(bd, bd)) out.corners.insert(out.corners.end(), {a, b, c, a, c, d});
    else out.corners.insert(out.corners.end(), {a, b, d, b, c, d});
  };
  struct Row {
    std::vector<Vec3f> p;
    std::vector<uint32_t> k;
  };
  std::vector<Row> rows(J);
  slices.slice(0, A), mark(A, inA);
  for (int i = 0; i + 1 < s.nx; ++i) {
    if (i % 8 == 0) progress("Finding the surface", double(i) / s.nx);
    slices.slice(i + 1, B), mark(B, inB);
    // Points of the steps between these two slices.
    parallel(pool, J - 1, 16, [&](size_t from, size_t to) {
      for (size_t j = from; j < to; ++j) {
        Row& r = rows[j];
        r.p.clear(), r.k.clear();
        const uint8_t* c[4] = {&inA[j * K], &inA[(j + 1) * K], &inB[j * K], &inB[(j + 1) * K]};
        const float* v[4] = {&A[j * K], &A[(j + 1) * K], &B[j * K], &B[(j + 1) * K]};
        int left = c[0][0] + c[1][0] + c[2][0] + c[3][0];
        for (size_t k = 0; k + 1 < K; ++k) {
          const int right = c[0][k + 1] + c[1][k + 1] + c[2][k + 1] + c[3][k + 1], sum = left + right;
          left = right;
          if (sum == 0 || sum == 8) continue;
          Vec3f p{};
          int n = 0;
          auto cut = [&](int a, int ka, int b, int kb) {
            const float x = v[a][k + size_t(ka)], y = v[b][k + size_t(kb)];
            if ((x >= level) == (y >= level)) return;
            const float t = std::clamp((level - x) / (y - x), 0.0f, 1.0f);
            const Vec3f P{float(a >> 1), float(a & 1), float(ka)}, Q{float(b >> 1), float(b & 1), float(kb)};
            p = p + P + (Q - P) * t, ++n;
          };
          for (int e = 0; e < 4; ++e) cut(e, 0, e, 1);
          for (int e = 0; e < 2; ++e) cut(0, e, 1, e), cut(2, e, 3, e), cut(0, e, 2, e), cut(1, e, 3, e);
          r.p.push_back(p * (1 / float(n)) + Vec3f{float(i), float(j), float(k)}), r.k.push_back(uint32_t(k));
        }
      }
    });
    parallel(pool, now.size(), 1 << 16, [&](size_t a, size_t b) { std::fill(now.begin() + long(a), now.begin() + long(b), UINT32_MAX); });
    for (size_t j = 0; j + 1 < J; ++j)
      for (size_t n = 0; n < rows[j].p.size(); ++n) now[j * K + rows[j].k[n]] = uint32_t(out.points.size()), out.points.push_back(rows[j].p[n]);
    // A cut edge along x is in the middle of four of them; edges along y and z lie between two slices of them.
    for (size_t j = 1; j + 1 < J; ++j)
      for (const uint32_t at : rows[j].k) {
        const size_t k = at, q = j * K + k;
        if (k > 0 && inA[q] != inB[q]) quad(now[q - K - 1], now[q - 1], now[q], now[q - K], !inA[q]);
        if (k > 0 && inA[q] != inA[q + K]) quad(before[q - 1], before[q], now[q], now[q - 1], !inA[q]);
        if (inA[q] != inA[q + 1]) quad(before[q - K], now[q - K], now[q], before[q], !inA[q]);
      }
    if (out.triangles() > most)
      throw std::runtime_error("The mesh would have more than " + std::to_string(most / 1000000) + " million triangles. Use a lower resolution, or more smoothing of the volume.");
    std::swap(A, B), std::swap(inA, inB), std::swap(before, now);
  }
  return out;
}

// Leaves out hollows and loose bits.
void tidy(TriMesh& s, bool hollows, double tiny, double longest) {
  const size_t N = s.points.size();
  std::vector<uint32_t> root(N);
  for (uint32_t i = 0; i < N; ++i) root[i] = i;
  auto find = [&](uint32_t i) {
    while (root[i] != i) i = root[i] = root[root[i]];
    return i;
  };
  for (size_t t = 0; t < s.corners.size(); t += 3) {
    const uint32_t a = find(s.corners[t]);
    root[find(s.corners[t + 1])] = a, root[find(s.corners[t + 2])] = a;
  }
  struct Part {
    double volume = 0;
    Vec3f lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
  };
  std::vector<uint32_t> id(N, UINT32_MAX);
  std::vector<Part> parts;
  auto part = [&](uint32_t i) -> Part& {
    uint32_t& n = id[find(i)];
    if (n == UINT32_MAX) n = uint32_t(parts.size()), parts.emplace_back();
    return parts[n];
  };
  for (uint32_t i = 0; i < N; ++i) {
    Part& p = part(i);
    for (int a = 0; a < 3; ++a) p.lo[a] = std::min(p.lo[a], s.points[i][a]), p.hi[a] = std::max(p.hi[a], s.points[i][a]);
  }
  for (size_t t = 0; t < s.corners.size(); t += 3) {
    Part& p = part(s.corners[t]);
    const Vec3f o = p.lo, a = s.points[s.corners[t]] - o, b = s.points[s.corners[t + 1]] - o, c = s.points[s.corners[t + 2]] - o;
    p.volume += double(dot(a, cross(b, c)));
  }
  auto stays = [&](const Part& p) {
    const Vec3f d = p.hi - p.lo;
    return !(hollows && p.volume < 0) && double(std::max({d.x, d.y, d.z})) >= tiny * 0.01 * longest;
  };
  std::vector<uint32_t> to(N, UINT32_MAX);
  size_t n = 0;
  for (uint32_t i = 0; i < N; ++i)
    if (stays(part(i))) to[i] = uint32_t(n), s.points[n++] = s.points[i];
  if (n == N) return;
  s.points.resize(n);
  size_t c = 0;
  for (size_t t = 0; t < s.corners.size(); t += 3)
    if (to[s.corners[t]] != UINT32_MAX)
      for (size_t k = 0; k < 3; ++k) s.corners[c++] = to[s.corners[t + k]];
  s.corners.resize(c);
}

// Every point moves towards the middle of its neighbours and then a little back, which takes out
// steps but keeps the size (Taubin's method).
void smooth(TriMesh& s, int rounds, ThreadPool& pool, const SurfaceProgress& progress) {
  const size_t N = s.points.size();
  std::vector<uint32_t> first(N + 1, 0), next(s.corners.size());
  for (const uint32_t c : s.corners) ++first[c + 1];
  for (size_t i = 0; i < N; ++i) first[i + 1] += first[i];
  std::vector<uint32_t> at(first.begin(), first.end() - 1);
  for (size_t t = 0; t < s.corners.size(); t += 3)
    for (size_t k = 0; k < 3; ++k) next[at[s.corners[t + k]]++] = s.corners[t + (k + 1) % 3];  // each neighbour once, as every edge has a triangle on both sides
  std::vector<Vec3f> moved(N);
  for (int r = 0; r < rounds * 2; ++r) {
    progress("Smoothing", double(r) / (rounds * 2));
    const float by = r % 2 ? -0.52f : 0.5f;
    parallel(pool, N, 1 << 14, [&](size_t a, size_t b) {
      for (size_t i = a; i < b; ++i) {
        Vec3f sum{};
        const uint32_t n = first[i + 1] - first[i];
        for (uint32_t e = first[i]; e < first[i + 1]; ++e) sum = sum + s.points[next[e]];
        moved[i] = n ? s.points[i] + (sum * (1 / float(n)) - s.points[i]) * by : s.points[i];
      }
    });
    s.points.swap(moved);
  }
}

// How far a place is from a set of planes, squared and weighted.
struct Quadric {
  double a[10] = {};
  void plane(const double n[3], double d, double w) {
    const double v[4] = {n[0], n[1], n[2], d};
    for (int i = 0, k = 0; i < 4; ++i)
      for (int j = i; j < 4; ++j) a[k++] += w * v[i] * v[j];
  }
  void add(const Quadric& q) {
    for (int i = 0; i < 10; ++i) a[i] += q.a[i];
  }
  double at(const double p[3]) const {
    return a[0] * p[0] * p[0] + 2 * a[1] * p[0] * p[1] + 2 * a[2] * p[0] * p[2] + 2 * a[3] * p[0] + a[4] * p[1] * p[1] + 2 * a[5] * p[1] * p[2] + 2 * a[6] * p[1] + a[7] * p[2] * p[2] + 2 * a[8] * p[2] + a[9];
  }
  bool best(double p[3]) const {
    const double det = a[0] * (a[4] * a[7] - a[5] * a[5]) - a[1] * (a[1] * a[7] - a[5] * a[2]) + a[2] * (a[1] * a[5] - a[4] * a[2]);
    const double size = a[0] + a[4] + a[7];
    if (std::fabs(det) < 1e-5 * size * size * size) return false;
    p[0] = -(a[3] * (a[4] * a[7] - a[5] * a[5]) - a[1] * (a[6] * a[7] - a[5] * a[8]) + a[2] * (a[6] * a[5] - a[4] * a[8])) / det;
    p[1] = -(a[0] * (a[6] * a[7] - a[8] * a[5]) - a[3] * (a[1] * a[7] - a[5] * a[2]) + a[2] * (a[1] * a[8] - a[6] * a[2])) / det;
    p[2] = -(a[0] * (a[4] * a[8] - a[5] * a[6]) - a[1] * (a[1] * a[8] - a[6] * a[2]) + a[3] * (a[1] * a[5] - a[4] * a[2])) / det;
    return true;
  }
};

// Joins the two ends of edges where that changes the shape least, in rounds with a rising limit.
void simplify(TriMesh& s, size_t target, const SurfaceProgress& progress) {
  const size_t N = s.points.size();
  size_t count = s.triangles();
  const size_t start = count;
  std::vector<Quadric> Q(N);
  std::vector<Vec3f>& P = s.points;
  std::vector<uint32_t>& T = s.corners;
  auto normal = [&](const Vec3f& a, const Vec3f& b, const Vec3f& c) { return cross(b - a, c - a); };
  for (size_t t = 0; t < T.size(); t += 3) {
    const Vec3f n = normal(P[T[t]], P[T[t + 1]], P[T[t + 2]]);
    const double l = double(length(n));
    if (!(l > 1e-20)) continue;
    const double u[3] = {double(n.x) / l, double(n.y) / l, double(n.z) / l}, d = -(u[0] * double(P[T[t]].x) + u[1] * double(P[T[t]].y) + u[2] * double(P[T[t]].z));
    for (size_t k = 0; k < 3; ++k) Q[T[t + k]].plane(u, d, l);
  }
  auto cost = [&](uint32_t a, uint32_t b, Vec3f& to) {
    Quadric q = Q[a];
    q.add(Q[b]);
    const Vec3f m = (P[a] + P[b]) * 0.5f;
    const float edge = length(P[a] - P[b]);
    double p[3];
    // A very small pull towards the middle keeps flat places even.
    const double even = 1e-6 * double(edge) * double(edge) * (q.a[0] + q.a[4] + q.a[7]);
    if (q.best(p) && length(Vec3f{float(p[0]), float(p[1]), float(p[2])} - m) < 1.5f * edge) return to = {float(p[0]), float(p[1]), float(p[2])}, std::max(0.0, q.at(p)) + even;
    double least = 1e300;
    for (const Vec3f& v : {m, P[a], P[b]}) {
      const double w[3] = {double(v.x), double(v.y), double(v.z)}, e = q.at(w);
      if (e < least - 1e-12) least = e, to = v;
    }
    return std::max(0.0, least) + even;
  };
  std::vector<uint32_t> first, used;
  std::vector<uint8_t> gone, busy;
  // The first limit is the cost that a part of the edges is below.
  std::vector<double> some;
  for (size_t t = 0; t < T.size(); t += 3 * std::max<size_t>(1, count / 20000)) {
    Vec3f v;
    some.push_back(cost(T[t], T[t + 1], v));
  }
  if (some.empty()) return;
  std::nth_element(some.begin(), some.begin() + long(some.size() / 20), some.end());
  double limit = some[some.size() / 20] + 1e-12;
  for (int round = 0; round < 80 && count > target; ++round) {
    progress("Leaving out triangles", std::clamp(double(start - count) / double(start - target), 0.0, 1.0));
    // Which triangles each point has.
    first.assign(N + 1, 0), used.resize(T.size());
    for (const uint32_t c : T) ++first[c + 1];
    for (size_t i = 0; i < N; ++i) first[i + 1] += first[i];
    {
      std::vector<uint32_t> at(first.begin(), first.end() - 1);
      for (size_t i = 0; i < T.size(); ++i) used[at[T[i]]++] = uint32_t(i / 3);
    }
    gone.assign(T.size() / 3, 0), busy.assign(N, 0);
    const size_t had = count;
    for (size_t t = 0; t < T.size() / 3 && count > target; ++t) {
      if (gone[t]) continue;
      for (size_t k = 0; k < 3; ++k) {
        const uint32_t a = T[t * 3 + k], b = T[t * 3 + (k + 1) % 3];
        if (busy[a] || busy[b]) continue;
        Vec3f to;
        if (cost(a, b, to) > limit) continue;
        // No triangle may turn over or become a line, and the two may share only the ends of their two triangles.
        bool ok = true;
        uint32_t near[64];
        int n = 0, shared = 0;
        auto look = [&](uint32_t v, uint32_t other) {
          for (uint32_t e = first[v]; ok && e < first[v + 1]; ++e) {
            const uint32_t* c = &T[size_t(used[e]) * 3];
            if (gone[used[e]]) continue;
            const int i = c[0] == v ? 0 : c[1] == v ? 1 : 2;
            const uint32_t x = c[(i + 1) % 3], y = c[(i + 2) % 3];
            if (v == a) {
              for (const uint32_t w : {x, y})
                if (w != b && std::find(near, near + n, w) == near + n) {
                  if (n == 64) return void(ok = false);
                  near[n++] = w;
                }
            } else if (x != a) shared += std::find(near, near + n, x) != near + n;
            if (x == other || y == other) continue;
            const Vec3f before = normal(P[v], P[x], P[y]), after = normal(to, P[x], P[y]);
            const float la = length(before), lb = length(after), side = std::max({length(P[x] - to), length(P[y] - to), length(P[x] - P[y])});
            if (lb < 0.02f * side * side || dot(before, after) < 0.25f * la * lb) ok = false;
          }
        };
        look(a, b);
        if (ok) look(b, a);
        if (!ok || shared != 2) continue;
        // b becomes a. Points around them wait for the next round, when the lists are right again.
        for (uint32_t e = first[a]; e < first[a + 1]; ++e)
          for (size_t i = 0; i < 3; ++i) busy[T[size_t(used[e]) * 3 + i]] = 1;
        for (uint32_t e = first[b]; e < first[b + 1]; ++e) {
          uint32_t* c = &T[size_t(used[e]) * 3];
          for (size_t i = 0; i < 3; ++i) busy[c[i]] = 1;
          if (gone[used[e]]) continue;
          if (c[0] == a || c[1] == a || c[2] == a) gone[used[e]] = 1, --count;
          else
            for (size_t i = 0; i < 3; ++i)
              if (c[i] == b) c[i] = a;
        }
        P[a] = to, Q[a].add(Q[b]);
        break;
      }
    }
    size_t n = 0;
    for (size_t t = 0; t < gone.size(); ++t)
      if (!gone[t]) {
        for (size_t k = 0; k < 3; ++k) T[n + k] = T[t * 3 + k];
        n += 3;
      }
    T.resize(n);
    if (had - count < had / 25) limit *= 2.5;
  }
  std::vector<uint32_t> to(N, UINT32_MAX);
  std::vector<Vec3f> left;
  for (uint32_t& c : T) {
    if (to[c] == UINT32_MAX) to[c] = uint32_t(left.size()), left.push_back(P[c]);
    c = to[c];
  }
  P.swap(left);
}

}  // namespace

TriMesh findSurface(const VTGridData& grid, const SurfaceSettings& s, const SurfaceProgress& progress) {
  ThreadPool pool(s.threads);
  Slices slices(grid, std::max(1.0, s.cell), Blurred::border(s.blur), pool);
  TriMesh out = extract(slices, s.blur, float(s.level * double(grid.maxValue)), s.most, pool, progress);
  const double longest = std::max({slices.nx, slices.ny, slices.nz});
  progress("Looking for loose pieces", 0);
  if (s.hollows || s.tiny > 0) tidy(out, s.hollows, s.tiny, longest);
  out.found = out.triangles();
  if (s.smooth > 0) smooth(out, s.smooth, pool, progress);
  if (s.keep < 100) simplify(out, std::max<size_t>(4, size_t(double(out.triangles()) * s.keep / 100)), progress);
  for (Vec3f& p : out.points)
    for (int a = 0; a < 3; ++a) p[a] = float(slices.first[a] + double(p[a]) * slices.cell);
  return out;
}

std::vector<Vec3f> normalsOf(const TriMesh& s) {
  std::vector<Vec3f> n(s.points.size());
  for (size_t t = 0; t < s.corners.size(); t += 3) {
    const Vec3f &a = s.points[s.corners[t]], &b = s.points[s.corners[t + 1]], &c = s.points[s.corners[t + 2]], v = cross(b - a, c - a);
    for (size_t k = 0; k < 3; ++k) n[s.corners[t + k]] = n[s.corners[t + k]] + v;
  }
  for (Vec3f& v : n) {
    const float l = length(v);
    v = l > 0 ? v * (1 / l) : Vec3f{0, 0, 1};
  }
  return n;
}

}  // namespace mb
