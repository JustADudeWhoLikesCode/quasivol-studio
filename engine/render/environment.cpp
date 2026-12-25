// Makes the picture around the scene (color, gradient, sky or panorama) and the tables for
// sampling its light.
#include "environment.h"

#include <cmath>
#include <numbers>
#include <thread>

#include "../platform/platform.h"
#include "images.h"

namespace qv {

using msl::vec;

void parallelRows(int n, const std::function<void(int)>& body) {
  std::atomic<int> next{0};
  std::vector<std::thread> t;
  auto work = [&] { for (int i; (i = next.fetch_add(1)) < n;) body(i); };
  for (int i = 1; i < std::min(cpuCount(), n); i++) t.emplace_back(work);
  work();
  for (auto& x : t) x.join();
}

// Prepares picking at random in proportion to the weights, in one step (Vose's method).
AliasTable::AliasTable(const std::vector<float>& w) : prob(w.size(), 1.f), alias(w.size()) {
  const size_t n = w.size();
  double total = 0;
  for (size_t i = 0; i < n; i++) alias[i] = uint32_t(i), total += double(w[i]);
  if (!(total > 0)) return;
  std::vector<double> q(n);
  std::vector<uint32_t> small, large;
  for (size_t i = 0; i < n; i++) {
    q[i] = double(w[i]) * double(n) / total;
    (q[i] < 1 ? small : large).push_back(uint32_t(i));
  }
  while (!small.empty() && !large.empty()) {
    const uint32_t s = small.back(), l = large.back();
    small.pop_back();
    prob[s] = float(q[s]);
    alias[s] = l;
    q[l] -= 1 - q[s];
    if (q[l] < 1) large.pop_back(), small.push_back(l);
  }
}

namespace {
constexpr float kPi = std::numbers::pi_v<float>;

float3 dir(int x, int y, int w, int h) {
  const float ph = (0.5f - (float(x) + 0.5f) / float(w)) * 2 * kPi, th = (float(y) + 0.5f) / float(h) * kPi;
  return v3(std::sin(th) * std::cos(ph), std::sin(th) * std::sin(ph), std::cos(th));
}

Picture gradient(const EnvironmentSettings& s) {
  Picture p(64, 256);
  for (int y = 0; y < p.height; y++) {
    const float z = dir(0, y, p.width, p.height).z;
    const float t = std::pow(std::fabs(z), 1 / std::max(0.1f, 1 + s.horizonSharpness));
    const float3 c = s.horizon + ((z >= 0 ? s.top : s.bottom) - s.horizon) * t;
    for (int x = 0; x < p.width; x++) p.at(x, y) = vec<float4>(c, 1.f);
  }
  return p;
}

// Single scattering atmosphere (Rayleigh and Mie) with a real sun disc.
Picture sky(const EnvironmentSettings& s) {
  Picture img(1024, 512);
  const int w = img.width, h = img.height;
  const float el = s.sunElevation * kPi / 180, az = s.sunRotation * kPi / 180;
  const float3 sun = v3(std::cos(el) * std::cos(az), std::cos(el) * std::sin(az), std::sin(el));
  const float Re = 6360000, Ra = 6420000, hR = 7994, hM = 1200, g = 0.76f;
  const float3 bR = v3(5.8e-6f, 13.5e-6f, 33.1e-6f), bM = v3(4e-6f * std::max(0.05f, s.haze));
  struct Depth {
    float r = 0, m = 0;
  };
  auto exit = [](float3 o, float3 d, float r) {
    const float b = msl::dot(o, d), c = msl::dot(o, o) - r * r, q = b * b - c;
    return q < 0 ? -1 : -b + std::sqrt(q);
  };
  auto blocked = [&](float3 o, float3 d) {
    const float b = msl::dot(o, d), c = msl::dot(o, o) - Re * Re, q = b * b - c;
    return b < 0 && q > 0 && -b - std::sqrt(q) > 0;
  };
  auto toSun = [&](float3 p, Depth& od) {
    if (blocked(p, sun)) return false;
    const float dt = exit(p, sun, Ra) / 8;
    for (int i = 0; i < 8; i++) {
      const float hh = std::max(0.f, msl::length(p + sun * ((float(i) + 0.5f) * dt)) - Re);
      od.r += std::exp(-hh / hR) * dt, od.m += std::exp(-hh / hM) * dt;
    }
    return true;
  };
  auto trans = [&](Depth od) { return msl::exp(-(bR * od.r + bM * 1.1f * od.m)); };
  const float3 o = v3(0, 0, Re + 50);
  auto radiance = [&](float3 d) {
    if (d.z < 0.002f) d.z = 0.002f, d = msl::normalize(d);
    const float L = exit(o, d, Ra);
    Depth od;
    float3 sr = v3(0), sm = v3(0);
    float prev = 0;
    for (int i = 1; i <= 24; i++) {
      const float t = L * std::pow(float(i) / 24, 2.f), dt = t - prev;
      const float3 p = o + d * (prev + dt * 0.5f);
      prev = t;
      const float hh = std::max(0.f, msl::length(p) - Re), er = std::exp(-hh / hR) * dt, em = std::exp(-hh / hM) * dt;
      od.r += er, od.m += em;
      Depth q = od;
      if (toSun(p, q)) {
        const float3 k = trans(q);
        sr += k * er, sm += k * em;
      }
    }
    const float mu = msl::dot(d, sun), pr = 3 / (16 * kPi) * (1 + mu * mu);
    const float pm = 3 / (8 * kPi) * (1 - g * g) * (1 + mu * mu) / ((2 + g * g) * std::pow(1 + g * g - 2 * g * mu, 1.5f));
    return (sr * bR * pr + sm * bM * pm) * 20;
  };
  // The sun's energy is spread over exactly the pixels its disc covers.
  const float disc = std::max(0.00465f, 1.2f * kPi / float(h));
  double cover = 0;
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++)
      if (msl::dot(dir(x, y, w, h), sun) > std::cos(disc))
        cover += double(std::sin((float(y) + 0.5f) / float(h) * kPi)) * 2 * std::numbers::pi / w * std::numbers::pi / h;
  Depth direct;
  const bool up = toSun(o, direct);
  const float3 sunL = cover > 0 && up ? trans(direct) * (20 * s.sunIntensity / float(cover)) : v3(0);
  parallelRows(h, [&](int y) {
    for (int x = 0; x < w; x++) {
      const float3 d = dir(x, y, w, h);
      // Below the horizon: simple lit ground, so light also comes from there.
      float3 c = d.z > -0.002f ? radiance(d) : s.bottom * (std::max(0.02f, sun.z) * 2) + radiance(v3(d.x, d.y, 0.002f)) * (std::exp(d.z * 40) * 0.5f);
      if (msl::dot(d, sun) > std::cos(disc)) c += sunL;
      img.at(x, y) = vec<float4>(c, 1.f);
    }
  });
  return img;
}

Picture hdri(const std::string& path) {
  if (path.empty()) throw Error("Choose an HDRI image for the environment.");
  Picture p = readPicture(path);
  while (p.width > 8192) p = halfSize(p);
  return p;
}
}  // namespace

// The picture, and tables that send more light rays to its bright parts.
EnvironmentMap::EnvironmentMap(const EnvironmentSettings& s, Device& d) {
  Picture p = s.mode == EnvironmentMode::gradient ? gradient(s) : s.mode == EnvironmentMode::sky ? sky(s) : s.mode == EnvironmentMode::hdri ? hdri(s.hdriPath) : Picture(64, 32);
  if (s.mode == EnvironmentMode::solid) std::fill(p.px.begin(), p.px.end(), vec<float4>(s.color, 1.f));
  const float4 tint = vec<float4>(s.tint, 1.f);
  for (float4& c : p.px) {
    c *= tint;
    for (int i = 0; i < 4; i++) c[i] = std::isfinite(c[i]) ? std::clamp(c[i], 0.f, 1e6f) : 0;
  }
  const int w = p.width, h = p.height;
  texture = d.texture(w, h, Device::Use::image, p.px.data());

  // Sampling grid: average luminance per cell, padded to its neighbours
  // because the image is filtered when read.
  cellW = std::min(w, 1024), cellH = std::min(h, 512);
  const float3 lw = v3(0.2126f, 0.7152f, 0.0722f);
  const size_t n = size_t(cellW) * size_t(cellH);
  std::vector<float> weight(n);
  parallelRows(cellH, [&](int y) {
    const int y0 = int(int64_t(y) * h / cellH), y1 = std::max(y0 + 1, int(int64_t(y + 1) * h / cellH));
    for (int x = 0; x < cellW; x++) {
      const int x0 = int(int64_t(x) * w / cellW), x1 = std::max(x0 + 1, int(int64_t(x + 1) * w / cellW));
      const int ya = std::max(0, y0 - 1), yb = std::min(h - 1, y1);
      float sum = 0;
      for (int j = ya; j <= yb; j++)
        for (int i = x0 - 1; i <= x1; i++) sum += msl::dot(p.at((i + w) % w, j).xyz, lw);
      weight[size_t(y) * size_t(cellW) + size_t(x)] = sum / float((yb - ya + 1) * (x1 - x0 + 2));
    }
  });
  double total = 0, solid = 0;
  for (int y = 0; y < cellH; y++) {
    const float sinT = std::sin(kPi * (float(y) + 0.5f) / float(cellH));
    for (int x = 0; x < cellW; x++) {
      float& v = weight[size_t(y) * size_t(cellW) + size_t(x)];
      v *= sinT;
      total += double(v), solid += double(sinT);
    }
  }
  meanLuminance = float(total / solid);
  const AliasTable table(weight);
  cells = d.buffer(n * sizeof(gpu::GPUEnvCell), "the environment");
  const float k = total > 0 ? float(double(n) / (2 * std::numbers::pi * std::numbers::pi) / total) : 0;
  for (size_t i = 0; i < n; i++) cells->as<gpu::GPUEnvCell>()[i] = {table.prob[i], table.alias[i], weight[i] * k, 0};
}

}  // namespace qv
