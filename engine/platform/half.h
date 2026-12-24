// 16-bit floats. Uses the hardware type where there is one, otherwise integer maths.
#pragma once

#include <cstdint>
#include <cstring>

namespace qv {

inline float halfToFloat(uint16_t h) {
#if defined(__aarch64__) || defined(__F16C__)
  _Float16 f;
  std::memcpy(&f, &h, 2);
  return float(f);
#else
  // Shift into place, then let the FPU rescale the exponent (handles denormals too).
  uint32_t u = uint32_t(h & 0x7fff) << 13, magic = 113u << 23;
  const uint32_t exp = u & (0x7c00u << 13);
  float f, m;
  u += 112u << 23;
  if (exp == (0x7c00u << 13)) {
    u += 112u << 23;
  } else if (exp == 0) {
    u += 1u << 23;
    std::memcpy(&f, &u, 4);
    std::memcpy(&m, &magic, 4);
    f -= m;
    std::memcpy(&u, &f, 4);
  }
  u |= uint32_t(h & 0x8000) << 16;
  std::memcpy(&f, &u, 4);
  return f;
#endif
}

inline uint16_t floatToHalf(float v) {
#if defined(__aarch64__) || defined(__F16C__)
  const _Float16 f = _Float16(v);
  uint16_t h;
  std::memcpy(&h, &f, 2);
  return h;
#else
  uint32_t u;
  std::memcpy(&u, &v, 4);
  const uint16_t sign = uint16_t((u >> 16) & 0x8000);
  u &= 0x7fffffff;
  if (u >= 0x7f800000) return uint16_t(sign | 0x7c00 | (u > 0x7f800000 ? 0x200 : 0));
  if (u >= 0x477ff000) return uint16_t(sign | 0x7c00);  // rounds to infinity
  if (u < 0x38800000) {                                  // denormal or zero
    float f, m = 0.5f;
    std::memcpy(&f, &u, 4);
    f += m;  // the addition rounds to the right bit
    std::memcpy(&u, &f, 4);
    uint32_t b;
    std::memcpy(&b, &m, 4);
    return uint16_t(sign | (u - b));
  }
  const uint32_t r = u - (112u << 23);
  return uint16_t(sign | ((r + 0xfff + ((r >> 13) & 1)) >> 13));  // to nearest, ties to even
#endif
}

struct Half {
  uint16_t bits;
  Half() = default;
  Half(float f) : bits(floatToHalf(f)) {}
  operator float() const { return halfToFloat(bits); }
};
static_assert(sizeof(Half) == 2);

}  // namespace qv
