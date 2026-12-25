// Path tracer for participating media.
//
// VOLUME_COUNT is NUM_VOLUMES on the GPU, where every combination is compiled as
// needed, and the scene's own count on the CPU.
//
// Unbiased mode: weighted null-collision (delta) tracking for paths and residual
// ratio tracking for shadow rays. Biased mode (BIASED=1): jittered fixed-step
// ray marching with the same lights, phase function and film.

struct Tracker {
  float3 o, d;     // ray in reference space, parameterised by world distance
  float3 inv;
  float t, tEnd, cellEnd;
  float hi, lo;    // extinction bounds in the current cell, per world unit
  float tau;       // optical depth left before the next tentative collision
  float eps;
};

// Where a ray enters a volume, in its cells.
inline bool trackerInit(constant GPUVolume& V, thread Tracker& k, float3 o, float3 d, float tMax) {
  k.o = (V.worldToRef * float4(o, 1)).xyz;
  k.d = (V.worldToRef * float4(d, 0)).xyz;
  k.d = select(k.d, float3(1e-9f), abs(k.d) < 1e-9f);
  k.inv = 1 / k.d;
  float3 a = -k.o * k.inv, b = (V.boxMax.xyz - k.o) * k.inv;
  float3 mn = min(a, b), mx = max(a, b);
  k.t = max(max3(mn.x, mn.y, mn.z), 0.0f);
  k.tEnd = min(min3(mx.x, mx.y, mx.z), tMax);
  k.eps = 2e-3f / length(k.d);
  k.cellEnd = k.t;
  k.hi = k.lo = 0;
  k.tau = 0;
  return k.t < k.tEnd;
}

// Takes the density limit of the cell the ray is in now.
inline void enterCell(constant GPUVolume& V, thread Tracker& k) {
  float3 p = k.o + k.d * (k.t + k.eps);
  int3 c = clamp(int3(p / V.boxMax.w), int3(0), V.majDim.xyz - 1);
  uint m = V.maj[majIndex(V, uint3(c))];
  uint level = m >> 30;
  int shift = int(level * 2);
  float size = V.boxMax.w * float(1 << shift);
  float3 lo = float3(c >> shift) * size;
  float3 e = (select(lo, lo + size, k.d > 0) - k.o) * k.inv;
  k.cellEnd = min(max(min3(e.x, e.y, e.z), k.t + k.eps), k.tEnd);
  float2 b = majUnpack(m) / V.normScale.w;
  k.lo = b.x;
  k.hi = b.y;
}

inline float expDraw(thread Rng& r) { return -log(1 - r.f()); }

inline Ctx ctxAt(constant GPUVolume& V, constant GPUFrame& F, float3 p, thread Rng& r) {
  Ctx c;
  c.m = p;
  c.jm = p + filterJitter(V.majDim.w, r);
  c.frame = F.frame, c.time = F.time;
  return c;
}

// ---- phase function
inline float phaseHG(float c, float g) {
  float d = 1 + g * g - 2 * g * c;
  return (1 - g * g) / (12.566370614359172f * d * sqrt(max(d, 1e-8f)));
}
inline void basis(float3 n, thread float3& a, thread float3& b) {
  float s = n.z >= 0 ? 1.0f : -1.0f, k = -1 / (s + n.z), c = n.x * n.y * k;
  a = float3(1 + s * n.x * n.x * k, s * c, -s * n.x);
  b = float3(c, s + n.y * n.y * k, -n.y);
}
inline float3 sampleHG(float3 w, float g, float2 u) {
  float c;
  if (abs(g) < 1e-3f) c = 1 - 2 * u.x;
  else {
    float s = (1 - g * g) / (1 - g + 2 * g * u.x);
    c = clamp((1 + g * g - s * s) / (2 * g), -1.0f, 1.0f);
  }
  float s = sqrt(max(1 - c * c, 0.0f)), p = 6.283185307179586f * u.y;
  float3 a, b;
  basis(w, a, b);
  return normalize(s * cos(p) * a + s * sin(p) * b + c * w);
}

// ---- environment
constexpr sampler envSampler(coord::normalized, s_address::repeat, t_address::clamp_to_edge, filter::linear);
inline float2 envUV(constant GPUFrame& F, float3 d) {
  float3 e = float3(F.envRotation.x * d.x + F.envRotation.y * d.y, -F.envRotation.y * d.x + F.envRotation.x * d.y, d.z);
  return float2(0.5f - atan2(e.y, e.x) * 0.15915494309f, acos(clamp(e.z, -1.0f, 1.0f)) * 0.31830988618f);
}
inline float3 envDir(constant GPUFrame& F, float2 uv) {
  float ph = (0.5f - uv.x) * 6.283185307179586f, th = uv.y * M_PI_F, s = sin(th);
  float3 e = float3(s * cos(ph), s * sin(ph), cos(th));
  return float3(F.envRotation.x * e.x - F.envRotation.y * e.y, F.envRotation.y * e.x + F.envRotation.x * e.y, e.z);
}
inline float3 envRadiance(constant GPUFrame& F, texture2d<float> env, float2 uv) {
  return env.sample(envSampler, uv, level(0)).xyz * F.envRotation.z;
}
inline float envPdf(constant GPUFrame& F, device const GPUEnvCell* cells, float2 uv) {
  uint x = min(uint(uv.x * F.envW), F.envW - 1), y = min(uint(uv.y * F.envH), F.envH - 1);
  return cells[y * F.envW + x].pdf / max(sin(uv.y * M_PI_F), 1e-4f);
}

// ---- direct lighting. Picks one emitter and returns the unshadowed
// contribution divided by the sampling density.
struct LightSample {
  float3 dir;
  float dist;
  float3 L;
};
inline float maxc(float3 v) { return max3(v.x, v.y, v.z); }

// Light from a lamp at a point: its direction, distance and strength.
inline float3 lightEval(device const GPULight& l, float3 p, float2 u, thread float3& dir, thread float& dist) {
  uint type = uint(l.position.w);
  if (type == 2) {
    float c = mix(l.direction.w, 1.0f, u.x), s = sqrt(max(1 - c * c, 0.0f)), ph = 6.283185307179586f * u.y;
    float3 a, b, w = -l.direction.xyz;
    basis(w, a, b);
    dir = normalize(s * cos(ph) * a + s * sin(ph) * b + c * w);
    dist = 1e20f;
    return l.color.xyz;
  }
  float3 q = l.position.xyz;
  if (l.direction.w > 0) {
    float z = 1 - 2 * u.x, s = sqrt(max(1 - z * z, 0.0f)), ph = 6.283185307179586f * u.y;
    q += l.direction.w * float3(s * cos(ph), s * sin(ph), z);
  }
  float3 v = q - p;
  float d2 = max(dot(v, v), 1e-10f);
  dist = sqrt(d2);
  dir = v / dist;
  float3 c = l.color.xyz / d2;
  if (type == 1) {
    float k = dot(-dir, l.direction.xyz);
    c *= m_smooth((k - l.color.w) / max(l.extra.x - l.color.w, 1e-4f));
  }
  return c;
}

// Estimated strength of one light at p, used to decide which to sample.
inline float lightWeight(device const GPULight& l, float3 p) {
  float e = maxc(l.color.xyz);
  if (l.position.w > 1.5f) return e;
  float3 v = l.position.xyz - p;
  float d2 = max(dot(v, v), max(l.direction.w * l.direction.w, 1e-8f));
  if (l.position.w > 0.5f) {
    // The sphere the light occupies widens the cone it can reach.
    float k = dot(-v / sqrt(d2), l.direction.xyz), soft = l.direction.w / sqrt(d2);
    if (k < l.color.w - soft) return 0;
  }
  return e / d2;
}

// envChance returns the probability of choosing the environment at p, which the
// phase-sampled side of the multiple importance weighting also needs.
inline bool sampleLight(constant GPUFrame& F, device const GPULight* lights, texture2d<float> env,
                        device const GPUEnvCell* envCells, constant GPUVolume* vols, float3 p, float3 w, float g,
                        thread Rng& r, thread LightSample& s, thread float& envChance) {
  float wl = 0;
  for (uint i = 0; i < F.numLights; i++) wl += lightWeight(lights[i], p);
  float we = F.envRotation.w * 12.566f, wm = 0;
#if HAS_EMISSION
  if (F.emitCount > 0) {
    float3 v = F.emitCenter.xyz - p;
    wm = F.emitTotal / max(dot(v, v), 0.25f * F.emitCenter.w * F.emitCenter.w);
  }
#endif
  float tot = wl + we + wm;
  envChance = tot > 0 ? we / tot : 0;
  if (!(tot > 0)) return false;
  float u = r.f() * tot;
  if (u < wl) {
    uint i = 0;
    float e = lightWeight(lights[0], p), acc = e;
    while (u >= acc && i + 1 < F.numLights) {
      e = lightWeight(lights[++i], p);
      acc += e;
    }
    if (e <= 0) return false;
    float3 L = lightEval(lights[i], p, r.f2(), s.dir, s.dist);
    s.L = L * (phaseHG(dot(w, s.dir), g) * tot / e);
    return maxc(s.L) > 0;
  }
  if (u < wl + we) {
    float pick = we / tot;
    uint N = F.envW * F.envH;
    uint i = min(uint(r.f() * N), N - 1);
    device const GPUEnvCell& c = envCells[i];
    if (r.f() >= c.prob) i = c.alias;
    float2 uv = (float2(i % F.envW, i / F.envW) + r.f2()) / float2(F.envW, F.envH);
    float pdf = envCells[i].pdf / max(sin(uv.y * M_PI_F), 1e-4f) * pick;
    if (pdf <= 0) return false;
    s.dir = envDir(F, uv);
    s.dist = 1e20f;
    float ph = phaseHG(dot(w, s.dir), g);
    float mis = pdf * pdf / (pdf * pdf + ph * ph);
    s.L = envRadiance(F, env, uv) * (ph * mis / pdf);
    return maxc(s.L) > 0;
  }
#if HAS_EMISSION
  {
    uint i = min(uint(r.f() * F.emitCount), F.emitCount - 1);
    GPUEmitCell c = F.emitCells[i];
    if (r.f() >= c.prob) c = F.emitCells[c.alias];
    uint v = c.zv >> 16;
    float3 q = (float3(c.xy & 0xffffu, c.xy >> 16, c.zv & 0xffffu) + r.f3()) * F.emitSize[v];
    float3 to = (vols[v].refToWorld * float4(q, 1)).xyz - p;
    float d2 = dot(to, to);
    if (d2 < F.emitNear[v] * F.emitNear[v]) return false;  // the near field is gathered along paths
    s.dist = sqrt(d2);
    s.dir = to / s.dist;
    float3 e = unpackRGB9E5(c.rgb);
    float lum = max(toF(e), 1e-20f);
    // Cell density is lum * V / total and the point is uniform in V, so V cancels.
    s.L = e * (phaseHG(dot(w, s.dir), g) * (F.emitTotal / lum) / d2 * (tot / wm));
    return true;
  }
#endif
  return false;
}
inline void similarity(constant GPUFrame& F, uint bounce, thread Med& m) {
  if (bounce >= F.simStart && m.g > 0) {
    float g2 = m.g * F.simAmount, k = (1 - m.g) / (1 - g2);
    float3 sa = m.st - m.ss;
    m.ss *= k;
    m.st = sa + m.ss;
    m.g = g2;
  }
}

inline float3 densityNormal(constant GPUVolume& V, constant GPUFrame& F, uint vi, float3 m, float h, thread Rng& r) {
  float3 g = 0;
  for (int a = 0; a < 3; a++) {
    float3 e = 0;
    e[a] = h;
    float x = maxc(evalGraph(V, vi, ctxAt(V, F, clamp(m + e, 0.0f, V.boxMax.xyz - 1e-3f), r)).st);
    float y = maxc(evalGraph(V, vi, ctxAt(V, F, clamp(m - e, 0.0f, V.boxMax.xyz - 1e-3f), r)).st);
    g[a] = y - x;
  }
  float3 n = float3(dot(V.worldToRef[0].xyz, g), dot(V.worldToRef[1].xyz, g), dot(V.worldToRef[2].xyz, g));
  float l = length(n);
  return l > 0 ? n / l : float3(0);
}

inline void cameraRay(constant GPUFrame& F, uint2 px, thread Rng& r, thread float3& o, thread float3& d) {
  // Importance-sampled pixel filter (tent-like, smooth falloff).
  float2 j = (r.f2() + r.f2() - 1.0f) * 0.5f * F.film.z + 0.5f;
  float2 s = (float2(px) + j) / F.film.xy * 2 - 1;
  float3 p = float3(s.x * F.camera.x, -s.y * F.camera.y, -1);
  float3 lo = 0;
  if (F.camera.z > 0) {
    float2 u = r.f2();
    float a = 6.283185307179586f * u.y, q = sqrt(u.x) * F.camera.z;
    lo = float3(q * cos(a), q * sin(a), 0);
    p = p * F.camera.w - lo;
  }
  o = (F.camToWorld * float4(lo, 1)).xyz;
  d = normalize((F.camToWorld * float4(p, 0)).xyz);
}

kernel void trace(constant GPUFrame& F [[buffer(0)]], constant GPUVolume* vols [[buffer(1)]],
                  device const GPULight* lights [[buffer(2)]], device const GPUEnvCell* envCells [[buffer(3)]],
                  device const uint* pixels [[buffer(4)]], constant GPUDispatch& D [[buffer(5)]],
                  device float4* accColor [[buffer(6)]], device float4* accHalf [[buffer(7)]],
                  device float4* accAlbedo [[buffer(8)]], device float4* accNormal [[buffer(9)]],
                  texture2d<float> env [[texture(0)]], uint tid [[thread_position_in_grid]]) {
  const uint pix = pixels[D.base + tid];
  const uint W = uint(F.film.x);
  const uint2 px = uint2(pix % W, pix / W);

  // Carry on from the stored sums, so the result doesn't depend on how the
  // samples were split into passes.
  float4 sumC = accColor[pix], sumH = accHalf[pix];
  float3 sumA = accAlbedo[pix].xyz, sumN = accNormal[pix].xyz;
  uint sample = 0;
  const uint first = uint(accNormal[pix].w);

  Rng rng{0};
  float3 L = 0, beta = 1, pos = 0, dir = 0;
  float alpha = 0, lastPdf = 0, lastPick = 0;
  uint bounce = 0;
  bool alive = false, shadow = false, sawScatter = false;
  Tracker k[NUM_VOLUMES];
  uint sv = 0;                 // volume the shadow ray is crossing
  float3 sT = 1, sL = 0;       // shadow transmittance and light it carries
  float sDist = 0, curG = 0;
  float3 sDir = 0;
#if NUM_VOLUMES > 1
  bool pending[NUM_VOLUMES];
#endif

  // One loop runs camera paths and shadow rays through the same traversal and
  // density code, so neighbouring GPU threads stay in step even when they are
  // doing different jobs. Threads that finish start their next sample at once.
  for (uint guard = 0; guard < 8000000u; guard++) {
    bool startPath = false;
    if (!alive) {
      if (guard > 0) {
        if (!all(isfinite(L))) L = 0;
        sumC += float4(L, alpha);
        if ((first + sample) & 1u) sumH += float4(L, alpha);
        sample++;
      }
      if (sample >= D.samples) break;
      rng.s = hashMix(pix, first + sample, F.seed);
      cameraRay(F, px, rng, pos, dir);
      L = 0, beta = 1, alpha = 0, bounce = 0, lastPdf = 0;
      alive = true, shadow = false, sawScatter = false;
      startPath = true;
    }
    if (startPath) {
      for (uint i = 0; i < VOLUME_COUNT; i++) {
        trackerInit(vols[i], k[i], pos, dir, 1e20f);
        k[i].tau = expDraw(rng);
#if NUM_VOLUMES > 1
        pending[i] = false;
#endif
      }
    }

    // ---------------------------------------------------- traversal
    uint vi = shadow ? sv : 0;
    bool hit = false;
#if NUM_VOLUMES > 1
    bool escaped = false;
    if (!shadow) {
      // Overlapping volumes: always advance the ray that is furthest behind so
      // collisions from all volumes are handled in order.
      float tm = 1e30f;
      vi = VOLUME_COUNT;
      for (uint i = 0; i < VOLUME_COUNT; i++)
        if (k[i].t < k[i].tEnd && k[i].t < tm) tm = k[i].t, vi = i;
      if (vi == VOLUME_COUNT) escaped = true, vi = 0;
      else if (pending[vi]) hit = true, pending[vi] = false;
    }
    const int steps = shadow ? INNER_STEPS : ((hit || escaped) ? 0 : 1);
#else
    const int steps = INNER_STEPS;
#endif
    constant GPUVolume& V = vols[vi];
    thread Tracker& q = k[vi];
    float tr = 1;
    for (int step = 0; step < steps; step++) {
      if (q.t >= q.cellEnd) {
        if (q.t >= q.tEnd) break;
        enterCell(V, q);
        if (!shadow) q.lo = 0;
      }
#if BIASED
      if (q.hi > 0) { hit = true; break; }
      q.t = q.cellEnd;
#else
      float dt = q.cellEnd - q.t, res = q.hi - q.lo;
      if (res * dt < q.tau) {
        q.tau -= res * dt;
        tr *= exp(-q.lo * dt);
        q.t = q.cellEnd;
      } else {
        dt = q.tau / res;
        q.t += dt;
        tr *= exp(-q.lo * dt);
        q.tau = expDraw(rng);
        hit = true;
        break;
      }
#endif
    }
#if NUM_VOLUMES > 1 && !BIASED
    if (!shadow && hit && steps == 1) hit = false, pending[vi] = true;
#endif

    // ---------------------------------------------------- density lookup
    Med m = Med{float3(0), float3(0), float3(0), 0};
    float3 at = 0;
#if BIASED
    float dt = 0;
    if (hit) {
      dt = max((shadow ? F.shadowStepRate : F.stepRate) * V.normScale.w, (q.tEnd - q.t) / float(F.maxSteps));
      // Uniform cells need no marching for shadows.
      dt = shadow && q.lo >= q.hi ? q.cellEnd - q.t : min(dt, q.cellEnd - q.t);
      at = q.o + q.d * (q.t + dt * rng.f());
    }
#else
    at = q.o + q.d * q.t;
#endif
    if (hit) {
      m = evalGraph(V, vi, ctxAt(V, F, at, rng));
      similarity(F, bounce, m);
    }

    if (shadow) {
      // -------------------------------------------------- shadow ray
      if (hit) {
#if BIASED
        sT *= exp(-m.st * dt);
        q.t += dt;
#else
        // Reduced anisotropy can bring extinction below lo; the ratio then
        // exceeds one, which exactly undoes the uniform part.
        sT *= max(1 - (m.st - q.lo) / (q.hi - q.lo), 0.0f);
#endif
      }
      sT *= tr;
      float w = maxc(sT * sL), lim = 0.05f * maxc(sL);
      if (w < lim) {
        float keep = max(w / lim, 0.05f);
        if (w > 0 && rng.f() < keep) sT /= keep;
        else sT = 0, q.t = q.tEnd, q.cellEnd = q.tEnd;
      }
      if (q.t < q.tEnd) continue;
#if NUM_VOLUMES > 1
      if (maxc(sT) > 0 && sv + 1 < VOLUME_COUNT) {
        sv++;
        trackerInit(vols[sv], k[sv], pos, sDir, sDist);
        k[sv].tau = expDraw(rng);
        continue;
      }
#endif
      float3 c = sL * sT;
      float cl = bounce <= 1 ? F.clampDirect : F.clampIndirect, mc = maxc(c);
      if (cl > 0 && mc > cl) c *= cl / mc;
      L += c;
      shadow = false;
      // Continue the path from the scattering point.
      float3 nd = sampleHG(dir, curG, rng.f2());
      lastPdf = phaseHG(dot(dir, nd), curG);
      dir = nd;
      for (uint i = 0; i < VOLUME_COUNT; i++) {
        trackerInit(vols[i], k[i], pos, dir, 1e20f);
        k[i].tau = expDraw(rng);
#if NUM_VOLUMES > 1
        pending[i] = false;
#endif
      }
      continue;
    }

    // ------------------------------------------------------ path segment
#if NUM_VOLUMES == 1
    bool escaped = !hit && q.t >= q.tEnd;
#endif
    if (escaped) {
      float2 uv = envUV(F, dir);
      float3 e = envRadiance(F, env, uv);
      if (bounce == 0) {
        alpha = 1 - clamp(toF(beta), 0.0f, 1.0f);
        if (F.envVisible) L += beta * e;
        sumA += F.envVisible ? clamp(e, 0.0f, 1.0f) : float3(0);
      } else {
        float p = envPdf(F, envCells, uv) * lastPick;
        float3 c = beta * e * (lastPdf * lastPdf / max(lastPdf * lastPdf + p * p, 1e-20f));
        float mc = maxc(c);
        if (F.clampIndirect > 0 && mc > F.clampIndirect) c *= F.clampIndirect / mc;
        L += c;
      }
      alive = false;
      continue;
    }
    if (!hit) continue;

    bool scatter = false;
#if BIASED
    {
      float s = (m.st.x + m.st.y + m.st.z) * (1.0f / 3.0f);
      float len = s * dt >= q.tau ? q.tau / s : dt;
#if HAS_EMISSION
      if (bounce == 0 || q.t < F.emitNear[vi]) L += beta * m.em * len;
#endif
      beta *= exp(-(m.st - s) * len);
      if (len < dt) {
        q.t += len;
        at = q.o + q.d * q.t;
        beta *= m.ss / max(s, 1e-20f);
        scatter = true;
      } else {
        q.tau -= s * dt;
        q.t += dt;
      }
    }
#else
    {
      float maj = q.hi;
#if HAS_EMISSION
      if (bounce == 0 || q.t < F.emitNear[vi]) L += beta * m.em / maj;
#endif
      float3 sn = max(maj - m.st, 0.0f);
      float3 bs = beta * m.ss, bn = beta * sn;
      float ps = bs.x + bs.y + bs.z, pn = bn.x + bn.y + bn.z, tot = ps + pn;
      if (tot <= 0) {
        if (bounce == 0) alpha = 1;
        alive = false;
        continue;
      }
      if (rng.f() * tot < ps) {
        beta = bs * (tot / (ps * maj));
        scatter = true;
      } else {
        beta = bn * (tot / (pn * maj));
      }
    }
#endif
    if (!scatter) {
      if (maxc(beta) < 1e-4f) {
        // Mostly absorbed: finish or boost, keeping the average unchanged.
        if (rng.f() < 0.1f) beta *= 10;
        else {
          if (bounce == 0) alpha = 1;
          alive = false;
        }
      }
      continue;
    }

    // ----------------------------------------------------- scattering
    pos = (V.refToWorld * float4(at, 1)).xyz;
    curG = m.g;
    if (!sawScatter) {
      sawScatter = true;
      alpha = 1;
      sumA += m.ss / max(m.st, 1e-20f);
      float foot = F.film.w * q.t / V.normScale.w;  // pixel size in voxels
      sumN += densityNormal(V, F, vi, at, max(1.5f, 0.75f * foot), rng);
    }
    bounce++;
    if (bounce > F.maxBounces) {
      alive = false;
      continue;
    }
    if (bounce > F.rrStart) {
      float p = min(maxc(beta), 0.98f);
      if (rng.f() >= p) {
        alive = false;
        continue;
      }
      beta /= p;
    }
    LightSample s;
    if (sampleLight(F, lights, env, envCells, vols, pos, dir, curG, rng, s, lastPick)) {
      sL = beta * s.L;
      sDir = s.dir;
      sDist = s.dist;
      sT = 1;
    } else {
      sL = 0;
      sT = 0;
      sDir = dir;
      sDist = 0;
    }
    sv = 0;
    trackerInit(vols[0], k[0], pos, sDir, sDist);
    k[0].tau = expDraw(rng);
    shadow = true;
  }

  float n = float(D.samples);
  accColor[pix] = sumC;
  accHalf[pix] = sumH;
  accAlbedo[pix] = float4(sumA, 0);
  accNormal[pix] = float4(sumN, float(first) + n);
}
