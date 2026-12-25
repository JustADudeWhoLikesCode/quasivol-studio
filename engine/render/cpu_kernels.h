// The entry points of the shaders when they run on the processor (see cpu_kernels.cpp).
#pragma once

#include <cstdint>
#include <string>

namespace qv {

struct CpuImage {
  void* data = nullptr;  // four floats per pixel
  uint32_t width = 0, height = 0;
};
struct CpuArgs {
  const void* data[12] = {};
  CpuImage image[4];
};
// Runs items [begin, end) of row y in layer z.
using CpuKernel = void (*)(const CpuArgs&, uint32_t begin, uint32_t end, uint32_t y, uint32_t z);
struct CpuKernels {
  CpuKernel buildRange, buildMajorant, mergeMajorant, buildProxy, testBounds, trace, shade;
};
CpuKernel findCpuKernel(const std::string& name, bool emission, bool biased, bool manyVolumes);

}  // namespace qv
