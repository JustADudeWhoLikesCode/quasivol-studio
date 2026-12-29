// Calculates the flat fractals as height pictures, and decides where they lie: side by side,
// seamless around the mesh, or by its UV map.
#include "relief.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <map>
#include <mutex>
#include <queue>
#include <set>
#include <unordered_map>

#include "../bake/threadpool.h"

namespace mb {
namespace {

inline float smooth(float a, float b, float x) {
  const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3 - 2 * t);
}

void spread(size_t count, size_t grain, const std::function<void(size_t, size_t, int)>& fn) {
  ThreadPool* pool = MeshShape::pool();
  if (pool && count > grain) parallelFor(*pool, count, grain, fn);
  else if (count) fn(0, count, 0);
}

using Complex = std::complex<double>;

inline Complex raise(const Complex& z, double p, int whole) {
  if (whole == 2) return {z.real() * z.real() - z.imag() * z.imag(), 2 * z.real() * z.imag()};
  if (whole) {
    Complex r = z;
    for (int i = 1; i < whole; ++i) r = {r.real() * z.real() - r.imag() * z.imag(), r.real() * z.imag() + r.imag() * z.real()};
    return r;
  }
  const double l = std::norm(z);
  return l > 0 ? std::polar(std::pow(l, p * 0.5), p * std::arg(z)) : Complex{};
}

// z -> z^p + c and its relatives.
PlanePoint escape(const ReliefSettings& s, double x, double y) {
  const int most = std::max(1, int(std::ceil(s.iterations))), whole = s.power == std::floor(s.power) && s.power <= 16 ? int(s.power) : 0;
  const bool julia = s.kind == ReliefKind::Julia;
  const Complex c = julia ? Complex{s.juliaX, s.juliaY} : Complex{x, y};
  Complex z = julia ? Complex{x, y} : Complex{};
  double dr = julia ? 1 : 0, trap = 1e30;
  constexpr double far2 = 1e6;
  PlanePoint o;
  for (int i = 0; i < most; ++i) {
    const double r2 = std::norm(z);
    if (r2 > far2) {
      const double r = std::sqrt(r2), l = std::log(r);
      o.distance = float(r * l / std::max(dr, 1e-300));
      o.steps = float(std::max(0.0, double(i) - std::log(l / std::log(1e3)) / std::log(std::max(s.power, 1.05))));
      o.trap = float(std::sqrt(trap));
      return o;
    }
    if (i || julia) trap = std::min(trap, r2);
    if (s.kind == ReliefKind::BurningShip) z = {std::fabs(z.real()), -std::fabs(z.imag())};
    else if (s.kind == ReliefKind::Tricorn) z = std::conj(z);
    dr = std::min(s.power * std::pow(r2, 0.5 * (s.power - 1)) * dr + (julia ? 0 : 1), 1e300);
    z = raise(z, s.power, whole) + c;
  }
  o.inside = true, o.steps = float(most), o.trap = float(std::sqrt(std::min(trap, 1e6)));
  return o;
}

// z -> z^p + c / z^p (McMullen). Its Julia sets are rings in rings, or carpets full of holes, and look
// the same from the middle and from infinity.
PlanePoint rings(const ReliefSettings& s, double x, double y) {
  const double p = std::max(2.0, std::round(s.power));
  const int most = std::max(1, int(std::ceil(s.iterations))), whole = int(std::min(p, 16.0));
  const Complex c{s.juliaX, s.juliaY};
  Complex z{x, y};
  double dr = 1, trap = 1e30, sure = 0;
  const double door = 0.8 * std::pow(std::abs(c), 1 / p);  // from in here the next step leads far away
  PlanePoint o;
  for (int i = 0; i < most; ++i) {
    const double r2 = std::norm(z);
    if (r2 > 1e6) {
      const double r = std::sqrt(r2), l = std::log(r);
      o.distance = float(std::max(r * l / std::max(dr, 1e-300), sure));
      o.steps = float(std::max(0.0, double(i) - std::log(l / std::log(1e3)) / std::log(p)));
      o.trap = float(std::sqrt(trap));
      return o;
    }
    trap = std::min(trap, r2);
    sure = std::max(0.0, door - std::sqrt(r2)) / dr;  // near a pole the usual estimate says 0
    if (r2 < 1e-40) z = 1e-20;
    const Complex a = raise(z, p, whole), b = c / a;
    dr = std::min(dr * p * std::abs((a - b) / z), 1e300);
    z = a + b;
  }
  o.inside = true, o.steps = float(most), o.trap = float(std::sqrt(std::min(trap, 1e6)));
  return o;
}

// Newton's method for z^p = 1. Between the areas that lead to different answers lies the fractal.
PlanePoint newton(const ReliefSettings& s, double x, double y) {
  const double p = std::max(2.0, s.power);
  const int most = std::max(1, int(std::ceil(s.iterations))), whole = p == std::floor(p) && p <= 16 ? int(p) : 0;
  Complex z{x, y}, dz{1, 0};
  PlanePoint o;
  double trap = 1e30, before = 1;
  for (int i = 0; i < most; ++i) {
    const Complex a = whole == 2 ? z : raise(z, p - 1, whole ? whole - 1 : 0);
    if (std::norm(a) < 1e-200) break;
    const Complex f = a * z - 1.0, next = z - f / (p * a);
    // The derivative of the step is (p - 1) / p * f / z^p.
    dz *= (p - 1) / p * f / (a * z);
    const double e = std::norm(next - z);
    trap = std::min(trap, std::norm(z));
    z = next;
    if (e < 1e-6) {
      o.steps = float(i + std::clamp(std::log(1e-6 / std::max(e, 1e-300)) / std::log(std::max(before, 1e-5) / std::max(e, 1e-300)), 0.0, 1.0) * -1 + 1);
      o.trap = float(std::sqrt(trap));
      // Few steps in the middle of an area, more and more towards its edge.
      o.distance = 0.3f * std::exp(-0.33f * std::max(0.0f, o.steps - 3));
      return o;
    }
    before = e;
  }
  o.inside = true, o.steps = float(most), o.trap = 1;
  return o;
}

}  // namespace

// ---------------------------------------------------------------- the picture

// Calculates the flat fractal once, as a picture of heights, steps and trap values.
ReliefPicture::ReliefPicture(const ReliefSettings& s, ReliefPart part, int size, const PlaneFormula& formula) : n_(size), v_(size_t(size) * size_t(size) * 3) {
  double cx = s.x, cy = s.y, radius = 1.5;
  switch (s.kind) {
    case ReliefKind::Mandelbrot: cx += s.power < 2.5 ? -0.7 : 0, radius = 1.45; break;
    case ReliefKind::BurningShip: cx += s.power < 2.5 ? -0.45 : 0, cy += s.power < 2.5 ? 0.5 : 0, radius = 1.6; break;
    case ReliefKind::Tricorn: cx += s.power < 2.5 ? -0.25 : 0, radius = 1.8; break;
    case ReliefKind::Julia: radius = 1.55; break;
    case ReliefKind::Rings: radius = part == ReliefPart::Tile ? 0.68 : part == ReliefPart::Circle ? 1.3 : std::pow(std::max(std::hypot(s.juliaX, s.juliaY), 1e-9), 0.5 / std::max(2.0, std::round(s.power))); break;
    default: break;
  }
  radius /= s.zoom;
  const double ct = std::cos(s.turn), st = std::sin(s.turn), step = 2.0 / (n_ - 1);
  const bool flat = part == ReliefPart::Circle || part == ReliefPart::Tile;  // not seen on a sphere
  const size_t N = size_t(n_);
  spread(N, 4, [&](size_t from, size_t to, int worker) {
    std::vector<double> X(N), Y(N), shrink(N, 1);
    std::vector<PlanePoint> P(N);
    for (size_t r = from; r < to; ++r) {
      const double v = double(r) * step - 1;
      for (size_t c = 0; c < N; ++c) {
        double a = double(c) * step - 1, b = v;
        if (part == ReliefPart::Far) {
          const double l = std::max(a * a + b * b, 1e-12);
          a /= l, b = -b / l;
        }
        if (!flat) {
          const double l = a * a + b * b;
          shrink[c] = 2 / (1 + l);  // a step in the plane, seen on the sphere
          if (s.repeat > 1) {
            const Complex w = raise({a, b}, s.repeat, s.repeat);
            shrink[c] /= std::max(s.repeat * std::pow(l, 0.5 * (s.repeat - 1)), 1e-12), a = w.real(), b = w.imag();
          }
        }
        X[c] = cx + (a * ct - b * st) * radius, Y[c] = cy + (a * st + b * ct) * radius;
      }
      if (s.kind == ReliefKind::Formula) formula(worker, X.data(), Y.data(), n_, P.data());
      else
        for (size_t c = 0; c < N; ++c) P[c] = s.kind == ReliefKind::Rings ? rings(s, X[c], Y[c]) : s.kind == ReliefKind::Newton ? newton(s, X[c], Y[c]) : escape(s, X[c], Y[c]);
      for (size_t c = 0; c < N; ++c) {
        const PlanePoint& p = P[c];
        float h = 1;
        if (s.profile == ReliefProfile::Pattern) h = std::clamp(p.trap, 0.0f, 1.0f);
        else if (!p.inside) {
          float d = s.kind == ReliefKind::Newton ? p.distance : float(p.distance / radius * shrink[c]);
          if (!flat && s.kind != ReliefKind::Newton) {
            // Near infinity: at least as far as the circle that no fractal of this kind leaves.
            const double from = std::atan(std::hypot(X[c], Y[c]) / radius) - std::atan((2.2 + std::hypot(cx, cy)) / radius);
            d = std::max(d, float(from * 1.4));
          }
          h = std::exp(-d / float(s.width));
          if (s.profile == ReliefProfile::Terraces) {
            const float t = h * float(s.steps), k = std::floor(t);
            h = (k + smooth(0.35f, 0.65f, t - k)) / float(s.steps);
          }
        }
        float* q = &v_[(r * N + c) * 3];
        q[0] = std::isfinite(h) ? std::clamp(h, 0.0f, 1.0f) : 0;
        q[1] = std::isfinite(p.trap) ? std::clamp(p.trap, 0.0f, 2.0f) : 0;
      }
    }
  });
  // Single points between pixels would be spikes: a light blur of heights.
  std::vector<float> h(N * N);
  for (size_t i = 0; i < N * N; ++i) h[i] = v_[i * 3];
  std::mutex m;
  spread(N, 16, [&](size_t from, size_t to, int) {
    for (size_t r = from; r < to; ++r)
      for (size_t c = 0; c < N; ++c) {
        float sum = 0;
        for (int a = -1; a <= 1; ++a)
          for (int b = -1; b <= 1; ++b)
            sum += h[size_t(std::clamp(int(r) + a, 0, n_ - 1)) * N + size_t(std::clamp(int(c) + b, 0, n_ - 1))] * float((2 - std::abs(a)) * (2 - std::abs(b)));
        v_[(r * N + c) * 3] = sum / 16;
      }
  });
  spread(N, 16, [&](size_t from, size_t to, int) {
    float top = 0;
    for (size_t r = from; r < to; ++r)
      for (size_t c = 0; c < N; ++c) {
        const size_t l = c ? c - 1 : c, e = c + 1 < N ? c + 1 : c, u = r ? r - 1 : r, d = r + 1 < N ? r + 1 : r;
        const float x = (v_[(r * N + e) * 3] - v_[(r * N + l) * 3]) / float(double(e - l) * step), y = (v_[(d * N + c) * 3] - v_[(u * N + c) * 3]) / float(double(d - u) * step);
        const float g = std::sqrt(x * x + y * y);
        v_[(r * N + c) * 3 + 2] = g, top = std::max(top, g);
      }
    std::lock_guard<std::mutex> l(m);
    steepest = std::max(steepest, top);
  });
  // Smaller and smaller ones, for places where the picture is squeezed together.
  for (int n = n_; n > 24;) {
    const std::vector<float>& big = smaller_.empty() ? v_ : smaller_.back().v;
    const int k = (n + 1) / 2;
    Level L{k, std::vector<float>(size_t(k) * size_t(k) * 3)};
    const float to = float(n - 1) / float(k - 1);
    for (int r = 0; r < k; ++r)
      for (int c = 0; c < k; ++c) {
        const int y = int(std::lround(float(r) * to)), x = int(std::lround(float(c) * to));
        for (int q = 0; q < 3; ++q) {
          float sum = 0;
          for (int a = -1; a <= 1; ++a)
            for (int b = -1; b <= 1; ++b)
              sum += big[(size_t(std::clamp(y + a, 0, n - 1)) * size_t(n) + size_t(std::clamp(x + b, 0, n - 1))) * 3 + size_t(q)] * float((2 - std::abs(a)) * (2 - std::abs(b)));
          L.v[(size_t(r) * size_t(k) + size_t(c)) * 3 + size_t(q)] = sum / 16;
        }
      }
    smaller_.push_back(std::move(L)), n = k;
  }
}

void ReliefPicture::look(size_t level, float u, float v, float out[3]) const {
  const int n = level ? smaller_[level - 1].n : n_;
  const std::vector<float>& V = level ? smaller_[level - 1].v : v_;
  const float top = float(n - 1), x = std::clamp((u + 1) * 0.5f * top, 0.0f, top), y = std::clamp((v + 1) * 0.5f * top, 0.0f, top);
  const int i = std::min(int(x), n - 2), j = std::min(int(y), n - 2);
  const float f = x - float(i), g = y - float(j);
  const float *a = &V[(size_t(j) * size_t(n) + size_t(i)) * 3], *b = a + size_t(n) * 3;
  for (int k = 0; k < 3; ++k) out[k] = (a[k] * (1 - f) + a[k + 3] * f) * (1 - g) + (b[k] * (1 - f) + b[k + 3] * f) * g;
}
void ReliefPicture::at(float u, float v, float blur, float& height, float& colour, float& slope) const {
  float a[3];
  const float l = std::clamp(std::log2(std::max(blur * 0.5f * float(n_ - 1), 1.0f)), 0.0f, float(smaller_.size()));
  const size_t k = size_t(l);
  look(k, u, v, a);
  if (const float f = l - float(k); f > 0.01f) {
    float b[3];
    look(k + 1, u, v, b);
    for (int i = 0; i < 3; ++i) a[i] += (b[i] - a[i]) * f;
  }
  height = a[0], colour = a[1], slope = a[2];
}

// ---------------------------------------------------------------- where the pictures lie

// Spreads places evenly over the mesh. They belong to its triangles, so they move with it.
std::shared_ptr<const ReliefSpots> ReliefSpots::get(const std::shared_ptr<const MeshShape>& shape, int count, int seed) {
  struct Kept {
    std::shared_ptr<const MeshShape> shape;
    int count, seed;
    std::shared_ptr<const ReliefSpots> spots;
  };
  static std::mutex m;
  static std::vector<Kept> kept;
  std::lock_guard<std::mutex> l(m);
  for (const auto& k : kept)
    if (k.shape == shape && k.seed == seed && k.count >= count) return k.spots;
  const MeshShape& M = *shape;
  const auto &P = M.points();
  const auto &T = M.corners();
  // Many places, spread by area.
  std::vector<double> sum(T.size() / 3 + 1, 0);
  for (size_t t = 0; t + 2 < T.size(); t += 3) sum[t / 3 + 1] = sum[t / 3] + 0.5 * double(length(cross(P[T[t + 1]] - P[T[t]], P[T[t + 2]] - P[T[t]])));
  struct Place {
    Vec3f p, n;
  };
  std::vector<Place> all;
  const size_t K = size_t(std::clamp(count * 40, 8000, 40000));
  for (size_t j = 0; j < K; ++j) {
    const double want = (double(j) + 0.5) / double(K) * sum.back();
    const size_t t = std::min(size_t(std::upper_bound(sum.begin(), sum.end(), want) - sum.begin()), sum.size() - 1) - 1;
    float u = float(std::fmod(0.5 + double(j) * 0.7548776662466927, 1.0)), v = float(std::fmod(0.5 + double(j) * 0.5698402909980532, 1.0));
    if (u + v > 1) u = 1 - u, v = 1 - v;
    const Vec3f &a = P[T[t * 3]], &b = P[T[t * 3 + 1]], &c = P[T[t * 3 + 2]], p = a + (b - a) * u + (c - a) * v;
    Vec3f n = cross(b - a, c - a), g;
    const float ln = length(n), d = M.distance.sample(p, g) + M.halfThickness();
    if (!(ln > 0) || d < -1.5f * M.distance.cell) continue;  // hidden inside other parts
    n = n * ((!M.sheet && dot(n, g) < 0 ? -1.0f : 1.0f) / ln);
    all.push_back({p, n});
  }
  auto out = std::make_shared<ReliefSpots>();
  if (!all.empty()) {
    uint32_t h = uint32_t(seed) * 2654435761u + 12345u;
    auto random = [&] { return h ^= h << 13, h ^= h >> 17, h ^= h << 5, float(h >> 8) / float(1 << 24); };
    size_t next = 0;
    if (seed <= 1) {  // in the middle of the thickest part, on the upper side or in front
      float best = -1e30f;
      for (size_t i = 0; i < all.size(); ++i)
        if (const float v = M.room.sample(all[i].p) + 0.3f * all[i].n.z - 0.2f * all[i].n.y - 0.1f * length(all[i].p); v > best) best = v, next = i;
    } else next = std::min(all.size() - 1, size_t(random() * float(all.size())));
    std::vector<float> away(all.size(), 1e30f);
    for (int k = 0; k < std::min(count, int(all.size())); ++k) {
      const Place c = all[next];
      float far = 0;
      for (size_t i = 0; i < all.size(); ++i) {
        // The other side of a thin part isn't near.
        const float turned = dot(all[i].n, c.n), d = length(all[i].p - c.p) + 0.3f * (1 - (M.sheet ? std::fabs(turned) : turned));
        if (d < away[i]) away[i] = d;
        if (away[i] > far) far = away[i], next = i;
      }
      Spot s;
      s.at = c.p, s.up = c.n, s.cover = far, s.chance = random();
      out->spots.push_back(s);
      if (!(far > 1e-4f)) break;
    }
    // Which way each of them looks: as most of its surroundings do.
    for (Spot& s : out->spots) {
      const float r = std::max(0.03f, 0.5f * out->spots.back().cover);
      Vec3f n = s.up;
      for (const Place& p : all)
        if (const Vec3f d = p.p - s.at; dot(d, d) < r * r) {
          const float side = dot(p.n, s.up);
          if (side > 0) n = n + p.n;
          else if (M.sheet) n = n - p.n;
        }
      s.up = n * (1 / std::max(length(n), 1e-9f));
      const Vec3f helper = std::fabs(s.up.z) < 0.9f ? Vec3f{0, 0, 1} : Vec3f{0, 1, 0};
      s.side = cross(helper, s.up);
      s.side = s.side * (1 / length(s.side));
    }
  }
  kept.push_back({shape, count, seed, out});
  if (kept.size() > 3) kept.erase(kept.begin());
  return out;
}

// ---------------------------------------------------------------- holes

namespace {

// Splits long edges until none is longer than `most`. Neighbours stay joined.
void refine(std::vector<Vec3f>& P, std::vector<uint32_t>& T, float most) {
  for (int round = 0; round < 14 && T.size() < 1200000; ++round) {
    std::unordered_map<uint64_t, uint32_t> middle;
    auto mid = [&](uint32_t a, uint32_t b) -> int64_t {
      if (length(P[a] - P[b]) <= most) return -1;
      const uint64_t key = uint64_t(std::min(a, b)) << 32 | std::max(a, b);
      const auto it = middle.find(key);
      if (it != middle.end()) return it->second;
      P.push_back((P[a] + P[b]) * 0.5f);
      return middle[key] = uint32_t(P.size() - 1);
    };
    std::vector<uint32_t> out;
    out.reserve(T.size() * 2);
    for (size_t t = 0; t < T.size(); t += 3) {
      uint32_t c[3] = {T[t], T[t + 1], T[t + 2]};
      int64_t e[3] = {mid(c[0], c[1]), mid(c[1], c[2]), mid(c[2], c[0])};
      const int cuts = (e[0] >= 0) + (e[1] >= 0) + (e[2] >= 0);
      auto add = [&](int64_t a, int64_t b, int64_t d) { out.insert(out.end(), {uint32_t(a), uint32_t(b), uint32_t(d)}); };
      if (cuts == 0) add(c[0], c[1], c[2]);
      else if (cuts == 3) add(c[0], e[0], e[2]), add(e[0], c[1], e[1]), add(e[2], e[1], c[2]), add(e[0], e[1], e[2]);
      else {
        // Turned so that the first side is cut, and with two cuts the last one isn't.
        while (e[0] < 0 || (cuts == 2 && e[2] >= 0)) {
          const uint32_t c0 = c[0];
          const int64_t e0 = e[0];
          c[0] = c[1], c[1] = c[2], c[2] = c0, e[0] = e[1], e[1] = e[2], e[2] = e0;
        }
        if (cuts == 1) add(c[0], e[0], c[2]), add(e[0], c[1], c[2]);
        else add(e[0], c[1], e[1]), add(c[0], e[0], e[1]), add(c[0], e[1], c[2]);
      }
    }
    T.swap(out);
    if (middle.empty()) break;
  }
}

}  // namespace

// ---------------------------------------------------------------- one picture for the whole surface

namespace {

// Points that are close together become one, except on the two sides of something thin.
void thin(std::vector<Vec3f>& P, std::vector<uint32_t>& T, float cell) {
  std::vector<Vec3f> n(P.size());
  for (size_t t = 0; t < T.size(); t += 3) {
    const Vec3f N = cross(P[T[t + 1]] - P[T[t]], P[T[t + 2]] - P[T[t]]);
    for (size_t k = 0; k < 3; ++k) n[T[t + k]] = n[T[t + k]] + N;
  }
  std::unordered_map<uint64_t, uint32_t> at;
  std::vector<Vec3f> out;
  std::vector<float> count;
  std::vector<uint32_t> to(P.size());
  for (size_t i = 0; i < P.size(); ++i) {
    const Vec3f a{std::fabs(n[i].x), std::fabs(n[i].y), std::fabs(n[i].z)};
    const int axis = a.x > a.y && a.x > a.z ? 0 : a.y > a.z ? 1 : 2;
    uint64_t key = uint64_t(axis * 2 + (n[i][axis] < 0));
    for (int k = 0; k < 3; ++k) key = key << 20 | uint64_t(std::clamp(int(std::floor(P[i][k] / cell)) + 500000, 0, 1048575));
    const auto [it, fresh] = at.emplace(key, uint32_t(out.size()));
    if (fresh) out.push_back({}), count.push_back(0);
    to[i] = it->second, out[to[i]] = out[to[i]] + P[i], ++count[to[i]];
  }
  for (size_t i = 0; i < out.size(); ++i) out[i] = out[i] * (1 / count[i]);
  std::vector<uint32_t> tris;
  for (size_t t = 0; t < T.size(); t += 3)
    if (const uint32_t a = to[T[t]], b = to[T[t + 1]], c = to[T[t + 2]]; a != b && b != c && a != c) tris.insert(tris.end(), {a, b, c});
  P.swap(out), T.swap(tris);
}

double areaOf(const std::vector<Vec3f>& P, const std::vector<uint32_t>& T) {
  double area = 0;
  for (size_t t = 0; t < T.size(); t += 3) area += 0.5 * double(length(cross(P[T[t + 1]] - P[T[t]], P[T[t + 2]] - P[T[t]])));
  return area;
}

// Triangles that aren't hidden inside other parts.
std::vector<uint32_t> visible(const MeshShape& M) {
  const auto &P = M.points();
  const auto &T = M.corners();
  std::vector<uint32_t> seen;
  for (size_t t = 0; t < T.size(); t += 3)
    if (M.distance.sample((P[T[t]] + P[T[t + 1]] + P[T[t + 2]]) * (1 / 3.0f)) + M.halfThickness() > -1.5f * M.distance.cell) seen.insert(seen.end(), {T[t], T[t + 1], T[t + 2]});
  return seen.empty() ? T : seen;
}

template <class Make>
std::shared_ptr<const SurfaceMap> keep(std::vector<std::pair<std::shared_ptr<const MeshShape>, std::shared_ptr<const SurfaceMap>>>& kept, const std::shared_ptr<const MeshShape>& shape, Make make) {
  for (const auto& k : kept)
    if (k.first == shape) return k.second;
  kept.emplace_back(shape, make());
  if (kept.size() > 2) kept.erase(kept.begin());
  return kept.back().second;
}

// `at` in the order of the triangles becomes the order of the tree's slots.
void finishMap(SurfaceMap& S, const std::vector<Vec3f>& P, const std::vector<uint32_t>& T, const std::vector<Vec3f>& at) {
  S.tree.build(P, T);
  const size_t n = T.size() / 3;
  S.at.resize(n * 3), S.stretch.resize(n);
  for (size_t i = 0; i < n; ++i) {
    const size_t t = S.tree.order[i];
    float most = 0;
    for (size_t k = 0; k < 3; ++k) S.at[i * 3 + k] = at[t * 3 + k];
    for (size_t k = 0; k < 3; ++k) most = std::max(most, length(at[t * 3 + (k + 1) % 3] - at[t * 3 + k]) / std::max(length(P[T[t * 3 + (k + 1) % 3]] - P[T[t * 3 + k]]), 1e-6f));
    S.stretch[i] = most;
  }
  std::vector<float> sum(P.size(), 0), count(P.size(), 0);
  for (size_t i = 0; i < n; ++i)
    for (size_t k = 0; k < 3; ++k) sum[T[S.tree.order[i] * 3 + k]] += S.stretch[i], ++count[T[S.tree.order[i] * 3 + k]];
  S.corner.resize(n * 3);
  for (size_t i = 0; i < n * 3; ++i) {
    const uint32_t p = T[S.tree.order[i / 3] * 3 + i % 3];
    S.corner[i] = sum[p] / count[p];
  }
  std::vector<float> all = S.stretch;
  std::nth_element(all.begin(), all.begin() + long(n * 9 / 10), all.end());
  S.most = std::max(all[n * 9 / 10], 1e-3f);
}

}  // namespace

// The surface is laid around a sphere: at first as it looks from its middle, then every point moves
// between its neighbours, more towards large triangles that got too little room. Neighbours stay
// neighbours all the way, so a picture on the sphere has no seams on the mesh.
std::shared_ptr<const SurfaceMap> SurfaceMap::whole(const std::shared_ptr<const MeshShape>& shape) {
  static std::mutex mutex;
  static std::vector<std::pair<std::shared_ptr<const MeshShape>, std::shared_ptr<const SurfaceMap>>> kept;
  std::lock_guard<std::mutex> lock(mutex);
  return keep(kept, shape, [&] {
    const MeshShape& M = *shape;
    std::vector<Vec3f> P = M.points();
    std::vector<uint32_t> T = visible(M);
    const double area = areaOf(P, T);
    if (P.size() > 30000) thin(P, T, float(std::sqrt(area / 15000)));
    refine(P, T, float(std::sqrt(area / 4000)) * 1.6f);
    const size_t N = P.size(), n = T.size() / 3;
    std::vector<Vec3f> dir(N);
    for (size_t i = 0; i < N; ++i) {
      const Vec3f v = P[i] - M.heart;
      const float l = length(v);
      dir[i] = l > 1e-6f ? v * (1 / l) : Vec3f{0, 0, 1};
    }
    // Separate parts. One that doesn't go around the middle would shrink to a point; it stays as it looks from there.
    std::vector<uint32_t> root(N);
    for (uint32_t i = 0; i < N; ++i) root[i] = i;
    auto find = [&](uint32_t i) {
      while (root[i] != i) i = root[i] = root[root[i]];
      return i;
    };
    std::unordered_map<uint64_t, int> edges;
    for (size_t t = 0; t < n; ++t)
      for (size_t k = 0; k < 3; ++k) {
        const uint32_t a = T[t * 3 + k], b = T[t * 3 + (k + 1) % 3];
        root[find(a)] = find(b), ++edges[uint64_t(std::min(a, b)) << 32 | std::max(a, b)];
      }
    std::unordered_map<uint32_t, double> around;
    std::vector<float> want(n);
    for (size_t t = 0; t < n; ++t) {
      const Vec3f &a = dir[T[t * 3]], &b = dir[T[t * 3 + 1]], &c = dir[T[t * 3 + 2]];
      around[find(T[t * 3])] += 2 * std::atan2(double(dot(a, cross(b, c))), 1 + double(dot(a, b) + dot(b, c) + dot(c, a)));
      want[t] = std::max(1e-9f, 0.5f * length(cross(P[T[t * 3 + 1]] - P[T[t * 3]], P[T[t * 3 + 2]] - P[T[t * 3]])) * float(4 * M_PI / std::max(area, 1e-9)));
    }
    std::vector<uint8_t> fixed(N, 0);
    for (uint32_t i = 0; i < N; ++i) fixed[i] = std::fabs(around[find(i)]) < 2 * M_PI;
    for (const auto& e : edges)
      if (e.second == 1) fixed[e.first >> 32] = fixed[e.first & 0xFFFFFFFFu] = 1;
    std::vector<Vec3f> sum(N);
    for (int round = 0; round < 500; ++round) {
      std::fill(sum.begin(), sum.end(), Vec3f{});
      for (size_t t = 0; t < n; ++t) {
        const uint32_t i = T[t * 3], j = T[t * 3 + 1], k = T[t * 3 + 2];
        const Vec3f &a = dir[i], &b = dir[j], &c = dir[k];
        const float has = 0.5f * length(cross(b - a, c - a)) + 1e-9f;
        const Vec3f m = (a + b + c) * (has * std::sqrt(has / want[t]));
        sum[i] = sum[i] + m, sum[j] = sum[j] + m, sum[k] = sum[k] + m;
      }
      for (size_t i = 0; i < N; ++i)
        if (const float l = length(sum[i]); !fixed[i] && l > 1e-12f) {
          const Vec3f v = dir[i] * 0.3f + sum[i] * (0.7f / l);
          dir[i] = v * (1 / std::max(length(v), 1e-9f));
        }
    }
    // The middle of the picture looks forwards and a little up.
    std::vector<Vec3f> at(n * 3);
    for (size_t i = 0; i < n * 3; ++i) {
      const Vec3f& d = dir[T[i]];
      constexpr float s = 0.5f, c = 0.8660254f;
      at[i] = {d.x, d.y * s + d.z * c, d.y * c - d.z * s};
    }
    auto out = std::make_shared<SurfaceMap>();
    finishMap(*out, P, T, at);
    return out;
  });
}

// The UV map that comes with the mesh, and how near each place is to a cut in it.
std::shared_ptr<const SurfaceMap> SurfaceMap::own(const std::shared_ptr<const MeshShape>& shape) {
  if (shape->uv().empty()) return nullptr;
  static std::mutex mutex;
  static std::vector<std::pair<std::shared_ptr<const MeshShape>, std::shared_ptr<const SurfaceMap>>> kept;
  std::lock_guard<std::mutex> lock(mutex);
  return keep(kept, shape, [&] {
    const auto &P = shape->points();
    const auto &T = shape->corners();
    const auto &uv = shape->uv();
    std::vector<Vec3f> at(T.size());
    for (size_t i = 0; i < T.size(); ++i) at[i] = {uv[i * 2], uv[i * 2 + 1], 0};
    auto out = std::make_shared<SurfaceMap>();
    finishMap(*out, P, T, at);
    // Where neighbours have different places in the picture, the map is cut.
    auto apart = [](const Vec3f& a, const Vec3f& b) { return std::fabs(mirrored(a.x) - mirrored(b.x)) + std::fabs(mirrored(a.y) - mirrored(b.y)); };
    std::unordered_map<uint64_t, std::pair<Vec3f, Vec3f>> edge;
    std::vector<uint32_t> cuts;
    for (size_t t = 0; t < T.size(); t += 3)
      for (size_t k = 0; k < 3; ++k) {
        uint32_t a = T[t + k], b = T[t + (k + 1) % 3];
        Vec3f x = at[t + k], y = at[t + (k + 1) % 3];
        if (a > b) std::swap(a, b), std::swap(x, y);
        const auto [it, fresh] = edge.emplace(uint64_t(a) << 32 | b, std::pair{x, y});
        if (!fresh && apart(it->second.first, x) + apart(it->second.second, y) > 2e-3f) cuts.insert(cuts.end(), {a, b, b});
      }
    if (!cuts.empty()) out->seams.build(P, cuts);
    return out;
  });
}

// Covers the mesh with large triangles, which the Sierpinski holes are cut into.
std::shared_ptr<const HoleNet> HoleNet::get(const std::shared_ptr<const MeshShape>& shape, int count, bool faces) {
  struct Kept {
    std::shared_ptr<const MeshShape> shape;
    int count;
    bool faces;
    std::shared_ptr<const HoleNet> net;
  };
  static std::mutex mutex;
  static std::vector<Kept> kept;
  std::lock_guard<std::mutex> lock(mutex);
  for (const auto& k : kept)
    if (k.shape == shape && k.faces == faces && (faces || k.count == count)) return k.net;
  const MeshShape& M = *shape;
  std::vector<Vec3f> P = M.points();
  std::vector<uint32_t> T = M.corners();
  auto out = std::make_shared<HoleNet>();
  MeshTree surface;
  // A place on the finely divided surface: between two of its points. And the one halfway along the surface.
  struct Spot {
    uint32_t a, b;
    float t;
  };
  std::vector<Spot> spots;
  std::function<Spot(const Spot&, const Spot&)> halfway;
  std::vector<uint32_t> first, to;
  std::vector<Vec3f> fine;
  if (!faces) {
    T = visible(M);
    const double area = areaOf(P, T);
    const float side = float(std::sqrt(area / count * 4 / std::sqrt(3.0)));
    refine(P, T, std::max(side * 0.07f, float(std::sqrt(area / 60000))));
    // The neighbours of every point.
    const size_t N = P.size();
    first.assign(N + 1, 0), to.resize(T.size() * 2);
    for (const uint32_t c : T) first[c + 1] += 2;
    for (size_t i = 0; i < N; ++i) first[i + 1] += first[i];
    std::vector<uint32_t> fillAt(first.begin(), first.end() - 1);
    for (size_t t = 0; t < T.size(); t += 3)
      for (size_t k = 0; k < 3; ++k) to[fillAt[T[t + k]]++] = T[t + (k + 1) % 3], to[fillAt[T[t + k]]++] = T[t + (k + 2) % 3];
    // Separate parts, and how large each is.
    std::vector<int> part(N, -1);
    std::vector<double> size;
    std::vector<uint32_t> stack;
    for (uint32_t i = 0; i < N; ++i) {
      if (part[i] >= 0 || first[i] == first[i + 1]) continue;
      part[i] = int(size.size()), size.push_back(0), stack.push_back(i);
      while (!stack.empty()) {
        const uint32_t p = stack.back();
        stack.pop_back();
        for (uint32_t e = first[p]; e < first[p + 1]; ++e)
          if (part[to[e]] < 0) part[to[e]] = part[i], stack.push_back(to[e]);
      }
    }
    for (size_t t = 0; t < T.size(); t += 3) size[size_t(part[T[t]])] += 0.5 * double(length(cross(P[T[t + 1]] - P[T[t]], P[T[t + 2]] - P[T[t]])));
    // Corners: always the point that is farthest from the others, along the surface.
    std::vector<float> away(N, 1e30f);
    std::vector<int> owner(N, -1);
    std::vector<uint32_t> corner;
    using Item = std::pair<float, uint32_t>;
    auto grow = [&](uint32_t from) {
      const int id = int(corner.size());
      corner.push_back(from);
      std::priority_queue<Item, std::vector<Item>, std::greater<>> open;
      away[from] = 0, owner[from] = id, open.push({0.0f, from});
      while (!open.empty()) {
        const auto [d, p] = open.top();
        open.pop();
        if (d > away[p]) continue;
        for (uint32_t e = first[p]; e < first[p + 1]; ++e) {
          const float n = d + length(P[to[e]] - P[p]);
          if (n < away[to[e]] - 1e-7f) away[to[e]] = n, owner[to[e]] = id, open.push({n, to[e]});
        }
      }
    };
    const int corners = std::max(4, count / 2 + 2);
    std::vector<uint8_t> begun(size.size(), 0);
    const double least = area * 2 / corners;  // smaller parts stay whole
    for (uint32_t i = 0; i < N; ++i)
      if (part[i] >= 0 && !begun[size_t(part[i])] && size[size_t(part[i])] >= least) begun[size_t(part[i])] = 1, grow(i);
    while (int(corner.size()) < corners && !corner.empty()) {
      uint32_t best = 0;
      float far = 0;
      for (uint32_t i = 0; i < N; ++i)
        if (away[i] < 1e29f && away[i] > far) far = away[i], best = i;
      if (!(far > side * 0.25f)) break;
      grow(best);
    }
    // Where three areas meet is a triangle.
    std::set<std::array<int, 3>> found;
    for (size_t t = 0; t < T.size(); t += 3) {
      std::array<int, 3> k{owner[T[t]], owner[T[t + 1]], owner[T[t + 2]]};
      if (k[0] < 0 || k[0] == k[1] || k[1] == k[2] || k[0] == k[2]) continue;
      std::sort(k.begin(), k.end());
      found.insert(k);
    }
    std::vector<Vec3f> cp;
    for (const uint32_t c : corner) cp.push_back(P[c]);
    std::vector<uint32_t> ct;
    for (const auto& k : found) ct.insert(ct.end(), {uint32_t(k[0]), uint32_t(k[1]), uint32_t(k[2])});
    surface.build(P, T);
    for (const uint32_t c : corner) spots.push_back({c, c, 0});
    P.swap(cp), T.swap(ct), fine.swap(cp);
    halfway = [&, dist = std::vector<float>(N), from = std::vector<uint32_t>(N), seen = std::vector<uint32_t>(N, 0), stamp = uint32_t(0)](const Spot& a, const Spot& b) mutable -> Spot {
      ++stamp;
      std::priority_queue<Item, std::vector<Item>, std::greater<>> open;
      auto place = [&](const Spot& q) { return fine[q.a] * (1 - q.t) + fine[q.b] * q.t; };
      const Vec3f pa = place(a), pb = place(b);
      auto offer = [&](uint32_t i, float d, uint32_t by) {
        if (seen[i] == stamp && d >= dist[i]) return;
        seen[i] = stamp, dist[i] = d, from[i] = by, open.push({d + length(fine[i] - pb), i});  // A*: straight there is the least
      };
      offer(a.a, length(fine[a.a] - pa), UINT32_MAX), offer(a.b, length(fine[a.b] - pa), UINT32_MAX);
      while (!open.empty()) {
        const auto [d, p] = open.top();
        open.pop();
        if (d > dist[p] + length(fine[p] - pb) + 1e-6f) continue;
        if (p == b.a || p == b.b) {
          const float half = 0.5f * (dist[p] + length(fine[p] - pb));
          uint32_t i = p;
          while (dist[i] > half && from[i] != UINT32_MAX) i = from[i];
          uint32_t j = p;  // the one after it on the way
          while (j != i && from[j] != i) j = from[j];
          if (i == j) return {i, i, 0};
          return {i, j, std::clamp((half - dist[i]) / std::max(dist[j] - dist[i], 1e-9f), 0.0f, 1.0f)};
        }
        for (uint32_t e = first[p]; e < first[p + 1]; ++e) offer(to[e], dist[p] + length(fine[to[e]] - fine[p]), p);
      }
      return a;
    };
    out->reach = side * 0.12f;
  } else {
    out->reach = 1e30f;
  }
  if (!T.empty()) {
    std::vector<Vec3f> height(T.size() / 3), place(T.size());
    for (size_t t = 0; t < height.size(); ++t) {
      const Vec3f &a = P[T[t * 3]], &b = P[T[t * 3 + 1]], &c = P[T[t * 3 + 2]];
      const float A = length(cross(b - a, c - a));
      height[t] = {A / std::max(length(c - b), 1e-9f), A / std::max(length(a - c), 1e-9f), A / std::max(length(b - a), 1e-9f)};
      place[t * 3] = {1, 0, 0}, place[t * 3 + 1] = {0, 1, 0}, place[t * 3 + 2] = {0, 0, 1};
    }
    // Flat triangles would cut through a round surface: they are divided, and every new corner is put on it.
    const size_t count0 = P.size();
    for (int round = 0; round < 4 && !faces && T.size() < 1500000; ++round) {
      const size_t before = P.size();
      std::unordered_map<uint64_t, uint32_t> middle;
      auto mid = [&](uint32_t a, uint32_t b) {
        const auto [it, fresh] = middle.emplace(uint64_t(std::min(a, b)) << 32 | std::max(a, b), uint32_t(P.size()));
        if (fresh) {
          if (round < 3) spots.push_back(halfway(spots[a], spots[b])), P.push_back(fine[spots.back().a] * (1 - spots.back().t) + fine[spots.back().b] * spots.back().t);
          else P.push_back((P[a] + P[b]) * 0.5f);
        }
        return it->second;
      };
      std::vector<uint32_t> tris;
      std::vector<Vec3f> high, at;
      for (size_t t = 0; t < T.size(); t += 3) {
        const uint32_t c[6] = {T[t], T[t + 1], T[t + 2], mid(T[t], T[t + 1]), mid(T[t + 1], T[t + 2]), mid(T[t + 2], T[t])};
        const Vec3f q[6] = {place[t], place[t + 1], place[t + 2], (place[t] + place[t + 1]) * 0.5f, (place[t + 1] + place[t + 2]) * 0.5f, (place[t + 2] + place[t]) * 0.5f};
        for (const auto& k : {std::array{0, 3, 5}, std::array{3, 1, 4}, std::array{5, 4, 2}, std::array{3, 4, 5}}) {
          for (const int i : k) tris.push_back(c[i]), at.push_back(q[i]);
          high.push_back(height[t / 3]);
        }
      }
      T.swap(tris), height.swap(high), place.swap(at);
      // Those ways follow the edges of the mesh and zigzag. Every new corner moves between its neighbours.
      const size_t fixed = round < 3 ? count0 : before;
      std::vector<Vec3f> sum(P.size());
      std::vector<float> n(P.size());
      for (int k = 0; k < (round < 3 ? 6 : 1); ++k) {
        std::fill(sum.begin(), sum.end(), Vec3f{}), std::fill(n.begin(), n.end(), 0.0f);
        for (size_t t = 0; t < T.size(); ++t) {
          const uint32_t i = T[t], j = T[t % 3 == 2 ? t - 2 : t + 1];
          sum[i] = sum[i] + P[j], sum[j] = sum[j] + P[i], ++n[i], ++n[j];
        }
        for (size_t i = fixed; i < P.size(); ++i) {
          MeshTree::Hit h;
          const Vec3f p = round < 3 ? sum[i] * (1 / std::max(n[i], 1.0f)) : P[i];
          surface.nearest(p, h);
          if (h.slot >= 0) P[i] = h.at;
        }
      }
    }
    out->tree.build(P, T);
    out->height.resize(height.size()), out->place.resize(place.size());
    for (size_t t = 0; t < height.size(); ++t) {
      const size_t from = out->tree.order[t];
      out->height[t] = height[from];
      for (size_t k = 0; k < 3; ++k) out->place[t * 3 + k] = place[from * 3 + k];
    }
  }
  kept.push_back({shape, count, faces, out});
  if (kept.size() > 3) kept.erase(kept.begin());
  return out;
}

// How deep a place is in a hole: the triangle is divided again and again, and the middle part left out.
float sierpinski(const Vec3f& bary, const Vec3f& height, double levels, double size) {
  Vec3f b = bary;
  float best = -1e30f, scale = 1;
  const int top = int(std::ceil(levels - 1e-6));
  for (int i = 1; i <= top; ++i) {
    const float full = float(size) * (i == top ? float(std::clamp(levels - double(top - 1), 0.0, 1.0)) : 1.0f);
    const float edge = 1 / 3.0f + full / 6;  // the middle of the triangle is at 1/3, its full hole reaches to 1/2
    if (full > 0) best = std::max(best, std::min({(edge - b.x) * height.x, (edge - b.y) * height.y, (edge - b.z) * height.z}) * scale);
    if (b.x < 0.5f && b.y < 0.5f && b.z < 0.5f) break;
    const int k = b.x >= 0.5f ? 0 : b.y >= 0.5f ? 1 : 2;
    b = b * 2, b[k] -= 1, scale *= 0.5f;
  }
  return best;
}

}  // namespace mb
