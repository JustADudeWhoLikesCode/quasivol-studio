// The scene: everything the Scene, Shading and Render pages edit.
//
// Stored as JSON inside a project. Every structure lists its fields once, in
// visit(), which both reads and writes them; missing fields keep their defaults,
// so projects from other versions still open.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "../render/msl.h"
#include "json.h"

namespace qv {

using msl::float3;
using msl::float4;
using V3 = float3;
inline V3 v3(float x, float y, float z) { return msl::vec<float3>(x, y, z); }
inline V3 v3(float x) { return msl::vec<float3>(x); }

struct Transform {
  V3 position = v3(0), rotation = v3(0), scale = v3(1);  // degrees, XYZ order like Blender
};
msl::float4x4 rotationMatrix(V3 degrees);
msl::float4x4 matrixOf(const Transform& t);
V3 lookingAlong(V3 dir);  // rotation that points local -Z along dir, Z up

struct Key {
  int frame = 1;
  Transform transform;
  float value = 0;  // focal length or light power
  float focus = 0, fStop = 0;  // of the camera; 0: this keyframe leaves them as they are
};

struct RampStop {
  float position = 0;
  float4 color = msl::vec<float4>(0);
};
struct Ramp {
  std::string mode = "Linear";
  std::vector<RampStop> stops;
  float4 sample(float t) const;
};
struct Node {
  int id = 0;
  std::string type;
  double x = 0, y = 0;
  std::map<std::string, std::vector<float>> values;
  std::map<std::string, std::string> options;
  bool hasRamp = false;
  Ramp ramp;
  bool muted = false;
  std::string label;
};
struct Link {
  int from = 0, to = 0;
  std::string output, input;
};
struct NodeGraph {
  std::vector<Node> nodes;
  std::vector<Link> links;
  const Node* node(int id) const;
  const Link* link(int to, const std::string& input) const;
  bool uses(const char* type) const;
};

enum class Filter { closest, linear, cubic };
enum class Precision { automatic, lossless, compact };
enum class SequenceEnd { hold, loop, hide };

struct VolumeObject {
  std::string id, name = "Volume", path;
  bool visible = true;
  Transform transform;
  V3 origin = v3(0);  // point of the file that sits at the position; pivot for rotation and scale
  // The transform is a cube's whole placement: take out the rotation that the bake already put into the voxels.
  bool undoBakedRotation = false;
  std::vector<Key> keys;
  NodeGraph graph;
  Filter interpolation = Filter::linear;
  Precision precision = Precision::automatic;
  int frameOffset = 0;
  SequenceEnd sequenceEnd = SequenceEnd::hold;
  msl::float4x4 matrix(V3 baked) const;  // file coordinates to world
};

enum class LightKind { point, spot, sun };
struct LightObject {
  std::string id, name = "Light";
  LightKind kind = LightKind::point;
  bool visible = true;
  Transform transform;
  std::vector<Key> keys;
  V3 color = v3(1);
  float power = 100, radius = 0.1f, spotAngle = 45, spotBlend = 0.15f, sunAngle = 0.5f;
};
struct CameraObject {
  Transform transform;
  std::vector<Key> keys;
  float focalLength = 50, sensorWidth = 36;
  bool depthOfField = false;
  float focusDistance = 8, fStop = 2.8f;
  CameraObject();
};

enum class EnvironmentMode { solid, gradient, sky, hdri };
struct EnvironmentSettings {
  EnvironmentMode mode = EnvironmentMode::gradient;
  float strength = 1;
  V3 color = v3(0.05f), top = v3(0.045f, 0.075f, 0.14f), horizon = v3(0.12f, 0.14f, 0.17f), bottom = v3(0.018f, 0.018f, 0.022f);
  float horizonSharpness = 1, sunElevation = 25, sunRotation = 40, sunIntensity = 1, haze = 1;
  std::string hdriPath;
  V3 tint = v3(1);
  float rotation = 0;
  bool visibleToCamera = true;
};

enum class TraceMode { unbiased, biased };
enum class Denoise { off, color, albedo, full };
enum class Prefilter { none, fast, accurate };
enum class Quality { fast, balanced, high };
struct RenderSettings {
  TraceMode mode = TraceMode::unbiased;
  int samples = 256, viewportSamples = 128;
  bool adaptive = true;
  float noiseThreshold = 0.02f;
  int minSamples = 32, maxBounces = 16, rouletteStart = 4;
  float filterWidth = 1.5f;
  int seed = 0;
  bool animateSeed = true;
  float emissionResolution = 25;  // percent of the volume's resolution
  float stepRate = 1, shadowStepRate = 2;
  int maxSteps = 1024;
  float clampDirect = 0, clampIndirect = 10;
  int simplifyAfter = 0;
  float simplifyAmount = 0.5f;
  Denoise denoise = Denoise::full;
  Prefilter prefilter = Prefilter::accurate;
  Quality denoiseQuality = Quality::high;
  bool viewportDenoise = true;
};
struct BloomSettings {
  bool enabled = false;
  float intensity = 0.15f, threshold = 1, knee = 0.5f, size = 0.7f;
  V3 tint = v3(1);
};
enum class ViewTransform { standard, agx, filmic, raw };
enum class ImageFormat { png8, png16, exrHalf, exrFull, tiff16, jpeg };
enum class AlphaMode { straight, premultiplied };
struct OutputSettings {
  int width = 1920, height = 1080, percent = 100;
  std::string folder, baseName = "frame_";
  ImageFormat format = ImageFormat::png16;
  ViewTransform view = ViewTransform::agx;
  float exposure = 0, contrast = 1, saturation = 1, gamma = 1;
  bool transparent = false;
  AlphaMode alphaMode = AlphaMode::straight;
  bool transparentGlow = true, checkerboard = true, saveRawEXR = false, overwrite = false, reuseIdentical = true;
  int checkpointSeconds = 60;
  int pixelWidth() const { return std::max(16, width * percent / 100); }
  int pixelHeight() const { return std::max(16, height * percent / 100); }
};
const char* formatExtension(ImageFormat f);

enum class KeyCurve { smooth, linear, constant };
enum class Playback { loop, once, bounce };
enum class TimeDisplay { frames, seconds, timecode };
struct TimelineSettings {
  int start = 1, end = 1, step = 1, current = 1;
  float fps = 24;  // also 23.976 and the like
  KeyCurve interpolation = KeyCurve::smooth;
  // How the window plays and counts; renders don't use these.
  Playback playback = Playback::loop;
  float speed = 1;
  TimeDisplay display = TimeDisplay::frames;
  std::vector<int> frames() const;
};

struct Scene {
  std::vector<VolumeObject> volumes;
  std::vector<LightObject> lights;
  CameraObject camera;
  EnvironmentSettings environment;
  RenderSettings render;
  BloomSettings bloom;
  OutputSettings output;
  TimelineSettings timeline;

  static Scene standard();  // a sun and a camera
  static Scene from(const Json& j);
  Json json() const;
  Scene at(int frame) const;  // with keyframes applied
};
Json nodeGraphJson(const NodeGraph& g);
NodeGraph nodeGraphFrom(const Json& j);
Json objectDefaults();  // new volume, light and so on, for the page

}  // namespace qv
