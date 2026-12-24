// Convergence test, resolve, bloom and display transforms.

constexpr sampler linearClamp(coord::normalized, address::clamp_to_edge, filter::linear);

inline float luma(float3 c) { return dot(c, float3(0.2126f, 0.7152f, 0.0722f)); }

// Marks pixels whose estimated error is still above the threshold, comparing
// all samples against every second one.
struct ConvergeArgs {
  uint width, height;
  float threshold;
  float exposure;
  uint wantError;
};
kernel void convergence(device const float4* color [[buffer(0)]], device const float4* halfC [[buffer(1)]],
                        device const float4* normal [[buffer(2)]], device uchar* active [[buffer(3)]],
                        constant ConvergeArgs& A [[buffer(4)]], device float* error [[buffer(5)]], uint2 p [[thread_position_in_grid]]) {
  float worst = 0;
  for (int y = -1; y <= 1; y++)
    for (int x = -1; x <= 1; x++) {
      int2 q = clamp(int2(p) + int2(x, y), int2(0), int2(A.width, A.height) - 1);
      uint i = q.y * A.width + q.x;
      float n = normal[i].w;
      if (n < 2) { worst = 1e9f; continue; }
      float4 a = color[i] / n, b = halfC[i] / max(floor(n * 0.5f), 1.0f);
      float3 d = abs(a.xyz - b.xyz) * A.exposure;
      float l = (a.x + a.y + a.z) * A.exposure;
      worst = max(worst, (d.x + d.y + d.z + abs(a.w - b.w)) / sqrt(0.01f + max(l, 0.0f) + a.w * 0.1f));
    }
  active[p.y * A.width + p.x] = worst > A.threshold ? 1 : 0;
  if (A.wantError) error[p.y * A.width + p.x] = worst;
}

// Divides accumulated sums by the sample count.
kernel void resolve(device const float4* color [[buffer(0)]], device const float4* albedo [[buffer(1)]],
                    device const float4* normal [[buffer(2)]], device float4* outC [[buffer(3)]],
                    device float4* outA [[buffer(4)]], device float4* outN [[buffer(5)]],
                    uint i [[thread_position_in_grid]]) {
  float n = max(normal[i].w, 1.0f);
  outC[i] = color[i] / n;
  outA[i] = float4(clamp(albedo[i].xyz / n, 0.0f, 1.0f), 1);
  outN[i] = float4(normal[i].xyz / n, 1);
}

// ---- bloom: progressive down/upsampling, which gives a smooth wide glow
kernel void bloomPrefilter(device const float4* src [[buffer(0)]], constant GPUBloom& B [[buffer(1)]],
                           constant uint2& size [[buffer(2)]], texture2d<float, access::write> dst [[texture(0)]],
                           uint2 p [[thread_position_in_grid]]) {
  float3 sum = 0;
  float w = 0;
  for (int y = 0; y < 2; y++)
    for (int x = 0; x < 2; x++) {
      uint2 q = min(p * 2 + uint2(x, y), size - 1);
      float3 c = min(max(src[q.y * size.x + q.x].xyz, 0.0f), B.clampMax);
      float k = 1 / (1 + luma(c));  // keeps single hot pixels from flickering
      sum += c * k;
      w += k;
    }
  float3 c = sum / w;
  float b = max3(c.x, c.y, c.z), soft = clamp(b - B.threshold + B.knee, 0.0f, 2 * B.knee);
  soft = soft * soft / (4 * B.knee + 1e-5f);
  c *= max(soft, b - B.threshold) / max(b, 1e-5f);
  dst.write(float4(c * B.tint.xyz, 1), p);
}
kernel void bloomDown(texture2d<float> src [[texture(0)]], texture2d<float, access::write> dst [[texture(1)]],
                      uint2 p [[thread_position_in_grid]]) {
  float2 t = 1 / float2(src.get_width(), src.get_height());
  float2 uv = (float2(p) + 0.5f) / float2(dst.get_width(), dst.get_height());
  auto s = [&](float x, float y) { return src.sample(linearClamp, uv + float2(x, y) * t).xyz; };
  float3 c = s(0, 0) * 0.125f;
  c += (s(-2, -2) + s(2, -2) + s(-2, 2) + s(2, 2)) * 0.03125f;
  c += (s(0, -2) + s(-2, 0) + s(2, 0) + s(0, 2)) * 0.0625f;
  c += (s(-1, -1) + s(1, -1) + s(-1, 1) + s(1, 1)) * 0.125f;
  dst.write(float4(c, 1), p);
}
kernel void bloomUp(texture2d<float> low [[texture(0)]], texture2d<float> cur [[texture(1)]],
                    texture2d<float, access::write> dst [[texture(2)]], constant GPUBloom& B [[buffer(0)]],
                    uint2 p [[thread_position_in_grid]]) {
  float2 t = 1 / float2(low.get_width(), low.get_height());
  float2 uv = (float2(p) + 0.5f) / float2(dst.get_width(), dst.get_height());
  auto s = [&](float x, float y) { return low.sample(linearClamp, uv + float2(x, y) * t).xyz; };
  float3 c = s(0, 0) * 4 + (s(-1, 0) + s(1, 0) + s(0, -1) + s(0, 1)) * 2 + s(-1, -1) + s(1, -1) + s(-1, 1) + s(1, 1);
  dst.write(float4(mix(cur.read(p).xyz, c / 16, B.scatter), 1), p);
}

// ---- display transforms
inline float3 toSRGB(float3 c) {
  c = clamp(c, 0.0f, 1.0f);
  return select(1.055f * pow(c, 1 / 2.4f) - 0.055f, 12.92f * c, c <= 0.0031308f);
}
inline float3 agx(float3 c) {
  // Fit of the AgX transform by Benjamin Wrensch (MIT, see THIRD_PARTY.md).
  // Rec.709 in, display-encoded out.
  const float3x3 inM = float3x3(float3(0.842479062253094, 0.0423282422610123, 0.0423756549057051),
                                float3(0.0784335999999992, 0.878468636469772, 0.0784336),
                                float3(0.0792237451477643, 0.0791661274605434, 0.879142973793104));
  const float3x3 outM = float3x3(float3(1.19687900512017, -0.0528968517574562, -0.0529716355144438),
                                 float3(-0.0980208811401368, 1.15190312990417, -0.0980434501171241),
                                 float3(-0.0990297440797205, -0.0989611768448433, 1.15107367264116));
  c = inM * max(c, 0.0f);
  c = clamp((log2(max(c, 1e-10f)) + 12.47393f) / (4.026069f + 12.47393f), 0.0f, 1.0f);
  float3 x2 = c * c, x4 = x2 * x2;
  c = 15.5f * x4 * x2 - 40.14f * x4 * c + 31.96f * x4 - 6.868f * x2 * c + 0.4298f * x2 + 0.1191f * c - 0.00232f;
  c = outM * c;
  // The fit is encoded for a 2.2 display; convert to sRGB encoding.
  return toSRGB(pow(clamp(c, 0.0f, 1.0f), 2.2f));
}
inline float3 filmic(float3 c) {
  // Fit of the ACES RRT and ODT by Stephen Hill (MIT, see THIRD_PARTY.md).
  const float3x3 a = float3x3(float3(0.59719, 0.07600, 0.02840), float3(0.35458, 0.90834, 0.13383),
                              float3(0.04823, 0.01566, 0.83777));
  const float3x3 b = float3x3(float3(1.60475, -0.10208, -0.00327), float3(-0.53108, 1.10813, -0.07276),
                              float3(-0.07367, -0.00605, 1.07602));
  c = a * max(c, 0.0f);
  c = (c * (c + 0.0245786f) - 0.000090537f) / (c * (0.983729f * c + 0.4329510f) + 0.238081f);
  return toSRGB(b * c);
}
// Hash by Dave Hoskins (MIT, see THIRD_PARTY.md).
inline float hash12(float2 p) {
  float3 q = fract(p.xyx * 0.1031f);
  q += dot(q, q.yzx + 33.33f);
  return fract((q.x + q.y) * q.z);
}

inline float4 grade(constant GPUPost& P, float4 c, uint2 p) {
  float3 v = c.xyz * P.exposure;
  if (P.transform == 3) return float4(v, c.w);
  if (P.saturation != 1) v = max(mix(float3(luma(v)), v, P.saturation), 0.0f);
  if (P.contrast != 1) v = 0.18f * pow(max(v, 0.0f) / 0.18f, P.contrast);
  if (P.transform == 1) v = agx(v);
  else if (P.transform == 2) v = filmic(v);
  else v = toSRGB(v);
  if (P.gamma != 1) v = pow(v, 1 / P.gamma);
  return float4(v, c.w);
}

kernel void present(device const float4* color [[buffer(0)]], constant GPUPost& P [[buffer(1)]],
                    device const float4* normal [[buffer(2)]], texture2d<float> bloom [[texture(0)]],
                    texture2d<float, access::write> dst [[texture(1)]], uint2 p [[thread_position_in_grid]]) {
  uint2 q = min(uint2((float2(p) + 0.5f) * float2(P.width, P.height) / float2(P.outW, P.outH)),
                uint2(P.width, P.height) - 1);
  uint i = q.y * P.width + q.x;
  float4 c = color[i];
  if (P.pass == 4) {
    float t = clamp(normal[i].w / max(P.maxSamples, 1.0f), 0.0f, 1.0f);
    dst.write(float4(mix(float3(0.05f, 0.07f, 0.2f), float3(1.0f, 0.85f, 0.3f), t), 1), p);
    return;
  }
  if (P.source == 0) c /= max(normal[i].w, 1.0f);
  if (P.pass == 1) { dst.write(float4(toSRGB(c.xyz), 1), p); return; }
  if (P.pass == 2) { dst.write(float4(c.xyz * 0.5f + 0.5f, 1), p); return; }
  if (P.pass == 3) { dst.write(float4(float3(c.w), 1), p); return; }
  c.w = clamp(c.w, 0.0f, 1.0f);
  if (P.bloom > 0) {
    float3 g = P.bloom * bloom.sample(linearClamp, (float2(p) + 0.5f) / float2(P.outW, P.outH)).xyz;
    c.xyz += P.transparent && !P.glowAlpha ? g * c.w : g;
  }
  bool straight = P.transparent && P.transform != 3;
  if (straight) {
    // The view transform needs colour that is not multiplied by alpha. Glow has
    // colour but no coverage, so it gets enough alpha to stay visible.
    if (P.glowAlpha) c.w = clamp(max(c.w, 1 - exp(-max3(c.x, c.y, c.z) * P.exposure)), 0.0f, 1.0f);
    c.xyz = c.w > 1e-4f ? c.xyz / c.w : float3(0);
  }
  float4 o = grade(P, c, p);
  if (!P.transparent) o.w = 1;
  else if (P.checker > 0) {
    uint2 k = uint2(float2(p) / P.checker);
    float3 back = ((k.x + k.y) & 1) ? 0.20f : 0.145f;
    o = float4(straight ? mix(back, o.xyz, o.w) : back * (1 - o.w) + o.xyz, 1);
  } else if (straight && P.premultiply) o.xyz *= o.w;
  if (P.dither) o.xyz += (hash12(float2(p)) - 0.5f) / 255.0f;
  dst.write(o, p);
}
