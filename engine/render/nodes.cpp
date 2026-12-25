// The list of all material nodes, and the compiler that turns a node graph into steps for the
// shaders.
#include "nodes.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <initializer_list>

namespace qv {

using msl::vec;

namespace {

constexpr float kFree = 3.4e38f;

struct Input {
  std::string key, label;
  char type;  // F number, C color, V vector, S shader
  std::vector<float> value;
  float lo = -kFree, hi = kFree;
  bool linkOnly = false;
  // Shown only when an option has one of these values.
  std::string whenOption = "";
  std::vector<std::string> whenValues = {};
};
struct Output {
  std::string key, label;
  char type;
};
struct Option {
  std::string key, label;
  std::vector<std::string> choices;
};
struct Emit;
struct Def {
  std::string type, title, category;
  int width = 170;
  std::vector<Input> inputs;
  std::vector<Output> outputs;
  std::vector<Option> options;
  bool ramp = false;
  std::string help;
  std::function<std::map<std::string, Operand>(Emit&)> emit;
};

const Def* find(const std::string& type);

struct Emit {
  const NodeGraph& graph;
  const Node& node;
  const Def& def;
  std::map<std::string, Operand> in;
  GraphCompiler& c;

  const Operand& operator[](const char* k) const { return in.at(k); }
  std::string option(const char* k) const {
    const auto i = node.options.find(k);
    if (i != node.options.end()) return i->second;
    for (const auto& o : def.options)
      if (o.key == k) return o.choices[0];
    return {};
  }
  int index(const char* k) const {
    for (const auto& o : def.options)
      if (o.key == k)
        for (size_t i = 0; i < o.choices.size(); i++)
          if (o.choices[i] == option(k)) return int(i);
    return 0;
  }
  // Whether an input can be above zero: linked, or set so.
  bool used(const char* k) const {
    const auto i = node.values.find(k);
    return graph.link(node.id, k) || (i != node.values.end() && !i->second.empty() && i->second[0] > 0);
  }
};

struct MathOp {
  const char* name;
  int inputs;
  Op op;
};
// The operations of the Math node.
const std::vector<MathOp>& mathOps() {
  static const std::vector<MathOp> ops = {
      {"Add", 2, Op::m_add}, {"Subtract", 2, Op::m_sub}, {"Multiply", 2, Op::m_mul}, {"Divide", 2, Op::m_div},
      {"Multiply Add", 3, Op::m_madd}, {"Power", 2, Op::m_pow}, {"Logarithm", 2, Op::m_log}, {"Square Root", 1, Op::m_sqrt},
      {"Inverse Square Root", 1, Op::m_invsqrt}, {"Absolute", 1, Op::m_abs}, {"Exponent", 1, Op::m_exp},
      {"Minimum", 2, Op::m_min}, {"Maximum", 2, Op::m_max}, {"Less Than", 2, Op::m_lt}, {"Greater Than", 2, Op::m_gt},
      {"Sign", 1, Op::m_sign}, {"Compare", 3, Op::m_compare}, {"Smooth Minimum", 3, Op::m_smin},
      {"Smooth Maximum", 3, Op::m_smax}, {"Round", 1, Op::m_round}, {"Floor", 1, Op::m_floor}, {"Ceil", 1, Op::m_ceil},
      {"Truncate", 1, Op::m_trunc}, {"Fraction", 1, Op::m_fract}, {"Modulo", 2, Op::m_mod}, {"Wrap", 3, Op::m_wrap},
      {"Snap", 2, Op::m_snap}, {"Ping-Pong", 2, Op::m_pingpong}, {"Sine", 1, Op::m_sin}, {"Cosine", 1, Op::m_cos},
      {"Tangent", 1, Op::m_tan}, {"Arcsine", 1, Op::m_asin}, {"Arccosine", 1, Op::m_acos}, {"Arctangent", 1, Op::m_atan},
      {"Arctan2", 2, Op::m_atan2}, {"Hyperbolic Tangent", 1, Op::m_tanh}, {"To Radians", 1, Op::m_radians},
      {"To Degrees", 1, Op::m_degrees}};
  return ops;
}
std::vector<std::string> mathNames(int atLeast) {
  std::vector<std::string> r;
  for (const auto& m : mathOps())
    if (m.inputs >= atLeast) r.push_back(m.name);
  return r;
}

Input f(const char* k, const char* l, float v, float lo = -kFree, float hi = kFree) { return {k, l, 'F', {v}, lo, hi}; }
Input c(const char* k, const char* l, float r, float g, float b) { return {k, l, 'C', {r, g, b}, 0}; }
Input v(const char* k, const char* l, float x = 0) { return {k, l, 'V', {x, x, x}}; }
Input when(Input i, const char* option, std::vector<std::string> values) {
  i.whenOption = option;
  i.whenValues = std::move(values);
  return i;
}
Input coordinates() {
  Input i{"vector", "Vector", 'V', {0, 0, 0}};
  i.linkOnly = true;
  return i;
}
Input shader(const char* k, const char* l) {
  Input i{k, l, 'S', {}};
  i.linkOnly = true;
  return i;
}

using Out = std::map<std::string, Operand>;

// Every node: its name, inputs, options and outputs, and how it becomes operations.
const std::vector<Def>& catalog() {
  static const std::vector<Def> all = [] {
    std::vector<Def> d;
    // ---- input
    d.push_back({"grid", "Volume Grid", "Input", 190, {}, {{"value", "Value", 'F'}, {"color", "Color", 'C'}}, {{"grid", "Grid", {"density"}}}, false,
                 "Reads a grid stored in the VDB file, such as density or temperature.", [](Emit& e) -> Out {
                   const std::string g = e.option("grid");
                   return {{"value", e.c.grid(g, false)}, {"color", e.c.grid(g, true)}};
                 }});
    d.push_back({"coords", "Coordinates", "Input", 150, {}, {{"generated", "Generated", 'V'}, {"object", "Object", 'V'}, {"world", "World", 'V'}}, {}, false,
                 "Position inside the volume. Generated runs from 0 to 1 across its bounds.", [](Emit& e) -> Out {
                   return {{"generated", e.c.call(Op::ctxNorm, {})}, {"object", e.c.call(Op::ctxLocal, {})}, {"world", e.c.call(Op::ctxWorld, {})}};
                 }});
    d.push_back({"value", "Value", "Input", 140, {f("v", "Value", 1)}, {{"value", "Value", 'F'}}, {}, false, "", [](Emit& e) -> Out { return {{"value", e["v"]}}; }});
    d.push_back({"rgb", "Color", "Input", 140, {c("c", "Color", 0.8f, 0.8f, 0.8f)}, {{"color", "Color", 'C'}}, {}, false, "", [](Emit& e) -> Out { return {{"color", e["c"]}}; }});
    d.push_back({"time", "Time", "Input", 130, {}, {{"frame", "Frame", 'F'}, {"seconds", "Seconds", 'F'}}, {}, false, "The current frame, for animating any value.",
                 [](Emit& e) -> Out { return {{"frame", e.c.call(Op::frame, {})}, {"seconds", e.c.call(Op::time, {})}}; }});

    // ---- shader
    d.push_back({"principled", "Principled Volume", "Shader", 230,
                 {c("color", "Color", 0.8f, 0.8f, 0.8f), f("density", "Density", 1, 0), f("anisotropy", "Anisotropy", 0, -0.95f, 0.95f),
                  c("absorption", "Absorption Color", 0, 0, 0), f("strength", "Emission Strength", 0, 0), c("emission", "Emission Color", 1, 1, 1),
                  f("blackbody", "Blackbody Intensity", 0, 0), c("tint", "Blackbody Tint", 1, 1, 1), f("temperature", "Temperature", 1000, 0)},
                 {{"shader", "Volume", 'S'}}, {{"glow", "Emission", {"Follows density", "Independent"}}}, false, "Scattering, absorption and emission in one node.",
                 [](Emit& e) -> Out {
                   GraphCompiler& g = e.c;
                   std::vector<Operand> parts;
                   if (e.used("strength")) parts.push_back(g.call(Op::c_scale, {e["emission"], g.call(Op::m_max, {e["strength"], g.number(0)})}));
                   if (e.used("blackbody")) {
                     // Stefan-Boltzmann brightness, on the scale Blender uses.
                     const Operand t = g.call(Op::m_max, {e["temperature"], g.number(0)});
                     const Operand power = g.call(Op::m_mul, {g.number(1.8049e-14f), g.call(Op::m_mul, {g.call(Op::m_pow, {t, g.number(4)}), e["blackbody"]})});
                     parts.push_back(g.call(Op::c_scale, {g.call(Op::c_mul, {e["tint"], g.call(Op::n_blackbody, {g.blackbody(), t})}), power}));
                   }
                   Operand sum = parts.empty() ? g.color(v3(0)) : parts[0];
                   if (parts.size() > 1) sum = g.call(Op::c_add, {sum, parts[1]});
                   if (!parts.empty()) {
                     if (e.index("glow") == 0) sum = g.call(Op::c_scale, {sum, g.call(Op::m_max, {e["density"], g.number(0)})});
                     g.emission = true;
                   }
                   return {{"shader", g.call(Op::s_principled, {e["color"], e["density"], e["anisotropy"], e["absorption"], sum})}};
                 }});
    d.push_back({"scatter", "Volume Scatter", "Shader", 170, {c("color", "Color", 0.8f, 0.8f, 0.8f), f("density", "Density", 1, 0), f("anisotropy", "Anisotropy", 0, -0.95f, 0.95f)},
                 {{"shader", "Volume", 'S'}}, {}, false, "", [](Emit& e) -> Out { return {{"shader", e.c.call(Op::s_scatter, {e["color"], e["density"], e["anisotropy"]})}}; }});
    d.push_back({"absorb", "Volume Absorption", "Shader", 170, {c("color", "Color", 0.8f, 0.8f, 0.8f), f("density", "Density", 1, 0)}, {{"shader", "Volume", 'S'}}, {}, false, "",
                 [](Emit& e) -> Out { return {{"shader", e.c.call(Op::s_absorb, {e["color"], e["density"]})}}; }});
    d.push_back({"emission", "Emission", "Shader", 170, {c("color", "Color", 1, 1, 1), f("strength", "Strength", 1, 0)}, {{"shader", "Emission", 'S'}}, {}, false,
                 "Only gives off light. Connect a grid to Strength to shape it.", [](Emit& e) -> Out {
                   e.c.emission = true;
                   return {{"shader", e.c.call(Op::s_emit, {e["color"], e["strength"]})}};
                 }});
    d.push_back({"mixshader", "Mix Shader", "Shader", 150, {f("fac", "Factor", 0.5f, 0, 1), shader("a", "Shader"), shader("b", "Shader")}, {{"shader", "Shader", 'S'}}, {}, false, "",
                 [](Emit& e) -> Out { return {{"shader", e.c.call(Op::s_mix, {e["a"], e["b"], e["fac"]})}}; }});
    d.push_back({"addshader", "Add Shader", "Shader", 150, {shader("a", "Shader"), shader("b", "Shader")}, {{"shader", "Shader", 'S'}}, {}, false, "",
                 [](Emit& e) -> Out { return {{"shader", e.c.call(Op::s_add, {e["a"], e["b"]})}}; }});

    // ---- converter
    d.push_back({"math", "Math", "Converter", 170, {f("a", "Value", 0.5f), when(f("b", "Value", 0.5f), "op", mathNames(2)), when(f("c", "Value", 0.5f), "op", mathNames(3))},
                 {{"value", "Value", 'F'}}, {{"op", "Operation", mathNames(1)}, {"clamp", "Clamp", {"Off", "On"}}}, false, "", [](Emit& e) -> Out {
                   const MathOp* m = &mathOps()[0];
                   for (const auto& o : mathOps())
                     if (o.name == e.option("op")) m = &o;
                   std::vector<Operand> a{e["a"], e["b"], e["c"]};
                   a.resize(size_t(m->inputs));
                   const Operand r = e.c.call(m->op, a);
                   return {{"value", e.option("clamp") == "On" ? e.c.call(Op::m_sat, {r}) : r}};
                 }});
    d.push_back({"ramp", "Color Ramp", "Converter", 250, {f("fac", "Factor", 0.5f, 0, 1)}, {{"color", "Color", 'C'}, {"alpha", "Alpha", 'F'}}, {}, true, "", [](Emit& e) -> Out {
                   const Operand l = e.c.ramp(e.node.id);
                   return {{"color", e.c.call(Op::n_ramp, {l, e["fac"]})}, {"alpha", e.c.call(Op::n_rampA, {l, e["fac"]})}};
                 }});
    d.push_back({"maprange", "Map Range", "Converter", 190,
                 {f("value", "Value", 1), f("a", "From Min", 0), f("b", "From Max", 1), f("c", "To Min", 0), f("d", "To Max", 1), when(f("steps", "Steps", 4), "mode", {"Stepped"})},
                 {{"value", "Result", 'F'}}, {{"mode", "Type", {"Linear", "Stepped", "Smooth", "Smoother"}}, {"clamp", "Clamp", {"On", "Off"}}}, false, "", [](Emit& e) -> Out {
                   return {{"value", e.c.call(Op::n_maprange, {e["value"], e["a"], e["b"], e["c"], e["d"], e.c.whole(e.index("mode")), e["steps"], e.c.whole(e.index("clamp") == 0)})}};
                 }});
    d.push_back({"clamp", "Clamp", "Converter", 150, {f("value", "Value", 1), f("min", "Min", 0), f("max", "Max", 1)}, {{"value", "Result", 'F'}}, {}, false, "",
                 [](Emit& e) -> Out { return {{"value", e.c.call(Op::m_clamp, {e["value"], e["min"], e["max"]})}}; }});
    d.push_back({"blackbody", "Blackbody", "Converter", 170, {f("t", "Temperature", 1500, 0)}, {{"color", "Color", 'C'}}, {}, false, "Color of a glowing object at this temperature in kelvin.",
                 [](Emit& e) -> Out { return {{"color", e.c.call(Op::n_blackbody, {e.c.blackbody(), e["t"]})}}; }});
    d.push_back({"sepxyz", "Separate", "Converter", 140, {v("vector", "Vector")}, {{"x", "X / Red", 'F'}, {"y", "Y / Green", 'F'}, {"z", "Z / Blue", 'F'}}, {}, false, "", [](Emit& e) -> Out {
                   return {{"x", e.c.call(Op::compX, {e["vector"]})}, {"y", e.c.call(Op::compY, {e["vector"]})}, {"z", e.c.call(Op::compZ, {e["vector"]})}};
                 }});
    d.push_back({"comxyz", "Combine", "Converter", 140, {f("x", "X / Red", 0), f("y", "Y / Green", 0), f("z", "Z / Blue", 0)}, {{"vector", "Vector", 'V'}, {"color", "Color", 'C'}}, {}, false, "",
                 [](Emit& e) -> Out {
                   const Operand r = e.c.call(Op::combine, {e["x"], e["y"], e["z"]});
                   return {{"vector", r}, {"color", r}};
                 }});

    // ---- color
    d.push_back({"mix", "Mix Color", "Color", 170, {f("fac", "Factor", 0.5f, 0, 1), c("a", "A", 0.5f, 0.5f, 0.5f), c("b", "B", 0.5f, 0.5f, 0.5f)}, {{"color", "Result", 'C'}},
                 {{"mode", "Blend", {"Mix", "Add", "Multiply", "Subtract", "Screen", "Overlay", "Darken", "Lighten", "Difference", "Divide"}}}, false, "",
                 [](Emit& e) -> Out { return {{"color", e.c.call(Op::n_mix, {e["a"], e["b"], e["fac"], e.c.whole(e.index("mode"))})}}; }});
    d.push_back({"hsv", "Hue / Saturation", "Color", 170, {c("color", "Color", 0.8f, 0.8f, 0.8f), f("h", "Hue", 0.5f, 0, 1), f("s", "Saturation", 1, 0, 2), f("v", "Value", 1, 0, 2), f("fac", "Factor", 1, 0, 1)},
                 {{"color", "Color", 'C'}}, {}, false, "", [](Emit& e) -> Out { return {{"color", e.c.call(Op::n_hsv, {e["color"], e["h"], e["s"], e["v"], e["fac"]})}}; }});
    d.push_back({"brightcontrast", "Brightness / Contrast", "Color", 170, {c("color", "Color", 0.8f, 0.8f, 0.8f), f("b", "Brightness", 0), f("k", "Contrast", 0)}, {{"color", "Color", 'C'}}, {}, false, "",
                 [](Emit& e) -> Out { return {{"color", e.c.call(Op::n_brightcontrast, {e["color"], e["b"], e["k"]})}}; }});
    d.push_back({"gamma", "Gamma", "Color", 150, {c("color", "Color", 0.8f, 0.8f, 0.8f), f("g", "Gamma", 1, 0.001f, 10)}, {{"color", "Color", 'C'}}, {}, false, "",
                 [](Emit& e) -> Out { return {{"color", e.c.call(Op::n_gamma, {e["color"], e["g"]})}}; }});
    d.push_back({"invert", "Invert", "Color", 150, {f("fac", "Factor", 1, 0, 1), c("color", "Color", 0, 0, 0)}, {{"color", "Color", 'C'}}, {}, false, "",
                 [](Emit& e) -> Out { return {{"color", e.c.call(Op::n_invert, {e["color"], e["fac"]})}}; }});
    d.push_back({"bw", "RGB to Value", "Color", 140, {c("color", "Color", 0.5f, 0.5f, 0.5f)}, {{"value", "Value", 'F'}}, {}, false, "",
                 [](Emit& e) -> Out { return {{"value", e.c.call(Op::toF, {e["color"]})}}; }});

    // ---- texture
    d.push_back({"noise", "Noise Texture", "Texture", 180,
                 {coordinates(), f("scale", "Scale", 5), f("detail", "Detail", 2, 0, 15), f("rough", "Roughness", 0.5f, 0, 1), f("lac", "Lacunarity", 2), f("dist", "Distortion", 0)},
                 {{"value", "Factor", 'F'}, {"color", "Color", 'C'}}, {}, false, "", [](Emit& e) -> Out {
                   const std::vector<Operand> a{e["vector"], e["scale"], e["detail"], e["rough"], e["lac"], e["dist"]};
                   return {{"value", e.c.call(Op::n_noise, a)}, {"color", e.c.call(Op::n_noiseC, a)}};
                 }});
    d.push_back({"voronoi", "Voronoi Texture", "Texture", 180, {coordinates(), f("scale", "Scale", 5), f("rnd", "Randomness", 1, 0, 1)}, {{"value", "Distance", 'F'}, {"color", "Color", 'C'}},
                 {{"mode", "Feature", {"Nearest", "Second nearest", "Edge distance"}}}, false, "", [](Emit& e) -> Out {
                   return {{"value", e.c.call(Op::n_voronoi, {e["vector"], e["scale"], e["rnd"], e.c.whole(e.index("mode"))})},
                           {"color", e.c.call(Op::n_voronoiC, {e["vector"], e["scale"], e["rnd"]})}};
                 }});
    d.push_back({"wave", "Wave Texture", "Texture", 180, {coordinates(), f("scale", "Scale", 1), f("dist", "Distortion", 0), f("detail", "Detail", 2, 0, 15), f("phase", "Phase", 0)},
                 {{"value", "Factor", 'F'}}, {{"mode", "Shape", {"Bands", "Rings"}}}, false, "", [](Emit& e) -> Out {
                   return {{"value", e.c.call(Op::n_wave, {e["vector"], e["scale"], e["dist"], e["detail"], e["phase"], e.c.whole(e.index("mode"))})}};
                 }});
    d.push_back({"gradient", "Gradient Texture", "Texture", 180, {coordinates()}, {{"value", "Factor", 'F'}},
                 {{"mode", "Shape", {"Linear", "Quadratic", "Easing", "Diagonal", "Spherical", "Quadratic Sphere"}}}, false, "",
                 [](Emit& e) -> Out { return {{"value", e.c.call(Op::n_gradient, {e["vector"], e.c.whole(e.index("mode"))})}}; }});
    d.push_back({"whitenoise", "White Noise", "Texture", 150, {coordinates()}, {{"value", "Value", 'F'}}, {}, false, "",
                 [](Emit& e) -> Out { return {{"value", e.c.call(Op::n_whitenoise, {e["vector"]})}}; }});

    // ---- vector
    d.push_back({"mapping", "Mapping", "Vector", 210, {coordinates(), v("loc", "Location"), v("rot", "Rotation"), v("scale", "Scale", 1)}, {{"vector", "Vector", 'V'}}, {}, false, "",
                 [](Emit& e) -> Out {
                   return {{"vector", e.c.call(Op::n_mapping, {e["vector"], e["loc"], e.c.call(Op::c_mul, {e["rot"], e.c.color(v3(0.017453292f))}), e["scale"]})}};
                 }});
    const std::vector<std::string> two{"Add", "Subtract", "Multiply", "Distance", "Dot Product", "Cross Product", "Minimum", "Maximum"};
    d.push_back({"vectormath", "Vector Math", "Vector", 200, {v("a", "Vector"), when(v("b", "Vector"), "op", two), when(f("s", "Scale", 1), "op", {"Scale"})},
                 {{"vector", "Vector", 'V'}, {"value", "Value", 'F'}},
                 {{"op", "Operation", {"Add", "Subtract", "Multiply", "Scale", "Length", "Distance", "Dot Product", "Cross Product", "Normalize", "Absolute", "Minimum", "Maximum"}}}, false, "",
                 [](Emit& e) -> Out {
                   GraphCompiler& g = e.c;
                   const Operand a = e["a"], b = e["b"];
                   Operand r;
                   switch (e.index("op")) {
                     case 0: r = g.call(Op::c_add, {a, b}); break;
                     case 1: r = g.call(Op::c_sub, {a, b}); break;
                     case 2: r = g.call(Op::c_mul, {a, b}); break;
                     case 3: r = g.call(Op::c_scale, {a, e["s"]}); break;
                     case 4: r = g.call(Op::v_length, {a}); break;
                     case 5: r = g.call(Op::v_length, {g.call(Op::c_sub, {a, b})}); break;
                     case 6: r = g.call(Op::v_dot, {a, b}); break;
                     case 7: r = g.call(Op::v_cross, {a, b}); break;
                     case 8: r = g.call(Op::v_normalize, {a}); break;
                     case 9: r = g.call(Op::v_abs, {a}); break;
                     case 10: r = g.call(Op::v_min, {a, b}); break;
                     default: r = g.call(Op::v_max, {a, b}); break;
                   }
                   return {{"vector", g.convert(r, 'C')}, {"value", g.convert(r, 'F')}};
                 }});
    d.push_back({"output", "Volume Output", "Output", 140, {shader("volume", "Volume")}, {}, {}, false, "", [](Emit& e) -> Out { return {{"out", e["volume"]}}; }});
    return d;
  }();
  return all;
}

const Def* find(const std::string& type) {
  static const std::map<std::string, const Def*> byType = [] {
    std::map<std::string, const Def*> m;
    for (const Def& d : catalog()) m[d.type] = &d;
    return m;
  }();
  const auto i = byType.find(type);
  return i == byType.end() ? nullptr : i->second;
}

struct OpInfo {
  const char* name;
  char result;
  std::string args;
};
// Name, result and arguments of an operation, from the list in ops.h.
const OpInfo& info(Op op) {
#define T(x) #x[0]
#define O1(n, R, A) {#n, T(R), {T(A)}},
#define O2(n, R, A, B) {#n, T(R), {T(A), T(B)}},
#define O3(n, R, A, B, C) {#n, T(R), {T(A), T(B), T(C)}},
#define O4(n, R, A, B, C, D) {#n, T(R), {T(A), T(B), T(C), T(D)}},
#define O5(n, R, A, B, C, D, E) {#n, T(R), {T(A), T(B), T(C), T(D), T(E)}},
#define O6(n, R, A, B, C, D, E, F) {#n, T(R), {T(A), T(B), T(C), T(D), T(E), T(F)}},
#define O8(n, R, A, B, C, D, E, F, G, H) {#n, T(R), {T(A), T(B), T(C), T(D), T(E), T(F), T(G), T(H)}},
  static const std::vector<OpInfo> all = {{"sample", 'F', "I"}, {"none", 'S', ""}, {"ctxNorm", 'C', ""}, {"ctxLocal", 'C', ""}, {"ctxWorld", 'C', ""},
                                          {"frame", 'F', ""}, {"time", 'F', ""}, QV_OPS(O1, O2, O3, O4, O5, O6, O8)};
#undef T
#undef O1
#undef O2
#undef O3
#undef O4
#undef O5
#undef O6
#undef O8
  return all[size_t(op)];
}
char base(char t) { return t == 'V' ? 'C' : t; }
constexpr int kTable = 1024, kTableStride = 1024 * 21;  // the table, then 10 levels of running min and max

// A color ramp as a table the shader can look up.
void addTable(std::vector<float4>& out, const std::function<float4(float)>& fn) {
  std::vector<float4> t(kTable);
  for (int i = 0; i < kTable; i++) t[size_t(i)] = fn(float(i) / float(kTable - 1));
  out.insert(out.end(), t.begin(), t.end());
  std::vector<float4> mn = t, mx = t;
  for (int k = 1; k <= 10; k++) {
    const int half = 1 << (k - 1);
    for (int i = 0; i < kTable; i++) {
      const size_t j = size_t(std::min(i + half, kTable - 1));
      mn[size_t(i)] = msl::min(mn[size_t(i)], mn[j]);
      mx[size_t(i)] = msl::max(mx[size_t(i)], mx[j]);
    }
    out.insert(out.end(), mn.begin(), mn.end());
    out.insert(out.end(), mx.begin(), mx.end());
  }
}
}  // namespace

// ------------------------------------------------------------------ compiler

Operand GraphCompiler::call(Op op, std::vector<Operand> args) {
  const OpInfo& o = info(op);
  // The same calculation twice gives the same result, so do it once.
  for (const Step& s : steps_) {
    bool same = s.op == op && s.args.size() == args.size();
    for (size_t i = 0; same && i < args.size(); i++) same = s.args[i].kind == args[i].kind && s.args[i].index == args[i].index;
    if (same) return {Operand::Register, s.out, s.type};
  }
  for (size_t i = 0; i < args.size(); i++)
    if (o.args[i] == 'F' || o.args[i] == 'C') args[i] = convert(args[i], o.args[i]);
  steps_.push_back({op, registers_, o.result, std::move(args)});
  return {Operand::Register, registers_++, o.result};
}
Operand GraphCompiler::convert(Operand a, char type) {
  if (a.type == type || type == 'I' || type == 'L') return a;
  if (a.kind == Operand::Param) return type == 'F' ? call(Op::toF, {a}) : call(Op::toC, {a});
  if (a.type == 'S' || type == 'S') return type == 'S' ? call(Op::none, {}) : type == 'F' ? number(0) : color(v3(0));
  return call(type == 'F' ? Op::toF : Op::toC, {a});
}
Operand GraphCompiler::constant(V3 v, char type) {
  for (const auto& [i, c] : constants_)
    if (msl::all(c == v)) return {Operand::Param, i, type};
  constants_.push_back({paramCount_, v});
  return {Operand::Param, paramCount_++, type};
}
Operand GraphCompiler::param(int node, const std::string& key, char type) {
  const std::string k = std::to_string(node) + "." + key;
  const auto [i, fresh] = paramIndex_.try_emplace(k, paramCount_);
  if (fresh) paramCount_++;
  return {Operand::Param, i->second, type};
}
int GraphCompiler::slot(const std::string& name, int channel) {
  const GridSlot s{name, channel};
  for (size_t i = 0; i < slots.size(); i++)
    if (slots[i] == s) return int(i);
  slots.push_back(s);
  return int(slots.size()) - 1;
}
Operand GraphCompiler::grid(const std::string& name, bool asColor) {
  if (!known_.count(name)) return asColor ? color(v3(0)) : number(0);
  auto read = [&](int ch) { return call(Op::sample, {whole(slot(name, ch))}); };
  if (vectors_.count(name)) {
    const Operand r = call(Op::combine, {read(0), read(1), read(2)});
    return convert(r, asColor ? 'C' : 'F');
  }
  return convert(read(0), asColor ? 'C' : 'F');
}
Operand GraphCompiler::ramp(int node) {
  auto i = std::find(ramps_.begin(), ramps_.end(), node);
  if (i == ramps_.end()) i = ramps_.insert(ramps_.end(), node);
  return {Operand::Table, int(i - ramps_.begin()), 'L'};
}
Operand GraphCompiler::blackbody() {
  usesBlackbody_ = true;
  return {Operand::Table, -1, 'L'};  // stored after the ramps
}

// Follows the links back from the output and writes down each node once, inputs first.
GraphCompiler::GraphCompiler(const NodeGraph& g, const std::set<std::string>& known, const std::set<std::string>& vectors) : known_(known), vectors_(vectors) {
  const Node* out = nullptr;
  for (const Node& n : g.nodes)
    if (n.type == "output" && !out) out = &n;
  result_ = {Operand::Register, 0, 'S'};
  if (!out) {
    result_ = call(Op::none, {});
    return;
  }
  // Nodes in the order they are needed. Loops can't be made in the editor; a
  // damaged file that has one is cut where it closes.
  std::vector<int> order;
  std::set<int> done, visiting;
  std::function<void(int)> visit = [&](int id) {
    if (done.count(id) || visiting.count(id)) return;
    visiting.insert(id);
    for (const Link& l : g.links)
      if (l.to == id) visit(l.from);
    visiting.erase(id);
    done.insert(id);
    order.push_back(id);
  };
  visit(out->id);

  std::map<std::string, Operand> results;  // "node.output"
  for (int id : order) {
    const Node* n = g.node(id);
    const Def* d = n ? find(n->type) : nullptr;
    if (!d) continue;
    Emit e{g, *n, *d, {}, *this};
    for (const Input& i : d->inputs) {
      const Link* l = g.link(id, i.key);
      const auto from = l ? results.find(std::to_string(l->from) + "." + l->output) : results.end();
      const char t = base(i.type);
      if (from != results.end()) e.in[i.key] = convert(from->second, t);
      else if (t == 'S') e.in[i.key] = call(Op::none, {});
      else if (i.linkOnly) e.in[i.key] = call(Op::ctxNorm, {});
      else e.in[i.key] = param(id, i.key, t);
    }
    if (n->muted && n->type != "output") {
      // Muted nodes pass their first matching input through.
      for (const Output& o : d->outputs) {
        const Input* src = nullptr;
        for (const Input& i : d->inputs)
          if (base(i.type) == base(o.type) && (!src || (!g.link(id, src->key) && g.link(id, i.key)))) src = &i;
        results[std::to_string(id) + "." + o.key] =
            src ? e.in[src->key] : o.type == 'S' ? call(Op::none, {}) : o.type == 'F' ? number(0) : color(v3(0));
      }
      continue;
    }
    for (auto& [k, r] : d->emit(e)) {
      if (n->type == "output") result_ = r;
      else results[std::to_string(id) + "." + k] = r;
    }
  }

  // Drop steps nothing uses, such as the second output of a noise texture.
  std::vector<char> need(size_t(registers_), 0);
  need[size_t(result_.index)] = 1;
  for (size_t i = steps_.size(); i-- > 0;) {
    if (!need[size_t(steps_[i].out)]) continue;
    for (const Operand& a : steps_[i].args)
      if (a.kind == Operand::Register) need[size_t(a.index)] = 1;
  }
  std::erase_if(steps_, [&](const Step& s) { return !need[size_t(s.out)]; });
  std::vector<int> rename(size_t(registers_), 0);
  registers_ = 0;
  std::vector<GridSlot> usedSlots;
  for (Step& s : steps_) {
    for (Operand& a : s.args)
      if (a.kind == Operand::Register) a.index = rename[size_t(a.index)];
    rename[size_t(s.out)] = registers_;
    s.out = registers_++;
    if (s.op == Op::sample) {
      const GridSlot q = slots[size_t(s.args[0].index)];
      auto at = std::find(usedSlots.begin(), usedSlots.end(), q);
      if (at == usedSlots.end()) at = usedSlots.insert(usedSlots.end(), q);
      s.args[0].index = int(at - usedSlots.begin());
    }
  }
  slots = usedSlots;
  result_.index = rename[size_t(result_.index)];
  if (slots.size() > 8)
    error = "This material reads " + std::to_string(slots.size()) + " grid channels. The limit is 8 (a color grid counts as 3).";
  else if (registers_ > int(kMaxRegisters))
    error = "This material has too many nodes.";
}

// The material as shader source.
std::string GraphCompiler::metal(int index) const {
  auto version = [&](bool bounds) {
    const char* names[] = {bounds ? "IF" : "float", bounds ? "IC" : "float3", bounds ? "IMed" : "Med"};
    auto type = [&](char t) { return std::string(names[t == 'F' ? 0 : t == 'C' ? 1 : 2]); };
    std::string s = "inline " + type('S') + (bounds ? " bound_" : " graph_") + std::to_string(index) + "(constant GPUVolume& V, thread const " +
                    (bounds ? "BCtx" : "Ctx") + "& c) {\n";
    for (const Step& q : steps_) {
      s += "  " + type(q.type) + " r" + std::to_string(q.out) + " = ";
      const OpInfo& o = info(q.op);
      if (q.op == Op::sample) s += "volSample(V, " + std::to_string(q.args[0].index) + "u, c)";
      else if (q.op == Op::none) s += "medNone(" + type('S') + "())";
      else if (q.op == Op::ctxNorm || q.op == Op::ctxLocal || q.op == Op::ctxWorld) s += std::string(o.name) + "(V, c)";
      else if (q.op == Op::frame) s += type('F') + "(c.frame)";
      else if (q.op == Op::time) s += type('F') + "(c.time)";
      else {
        s += std::string(o.name) + "(";
        for (size_t i = 0; i < q.args.size(); i++) {
          const Operand& a = q.args[i];
          const std::string n = std::to_string(a.index);
          if (i) s += ", ";
          if (a.kind == Operand::Register) s += "r" + n;
          else if (a.kind == Operand::Number) s += n;
          else if (a.kind == Operand::Table) s += "V.luts + " + std::to_string(a.index < 0 ? int(ramps_.size()) : a.index) + " * kLutStride";
          else s += type(o.args[i]) + "(V.params[" + n + "]" + (o.args[i] == 'F' ? ".x)" : ".xyz)");
        }
        s += ")";
      }
      s += ";\n";
    }
    return s + "  return r" + std::to_string(result_.index) + ";\n}\n";
  };
  return version(false) + version(true);
}

// The material as numbers, for the general shader.
std::vector<uint32_t> GraphCompiler::program() const {
  std::vector<uint32_t> p(2 + steps_.size() * sizeof(ProgramStep) / 4);
  p[0] = uint32_t(steps_.size());
  p[1] = uint32_t(result_.index);
  ProgramStep* s = reinterpret_cast<ProgramStep*>(p.data() + 2);
  for (const Step& q : steps_) {
    s->op = uint16_t(q.op);
    s->out = uint16_t(q.out);
    for (size_t i = 0; i < 8; i++) {
      s->arg[i] = 0;
      if (i >= q.args.size()) continue;
      const Operand& a = q.args[i];
      s->arg[i] = a.kind == Operand::Param ? uint32_t(a.index) | kParamBit : a.kind == Operand::Table && a.index < 0 ? uint32_t(ramps_.size()) : uint32_t(a.index);
    }
    s++;
  }
  return p;
}

// The values of all sliders. Changing them needs no new shader.
std::vector<float4> GraphCompiler::params(const NodeGraph& g) const {
  std::vector<float4> out(size_t(std::max(paramCount_, 1)), vec<float4>(0));
  for (const auto& [i, c] : constants_) out[size_t(i)] = vec<float4>(c, 0);
  for (const Node& n : g.nodes) {
    const Def* d = find(n.type);
    if (!d) continue;
    for (const Input& in : d->inputs) {
      const auto i = paramIndex_.find(std::to_string(n.id) + "." + in.key);
      if (i == paramIndex_.end()) continue;
      const auto have = n.values.find(in.key);
      const std::vector<float>& v = have == n.values.end() ? in.value : have->second;
      for (size_t k = 0; k < std::min<size_t>(4, v.size()); k++) out[size_t(i->second)][int(k)] = std::isfinite(v[k]) ? v[k] : 0;
    }
  }
  return out;
}

// All ramps, one after another.
std::vector<float4> GraphCompiler::tables(const NodeGraph& g) const {
  std::vector<float4> out;
  out.reserve((ramps_.size() + 1) * kTableStride);
  for (int id : ramps_) {
    const Node* n = g.node(id);
    Ramp r = n && n->hasRamp ? n->ramp : makeNode("ramp", 0, 0, 0).ramp;
    addTable(out, [&](float t) { return r.sample(t); });
  }
  if (usesBlackbody_) {
    static const std::vector<float4> bb = [] {
      std::vector<float4> t;
      addTable(t, [](float x) { return vec<float4>(blackbodyColor(x * 20000), 1.f); });
      return t;
    }();
    out.insert(out.end(), bb.begin(), bb.end());
  }
  if (out.empty()) out.push_back(vec<float4>(0));
  return out;
}

// What decides whether a new shader is needed: nodes and links, not values.
std::string GraphCompiler::structure(const NodeGraph& g) {
  std::string s;
  for (const Node& n : g.nodes) {
    s += std::to_string(n.id) + ":" + n.type + (n.muted ? ":m:" : ":");
    for (const auto& [k, v] : n.options) s += k + "=" + v + ",";
    if (n.type == "principled")
      for (const char* k : {"strength", "blackbody"}) {
        const auto i = n.values.find(k);
        s += i != n.values.end() && !i->second.empty() && i->second[0] > 0 ? "1" : "0";
      }
    s += ";";
  }
  for (const Link& l : g.links) s += std::to_string(l.from) + "." + l.output + ">" + std::to_string(l.to) + "." + l.input + ";";
  return s;
}

// ------------------------------------------------------------------ catalogue

Node makeNode(const std::string& type, int id, double x, double y) {
  Node n;
  n.id = id, n.type = type, n.x = x, n.y = y;
  if (const Def* d = find(type)) {
    for (const Input& i : d->inputs) n.values[i.key] = i.value;
    for (const Option& o : d->options) n.options[o.key] = o.choices[0];
    if (d->ramp) {
      n.hasRamp = true;
      n.ramp.stops = {{0, vec<float4>(0.f, 0.f, 0.f, 1.f)}, {1, vec<float4>(1.f)}};
    }
  }
  return n;
}

// The same list for the page's node editor.
Json nodeCatalogJson() {
  Json list = Json::array();
  auto strings = [](const std::vector<std::string>& v) {
    Json a = Json::array();
    for (const auto& s : v) a.push(s);
    return a;
  };
  auto kind = [](char t) { return t == 'F' ? "number" : t == 'C' ? "color" : t == 'V' ? "vector" : "shader"; };
  for (const Def& d : catalog()) {
    Json j = Json::object(), in = Json::array(), out = Json::array(), opt = Json::array();
    j.set("type", d.type).set("title", d.title).set("category", d.category).set("width", d.width).set("ramp", d.ramp).set("help", d.help);
    for (const Input& i : d.inputs) {
      Json o = Json::object(), v = Json::array();
      for (float x : i.value) v.push(std::round(double(x) * 1e6) / 1e6);
      o.set("key", i.key).set("label", i.label).set("type", kind(i.type)).set("value", v).set("linkOnly", i.linkOnly);
      if (i.lo > -kFree) o.set("min", std::round(double(i.lo) * 1e6) / 1e6);
      if (i.hi < kFree) o.set("max", std::round(double(i.hi) * 1e6) / 1e6);
      if (!i.whenOption.empty()) o.set("when", Json::object().set("option", i.whenOption).set("values", strings(i.whenValues)));
      in.push(o);
    }
    for (const Output& o : d.outputs) out.push(Json::object().set("key", o.key).set("label", o.label).set("type", kind(o.type)));
    for (const Option& o : d.options) opt.push(Json::object().set("key", o.key).set("label", o.label).set("choices", strings(o.choices)));
    list.push(j.set("inputs", in).set("outputs", out).set("options", opt));
  }
  return list;
}

// The material a new volume starts with.
NodeGraph standardMaterial(const std::vector<std::string>& grids) {
  auto pick = [&](std::initializer_list<const char*> names) -> std::string {
    for (const auto& g : grids) {
      std::string l = g;
      for (char& ch : l) ch = char(std::tolower(static_cast<unsigned char>(ch)));
      for (const char* n : names)
        if (l == n) return g;
    }
    return {};
  };
  const std::string density = pick({"density", "smoke", "fog", "soot"}), heat = pick({"temperature", "temp", "heat"}),
                    flame = pick({"flame", "flames", "fire", "burn", "fuel"}), color = pick({"cd", "color", "colour", "diffuse", "albedo"});
  std::string main = density;
  for (const auto& g : grids)
    if (main.empty() && g != heat && g != flame && g != color) main = g;
  if (main.empty()) main = grids.empty() ? "density" : grids[0];
  NodeGraph g;
  auto add = [&](const char* type, double x, double y) -> Node& {
    g.nodes.push_back(makeNode(type, int(g.nodes.size()) + 1, x, y));
    return g.nodes.back();
  };
  add("output", 860, 120);
  add("principled", 560, 80);
  add("grid", 20, 100).options["grid"] = main;
  Node& k = add("math", 290, 100);
  k.options["op"] = "Multiply";
  k.values["b"] = {1};
  g.links = {{3, 4, "value", "a"}, {4, 2, "value", "density"}, {2, 1, "shader", "volume"}};
  if (!color.empty()) {
    Node& n = add("grid", 20, 300);
    n.options["grid"] = color;
    g.links.push_back({n.id, 2, "color", "color"});
  }
  if (const std::string f = flame.empty() ? heat : flame; !f.empty()) {
    const int from = add("grid", 20, 440).id;
    g.nodes.back().options["grid"] = f;
    Node& r = add("ramp", 250, 380);
    r.ramp.stops = {{0, vec<float4>(0.f, 0.f, 0.f, 1.f)}, {0.35f, vec<float4>(0.8f, 0.08f, 0.01f, 1.f)}, {0.7f, vec<float4>(1.f, 0.45f, 0.06f, 1.f)}, {1, vec<float4>(1.f, 0.9f, 0.6f, 1.f)}};
    g.links.push_back({from, r.id, "value", "fac"});
    g.links.push_back({r.id, 2, "color", "emission"});
    g.nodes[1].values["strength"] = {flame.empty() ? 0.f : 5.f};
  }
  return g;
}

// The color of something this hot.
V3 blackbodyColor(float T) {
  const V3 red = v3(1 / 0.2126f, 0, 0);
  if (T < 400) return red * std::max(0.f, (T - 200) / 200);
  auto g = [](double x, double a, double m, double s1, double s2) {
    const double t = (x - m) / (x < m ? s1 : s2);
    return a * std::exp(-0.5 * t * t);
  };
  // Planck's law against a fit of the CIE 1931 color matching functions.
  double X = 0, Y = 0, Z = 0;
  for (double l = 380; l <= 780; l += 5) {
    const double um = l * 1e-3;
    const double p = 1 / (std::pow(um, 5) * (std::exp(std::min(0.014387769 / (l * 1e-9 * double(T)), 700.0)) - 1));
    X += p * (g(l, 1.056, 599.8, 37.9, 31.0) + g(l, 0.362, 442.0, 16.0, 26.7) + g(l, -0.065, 501.1, 20.4, 26.2));
    Y += p * (g(l, 0.821, 568.8, 46.9, 40.5) + g(l, 0.286, 530.9, 16.3, 31.1));
    Z += p * (g(l, 1.217, 437.0, 11.8, 36.0) + g(l, 0.681, 459.0, 26.0, 13.8));
  }
  if (!(Y > 0)) return red;
  X /= Y, Z /= Y;
  const V3 q = msl::max(v3(float(3.2406 * X - 1.5372 - 0.4986 * Z), float(-0.9689 * X + 1.8758 + 0.0415 * Z), float(0.0557 * X - 0.2040 + 1.0570 * Z)), 0.f);
  return q / std::max(msl::dot(q, v3(0.2126f, 0.7152f, 0.0722f)), 1e-6f);
}

}  // namespace qv
