// The tools that the in-house effects share.
#include "effects.h"

#include <atomic>
#include <cstdio>
#include <thread>

#include "../platform/platform.h"
#include "builder.h"
#include "vdb.h"

namespace mb {

// ---------- noise
static uint32_t mixed(int x, int y, int z, uint32_t seed) {
  uint32_t h = seed * 0x9E3779B1u ^ uint32_t(x) * 0x85EBCA77u ^ uint32_t(y) * 0xC2B2AE3Du ^ uint32_t(z) * 0x27D4EB2Fu;
  h ^= h >> 15, h *= 0x2C1B3C6Du, h ^= h >> 12, h *= 0x297A2D39u;
  return h ^ h >> 15;
}
double smoothNoise(const P3& p, uint32_t seed) {
  const double fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
  const int x = int(fx), y = int(fy), z = int(fz);
  auto ease = [](double t) { return t * t * t * (t * (t * 6 - 15) + 10); };
  const double u = ease(p.x - fx), v = ease(p.y - fy), w = ease(p.z - fz);
  auto at = [&](int a, int b, int c) { return double(mixed(x + a, y + b, z + c, seed)) * 0x1.0p-32; };
  auto mix = [](double a, double b, double t) { return a + (b - a) * t; };
  return mix(mix(mix(at(0, 0, 0), at(1, 0, 0), u), mix(at(0, 1, 0), at(1, 1, 0), u), v), mix(mix(at(0, 0, 1), at(1, 0, 1), u), mix(at(0, 1, 1), at(1, 1, 1), u), v), w);
}
double cloudNoise(const P3& p, uint32_t seed) {
  const double a = smoothNoise(p, seed), b = smoothNoise(p * 2.03, seed + 1), c = smoothNoise(p * 4.11, seed + 2);
  return (a * 4 + b * 2 + c) / 7;
}

// Every corner of the grid has a direction in which it rises (Perlin).
double slopeNoise(const P3& p, uint32_t seed) {
  static const double d[12][3] = {{1, 1, 0}, {-1, 1, 0}, {1, -1, 0}, {-1, -1, 0}, {1, 0, 1}, {-1, 0, 1}, {1, 0, -1}, {-1, 0, -1}, {0, 1, 1}, {0, -1, 1}, {0, 1, -1}, {0, -1, -1}};
  const double fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z), a = p.x - fx, b = p.y - fy, c = p.z - fz;
  const int x = int(fx), y = int(fy), z = int(fz);
  auto ease = [](double t) { return t * t * t * (t * (t * 6 - 15) + 10); };
  auto at = [&](int i, int j, int k) {
    const double* g = d[mixed(x + i, y + j, z + k, seed) % 12];
    return g[0] * (a - i) + g[1] * (b - j) + g[2] * (c - k);
  };
  auto mix = [](double m, double n, double t) { return m + (n - m) * t; };
  const double u = ease(a), v = ease(b), w = ease(c);
  return mix(mix(mix(at(0, 0, 0), at(1, 0, 0), u), mix(at(0, 1, 0), at(1, 1, 0), u), v), mix(mix(at(0, 0, 1), at(1, 0, 1), u), mix(at(0, 1, 1), at(1, 1, 1), u), v), w);
}

void onAllCores(int n, const std::function<void(int)>& f) {
  const int threads = std::min(n, qv::cpuCount());
  if (threads <= 1) {
    for (int i = 0; i < n; i++) f(i);
    return;
  }
  std::atomic<int> next{0};
  const bool polite = qv::givesWay();
  std::vector<std::thread> all;
  for (int t = 0; t < threads; t++)
    all.emplace_back([&] {
      if (polite) qv::giveWay();
      for (int i; (i = next++) < n;) f(i);
    });
  for (auto& t : all) t.join();
}

// ---------- distances
// Squared distances to the nearest cell that is 0, along one line of cells (Felzenszwalb and Huttenlocher).
static void nearestInRow(const std::vector<float>& f, std::vector<float>& out, std::vector<int>& v, std::vector<double>& z, int n) {
  int k = 0;
  v[0] = 0, z[0] = -1e30, z[1] = 1e30;
  for (int q = 1; q < n; q++) {
    auto meet = [&](int p) { return ((double(f[size_t(q)]) + double(q) * q) - (double(f[size_t(p)]) + double(p) * p)) / (2.0 * (q - p)); };
    double s = meet(v[size_t(k)]);
    while (k > 0 && s <= z[size_t(k)]) s = meet(v[size_t(--k)]);
    v[size_t(++k)] = q, z[size_t(k)] = s, z[size_t(k) + 1] = 1e30;
  }
  for (int q = 0, i = 0; q < n; q++) {
    while (z[size_t(i) + 1] < q) i++;
    const double d = q - v[size_t(i)];
    out[size_t(q)] = float(std::min(1e12, d * d + double(f[size_t(v[size_t(i)])])));
  }
}
void distances(std::vector<float>& f, const int n[3]) {
  const size_t step[3] = {size_t(n[1]) * size_t(n[2]), size_t(n[2]), 1};
  const size_t most = size_t(std::max({n[0], n[1], n[2]}));
  // Along each axis in turn.
  for (int a = 0; a < 3; a++) {
    const int b = a == 0 ? 1 : 0, c = a == 2 ? 1 : 2;
    onAllCores(n[b], [&](int i) {
      std::vector<float> row(most), done(most);
      std::vector<int> v(most);
      std::vector<double> z(most + 1);
      for (int j = 0; j < n[c]; j++) {
        float* p = &f[size_t(i) * step[b] + size_t(j) * step[c]];
        for (int k = 0; k < n[a]; k++) row[size_t(k)] = p[size_t(k) * step[a]];
        nearestInRow(row, done, v, z, n[a]);
        for (int k = 0; k < n[a]; k++) p[size_t(k) * step[a]] = done[size_t(k)];
      }
    });
  }
  for (float& x : f) x = std::sqrt(x);
}

// ---------- painted weights
std::shared_ptr<const WeightMap> WeightMap::read(const std::string& text, std::string& err) {
  auto m = std::make_shared<WeightMap>();
  const size_t colon = text.find(':');
  int used = 0;
  err = "the painted weights can't be read";
  if (colon == std::string::npos || std::sscanf(text.c_str(), "%lf,%lf,%lf,%lf,%d,%d,%d%n", &m->lo_[0], &m->lo_[1], &m->lo_[2], &m->cell_, &m->n_[0], &m->n_[1], &m->n_[2], &used) != 7 || size_t(used) != colon) return nullptr;
  for (int a = 0; a < 3; a++)
    if (m->n_[a] < 2 || m->n_[a] > 512 || !std::isfinite(m->lo_[a])) return nullptr;
  if (!(m->cell_ > 0) || !std::isfinite(m->cell_)) return nullptr;
  const size_t layer = size_t(m->n_[1]) * size_t(m->n_[2]);
  m->v_.assign(size_t(m->n_[0]) * layer, 0);
  size_t from = colon + 1;
  for (size_t x = 0; x < size_t(m->n_[0]) && from <= text.size(); x++) {
    const size_t to = std::min(text.find('.', from), text.size());
    std::vector<uint8_t> bytes;
    uint32_t have = 0;
    int bits = 0;
    for (size_t i = from; i < to && text[i] != '='; i++) {
      const char c = text[i];
      const int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
      if (v < 0) return nullptr;
      have = (have << 6 | uint32_t(v)) & 0xffffff, bits += 6;
      if (bits >= 8) bits -= 8, bytes.push_back(uint8_t(have >> bits));
    }
    size_t at = 0;
    for (size_t i = 0; i < bytes.size();) {
      const int c = bytes[i++];
      size_t n = c >= 128 ? size_t(c - 127) : size_t(c) + 1;
      if (c >= 64 && c < 128) {
        if (i >= bytes.size()) return nullptr;
        n = (size_t(c - 64) << 8 | bytes[i++]) + 1;
      }
      if (at + n > layer || (c >= 128 && i + n > bytes.size())) return nullptr;
      if (c >= 128) std::copy_n(bytes.begin() + std::ptrdiff_t(i), n, m->v_.begin() + std::ptrdiff_t(x * layer + at)), i += n;
      at += n;
    }
    from = to + 1;
  }
  err.clear();
  return m;
}
double WeightMap::at(const P3& p) const {
  int i[3];
  double f[3];
  for (int a = 0; a < 3; a++) {
    const double g = (p[a] - lo_[a]) / cell_;
    if (!(g >= -1 && g <= n_[a])) return 0;
    const double c = std::clamp(g, 0.0, n_[a] - 1.0);
    i[a] = std::min(int(c), n_[a] - 2), f[a] = c - i[a];
  }
  double sum = 0;
  for (int c = 0; c < 8; c++) {
    const int x = c & 1, y = c >> 1 & 1, z = c >> 2;
    sum += (x ? f[0] : 1 - f[0]) * (y ? f[1] : 1 - f[1]) * (z ? f[2] : 1 - f[2]) * v_[(size_t(i[0] + x) * size_t(n_[1]) + size_t(i[1] + y)) * size_t(n_[2]) + size_t(i[2] + z)];
  }
  return sum / 255;
}

// ---------- the surface of the fractal
Cells::Cells(const double l[3], const double h[3]) {
  const double side = std::max({h[0] - l[0], h[1] - l[1], h[2] - l[2], 1e-9});
  cell = side / 128;
  for (int a = 0; a < 3; a++) lo[a] = l[a], hi[a] = h[a], n[a] = std::max(1, int(std::ceil((h[a] - l[a]) / cell - 1e-6))) + 2, first[a] = l[a] - 0.5 * cell;
  in.assign(size_t(n[0]) * size_t(n[1]) * size_t(n[2]), 0);
}
Cells::Cells(const double l[3], const double h[3], const Filled& filled) : Cells(l, h) {
  onAllCores(n[0], [&](int x) {
    if (x == 0 || x == n[0] - 1) return;
    for (int y = 1; y < n[1] - 1; y++)
      for (int z = 1; z < n[2] - 1; z++) {
        const P3 q = middle(x, y, z);
        const double p[3] = {q.x, q.y, q.z};
        in[at(x, y, z)] = filled(p);
      }
  });
}
bool Cells::has(const P3& p) const {
  int i[3];
  for (int a = 0; a < 3; a++) {
    const double g = std::floor((p[a] - first[a]) / cell + 0.5);
    if (!(g >= 0 && g < n[a])) return false;
    i[a] = int(g);
  }
  return in[at(i[0], i[1], i[2])];
}
bool Cells::centre(P3& c) const {
  double sum[3] = {}, all = 0;
  for (int x = 0; x < n[0]; x++)
    for (int y = 0; y < n[1]; y++)
      for (int z = 0; z < n[2]; z++)
        if (in[at(x, y, z)]) sum[0] += x, sum[1] += y, sum[2] += z, all++;
  if (all <= 0) return false;
  for (int a = 0; a < 3; a++) c[a] = first[a] + sum[a] / all * cell;
  return true;
}
Surroundings::Surroundings(const Cells& cells) {
  cell_ = cells.cell;
  for (int a = 0; a < 3; a++) n_[a] = cells.n[a], lo_[a] = cells.first[a];
  empty_ = !cells.centre(centre_);
  std::vector<float> in(cells.in.size());  // from the outside, 0 there
  d_.resize(cells.in.size());              // from the fractal, 0 in it
  for (size_t i = 0; i < in.size(); i++) in[i] = cells.in[i] ? 1e12f : 0, d_[i] = cells.in[i] ? 0 : 1e12f;
  if (empty_) return;
  distances(in, n_), distances(d_, n_);
  // The surface lies half way between a filled and an empty cell.
  for (size_t i = 0; i < in.size(); i++) d_[i] = in[i] > 0 ? 0.5f - in[i] : d_[i] - 0.5f;
}
double Surroundings::distance(const P3& p) const {
  int i[3];
  double f[3], beyond = 0;
  for (int a = 0; a < 3; a++) {
    const double g = (p[a] - lo_[a]) / cell_, c = std::clamp(g, 0.0, n_[a] - 1.0);
    beyond += (g - c) * (g - c);
    i[a] = std::min(int(c), n_[a] - 2), f[a] = c - i[a];
  }
  double sum = 0;
  for (int c = 0; c < 8; c++) {
    const int x = c & 1, y = c >> 1 & 1, z = c >> 2;
    sum += (x ? f[0] : 1 - f[0]) * (y ? f[1] : 1 - f[1]) * (z ? f[2] : 1 - f[2]) * double(d_[at(i[0] + x, i[1] + y, i[2] + z)]);
  }
  return (sum + std::sqrt(beyond)) * cell_;
}
P3 Surroundings::outward(const P3& p, double reach) const {
  P3 g;
  for (int a = 0; a < 3; a++) {
    P3 q = p, r = p;
    q[a] += reach, r[a] -= reach;
    g[a] = distance(q) - distance(r);
  }
  return unit(g);
}
P3 Surroundings::onSurface(P3 p) const {
  for (int i = 0; i < 24; i++) {
    const double d = distance(p);
    if (std::fabs(d) < 0.25 * cell_) break;
    p = p - outward(p, cell_) * (d * 0.9);
  }
  return p;
}
void Surroundings::findSkin() const {
  if (!skin_.empty() || empty_) return;
  for (size_t i = 0; i < d_.size(); i++)
    if (d_[i] > 0 && d_[i] < 0.6f) skin_.push_back(uint32_t(i));
}
bool Surroundings::pick(Dice d, const Weights& w, P3& p) const {
  findSkin();
  if (skin_.empty()) return false;
  auto place = [&](size_t k) {
    const size_t i = skin_[k];
    return P3{lo_[0] + double(i / (size_t(n_[1]) * size_t(n_[2]))) * cell_, lo_[1] + double(i / size_t(n_[2]) % size_t(n_[1])) * cell_, lo_[2] + double(i % size_t(n_[2])) * cell_};
  };
  // Looks at the fractal from all sides until the weight of a place wins. Where a look meets the surface changes only
  // as much as the surface does, and each source depends only on the paint where it looked.
  const P3 half{(n_[0] - 1) * cell_ / 2, (n_[1] - 1) * cell_ / 2, (n_[2] - 1) * cell_ / 2}, middle = P3{lo_[0], lo_[1], lo_[2]} + half;
  const double far = length(half);
  auto onBall = [&] {
    const double z = d.between(-1, 1), turn = d.between(0, 6.283185307179586), r = std::sqrt(std::max(0.0, 1 - z * z));
    return middle + P3{r * std::cos(turn), r * std::sin(turn), z} * far;
  };
  for (int tries = 0; tries < 800; tries++) {
    const P3 a = onBall(), b = onBall(), way = unit(b - a);
    const double luck = d.next(), end = length(b - a);
    for (double t = 0; t < end;) {
      const P3 q = a + way * t;
      const double away = distance(q);
      if (away > 0.3 * cell_) {
        t += std::max(away * 0.9, 0.25 * cell_);
        continue;
      }
      if (const double v = w.at(q); v > 0.004 && luck < v) return p = onSurface(q), true;
      break;
    }
  }
  // Very little is painted.
  std::vector<double> sum(skin_.size());
  double all = 0;
  for (size_t k = 0; k < skin_.size(); k++) {
    const double v = w.at(place(k));
    sum[k] = all += v > 0.004 ? v : 0;
  }
  if (all <= 0) return false;
  const double want = d.next() * all;
  p = onSurface(place(std::min(size_t(std::upper_bound(sum.begin(), sum.end(), want) - sum.begin()), skin_.size() - 1)));
  return true;
}
void Surroundings::findEnds(int axis, int sign) const {
  const int key = (axis + 1) * sign, b = (axis + 1) % 3, c = (axis + 2) % 3;
  if (endsOf_ == key) return;
  endsOf_ = key;
  ends_.assign(size_t(n_[b]) * size_t(n_[c]), -1e9f);
  int i[3];
  for (i[b] = 0; i[b] < n_[b]; i[b]++)
    for (i[c] = 0; i[c] < n_[c]; i[c]++)
      for (int k = 0; k < n_[axis]; k++) {
        i[axis] = sign > 0 ? n_[axis] - 1 - k : k;
        if (d_[at(i[0], i[1], i[2])] > 0) continue;
        // Between the last filled cell and the empty one after it.
        ends_[size_t(i[b]) * size_t(n_[c]) + size_t(i[c])] = float(sign * i[axis]) + 0.5f;
        break;
      }
}
double Surroundings::farthest(int axis, int sign, P3& p, double gather) const {
  findEnds(axis, sign);
  const int b = (axis + 1) % 3, c = (axis + 2) % 3;
  double u = (p[b] - lo_[b]) / cell_, v = (p[c] - lo_[c]) / cell_, best = 1e300, bu = u, bv = v;
  auto end = [&](int i, int j) { return double(ends_[size_t(i) * size_t(n_[c]) + size_t(j)]); };
  for (int i = 0; i < n_[b]; i++)
    for (int j = 0; j < n_[c]; j++)
      if (const double d = (i - u) * (i - u) + (j - v) * (j - v); d < best && end(i, j) > -1e8) best = d, bu = i, bv = j;
  if (best < 0.5) bu = u, bv = v;  // it is above the fractal already
  u = bu, v = bv;
  // Liquid gathers where the fractal hangs lowest. A weighted mean instead of the lowest cell itself, so that it moves smoothly.
  const double r = std::max(gather, 1.5);
  double top = -1e9, su = 0, sv = 0, sh = 0, sw = 0;
  const int i0 = std::max(0, int(u - r)), i1 = std::min(n_[b] - 1, int(u + r) + 1), j0 = std::max(0, int(v - r)), j1 = std::min(n_[c] - 1, int(v + r) + 1);
  for (int pass = 0; pass < 2; pass++)
    for (int i = i0; i <= i1; i++)
      for (int j = j0; j <= j1; j++) {
        const double q = ((i - u) * (i - u) + (j - v) * (j - v)) / (r * r), h = end(i, j);
        if (q >= 1 || h < -1e8) continue;
        const double score = h - 6 * q;
        if (pass == 0) top = std::max(top, score);
        else if (const double w = std::exp((score - top) * 0.8) * (1 - q); w > 1e-9) su += w * i, sv += w * j, sh += w * h, sw += w;
      }
  if (sw > 0) u = su / sw, v = sv / sw;
  p[b] = lo_[b] + u * cell_, p[c] = lo_[c] + v * cell_;
  p[axis] = lo_[axis] + sign * (sw > 0 ? sh / sw : 0) * cell_;
  return p[axis];
}

// ---------- the lasting shape
std::vector<int> LastingShape::framesOf(int from, int to) {
  constexpr int kMost = 16;
  std::vector<int> out;
  const int n = int(std::min<int64_t>(kMost, int64_t(to) - from + 1));
  for (int i = 0; i < n; i++) out.push_back(n < 2 ? from : from + int(std::lround(double(int64_t(to) - from) * i / (n - 1))));
  return out;
}
std::shared_ptr<const LastingShape> LastingShape::of(int from, int to, const std::function<Cells(int)>& look) {
  auto out = std::make_shared<LastingShape>();
  std::vector<Cells> all;
  for (const int f : framesOf(from, to)) {
    Cells c = look(f);
    P3 centre;
    if (!c.centre(centre)) continue;
    all.push_back(std::move(c)), out->centres_.push_back({f, centre});
  }
  if (all.empty()) return nullptr;
  const Cells& one = all[0];
  if (std::all_of(all.begin(), all.end(), [&](const Cells& c) { return c.cell == one.cell && std::equal(c.first, c.first + 3, one.first) && c.in == one.in; })) return nullptr;
  P3 middle;
  for (const auto& c : out->centres_) middle = middle + c.second * (1.0 / double(all.size()));
  // Laid over each other by their centres, so that something that walks away is still one shape.
  double lo[3] = {1e300, 1e300, 1e300}, hi[3] = {-1e300, -1e300, -1e300};
  for (size_t i = 0; i < all.size(); i++)
    for (int a = 0; a < 3; a++) {
      const double by = middle[a] - out->centres_[i].second[a];
      lo[a] = std::min(lo[a], all[i].lo[a] + by), hi[a] = std::max(hi[a], all[i].hi[a] + by);
    }
  Cells mean(lo, hi);
  std::vector<float> sum(mean.in.size(), 0);
  onAllCores(mean.n[0], [&](int x) {
    for (int y = 0; y < mean.n[1]; y++)
      for (int z = 0; z < mean.n[2]; z++) {
        float& s = sum[mean.at(x, y, z)];
        for (size_t i = 0; i < all.size(); i++) s += all[i].has(mean.middle(x, y, z) - middle + out->centres_[i].second);
      }
  });
  // Without the grain of single frames.
  const size_t step[3] = {size_t(mean.n[1]) * size_t(mean.n[2]), size_t(mean.n[2]), 1};
  for (int round = 0; round < 2; round++)
    for (int a = 0; a < 3; a++) {
      const std::vector<float> was = sum;
      onAllCores(mean.n[0], [&](int x) {
        for (int y = 0; y < mean.n[1]; y++)
          for (int z = 0; z < mean.n[2]; z++) {
            const int at[3] = {x, y, z};
            const size_t i = mean.at(x, y, z);
            sum[i] = (was[at[a] ? i - step[a] : i] + 2 * was[i] + was[at[a] + 1 < mean.n[a] ? i + step[a] : i]) / 4;
          }
      });
    }
  // Filled where the fractal is half of the time, or half as often as in its most lasting place.
  const float enough = std::min(0.5f * float(all.size()), 0.5f * *std::max_element(sum.begin(), sum.end()));
  for (size_t i = 0; i < sum.size(); i++) mean.in[i] = sum[i] > enough;
  out->shape = Surroundings(mean);
  if (out->shape.empty()) return nullptr;
  out->centre = middle;
  return out;
}
P3 LastingShape::centreAt(double f) const {
  if (f <= centres_.front().first) return centres_.front().second;
  for (size_t i = 1; i < centres_.size(); i++)
    if (f <= centres_[i].first) {
      const double t = (f - centres_[i - 1].first) / (centres_[i].first - centres_[i - 1].first);
      return centres_[i - 1].second * (1 - t) + centres_[i].second * t;
    }
  return centres_.back().second;
}
double LastingShape::toSurface(const Surroundings& now, const P3& p, const P3& n, double most, double& there) {
  double s = 0;
  for (int i = 0; i < 12; i++) s = std::clamp(s - 0.8 * now.distance(p + n * s), -most, most);
  // Deep inside it is out of sight, but not gone.
  there = 1 - smoothStep((now.distance(p + n * s) / now.cell() - 4) / 8);
  return s;
}
P3 LastingShape::settle(const Surroundings& now, const P3& p, double& there) const {
  const P3 n = unit(shape.outward(p, 5 * shape.cell()) + shape.outward(p, 2 * shape.cell()) * 0.5), q = p + now.centre() - centre;
  return q + n * toSurface(now, q, n, 24 * now.cell(), there);
}

// ---------- the grid
void SparseBlocks::markBox(const double lo[3], const double hi[3], double voxel) {
  for (int c = 0; c < 8; c++) {
    const int x = int(std::lround((c & 1 ? hi : lo)[0] / voxel)), y = int(std::lround((c & 2 ? hi : lo)[1] / voxel)), z = int(std::lround((c & 4 ? hi : lo)[2] / voxel));
    in(blocks, x >> 3, y >> 3, z >> 3), marks_.push_back({x, y, z});
  }
}
// Into the tree of an OpenVDB file: blocks in the order of the file, grouped by node.
void SparseBlocks::write(bool half, int zipLevel, GridOutput& out) const {
  std::map<std::array<int, 6>, const std::array<float, 512>*> sorted;  // root (4096), node (128), block (8)
  std::map<std::array<int, 6>, std::array<int, 3>> origins;
  for (const auto& [k, block] : blocks) {
    const int o[3] = {k[0] * 8, k[1] * 8, k[2] * 8};
    const std::array<int, 6> place{o[0] >> 12, o[1] >> 12, o[2] >> 12, ((o[0] >> 7 & 31) << 10) | ((o[1] >> 7 & 31) << 5) | (o[2] >> 7 & 31), ((o[0] >> 3 & 15) << 8) | ((o[1] >> 3 & 15) << 4) | (o[2] >> 3 & 15), 0};
    sorted[place] = block.get();
    origins[place] = {o[0], o[1], o[2]};
  }
  ZipCompressor zip(std::max(zipLevel, 1));
  std::vector<uint8_t> bytes;
  std::vector<uint16_t> scratch;
  std::array<int, 4> node{};
  out.buffers.configure(false, UINT64_MAX, "", "");
  for (const auto& [place, block] : sorted) {
    const std::array<int, 3>& o = origins[place];
    LeafMask mask{};
    float values[512];
    uint32_t n = 0;
    for (int i = 0; i < 512; i++) {
      const std::array<int, 3> at{o[0] + (i >> 6), o[1] + (i >> 3 & 7), o[2] + (i & 7)};
      const float v = std::min((*block)[size_t(i)], 60000.f);  // the largest a 16-bit number can be is 65504
      if (v <= 1e-3f && std::find(marks_.begin(), marks_.end(), at) == marks_.end()) continue;
      mask.w[i >> 6] |= uint64_t(1) << (i & 63);
      values[n++] = v;
      out.stats.addValue(v, 1);
      out.stats.addBox(at[0], at[1], at[2], at[0], at[1], at[2]);
    }
    if (!n) continue;
    if (const std::array<int, 4> here{place[0], place[1], place[2], place[3]}; out.nodes.empty() || here != node) {
      node = here;
      Node4Topo t{};
      for (int k = 0; k < 3; k++) t.origin[k] = o[size_t(k)] & ~127;
      out.nodes.push_back(std::move(t));
      out.stats.nodes4++;
    }
    Node4Topo& t = out.nodes.back();
    t.childMask[place[4] >> 6] |= uint64_t(1) << (place[4] & 63);
    t.leafMasks.push_back(mask);
    bytes.assign(reinterpret_cast<const uint8_t*>(mask.w), reinterpret_cast<const uint8_t*>(mask.w) + 64);
    bytes.push_back(0);
    encodeValues(values, n, half, zipLevel > 0 ? &zip : nullptr, bytes, scratch);
    out.buffers.append(bytes.data(), bytes.size());
    out.stats.leaves++, out.stats.activeVoxels += n;
  }
}

}  // namespace mb
