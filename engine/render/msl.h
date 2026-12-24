// The part of the Metal shading language that the shaders use, in C++.
//
// The renderer has one set of shaders. On a Mac they are compiled for the GPU at
// run time; for the CPU renderer this header lets a C++ compiler read the same
// files (see cpu_kernels.cpp). It needs Clang, for its vector types.
#pragma once

#ifndef __clang__
#error "QuasiVol Studio needs the Clang compiler (its vector types are used by the renderer)."
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include "../platform/half.h"

namespace msl {

using uint = uint32_t;
using uchar = uint8_t;
#define QV_VEC(T, N) typedef T T##N __attribute__((ext_vector_type(N)))
QV_VEC(float, 2);
QV_VEC(float, 3);
QV_VEC(float, 4);
QV_VEC(int, 2);
QV_VEC(int, 3);
QV_VEC(int, 4);
QV_VEC(uint, 2);
QV_VEC(uint, 3);
QV_VEC(uint, 4);
#undef QV_VEC

using half = qv::Half;
struct half2 {
  half x, y;
  half2() = default;
  half2(half a) : x(a), y(a) {}
  half2(half a, half b) : x(a), y(b) {}
};
struct packed_uint3 {
  uint x, y, z;
};

template <class T>
struct VecInfo {
  static constexpr int n = 1;
  using E = T;
};
#define QV_INFO(T, N)               \
  template <>                       \
  struct VecInfo<T##N> {            \
    static constexpr int n = N;     \
    using E = T;                    \
  };
QV_INFO(float, 2) QV_INFO(float, 3) QV_INFO(float, 4) QV_INFO(int, 2) QV_INFO(int, 3) QV_INFO(int, 4)
QV_INFO(uint, 2) QV_INFO(uint, 3) QV_INFO(uint, 4)
#undef QV_INFO

// As on the graphics card: too large numbers become the largest, NaN becomes 0.
template <class E, class T>
inline __attribute__((always_inline)) E toElement(T x) {
  if constexpr (std::is_same_v<E, int> && std::is_same_v<T, float>)
    return x >= 2147483648.f ? 2147483647 : x > -2147483648.f ? int(x) : x == x ? -2147483647 - 1 : 0;
  else return E(x);
}

// vec<float3>(a, b, c), vec<float4>(xyz, w), vec<float3>(1), vec<uint3>(anInt3)
template <class V, class... A>
inline __attribute__((always_inline)) V vec(A... a) {
  using E = typename VecInfo<V>::E;
  V r;
  if constexpr (sizeof...(A) == 1 && ((VecInfo<A>::n == 1) && ...)) {
    r = (V)((toElement<E>(a), ...));
  } else {
    int i = 0;
    auto put = [&](auto x) {
      if constexpr (VecInfo<decltype(x)>::n == 1) r[i++] = toElement<E>(x);
      else
        for (int k = 0; k < VecInfo<decltype(x)>::n; k++) r[i++] = toElement<E>(x[k]);
    };
    (put(a), ...);
  }
  return r;
}
template <class V>
inline V vec(half2 h) { V r; r[0] = h.x, r[1] = h.y; return r; }
template <class V>
inline V vec(packed_uint3 p) { V r; r[0] = p.x, r[1] = p.y, r[2] = p.z; return r; }

template <class T, class U>
inline T as_type(U u) { return __builtin_bit_cast(T, u); }

// ---- matrices, column major
struct float4x4 {
  float4 columns[4];
  float4& operator[](int i) { return columns[i]; }
  const float4& operator[](int i) const { return columns[i]; }
};
inline float4 operator*(const float4x4& m, float4 v) {
  return m.columns[0] * v.x + m.columns[1] * v.y + m.columns[2] * v.z + m.columns[3] * v.w;
}
inline float4x4 operator*(const float4x4& a, const float4x4& b) {
  float4x4 r;
  for (int i = 0; i < 4; i++) r.columns[i] = a * b.columns[i];
  return r;
}
struct float3x3 {
  float3 c0, c1, c2;
  float3x3(float3 a, float3 b, float3 c) : c0(a), c1(b), c2(c) {}
};
inline float3 operator*(const float3x3& m, float3 v) { return m.c0 * v.x + m.c1 * v.y + m.c2 * v.z; }

// ---- functions of one value or of every component
#define QV_EACH1(name, expr)                                          \
  inline float name(float x) { return expr; }                         \
  inline float2 name(float2 v) { return vec<float2>(name(v.x), name(v.y)); } \
  inline float3 name(float3 v) { return vec<float3>(name(v.x), name(v.y), name(v.z)); } \
  inline float4 name(float4 v) { return vec<float4>(name(v.x), name(v.y), name(v.z), name(v.w)); }
QV_EACH1(floor, __builtin_floorf(x))
QV_EACH1(ceil, __builtin_ceilf(x))
QV_EACH1(trunc, __builtin_truncf(x))
QV_EACH1(round, __builtin_roundf(x))
QV_EACH1(fract, x - __builtin_floorf(x))
QV_EACH1(sqrt, __builtin_sqrtf(x))
QV_EACH1(sin, std::sin(x))
QV_EACH1(cos, std::cos(x))
QV_EACH1(tan, std::tan(x))
QV_EACH1(asin, std::asin(x))
QV_EACH1(acos, std::acos(x))
QV_EACH1(atan, std::atan(x))
QV_EACH1(tanh, std::tanh(x))
QV_EACH1(exp, std::exp(x))
QV_EACH1(exp2, std::exp2(x))
QV_EACH1(log, std::log(x))
QV_EACH1(log2, std::log2(x))
QV_EACH1(sign, x > 0 ? 1.0f : x < 0 ? -1.0f : 0.0f)
#undef QV_EACH1
inline float abs(float x) { return __builtin_fabsf(x); }
inline int abs(int x) { return x < 0 ? -x : x; }
inline float3 abs(float3 v) { return as_type<float3>(as_type<int3>(v) & 0x7fffffff); }
inline float pow(float a, float b) { return std::pow(a, b); }
inline float3 pow(float3 a, float b) { return vec<float3>(pow(a.x, b), pow(a.y, b), pow(a.z, b)); }
inline float atan2(float a, float b) { return std::atan2(a, b); }
inline float fmod(float a, float b) { return std::fmod(a, b); }
inline int clz(uint x) { return x ? __builtin_clz(x) : 32; }

// ---- comparisons and choices. Vector comparisons give 0 or -1 per component.
inline int3 isfinite(float3 v) { return (as_type<int3>(v) & 0x7f800000) != 0x7f800000; }
inline bool isfinite(float v) { return (as_type<int>(v) & 0x7f800000) != 0x7f800000; }
inline bool any(int2 v) { return (v.x | v.y) != 0; }
inline bool any(int3 v) { return (v.x | v.y | v.z) != 0; }
inline bool all(int2 v) { return (v.x & v.y) != 0; }
inline bool all(int3 v) { return (v.x & v.y & v.z) != 0; }
inline float3 select(float3 a, float3 b, int3 c) { return as_type<float3>((as_type<int3>(a) & ~c) | (as_type<int3>(b) & c)); }

inline float min(float a, float b) { return b < a ? b : a; }
inline float max(float a, float b) { return a < b ? b : a; }
inline int min(int a, int b) { return b < a ? b : a; }
inline int max(int a, int b) { return a < b ? b : a; }
inline uint min(uint a, uint b) { return b < a ? b : a; }
inline uint max(uint a, uint b) { return a < b ? b : a; }
#define QV_MINMAX(V, M)                                                                       \
  inline V min(V a, V b) { const M c = M(b < a); return as_type<V>((as_type<M>(a) & ~c) | (as_type<M>(b) & c)); } \
  inline V max(V a, V b) { const M c = M(a < b); return as_type<V>((as_type<M>(a) & ~c) | (as_type<M>(b) & c)); }
QV_MINMAX(float3, int3)
QV_MINMAX(float4, int4)
QV_MINMAX(int2, int2)
QV_MINMAX(int3, int3)
QV_MINMAX(uint2, int2)
QV_MINMAX(uint3, int3)
#undef QV_MINMAX
inline float3 min(float3 a, float b) { return min(a, (float3)b); }
inline float3 max(float3 a, float b) { return max(a, (float3)b); }
inline float min3(float a, float b, float c) { return min(a, min(b, c)); }
inline float max3(float a, float b, float c) { return max(a, max(b, c)); }

inline float clamp(float x, float a, float b) { return min(max(x, a), b); }
inline int clamp(int x, int a, int b) { return min(max(x, a), b); }
inline float3 clamp(float3 x, float a, float b) { return min(max(x, a), b); }
inline float3 clamp(float3 x, float a, float3 b) { return min(max(x, a), b); }
inline int2 clamp(int2 x, int2 a, int2 b) { return min(max(x, a), b); }
inline int3 clamp(int3 x, int3 a, int3 b) { return min(max(x, a), b); }

inline float mix(float a, float b, float t) { return a + (b - a) * t; }
inline float3 mix(float3 a, float3 b, float t) { return a + (b - a) * t; }
inline float3 mix(float a, float3 b, float t) { return a + (b - a) * t; }
inline float3 mix(float3 a, float3 b, float3 t) { return a + (b - a) * t; }
inline float4 mix(float4 a, float4 b, float t) { return a + (b - a) * t; }

inline float dot(float3 a, float3 b) { const float3 p = a * b; return p.x + p.y + p.z; }
inline float dot(float3 a, float b) { return dot(a, (float3)b); }
inline float length(float3 a) { return sqrt(dot(a, a)); }
inline float3 normalize(float3 a) { return a * (1.0f / length(a)); }
inline float3 cross(float3 a, float3 b) { return a.yzx * b.zxy - a.zxy * b.yzx; }

// ---- atomics
using std::atomic_uint;
using std::memory_order_relaxed;
inline uint atomic_fetch_add_explicit(atomic_uint* a, uint v, std::memory_order o) { return a->fetch_add(v, o); }
inline void atomic_fetch_max_explicit(atomic_uint* a, uint v, std::memory_order o) {
  uint c = a->load(o);
  while (c < v && !a->compare_exchange_weak(c, v, o)) {}
}

// ---- images: four floats per pixel
enum class access { sample, read, write };
enum class coord { normalized };
enum class address { repeat, clamp_to_edge };
enum class s_address { repeat, clamp_to_edge };
enum class t_address { repeat, clamp_to_edge };
enum class filter { linear };
struct sampler {
  bool wrapX = false;
  template <class... A>
  constexpr sampler(A... a) { (set(a), ...); }
  constexpr void set(s_address a) { wrapX = a == s_address::repeat; }
  template <class T>
  constexpr void set(T) {}
};
struct level {
  explicit level(float) {}
};
struct Image {
  float4* data;
  uint width, height;
};
template <class T, access A = access::sample>
struct texture2d {
  Image im;
  uint get_width() const { return im.width; }
  uint get_height() const { return im.height; }
  float4 read(uint2 p) const { return im.data[p.y * im.width + p.x]; }
  void write(float4 c, uint2 p) const { im.data[p.y * im.width + p.x] = c; }
  float4 sample(const sampler& s, float2 uv, level = level(0)) const {
    const int w = int(im.width), h = int(im.height);
    const float x = uv.x * float(w) - 0.5f, y = clamp(uv.y * float(h) - 0.5f, 0.0f, float(h - 1));
    const float fx = floor(x), fy = floor(y);
    int x0 = int(fx), x1 = x0 + 1;
    const int y0 = int(fy), y1 = min(y0 + 1, h - 1);
    if (s.wrapX) x0 = ((x0 % w) + w) % w, x1 = ((x1 % w) + w) % w;
    else x0 = clamp(x0, 0, w - 1), x1 = clamp(x1, 0, w - 1);
    const float4 *a = im.data + size_t(y0) * size_t(w), *b = im.data + size_t(y1) * size_t(w);
    return mix(mix(a[x0], a[x1], x - fx), mix(b[x0], b[x1], x - fx), y - fy);
  }
};

constexpr float M_PI_F_ = 3.14159265358979323846f;

}  // namespace msl
