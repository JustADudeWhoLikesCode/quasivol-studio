// The shader structures as the renderer's own C++ code sees them: pointers are
// plain 64-bit addresses, on the GPU or in memory.
#pragma once

#include "msl.h"

namespace gpu {
using namespace msl;
#define GPU_PTR(T) uint64_t
#include "shaders/gpu_types.h"
#undef GPU_PTR
#undef GPU_TYPES_H

struct BuildArgs {
  uint volume = 0, slot = 0, first = 0, pad = 0;
  float frame = 0, time = 0, cq = 1.6f;
  uint seed = 1;
};
struct ProxyArgs {
  uint volume = 0, capacity = 0, samples = 8, seed = 1;
  packed_uint3 dim{};
  float size = 1, frame = 0, time = 0;
  uint first = 0, pad = 0;
};
struct ConvergeArgs {
  uint width = 0, height = 0;
  float threshold = 0, exposure = 1;
  uint wantError = 0;
};
}  // namespace gpu

namespace qv {
using msl::float3;
using msl::float4;
}  // namespace qv
