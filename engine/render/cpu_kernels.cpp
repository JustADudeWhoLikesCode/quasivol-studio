// The shaders compiled as C++, for computers without a supported GPU.
//
// Paths differ a lot between scenes with one or many volumes, with or without
// emission, exact or biased. The GPU gets a program for exactly the scene; here
// the eight combinations are compiled ahead of time.
#include "cpu_kernels.h"

#include "msl.h"
#include "ops.h"

#pragma clang diagnostic ignored "-Wunknown-attributes"
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-variable"
#pragma clang diagnostic ignored "-Wunused-const-variable"
#pragma clang diagnostic ignored "-Wignored-attributes"
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Wmissing-field-initializers"

#define float2(...) vec<float2>(__VA_ARGS__)
#define float3(...) vec<float3>(__VA_ARGS__)
#define float4(...) vec<float4>(__VA_ARGS__)
#define int2(...) vec<int2>(__VA_ARGS__)
#define int3(...) vec<int3>(__VA_ARGS__)
#define uint2(...) vec<uint2>(__VA_ARGS__)
#define uint3(...) vec<uint3>(__VA_ARGS__)
#define constant const
#define device
#define thread
#define kernel inline
#define M_PI_F M_PI_F_
#define GPU_PTR(T) T*

namespace msl {
#include "shaders/gpu_types.h"
#include "shaders/nodes.metal"

namespace {
// ---- running a material's steps
template <char T> struct Value;    // ordinary values
template <char T> struct Range;    // guaranteed bounds
template <> struct Value<'F'> { using type = float; };
template <> struct Value<'C'> { using type = float3; };
template <> struct Value<'S'> { using type = Med; };
template <> struct Range<'F'> { using type = IF; };
template <> struct Range<'C'> { using type = IC; };
template <> struct Range<'S'> { using type = IMed; };

struct alignas(16) Slot {
  unsigned char bytes[64];
};
static_assert(sizeof(Med) <= 64 && sizeof(IMed) <= 64);

// Runs a compiled material step by step, for processors that can't build shaders.
template <template <char> class Kind>
struct Machine {
  const float4* params;
  const float4* luts;
  Slot r[qv::kMaxRegisters];  // deliberately not cleared

  Machine(const float4* p, const float4* l) : params(p), luts(l) {}

  template <char T>
  inline auto get(uint a) const {
    if constexpr (T == 'I') return int(a);
    else if constexpr (T == 'L') return luts + size_t(a) * kLutStride;
    else {
      using V = typename Kind<T>::type;
      if (a & qv::kParamBit) {
        const float4 p = params[a & ~qv::kParamBit];
        if constexpr (T == 'F') return V(p.x);
        else if constexpr (T == 'C') return V(p.xyz);
        else return medNone(V());
      }
      V v;
      memcpy(&v, r[a].bytes, sizeof v);
      return v;
    }
  }
  template <class V>
  inline void put(uint o, const V& v) { memcpy(r[o].bytes, &v, sizeof v); }

  template <class Volume, class C>
  inline void run(const Volume& V, const C& c) {
    using qv::Op;
    using S = typename Kind<'S'>::type;
    using F = typename Kind<'F'>::type;
    const uint* head = V.program;
    const uint n = head[0];
    const qv::ProgramStep* step = reinterpret_cast<const qv::ProgramStep*>(head + 2);
#define G(T, i) get<#T[0]>(s.arg[i])
#define O1(n, R, A) case Op::n: put(s.out, n(G(A, 0))); break;
#define O2(n, R, A, B) case Op::n: put(s.out, n(G(A, 0), G(B, 1))); break;
#define O3(n, R, A, B, C) case Op::n: put(s.out, n(G(A, 0), G(B, 1), G(C, 2))); break;
#define O4(n, R, A, B, C, D) case Op::n: put(s.out, n(G(A, 0), G(B, 1), G(C, 2), G(D, 3))); break;
#define O5(n, R, A, B, C, D, E) case Op::n: put(s.out, n(G(A, 0), G(B, 1), G(C, 2), G(D, 3), G(E, 4))); break;
#define O6(n, R, A, B, C, D, E, F_) case Op::n: put(s.out, n(G(A, 0), G(B, 1), G(C, 2), G(D, 3), G(E, 4), G(F_, 5))); break;
#define O8(n, R, A, B, C, D, E, F_, G_, H) \
  case Op::n: put(s.out, n(G(A, 0), G(B, 1), G(C, 2), G(D, 3), G(E, 4), G(F_, 5), G(G_, 6), G(H, 7))); break;
    for (uint i = 0; i < n; i++) {
      const qv::ProgramStep& s = step[i];
      switch (Op(s.op)) {
        case Op::sample: put(s.out, volSample(V, s.arg[0], c)); break;
        case Op::none: put(s.out, medNone(S())); break;
        case Op::ctxNorm: put(s.out, ctxNorm(V, c)); break;
        case Op::ctxLocal: put(s.out, ctxLocal(V, c)); break;
        case Op::ctxWorld: put(s.out, ctxWorld(V, c)); break;
        case Op::frame: put(s.out, F(c.frame)); break;
        case Op::time: put(s.out, F(c.time)); break;
          QV_OPS(O1, O2, O3, O4, O5, O6, O8)
        case Op::count: break;
      }
    }
#undef G
#undef O1
#undef O2
#undef O3
#undef O4
#undef O5
#undef O6
#undef O8
  }
};
}  // namespace

}  // namespace msl

#define QV_CPU_GRAPHS
#define INNER_STEPS 4

// clang-format off
#define HAS_EMISSION 0
#define BIASED 0
#define NUM_VOLUMES 1
#define NS v000
#include "cpu_variant.inc"
#define HAS_EMISSION 0
#define BIASED 1
#define NUM_VOLUMES 1
#define NS v010
#include "cpu_variant.inc"
#define HAS_EMISSION 1
#define BIASED 0
#define NUM_VOLUMES 1
#define NS v001
#include "cpu_variant.inc"
#define HAS_EMISSION 1
#define BIASED 1
#define NUM_VOLUMES 1
#define NS v011
#include "cpu_variant.inc"
#define HAS_EMISSION 0
#define BIASED 0
#define NUM_VOLUMES 8
#define NS v100
#include "cpu_variant.inc"
#define HAS_EMISSION 0
#define BIASED 1
#define NUM_VOLUMES 8
#define NS v110
#include "cpu_variant.inc"
#define HAS_EMISSION 1
#define BIASED 0
#define NUM_VOLUMES 8
#define NS v101
#include "cpu_variant.inc"
#define HAS_EMISSION 1
#define BIASED 1
#define NUM_VOLUMES 8
#define NS v111
#include "cpu_variant.inc"
// clang-format on

namespace msl {
namespace post {
#include "shaders/post.metal"
}
}  // namespace msl

namespace qv {
using namespace msl;

namespace {
template <class T>
const T& bytes(const CpuArgs& a, int i) { return *static_cast<const T*>(a.data[i]); }
template <class T>
T* buffer(const CpuArgs& a, int i) { return static_cast<T*>(const_cast<void*>(a.data[i])); }
template <msl::access A = msl::access::sample>
texture2d<float, A> image(const CpuArgs& a, int i) {
  const CpuImage& m = a.image[i];
  return {{static_cast<float4*>(m.data), m.width, m.height}};
}
}  // namespace

// The right version of a kernel: with or without own light, for one volume or many.
CpuKernel findCpuKernel(const std::string& name, bool emission, bool biased, bool many) {
  const int v = (many ? 4 : 0) | (biased ? 2 : 0) | (emission ? 1 : 0);
  static const CpuKernels all[8] = {v000::kernels(), v001::kernels(), v010::kernels(), v011::kernels(),
                                    v100::kernels(), v101::kernels(), v110::kernels(), v111::kernels()};
  const CpuKernels& k = all[v];
  if (name == "buildRange") return k.buildRange;
  if (name == "buildMajorant") return k.buildMajorant;
  if (name == "mergeMajorant") return k.mergeMajorant;
  if (name == "buildProxy") return k.buildProxy;
  if (name == "testBounds") return k.testBounds;
  if (name == "trace") return k.trace;
  if (name == "shade") return k.shade;
  using namespace msl::post;
#define ROW [](const CpuArgs& a, uint32_t b, uint32_t e, uint32_t y, uint32_t)
#define EACH for (uint32_t x = b; x < e; x++)
  if (name == "convergence")
    return ROW { EACH convergence(buffer<float4>(a, 0), buffer<float4>(a, 1), buffer<float4>(a, 2), buffer<uchar>(a, 3), bytes<ConvergeArgs>(a, 4), buffer<float>(a, 5), vec<msl::uint2>(x, y)); };
  if (name == "resolve")
    return ROW { EACH resolve(buffer<float4>(a, 0), buffer<float4>(a, 1), buffer<float4>(a, 2), buffer<float4>(a, 3), buffer<float4>(a, 4), buffer<float4>(a, 5), x); };
  if (name == "bloomPrefilter")
    return ROW { EACH bloomPrefilter(buffer<float4>(a, 0), bytes<GPUBloom>(a, 1), bytes<msl::uint2>(a, 2), image<msl::access::write>(a, 0), vec<msl::uint2>(x, y)); };
  if (name == "bloomDown") return ROW { EACH bloomDown(image(a, 0), image<msl::access::write>(a, 1), vec<msl::uint2>(x, y)); };
  if (name == "bloomUp")
    return ROW { EACH bloomUp(image(a, 0), image(a, 1), image<msl::access::write>(a, 2), bytes<GPUBloom>(a, 0), vec<msl::uint2>(x, y)); };
  if (name == "present")
    return ROW { EACH present(buffer<float4>(a, 0), bytes<GPUPost>(a, 1), buffer<float4>(a, 2), image(a, 0), image<msl::access::write>(a, 1), vec<msl::uint2>(x, y)); };
#undef ROW
#undef EACH
  return nullptr;
}

}  // namespace qv
