// Decides when drops leave and how far they have come, finds the way of each source over the surface and
// down from it, and draws the liquid along that way so that it flows out of the fractal.
#include "drip.h"

#include "builder.h"

namespace mb {

std::vector<Drop> dropsAt(const Track<DripSettings>& track, int frame, int first, int last) {
  std::vector<Drop> out;
  const DripSettings& now = track.at(frame);
  if (!now.on || now.points <= 0) return out;
  // Without a part it has been dripping forever, so that the first frame already shows it.
  const double begin = now.part ? now.from : -1e300, finish = now.part ? now.to : 1e300;
  if (now.part && (frame < now.from || frame > now.to)) return out;
  auto rate = [](const DripSettings& s) { return 1 / std::max(s.every, 0.25); };
  // With a part: how strong the flow is, from 0 to 1 and back.
  auto flow = [&](double f) {
    if (!now.part) return 1.0;
    const double ease = std::min(now.ease, (finish - begin) / 2);
    if (ease <= 0) return f >= begin && f <= finish ? 1.0 : 0.0;
    return smoothStep((f - begin + 1) / (ease + 1)) * smoothStep((finish - f + 1) / (ease + 1));
  };
  // In the last frames of a part all of it runs dry, also what is falling, so that nothing is left after it.
  double drying = 1;
  if (const double ease = std::min(now.ease, (finish - begin) / 2); now.part && ease > 0) drying = std::sqrt(smoothStep((finish - frame + 1) / (ease + 1)));
  // How many drops a source has let go by a frame.
  auto gone = [&](double f) {
    if (!track.moves()) return (f - first) * rate(now);
    const double i = f - track.first, n = double(track.sum.size()) - 1;
    if (i <= 0) return track.sum.front() + i * rate(track.of.front());
    if (i >= n) return track.sum.back() + (i - n) * rate(track.of.back());
    const size_t k = size_t(i);
    return track.sum[k] + (track.sum[k + 1] - track.sum[k]) * (i - double(k));
  };
  constexpr int kLongest = 4000;  // frames that a drop is followed
  const int sources = int(std::ceil(std::min(now.points, 1000.0) - 1e-9));
  (void)last;
  for (int i = 0; i < sources; i++) {
    Dice d(uint64_t(now.seed), uint64_t(i), 20);
    const double offset = d.next(), smaller = d.next();
    const double part = std::min(1.0, now.points - i);
    const double phase = gone(frame) + offset;
    // The one that is still growing.
    int64_t k = int64_t(std::floor(phase)) + 1;
    auto drop = [&](const DripSettings& s) {
      Drop o;
      o.source = i, o.index = k;
      o.width = float(s.size * (1 - std::clamp(s.vary, 0.0, 0.95) * smaller) * std::cbrt(part));
      o.stream = float(std::clamp(s.stream, 0.0, 1.0)), o.density = float(s.density);
      return o;
    };
    if (frame <= finish) {
      // The surface is wet as far as the first drop has come.
      const double strong = flow(frame), age = now.part ? frame - begin + 1 : 1e4;
      if (strong > 0.02) {
        Drop wet = drop(now);
        wet.index = -1, wet.size = float(std::sqrt(strong)), wet.fallen = float(std::min(4.0, now.speed * age + now.gravity * age * age / 2 + wet.width / 2));
        out.push_back(wet);
      }
      Drop o = drop(now);
      const double since = now.part ? std::min(1.0, (frame - begin) * rate(now)) : 1;  // the first one starts from nothing
      o.size = float(std::cbrt(std::clamp(std::min(phase - double(k - 1), since), 0.0, 1.0) * strong));
      if (o.size > 0.05f) out.push_back(o);
    }
    k--;
    double after = 0;  // how far the drop after this one is
    double p = phase;
    for (int f = frame, missed = 0; frame - f < kLongest; f--) {
      const double q = gone(f - 1) + offset;
      bool over = false;
      for (; double(k) >= q && double(k) <= p; k--) {
        const double born = f - 1 + (p > q ? (double(k) - q) / (p - q) : 0), age = frame - born;
        if (born < begin || born > finish) { over |= born < begin; after = 0; continue; }
        const DripSettings& s = track.at(int(std::lround(born)));
        const double fallen = s.speed * age + s.gravity * age * age / 2, left = 1 - s.dissolve * age;
        if (left > 0 && after <= 3.5 + now.extend) {
          Drop o = drop(s);
          o.size = float(std::cbrt(flow(born)) * drying), o.fallen = float(fallen), o.above = float(std::min(after, fallen)), o.left = float(left);
          o.narrow = float(std::clamp(std::sqrt((s.speed + 0.002) / (s.speed + 0.002 + s.gravity * age)), 0.35, 1.0));
          if (o.size > 0.05f) out.push_back(o);
          missed = 0;
        } else {
          missed++;
        }
        after = fallen;
      }
      p = q;
      if (over || (missed > 0 && (!track.moves() || missed > 40))) break;
    }
  }
  return out;
}

namespace {
// The way of the liquid from one source, as points a step apart.
struct Way {
  std::vector<P3> at;
  std::vector<float> near;   // how close to the surface each one is: 1 on it, 0 where it falls
  std::vector<float> there;  // less than 1: the fractal isn't there now, so nothing can flow. Empty: 1 everywhere
  double step = 1;
};

// Follows the surface along g until it hangs over, falls, and runs on where it lands.
Way flowFrom(P3 p, const P3& g, const Surroundings& surface, double end, double step, double bend, uint32_t noise, double hangs) {
  Way w;
  w.step = step;
  const double cell = surface.cell();
  const int most = int(6 * 128 * cell / step);
  P3 before = g;
  bool falls = false;
  int stuck = 0;
  double air = 0;  // how far it has fallen freely
  P3 left;         // where it began to fall
  auto add = [&](const P3& q, float near) { w.at.push_back(q), w.near.push_back(near); };
  add(p, 1);
  while (int(w.at.size()) < most && dot(p, g) < end) {
    if (!falls) {
      const P3 n = unit(surface.outward(p, 3 * cell) + surface.outward(p, 1.5 * cell) * 0.5);
      const double over = dot(n, g);
      P3 t = g - n * over;
      if (over > hangs || stuck > 30) {
        falls = true, air = 0, left = p;
        continue;
      }
      // On a flat top nothing says where to go: on, and outwards.
      if (length(t) < 0.35) t = t + before * 0.4 + (n - g * over) * 0.4;
      const P3 way = unit(unit(t) + before * 0.8);
      P3 q = p + way * step;
      for (int i = 0; i < 2; i++) q = q - surface.outward(q, cell) * std::clamp(surface.distance(q), -step, step);
      stuck = dot(q - p, g) < 0.05 * step ? stuck + 1 : std::max(0, stuck - 1);
      before = unit(q - p), p = q;
      add(p, 1);
    } else {
      // It winds a little on its way down, and turns from the slope into the fall.
      air += step;
      const double t = air / (128 * cell) * 3.2, side = bend * smoothStep(air / (32 * cell));
      const int a = std::fabs(g.x) > 0.5 ? 0 : std::fabs(g.y) > 0.5 ? 1 : 2;
      P3 q = left + g * air;
      q[(a + 1) % 3] += side * (2 * smoothNoise({t, 0.5, 0.5}, noise) - 1), q[(a + 2) % 3] += side * (2 * smoothNoise({t, 7.5, 0.5}, noise) - 1);
      p = q;
      add(p, float(1 - smoothStep(air / (4 * cell))));
      if (air > 5 * cell && surface.distance(p) < 0) falls = false, stuck = 0, before = g;
    }
  }
  return w;
}
// No corners where it leaves the surface.
void smoothWay(Way& w, int rounds) {
  for (int r = 0; r < rounds; r++) {
    P3 last = w.at.front();
    for (size_t i = 1; i + 1 < w.at.size(); i++) {
      const P3 was = w.at[i];
      w.at[i] = was * 0.5 + (last + w.at[i + 1]) * 0.25, last = was;
    }
  }
}
// Along a line of values, each the mean of its neighbours: `wide` points to both sides, three times, as smooth as a bell.
template <class T>
void soften(std::vector<T>& v, int wide) {
  const int n = int(v.size());
  wide = std::min(wide, n - 1);
  if (wide < 1) return;
  for (int round = 0; round < 3; round++) {
    std::vector<T> sum(size_t(n) + 1);
    for (int i = 0; i < n; i++) sum[size_t(i) + 1] = sum[size_t(i)] + v[size_t(i)];
    for (int i = 0; i < n; i++) {
      // The ends go on as they are.
      const int a = i - wide, b = i + wide;
      T all = sum[size_t(std::min(b, n - 1)) + 1] - sum[size_t(std::max(a, 0))];
      if (a < 0) all = all + v.front() * double(-a);
      if (b >= n) all = all + v.back() * double(b - n + 1);
      v[size_t(i)] = all * (1.0 / (2 * wide + 1));
    }
  }
}
// Moves a way that was found on the lasting shape to where the surface is in this frame. The way itself stays the same,
// so between two frames it only moves as much as the surface does.
void layOnto(Way& w, const Ground& ground, const DripSettings& s, double leaves, double side) {
  const Surroundings &now = ground.now, &shape = ground.shape();
  const double cell = now.cell(), most = 20 * cell;
  const size_t n = w.at.size();
  const P3 moved = now.centre() - ground.all->centre;
  std::vector<P3> by(n);
  std::vector<double> there(n, 1);
  // What fell off some frames ago isn't carried along with the fractal any more.
  auto age = [&](double far) { return s.gravity > 1e-9 ? (std::sqrt(s.speed * s.speed + 2 * s.gravity * far) - s.speed) / s.gravity : far / std::max(s.speed, 1e-6); };
  const P3 centre = ground.all->centreAt(ground.frame);
  P3 last;
  double had = 1;
  for (size_t k = 0; k < n; k++) {
    P3 carried = moved;
    if (const double at = double(k) * w.step; at > leaves) carried = carried + ground.all->centreAt(ground.frame - std::min(age(at / side) - age(leaves / side), 4000.0)) - centre;
    if (w.near[k] >= 1) {
      const P3 out = unit(shape.outward(w.at[k], 5 * cell) + shape.outward(w.at[k], 2 * cell));
      const double off = LastingShape::toSurface(now, w.at[k] + carried, out, most, had);
      last = out * off;
      had *= 1 - smoothStep((off / cell - 5) / 5);  // a fractal that grows this far over the liquid swallows it
    } else {
      last = last * std::exp(-w.step / (10 * cell));  // straight down again after a while
    }
    by[k] = carried + last, there[k] = had;
  }
  soften(by, int(3 * cell / w.step)), soften(there, int(4 * cell / w.step));
  w.there.resize(n);
  for (size_t k = 0; k < n; k++) {
    w.at[k] = w.at[k] + by[k], w.there[k] = float(there[k]);
    w.near[k] = float(1 - smoothStep(now.distance(w.at[k]) / (4 * cell)));
  }
}
}  // namespace

void drawDrops(const DripSettings& s, const std::vector<Drop>& drops, const double lo[3], const double hi[3], Canvas3& out, const Ground& ground) {
  const Surroundings &surface = ground.now, &shape = ground.shape();  // the ways are found on the lasting shape
  const double side = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2], 1e-9}), voxel = out.voxel > 0 ? out.voxel : side / std::clamp(s.detail, 32, 2048);
  const int a = std::clamp(s.axis, 0, 2), b = (a + 1) % 3, c = (a + 2) % 3, sign = s.up ? 1 : -1;
  const double extra = std::max(0.0, s.extend) * side, end = sign > 0 ? hi[a] + extra : extra - lo[a];  // along the way down
  P3 g;
  g[a] = sign;
  out.voxel = voxel;
  SparseBlocks& grid = out.blocks;

  struct Source {
    int number = 0;
    std::vector<const Drop*> drops;
  };
  std::vector<Source> list;
  if (!surface.empty()) {
    std::map<int, Source> all;
    for (const Drop& d : drops) all[d.source].drops.push_back(&d), all[d.source].number = d.source;
    for (auto& [i, q] : all) list.push_back(std::move(q));
    // What the threads ask for is worked out before they start.
    P3 any{lo[0], lo[1], lo[2]};
    if (s.weights) shape.pick(Dice(1, 1, 1), s.weights, any);
    else shape.farthest(a, sign, any, 2);
  }

  struct Layer {
    double r = 0, left = 0, density = 0, volume = 0;
    double most = 0, from = 0;  // the largest drop here, and where its middle is
    int64_t drop = 0;
  };
  struct Near {
    std::array<float, 512> d;     // to the liquid, in the units of the file
    std::array<int32_t, 512> at;  // the layer it belongs to
  };
  std::vector<SparseBlocks::Blocks> parts(list.size());
  onAllCores(int(list.size()), [&](int n) {
    const Source& q = list[size_t(n)];
    const uint32_t noise = uint32_t(s.seed) * 7919u + uint32_t(q.number) * 104729u;
    Dice d(uint64_t(s.seed), uint64_t(q.number), 21);
    const double across = 0.5 * std::sqrt(d.next()) * std::clamp(s.spread, 0.0, 1.0), turn = d.between(0, 6.283185307179586), hangs = d.between(0.25, 0.6);
    const double step = std::max(voxel, 0.25 * surface.cell()), bend = std::max(0.0, s.wobble) * side * 0.12;
    P3 p;
    if (s.weights) {
      if (!shape.pick(Dice(uint64_t(s.seed), uint64_t(q.number), 22), s.weights, p)) return;
    } else {
      p[b] = (lo[b] + hi[b]) / 2 + across * std::cos(turn) * (hi[b] - lo[b]);
      p[c] = (lo[c] + hi[c]) / 2 + across * std::sin(turn) * (hi[c] - lo[c]);
      // All from one point: from the farthest of the whole fractal. Many: each from the farthest near it.
      const double wide = 1 - std::clamp(s.spread, 0.0, 1.0);
      shape.farthest(a, sign, p, 128 * (0.05 + 0.65 * wide * wide));
      p = shape.onSurface(p);
      // Up along the surface, to where the liquid comes from.
      P3 before = g * -1.0;
      for (double gone = 0, h = 0.75 * shape.cell(); gone < s.run * side; gone += h) {
        const P3 m = shape.outward(p, 3 * shape.cell());
        const double over = dot(m, g);
        if (over < -0.8) break;
        P3 t = m * over - g;
        if (length(t) < 0.35) t = t + before * 0.6 + P3{p.x - (lo[0] + hi[0]) / 2, p.y - (lo[1] + hi[1]) / 2, p.z - (lo[2] + hi[2]) / 2} * (0.6 / side);
        P3 to = p + unit(unit(t) + before * 0.5) * h;
        for (int i = 0; i < 2; i++) to = to - shape.outward(to, shape.cell()) * std::clamp(shape.distance(to), -h, h);
        before = unit(to - p), p = to;
      }
    }
    Way way = flowFrom(p, g, shape, end, step, bend, noise, hangs);
    smoothWay(way, 6);
    const int64_t count = int64_t(way.at.size());
    if (count < 4) return;
    double leaves = 0;  // where it begins to fall
    while (leaves + step < double(count) * step && way.near[size_t(leaves / step) + 1] >= 1) leaves += step;
    if (ground.all) layOnto(way, ground, s, leaves, side);
    double widest = 0;
    for (const Drop* o : q.drops) widest = std::max(widest, double(o->width) * side / 2);

    // How thick the liquid is along its way. Where a drop, its trail and the wet surface overlap they run into
    // each other: the volumes add up, so the outline stays smooth instead of showing where one ends.
    std::vector<Layer> layers{size_t(count)};
    auto put = [&](int64_t k, double r, const Drop& o, double centre) {
      if (k < 0 || k >= count) return;
      if (!way.there.empty()) r *= way.there[size_t(k)];
      if (r <= 0) return;
      Layer& l = layers[size_t(k)];
      const double w = r * r * r, all = l.volume + w;
      l.left = (l.left * l.volume + o.left * w) / all, l.density = (l.density * l.volume + o.density * w) / all;
      if (r > l.most) l.most = r, l.from = centre, l.drop = o.index;
      l.volume = all, l.r = std::cbrt(all);
    };
    // From the round of a drop into its trail: as curved as a ball at first, then ever thinner. x: in radii.
    auto shoulder = [](double x) { return 1 / ((1 + x * x / 4) * (1 + x * x / 4)); };
    for (const Drop* one : q.drops) {
      const Drop& o = *one;
      const double thin = 1 - 0.45 * o.stream, full = o.width * side / 2 * thin, r = full * o.size * std::cbrt(std::max(0.05, double(o.left)));
      if (o.index < 0) {
        // The wet trail: thin and pointed where it begins, thicker towards the edge it hangs from, and drawn out into a neck there.
        const double film = full * o.size * (0.42 + 0.3 * o.stream), front = o.fallen * side, neck = full * (3 + 4 * o.stream);
        for (int64_t k = 0; double(k) * step <= std::min(front, leaves + neck); k++) {
          const double u = double(k) * step;
          const double begins = smoothStep((u + 0.3 * full) / std::max(0.55 * leaves, 2.5 * full)), tip = std::sqrt(std::clamp((front - u) / full, 0.0, 1.0));
          const double hanging = u <= leaves ? 0.75 + 0.45 * smoothStep(1 - (leaves - u) / (3 * full)) : 1.2 * std::pow(1 - (u - leaves) / neck, 1.6);
          put(k, film * begins * tip * hanging, o, u);
        }
        continue;
      }
      // Behind a drop a pointed tail; in a stream a thread as long as the gap to the next drop, which swells into both.
      const double centre = o.fallen * side, joined = smoothStep((o.stream - 0.7) / 0.3);
      const double gap = (o.fallen - o.above) * side, own = std::min(5.5 * r, centre), tail = o.fallen <= 0 ? r : std::max(own * (1 - o.stream), gap * o.stream + r * joined);
      const double thread = o.fallen <= 0 ? 0 : r * std::min(1.0, 2.5 * o.stream) * (0.16 + 0.74 * o.stream * o.stream) * (o.narrow + (1 - o.narrow) * 0.4 * o.stream);
      const double back = std::max(tail, own), ahead = r * (1 + 2.5 * joined);
      for (int64_t k = int64_t(std::ceil((centre - back) / step)); double(k) * step <= centre + ahead; k++) {
        const double x = (double(k) * step - centre) / std::max(r, 1e-12), ball = std::sqrt(std::max(0.0, 1 - x * x));
        double wide;
        if (x > 0) {
          wide = r * (ball + (shoulder(x) * smoothStep((1 - x * r / ahead) * 1.6) - ball) * joined);
        } else if (o.fallen <= 0) {
          wide = r * ball;
        } else {
          const double drawn = shoulder(x) * smoothStep((1 + x * r / std::max(own, 1e-12)) * 1.6);
          const double ends = std::max((tail > own ? tail / 3 : tail / 1.6) * (1 - joined) + 0.8 * r * joined, 1e-12), even = thread * smoothStep((tail + x * r) / ends);
          wide = std::max(even + (r - even) * drawn, r * ball * (own < r ? 1 : 0));
        }
        put(k, wide, o, centre);
      }
    }

    // The distance to the liquid around its way, piece by piece.
    std::map<std::array<int, 3>, std::unique_ptr<Near>> field;
    auto thick = [&](int64_t k) { return std::max(layers[size_t(k)].r, 0.7 * voxel); };
    for (int64_t k = 0; k + 1 < count;) {
      if (layers[size_t(k)].r <= 0) {
        k++;
        continue;
      }
      int64_t to = k + 1;
      const int64_t far = std::clamp<int64_t>(int64_t(0.3 * layers[size_t(k)].r / step), 1, 8);
      while (to < count - 1 && to - k < far && layers[size_t(to)].r > 0) to++;
      const P3 A = way.at[size_t(k)] * (1 / voxel), B = way.at[size_t(to)] * (1 / voxel), ab = B - A;
      const double l2 = std::max(dot(ab, ab), 1e-12), ra = thick(k) / voxel, rb = (layers[size_t(to)].r > 0 ? thick(to) : thick(k)) / voxel;
      const double reach = std::max(ra, rb) * (1 + std::clamp(s.rough, 0.0, 1.0) + 1.1 * std::max(way.near[size_t(k)], way.near[size_t(to)])) + 2;
      int v0[3], v1[3];
      for (int i = 0; i < 3; i++) v0[i] = int(std::floor(std::min(A[i], B[i]) - reach)), v1[i] = int(std::ceil(std::max(A[i], B[i]) + reach));
      for (int x = v0[0]; x <= v1[0]; x++)
        for (int y = v0[1]; y <= v1[1]; y++) {
          Near* block = nullptr;
          int which = INT32_MIN;
          for (int z = v0[2]; z <= v1[2]; z++) {
            const P3 o = P3{double(x), double(y), double(z)} - A;
            const double t = std::clamp(dot(o, ab) / l2, 0.0, 1.0);
            const P3 e = o - ab * t;
            const double r = ra + (rb - ra) * t, away = dot(e, e);
            if (away > (r + reach) * (r + reach)) continue;
            const float f = float(std::sqrt(away) - r);
            if (z >> 3 != which) {
              auto& have = field[{x >> 3, y >> 3, which = z >> 3}];
              if (!have) have = std::make_unique<Near>(), have->d.fill(1e9f), have->at.fill(0);
              block = have.get();
            }
            const size_t i = size_t((x & 7) << 6 | (y & 7) << 3 | (z & 7));
            if (f < block->d[i]) block->d[i] = f, block->at[i] = int32_t(t < 0.5 ? k : to);
          }
        }
      k = to;
    }

    // Bumps like those of the fractal. Each drop has its own, which fall along with it; between two drops theirs are mixed.
    std::vector<std::pair<double, int64_t>> middles;
    for (const Drop* o : q.drops)
      if (o->index >= 0) middles.push_back({o->fallen * side, o->index});
    std::sort(middles.begin(), middles.end());
    std::vector<P3> along(static_cast<size_t>(count));
    for (int64_t k = 0; k < count; k++) along[size_t(k)] = unit(way.at[size_t(std::min(k + 3, count - 1))] - way.at[size_t(std::max<int64_t>(k - 3, 0))]);
    const double bump = std::max(s.grain, 0.05) * widest * 2, rough = std::clamp(s.rough, 0.0, 1.0);
    // Several sizes of bumps, round outside and with creases between them, about from -1 to 1.
    auto bumps = [&](const P3& p, int64_t drop) {
      const double own = double(((drop % 512) + 512) % 512);
      double sum = 0, all = 0, part = 1, size = bump;
      P3 at = p;
      for (int i = 0; i < 5 && size > 2.2 * voxel; i++, size *= 0.5, part *= 0.66) {
        // Each size is turned another way, so that none of them line up.
        at = {0.36 * at.x + 0.48 * at.y - 0.8 * at.z, -0.8 * at.x + 0.6 * at.y, 0.48 * at.x + 0.64 * at.y + 0.6 * at.z};
        const double n = std::fabs(slopeNoise(at * (1 / size) + P3{own * 5.3, own * 3.1, own * 7.7}, noise + 40u + uint32_t(i)));
        sum += part * (4.4 * n - 1), all += part * part;  // the noise is mostly near 0
      }
      return all > 0 ? std::clamp(sum / std::sqrt(all), -1.3, 1.3) : 0.0;
    };

    // Filled where that is below 0. On the fractal the liquid runs out into its surface, without an edge.
    SparseBlocks::Blocks& mine = parts[size_t(n)];
    const double grain = 1 / std::max(widest * 0.55, 2.5 * voxel);
    for (const auto& [key, near] : field)
      for (int i = 0; i < 512; i++) {
        double f = double(near->d[size_t(i)]) * voxel;
        if (f > 1e8) continue;
        const size_t k = size_t(near->at[size_t(i)]);
        const Layer& l = layers[k];
        const double r = std::max(l.r, 0.7 * voxel), away = f + r;
        const P3 w{(key[0] * 8 + (i >> 6)) * voxel, (key[1] * 8 + (i >> 3 & 7)) * voxel, (key[2] * 8 + (i & 7)) * voxel};
        if (const double soft = 1.1 * r * way.near[k]; soft > 0 && f > -voxel) {
          const double ground = std::max(surface.distance(w), 0.0) + 0.8 * voxel, h = std::max(soft - std::fabs(f - ground), 0.0) / soft;
          f = std::min(f, ground) - h * h * soft / 4;
        }
        if (const double high = rough * 0.6 * l.r; high > 0.2 * voxel && std::fabs(f) < 1.4 * high + voxel) {
          const double u = double(k) * step;
          const P3 place = w - way.at[k];
          auto of = [&](size_t i) { return bumps(place + along[k] * (u - middles[i].first), middles[i].second); };
          double b = 0;
          if (middles.empty()) b = bumps(place + along[k] * u, 0);
          else {
            const size_t next = size_t(std::lower_bound(middles.begin(), middles.end(), std::pair<double, int64_t>{u, INT64_MIN}) - middles.begin());
            if (next == 0) b = of(0);
            else if (next == middles.size()) b = of(next - 1);
            else {
              const double t = smoothStep((u - middles[next - 1].first) / std::max(middles[next].first - middles[next - 1].first, 1e-12));
              b = t <= 0.001 ? of(next - 1) : t >= 0.999 ? of(next) : of(next - 1) * (1 - t) + of(next) * t;
            }
          }
          f -= high * b;
        }
        // Thinner than a voxel: the same width with less in it.
        const double fade = extra > 0 ? smoothStep((end - dot(w, g)) / (0.12 * extra + voxel)) : 1;
        double value = l.density * fade * std::min(1.0, l.r * l.r / (r * r)) * smoothStep(0.5 - f / (1.6 * voxel));
        if (value <= 1e-3) continue;
        // Dissolving: it breaks up into wisps that get fewer, from the outside in, or a drop would become a hollow shell.
        if (l.left < 1) {
          const P3 e = w - way.at[k];
          const double cloud = cloudNoise({e[b] * grain + double(l.drop % 1024) * 3.7, (double(k) * step - l.from) * grain * 0.6, e[c] * grain}, noise);
          value *= smoothStep((l.left * 1.35 - 0.1 - cloud * (0.3 + 0.7 * std::min(1.0, away * away / (r * r)))) / 0.22);
          if (value <= 1e-3) continue;
        }
        SparseBlocks::in(mine, key[0], key[1], key[2])[size_t(i)] = float(value);
      }
  });
  for (auto& part : parts)
    for (auto& [key, block] : part) {
      auto& have = grid.blocks[key];
      if (!have) have = std::move(block);
      else
        for (size_t i = 0; i < 512; i++) (*have)[i] = std::max((*have)[i], (*block)[i]);
    }
  // What runs over the surface stands out of the fractal's box a little.
  const double more = 0.6 * s.size * side;
  for (int i = 0; i < 3; i++) out.lo[i] = lo[i] - more, out.hi[i] = hi[i] + more;
  (sign > 0 ? out.hi[a] : out.lo[a]) = sign > 0 ? hi[a] + extra : lo[a] - extra;
}

}  // namespace mb
