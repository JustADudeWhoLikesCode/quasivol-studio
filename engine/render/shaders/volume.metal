// Sparse grid lookup, bounds construction and the emission proxy.

struct Rng {
  uint s;
  inline uint next() thread {
    s = s * 747796405u + 2891336453u;
    uint w = ((s >> ((s >> 28) + 4)) ^ s) * 277803737u;
    return (w >> 22) ^ w;
  }
  inline float f() thread { return float(next() >> 8) * (1.0f / 16777216.0f); }
  inline float2 f2() thread { float a = f(); return float2(a, f()); }
  inline float3 f3() thread { float a = f(), b = f(); return float3(a, b, f()); }
};
inline uint hashMix(uint a, uint b, uint c) {
  uint3 v = uint3(a, b, c) * 1664525u + 1013904223u;
  v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
  v ^= v >> 16u;
  v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
  return v.x ^ v.z;
}

inline uint2 gridEntry(constant GPUGrid& g, int3 i) {
  int3 b = (i >> 7) - g.topMin.xyz;
  if (any(b < 0) || any(b >= g.topDim.xyz)) return uint2(0xffffffffu, 0);
  uint2 e = g.top[(b.x * g.topDim.y + b.y) * g.topDim.z + b.z];
  if ((e.x >> 29) == 7) {
    uint3 k = uint3(i >> 3) & 15u;
    e = g.nodes[((e.x & 0x1fffffffu) << 12) + ((k.x << 8) | (k.y << 4) | k.z)];
  }
  return e;
}
// Stored value (before scale) of a leaf voxel.
inline float leafValue(constant GPUGrid& g, uint2 e, uint3 v) {
  uint code = e.x >> 29;
  float2 r = float2(as_type<half2>(e.y));
  if (code == 0) return r.x;
  uint bits = code == 1 ? 1u : (2u << (code - 1));
  uint o = ((v.x << 6) | (v.y << 3) | v.z) * bits;
  uint w = g.leaves[((e.x & 0x1fffffffu) << 4) + (o >> 5)] >> (o & 31u);
  if (code == 4) return float(as_type<half2>(w).x);
  uint m = (1u << bits) - 1;
  return r.x + (r.y - r.x) * (float(w & m) / float(m));
}
inline float gridFetch(constant GPUGrid& g, int3 i) {
  uint2 e = gridEntry(g, i);
  if (e.x == 0xffffffffu) return g.outside;
  return leafValue(g, e, uint3(i) & 7u) * g.scale;
}

// ---- evaluation contexts used by generated graph code
struct Ctx {
  float3 m;    // reference-space position
  float3 jm;   // the same position jittered for filtering
  float frame, time;
};
struct BCtx {
  float3 lo, hi;  // reference-space cell
  uint cell;
  float frame, time;
};

// Filtering is done by jittering the lookup: a uniform offset of one voxel is
// exactly trilinear interpolation on average, three of them give a smooth
// tricubic B-spline. One memory lookup instead of 8 or 64.
inline float3 filterJitter(int mode, thread Rng& r) {
  if (mode == 0) return 0;
  float3 j = r.f3() - 0.5f;
  if (mode == 2) j += r.f3() + r.f3() - 1.0f;
  return j;
}
inline float volSample(constant GPUVolume& V, uint slot, thread const Ctx& c) {
  constant GPUGrid& g = V.grids[slot];
  if (g.topMin.w) return gridFetch(g, int3(floor(c.jm)) + g.offset.xyz);
  // Jitter was in reference voxels; rescale it to this grid's voxels.
  float3 q = (g.refToGrid * float4(c.m, 1)).xyz + (c.jm - c.m);
  return gridFetch(g, int3(floor(q)));
}
inline IF volSample(constant GPUVolume& V, uint slot, thread const BCtx& c) {
  constant GPUGrid& g = V.grids[slot];
  float2 r = float2(as_type<half2>(g.range[c.cell]));
  return IF(r.x * g.scale, r.y * g.scale);
}
inline float3 ctxLocal(constant GPUVolume& V, thread const Ctx& c) { return (V.refToLocal * float4(c.m, 1)).xyz; }
inline float3 ctxWorld(constant GPUVolume& V, thread const Ctx& c) { return (V.refToWorld * float4(c.m, 1)).xyz; }
inline float3 ctxNorm(constant GPUVolume& V, thread const Ctx& c) { return c.m * V.normScale.xyz; }
inline IC xformBox(float4x4 m, float3 lo, float3 hi) {
  float3 c = (m * float4(0.5f * (lo + hi), 1)).xyz, h = 0.5f * (hi - lo);
  float3 e = h.x * abs(m[0].xyz) + h.y * abs(m[1].xyz) + h.z * abs(m[2].xyz);
  return IC(c - e, c + e);
}
inline IC ctxLocal(constant GPUVolume& V, thread const BCtx& c) { return xformBox(V.refToLocal, c.lo, c.hi); }
inline IC ctxWorld(constant GPUVolume& V, thread const BCtx& c) { return xformBox(V.refToWorld, c.lo, c.hi); }
inline IC ctxNorm(constant GPUVolume& V, thread const BCtx& c) {
  return IC(c.lo * V.normScale.xyz, c.hi * V.normScale.xyz);
}

#ifdef QV_CPU_GRAPHS
inline Med evalGraph(constant GPUVolume& V, uint, thread const Ctx& c) {
  Machine<Value> m(V.params, V.luts);
  m.run(V, c);
  return m.template get<'S'>(V.program[1]);
}
inline IMed boundGraph(constant GPUVolume& V, uint, thread const BCtx& c) {
  Machine<Range> m(V.params, V.luts);
  m.run(V, c);
  return m.template get<'S'>(V.program[1]);
}
#else
//@@GRAPHS@@
#endif

inline uint majIndex(constant GPUVolume& V, uint3 c) {
  return (c.x * uint(V.majDim.y) + c.y) * uint(V.majDim.z) + c.z;
}

// Majorant cell: [31:30] merge level, [29:20] lo/hi, [19:0] hi as a float with
// a 12-bit mantissa. A ratio of 1023 means the cell is uniform (lo == hi).
inline uint majPack(float lo, float hi, uint level) {
  if (hi <= 0) return level << 30;
  bool uniform = lo >= hi;
  uint h = (as_type<uint>(hi) + (uniform ? 0x400u : 0x7ffu)) >> 11;
  uint f = uniform ? 1023u : min(uint(lo / hi * 1022.5f), 1022u);
  return (level << 30) | (f << 20) | min(h, 0xfffffu);
}
inline float2 majUnpack(uint m) {
  float h = as_type<float>((m & 0xfffffu) << 11);
  uint f = (m >> 20) & 1023u;
  return float2(f == 1023u ? h : h * (float(f) / 1023.0f), h);
}

struct BuildArgs {
  uint volume;
  uint slot;
  uint first;
  uint pad;
  float frame, time;
  float cq;    // relative cost of a density sample versus a cell step
  uint seed;
};

// Value range of one grid over every majorant cell, including the voxels the
// interpolation filter can reach.
kernel void buildRange(constant GPUVolume* vols [[buffer(0)]], constant BuildArgs& A [[buffer(1)]],
                       uint tid [[thread_position_in_grid]]) {
  constant GPUVolume& V = vols[A.volume];
  constant GPUGrid& g = V.grids[A.slot];
  uint id = A.first + tid;
  uint3 dim = uint3(V.majDim.xyz);
  uint3 c = uint3(id / (dim.y * dim.z), (id / dim.z) % dim.y, id % dim.z);
  float cs = V.boxMax.w;
  float3 lo = float3(c) * cs, hi = lo + cs;
  int3 a, b;  // inclusive voxel bounds
  int pad = V.majDim.w == 0 ? 0 : (V.majDim.w == 1 ? 1 : 2);
  if (g.topMin.w) {
    a = int3(lo) + g.offset.xyz - pad;
    b = int3(hi) + g.offset.xyz - 1 + pad;
  } else {
    IC q = xformBox(g.refToGrid, lo, hi);
    a = int3(floor(q.lo)) - pad;
    b = int3(floor(q.hi)) + pad;
  }
  // Whole region inside one uniform 128^3 block?
  if (all((a >> 7) == (b >> 7))) {
    int3 k = (a >> 7) - g.topMin.xyz;
    bool outside = any(k < 0) || any(k >= g.topDim.xyz);
    uint2 e = outside ? uint2(0) : g.top[(k.x * g.topDim.y + k.y) * g.topDim.z + k.z];
    if (outside || (e.x >> 29) == 0) {
      float v = outside ? g.outside / g.scale : float(as_type<half2>(e.y).x);
      g.range[id] = as_type<uint>(half2(half(v)));
      return;
    }
  }
  float mn = 1e30f, mx = -1e30f;
  // Pass 0 takes blocks that are uniform or fully covered; pass 1 scans the
  // rest voxel by voxel, but only if they could still widen the range.
  for (int pass = 0; pass < 2; pass++)
    for (int x = a.x >> 3; x <= b.x >> 3; x++)
      for (int y = a.y >> 3; y <= b.y >> 3; y++)
        for (int z = a.z >> 3; z <= b.z >> 3; z++) {
          int3 o = int3(x, y, z) << 3;
          uint2 e = gridEntry(g, o);
          if (e.x == 0xffffffffu) e = uint2(0, as_type<uint>(half2(half(g.outside / g.scale))));
          float2 r = float2(as_type<half2>(e.y));
          int3 p = max(a, o), q = min(b, o + 7);
          bool whole = (e.x >> 29) == 0 || all(q - p == 7);
          if (pass == 0) {
            if (whole) mn = min(mn, r.x), mx = max(mx, r.y);
            continue;
          }
          if (whole || (r.x >= mn && r.y <= mx)) continue;
          for (int i = p.x; i <= q.x; i++)
            for (int j = p.y; j <= q.y; j++)
              for (int k = p.z; k <= q.z; k++) {
                float v = leafValue(g, e, uint3(i, j, k) & 7u);
                mn = min(mn, v), mx = max(mx, v);
              }
        }
  g.range[id] = as_type<uint>(half2(half(mn), half(mx)));
}

// Tries random points of a cell, to check its limit.
inline float3 cellSampleMax(constant GPUVolume& V, uint vi, BCtx b, uint seed) {
  Rng r{hashMix(b.cell, seed, 77)};
  float3 m = 0;
  for (int i = 0; i < 48; i++) {
    Ctx c;
    c.m = mix(b.lo, b.hi, r.f3());
    c.jm = c.m + filterJitter(V.majDim.w, r);
    c.frame = b.frame, c.time = b.time;
    Med d = evalGraph(V, vi, c);
    m.x = max(m.x, max3(d.st.x, d.st.y, d.st.z));
    m.y = max(m.y, max3(d.em.x, d.em.y, d.em.z));
  }
  return m;
}

// Extinction bounds per cell from the interval version of the node graph.
kernel void buildMajorant(constant GPUVolume* vols [[buffer(0)]], constant BuildArgs& A [[buffer(1)]],
                          uint tid [[thread_position_in_grid]]) {
  constant GPUVolume& V = vols[A.volume];
  uint id = A.first + tid;
  uint3 dim = uint3(V.majDim.xyz);
  uint3 c = uint3(id / (dim.y * dim.z), (id / dim.z) % dim.y, id % dim.z);
  BCtx b;
  b.lo = float3(c) * V.boxMax.w;
  b.hi = b.lo + V.boxMax.w;
  b.cell = id;
  b.frame = A.frame, b.time = A.time;
  IMed m = boundGraph(V, A.volume, b);
  float lo = max(min3(m.st.lo.x, m.st.lo.y, m.st.lo.z), 0.0f), hi = max3(m.st.hi.x, m.st.hi.y, m.st.hi.z);
  float em = max3(m.em.hi.x, m.em.hi.y, m.em.hi.z);
  // Unbounded maths (such as dividing by something that can reach zero) has no
  // finite bound, so fall back to dense sampling with a margin.
  if (!(hi < 1e8f) || !(em < 1e12f)) {
    float3 s = cellSampleMax(V, A.volume, b, A.seed);
    if (!(hi < 1e8f)) hi = s.x * 1.5f, lo = 0;
    if (!(em < 1e12f)) em = s.y * 1.5f;
  }
  float vw = V.normScale.w;
  hi *= vw;
  lo *= vw;
#if HAS_EMISSION
  V.emitMax[id] = em;
  // Glowing regions need samples even where there is no density.
  if (em > 0) hi = max(hi, 0.75f / V.boxMax.w);
#endif
  V.maj[id] = majPack(lo, hi, 0);
}

// Merges 4^3 and 16^3 groups of cells where one long step is cheaper than many
// short ones. Every cell stores the level it belongs to, so a ray needs exactly
// one lookup per step.
kernel void mergeMajorant(constant GPUVolume* vols [[buffer(0)]], constant BuildArgs& A [[buffer(1)]],
                          uint3 tid [[thread_position_in_grid]]) {
  constant GPUVolume& V = vols[A.volume];
  int3 dim = V.majDim.xyz;
  int3 base = int3(tid) * 16;
  float cs = V.boxMax.w;
  float bh[64], bl[64], cost1[64];
  float h2 = 0, l2 = 1e30f, cost2 = 0;
  for (int i = 0; i < 64; i++) {
    int3 b1 = base + int3(i >> 4, (i >> 2) & 3, i & 3) * 4;
    float h = 0, l = 1e30f, sum = 0;
    if (all(b1 < dim))
      for (int j = 0; j < 64; j++) {
        int3 p = b1 + int3(j >> 4, (j >> 2) & 3, j & 3);
        float2 v = 0;
        if (all(p < dim)) v = majUnpack(V.maj[majIndex(V, uint3(p))]);
        h = max(h, v.y), l = min(l, v.x), sum += v.y;
      }
    else
      l = 0;
    bh[i] = h, bl[i] = l;
    float fine = 4 + sum / 64 * cs * 4 * A.cq, merged = 1 + h * cs * 4 * A.cq;
    cost1[i] = merged <= fine ? merged : -fine;
    cost2 += abs(cost1[i]);
    h2 = max(h2, h), l2 = min(l2, l);
  }
  cost2 = cost2 / 16;  // a ray crosses about 4 of the 64 sub-blocks
  bool all2 = 1 + h2 * cs * 16 * A.cq <= cost2;
  for (int i = 0; i < 64; i++) {
    int3 b1 = base + int3(i >> 4, (i >> 2) & 3, i & 3) * 4;
    if (any(b1 >= dim)) continue;
    bool m1 = all2 || cost1[i] > 0;
    float h = all2 ? h2 : bh[i], l = all2 ? l2 : bl[i];
    uint level = all2 ? 2 : (m1 ? 1 : 0);
    for (int j = 0; j < 64; j++) {
      int3 p = b1 + int3(j >> 4, (j >> 2) & 3, j & 3);
      if (any(p >= dim)) continue;
      uint k = majIndex(V, uint3(p));
      float2 v = m1 ? float2(l, h) : majUnpack(V.maj[k]);
      V.maj[k] = majPack(v.x, v.y, level);
    }
  }
}

// ---- emission proxy: a coarse copy of the glow used to light the volume
struct ProxyArgs {
  uint volume;
  uint capacity;
  uint samples;
  uint seed;
  packed_uint3 dim;
  float size;  // reference voxels per proxy cell
  float frame, time;
  uint first;
  uint pad;
};
inline uint packRGB9E5(float3 c) {
  c = clamp(c, 0.0f, 65408.0f);
  float m = max(c.x, max(c.y, c.z));
  if (m <= 0) return 0;
  int e = max(-16, int(floor(log2(m)))) + 16;
  float d = exp2(float(e) - 24);
  if (floor(m / d + 0.5f) >= 512) d *= 2, e++;
  uint3 q = uint3(min(c / d + 0.5f, 511.0f));
  return (uint(e) << 27) | (q.z << 18) | (q.y << 9) | q.x;
}
inline float3 unpackRGB9E5(uint v) {
  return float3(v & 511u, (v >> 9) & 511u, (v >> 18) & 511u) * exp2(float(v >> 27) - 24);
}

#if HAS_EMISSION
kernel void buildProxy(constant GPUVolume* vols [[buffer(0)]], constant ProxyArgs& A [[buffer(1)]],
                       device atomic_uint& count [[buffer(2)]], device GPUEmitCell* out [[buffer(3)]],
                       uint tid [[thread_position_in_grid]]) {
  constant GPUVolume& V = vols[A.volume];
  uint id = A.first + tid;
  uint3 dim = uint3(A.dim);
  uint3 c = uint3(id / (dim.y * dim.z), (id / dim.z) % dim.y, id % dim.z);
  float3 lo = float3(c) * A.size, hi = min(lo + A.size, V.boxMax.xyz);
  uint3 a = uint3(lo / V.boxMax.w), b = min(uint3((hi - 1e-3f) / V.boxMax.w), uint3(V.majDim.xyz) - 1);
  bool lit = false;
  for (uint x = a.x; x <= b.x && !lit; x++)
    for (uint y = a.y; y <= b.y && !lit; y++)
      for (uint z = a.z; z <= b.z && !lit; z++) lit = V.emitMax[majIndex(V, uint3(x, y, z))] > 0;
  if (!lit) return;
  Rng r{hashMix(id, A.seed, 5)};
  float3 sum = 0;
  for (uint i = 0; i < A.samples; i++) {
    Ctx k;
    k.m = lo + (float3(i & 1, (i >> 1) & 1, (i >> 2) & 1) + r.f3()) * 0.5f * A.size;
    if (any(k.m >= V.boxMax.xyz)) continue;
    k.jm = k.m + filterJitter(V.majDim.w, r);
    k.frame = A.frame, k.time = A.time;
    sum += evalGraph(V, A.volume, k).em;
  }
  sum /= float(A.samples);
  if (max3(sum.x, sum.y, sum.z) <= 0) return;
  uint slot = atomic_fetch_add_explicit(&count, 1, memory_order_relaxed);
  if (slot >= A.capacity) return;
  out[slot].xy = c.x | (c.y << 16);
  out[slot].zv = c.z | (A.volume << 16);
  out[slot].rgb = packRGB9E5(sum);
}
#endif

// ---- self-test: every sampled value must lie inside its cell's bounds
kernel void testBounds(constant GPUVolume* vols [[buffer(0)]], constant BuildArgs& A [[buffer(1)]],
                       device atomic_uint* res [[buffer(2)]], uint tid [[thread_position_in_grid]]) {
  constant GPUVolume& V = vols[A.volume];
  Rng r{hashMix(tid, A.seed, 9)};
  float3 p = r.f3() * V.boxMax.xyz;
  Ctx c;
  c.m = p;
  c.jm = p + filterJitter(V.majDim.w, r);
  c.frame = A.frame, c.time = A.time;
  Med m = evalGraph(V, A.volume, c);
  uint e = V.maj[majIndex(V, uint3(p / V.boxMax.w))];
  float lo = majUnpack(e).x, hi = majUnpack(e).y;
  float k = V.normScale.w;
  float mx = max3(m.st.x, m.st.y, m.st.z) * k, mn = min3(m.st.x, m.st.y, m.st.z) * k;
  if (mx > hi * 1.002f + 1e-7f) atomic_fetch_add_explicit(&res[0], 1, memory_order_relaxed);
  if (mn < lo * 0.998f - 1e-7f) atomic_fetch_add_explicit(&res[1], 1, memory_order_relaxed);
  if (mx > 0) atomic_fetch_add_explicit(&res[2], 1, memory_order_relaxed);
  atomic_fetch_max_explicit(&res[3], uint(mx / max(hi, 1e-9f) * 1000), memory_order_relaxed);
  if (hi > 0) atomic_fetch_add_explicit(&res[4], 1, memory_order_relaxed);
}
