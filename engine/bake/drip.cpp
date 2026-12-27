// Decides when drops leave and how far they have fallen, and draws them as bodies of revolution along the axis.
#include "drip.h"

#include "builder.h"

namespace mb {

std::vector<Drop> dropsAt(const Track<DripSettings>& track, int frame, int first, int last) {
  std::vector<Drop> out;
  const DripSettings& now = track.at(frame);
  if (!now.on || now.points <= 0) return out;
  // Without a part it has been dripping forever, so that the first frame already shows it.
  const bool still = last <= first;
  const double begin = now.part ? now.from : -1e300, finish = now.part ? now.to : 1e300;
  if (now.part && frame < now.from) return out;
  auto rate = [](const DripSettings& s) { return 1 / std::max(s.every, 0.25); };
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
      Drop o = drop(now);
      const double since = now.part ? std::min(1.0, (frame - begin) * rate(now)) : 1;  // the first one starts from nothing
      o.size = float(std::cbrt(std::clamp(std::min(phase - double(k - 1), since), 0.0, 1.0)));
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
        if (left > 0 && after <= 1.5 + now.extend) {
          Drop o = drop(s);
          o.size = 1, o.fallen = float(fallen), o.above = float(std::min(after, fallen)), o.left = float(left);
          o.narrow = float(std::clamp(std::sqrt((s.speed + 0.002) / (s.speed + 0.002 + s.gravity * age)), 0.35, 1.0));
          out.push_back(o), missed = 0;
        } else {
          missed++;
        }
        after = fallen;
      }
      p = q;
      if (over || (missed > 0 && (!track.moves() || missed > 40))) break;
    }
    (void)still;
  }
  return out;
}

void drawDrops(const DripSettings& s, const std::vector<Drop>& drops, const double lo[3], const double hi[3], bool markBox, bool half, int zipLevel, GridOutput& out, const Surroundings& surface) {
  const double side = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2], 1e-9}), voxel = side / std::clamp(s.detail, 32, 2048);
  const int a = std::clamp(s.axis, 0, 2), b = (a + 1) % 3, c = (a + 2) % 3, sign = s.up ? 1 : -1;
  const double extra = std::max(0.0, s.extend) * side, end = sign > 0 ? hi[a] + extra : extra - lo[a];  // along the way down
  out.kind = GRID_DRIP;
  out.voxel = voxel;
  SparseBlocks grid;

  // Every source: where it is, and its drops.
  struct Source {
    P3 at;
    std::vector<const Drop*> drops;
    double widest = 0;
  };
  std::map<int, Source> sources;
  if (!surface.empty())
    for (const Drop& d : drops) sources[d.source].drops.push_back(&d), sources[d.source].widest = std::max(sources[d.source].widest, double(d.width) * side / 2);
  std::vector<std::pair<int, Source*>> list;
  for (auto& [i, q] : sources) {
    Dice d(uint64_t(s.seed), uint64_t(i), 21);
    const double r = 0.5 * std::sqrt(d.next()) * std::clamp(s.spread, 0.0, 1.0), w = d.between(0, 6.283185307179586);
    q.at[b] = (lo[b] + hi[b]) / 2 + r * std::cos(w) * (hi[b] - lo[b]);
    q.at[c] = (lo[c] + hi[c]) / 2 + r * std::sin(w) * (hi[c] - lo[c]);
    // All from one point: from the farthest of the whole fractal. Many: each from the farthest near it.
    const double wide = 1 - std::clamp(s.spread, 0.0, 1.0);
    surface.farthest(a, sign, q.at, 128 * (0.05 + 0.65 * wide * wide));
    list.push_back({i, &q});
  }

  struct Layer {
    double r = 0, left = 1, from = 0, density = 1;  // from: where the drop is that it belongs to
    int64_t drop = 0;
  };
  std::vector<SparseBlocks::Blocks> parts(list.size());
  onAllCores(int(list.size()), [&](int n) {
    const auto& [number, q] = list[size_t(n)];
    const double start = sign * q->at[a];  // measured along the way down
    const int64_t top = int64_t(std::floor((start - q->widest * 2) / voxel)), bottom = int64_t(std::ceil(end / voxel));
    if (bottom <= top || bottom - top > 200000) return;
    std::vector<Layer> layers(size_t(bottom - top + 1));
    auto put = [&](double y, double r, const Drop& d, double centre) {
      const int64_t k = int64_t(std::lround(y / voxel)) - top;
      if (k < 0 || k >= int64_t(layers.size()) || r <= layers[size_t(k)].r) return;
      layers[size_t(k)] = {r, double(d.left), centre, double(d.density), d.index};
    };
    for (const Drop* p : q->drops) {
      const Drop& d = *p;
      const double thin = 1 - 0.45 * d.stream, r = d.width * side / 2 * d.size * thin * std::cbrt(std::max(0.05, double(d.left)));
      const double centre = start + d.fallen * side + (d.fallen > 0 ? 0 : 0.6 * r * d.size);
      for (double y = centre - r; y <= centre + r; y += voxel * 0.5) put(y, std::sqrt(std::max(0.0, r * r - (y - centre) * (y - centre))), d, centre);
      if (d.fallen <= 0) {
        // Hanging: a neck up to the fractal.
        for (double y = start - r; y < centre; y += voxel * 0.5) put(y, r * (0.75 + 0.25 * smoothStep((y - start + r) / (centre - start + r))), d, centre);
        continue;
      }
      // The tail: short and pointed behind a drop, and as long as the gap in a stream.
      const double gap = (d.fallen - d.above) * side, own = std::min(4.2 * r, d.fallen * side), tail = std::max(own * (1 - d.stream), gap * d.stream + (d.stream > 0.98f ? r : 0));
      const double body = r * (0.4 + 0.55 * d.stream) * (d.narrow + (1 - d.narrow) * 0.4 * d.stream);
      for (double y = centre - tail; y < centre; y += voxel * 0.5) {
        const double t = std::clamp((centre - y) / std::max(tail, 1e-12), 0.0, 1.0);
        const double pointed = r * 0.96 * std::pow(1 - t, 1.7), even = body * (d.stream > 0.98f ? 1 : smoothStep((1 - t) * 6));
        put(y, std::max(pointed * (1 - 0.8 * d.stream), std::min(1.0, 1.6 * d.stream) * even), d, centre);
      }
    }
    SparseBlocks::Blocks& mine = parts[size_t(n)];
    const uint32_t noise = uint32_t(s.seed) * 7919u + uint32_t(number) * 104729u;
    for (size_t k = 0; k < layers.size(); k++) {
      const Layer& l = layers[k];
      if (l.r <= 0) continue;
      const double y = double(top + int64_t(k)) * voxel, below = std::max(0.0, y - start);
      const double fade = extra > 0 ? smoothStep((end - y) / (0.12 * extra + voxel)) : 1;
      if (fade <= 0) continue;
      // It follows a winding path, the same for all drops of a source.
      const double bend = std::max(0.0, s.wobble) * side * 0.12 * smoothStep(below / (0.25 * side)), t = below / side * 3.2;
      const double x0 = q->at[b] + bend * (2 * smoothNoise({t, 0.5, 0.5}, noise) - 1), z0 = q->at[c] + bend * (2 * smoothNoise({t, 7.5, 0.5}, noise) - 1);
      // Thinner than a voxel: the same width with less in it.
      const double r = std::max(l.r, 0.7 * voxel), full = l.density * fade * std::min(1.0, l.r * l.r / (r * r));
      const int i0 = int(std::floor((x0 - r) / voxel)) - 1, i1 = int(std::ceil((x0 + r) / voxel)) + 1, j0 = int(std::floor((z0 - r) / voxel)) - 1, j1 = int(std::ceil((z0 + r) / voxel)) + 1;
      const double grain = 1 / std::max(q->widest * 0.55, 2.5 * voxel);
      int v[3];
      v[a] = int(top + int64_t(k)) * sign;
      for (int i = i0; i <= i1; i++)
        for (int j = j0; j <= j1; j++) {
          const double dx = i * voxel - x0, dz = j * voxel - z0;
          double value = full * smoothStep((r - std::sqrt(dx * dx + dz * dz)) / (1.6 * voxel) + 0.5);
          if (value <= 1e-3) continue;
          // Dissolving: it breaks up into wisps that get fewer, from the outside in, or a drop would become a hollow shell.
          if (l.left < 1) {
            const double cloud = cloudNoise({dx * grain + double(l.drop % 1024) * 3.7, (y - l.from) * grain * 0.6, dz * grain}, noise);
            value *= smoothStep((l.left * 1.35 - 0.1 - cloud * (0.3 + 0.7 * std::min(1.0, (dx * dx + dz * dz) / (r * r)))) / 0.22);
            if (value <= 1e-3) continue;
          }
          v[b] = i, v[c] = j;
          float& have = SparseBlocks::in(mine, v[0] >> 3, v[1] >> 3, v[2] >> 3)[size_t((v[0] & 7) << 6 | (v[1] & 7) << 3 | (v[2] & 7))];
          have = std::max(have, float(value));
        }
    }
  });
  for (auto& part : parts)
    for (auto& [key, block] : part) {
      auto& have = grid.blocks[key];
      if (!have) have = std::move(block);
      else
        for (size_t i = 0; i < 512; i++) (*have)[i] = std::max((*have)[i], (*block)[i]);
    }
  if (markBox) {
    double l[3] = {lo[0], lo[1], lo[2]}, h[3] = {hi[0], hi[1], hi[2]};
    (sign > 0 ? h[a] : l[a]) += sign * extra;
    grid.markBox(l, h, voxel);
  }
  grid.write(half, zipLevel, out);
}

}  // namespace mb
