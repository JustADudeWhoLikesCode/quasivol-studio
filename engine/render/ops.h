// Every operation a material can use: name, result and arguments.
//
//   F number   C color or vector   S volume shader   I whole number   L color table
//
// The node compiler writes materials as a list of these. For Metal that list
// becomes source code; the CPU renderer runs it directly (cpu_kernels.cpp).
// The functions themselves are in shaders/nodes.metal.
#pragma once

#define QV_OPS(O1, O2, O3, O4, O5, O6, O8)                                                                    \
  O1(toF, F, C) O1(toC, C, F) O1(compX, F, C) O1(compY, F, C) O1(compZ, F, C) O3(combine, C, F, F, F)          \
  O2(c_add, C, C, C) O2(c_sub, C, C, C) O2(c_mul, C, C, C) O2(c_scale, C, C, F)                                \
  O2(m_add, F, F, F) O2(m_sub, F, F, F) O2(m_mul, F, F, F) O2(m_div, F, F, F) O3(m_madd, F, F, F, F)           \
  O2(m_pow, F, F, F) O2(m_log, F, F, F) O1(m_sqrt, F, F) O1(m_invsqrt, F, F) O1(m_abs, F, F) O1(m_exp, F, F)   \
  O2(m_min, F, F, F) O2(m_max, F, F, F) O2(m_lt, F, F, F) O2(m_gt, F, F, F) O1(m_sign, F, F)                   \
  O3(m_compare, F, F, F, F) O3(m_smin, F, F, F, F) O3(m_smax, F, F, F, F) O1(m_round, F, F) O1(m_floor, F, F)  \
  O1(m_ceil, F, F) O1(m_trunc, F, F) O1(m_fract, F, F) O2(m_mod, F, F, F) O3(m_wrap, F, F, F, F)               \
  O2(m_snap, F, F, F) O2(m_pingpong, F, F, F) O1(m_sin, F, F) O1(m_cos, F, F) O1(m_tan, F, F)                  \
  O1(m_asin, F, F) O1(m_acos, F, F) O1(m_atan, F, F) O2(m_atan2, F, F, F) O1(m_tanh, F, F)                     \
  O1(m_radians, F, F) O1(m_degrees, F, F) O1(m_sat, F, F) O3(m_clamp, F, F, F, F)                              \
  O8(n_maprange, F, F, F, F, F, F, I, F, I) O2(n_ramp, C, L, F) O2(n_rampA, F, L, F) O2(n_blackbody, C, L, F)  \
  O4(n_mix, C, C, C, F, I) O5(n_hsv, C, C, F, F, F, F) O2(n_gamma, C, C, F) O3(n_brightcontrast, C, C, F, F)   \
  O2(n_invert, C, C, F) O2(v_dot, F, C, C) O1(v_length, F, C) O1(v_normalize, C, C) O2(v_cross, C, C, C)       \
  O1(v_abs, C, C) O2(v_min, C, C, C) O2(v_max, C, C, C) O4(n_mapping, C, C, C, C, C)                           \
  O6(n_noise, F, C, F, F, F, F, F) O6(n_noiseC, C, C, F, F, F, F, F) O4(n_voronoi, F, C, F, F, I)              \
  O3(n_voronoiC, C, C, F, F) O6(n_wave, F, C, F, F, F, F, I) O2(n_gradient, F, C, I) O1(n_whitenoise, F, C)    \
  O5(s_principled, S, C, F, F, C, C) O3(s_scatter, S, C, F, F) O2(s_absorb, S, C, F) O2(s_emit, S, C, F)       \
  O2(s_add, S, S, S) O3(s_mix, S, S, S, F)

namespace qv {
enum class Op : unsigned short {
  sample,  // a grid, argument: slot
  none,    // an empty shader
  ctxNorm, ctxLocal, ctxWorld, frame, time,
#define QV_NAME(n, ...) n,
  QV_OPS(QV_NAME, QV_NAME, QV_NAME, QV_NAME, QV_NAME, QV_NAME, QV_NAME)
#undef QV_NAME
  count
};

// One step of a material as the CPU renderer reads it. Arguments with the top
// bit set are entries of the parameter table; others are earlier results.
struct ProgramStep {
  unsigned short op, out;
  unsigned arg[8];
};
constexpr unsigned kParamBit = 0x80000000u;
constexpr unsigned kMaxRegisters = 250;
}  // namespace qv
