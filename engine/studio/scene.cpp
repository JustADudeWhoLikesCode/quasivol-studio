// Reads a scene from its JSON, applies keyframes for a frame, and fills in what is missing.
#include "scene.h"
#include "../bake/params.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace qv {

using msl::vec;

// ------------------------------------------------------------------ transforms

msl::float4x4 rotationMatrix(V3 deg) {
  const V3 r = deg * 0.017453292519943295f, c = msl::cos(r), s = msl::sin(r);
  msl::float4x4 m;  // Rz * Ry * Rx
  m[0] = vec<float4>(c.y * c.z, c.y * s.z, -s.y, 0.f);
  m[1] = vec<float4>(s.x * s.y * c.z - c.x * s.z, s.x * s.y * s.z + c.x * c.z, s.x * c.y, 0.f);
  m[2] = vec<float4>(c.x * s.y * c.z + s.x * s.z, c.x * s.y * s.z - s.x * c.z, c.x * c.y, 0.f);
  m[3] = vec<float4>(0.f, 0.f, 0.f, 1.f);
  return m;
}
msl::float4x4 matrixOf(const Transform& t) {
  msl::float4x4 m = rotationMatrix(t.rotation);
  for (int i = 0; i < 3; i++) m[i] *= std::fabs(t.scale[i]) < 1e-6f ? 1e-6f : t.scale[i];
  m[3] = vec<float4>(t.position, 1.f);
  return m;
}
V3 lookingAlong(V3 d) {
  d = msl::length(d) > 0 ? msl::normalize(d) : v3(0, 0, -1);
  const float pitch = std::acos(std::clamp(-d.z, -1.f, 1.f));
  const float yaw = std::fabs(d.x) + std::fabs(d.y) < 1e-6f ? 0 : std::atan2(-d.x, d.y);
  return v3(pitch, 0, yaw) * 57.29577951308232f;
}
CameraObject::CameraObject() {
  transform.position = v3(4, -4, 2.8f);
  transform.rotation = lookingAlong(v3(-4, 4, -2.8f));
}
msl::float4x4 VolumeObject::matrix(V3 baked) const {
  msl::float4x4 o = rotationMatrix(v3(0));
  o[3] = vec<float4>(-origin, 1.f);
  if (!undoBakedRotation || !msl::any(baked != 0.f)) return matrixOf(transform) * o;
  const msl::float4x4 r = rotationMatrix(baked);
  msl::float4x4 t = rotationMatrix(v3(0));
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) t[i][j] = r[j][i];
  return matrixOf(transform) * t * o;
}

// ------------------------------------------------------------------ keyframes

namespace {
// One number of the keyframes at a frame.
template <class Get>
float keyed(const std::vector<Key>& keys, float frame, KeyCurve mode, Get get) {
  if (frame <= float(keys.front().frame)) return get(keys.front());
  if (frame >= float(keys.back().frame)) return get(keys.back());
  size_t i = 0;
  while (i + 1 < keys.size() && float(keys[i + 1].frame) <= frame) i++;
  const Key &a = keys[i], &b = keys[i + 1];
  const float y1 = get(a), y2 = get(b);
  if (mode == KeyCurve::constant) return y1;
  const float span = float(b.frame - a.frame), t = (frame - float(a.frame)) / span;
  if (mode == KeyCurve::linear) return y1 + (y2 - y1) * t;
  // Cubic through neighbouring keys; tangents flatten at the ends and at
  // reversals so motion never overshoots a key.
  const float d = (y2 - y1) / span;
  auto tangent = [](float before, float after, float sb, float sa) {
    return before * after <= 0 ? 0.f : (sb + sa) * 3 / ((2 * sa + sb) / before + (sa + 2 * sb) / after);
  };
  float m1 = 0, m2 = 0;
  if (i > 0) {
    const float s0 = float(a.frame - keys[i - 1].frame);
    m1 = tangent((y1 - get(keys[i - 1])) / s0, d, s0, span);
  }
  if (i + 2 < keys.size()) {
    const float s1 = float(keys[i + 2].frame - b.frame);
    m2 = tangent(d, (get(keys[i + 2]) - y2) / s1, span, s1);
  }
  const float t2 = t * t, t3 = t2 * t;
  return y1 * (2 * t3 - 3 * t2 + 1) + m1 * span * (t3 - 2 * t2 + t) + y2 * (3 * t2 - 2 * t3) + m2 * span * (t3 - t2);
}
Transform keyedTransform(const std::vector<Key>& keys, float frame, KeyCurve mode) {
  Transform r;
  for (V3 Transform::*part : {&Transform::position, &Transform::rotation, &Transform::scale})
    for (int k = 0; k < 3; k++) (r.*part)[k] = keyed(keys, frame, mode, [&](const Key& q) { return (q.transform.*part)[k]; });
  return r;
}
}  // namespace

// The scene at one frame: keyframes turned into plain values.
Scene Scene::at(int frame) const {
  Scene s = *this;
  const float f = float(frame);
  const KeyCurve m = timeline.interpolation;
  const auto value = [](const Key& k) { return k.value; };
  for (auto& v : s.volumes)
    if (!v.keys.empty()) v.transform = keyedTransform(v.keys, f, m);
  for (auto& l : s.lights)
    if (!l.keys.empty()) l.transform = keyedTransform(l.keys, f, m), l.power = keyed(l.keys, f, m, value);
  if (CameraObject& c = s.camera; !c.keys.empty()) {
    const float focus = c.focusDistance, stop = c.fStop;
    c.transform = keyedTransform(c.keys, f, m), c.focalLength = keyed(c.keys, f, m, value);
    c.focusDistance = keyed(c.keys, f, m, [&](const Key& k) { return k.focus > 0 ? k.focus : focus; });
    c.fStop = keyed(c.keys, f, m, [&](const Key& k) { return k.fStop > 0 ? k.fStop : stop; });
  }
  s.timeline.current = frame;
  return s;
}

std::vector<int> TimelineSettings::frames() const {
  std::vector<int> r;
  if (end < start) return {start};
  for (int64_t f = start; f <= end; f += std::max(1, step)) r.push_back(int(f));
  return r;
}

// The color at a place of a ramp.
float4 Ramp::sample(float t) const {
  std::vector<RampStop> s = stops;
  if (s.empty()) return vec<float4>(0);
  std::stable_sort(s.begin(), s.end(), [](const RampStop& a, const RampStop& b) { return a.position < b.position; });
  if (t <= s.front().position) return s.front().color;
  if (t >= s.back().position) return s.back().color;
  size_t i = 0;
  while (i + 1 < s.size() && s[i + 1].position <= t) i++;
  const RampStop &p = s[i], &q = s[std::min(i + 1, s.size() - 1)];
  float f = q.position > p.position ? (t - p.position) / (q.position - p.position) : 0;
  if (mode == "Constant") return p.color;
  if (mode == "Ease") f = f * f * (3 - 2 * f);
  if (mode == "Smooth") {
    const float4 o = s[i ? i - 1 : 0].color, n = s[std::min(i + 2, s.size() - 1)].color;
    const float f2 = f * f, f3 = f2 * f;
    const float4 r = (p.color * 2 + (q.color - o) * f + (o * 2 - p.color * 5 + q.color * 4 - n) * f2 + (p.color * 3 - o - q.color * 3 + n) * f3) * 0.5f;
    return msl::min(msl::max(r, vec<float4>(0)), vec<float4>(1e6f));
  }
  return p.color + (q.color - p.color) * f;
}

const Node* NodeGraph::node(int id) const {
  for (const auto& n : nodes)
    if (n.id == id) return &n;
  return nullptr;
}
const Link* NodeGraph::link(int to, const std::string& input) const {
  for (const auto& l : links)
    if (l.to == to && l.input == input) return &l;
  return nullptr;
}
bool NodeGraph::uses(const char* type) const {
  for (const auto& n : nodes)
    if (n.type == type) return true;
  return false;
}
const char* formatExtension(ImageFormat f) {
  static const char* e[] = {"png", "png", "exr", "exr", "tif", "jpg"};
  return e[int(f)];
}

// ------------------------------------------------------------------ JSON

namespace {

// Names used in files, in the order of the enum. VolTracer's older long names
// (after a '|') are understood when reading.
template <class E> struct Names;
#define QV_NAMES(E, ...) \
  template <> struct Names<E> { static constexpr const char* list[] = {__VA_ARGS__}; };
QV_NAMES(Filter, "closest|Closest", "linear|Linear", "cubic|Cubic (smoothest)")
QV_NAMES(Precision, "auto|Automatic", "lossless|Lossless", "compact|Compact")
QV_NAMES(SequenceEnd, "hold|Hold last frame", "loop|Loop", "hide|Empty")
QV_NAMES(LightKind, "point|Point", "spot|Spot", "sun|Sun")
QV_NAMES(EnvironmentMode, "solid|Solid colour", "gradient|Gradient", "sky|Physical sky", "hdri|HDRI image")
QV_NAMES(TraceMode, "unbiased|Unbiased (exact)", "biased|Biased (ray marched)")
QV_NAMES(Denoise, "off|Off", "color|Colour only", "albedo|Colour + albedo", "full|Colour + albedo + normal")
QV_NAMES(Prefilter, "none|None", "fast|Fast", "accurate|Accurate")
QV_NAMES(Quality, "fast|Fast", "balanced|Balanced", "high|High")
QV_NAMES(ViewTransform, "standard|Standard", "agx|AgX", "filmic|Filmic", "raw|Raw (linear)")
QV_NAMES(ImageFormat, "png8|PNG 8-bit", "png16|PNG 16-bit", "exr16|OpenEXR 16-bit|exrHalf", "exr32|OpenEXR 32-bit|exrFull", "tiff16|TIFF 16-bit", "jpeg|JPEG")
QV_NAMES(AlphaMode, "straight|Straight", "premultiplied|Premultiplied")
QV_NAMES(KeyCurve, "smooth|Smooth", "linear|Linear", "constant|Hold")
QV_NAMES(Playback, "loop|Again and again", "once|Once", "bounce|Forward and back")
QV_NAMES(TimeDisplay, "frames|Frames", "seconds|Seconds", "timecode|Timecode")

// Projects can come from anyone: no number may become infinite or absurd.
float sane(double v) { return std::isfinite(v) ? float(std::clamp(v, -1e12, 1e12)) : 0.f; }
// Reads values that may be missing or of the wrong kind; what is there already stays then.
struct Reader {
  const Json& j;
  void operator()(const char* k, bool& v) { v = j[k].boolean(v); }
  void operator()(const char* k, int& v) { v = j[k].integer(v); }
  void operator()(const char* k, float& v) {
    v = sane(j[k].number(double(v)));
  }
  void operator()(const char* k, std::string& v) { v = j[k].string(v); }
  void operator()(const char* k, V3& v) {
    if (j[k].size() >= 3)
      for (int i = 0; i < 3; i++) v[i] = sane(j[k][i].number(double(v[i])));
  }
  template <class E>
    requires std::is_enum_v<E>
  void operator()(const char* k, E& v) {
    if (!j[k].isString()) return;
    int i = 0;
    for (const std::string n : Names<E>::list) {
      for (size_t a = 0, b; a <= n.size(); a = b + 1) {
        b = std::min(n.find('|', a), n.size());
        if (j[k].string() == n.substr(a, b - a)) v = E(i);
      }
      i++;
    }
  }
  template <class T>
    requires std::is_class_v<T>
  void operator()(const char* k, T& v) {
    if (!j[k].isObject()) return;
    Reader r{j[k]};
    visit(r, v);
  }
  template <class T>
  void operator()(const char* k, std::vector<T>& v) {
    if (!j[k].isArray()) return;
    v.clear();
    for (const Json& i : j[k].items()) {
      Reader r{i};
      T t;
      visit(r, t);
      v.push_back(std::move(t));
    }
  }
};
// Shortest decimal that gives the same 32-bit number, so files stay readable.
double tidy(float f) {
  char b[32];
  for (int p = 6; p < 10; p++) {
    std::snprintf(b, sizeof b, "%.*g", p, double(f));
    if (std::strtof(b, nullptr) == f) break;
  }
  return std::strtod(b, nullptr);
}
// The same way back.
struct Writer {
  Json& j;
  void operator()(const char* k, bool& v) { j.set(k, v); }
  void operator()(const char* k, int& v) { j.set(k, v); }
  void operator()(const char* k, float& v) { j.set(k, tidy(v)); }
  void operator()(const char* k, std::string& v) { j.set(k, v); }
  void operator()(const char* k, V3& v) {
    Json a = Json::array();
    for (int i = 0; i < 3; i++) a.push(tidy(v[i]));
    j.set(k, a);
  }
  template <class E>
    requires std::is_enum_v<E>
  void operator()(const char* k, E& v) {
    const std::string n = Names<E>::list[int(v)];
    j.set(k, n.substr(0, n.find('|')));
  }
  template <class T>
    requires std::is_class_v<T>
  void operator()(const char* k, T& v) {
    Json o = Json::object();
    Writer w{o};
    visit(w, v);
    j.set(k, o);
  }
  template <class T>
  void operator()(const char* k, std::vector<T>& v) {
    Json a = Json::array();
    for (T& t : v) {
      Json o = Json::object();
      Writer w{o};
      visit(w, t);
      a.push(o);
    }
    j.set(k, a);
  }
};

#define F(name) v(#name, o.name)
template <class V> void visit(V& v, Transform& o) { F(position); F(rotation); F(scale); }
template <class V> void visit(V& v, Key& o) { F(frame); F(transform); F(value); F(focus); F(fStop); }
template <class V> void visit(V& v, VolumeObject& o) {
  F(id); F(name); F(path); F(visible); F(transform); F(origin); F(undoBakedRotation); F(keys); F(graph);
  F(interpolation); F(precision); F(frameOffset); F(sequenceEnd);
}
template <class V> void visit(V& v, LightObject& o) {
  F(id); F(name); F(kind); F(visible); F(transform); F(keys); F(color); F(power); F(radius); F(spotAngle); F(spotBlend); F(sunAngle);
}
template <class V> void visit(V& v, CameraObject& o) {
  F(transform); F(keys); F(focalLength); F(sensorWidth); F(depthOfField); F(focusDistance); F(fStop);
}
template <class V> void visit(V& v, EnvironmentSettings& o) {
  F(mode); F(strength); F(color); F(top); F(horizon); F(bottom); F(horizonSharpness); F(sunElevation); F(sunRotation);
  F(sunIntensity); F(haze); F(hdriPath); F(tint); F(rotation); F(visibleToCamera);
}
template <class V> void visit(V& v, RenderSettings& o) {
  F(mode); F(samples); F(viewportSamples); F(adaptive); F(noiseThreshold); F(minSamples); F(maxBounces); F(rouletteStart);
  F(filterWidth); F(seed); F(animateSeed); F(emissionResolution); F(stepRate); F(shadowStepRate); F(maxSteps); F(clampDirect);
  F(clampIndirect); F(simplifyAfter); F(simplifyAmount); F(denoise); F(prefilter); F(denoiseQuality); F(viewportDenoise);
}
template <class V> void visit(V& v, BloomSettings& o) { F(enabled); F(intensity); F(threshold); F(knee); F(size); F(tint); }
template <class V> void visit(V& v, OutputSettings& o) {
  F(width); F(height); F(percent); F(folder); F(baseName); F(format); F(view); F(exposure); F(contrast); F(saturation); F(gamma);
  F(transparent); F(alphaMode); F(transparentGlow); F(checkerboard); F(saveRawEXR); F(overwrite); F(reuseIdentical); F(checkpointSeconds);
}
template <class V> void visit(V& v, TimelineSettings& o) { F(start); F(end); F(step); F(fps); F(current); F(interpolation); F(playback); F(speed); F(display); }
template <class V> void visit(V& v, Scene& o) {
  F(volumes); F(lights); F(camera); F(environment); F(render); F(bloom); F(output); F(timeline);
}
#undef F
template <class V> void visit(V& v, NodeGraph& o) {
  if constexpr (std::is_same_v<V, Reader>) o = nodeGraphFrom(v.j);
  else v.j = nodeGraphJson(o);
}
}  // namespace

// A material from its JSON.
NodeGraph nodeGraphFrom(const Json& j) {
  NodeGraph g;
  for (const Json& n : j["nodes"].items()) {
    Node o;
    o.id = n["id"].integer();
    o.type = n["type"].string();
    o.x = n["x"].number(), o.y = n["y"].number();
    for (const auto& [k, v] : n["values"].members()) {
      auto& to = o.values[k];
      if (v.isNumber()) to.push_back(sane(v.number()));
      for (const Json& i : v.items()) to.push_back(sane(i.number()));
    }
    for (const auto& [k, v] : n["options"].members()) o.options[k] = v.string();
    if (const Json& r = n["ramp"]; r.isObject()) {
      o.hasRamp = true;
      o.ramp.mode = r["mode"].string("Linear");
      for (const Json& s : r["stops"].items()) {
        RampStop q;
        q.position = sane(s["position"].number());
        for (int i = 0; i < 4; i++) q.color[i] = sane(s["color"][i].number(i == 3 ? 1 : 0));
        o.ramp.stops.push_back(q);
      }
    }
    o.muted = n["muted"].boolean();
    o.label = n["label"].string("");
    g.nodes.push_back(std::move(o));
  }
  for (const Json& l : j["links"].items())
    g.links.push_back({l["from"].integer(), l["to"].integer(), l["output"].string(), l["input"].string()});
  return g;
}

// And back.
Json nodeGraphJson(const NodeGraph& g) {
  Json nodes = Json::array(), links = Json::array();
  for (const Node& n : g.nodes) {
    Json o = Json::object(), values = Json::object(), options = Json::object();
    o.set("id", n.id).set("type", n.type).set("x", n.x).set("y", n.y);
    for (const auto& [k, v] : n.values) {
      Json a = Json::array();
      for (float f : v) a.push(tidy(f));
      values.set(k, a);
    }
    for (const auto& [k, v] : n.options) options.set(k, v);
    o.set("values", values).set("options", options);
    if (n.hasRamp) {
      Json stops = Json::array();
      for (const RampStop& s : n.ramp.stops) {
        Json c = Json::array();
        for (int i = 0; i < 4; i++) c.push(tidy(s.color[i]));
        stops.push(Json::object().set("position", tidy(s.position)).set("color", c));
      }
      o.set("ramp", Json::object().set("mode", n.ramp.mode).set("stops", stops));
    }
    if (n.muted) o.set("muted", true);
    if (!n.label.empty()) o.set("label", n.label);
    nodes.push(o);
  }
  for (const Link& l : g.links) links.push(Json::object().set("from", l.from).set("output", l.output).set("to", l.to).set("input", l.input));
  return Json::object().set("nodes", nodes).set("links", links);
}

Scene Scene::standard() {
  Scene s;
  LightObject sun;
  sun.id = "sun";
  sun.name = "Sun";
  sun.kind = LightKind::sun;
  sun.transform.position = v3(-3.5f, -3, 4);
  sun.transform.rotation = lookingAlong(v3(3.5f, 3, -4));
  sun.power = 8;
  s.lights.push_back(sun);
  return s;
}
// Each effect is a volume of its own, in the same place as the fractal. Its file is drawn when it is needed.
static void addEffects(Scene& s, const Json& l) {
  const auto f = std::find_if(s.volumes.begin(), s.volumes.end(), [](const VolumeObject& v) { return v.id == "fractal" && !v.path.empty(); });
  if (!l.isObject() || f == s.volumes.end()) return;
  const VolumeObject fractal = *f;
  for (const mb::EffectKind kind : {mb::EffectKind::Lightning, mb::EffectKind::Drip, mb::EffectKind::Smoke})
    for (int n = 1; n <= mb::kMostEffects; n++) {
      const std::string name = mb::effectName(kind, n), first = mb::effectName(kind, 1);
      if (const Json& on = l["settings"][name]; on.string("") != "on" && !on.boolean(false)) continue;
      // Its settings, under the names of the first effect: the volume stays the same if effects change places.
      Json own = Json::object();
      double color[3] = {0.55, 0.72, 1};
      if (kind == mb::EffectKind::Smoke) color[0] = color[1] = 0.8, color[2] = 0.82;
      for (const auto& [k, v] : l["settings"].members()) {
        if (k == name + "_color") std::sscanf(v.string("").c_str(), "%lf %lf %lf", color, color + 1, color + 2);
        else if (k == name || k.rfind(name + "_", 0) == 0) own.set(first + k.substr(name.size()), v);
      }
      if (own.has((first + "_weights").c_str())) own.set("weights", l["settings"]["weights"]);
      VolumeObject v = fractal;
      v.id = name, v.name = first + " " + std::to_string(n), v.interpolation = {};
      v.name[0] = char(std::toupper(v.name[0]));
      v.path = "effect:" + Json::object().set("around", fractal.path).set("name", name).set("whole", l["whole"].string("")).set("settings", own).set("frames", l["frames"].string("1")).set("fps", l["fps"].isNumber() ? l["fps"] : Json(24)).set("together", l["together"].boolean(false)).dump();
      // In a draft, smoke that a bake will merge into the fractal looks like it does then.
      if (kind == mb::EffectKind::Drip || (kind == mb::EffectKind::Smoke && l["together"].boolean(false))) {
        // It is the same stuff as the fractal.
        for (Node& node : v.graph.nodes)
          if (const auto o = node.options.find("grid"); node.type == "grid" && o != node.options.end() && o->second == "density") o->second = first;
      } else {
        // The grid holds how bright or thick it is, the material adds the color.
        const Json tint = Json::array().push(color[0]).push(color[1]).push(color[2]);
        Json graph;
        std::string err;
        Json::parse(kind == mb::EffectKind::Lightning
          ? R"({"nodes":[{"id":1,"type":"output"},{"id":2,"type":"emission","values":{"color":[1,1,1],"strength":[1]}},{"id":3,"type":"grid","options":{"grid":"lightning"}}],
              "links":[{"from":3,"output":"value","to":2,"input":"strength"},{"from":2,"output":"shader","to":1,"input":"volume"}]})"
          : R"({"nodes":[{"id":1,"type":"output"},{"id":2,"type":"principled","values":{"color":[1,1,1],"density":[1],"strength":[0]}},{"id":3,"type":"grid","options":{"grid":"smoke"}},{"id":4,"type":"math","values":{"a":[1],"b":[10]},"options":{"op":"Multiply"}}],
              "links":[{"from":3,"output":"value","to":4,"input":"a"},{"from":4,"output":"value","to":2,"input":"density"},{"from":2,"output":"shader","to":1,"input":"volume"}]})", graph, err);
        graph.at("nodes").items()[1].at("values").set("color", tint);
        Reader r{graph};
        visit(r, v.graph);
      }
      s.volumes.push_back(std::move(v));
    }
}

// A whole scene from a project.
Scene Scene::from(const Json& j) {
  Scene s = standard();
  Reader r{j};
  visit(r, s);
  int n = 0;
  auto fix = [&](auto& list, const char* kind) {
    for (auto& o : list) {
      if (o.id.empty()) o.id = std::string(kind) + std::to_string(++n);
      std::sort(o.keys.begin(), o.keys.end(), [](const Key& a, const Key& b) { return a.frame < b.frame; });
    }
  };
  addEffects(s, j["lightning"]);
  fix(s.volumes, "volume");
  fix(s.lights, "light");
  std::sort(s.camera.keys.begin(), s.camera.keys.end(), [](const Key& a, const Key& b) { return a.frame < b.frame; });
  // The same limits as in the window.
  auto within = [](int& v, int lo, int hi) { v = std::clamp(v, lo, hi); };
  within(s.output.width, 1, 32768), within(s.output.height, 1, 32768), within(s.output.percent, 1, 1000);
  within(s.output.checkpointSeconds, 0, 1000000);
  auto& t = s.timeline;
  within(t.start, -1000000, 1000000), within(t.end, -1000000, 1000000), within(t.current, -1000000, 1000000);
  within(t.step, 1, 1000000);
  t.fps = std::clamp(t.fps, 1.0f, 1000.0f), t.speed = std::clamp(t.speed, 0.01f, 100.0f);
  within(s.render.samples, 1, 1000000), within(s.render.viewportSamples, 1, 1000000), within(s.render.minSamples, 0, 1000000);
  within(s.render.maxBounces, 0, 1024), within(s.render.rouletteStart, 0, 1024), within(s.render.maxSteps, 1, 1000000);
  within(s.render.simplifyAfter, 0, 1000000);
  for (VolumeObject& v : s.volumes) within(v.frameOffset, -1000000, 1000000);
  return s;
}
Json Scene::json() const {
  Json j = Json::object();
  Writer w{j};
  visit(w, const_cast<Scene&>(*this));
  return j;
}
Json objectDefaults() {
  Json j = Json::object();
  Writer w{j};
  VolumeObject v;
  LightObject l;
  Scene s = Scene::standard();
  w("volume", v);
  w("light", l);
  w("scene", s);
  return j;
}

}  // namespace qv
