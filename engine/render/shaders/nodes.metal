// Shader node library.
//
// Every function exists twice: once for ordinary values and once for intervals
// (IF = scalar range, IC = colour/vector range). The node compiler emits the
// same graph against both. The interval version gives guaranteed bounds on
// density over a block of space, which is what lets the tracer skip empty
// regions and take long steps without ever missing density.

constant float kBig = 1e18f;

struct IF {
  float lo, hi;
  IF() thread : lo(0), hi(0) {}
  IF(float v) thread : lo(v), hi(v) {}
  IF(float a, float b) thread : lo(a), hi(b) {}
};
struct IC {
  float3 lo, hi;
  IC() thread : lo(0), hi(0) {}
  IC(float3 v) thread : lo(v), hi(v) {}
  IC(float3 a, float3 b) thread : lo(a), hi(b) {}
};

// ---- interval arithmetic
inline IF operator+(IF a, IF b) { return IF(a.lo + b.lo, a.hi + b.hi); }
inline IF operator-(IF a, IF b) { return IF(a.lo - b.hi, a.hi - b.lo); }
inline IF operator*(IF a, IF b) {
  float4 p = float4(a.lo * b.lo, a.lo * b.hi, a.hi * b.lo, a.hi * b.hi);
  return IF(min(min(p.x, p.y), min(p.z, p.w)), max(max(p.x, p.y), max(p.z, p.w)));
}
inline IC operator+(IC a, IC b) { return IC(a.lo + b.lo, a.hi + b.hi); }
inline IC operator-(IC a, IC b) { return IC(a.lo - b.hi, a.hi - b.lo); }
inline IC operator*(IC a, IC b) {
  float3 p = a.lo * b.lo, q = a.lo * b.hi, r = a.hi * b.lo, s = a.hi * b.hi;
  return IC(min(min(p, q), min(r, s)), max(max(p, q), max(r, s)));
}

// ---- conversions between socket types
inline float toF(float v) { return v; }
inline float toF(float3 c) { return dot(c, float3(0.2126f, 0.7152f, 0.0722f)); }
inline float3 toC(float v) { return float3(v); }
inline float3 toC(float3 v) { return v; }
inline IF toF(IF v) { return v; }
inline IF toF(IC c) { const float3 w = float3(0.2126f, 0.7152f, 0.0722f); return IF(dot(c.lo, w), dot(c.hi, w)); }
inline IC toC(IF v) { return IC(float3(v.lo), float3(v.hi)); }
inline IC toC(IC v) { return v; }

inline float compX(float3 v) { return v.x; }
inline float compY(float3 v) { return v.y; }
inline float compZ(float3 v) { return v.z; }
inline IF compX(IC v) { return IF(v.lo.x, v.hi.x); }
inline IF compY(IC v) { return IF(v.lo.y, v.hi.y); }
inline IF compZ(IC v) { return IF(v.lo.z, v.hi.z); }
inline float3 combine(float x, float y, float z) { return float3(x, y, z); }
inline IC combine(IF x, IF y, IF z) { return IC(float3(x.lo, y.lo, z.lo), float3(x.hi, y.hi, z.hi)); }

inline float mid(IF a) { return 0.5f * (a.lo + a.hi); }
inline IF hull(IF a, IF b) { return IF(min(a.lo, b.lo), max(a.hi, b.hi)); }

inline float3 c_add(float3 a, float3 b) { return a + b; }
inline IC c_add(IC a, IC b) { return a + b; }
inline float3 c_sub(float3 a, float3 b) { return a - b; }
inline IC c_sub(IC a, IC b) { return a - b; }
inline float3 c_mul(float3 a, float3 b) { return a * b; }
inline IC c_mul(IC a, IC b) { return a * b; }
inline float3 c_scale(float3 a, float s) { return a * s; }
inline IC c_scale(IC a, IF s) { return a * toC(s); }

// ---- math
#define MONO_UP(name, expr) \
  inline float name(float x) { return expr; } \
  inline IF name(IF a) { return IF(name(a.lo), name(a.hi)); }

inline float m_add(float a, float b) { return a + b; }
inline IF m_add(IF a, IF b) { return a + b; }
inline float m_sub(float a, float b) { return a - b; }
inline IF m_sub(IF a, IF b) { return a - b; }
inline float m_mul(float a, float b) { return a * b; }
inline IF m_mul(IF a, IF b) { return a * b; }
inline float m_div(float a, float b) { return b == 0 ? 0 : a / b; }
inline IF m_div(IF a, IF b) {
  if (b.lo == 0 && b.hi == 0) return IF(0);
  if (b.lo <= 0 && b.hi >= 0) return IF(-kBig, kBig);
  return a * IF(1 / b.hi, 1 / b.lo);
}
inline float m_madd(float a, float b, float c) { return a * b + c; }
inline IF m_madd(IF a, IF b, IF c) { return a * b + c; }
inline float m_pow(float a, float b) {
  if (a == 0) return b > 0 ? 0 : (b == 0 ? 1 : 0);
  if (a > 0) return min(pow(a, b), kBig);
  float r = round(b);
  if (r != b) return 0;
  float v = min(pow(-a, b), kBig);
  return int(r) & 1 ? -v : v;
}
// Power with limits, also for negative numbers, as Blender does it.
inline IF m_pow(IF a, IF b) {
  if (a.lo >= 0) {
    float4 c = float4(m_pow(a.lo, b.lo), m_pow(a.lo, b.hi), m_pow(a.hi, b.lo), m_pow(a.hi, b.hi));
    float lo = min(min(c.x, c.y), min(c.z, c.w)), hi = max(max(c.x, c.y), max(c.z, c.w));
    if (a.lo == 0) {
      lo = 0;
      if (b.lo < 0) hi = kBig;
      if (b.lo <= 0) hi = max(hi, 1.0f);
    }
    return IF(lo, hi);
  }
  float m = max(abs(a.lo), abs(a.hi));
  float v = b.lo < 0 ? kBig : max(1.0f, max(m_pow(m, b.lo), m_pow(m, b.hi)));
  return IF(-v, v);
}
inline float m_log(float a, float b) { return a > 0 && b > 0 && b != 1 ? log(a) / log(b) : 0; }
inline IF m_log(IF a, IF b) {
  if (a.lo > 0 && b.lo > 0 && (b.lo > 1 || b.hi < 1)) {
    float4 c = float4(m_log(a.lo, b.lo), m_log(a.lo, b.hi), m_log(a.hi, b.lo), m_log(a.hi, b.hi));
    return IF(min(min(c.x, c.y), min(c.z, c.w)), max(max(c.x, c.y), max(c.z, c.w)));
  }
  return IF(-kBig, kBig);
}
MONO_UP(m_sqrt, sqrt(max(x, 0.0f)))
MONO_UP(m_exp, exp(min(x, 41.0f)))
MONO_UP(m_round, floor(x + 0.5f))
MONO_UP(m_floor, floor(x))
MONO_UP(m_ceil, ceil(x))
MONO_UP(m_trunc, trunc(x))
MONO_UP(m_sign, sign(x))
MONO_UP(m_radians, x * 0.017453292519943295f)
MONO_UP(m_degrees, x * 57.29577951308232f)
MONO_UP(m_sat, clamp(x, 0.0f, 1.0f))
inline float m_invsqrt(float a) { return a > 0 ? 1 / sqrt(a) : 0; }
inline IF m_invsqrt(IF a) { return a.lo > 0 ? IF(m_invsqrt(a.hi), m_invsqrt(a.lo)) : IF(0, kBig); }
inline float m_abs(float a) { return abs(a); }
inline IF m_abs(IF a) {
  float x = abs(a.lo), y = abs(a.hi);
  return IF(a.lo <= 0 && a.hi >= 0 ? 0 : min(x, y), max(x, y));
}
inline float m_min(float a, float b) { return min(a, b); }
inline IF m_min(IF a, IF b) { return IF(min(a.lo, b.lo), min(a.hi, b.hi)); }
inline float m_max(float a, float b) { return max(a, b); }
inline IF m_max(IF a, IF b) { return IF(max(a.lo, b.lo), max(a.hi, b.hi)); }
inline float m_lt(float a, float b) { return a < b ? 1 : 0; }
inline IF m_lt(IF a, IF b) { return IF(a.hi < b.lo ? 1 : 0, a.lo < b.hi ? 1 : 0); }
inline float m_gt(float a, float b) { return a > b ? 1 : 0; }
inline IF m_gt(IF a, IF b) { return m_lt(b, a); }
inline float m_compare(float a, float b, float c) { return abs(a - b) <= max(c, 1e-5f) ? 1 : 0; }
inline IF m_compare(IF a, IF b, IF c) {
  IF d = m_abs(a - b);
  return IF(d.hi <= max(c.lo, 1e-5f) ? 1 : 0, d.lo <= max(c.hi, 1e-5f) ? 1 : 0);
}
inline float m_smin(float a, float b, float k) {
  if (k <= 0) return min(a, b);
  float h = max(k - abs(a - b), 0.0f) / k;
  return min(a, b) - h * h * h * k * (1.0f / 6.0f);
}
inline IF m_smin(IF a, IF b, IF k) {
  IF m = m_min(a, b);
  return IF(m.lo - max(k.hi, 0.0f) / 6, m.hi);
}
inline float m_smax(float a, float b, float k) { return -m_smin(-a, -b, k); }
inline IF m_smax(IF a, IF b, IF k) {
  IF m = m_max(a, b);
  return IF(m.lo, m.hi + max(k.hi, 0.0f) / 6);
}
inline float m_fract(float a) { return a - floor(a); }
inline IF m_fract(IF a) { return floor(a.lo) == floor(a.hi) ? IF(m_fract(a.lo), m_fract(a.hi)) : IF(0, 1); }
inline float m_mod(float a, float b) { return b == 0 ? 0 : fmod(a, b); }
inline IF m_mod(IF a, IF b) {
  float m = max(abs(b.lo), abs(b.hi));
  return IF(a.lo < 0 ? -m : 0, a.hi > 0 ? m : 0);
}
inline float m_snap(float a, float b) { return b == 0 ? 0 : floor(a / b) * b; }
inline IF m_snap(IF a, IF b) {
  float m = max(abs(b.lo), abs(b.hi));
  return IF(a.lo - m, a.hi + m);
}
inline float m_wrap(float a, float b, float c) { float r = b - c; return r == 0 ? c : a - r * floor((a - c) / r); }
inline IF m_wrap(IF, IF b, IF c) { return hull(b, c); }
inline float m_pingpong(float a, float b) {
  return b == 0 ? 0 : abs(m_fract((a - b) / (b * 2)) * b * 2 - b);
}
inline IF m_pingpong(IF, IF b) { return IF(0, max(abs(b.lo), abs(b.hi))); }
inline float m_sin(float a) { return sin(a); }
inline IF m_sin(IF a) {
  const float tau = 6.283185307179586f;
  if (a.hi - a.lo >= tau) return IF(-1, 1);
  float s = sin(a.lo), e = sin(a.hi);
  float k = ceil((a.lo - 1.5707963f) / tau) * tau + 1.5707963f;
  float q = ceil((a.lo + 1.5707963f) / tau) * tau - 1.5707963f;
  return IF(q <= a.hi ? -1 : min(s, e), k <= a.hi ? 1 : max(s, e));
}
inline float m_cos(float a) { return cos(a); }
inline IF m_cos(IF a) { return m_sin(a + IF(1.5707963267948966f)); }
inline float m_tan(float a) { return tan(a); }
inline IF m_tan(IF a) {
  float k = floor(a.lo / 3.14159265f + 0.5f), l = floor(a.hi / 3.14159265f + 0.5f);
  return k == l ? IF(tan(a.lo), tan(a.hi)) : IF(-kBig, kBig);
}
inline float m_asin(float a) { return abs(a) <= 1 ? asin(a) : 0; }
inline IF m_asin(IF) { return IF(-1.5708f, 1.5708f); }
inline float m_acos(float a) { return abs(a) <= 1 ? acos(a) : 0; }
inline IF m_acos(IF) { return IF(0, 3.1416f); }
MONO_UP(m_atan, atan(x))
MONO_UP(m_tanh, tanh(x))
inline float m_atan2(float a, float b) { return a == 0 && b == 0 ? 0 : atan2(a, b); }
inline IF m_atan2(IF, IF) { return IF(-3.1416f, 3.1416f); }

inline float m_clamp(float a, float lo, float hi) { return min(max(a, lo), hi); }
inline IF m_clamp(IF a, IF lo, IF hi) { return m_min(m_max(a, lo), hi); }

// ---- mapping
inline float m_smooth(float t) { t = clamp(t, 0.0f, 1.0f); return t * t * (3 - 2 * t); }
inline float m_smoother(float t) { t = clamp(t, 0.0f, 1.0f); return t * t * t * (t * (t * 6 - 15) + 10); }
inline float n_maprange(float v, float a, float b, float c, float d, int mode, float steps, bool cl) {
  float t = a == b ? 0 : (v - a) / (b - a);
  if (mode == 1) t = steps > 0 ? floor(t * (steps + 1)) / steps : 0;
  if (mode == 2) t = m_smooth(t);
  if (mode == 3) t = m_smoother(t);
  if (cl && mode < 2) t = clamp(t, 0.0f, 1.0f);
  return c + t * (d - c);
}
// Map Range: even, in steps, or with soft ends.
inline IF n_maprange(IF v, IF a, IF b, IF c, IF d, int mode, IF steps, bool cl) {
  IF t;
  if (a.lo == a.hi && b.lo == b.hi) {
    float w = b.lo - a.lo;
    float x = w == 0 ? 0 : (v.lo - a.lo) / w, y = w == 0 ? 0 : (v.hi - a.lo) / w;
    t = IF(min(x, y), max(x, y));
  } else {
    t = m_div(v - a, b - a);
  }
  if (mode == 1) {
    float s = max(steps.lo, 1.0f);
    t = IF(t.lo - 1 / s, t.hi + 1 / s);
  }
  if (cl || mode >= 2) t = m_sat(t);
  if (mode == 2) t = IF(m_smooth(t.lo), m_smooth(t.hi));
  if (mode == 3) t = IF(m_smoother(t.lo), m_smoother(t.hi));
  return c + t * (d - c);
}

// Colour ramps and curves are 1024-entry tables. Bounds come from a pyramid of
// running minima/maxima stored after the table (10 levels, min then max).
constant int kLut = 1024;
constant int kLutStride = 1024 * 21;
inline float4 lutAt(device const float4* L, float t) {
  float x = clamp(t, 0.0f, 1.0f) * (kLut - 1);
  int i = min(int(x), kLut - 2);
  return mix(L[i], L[i + 1], x - i);
}
// The darkest and brightest color of a part of a ramp.
inline void lutRange(device const float4* L, IF t, thread float4& lo, thread float4& hi) {
  int a = clamp(int(floor(clamp(t.lo, 0.0f, 1.0f) * (kLut - 1))), 0, kLut - 1);
  int b = clamp(int(ceil(clamp(t.hi, 0.0f, 1.0f) * (kLut - 1))), a, kLut - 1);
  int n = b - a + 1;
  int k = 31 - clz(uint(n));
  if (k == 0) {
    lo = min(L[a], L[b]);
    hi = max(L[a], L[b]);
    return;
  }
  device const float4* mn = L + kLut + (k - 1) * 2 * kLut;
  device const float4* mx = mn + kLut;
  int c = b - (1 << k) + 1;
  lo = min(mn[a], mn[c]);
  hi = max(mx[a], mx[c]);
}
inline float3 n_ramp(device const float4* L, float t) { return lutAt(L, t).xyz; }
inline IC n_ramp(device const float4* L, IF t) { float4 a, b; lutRange(L, t, a, b); return IC(a.xyz, b.xyz); }
inline float n_rampA(device const float4* L, float t) { return lutAt(L, t).w; }
inline IF n_rampA(device const float4* L, IF t) { float4 a, b; lutRange(L, t, a, b); return IF(a.w, b.w); }

// ---- colour
inline float3 n_mix(float3 a, float3 b, float f, int mode) {
  float3 r;
  switch (mode) {
    case 1: r = a + b; break;
    case 2: r = a * b; break;
    case 3: r = a - b; break;
    case 4: r = 1 - (1 - a) * (1 - b); break;
    case 5: r = select(1 - 2 * (1 - a) * (1 - b), 2 * a * b, a < 0.5f); break;
    case 6: r = min(a, b); break;
    case 7: r = max(a, b); break;
    case 8: r = abs(a - b); break;
    case 9: r = select(a / max(b, 1e-6f), float3(0), b <= 0); break;
    default: r = b;
  }
  return mix(a, r, f);
}
// The ways to blend two colors.
inline IC n_mix(IC a, IC b, IF f, int mode) {
  IC r, one = IC(float3(1));
  switch (mode) {
    case 1: r = a + b; break;
    case 2: r = a * b; break;
    case 3: r = a - b; break;
    case 4: r = one - (one - a) * (one - b); break;
    case 5: {
      IC x = one - IC(float3(2)) * (one - a) * (one - b), y = IC(float3(2)) * a * b;
      r = IC(min(x.lo, y.lo), max(x.hi, y.hi));
      break;
    }
    case 6: r = IC(min(a.lo, b.lo), min(a.hi, b.hi)); break;
    case 7: r = IC(max(a.lo, b.lo), max(a.hi, b.hi)); break;
    case 8: {
      IC d = a - b;
      float3 h = max(abs(d.lo), abs(d.hi));
      r = IC(float3(0), h);
      break;
    }
    case 9: r = IC(min(a.lo, 0.0f) * 1e6f, a.hi / max(b.lo, 1e-6f)); break;
    default: r = b;
  }
  // mix() is linear in f, so the extremes are at the ends of f.
  IC p = a + toC(IF(f.lo)) * (r - a), q = a + toC(IF(f.hi)) * (r - a);
  // Tighten for f in [0,1], where the result stays inside the hull of a and r.
  IC h = IC(min(p.lo, q.lo), max(p.hi, q.hi));
  if (f.lo >= 0 && f.hi <= 1) h = IC(max(h.lo, min(a.lo, r.lo)), min(h.hi, max(a.hi, r.hi)));
  return h;
}
inline float3 rgb2hsv(float3 c) {
  float v = max(c.x, max(c.y, c.z)), m = min(c.x, min(c.y, c.z)), d = v - m;
  float s = v > 0 ? d / v : 0, h = 0;
  if (d > 0) {
    if (c.x == v) h = (c.y - c.z) / d;
    else if (c.y == v) h = 2 + (c.z - c.x) / d;
    else h = 4 + (c.x - c.y) / d;
    h = m_fract(h / 6);
  }
  return float3(h, s, v);
}
inline float3 hsv2rgb(float3 c) {
  float3 p = abs(fract(c.xxx + float3(1, 2.0f / 3, 1.0f / 3)) * 6 - 3);
  return c.z * mix(float3(1), clamp(p - 1, 0.0f, 1.0f), c.y);
}
inline float3 n_hsv(float3 c, float h, float s, float v, float f) {
  float3 k = rgb2hsv(max(c, 0.0f));
  k.x = m_fract(k.x + h - 0.5f);
  k.y = clamp(k.y * s, 0.0f, 1.0f);
  k.z *= v;
  return mix(c, max(hsv2rgb(k), 0.0f), f);
}
inline IC n_hsv(IC c, IF, IF, IF v, IF f) {
  float m = max(c.hi.x, max(c.hi.y, c.hi.z)) * max(v.hi, 1.0f) * max(1.0f, abs(f.hi) * 2);
  return IC(min(c.lo, 0.0f), float3(max(m, 0.0f)));
}
inline float3 n_gamma(float3 c, float g) { return pow(max(c, 0.0f), g); }
inline IC n_gamma(IC c, IF g) {
  IF x = m_pow(IF(max(c.lo.x, 0.0f), max(c.hi.x, 0.0f)), g), y = m_pow(IF(max(c.lo.y, 0.0f), max(c.hi.y, 0.0f)), g),
     z = m_pow(IF(max(c.lo.z, 0.0f), max(c.hi.z, 0.0f)), g);
  return combine(x, y, z);
}
inline float3 n_brightcontrast(float3 c, float b, float k) { return max((1 + k) * c + (b - k * 0.5f), 0.0f); }
inline IC n_brightcontrast(IC c, IF b, IF k) {
  IC r = toC(IF(1) + k) * c + toC(b - k * IF(0.5f));
  return IC(max(r.lo, 0.0f), max(r.hi, 0.0f));
}
inline float3 n_invert(float3 c, float f) { return mix(c, 1 - c, f); }
inline IC n_invert(IC c, IF f) { return c + toC(f) * (IC(float3(1)) - c - c); }

// Blackbody: colour table over 0..20000 K, normalised to unit luminance.
inline float3 n_blackbody(device const float4* L, float t) { return lutAt(L, t / 20000).xyz; }
inline IC n_blackbody(device const float4* L, IF t) {
  float4 a, b;
  lutRange(L, IF(t.lo / 20000, t.hi / 20000), a, b);
  return IC(a.xyz, b.xyz);
}

// ---- vectors
inline float v_dot(float3 a, float3 b) { return dot(a, b); }
inline IF v_dot(IC a, IC b) { IC p = a * b; return IF(p.lo.x + p.lo.y + p.lo.z, p.hi.x + p.hi.y + p.hi.z); }
inline float v_length(float3 a) { return length(a); }
inline IF v_length(IC a) {
  float3 l = select(min(abs(a.lo), abs(a.hi)), float3(0), a.lo <= 0 && a.hi >= 0);
  return IF(length(l), length(max(abs(a.lo), abs(a.hi))));
}
inline float3 v_normalize(float3 a) { float l = length(a); return l > 0 ? a / l : float3(0); }
inline IC v_normalize(IC) { return IC(float3(-1), float3(1)); }
inline float3 v_cross(float3 a, float3 b) { return cross(a, b); }
inline IC v_cross(IC a, IC b) {
  return combine(compY(a) * compZ(b) - compZ(a) * compY(b), compZ(a) * compX(b) - compX(a) * compZ(b),
                 compX(a) * compY(b) - compY(a) * compX(b));
}
inline float3 v_abs(float3 a) { return abs(a); }
inline IC v_abs(IC a) { return combine(m_abs(compX(a)), m_abs(compY(a)), m_abs(compZ(a))); }
inline float3 v_min(float3 a, float3 b) { return min(a, b); }
inline IC v_min(IC a, IC b) { return IC(min(a.lo, b.lo), min(a.hi, b.hi)); }
inline float3 v_max(float3 a, float3 b) { return max(a, b); }
inline IC v_max(IC a, IC b) { return IC(max(a.lo, b.lo), max(a.hi, b.hi)); }

inline float3 rotateEuler(float3 p, float3 r) {
  float3 c = cos(r), s = sin(r);
  p = float3(p.x, c.x * p.y - s.x * p.z, s.x * p.y + c.x * p.z);
  p = float3(c.y * p.x + s.y * p.z, p.y, -s.y * p.x + c.y * p.z);
  return float3(c.z * p.x - s.z * p.y, s.z * p.x + c.z * p.y, p.z);
}
inline float3 n_mapping(float3 p, float3 loc, float3 rot, float3 sc) { return rotateEuler(p * sc, rot) + loc; }
inline IC n_mapping(IC p, IC loc, IC rot, IC sc) {
  IC q = p * sc;
  if (any(rot.lo != rot.hi)) {
    float r = length(max(abs(q.lo), abs(q.hi)));
    return IC(float3(-r), float3(r)) + loc;
  }
  float3 c = 0.5f * (q.lo + q.hi), h = 0.5f * (q.hi - q.lo);
  float3 x = rotateEuler(float3(1, 0, 0), rot.lo), y = rotateEuler(float3(0, 1, 0), rot.lo),
         z = rotateEuler(float3(0, 0, 1), rot.lo);
  float3 nc = c.x * x + c.y * y + c.z * z, nh = h.x * abs(x) + h.y * abs(y) + h.z * abs(z);
  return IC(nc - nh, nc + nh) + loc;
}

// ---- procedural textures
inline uint3 hash3(int3 q) {
  uint3 v = uint3(q) * 1664525u + 1013904223u;
  v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
  v ^= v >> 16u;
  v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
  return v;
}
inline float3 hash3f(int3 q) { return float3(hash3(q) >> 8) * (1.0f / 16777216.0f); }

inline float gradDot(int3 q, float3 d) {
  uint h = hash3(q).x >> 28;
  float u = h < 8 ? d.x : d.y, v = h < 4 ? d.y : (h == 12 || h == 14 ? d.x : d.z);
  return (h & 1 ? -u : u) + (h & 2 ? -v : v);
}
inline float perlin(float3 p) {
  float3 f0 = floor(p), f = p - f0;
  int3 i = int3(f0);
  float3 u = f * f * f * (f * (f * 6 - 15) + 10);
  float2 e = float2(0, 1);
  float a = mix(gradDot(i, f), gradDot(i + int3(1, 0, 0), f - e.yxx), u.x);
  float b = mix(gradDot(i + int3(0, 1, 0), f - e.xyx), gradDot(i + int3(1, 1, 0), f - e.yyx), u.x);
  float c = mix(gradDot(i + int3(0, 0, 1), f - e.xxy), gradDot(i + int3(1, 0, 1), f - e.yxy), u.x);
  float d = mix(gradDot(i + int3(0, 1, 1), f - e.xyy), gradDot(i + int3(1, 1, 1), f - e.yyy), u.x);
  return clamp(0.982f * mix(mix(a, b, u.y), mix(c, d, u.y), u.z), -1.0f, 1.0f);
}
constant float kPerlinLip = 3.6f;  // bound on |gradient| of perlin()

// Noise with finer and finer layers.
inline float fbm(float3 p, float detail, float rough, float lac) {
  float sum = 0, amp = 1, norm = 0, fr = 1;
  int n = int(min(detail, 15.0f));
  for (int i = 0; i <= n; i++) {
    sum += amp * perlin(p * fr);
    norm += amp;
    amp *= rough;
    fr *= lac;
  }
  float rem = min(detail, 15.0f) - n;
  if (rem > 0) {
    float s2 = sum + amp * perlin(p * fr);
    return mix(sum / norm, s2 / (norm + amp), rem);
  }
  return sum / norm;
}
inline float n_noise(float3 p, float scale, float detail, float rough, float lac, float dist) {
  p *= scale;
  if (dist != 0)
    p += dist * float3(perlin(p + float3(13.5f, 1.7f, 9.2f)), perlin(p + float3(5.3f, 31.4f, 2.6f)),
                       perlin(p + float3(27.1f, 8.8f, 17.9f)));
  return 0.5f + 0.5f * fbm(p, max(detail, 0.0f), clamp(rough, 0.0f, 1.0f), lac);
}
// The Noise texture. A range of places gives a range of values.
inline IF n_noise(IC p, IF scale, IF detail, IF rough, IF lac, IF dist) {
  if (scale.lo != scale.hi || detail.lo != detail.hi || rough.lo != rough.hi || lac.lo != lac.hi ||
      dist.lo != dist.hi)
    return IF(0, 1);
  float3 c = 0.5f * (p.lo + p.hi) * scale.lo;
  float r = 0.5f * length(p.hi - p.lo) * abs(scale.lo);
  float w = abs(dist.lo) * 1.7320508f;
  r += w > 0 ? min(w, abs(dist.lo) * 2) : 0;
  float rg = clamp(rough.lo, 0.0f, 1.0f), d = clamp(detail.lo, 0.0f, 15.0f);
  float lo = 0, hi = 0, amp = 1, norm = 0, fr = 1;
  int n = int(d);
  for (int i = 0; i <= n; i++) {
    float e = kPerlinLip * r * fr;
    if (e < 2) {
      float v = perlin(c * fr);
      lo += amp * max(v - e, -1.0f);
      hi += amp * min(v + e, 1.0f);
    } else {
      lo -= amp;
      hi += amp;
    }
    norm += amp;
    amp *= rg;
    fr *= abs(lac.lo);
  }
  float rem = d - n;
  lo /= norm;
  hi /= norm;
  if (rem > 0) {
    float k = norm / (norm + amp), a = amp / (norm + amp);
    lo = min(lo, mix(lo, lo * k - a, rem));
    hi = max(hi, mix(hi, hi * k + a, rem));
  }
  return IF(max(0.5f + 0.5f * lo, 0.0f), min(0.5f + 0.5f * hi, 1.0f));
}
inline float3 n_noiseC(float3 p, float scale, float detail, float rough, float lac, float dist) {
  return float3(n_noise(p, scale, detail, rough, lac, dist),
                n_noise(p + float3(31.4f, 15.9f, 26.5f), scale, detail, rough, lac, dist),
                n_noise(p + float3(35.8f, 97.9f, 32.3f), scale, detail, rough, lac, dist));
}
inline IC n_noiseC(IC, IF, IF, IF, IF, IF) { return IC(float3(0), float3(1)); }

// The two nearest cell points, and the color of the nearest.
inline float3 voronoiF(float3 p, float rnd, thread float3& col) {
  float3 f0 = floor(p);
  int3 i = int3(f0);
  float d1 = 1e9f, d2 = 1e9f;
  int3 best = i;
  for (int x = -1; x <= 1; x++)
    for (int y = -1; y <= 1; y++)
      for (int z = -1; z <= 1; z++) {
        int3 q = i + int3(x, y, z);
        float3 c = float3(x, y, z) + mix(float3(0.5f), hash3f(q), rnd) - (p - f0);
        float d = dot(c, c);
        if (d < d1) d2 = d1, d1 = d, best = q;
        else if (d < d2) d2 = d;
      }
  col = hash3f(best + int3(71, 113, 37));
  return float3(sqrt(d1), sqrt(d2), sqrt(d2) - sqrt(d1));
}
inline float n_voronoi(float3 p, float scale, float rnd, int mode) {
  float3 c;
  float3 d = voronoiF(p * scale, clamp(rnd, 0.0f, 1.0f), c);
  return mode == 0 ? d.x : mode == 1 ? d.y : d.z;
}
inline IF n_voronoi(IC p, IF scale, IF rnd, int mode) {
  if (scale.lo != scale.hi || rnd.lo != rnd.hi) return IF(0, 2.6f);
  float r = 0.5f * length(p.hi - p.lo) * abs(scale.lo) * (mode == 2 ? 2 : 1);
  if (r > 2) return IF(0, 2.6f);
  float v = n_voronoi(0.5f * (p.lo + p.hi), scale.lo, rnd.lo, mode);
  return IF(max(v - r, 0.0f), v + r);
}
inline float3 n_voronoiC(float3 p, float scale, float rnd) {
  float3 c;
  voronoiF(p * scale, clamp(rnd, 0.0f, 1.0f), c);
  return c;
}
inline IC n_voronoiC(IC, IF, IF) { return IC(float3(0), float3(1)); }

inline float n_wave(float3 p, float scale, float dist, float detail, float phase, int mode) {
  p *= scale;
  float x = mode == 0 ? (p.x + p.y + p.z) * 10 : length(p) * 20;
  x += phase;
  if (dist != 0) x += dist * fbm(p, max(detail, 0.0f), 0.5f, 2);
  return 0.5f + 0.5f * sin(x - 1.5707963f);
}
inline IF n_wave(IC, IF, IF, IF, IF, int) { return IF(0, 1); }

inline float n_gradient(float3 p, int mode) {
  switch (mode) {
    case 1: { float r = clamp(p.x, 0.0f, 1.0f); return r * r; }
    case 2: return m_smooth(p.x);
    case 3: return clamp((p.x + p.y) * 0.5f, 0.0f, 1.0f);
    case 4: return max(1 - length(p), 0.0f);
    case 5: { float r = max(1 - length(p), 0.0f); return r * r; }
    default: return clamp(p.x, 0.0f, 1.0f);
  }
}
inline IF n_gradient(IC p, int mode) {
  if (mode == 3) { IF s = m_sat((compX(p) + compY(p)) * IF(0.5f)); return s; }
  if (mode >= 4) {
    IF l = v_length(p);
    float a = max(1 - l.hi, 0.0f), b = max(1 - l.lo, 0.0f);
    return mode == 5 ? IF(a * a, b * b) : IF(a, b);
  }
  return IF(n_gradient(float3(p.lo.x, 0, 0), mode), n_gradient(float3(p.hi.x, 0, 0), mode));
}
inline float n_whitenoise(float3 p) { return hash3f(as_type<int3>(p)).x; }
inline IF n_whitenoise(IC) { return IF(0, 1); }

// ---- volume closures
struct Med {
  float3 ss;  // scattering
  float3 st;  // extinction
  float3 em;  // emission
  float g;
};
struct IMed {
  IC st;
  IC em;
};

inline Med medNone(Med) { return Med{float3(0), float3(0), float3(0), 0}; }
inline IMed medNone(IMed) { return IMed{IC(), IC()}; }

inline Med s_principled(float3 color, float density, float g, float3 absorb, float3 em) {
  float d = max(density, 0.0f);
  color = clamp(color, 0.0f, 1.0f);
  float3 a = (1 - color) * max(1 - sqrt(max(absorb, 0.0f)), 0.0f);
  return Med{color * d, (color + a) * d, max(em, 0.0f), clamp(g, -0.99f, 0.99f)};
}
inline IMed s_principled(IC color, IF density, IF, IC absorb, IC em) {
  float dl = max(density.lo, 0.0f), dh = max(density.hi, 0.0f);
  float3 kl = max(1 - sqrt(max(absorb.hi, 0.0f)), 0.0f), kh = max(1 - sqrt(max(absorb.lo, 0.0f)), 0.0f);
  float3 cl = clamp(color.lo, 0.0f, 1.0f), ch = clamp(color.hi, 0.0f, 1.0f);
  // c + (1-c)k rises with both c and k.
  return IMed{IC((cl + (1 - cl) * kl) * dl, (ch + (1 - ch) * kh) * dh), IC(max(em.lo, 0.0f), max(em.hi, 0.0f))};
}
inline Med s_scatter(float3 color, float density, float g) {
  float3 s = max(color, 0.0f) * max(density, 0.0f);
  return Med{s, s, float3(0), clamp(g, -0.99f, 0.99f)};
}
inline IMed s_scatter(IC color, IF density, IF) {
  return IMed{IC(max(color.lo, 0.0f) * max(density.lo, 0.0f), max(color.hi, 0.0f) * max(density.hi, 0.0f)), IC()};
}
inline Med s_absorb(float3 color, float density) {
  return Med{float3(0), max(1 - color, 0.0f) * max(density, 0.0f), float3(0), 0};
}
inline IMed s_absorb(IC color, IF density) {
  return IMed{IC(max(1 - color.hi, 0.0f) * max(density.lo, 0.0f), max(1 - color.lo, 0.0f) * max(density.hi, 0.0f)), IC()};
}
inline Med s_emit(float3 color, float strength) { return Med{float3(0), float3(0), max(color * strength, 0.0f), 0}; }
inline IMed s_emit(IC color, IF strength) {
  IC e = color * toC(strength);
  return IMed{IC(), IC(max(e.lo, 0.0f), max(e.hi, 0.0f))};
}
inline Med s_add(Med a, Med b) {
  float x = a.ss.x + a.ss.y + a.ss.z, y = b.ss.x + b.ss.y + b.ss.z;
  return Med{a.ss + b.ss, a.st + b.st, a.em + b.em, x + y > 0 ? (a.g * x + b.g * y) / (x + y) : 0};
}
inline IMed s_add(IMed a, IMed b) { return IMed{a.st + b.st, a.em + b.em}; }
inline Med s_scale(Med a, float f) { return Med{a.ss * f, a.st * f, a.em * f, a.g}; }
inline Med s_mix(Med a, Med b, float f) {
  f = clamp(f, 0.0f, 1.0f);
  return s_add(s_scale(a, 1 - f), s_scale(b, f));
}
inline IMed s_mix(IMed a, IMed b, IF f) {
  f = m_sat(f);
  IC x = toC(f), y = toC(IF(1 - f.hi, 1 - f.lo));
  return IMed{a.st * y + b.st * x, a.em * y + b.em * x};
}
