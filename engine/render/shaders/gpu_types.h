// Structures shared by the renderer and its shaders.
#ifndef GPU_TYPES_H
#define GPU_TYPES_H

#ifdef __METAL_VERSION__
#define GPU_PTR(T) device T*
typedef float4x4 gpu_mat4;
typedef float4 gpu_f4;
typedef int4 gpu_i4;
typedef uint gpu_u32;
#else
// Included from C++ (render/gpu.h, render/cpu_kernels.cpp), which define GPU_PTR.
typedef float4x4 gpu_mat4;
typedef float4 gpu_f4;
typedef int4 gpu_i4;
typedef uint gpu_u32;
#endif

#define VT_MAX_GRIDS 8
#define VT_MAX_LIGHTS 64

typedef struct {
  GPU_PTR(const uint2) top;
  GPU_PTR(const uint2) nodes;
  GPU_PTR(const gpu_u32) leaves;
  GPU_PTR(gpu_u32) range;     // half lo | half hi per majorant cell
  gpu_i4 topMin;              // w: 1 if aligned with the reference grid
  gpu_i4 topDim;
  gpu_i4 offset;              // reference voxel -> grid voxel when aligned
  gpu_mat4 refToGrid;         // reference space -> grid index space
  float scale;
  float outside;
  float pad0, pad1;
} GPUGrid;

// "Reference space" (M space) is the finest used grid's voxel space, shifted so
// the volume's padded bounds start at 0. Voxel i covers [i, i+1).
typedef struct {
  gpu_mat4 worldToRef;
  gpu_mat4 refToWorld;
  gpu_mat4 refToLocal;
  gpu_f4 boxMax;              // extent in reference space, w: majorant cell size
  gpu_i4 majDim;              // majorant cells, w: interpolation 0/1/2
  gpu_f4 normScale;           // reference space -> 0..1, w: world size of a voxel
  GPU_PTR(gpu_u32) maj;       // packed majorant cells
  GPU_PTR(float) emitMax;     // emission bound per cell (build only)
  GPU_PTR(const gpu_f4) params;
  GPU_PTR(const gpu_f4) luts;
  GPU_PTR(const gpu_u32) program;  // the material for the CPU renderer
  GPU_PTR(const gpu_u32) reserved;
  GPUGrid grids[VT_MAX_GRIDS];
} GPUVolume;

typedef struct {
  gpu_f4 position;   // w: type 0 point, 1 spot, 2 sun
  gpu_f4 direction;  // axis the light points along, w: radius (sun: cos of half angle)
  gpu_f4 color;      // intensity (sun: irradiance), w: spot cos outer
  gpu_f4 extra;      // x: spot cos inner
} GPULight;

typedef struct {
  float prob;
  gpu_u32 alias;
  float pdf;         // solid-angle density times sin(theta)
  float pad;
} GPUEnvCell;

typedef struct {
  gpu_u32 xy;        // proxy cell coordinates
  gpu_u32 zv;        // z | volume << 16
  gpu_u32 rgb;       // rgb9e5 emission
  float prob;        // alias table
  gpu_u32 alias;
} GPUEmitCell;

typedef struct {
  // Camera
  gpu_mat4 camToWorld;
  gpu_f4 camera;       // x,y: half-width/height at unit distance, z: lens radius, w: focus distance
  gpu_f4 film;         // x,y: resolution, z: filter width in pixels, w: pixel footprint per distance
  gpu_u32 numVolumes;  // used by the CPU renderer; compiled into Metal shaders
  gpu_u32 pad0, pad1, pad2;
  // Environment
  gpu_f4 envRotation;  // x: cos, y: sin, z: strength, w: mean luminance
  gpu_u32 envW, envH;
  gpu_u32 envVisible;
  gpu_u32 numLights;
  // Emission proxy
  GPU_PTR(const GPUEmitCell) emitCells;
  gpu_u32 emitCount;
  float emitTotal;     // sum of luminance * cell volume (world units)
  gpu_f4 emitCenter;   // xyz, w: radius
  float emitSize[8];   // proxy cell size in reference voxels, per volume
  float emitVolume[8]; // proxy cell volume in world units, per volume
  float emitNear[8];   // near-field radius (world), per volume
  // Sampling
  gpu_u32 seed;
  gpu_u32 maxBounces;
  gpu_u32 rrStart;
  gpu_u32 simStart;    // bounce at which anisotropy is reduced
  float simAmount;
  float clampDirect;
  float clampIndirect;
  float stepRate;      // biased mode, in voxels
  float shadowStepRate;
  gpu_u32 maxSteps;
  float frame;
  float time;
} GPUFrame;

typedef struct {
  gpu_u32 base;        // first entry of the pixel list
  gpu_u32 samples;     // samples per pixel in this dispatch
  gpu_u32 firstSample;
  gpu_u32 pad;
} GPUDispatch;

typedef struct {
  gpu_u32 width, height;
  float exposure;      // linear multiplier
  float contrast;
  float saturation;
  float gamma;
  gpu_u32 transform;   // 0 standard, 1 AgX, 2 filmic, 3 raw
  gpu_u32 transparent;
  float bloom;         // blend amount
  gpu_u32 dither;
  gpu_u32 outW, outH;
  float invSamples;
  gpu_u32 source;      // 0 accumulation (needs dividing), 1 resolved
  gpu_u32 pass;        // 0 beauty, 1 albedo, 2 normal, 3 alpha, 4 samples
  float maxSamples;
  gpu_u32 glowAlpha;    // light without coverage adds opacity
  gpu_u32 premultiply;  // colour already multiplied by alpha
  float checker;         // checkerboard cell size in pixels, 0 = none
  float pad0;
} GPUPost;

typedef struct {
  float threshold;
  float knee;
  float scatter;
  float clampMax;
  gpu_f4 tint;
} GPUBloom;

#endif
