#include "fractal.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "kernel.h"

#if defined(__APPLE__) && !defined(MB_NO_ACCELERATE)
#define MB_USE_ACCELERATE 1
#include <Accelerate/Accelerate.h>
#endif

namespace mb {

struct Evaluator::Lanes {
  alignas(64) double x[kBatch], y[kBatch], z[kBatch];
  alignas(64) double ax[kBatch], ay[kBatch], az[kBatch];
  alignas(64) double dr[kBatch], trap[kBatch];
  alignas(64) int id[kBatch];
  // temporaries for the general-power path
  alignas(64) double rho[kBatch], r[kBatch], th[kBatch], ph[kBatch], lr[kBatch], rp[kBatch];
  alignas(64) double sth[kBatch], cth[kBatch], sph[kBatch], cph[kBatch];
};

struct Evaluator::MeshAsk {
  std::unique_ptr<Evaluator> formula;
  double x[kBatch], y[kBatch], z[kBatch], safe[kBatch], seen[kBatch];
  int id[kBatch];
  Sample s[kBatch];
  float d[kBatch];
};

namespace {

// ---------------------------------------------------------------------------
// Vector math wrappers (Accelerate on macOS, scalar libm elsewhere).
inline void vSqrt(double* out, const double* in, int n) {
#ifdef MB_USE_ACCELERATE
  vvsqrt(out, in, &n);
#else
  for (int i = 0; i < n; ++i) out[i] = std::sqrt(in[i]);
#endif
}
inline void vAtan2(double* out, const double* y, const double* x, int n) {
#ifdef MB_USE_ACCELERATE
  vvatan2(out, y, x, &n);
#else
  for (int i = 0; i < n; ++i) out[i] = std::atan2(y[i], x[i]);
#endif
}
inline void vLog(double* out, const double* in, int n) {
#ifdef MB_USE_ACCELERATE
  vvlog(out, in, &n);
#else
  for (int i = 0; i < n; ++i) out[i] = std::log(in[i]);
#endif
}
inline void vExp(double* out, const double* in, int n) {
#ifdef MB_USE_ACCELERATE
  vvexp(out, in, &n);
#else
  for (int i = 0; i < n; ++i) out[i] = std::exp(in[i]);
#endif
}
inline void vSinCos(double* s, double* c, const double* in, int n) {
#ifdef MB_USE_ACCELERATE
  vvsincos(s, c, in, &n);
#else
  for (int i = 0; i < n; ++i) {
    s[i] = std::sin(in[i]);
    c[i] = std::cos(in[i]);
  }
#endif
}

// ---------------------------------------------------------------------------
// Compile-time complex and real powers (fully unrolled, vectorisable).
template <int P>
struct CPow {
  static inline void apply(double br, double bi, double& rr, double& ri) {
    if constexpr (P == 1) {
      rr = br;
      ri = bi;
    } else if constexpr (P % 2 == 0) {
      double hr, hi;
      CPow<P / 2>::apply(br, bi, hr, hi);
      rr = hr * hr - hi * hi;
      ri = 2.0 * hr * hi;
    } else {
      double hr, hi;
      CPow<P - 1>::apply(br, bi, hr, hi);
      rr = hr * br - hi * bi;
      ri = hr * bi + hi * br;
    }
  }
};

template <int P>
struct RPow {
  static inline double apply(double r) {
    if constexpr (P == 0) return 1.0;
    else if constexpr (P == 1) return r;
    else if constexpr (P % 2 == 0) {
      const double h = RPow<P / 2>::apply(r);
      return h * h;
    } else {
      return RPow<P - 1>::apply(r) * r;
    }
  }
};

// One iteration z -> z^P + a for whole-number P, without trigonometry:
//   (z + i*rho)^P = r^P * e^{i P theta},   ((x + i y)/rho)^P = e^{i P phi}
template <int P, bool STD, bool PHASE>
void stepInt(Evaluator::Lanes& L, const Evaluator::StepConst& K, int n) {
  double* __restrict x = L.x;
  double* __restrict y = L.y;
  double* __restrict z = L.z;
  double* __restrict dr = L.dr;
  const double* __restrict ax = L.ax;
  const double* __restrict ay = L.ay;
  const double* __restrict az = L.az;
  const double p = K.p, drAdd = K.drAdd;
  for (int k = 0; k < n; ++k) {
    const double xx = x[k], yy = y[k], zz = z[k];
    const double rho2 = xx * xx + yy * yy;
    const double rho = std::sqrt(rho2);
    const double r = std::sqrt(rho2 + zz * zz);
    const double ar = STD ? zz : rho;
    const double ai = STD ? rho : zz;
    const bool nz = rho > 0.0;
    const double inv = nz ? 1.0 / rho : 0.0;
    const double br = nz ? xx * inv : 1.0;
    const double bi = yy * inv;
    double Ar, Ai, Br, Bi;
    CPow<P>::apply(ar, ai, Ar, Ai);
    CPow<P>::apply(br, bi, Br, Bi);
    if constexpr (PHASE) {
      const double a2 = Ar * K.ct - Ai * K.st;
      Ai = Ar * K.st + Ai * K.ct;
      Ar = a2;
      const double b2 = Br * K.cp - Bi * K.sp;
      Bi = Br * K.sp + Bi * K.cp;
      Br = b2;
    }
    const double rpm1 = RPow<P - 1>::apply(r);
    dr[k] = std::min(p * rpm1 * dr[k] + drAdd, 1e300);
    if constexpr (STD) {
      x[k] = Ai * Br + ax[k];
      y[k] = Ai * Bi + ay[k];
      z[k] = Ar + az[k];
    } else {
      x[k] = Ar * Br + ax[k];
      y[k] = Ar * Bi + ay[k];
      z[k] = Ai + az[k];
    }
  }
}

// One iteration for any real power using vectorised transcendental functions.
template <bool STD>
void stepGeneric(Evaluator::Lanes& L, const Evaluator::StepConst& K, int n) {
  const double p = K.p, drAdd = K.drAdd;
  for (int k = 0; k < n; ++k) {
    L.lr[k] = L.x[k] * L.x[k] + L.y[k] * L.y[k];
    L.rp[k] = L.lr[k] + L.z[k] * L.z[k];
  }
  vSqrt(L.rho, L.lr, n);
  vSqrt(L.r, L.rp, n);
  if (STD) vAtan2(L.th, L.rho, L.z, n);  // polar angle from +z
  else vAtan2(L.th, L.z, L.rho, n);      // latitude
  vAtan2(L.ph, L.y, L.x, n);
  for (int k = 0; k < n; ++k) L.rp[k] = std::max(L.r[k], 1e-300);
  vLog(L.lr, L.rp, n);
  for (int k = 0; k < n; ++k) {
    L.lr[k] *= p;
    L.th[k] = p * L.th[k] + K.th0;
    L.ph[k] = p * L.ph[k] + K.ph0;
  }
  vExp(L.rho, L.lr, n);  // r^p (rho is free now)
  vSinCos(L.sth, L.cth, L.th, n);
  vSinCos(L.sph, L.cph, L.ph, n);
  for (int k = 0; k < n; ++k) {
    const double rp = L.rho[k];
    L.dr[k] = std::min(p * (rp / L.rp[k]) * L.dr[k] + drAdd, 1e300);
    if (STD) {
      const double s = rp * L.sth[k];
      L.x[k] = s * L.cph[k] + L.ax[k];
      L.y[k] = s * L.sph[k] + L.ay[k];
      L.z[k] = rp * L.cth[k] + L.az[k];
    } else {
      const double c = rp * L.cth[k];
      L.x[k] = c * L.cph[k] + L.ax[k];
      L.y[k] = c * L.sph[k] + L.ay[k];
      L.z[k] = rp * L.sth[k] + L.az[k];
    }
  }
}

template <int P>
Evaluator::StepFn pickInt(bool std, bool phase) {
  if (std) return phase ? &stepInt<P, true, true> : &stepInt<P, true, false>;
  return phase ? &stepInt<P, false, true> : &stepInt<P, false, false>;
}

Evaluator::StepFn selectIntStep(int p, bool std, bool phase) {
  switch (p) {
    case 2: return pickInt<2>(std, phase);
    case 3: return pickInt<3>(std, phase);
    case 4: return pickInt<4>(std, phase);
    case 5: return pickInt<5>(std, phase);
    case 6: return pickInt<6>(std, phase);
    case 7: return pickInt<7>(std, phase);
    case 8: return pickInt<8>(std, phase);
    case 9: return pickInt<9>(std, phase);
    case 10: return pickInt<10>(std, phase);
    case 11: return pickInt<11>(std, phase);
    case 12: return pickInt<12>(std, phase);
    case 13: return pickInt<13>(std, phase);
    case 14: return pickInt<14>(std, phase);
    case 15: return pickInt<15>(std, phase);
    case 16: return pickInt<16>(std, phase);
    default: return nullptr;
  }
}

}  // namespace

namespace {
// The same calculation is asked for by trials, bounds and the bake itself.
std::shared_ptr<const Fractalizer> fractalizer(const FrameParams& fp, double voxelSize) {
  FractalizeSetup m;
  m.shape = MeshShape::get(fp.mesh);
  m.style = fp.meshStyle;
  m.limit = meshReach(fp);
  m.levels = fp.meshLevels, m.roughness = fp.roughness, m.growth = fp.growth, m.detail = fp.detailSize, m.spiral = fp.spiral, m.protect = fp.protectThin, m.even = fp.meshEven;
  m.turnA = fp.thetaPhase * M_PI / 180, m.turnB = fp.phiPhase * M_PI / 180;
  // The Mandelbulb's surface lies between these radii: outside the first every orbit escapes, inside the second none does.
  const double n = std::max(fp.power, 1.5), outer = std::pow(2.0, 1 / (n - 1)), inner = (n - 1) * std::pow(n, -n / (n - 1));
  m.shell[1] = outer + 0.15 * std::clamp(fp.juliaMix, 0.0, 1.0);
  m.shell[0] = inner + 0.3 * (outer - inner);
  if (!fp.meshFit) {
    m.toMesh = double(m.shape->scale);
    for (int a = 0; a < 3; ++a) m.offset[a] = double(m.shape->centre[a]);
  }
  m.voxel = voxelSize * m.toMesh;
  const float cell = float(std::clamp(1.3 * m.voxel, 2.0 / 400, 2.0 / 40));
  m.frame = m.shape->frame(fp.meshAt, cell, float(m.limit) + 2 * cell);
  return std::make_shared<Fractalizer>(m);
}
}  // namespace

double meshReach(const FrameParams& fp) { return fp.meshLimit > 0 ? fp.meshLimit / 50 : 0.3 * std::pow(fp.freedom, 1.4); }

FractalSetup FractalSetup::from(const FrameParams& fp, double voxelSize) {
  FractalSetup s;
  s.power = fp.power;
  s.iterations = fp.iterations;
  s.bailout = fp.bailout;
  s.thetaPhase = fp.thetaPhase * M_PI / 180.0;
  s.phiPhase = fp.phiPhase * M_PI / 180.0;
  s.juliaMix = fp.juliaMix;
  s.jx = fp.juliaX;
  s.jy = fp.juliaY;
  s.jz = fp.juliaZ;
  s.formula = fp.formula;
  s.trap = fp.trap;
  s.trapRadius = fp.trapRadius;
  s.edgeWidth = fp.edge * voxelSize;
  s.glowRadius = fp.glowRadius;
  if (!fp.mesh.path.empty()) s.mesh = fractalizer(fp, voxelSize);
  s.rotated = fp.rotX != 0.0 || fp.rotY != 0.0 || fp.rotZ != 0.0;
  if (s.rotated) {
    // R = Rz * Ry * Rx turns the fractal; its transpose takes a voxel back to the unturned fractal.
    const double d = M_PI / 180.0;
    const double cx = std::cos(fp.rotX * d), sx = std::sin(fp.rotX * d), cy = std::cos(fp.rotY * d),
                 sy = std::sin(fp.rotY * d), cz = std::cos(fp.rotZ * d), sz = std::sin(fp.rotZ * d);
    const double R[3][3] = {{cz * cy, cz * sy * sx - sz * cx, cz * sy * cx + sz * sx},
                            {sz * cy, sz * sy * sx + cz * cx, sz * sy * cx - cz * sx},
                            {-sy, cy * sx, cy * cx}};
    for (int r = 0; r < 3; ++r)
      for (int c = 0; c < 3; ++c) s.toLocal[r][c] = R[c][r];
  }
  return s;
}

double influenceDistance(const FrameParams& fp, double voxelSize) {
  double d = fp.edge * voxelSize;
  if (fp.hasGrid(GRID_GLOW) && fp.threshold < 1.0) {
    const double cut = fp.glowRadius * std::log(1.0 / std::max(fp.threshold, 1e-6));
    d = std::max(d, cut);
  }
  return d;
}

Evaluator::Evaluator(const FractalSetup& setup) : s_(setup), lanes_(std::make_unique<Lanes>()) {
  double p = s_.power;
  if (s_.mesh) {
    FractalSetup inner = s_;  // the formula alone, which "wrap" asks
    inner.mesh.reset(), inner.rotated = false, inner.edgeWidth = 0;
    ask_ = std::make_unique<MeshAsk>();
    ask_->formula = std::make_unique<Evaluator>(inner);
  }
  if (kernelActive() && !s_.mesh) kernel_ = KernelClient::connect(s_, p);
  maxIter_ = std::clamp(int(std::ceil(s_.iterations - 1e-9)), 1, 500);
  bailout2_ = s_.bailout * s_.bailout;
  lnB_ = std::log(s_.bailout);
  smoothIter_ = p > 1.0001;
  invLnP_ = smoothIter_ ? 1.0 / std::log(p) : 0.0;
  for (int e = 0; e <= maxIter_; ++e) pe_[e] = std::pow(p, double(e) - s_.iterations);

  k_.p = p;
  k_.drAdd = 1.0 - s_.juliaMix;
  k_.th0 = s_.thetaPhase;
  k_.ph0 = s_.phiPhase;
  k_.ct = std::cos(s_.thetaPhase);
  k_.st = std::sin(s_.thetaPhase);
  k_.cp = std::cos(s_.phiPhase);
  k_.sp = std::sin(s_.phiPhase);

  const bool std = s_.formula == Formula::Standard;
  const bool phase = s_.thetaPhase != 0.0 || s_.phiPhase != 0.0;
  const double rp = std::round(p);
  if (std::fabs(p - rp) < 1e-9 && rp >= 2 && rp <= 16) {
    intPower_ = int(rp);
    step_ = selectIntStep(intPower_, std, phase);
  }
  if (!step_) {
    intPower_ = 0;
    step_ = std ? &stepGeneric<true> : &stepGeneric<false>;
  }
}

Evaluator::~Evaluator() = default;

void Evaluator::eval(const double* px, const double* py, const double* pz, int n, Sample* out, float* dist) {
  for (int b = 0; b < n; b += kBatch) {
    const int c = std::min(kBatch, n - b);
    evalChunk(px + b, py + b, pz + b, c, out + b, dist ? dist + b : nullptr);
  }
}

// Turns one finished orbit into the values that are stored. step < 0: it never escaped.
inline void Evaluator::finish(int it, double r2, double dr, double tr, Sample& s, float* dist) const {
  s.trap = float(s_.trap == TrapMode::Origin ? std::sqrt(tr) : tr);
  if (it < 0) {
    s.density = s.glow = s.iter = 1.0f;
    if (dist) *dist = 0.0f;
    return;
  }
  // Escaped at iteration `it`: distance to the boundary of the region that
  // survives all iterations, from the continuous potential.
  const double r = std::sqrt(r2), lnr = std::log(r);
  const double d = 0.5 * (lnr - pe_[it] * lnB_) * r / std::max(dr, 1e-300);
  if (d <= 0.0) {
    s.density = s.glow = 1.0f;
  } else {
    s.density = s_.edgeWidth > 0.0 ? float(std::max(0.0, 1.0 - d / s_.edgeWidth)) : 0.0f;
    s.glow = float(std::exp(-d / s_.glowRadius));
  }
  const double nu = smoothIter_ ? double(it) - std::log(lnr / lnB_) * invLnP_ : double(it);
  s.iter = float(std::clamp(nu / s_.iterations, 0.0, 1.0));
  if (dist) *dist = float(std::max(d, 0.0));
}

// The same through a kernel program. The points are already in lanes_.
void Evaluator::evalExternal(int n, Sample* out, float* dist) {
  Lanes& L = *lanes_;
  if (!kernel_ || !kernel_->eval(L.x, L.y, L.z, n, L.th, L.r, L.dr, L.trap)) {
    for (int k = 0; k < n; ++k) {
      out[k] = {0, 0, 0, 0};
      if (dist) dist[k] = 1e9f;
    }
    return;
  }
  for (int k = 0; k < n; ++k) {
    const bool inside = !(L.th[k] >= 0) || !std::isfinite(L.r[k]);
    const int it = inside ? -1 : std::min(int(L.th[k]), maxIter_);
    const double r = std::max(L.r[k], s_.bailout);
    const double tr = std::isfinite(L.trap[k]) ? L.trap[k] : 0.0;
    finish(it, r * r, std::isfinite(L.dr[k]) ? std::fabs(L.dr[k]) : 1e300, s_.trap == TrapMode::Origin ? tr * tr : tr, out[k], dist ? dist + k : nullptr);
    iters_ += uint64_t(inside ? maxIter_ : it);
  }
  samples_ += uint64_t(n);
}

// Fractalize. The points are already in lanes_.
void Evaluator::evalMesh(int n, Sample* out, float* dist) {
  const Lanes& L = *lanes_;
  auto put = [&](int k, double safe, double seen, float level, float trap) {
    Sample& s = out[k];
    if (safe <= 0) s.density = s.glow = 1.0f;
    else {
      s.density = s_.edgeWidth > 0.0 ? float(std::max(0.0, 1.0 - seen / s_.edgeWidth)) : 0.0f;
      s.glow = float(std::exp(-seen / s_.glowRadius));
    }
    s.trap = trap, s.iter = level;
    if (dist) dist[k] = float(std::max(safe, 0.0));
  };
  MeshAsk& A = *ask_;
  int m = 0;
  for (int k = 0; k < n; ++k) {
    const FractalizeResult r = s_.mesh->at(L.x[k], L.y[k], L.z[k]);
    iters_ += uint64_t(r.work);
    if (!r.ask) {
      put(k, r.distance, r.seen, r.level, r.trap);
      continue;
    }
    A.x[m] = r.x, A.y[m] = r.y, A.z[m] = r.z, A.safe[m] = r.safeScale, A.seen[m] = r.seenScale, A.id[m++] = k;
  }
  if (m) {
    const uint64_t before = A.formula->iterations();
    A.formula->eval(A.x, A.y, A.z, m, A.s, A.d);
    iters_ += A.formula->iterations() - before;
    for (int i = 0; i < m; ++i) {
      const bool inside = A.s[i].density >= 1.0f;
      const double d = std::max(double(A.d[i]), 1e-9);
      put(A.id[i], inside ? -1 : d * A.safe[i], inside ? -1 : d * A.seen[i], A.s[i].iter, A.s[i].trap);
    }
  }
  samples_ += uint64_t(n);
}

void Evaluator::evalChunk(const double* px, const double* py, const double* pz, int n, Sample* out, float* dist) {
  Lanes& L = *lanes_;
  const double t = s_.juliaMix, omt = 1.0 - t;
  const double jx = t * s_.jx, jy = t * s_.jy, jz = t * s_.jz;
  if (s_.rotated) {
    const auto& m = s_.toLocal;
    for (int k = 0; k < n; ++k) {
      L.x[k] = m[0][0] * px[k] + m[0][1] * py[k] + m[0][2] * pz[k];
      L.y[k] = m[1][0] * px[k] + m[1][1] * py[k] + m[1][2] * pz[k];
      L.z[k] = m[2][0] * px[k] + m[2][1] * py[k] + m[2][2] * pz[k];
    }
  } else {
    for (int k = 0; k < n; ++k) {
      L.x[k] = px[k];
      L.y[k] = py[k];
      L.z[k] = pz[k];
    }
  }
  for (int k = 0; k < n; ++k) {
    L.ax[k] = omt * L.x[k] + jx;
    L.ay[k] = omt * L.y[k] + jy;
    L.az[k] = omt * L.z[k] + jz;
    L.dr[k] = 1.0;
    L.trap[k] = 1e300;
    L.id[k] = k;
  }

  if (s_.mesh) {
    evalMesh(n, out, dist);
    return;
  }
  if (kernelActive()) {
    evalExternal(n, out, dist);
    return;
  }

  const TrapMode trapMode = s_.trap;
  const double trapR = s_.trapRadius;

  auto trapValue = [&](double x, double y, double z, double r2) -> double {
    switch (trapMode) {
      case TrapMode::Origin: return r2;  // sqrt taken at the end
      case TrapMode::PlaneX: return std::fabs(x);
      case TrapMode::PlaneY: return std::fabs(y);
      case TrapMode::PlaneZ: return std::fabs(z);
      case TrapMode::Sphere: return std::fabs(std::sqrt(r2) - trapR);
    }
    return r2;
  };
  int na = n;
  for (int it = 0; na > 0; ++it) {
    const bool last = it >= maxIter_;
    int w = 0;
    for (int k = 0; k < na; ++k) {
      const double x = L.x[k], y = L.y[k], z = L.z[k];
      const double r2 = x * x + y * y + z * z;
      const double tr = std::min(L.trap[k], trapValue(x, y, z, r2));
      if (r2 > bailout2_) {
        finish(it, r2, L.dr[k], tr, out[L.id[k]], dist ? dist + L.id[k] : nullptr);
        continue;
      }
      if (last) {
        finish(-1, r2, 1, tr, out[L.id[k]], dist ? dist + L.id[k] : nullptr);
        continue;
      }
      if (w != k) {
        L.x[w] = x;
        L.y[w] = y;
        L.z[w] = z;
        L.ax[w] = L.ax[k];
        L.ay[w] = L.ay[k];
        L.az[w] = L.az[k];
        L.dr[w] = L.dr[k];
        L.id[w] = L.id[k];
      }
      L.trap[w] = tr;
      ++w;
    }
    na = w;
    if (na == 0) break;
    iters_ += uint64_t(na);
    step_(L, k_, na);
  }
  samples_ += uint64_t(n);
}

}  // namespace mb
