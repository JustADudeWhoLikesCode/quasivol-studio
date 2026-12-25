// Turns a baked volume into GLB, OBJ, PLY or STL files with colors from its material, and
// estimates their size and time.
#include "mesh_export.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>

#include "../bake/zipper.h"
#include "../mesh/surface.h"
#include "../platform/platform.h"
#include "../platform/posix.h"
#include "../render/renderer.h"
#include "../volume/source.h"
#include "project.h"

namespace qv {

ExportSettings ExportSettings::from(const Json& j) {
  ExportSettings s;
  auto number = [&](const char* k, float d, float a, float b) { return j[k].isNumber() ? std::clamp(float(j[k].number()), a, b) : d; };
  s.resolution = j["every"].boolean() ? 0 : int(number("resolution", 384, 0, 16384)), s.level = number("level", 0.5f, 0.001f, 0.999f), s.blur = number("blur", 0.6f, 0, 8);
  s.smooth = int(number("smooth", 4, 0, 500)), s.keep = number("keep", 100, 0.01f, 100), s.tiny = number("tiny", 0.5f, 0, 100);
  s.hollows = j["hollows"].boolean(true), s.round = j["round"].boolean(true), s.place = j["place"].boolean(true);
  s.colors = j["colors"].string("auto"), s.pixels = int(number("pixels", 4096, 256, 16384)), s.size = number("size", 0, 0, 1e9f), s.up = j["up"].string("auto");
  s.quality = j["pictures"].string("png") == "jpeg" ? int(number("quality", 90, 1, 100)) : 0;
  s.compact = j["compression"].string("").find("compact") != std::string::npos, s.zip = j["compression"].string("").find("zip") != std::string::npos, s.type = j["type"].string("glb");
  return s;
}

namespace {
using mb::TriMesh;
using mb::Vec3f;


CancelFlag stopping;
void onStop(int) { stopping.cancel(); }

// ---- files that appear only once they are complete
class File {
 public:
  explicit File(const std::string& path) : path_(path) {
    f_ = px::openFile((path + ".partial").c_str(), "wb");
    if (!f_) throw Error("Can't write to the folder " + parentPath(path) + ".");
    std::setvbuf(f_, nullptr, _IOFBF, 1 << 20);
  }
  ~File() {
    if (f_) std::fclose(f_), removeFile(path_ + ".partial");
  }
  void put(const void* p, size_t n) {
    if (n && std::fwrite(p, 1, n, f_) != n) throw Error(fileName(path_) + " can't be written. The disk may be full.");
  }
  void put(const std::string& s) { put(s.data(), s.size()); }
  template <class T>
  void raw(const std::vector<T>& v) { put(v.data(), v.size() * sizeof(T)); }
  void text(const char* format, ...) __attribute__((format(printf, 2, 3))) {
    char b[512];
    va_list a;
    va_start(a, format);
    const int n = std::vsnprintf(b, sizeof b, format, a);
    va_end(a);
    put(b, size_t(std::clamp(n, 0, 511)));
  }
  void finish() {
    const bool ok = std::fclose(f_) == 0;
    f_ = nullptr;
    if (!ok || !replaceFile(path_ + ".partial", path_)) removeFile(path_ + ".partial"), throw Error(fileName(path_) + " can't be written. The disk may be full.");
  }

 private:
  std::string path_;
  std::FILE* f_;
};

// A mesh with everything a file may hold.
struct Finished {
  TriMesh mesh;
  std::vector<Vec3f> normals;
  std::vector<float3> color, light;      // per point, linear; or
  std::vector<float> uv;                 // two per corner, from the lower left, and
  std::vector<uint8_t> picture, glowing;  // finished PNG or JPEG files
  bool jpeg = false, compact = false;
  int width = 0, height = 0;             // of the pictures
  float3 meanLight = v3(0);
  float brightest = 0;  // the light in the picture is divided by this
  bool round = true;
  bool colored() const { return !color.empty() || !picture.empty(); }
};

// STL: triangles only, for 3D printing.
void writeStl(const Finished& m, const std::string& path) {
  File f(path);
  char head[80] = "QuasiVol Studio";
  f.put(head, 80);
  const uint32_t n = uint32_t(m.mesh.triangles());
  f.put(&n, 4);
  for (size_t t = 0; t < m.mesh.corners.size(); t += 3) {
    Vec3f v[4];
    for (size_t k = 0; k < 3; ++k) v[k + 1] = m.mesh.points[m.mesh.corners[t + k]];
    v[0] = cross(v[2] - v[1], v[3] - v[1]);
    const float l = length(v[0]);
    if (l > 0) v[0] = v[0] * (1 / l);
    const uint16_t none = 0;
    f.put(v, 48), f.put(&none, 2);
  }
  f.finish();
}

// PLY: one color per point.
void writePly(const Finished& m, const std::string& path) {
  File f(path);
  const bool c = !m.color.empty();
  f.text("ply\nformat binary_little_endian 1.0\ncomment QuasiVol Studio\nelement vertex %zu\nproperty float x\nproperty float y\nproperty float z\n", m.mesh.points.size());
  if (m.round) f.put("property float nx\nproperty float ny\nproperty float nz\n");
  if (c) f.put("property uchar red\nproperty uchar green\nproperty uchar blue\n");
  f.text("element face %zu\nproperty list uchar uint vertex_indices\nend_header\n", m.mesh.triangles());
  const std::vector<uint8_t> shown = shownBytes(m.color);
  for (size_t i = 0; i < m.mesh.points.size(); ++i) {
    f.put(&m.mesh.points[i], 12);
    if (m.round) f.put(&m.normals[i], 12);
    if (c) f.put(&shown[i * 3], 3);
  }
  for (size_t t = 0; t < m.mesh.corners.size(); t += 3) {
    const uint8_t n = 3;
    f.put(&n, 1), f.put(&m.mesh.corners[t], 12);
  }
  f.finish();
}

void writeBytes(const std::vector<uint8_t>& b, const std::string& path) {
  File f(path);
  f.raw(b), f.finish();
}

// OBJ, with its material file and pictures beside it.
void writeObj(const Finished& m, const std::string& path) {
  const std::string base = path.substr(0, path.size() - 4), name = fileStem(path), ending = m.jpeg ? ".jpg" : ".png";
  if (m.colored()) {
    File f(base + ".mtl");
    f.put("# QuasiVol Studio\nnewmtl Fractal\nKa 0 0 0\nKs 0 0 0\nillum 1\n");
    if (m.picture.empty()) f.put("Kd 1 1 1\n");
    else writeBytes(m.picture, base + "_color" + ending), f.put("Kd 1 1 1\nmap_Kd " + name + "_color" + ending + "\n");
    if (!m.glowing.empty()) writeBytes(m.glowing, base + "_light" + ending), f.text("Ke %.6g %.6g %.6g\nmap_Ke ", double(m.brightest), double(m.brightest), double(m.brightest)), f.put(name + "_light" + ending + "\n");
    else if (m.brightest > 0) f.text("Ke %.6g %.6g %.6g\n", double(m.meanLight.x), double(m.meanLight.y), double(m.meanLight.z));
    f.finish();
  }
  File f(path);
  f.put("# QuasiVol Studio\n");
  if (m.colored()) f.put("mtllib " + name + ".mtl\n");
  f.put("o Fractal\n");
  const std::vector<uint8_t> shown = shownBytes(m.color);
  for (size_t i = 0; i < m.mesh.points.size(); ++i) {
    const Vec3f& p = m.mesh.points[i];
    if (shown.empty()) f.text("v %.7g %.7g %.7g\n", double(p.x), double(p.y), double(p.z));
    else f.text("v %.7g %.7g %.7g %.4g %.4g %.4g\n", double(p.x), double(p.y), double(p.z), shown[i * 3] / 255.0, shown[i * 3 + 1] / 255.0, shown[i * 3 + 2] / 255.0);
  }
  for (size_t i = 0; i < m.uv.size(); i += 2) f.text("vt %.6f %.6f\n", double(m.uv[i]), double(m.uv[i + 1]));
  if (m.round)
    for (const Vec3f& n : m.normals) f.text("vn %.4f %.4f %.4f\n", double(n.x), double(n.y), double(n.z));
  if (m.colored()) f.put("usemtl Fractal\n");
  f.put(m.round ? "s 1\n" : "s off\n");
  for (size_t t = 0; t < m.mesh.corners.size(); t += 3) {
    f.put("f");
    for (size_t k = 0; k < 3; ++k) {
      const uint32_t v = m.mesh.corners[t + k] + 1;
      if (!m.uv.empty() && m.round) f.text(" %u/%zu/%u", v, t + k + 1, v);
      else if (!m.uv.empty()) f.text(" %u/%zu", v, t + k + 1);
      else if (m.round) f.text(" %u//%u", v, v);
      else f.text(" %u", v);
    }
    f.put("\n");
  }
  f.finish();
}

void writeGlb(const Finished& m, const std::string& path) {
  // With pictures or flat faces, the corners of a triangle are points of their own.
  const bool apart = !m.uv.empty() || !m.round;
  const size_t corners = m.mesh.corners.size(), points = apart ? corners : m.mesh.points.size();
  Json views = Json::array(), accessors = Json::array(), attributes = Json::object();
  uint64_t at = 0;
  auto view = [&](uint64_t bytes, int target, int stride = 0) {
    Json v = Json::object().set("buffer", 0).set("byteOffset", double(at)).set("byteLength", double(bytes));
    if (stride) v.set("byteStride", stride);
    if (target) v.set("target", target);
    views.push(v), at += (bytes + 3) & ~uint64_t(3);
    return int(views.items().size()) - 1;
  };
  auto accessor = [&](int v, int kind, const char* type, uint64_t n) -> Json& {
    accessors.push(Json::object().set("bufferView", v).set("componentType", kind).set("count", double(n)).set("type", type));
    return accessors.items().back();
  };
  auto next = [&] { return int(accessors.items().size()); };
  Vec3f lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
  for (const Vec3f& p : m.mesh.points)
    for (int a = 0; a < 3; ++a) lo[a] = std::min(lo[a], p[a]), hi[a] = std::max(hi[a], p[a]);
  auto list = [](const Vec3f& v) { return Json::array().push(double(v.x)).push(double(v.y)).push(double(v.z)); };
  // Compact files hold positions as whole numbers from 0 to 65535, which the node scales back.
  const Vec3f span = hi - lo;
  const float one = std::max({span.x, span.y, span.z, 1e-20f}) / 65535;
  if (m.compact) {
    attributes.set("POSITION", next()), accessor(view(points * 8, 34962, 8), 5123, "VEC3", points).set("min", list({0, 0, 0})).set("max", list({std::round(span.x / one), std::round(span.y / one), std::round(span.z / one)}));
    attributes.set("NORMAL", next()), accessor(view(points * 4, 34962, 4), 5120, "VEC3", points).set("normalized", true);
    if (!m.uv.empty()) attributes.set("TEXCOORD_0", next()), accessor(view(points * 4, 34962), 5123, "VEC2", points).set("normalized", true);
  } else {
    attributes.set("POSITION", next()), accessor(view(points * 12, 34962), 5126, "VEC3", points).set("min", list(lo)).set("max", list(hi));
    attributes.set("NORMAL", next()), accessor(view(points * 12, 34962), 5126, "VEC3", points);
    if (!m.uv.empty()) attributes.set("TEXCOORD_0", next()), accessor(view(points * 8, 34962), 5126, "VEC2", points);
  }
  // Linear, as glTF wants it; 16 bits, so that dark colors have no steps.
  if (!m.color.empty()) attributes.set("COLOR_0", next()), accessor(view(points * 8, 34962), 5123, "VEC4", points).set("normalized", true);
  Json primitive = Json::object();
  if (!apart) primitive.set("indices", next()), accessor(view(corners * 4, 34963), 5125, "SCALAR", corners);
  primitive.set("attributes", attributes).set("material", 0);

  Json node = Json::object().set("mesh", 0).set("name", "Fractal"), used = Json::array();
  if (m.compact) node.set("translation", list(lo)).set("scale", list({one, one, one})), used.push("KHR_mesh_quantization");
  Json doc = Json::object();
  doc.set("asset", Json::object().set("version", "2.0").set("generator", "QuasiVol Studio"));
  doc.set("scene", 0).set("scenes", Json::array().push(Json::object().set("nodes", Json::array().push(0)))).set("nodes", Json::array().push(node));
  doc.set("meshes", Json::array().push(Json::object().set("name", "Fractal").set("primitives", Json::array().push(primitive))));
  Json surface = Json::object().set("metallicFactor", 0).set("roughnessFactor", 1), material = Json::object().set("name", "Fractal"), images = Json::array(), textures = Json::array();
  auto image = [&](const std::vector<uint8_t>& png, const char* name) {
    images.push(Json::object().set("name", name).set("mimeType", m.jpeg ? "image/jpeg" : "image/png").set("bufferView", view(png.size(), 0)));
    textures.push(Json::object().set("source", int(images.items().size()) - 1).set("sampler", 0));
    return Json::object().set("index", int(textures.items().size()) - 1);
  };
  if (!m.picture.empty()) surface.set("baseColorTexture", image(m.picture, "Color"));
  else if (!m.colored()) surface.set("baseColorFactor", Json::array().push(0.8).push(0.8).push(0.8).push(1));
  material.set("pbrMetallicRoughness", surface);
  if (m.brightest > 0) {
    float top = m.brightest;
    if (!m.glowing.empty()) material.set("emissiveTexture", image(m.glowing, "Light")).set("emissiveFactor", Json::array().push(1).push(1).push(1));
    else {
      top = std::max({m.meanLight.x, m.meanLight.y, m.meanLight.z, 1e-6f});
      material.set("emissiveFactor", Json::array().push(double(m.meanLight.x / top)).push(double(m.meanLight.y / top)).push(double(m.meanLight.z / top)));
    }
    material.set("extensions", Json::object().set("KHR_materials_emissive_strength", Json::object().set("emissiveStrength", double(top))));
    used.push("KHR_materials_emissive_strength");
  }
  if (!used.items().empty()) doc.set("extensionsUsed", used);
  if (m.compact) doc.set("extensionsRequired", Json::array().push("KHR_mesh_quantization"));
  doc.set("materials", Json::array().push(material));
  if (!images.items().empty()) doc.set("images", images).set("textures", textures).set("samplers", Json::array().push(Json::object().set("magFilter", 9729).set("minFilter", 9729).set("wrapS", 33071).set("wrapT", 33071)));
  doc.set("bufferViews", views).set("accessors", accessors).set("buffers", Json::array().push(Json::object().set("byteLength", double(at))));
  std::string text = doc.dump();
  text.resize((text.size() + 3) & ~size_t(3), ' ');
  const uint64_t whole = 12 + 8 + text.size() + 8 + at;
  if (whole > 0xFFFFFFF0ull) throw Error("A GLB file can't be larger than 4 GB. Keep fewer triangles, or save as OBJ, PLY or STL.");

  File f(path);
  const uint32_t head[5] = {0x46546C67, 2, uint32_t(whole), uint32_t(text.size()), 0x4E4F534A}, body[2] = {uint32_t(at), 0x004E4942};
  f.put(head, 20), f.put(text), f.put(body, 8);
  const uint32_t none = 0;
  auto position = [&](const Vec3f& p) {
    if (!m.compact) return f.put(&p, 12);
    uint16_t q[4] = {0, 0, 0, 0};
    for (int k = 0; k < 3; ++k) q[k] = uint16_t(std::clamp((p[k] - lo[k]) / one + 0.5f, 0.f, 65535.f));
    f.put(q, 8);
  };
  auto direction = [&](const Vec3f& n) {
    if (!m.compact) return f.put(&n, 12);
    int8_t q[4] = {0, 0, 0, 0};
    for (int k = 0; k < 3; ++k) q[k] = int8_t(std::lround(std::clamp(n[k], -1.f, 1.f) * 127));
    f.put(q, 4);
  };
  if (apart) {
    for (const uint32_t c : m.mesh.corners) position(m.mesh.points[c]);
    if (m.round)
      for (const uint32_t c : m.mesh.corners) direction(m.normals[c]);
    else
      for (size_t t = 0; t < corners; t += 3) {
        const Vec3f& a = m.mesh.points[m.mesh.corners[t]];
        Vec3f n = cross(m.mesh.points[m.mesh.corners[t + 1]] - a, m.mesh.points[m.mesh.corners[t + 2]] - a);
        const float l = length(n);
        n = l > 0 ? n * (1 / l) : Vec3f{0, 1, 0};
        for (int k = 0; k < 3; ++k) direction(n);
      }
  } else {
    for (const Vec3f& p : m.mesh.points) position(p);
    for (const Vec3f& n : m.normals) direction(n);
  }
  for (size_t i = 0; i < m.uv.size(); i += 2) {
    const float q[2] = {m.uv[i], 1 - m.uv[i + 1]};  // from the upper left
    const uint16_t small[2] = {uint16_t(std::clamp(q[0], 0.f, 1.f) * 65535 + 0.5f), uint16_t(std::clamp(q[1], 0.f, 1.f) * 65535 + 0.5f)};
    if (m.compact) f.put(small, 4);
    else f.put(q, 8);
  }
  if (!m.color.empty())
    for (size_t i = 0; i < points; ++i) {
      const float3 c = m.color[apart ? m.mesh.corners[i] : i];
      uint16_t q[4] = {0, 0, 0, 65535};
      for (int k = 0; k < 3; ++k) q[k] = uint16_t(std::clamp(c[k], 0.f, 1.f) * 65535 + 0.5f);
      f.put(q, 8);
    }
  if (!apart) f.raw(m.mesh.corners);
  for (const auto* p : {&m.picture, &m.glowing}) f.raw(*p), f.put(&none, (4 - p->size() % 4) % 4);
  f.finish();
}

// ---- the work
class Exporter {
 public:
  Scene scene;
  ExportSettings settings;
  std::string volume, output;
  bool events = false, all = false, estimate = false;
  int threads = 0, only = 0;
  bool hasOnly = false;

  // All frames in turn, or an estimate from two small meshes.
  void run() {
    const auto it = std::find_if(scene.volumes.begin(), scene.volumes.end(), [&](const VolumeObject& v) { return volume.empty() ? !v.path.empty() : v.id == volume || v.name == volume; });
    if (it == scene.volumes.end()) throw Error(volume.empty() ? "There is no baked volume. Bake the fractal first." : "There is no volume called " + volume + ".");
    if (it->path.empty()) throw Error("“" + it->name + "” isn't baked yet. Bake it first; its mesh is made from the file.");
    volume = it->id;
    keepAwake("Exporting a mesh");
    onStopRequest(onStop);
    threads = threads > 0 ? threads : cpuCount();
    const bool zipped = output.empty() ? settings.zip : fileExt(output) == "zip";
    ext_ = zipped || output.empty() ? settings.type : fileExt(output);
    if (ext_ != "glb" && ext_ != "obj" && ext_ != "ply" && ext_ != "stl") throw Error("Save the mesh as .glb, .obj, .ply, .stl or .zip.");
    std::vector<int> frames = all ? scene.timeline.frames() : std::vector<int>{hasOnly ? only : scene.timeline.current};
    count_ = int(frames.size());
    renderer_ = std::make_unique<Renderer>(openDevice("cpu", threads));
    if (estimate) return guess(frames, zipped);
    if (!makeDirs(parentPath(output))) throw Error("The folder " + parentPath(output) + " can't be created.");
    if (ext_ == "stl" && settings.colors != "none") note("STL files can't hold colors. Use GLB, OBJ or PLY for those.");
    // The files of an archive are made beside it first.
    std::unique_ptr<Workshop> shop;
    std::string into = output.substr(0, output.size() - fileExt(output).size() - 1);
    if (zipped) shop = std::make_unique<Workshop>(output + ".parts"), into = joinPath(shop->folder, fileStem(output));
    uint64_t bytes = 0, triangles = 0;
    std::string last;
    for (const int f : frames) {
      frame_ = f, ++index_;
      std::string path = into + "." + ext_;
      if (count_ > 1) {
        char n[16];
        std::snprintf(n, sizeof n, "_%04d.", f);
        path = into + n + ext_;
      }
      const std::shared_ptr<Loaded> in = load(f);  // first, as it also sets steps_
      const Finished m = build(in, steps_, -1);
      report("Saving", 0.97);
      write(m, path);
      const uint64_t size = written(path);
      bytes += size, triangles += m.mesh.triangles(), last = path;
      if (!events) std::printf("\r%-78s\r  %s: %zu triangles, %s\n", "", fileName(path).c_str(), m.mesh.triangles(), bytesText(double(size)).c_str());
    }
    if (zipped) {
      report("Compressing", 0.98);
      pack(shop->folder, output);
      bytes = fileSize(output), last = output;
      if (!events) std::printf("\r%-78s\r  %s: %s\n", "", fileName(output).c_str(), bytesText(double(bytes)).c_str());
    }
    if (events) say(Json::object().set("event", "done").set("path", last).set("frames", count_).set("bytes", double(bytes)).set("triangles", double(triangles / std::max<uint64_t>(1, uint64_t(count_)))));
  }
  void say(const Json& j) { std::printf("@%s\n", j.dump().c_str()), std::fflush(stdout); }

 private:
  std::unique_ptr<Renderer> renderer_;
  int count_ = 1, index_ = 0, frame_ = 0;
  double reported_ = -1, part_ = -1, steps_ = 1;
  std::string ext_;
  std::string phase_;

  void note(const std::string& m) {
    if (events) say(Json::object().set("event", "warning").set("message", m));
    else std::fprintf(stderr, "  note: %s\n", m.c_str());
  }
  void report(std::string phase, double fraction) {
    checkCancel(&stopping);
    if (estimate) phase = "Estimating", fraction = part_ < 0.5 ? part_ * fraction : 0.3 + 0.7 * fraction;
    if (phase == phase_ && std::fabs(fraction - reported_) < 0.01) return;
    phase_ = phase, reported_ = fraction;
    if (events) say(Json::object().set("event", "progress").set("phase", phase).set("fraction", fraction).set("frame", frame_).set("index", index_).set("count", count_));
    else std::printf("\r  %-28s %3d%%", phase.c_str(), int(fraction * 100)), std::fflush(stdout);
  }

  // A folder of our own, which goes away again.
  struct Workshop {
    std::string folder;
    explicit Workshop(const std::string& f) : folder(f) {
      if (exists(f) || !makeDirs(f)) throw Error("The folder " + f + " can't be used. Remove it if it is left from an earlier export.");
    }
    ~Workshop() {
      std::error_code e;
      std::filesystem::remove_all(px::pathOf(folder), e);
    }
  };
  struct Loaded {
    VTGridData d{};
    VolumeObject v;
    Affine toLocal, placed;
    int frame = 0, longest = 1;
    double seconds = 0;
    ~Loaded() { vt_grid_free(&d); }
  };
  struct Times {
    double surface = 0, prepare = 0, color = 0;
  } times_;

  void write(const Finished& m, const std::string& path) {
    if (ext_ == "stl") writeStl(m, path);
    else if (ext_ == "ply") writePly(m, path);
    else if (ext_ == "obj") writeObj(m, path);
    else writeGlb(m, path);
  }
  // With the material and pictures of an OBJ.
  static uint64_t written(const std::string& path) {
    uint64_t n = fileSize(path);
    if (fileExt(path) != "obj") return n;
    const std::string base = path.substr(0, path.size() - 4);
    for (const char* e : {".mtl", "_color.png", "_color.jpg", "_light.png", "_light.jpg"})
      if (exists(base + e)) n += fileSize(base + e);
    return n;
  }
  // Everything into one ZIP file.
  void pack(const std::string& folder, const std::string& to) {
    std::string err;
    mb::ThreadPool pool(threads);
    mb::ZipWriter zip;
    auto need = [&](bool ok) {
      checkCancel(&stopping);
      if (!ok) throw Error(fileName(to) + " can't be written: " + err);
    };
    const auto tick = [](double) { checkCancel(&stopping); };
    std::vector<std::string> names;
    for (const auto& f : std::filesystem::directory_iterator(px::pathOf(folder))) {
      const auto n = f.path().filename().u8string();
      names.emplace_back(n.begin(), n.end());
    }
    std::sort(names.begin(), names.end());
    need(zip.open(to + ".part", err));
    for (const std::string& f : names) {
      const std::string x = fileExt(f);
      need(zip.addFile(pool, joinPath(folder, f), f, tick, err, x == "png" || x == "jpg" ? 1 : 6));
    }
    need(zip.finish(pool, to, false, tick, err));
  }

  // What an export will give, from two smaller ones.
  void guess(const std::vector<int>& frames, bool zipped) {
    frame_ = frames[frames.size() / 2], index_ = 1, count_ = 1, part_ = 0.3;
    const auto in = load(frame_);
    const Workshop shop(joinPath(tempDir(), "quasivol-estimate-" + std::to_string(getpid())));
    const double wanted = settings.resolution > 0 ? std::min(settings.resolution, in->longest) : in->longest;
    const bool small = wanted <= 200;
    const double steps = small ? wanted : wanted / 3;
    double dimension = 2, coarse = 0;
    size_t few = 0;
    if (!small) {
      const ExportSettings all = settings;
      settings.smooth = 0, settings.keep = 100, settings.colors = "none";
      few = build(in, steps / 2, -1).mesh.found, coarse = times_.surface;
      settings = all;
    }
    // Pictures get as many pixels per triangle as they will have in the end, so it has to be known how many there are.
    auto many = [&](size_t found) {
      if (!small && few) dimension = std::clamp(std::log2(double(found) / double(few)), 1.5, 3.0);
      return double(found) * std::pow(wanted / steps, dimension);
    };
    part_ = 0.6;
    double grow = 1;
    const Finished m = build(in, steps, -1, [&](size_t triangles, size_t found) {
      grow = small ? 1 : many(found) / double(found);
      return side(size_t(double(triangles) * grow));
    });
    const double t0 = now();
    const std::string path = joinPath(shop.folder, "fractal." + ext_);
    write(m, path);
    double bytes = double(written(path));
    if (zipped) pack(shop.folder, path + ".zip"), bytes = double(fileSize(path + ".zip"));
    const double save = now() - t0, area = std::max(0.0, (times_.surface - coarse) * (small ? 1 : 4.0 / 3)), fixed = std::max(0.0, times_.surface - area);
    const double seconds = in->seconds + (small ? times_.surface : fixed + area * grow) + times_.prepare + (times_.color + save) * grow;
    const double n = double(frames.size()), triangles = double(m.mesh.triangles()) * grow;
    const int across = m.picture.empty() ? 0 : int(double(m.width) * std::sqrt(grow));
    Json r = Json::object().set("event", "estimate").set("triangles", triangles).set("points", double(m.mesh.points.size()) * grow).set("bytes", bytes * grow * n).set("each", bytes * grow).set("seconds", seconds * n).set("frames", n).set("steps", wanted);
    r.set("colors", !m.picture.empty() ? "pictures" : m.color.empty() ? "none" : "points").set("pixels", across);
    if (events) return say(r);
    std::printf("\r%-78s\r  about %s triangles, %s, %.1f s", "", countText(triangles).c_str(), bytesText(bytes * grow * n).c_str(), seconds * n);
    std::printf(n > 1 ? " for %d files\n" : "\n", int(n));
  }
  static std::string countText(double n) {
    char b[40];
    if (n >= 1e6) std::snprintf(b, sizeof b, "%.1f million", n / 1e6);
    else std::snprintf(b, sizeof b, "%.0f", n >= 1000 ? std::round(n / 100) * 100 : n);
    return b;
  }

  // Reads the volume of a frame.
  std::shared_ptr<Loaded> load(int f) {
    const double t0 = now();
    auto out = std::make_shared<Loaded>();
    const Scene moment = scene.at(f);
    out->frame = f, out->v = *std::find_if(moment.volumes.begin(), moment.volumes.end(), [&](const VolumeObject& x) { return x.id == volume; });
    const VolumeObject& v = out->v;
    FrameSource& source = renderer_->source(v.path);
    int stored = 0;
    if (!source.stored(f - v.frameOffset, v.sequenceEnd, stored)) throw Error("The volume is empty at frame " + std::to_string(f) + ".");
    report("Reading the volume", 0);
    VdbFile file(source.open(stored, &stopping));
    int grid = -1;
    for (int i = 0; i < int(file.grids.size()); i++) {
      const auto& g = file.grids[size_t(i)];
      if (g.supported && g.channels == 1 && (grid < 0 || std::string(g.name) == "density")) grid = i;
    }
    if (grid < 0) throw Error("There is no density in " + fileName(v.path) + ".");
    char err[VT_ERR_LEN] = "";
    if (!vt_grid_load(file.handle(), grid, 0, VT_PRECISION_AUTO, size_t(std::max<uint64_t>(totalMemory() / 3, 1ull << 30)), threads, &stopping.value, [](void*, double) {}, nullptr, &out->d, err)) {
      checkCancel(&stopping);
      throw Error(err);
    }
    out->toLocal = Affine::from(file.grids[size_t(grid)].indexToWorld);
    out->placed = settings.place ? Affine::from(v.matrix(bakedRotation(file.grids))) : Affine{};
    for (int a = 0; a < 3; a++) out->longest = std::max(out->longest, out->d.bboxMax[a] - out->d.bboxMin[a]);
    steps_ = settings.resolution > 0 ? std::min(settings.resolution, out->longest) : out->longest;
    out->seconds = now() - t0;
    return out;
  }

  // forced: pixels per pair of triangles, or -1. choose: works that out from the finished shape.
  Finished build(const std::shared_ptr<Loaded>& in, double steps, int forced, const std::function<int(size_t, size_t)>& choose = {}) {
    const Affine &toLocal = in->toLocal, &placed = in->placed;
    mb::SurfaceSettings how;
    how.cell = std::max(1.0, double(in->longest) / steps);
    how.level = double(settings.level), how.blur = double(settings.blur), how.smooth = settings.smooth, how.hollows = settings.hollows;
    how.tiny = double(settings.tiny), how.keep = double(settings.keep), how.threads = threads;
    const bool shaded = settings.colors != "none" && ext_ != "stl";
    Finished m;
    m.round = settings.round, m.jpeg = settings.quality > 0, m.compact = settings.compact && ext_ == "glb";
    const double part = shaded ? 0.55 : 0.9, t0 = now();
    m.mesh = mb::findSurface(in->d, how, [&](const char* phase, double fraction) {
      const std::string p = phase;
      report(p, part * (p == "Finding the surface" ? 0.6 * fraction : p == "Smoothing" ? 0.65 + 0.1 * fraction : p == "Leaving out triangles" ? 0.75 + 0.25 * fraction : 0.62));
    });
    times_ = {now() - t0, 0, 0};
    if (!m.mesh.triangles()) throw Error("There is no surface at this density. Choose a lower surface level, or a higher resolution.");
    if (choose) forced = choose(m.mesh.triangles(), m.mesh.found);

    // From voxels into the volume's own space, and from there to where it is in the scene.
    if ((placed * toLocal).determinant() < 0)
      for (size_t t = 0; t < m.mesh.corners.size(); t += 3) std::swap(m.mesh.corners[t + 1], m.mesh.corners[t + 2]);
    for (Vec3f& p : m.mesh.points) {
      const double3 q = toLocal.point(d3(double(p.x), double(p.y), double(p.z)));
      p = {float(q.x), float(q.y), float(q.z)};
    }
    if (shaded) color(m, scene.at(in->frame), in->v, in->frame, how.cell, toLocal.meanScale(), forced);
    // Into the scene, to the wanted size, and with the file's own direction up.
    double scale = 1;
    if (settings.size > 0) {
      double3 lo = d3(INFINITY), hi = d3(-INFINITY);
      for (const Vec3f& p : m.mesh.points) {
        const double3 q = placed.point(d3(double(p.x), double(p.y), double(p.z)));
        lo = lower(lo, q), hi = upper(hi, q);
      }
      const double3 d = hi - lo;
      scale = double(settings.size) / std::max({d.x, d.y, d.z, 1e-30});
    }
    const bool y = settings.up == "y" || (settings.up != "z" && (ext_ == "glb" || ext_ == "obj"));
    for (Vec3f& p : m.mesh.points) {
      const double3 q = placed.point(d3(double(p.x), double(p.y), double(p.z))) * scale;
      p = y ? Vec3f{float(q.x), float(q.z), float(-q.y)} : Vec3f{float(q.x), float(q.y), float(q.z)};
    }
    m.normals = mb::normalsOf(m.mesh);
    return m;
  }
  // Pixels along the side of the square that two triangles share; 0 if the colors go into the points.
  int side(size_t triangles) const {
    if (settings.colors == "points" || ext_ == "ply") return 0;
    const int across = int(std::ceil(std::sqrt(double((triangles + 1) / 2)))), n = std::min(settings.pixels / std::max(across, 1), 64);
    return n < 4 ? 0 : n;
  }

  // Colors a little below the surface, where the volume is full.
  void shade(const std::vector<float3>& at, const std::vector<float3>& in, float step, float wide, int f, std::vector<float3>& color, std::vector<float3>& light, const std::string& what, double from, double to) {
    const size_t n = at.size(), piece = 1 << 21;
    color.assign(n, v3(0)), light.assign(n, v3(0));
    std::vector<uint8_t> known(n, 0);
    float3 sum = v3(0), lit = v3(0);
    double seen = 0;
    // Deeper where nothing was found, such as beside a gap. Last at the surface itself.
    const float depth[4] = {0.75f, 1.75f, 0, 3.5f};
    for (int round = 0; round < 4; round++) {
      std::vector<uint32_t> open;
      for (size_t i = 0; i < n; i++)
        if (!known[i]) open.push_back(uint32_t(i));
      if (open.empty()) break;
      for (size_t a = 0; a < open.size(); a += piece) {
        report(what, from + (to - from) * (0.8 * round / 4 + (round ? 0.2 : 0.8) * double(a) / double(open.size())));
        const size_t b = std::min(open.size(), a + piece);
        std::vector<float3> p(b - a);
        std::vector<float4> c, l;
        for (size_t i = a; i < b; i++) p[i - a] = at[open[i]] - in[open[i]] * (depth[round] * step);
        renderer_->shade(volume, p, wide, f, std::max(1.f, scene.timeline.fps), c, l, &stopping);
        for (size_t i = a; i < b; i++) {
          const float4 q = c[i - a], e = l[i - a];
          if (!(q.w > 1e-6f)) continue;
          for (int k = 0; k < 3; k++) color[open[i]][k] = std::isfinite(q[k]) ? std::clamp(q[k], 0.f, 1.f) : 0, light[open[i]][k] = std::isfinite(e[k]) ? std::max(e[k], 0.f) : 0;
          known[open[i]] = 1, sum += color[open[i]], lit += light[open[i]], seen += 1;
        }
      }
    }
    if (seen > 0)
      for (size_t i = 0; i < n; i++)
        if (!known[i]) color[i] = sum / float(seen), light[i] = lit / float(seen);
  }
  // Asks the renderer for the material's colors and puts them into pictures or points.
  void color(Finished& m, Scene now, VolumeObject v, int f, double cell, double voxel, int forced) {
    const double t0 = qv::now();
    report("Reading the shading", 0.55);
    v.visible = true, v.transform = {}, v.keys.clear(), v.undoBakedRotation = false;
    now.volumes = {v}, now.lights.clear(), now.environment = {};
    renderer_->prepare(now, 64, 64, &stopping);
    const double t1 = qv::now();
    times_.prepare = t1 - t0;
    struct Clock {
      double from, &to;
      ~Clock() { to = qv::now() - from; }
    } clock{t1, times_.color};
    const float step = float(cell * voxel), wide = float(std::max(1.0, cell));
    const std::vector<Vec3f> normal = mb::normalsOf(m.mesh);
    const auto f3of = [](const Vec3f& p) { return v3(p.x, p.y, p.z); };
    // Two triangles share a square of the picture. A free pixel lies between them, so that they don't run into each other.
    const size_t pairs = (m.mesh.triangles() + 1) / 2;
    const int across = int(std::ceil(std::sqrt(double(pairs)))), side = forced >= 0 ? forced : this->side(m.mesh.triangles());
    const bool pictures = side > 0;
    if (!pictures && settings.colors == "pictures" && ext_ != "ply" && !estimate) {
      const double most = 2.0 * std::pow(std::floor(settings.pixels / 4.0), 2);
      char b[300];
      std::snprintf(b, sizeof b, "The colors are stored in the points, because pictures of %d pixels have room for %.1f million triangles and this mesh has %.1f million. Keep fewer triangles or choose larger pictures.", settings.pixels, most / 1e6, double(m.mesh.triangles()) / 1e6);
      note(b);
    }
    std::vector<float3> at, in, c, l;
    if (!pictures) {
      for (size_t i = 0; i < m.mesh.points.size(); i++) at.push_back(f3of(m.mesh.points[i])), in.push_back(f3of(normal[i]));
      shade(at, in, step, wide, f, m.color, m.light, "Coloring", 0.6, 0.96);
      double sum[3] = {0, 0, 0};
      for (const float3& e : m.light)
        for (int k = 0; k < 3; k++) sum[k] += double(e[k]);
      for (int k = 0; k < 3; k++) m.meanLight[k] = float(sum[k] / double(m.light.size()));
      m.brightest = std::max({m.meanLight.x, m.meanLight.y, m.meanLight.z});
      if (m.brightest < 1e-5f) m.brightest = 0;
      return;
    }
    const int S = across * side, rows = int((pairs + size_t(across) - 1) / size_t(across)) * side;
    const size_t W = size_t(S), H = size_t(rows);
    m.width = S, m.height = rows;
    m.uv.resize(m.mesh.corners.size() * 2);
    const float leg = float(side - 3), top = float(side - 1);
    for (size_t t = 0; t < m.mesh.triangles(); t++) {
      const size_t p = t / 2, x0 = p % size_t(across) * size_t(side), y0 = p / size_t(across) * size_t(side);
      const float q[3][2] = {{0, 0}, {leg, 0}, {0, leg}};
      for (size_t k = 0; k < 3; k++) {
        const float x = t % 2 ? top - q[k][0] : q[k][0], y = t % 2 ? top - q[k][1] : q[k][1];
        m.uv[t * 6 + k * 2] = (float(x0) + x + 0.5f) / float(W), m.uv[t * 6 + k * 2 + 1] = 1 - (float(y0) + y + 0.5f) / float(H);
      }
    }
    std::vector<float3> picture(W * H, v3(0)), light(W * H, v3(0));
    constexpr size_t kPart = 1 << 22;
    std::vector<uint32_t> where;
    const size_t tiles = std::max<size_t>(1, kPart / size_t(side * side));
    for (size_t first = 0; first < pairs; first += tiles) {
      at.clear(), in.clear(), where.clear();
      const size_t end = std::min(pairs, first + tiles);
      for (size_t p = first; p < end; p++)
        for (int y = 0; y < side; y++)
          for (int x = 0; x < side; x++) {
            const bool second = x + y >= side;
            const size_t t = p * 2 + (second ? 1 : 0);
            if (t >= m.mesh.triangles()) continue;
            float u = (second ? top - float(x) : float(x)) / leg, w = (second ? top - float(y) : float(y)) / leg;
            if (u + w > 1) {  // the free pixels show the nearest place of the triangle
              const float over = (u + w - 1) / 2;
              u = std::clamp(u - over, 0.f, 1.f), w = 1 - u;
            }
            const uint32_t* q = &m.mesh.corners[t * 3];
            const Vec3f P = m.mesh.points[q[0]] * (1 - u - w) + m.mesh.points[q[1]] * u + m.mesh.points[q[2]] * w;
            Vec3f N = normal[q[0]] * (1 - u - w) + normal[q[1]] * u + normal[q[2]] * w;
            const float len = length(N);
            at.push_back(f3of(P)), in.push_back(f3of(N * (len > 1e-6f ? 1 / len : 1)));
            where.push_back(uint32_t((p / size_t(across) * size_t(side) + size_t(y)) * W + p % size_t(across) * size_t(side) + size_t(x)));
          }
      shade(at, in, step, wide, f, c, l, "Coloring", 0.6 + 0.33 * double(first) / double(pairs), 0.6 + 0.33 * double(end) / double(pairs));
      for (size_t i = 0; i < where.size(); i++) picture[where[i]] = c[i], light[where[i]] = l[i];
    }
    float most = 0;
    for (const float3& e : light) most = std::max({most, e.x, e.y, e.z});
    report("Packing the pictures", 0.94);
    m.picture = pictureFile(shownBytes(picture), int(W), int(H), settings.quality);
    if (most > 1e-5f) {
      m.brightest = most;
      for (float3& e : light) e /= most;
      m.glowing = pictureFile(shownBytes(light), int(W), int(H), settings.quality);
    }
  }
};

const char* kUsage = R"(Makes a mesh from a baked volume.

usage: quasivol export FILE.quasi -o OUT.glb [options]
       quasivol export VOLUME.vdb -o OUT.glb [options]

The ending of OUT chooses the kind of file: .glb, .obj, .ply or .stl. With .zip,
--type chooses what is in the archive.

  --volume NAME      which volume of the project (the first that is baked)
  --frame N          at this frame (the one the project shows)
  --frames A-B       one file for each of these frames
  --resolution N     steps along the longest side, or all for every voxel (384)
  --level 0-1        the surface is where the density has this part of its largest value (0.5)
  --blur N           smooths the volume first, over so many steps (0.6)
  --smooth N         rounds of smoothing the mesh, which keep its size (4)
  --keep PERCENT     leaves out triangles where they matter least (100)
  --tiny PERCENT     leaves out loose pieces smaller than this part of the whole (0.5)
  --hollows on|off   fills hollows that are closed all around (on)
  --colors KIND      auto, pictures, points (one color per point) or none (auto)
  --pixels N         size of the pictures (4096)
  --pictures KIND    png (exact) or jpeg (smaller)
  --quality 1-100    of JPEG pictures (90)
  --compression KIND none, or compact: GLB with 16-bit numbers, for programs that know them.
                     zip and compact+zip are for estimates; name the file .zip to make one
  --type KIND        glb, obj, ply or stl, in a .zip (glb)
  --estimate         only tells how large it will be and how long it takes
  --round on|off     smooth shading (on)
  --place on|off     with the position, rotation and scale of the scene (on)
  --size N           length of the longest side in the file (as it is)
  --up auto|y|z      which way is up (auto: Y for GLB and OBJ, otherwise Z)
  --threads N        processor threads (all)
)";
}  // namespace

// quasivol export.
int exportMain(const std::vector<std::string>& args) {
  Exporter e;
  try {
    std::string input;
    Json set = Json::object();
    int a = 0, b = 0;
    bool range = false;
    for (size_t i = 0; i < args.size(); i++) {
      std::string k = args[i], v;
      if (k == "--help" || k == "-h") return std::fputs(kUsage, stdout), 0;
      if (k == "--events" || k == "--estimate") {
        (k == "--events" ? e.events : e.estimate) = true;
        continue;
      }
      if (k[0] != '-') {
        if (!input.empty()) throw Error("Unknown option " + k);
        input = absolutePath(k);
        continue;
      }
      if (const size_t eq = k.find('='); eq != std::string::npos) v = k.substr(eq + 1), k = k.substr(0, eq);
      else if (i + 1 < args.size()) v = args[++i];
      else throw Error(k + " needs a value");
      if (k == "--resolution") set.set("every", v == "all");
      if (k == "--resolution" && v == "all") continue;
      if (k == "-o" || k == "--output") e.output = absolutePath(v);
      else if (k == "--volume") e.volume = v;
      else if (k == "--threads") e.threads = std::atoi(v.c_str());
      else if (k == "--frame") e.only = std::atoi(v.c_str()), e.hasOnly = true;
      else if (k == "--frames") {
        const int n = std::sscanf(v.c_str(), "%d-%d", &a, &b);
        if (n < 1) throw Error("--frames needs a range such as 1-120");
        range = true;
        if (n == 1) b = a;
      } else if (k == "--hollows" || k == "--round" || k == "--place") {
        if (v != "on" && v != "off") throw Error(k + " is on or off");
        set.set(k.substr(2).c_str(), v == "on");
      } else if (static const std::map<std::string, std::vector<std::string>> kinds{{"--up", {"auto", "y", "z"}}, {"--colors", {"auto", "pictures", "points", "none"}}, {"--pictures", {"png", "jpeg"}}, {"--compression", {"none", "compact", "zip", "compact+zip"}}, {"--type", {"glb", "obj", "ply", "stl"}}}; kinds.count(k)) {
        const auto& ok = kinds.at(k);
        if (std::find(ok.begin(), ok.end(), v) == ok.end()) throw Error(k + " can't be " + v);
        set.set(k.substr(2).c_str(), v);
      } else if (k == "--resolution" || k == "--level" || k == "--blur" || k == "--smooth" || k == "--keep" || k == "--tiny" || k == "--pixels" || k == "--size" || k == "--quality") {
        char* end = nullptr;
        const double x = std::strtod(v.c_str(), &end);
        if (end == v.c_str() || *end || !std::isfinite(x) || x < 0) throw Error(k + " needs a number");
        const double top = k == "--level" ? 1 : k == "--keep" || k == "--quality" || k == "--tiny" ? 100 : HUGE_VAL;
        if (x > top) throw Error(k + " can't be more than " + (top == 1 ? "1" : "100"));
        set.set(k.substr(2).c_str(), x);
      } else throw Error("Unknown option " + k);
    }
    if (input.empty() || (e.output.empty() && !e.estimate)) return std::fputs(kUsage, stderr), 2;
    if (!exists(input)) throw Error("The file " + fileName(input) + " can't be found.");
    Json from = Json::object();
    if (const std::string x = fileExt(input); x == "json") {  // from the app
      Json s;
      std::string err;
      if (!Json::parse(readText(input), s, err) || !s["scene"].isObject()) throw Error(fileName(input) + " is not an export.");
      e.scene = Scene::from(s["scene"]), from = s["export"].isObject() ? s["export"] : from, e.all = from["all"].boolean() && e.scene.timeline.end > e.scene.timeline.start;
      if (e.volume.empty()) e.volume = s["volume"].string("");
    } else if (x == "quasi" || x == "voltracer") {
      const OpenedProject p = openProject(input);
      e.scene = Scene::from(p.doc["scene"]);
      if (p.doc["fractal"]["mesh_export"].isObject()) from = p.doc["fractal"]["mesh_export"];
    } else {
      VolumeObject v;
      v.id = "volume", v.name = fileStem(input), v.path = input;
      FrameSource f(input);
      if (f.frames.empty()) throw Error("There are no volumes in " + fileName(input) + ".");
      std::vector<std::string> names;
      const VdbFile file(f.open(f.frames[0], nullptr));
      for (const auto& g : file.grids) names.push_back(g.name);
      v.graph = standardMaterial(names);
      e.scene = Scene{};
      e.scene.volumes = {v};
      if (!e.hasOnly && f.frames.size() > 1) e.only = f.frames[0], e.hasOnly = true;
    }
    for (const auto& [k, v] : set.members()) from.set(k.c_str(), v);
    if (range) e.scene.timeline.start = a, e.scene.timeline.end = std::max(a, b), e.scene.timeline.step = 1, e.all = true;
    e.settings = ExportSettings::from(from);
    e.run();
    return 0;
  } catch (Cancelled&) {
    if (e.events) e.say(Json::object().set("event", "stopped").set("stopped", true));
    else std::printf("\n  Stopped.\n");
    return 130;
  } catch (std::exception& x) {
    if (e.events) e.say(Json::object().set("event", "error").set("message", x.what()));
    else std::fprintf(stderr, "\nerror: %s\n", x.what());
    return 1;
  }
}

}  // namespace qv
