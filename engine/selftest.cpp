// quasivol selftest: checks the renderer against itself on this computer.
#include <cmath>
#include <cstdio>

#include "render/renderer.h"
#include "platform/platform.h"

namespace qv {

namespace {

// Small scenes that use different parts of the renderer.
Scene testScene(const std::string& vdb, int kind) {
  Scene s = Scene::standard();
  VolumeObject v;
  v.id = "v1";
  v.path = vdb;
  v.transform.rotation = v3(10, 20, 30);
  v.graph = standardMaterial({"density"});
  for (Node& n : v.graph.nodes) {
    if (n.type == "math") n.values["b"] = {8};
    if (n.type == "principled" && kind == 1) n.values["strength"] = {3}, n.values["emission"] = {1, 0.4f, 0.1f};
  }
  s.volumes.push_back(v);
  if (kind == 2) {  // two volumes, one of them procedural
    VolumeObject w;
    w.id = "v2";
    w.transform.position = v3(0.8f, 0.4f, 0);
    w.transform.scale = v3(0.6f);
    w.graph = standardMaterial({"density"});
    w.graph.nodes[2] = makeNode("noise", 3, 0, 0);
    w.graph.nodes[3].values["b"] = {2};
    s.volumes.push_back(w);
  }
  s.camera.transform.position = v3(3, -3, 2);
  s.camera.transform.rotation = lookingAlong(v3(-3, 3, -2));
  s.output.view = ViewTransform::standard;
  return s;
}

// Every node with every option, chained into one density, a few at a time.
std::vector<Scene> nodeScenes(const std::string& vdb) {
  std::vector<Scene> all;
  const Json cat = nodeCatalogJson();
  for (const Json& n : cat.items()) {
    const std::string type = n["type"].string(), category = n["category"].string();
    if (type == "output") continue;
    const Json& opts = n["options"];
    const size_t variants = opts.size() ? std::max<size_t>(1, opts[0]["choices"].size()) : 1;
    for (size_t k = 0; k < variants; k++) {
      Scene s = testScene(vdb, 0);
      NodeGraph g;
      g.nodes = {makeNode("output", 1, 0, 0), makeNode("principled", 2, 0, 0), makeNode("grid", 3, 0, 0), makeNode("coords", 4, 0, 0), makeNode(type, 5, 0, 0)};
      g.links = {{2, 1, "shader", "volume"}, {3, 2, "value", "density"}};
      Node& t = g.nodes[4];
      if (opts.size() && type != "grid") t.options[opts[0]["key"].string()] = opts[0]["choices"][k].string();
      if (type == "ramp") t.ramp.stops[1].color = msl::vec<float4>(0.2f, 0.9f, 0.4f, 0.7f);
      bool first = true;
      for (const Json& i : n["inputs"].items()) {
        const std::string it = i["type"].string(), key = i["key"].string();
        if (it == "vector") g.links.push_back({4, 5, "object", key});
        else if (it == "shader") g.links.push_back({2, 5, "shader", key});
        else if (first && it == "number") g.links.push_back({3, 5, "value", key});
        else if (first && it == "color") g.links.push_back({4, 5, "generated", key});
        first = false;
      }
      const Json& out = n["outputs"][0];
      if (out["type"].string() == "shader") g.links[0] = {5, 1, "shader", "volume"};
      else {
        // The result colors the volume, scaled into range.
        g.nodes.push_back(makeNode("maprange", 6, 0, 0));
        g.nodes.back().values["a"] = {-3}, g.nodes.back().values["b"] = {3};
        g.links.push_back({5, 6, out["key"].string(), "value"});
        g.links.push_back({6, 2, "value", "color"});
      }
      s.volumes[0].graph = g;
      s.volumes[0].name = type + " " + (opts.size() ? opts[0]["choices"][k].string() : "");
      all.push_back(s);
    }
  }
  return all;
}

Picture shoot(Renderer& r, const Scene& s, int size, int samples) {
  r.prepare(s, size, size);
  Film f(size, size, r.device());
  r.trace(f, samples, 0.1);
  Resolved q(size, size, r.device());
  r.resolve(f, q);
  Picture p(size, size);
  std::copy(q.color->as<float4>(), q.color->as<float4>() + f.count(), p.px.begin());
  return p;
}
struct Difference {
  double mean, relative, noise;
};
Difference compare(const Picture& a, const Picture& b) {
  double ma = 0, mb = 0, sq = 0;
  for (size_t i = 0; i < a.px.size(); i++)
    for (int k = 0; k < 3; k++) ma += double(a.px[i][k]), mb += double(b.px[i][k]), sq += std::pow(double(a.px[i][k] - b.px[i][k]), 2);
  const double n = double(a.px.size() * 3);
  return {ma / n, std::fabs(ma - mb) / std::max(ma, 1e-9), std::sqrt(sq / n) / std::max(ma / n, 1e-9)};
}
}  // namespace

// Renders each on the GPU and on the processor and compares the pictures.
int selfTest(const std::vector<std::string>& args) {
  if (args.empty() || args[0] == "--help" || args[0] == "-h") return std::fprintf(args.empty() ? stderr : stdout, "usage: quasivol selftest FILE.vdb [quick]\n\nRenders the volume in many ways on the graphics card and on the processor, and\nchecks that both give the same picture.\n"), args.empty() ? 2 : 0;
  const bool quick = args.size() > 1;
  int bad = 0;
  auto check = [&](bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
    std::fflush(stdout);
    bad += !ok;
  };
  char b[256];
  Renderer cpu(openDevice("cpu"));
  std::string why;
  std::unique_ptr<Renderer> gpu;
#ifdef __APPLE__
  if (auto d = openMetalDevice(why)) gpu = std::make_unique<Renderer>(std::move(d));
#endif
  std::printf("%s%s\n", cpu.device().name.c_str(), gpu ? (" and " + gpu->device().name).c_str() : "");
  const int size = 160, spp = quick ? 32 : 128;
  const char* names[] = {"scattering", "emission", "two volumes"};
  for (int biased = 0; biased < 2; biased++)
    for (int kind = 0; kind < 3; kind++) {
      Scene s = testScene(args[0], kind);
      s.render.mode = biased ? TraceMode::biased : TraceMode::unbiased;
      const double t0 = now();
      const Picture a = shoot(cpu, s, size, spp);
      const double t1 = now();
      std::string label = std::string(names[kind]) + (biased ? ", ray marched" : ", exact");
      const auto v = cpu.verifyBounds(400000);
      std::snprintf(b, sizeof b, "%s: processor %.2fs, bounds hold for %llu samples", label.c_str(), t1 - t0, static_cast<unsigned long long>(v.filled));
      check(v.above == 0 && v.below == 0 && v.filled > 1000, b);
      if (gpu) {
        const double t2 = now();
        const Picture c = shoot(*gpu, s, size, spp);
        const double t3 = now();
        const Difference d = compare(a, c);
        std::snprintf(b, sizeof b, "%s: GPU %.2fs, mean %.4f, brightness differs %.3f%%, noise %.1f%%", label.c_str(), t3 - t2, d.mean, d.relative * 100, d.noise * 100);
        check(d.mean > 1e-3 && d.relative < 0.01, b);
        const auto w = gpu->verifyBounds(400000);
        check(w.above == 0 && w.below == 0, label + ": GPU bounds hold");
      }
    }
  if (!quick && gpu) {
    int same = 0, total = 0;
    for (const Scene& s : nodeScenes(args[0])) {
      const Difference d = compare(shoot(cpu, s, 96, 8), shoot(*gpu, s, 96, 8));
      const auto v = gpu->verifyBounds(100000), w = cpu.verifyBounds(100000);
      total++;
      if (d.relative < 0.02 && !v.above && !v.below && !w.above && !w.below) same++;
      else {
        std::snprintf(b, sizeof b, "node %s: brightness differs %.2f%% (mean %.4f), outside bounds: GPU %llu/%llu, processor %llu/%llu", s.volumes[0].name.c_str(), d.relative * 100, d.mean,
                      static_cast<unsigned long long>(v.above), static_cast<unsigned long long>(v.below), static_cast<unsigned long long>(w.above), static_cast<unsigned long long>(w.below));
        check(false, b);
      }
    }
    std::snprintf(b, sizeof b, "%d of %d node variants match between GPU and processor", same, total);
    check(same == total, b);
  }
  std::printf(bad ? "%d checks failed\n" : "All checks passed\n", bad);
  return bad ? 1 : 0;
}

}  // namespace qv
