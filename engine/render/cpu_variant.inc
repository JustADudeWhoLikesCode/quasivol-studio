// One combination of the path tracer; included by cpu_kernels.cpp.
#define VOLUME_COUNT QV_VOLUMES
#if NUM_VOLUMES > 1
#define QV_VOLUMES F.numVolumes
#else
#define QV_VOLUMES 1u
#endif
namespace msl {
namespace NS {
#include "shaders/volume.metal"
#include "shaders/trace.metal"

inline qv::CpuKernels kernels() {
  using qv::CpuArgs;
  qv::CpuKernels k{};
#define V static_cast<const GPUVolume*>(a.data[0])
#define A(T) *static_cast<const T*>(a.data[1])
#define EACH for (uint32_t x = b; x < e; x++)
  k.buildRange = [](const CpuArgs& a, uint32_t b, uint32_t e, uint32_t, uint32_t) { EACH buildRange(V, A(BuildArgs), x); };
  k.buildMajorant = [](const CpuArgs& a, uint32_t b, uint32_t e, uint32_t, uint32_t) { EACH buildMajorant(V, A(BuildArgs), x); };
  k.mergeMajorant = [](const CpuArgs& a, uint32_t b, uint32_t e, uint32_t y, uint32_t z) { EACH mergeMajorant(V, A(BuildArgs), uint3(x, y, z)); };
  k.testBounds = [](const CpuArgs& a, uint32_t b, uint32_t e, uint32_t, uint32_t) {
    EACH testBounds(V, A(BuildArgs), static_cast<atomic_uint*>(const_cast<void*>(a.data[2])), x);
  };
#if HAS_EMISSION
  k.buildProxy = [](const CpuArgs& a, uint32_t b, uint32_t e, uint32_t, uint32_t) {
    EACH buildProxy(V, A(ProxyArgs), *static_cast<atomic_uint*>(const_cast<void*>(a.data[2])), static_cast<GPUEmitCell*>(const_cast<void*>(a.data[3])), x);
  };
#endif
  k.trace = [](const CpuArgs& a, uint32_t b, uint32_t e, uint32_t, uint32_t) {
    auto f = [&](int i) { return static_cast<float4*>(const_cast<void*>(a.data[i])); };
    const texture2d<float> env{{static_cast<float4*>(a.image[0].data), a.image[0].width, a.image[0].height}};
    EACH trace(*static_cast<const GPUFrame*>(a.data[0]), static_cast<const GPUVolume*>(a.data[1]), static_cast<const GPULight*>(a.data[2]),
               static_cast<const GPUEnvCell*>(a.data[3]), static_cast<const uint*>(a.data[4]), *static_cast<const GPUDispatch*>(a.data[5]),
               f(6), f(7), f(8), f(9), env, x);
  };
#undef V
#undef A
#undef EACH
  return k;
}
}  // namespace NS
}  // namespace msl
#undef VOLUME_COUNT
#undef QV_VOLUMES
#undef HAS_EMISSION
#undef BIASED
#undef NUM_VOLUMES
#undef NS
