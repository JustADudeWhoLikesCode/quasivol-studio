// glTF 2.0 (.gltf and .glb): geometry, moving objects, skeletons and shape keys.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

#include "../platform/platform.h"
#include "../studio/json.h"
#include "mesh.h"

namespace mb {
namespace {

using qv::Json;

struct Mat {
  float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};  // by column
  Vec3f point(const Vec3f& p) const {
    return {m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12], m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
            m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]};
  }
};
Mat operator*(const Mat& a, const Mat& b) {
  Mat r;
  for (int c = 0; c < 4; ++c)
    for (int i = 0; i < 4; ++i) {
      float s = 0;
      for (int k = 0; k < 4; ++k) s += a.m[k * 4 + i] * b.m[c * 4 + k];
      r.m[c * 4 + i] = s;
    }
  return r;
}

struct Pose {
  float t[3] = {0, 0, 0}, r[4] = {0, 0, 0, 1}, s[3] = {1, 1, 1};
  bool fixed = false;
  Mat own;
  Mat matrix() const {
    if (fixed) return own;
    const float x = r[0], y = r[1], z = r[2], w = r[3];
    Mat m;
    const float R[9] = {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 2 * (x * y - z * w), 1 - 2 * (x * x + z * z),
                        2 * (y * z + x * w), 2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)};
    for (int c = 0; c < 3; ++c)
      for (int i = 0; i < 3; ++i) m.m[c * 4 + i] = R[c * 3 + i] * s[c];
    for (int i = 0; i < 3; ++i) m.m[12 + i] = t[i];
    return m;
  }
};

// A glTF scene. Every frame is put together from its nodes: moved, bent by bones, and blended.
class Gltf final : public MeshSource {
 public:
  explicit Gltf(const std::string& path) : path_(path) {
    kind = "glTF", yUp = true;
    read();
    double last = 0;
    first_ = 1e30;
    if (json_["animations"].size()) loadAnimation(json_["animations"][0], last);
    if (last > first_) {
      frames = int(std::min(100000.0, std::floor((last - first_) * fps + 0.5))) + 1;
    } else {
      first_ = 0;
    }
    const Mesh m = at(0);
    if (m.corners.empty()) bad("it has no faces");
  }

  // The whole scene at a time, as one mesh.
  Mesh at(double frame) const override {
    const double time = first_ + std::clamp(frame, 0.0, double(frames - 1)) / fps;
    std::vector<Pose> pose = rest_;
    std::vector<std::vector<float>> weights(pose.size());
    for (const auto& c : channels_) sample(c, time, pose, weights);
    std::vector<Mat> world(pose.size());
    std::vector<char> known(pose.size(), 0);
    Mesh out;
    for (const int n : order_) {
      world[size_t(n)] = parent_[size_t(n)] < 0 ? pose[size_t(n)].matrix() : world[size_t(parent_[size_t(n)])] * pose[size_t(n)].matrix();
      known[size_t(n)] = 1;
    }
    for (const auto& p : parts_) {
      if (!known[size_t(p.node)]) continue;
      std::vector<Vec3f> pts = p.points;
      const auto& w = weights[size_t(p.node)].empty() ? p.weights : weights[size_t(p.node)];
      for (size_t k = 0; k < p.shapes.size() && k < w.size(); ++k)
        if (w[k] != 0)
          for (size_t i = 0; i < pts.size(); ++i) pts[i] = pts[i] + p.shapes[k][i] * w[k];
      if (p.skin >= 0 && !p.joints.empty()) {
        const auto& s = skins_[size_t(p.skin)];
        std::vector<Mat> bone(s.joints.size());
        for (size_t j = 0; j < bone.size(); ++j) bone[j] = world[size_t(s.joints[j])] * s.inverse[j];
        for (size_t i = 0; i < pts.size(); ++i) {
          Vec3f q;
          float total = 0;
          for (int k = 0; k < 4; ++k) {
            const float a = p.amounts[i * 4 + size_t(k)];
            if (a == 0) continue;
            q = q + bone[p.joints[i * 4 + size_t(k)]].point(pts[i]) * a;
            total += a;
          }
          if (total > 0) pts[i] = q * (1 / total);
        }
      } else {
        for (auto& q : pts) q = world[size_t(p.node)].point(q);
      }
      const uint32_t base = uint32_t(out.points.size());
      out.points.insert(out.points.end(), pts.begin(), pts.end());
      for (const uint32_t c : p.corners) out.corners.push_back(base + c);
      for (const uint32_t c : p.corners)
        if (mapped_) out.uv.push_back(p.uv[size_t(c) * 2]), out.uv.push_back(p.uv[size_t(c) * 2 + 1]);
    }
    for (const auto& q : out.points)
      if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z)) bad("a point has no valid position");
    return out;
  }

 private:
  struct Part {
    int node, skin = -1;
    std::vector<Vec3f> points;
    std::vector<uint32_t> corners;
    std::vector<std::vector<Vec3f>> shapes;
    std::vector<uint32_t> joints;
    std::vector<float> amounts, weights, uv;
  };
  struct Skin {
    std::vector<int> joints;
    std::vector<Mat> inverse;
  };
  struct Channel {
    int node;
    char what;  // t, r, s, w
    int width;
    bool step, cubic;
    std::vector<float> times, values;
  };

  [[noreturn]] void bad(const std::string& why) const { throw std::runtime_error(qv::fileName(path_) + ": " + why); }

  // Reads the file's description: nodes, meshes, skeletons, animations.
  void read() {
    std::string err, text;
    auto file = qv::MappedFile::open(path_, err);
    if (!file) bad(err);
    if (file->size >= 20 && !std::memcmp(file->data, "glTF", 4)) {
      size_t at = 12;
      while (at + 8 <= file->size) {
        uint32_t n, type;
        std::memcpy(&n, file->data + at, 4), std::memcpy(&type, file->data + at + 4, 4);
        at += 8;
        if (n > file->size - at) bad("it ends too early");
        if (type == 0x4E4F534A && text.empty()) text.assign(reinterpret_cast<const char*>(file->data + at), n);
        else if (type == 0x004E4942 && inside_.empty()) inside_.assign(file->data + at, file->data + at + n);
        at += (size_t(n) + 3) / 4 * 4;
      }
    } else {
      text.assign(reinterpret_cast<const char*>(file->data), file->size);
    }
    if (!Json::parse(text, json_, err)) bad("it isn't valid glTF (" + err + ")");
    for (const Json& e : json_["extensionsRequired"].items())
      if (e.string() == "KHR_draco_mesh_compression" || e.string() == "EXT_meshopt_compression")
        bad("its mesh is compressed with " + std::string(e.string()[0] == 'K' ? "Draco" : "meshopt") + ". Export it again without compression");
    for (size_t i = 0; i < json_["buffers"].size(); ++i) buffers_.push_back(buffer(json_["buffers"][i], i));

    const Json& nodes = json_["nodes"];
    const size_t N = nodes.size();
    rest_.resize(N), parent_.assign(N, -1);
    for (size_t i = 0; i < N; ++i) {
      const Json& n = nodes[i];
      Pose& p = rest_[i];
      auto copy = [](const Json& a, float* to, size_t k) {
        for (size_t j = 0; j < k && j < a.size(); ++j) to[j] = float(a[j].number());
      };
      copy(n["translation"], p.t, 3), copy(n["rotation"], p.r, 4), copy(n["scale"], p.s, 3);
      if (n["matrix"].size() == 16) p.fixed = true, copy(n["matrix"], p.own.m, 16);
      for (const Json& c : n["children"].items()) {
        const int k = c.integer(-1);
        if (k >= 0 && size_t(k) < N && parent_[size_t(k)] < 0) parent_[size_t(k)] = int(i);
      }
    }
    // Parents first. Nodes in a circle (a damaged file) are never reached.
    std::vector<char> shown(N, json_["scenes"].size() ? 0 : 1);
    for (const Json& r : json_["scenes"][size_t(json_["scene"].integer(0))]["nodes"].items())
      if (const int k = r.integer(-1); k >= 0 && size_t(k) < N) shown[size_t(k)] = 1;
    std::vector<std::vector<int>> kids(N);
    std::vector<int> stack;
    for (size_t i = 0; i < N; ++i) {
      if (parent_[i] >= 0) kids[size_t(parent_[i])].push_back(int(i));
      else if (shown[i]) stack.push_back(int(i));
    }
    while (!stack.empty()) {
      const int n = stack.back();
      stack.pop_back(), order_.push_back(n);
      for (const int k : kids[size_t(n)]) stack.push_back(k);
    }
    for (const Json& s : json_["skins"].items()) {
      Skin k;
      for (const Json& j : s["joints"].items()) {
        const int n = j.integer(-1);
        if (n < 0 || size_t(n) >= N) bad("a bone is missing");
        k.joints.push_back(n);
      }
      k.inverse.resize(k.joints.size());
      if (s.has("inverseBindMatrices")) {
        const auto v = numbers(s["inverseBindMatrices"].integer(-1), 16);
        if (v.size() < k.inverse.size() * 16) bad("a skeleton is damaged");
        for (size_t j = 0; j < k.inverse.size(); ++j) std::memcpy(k.inverse[j].m, &v[j * 16], 64);
      }
      skins_.push_back(std::move(k));
    }
    for (const int n : order_) {
      const Json& node = nodes[size_t(n)];
      if (!node.has("mesh")) continue;
      const Json& mesh = json_["meshes"][size_t(std::max(0, node["mesh"].integer(-1)))];
      for (const Json& prim : mesh["primitives"].items()) addPart(n, node, mesh, prim);
    }
  }

  // One piece of a mesh, with its triangles.
  void addPart(int n, const Json& node, const Json& mesh, const Json& prim) {
    const int mode = prim["mode"].integer(4);
    if (mode < 4 || !prim["attributes"].has("POSITION")) return;  // points and lines have no surface
    Part p;
    p.node = n;
    p.points = vectors(prim["attributes"]["POSITION"].integer(-1));
    std::vector<uint32_t> ix;
    if (prim.has("indices")) {
      for (const float v : numbers(prim["indices"].integer(-1), 1, &ix)) (void)v;
    } else {
      for (size_t i = 0; i < p.points.size(); ++i) ix.push_back(uint32_t(i));
    }
    for (const uint32_t c : ix)
      if (c >= p.points.size()) bad("a face uses a point that doesn't exist");
    if (mode == 4) {
      p.corners.assign(ix.begin(), ix.begin() + long(ix.size() / 3 * 3));
    } else {
      for (size_t i = 2; i < ix.size(); ++i) {
        if (mode == 6) p.corners.insert(p.corners.end(), {ix[0], ix[i - 1], ix[i]});
        else if (i % 2) p.corners.insert(p.corners.end(), {ix[i - 1], ix[i - 2], ix[i]});
        else p.corners.insert(p.corners.end(), {ix[i - 2], ix[i - 1], ix[i]});
      }
    }
    for (const Json& t : prim["targets"].items()) {
      p.shapes.push_back(t.has("POSITION") ? vectors(t["POSITION"].integer(-1)) : std::vector<Vec3f>(p.points.size()));
      if (p.shapes.back().size() != p.points.size()) bad("a shape key is damaged");
    }
    for (const Json& w : (node.has("weights") ? node : mesh)["weights"].items()) p.weights.push_back(float(w.number()));
    const int skin = node["skin"].integer(-1);
    if (skin >= 0 && size_t(skin) < skins_.size() && prim["attributes"].has("JOINTS_0") && prim["attributes"].has("WEIGHTS_0")) {
      p.skin = skin;
      numbers(prim["attributes"]["JOINTS_0"].integer(-1), 4, &p.joints);
      p.amounts = numbers(prim["attributes"]["WEIGHTS_0"].integer(-1), 4);
      if (p.joints.size() != p.points.size() * 4 || p.amounts.size() != p.joints.size()) bad("a skeleton is damaged");
      for (const uint32_t j : p.joints)
        if (j >= skins_[size_t(skin)].joints.size()) bad("a skeleton is damaged");
    }
    if (prim["attributes"].has("TEXCOORD_0")) p.uv = numbers(prim["attributes"]["TEXCOORD_0"].integer(-1), 2);
    if (p.uv.size() != p.points.size() * 2) mapped_ = false;
    parts_.push_back(std::move(p));
  }

  // The bytes behind the description: inside the file, beside it, or written as text.
  std::vector<uint8_t> buffer(const Json& b, size_t i) {
    const std::string uri = b["uri"].string("");
    if (uri.empty()) {
      if (i == 0 && !inside_.empty()) return inside_;
      bad("part of its data is missing");
    }
    if (uri.rfind("data:", 0) == 0) {
      const size_t c = uri.find(',');
      if (c == std::string::npos) bad("part of its data is damaged");
      std::vector<uint8_t> out;
      uint32_t acc = 0;
      int bits = 0;
      for (size_t k = c + 1; k < uri.size(); ++k) {
        const char ch = uri[k];
        const int v = ch >= 'A' && ch <= 'Z' ? ch - 'A' : ch >= 'a' && ch <= 'z' ? ch - 'a' + 26 : ch >= '0' && ch <= '9' ? ch - '0' + 52 : ch == '+' ? 62 : ch == '/' ? 63 : -1;
        if (v < 0) continue;
        acc = (acc << 6 | uint32_t(v)) & 0xFFFFFF, bits += 6;
        if (bits >= 8) bits -= 8, out.push_back(uint8_t(acc >> bits));
      }
      return out;
    }
    std::string name;
    for (size_t k = 0; k < uri.size(); ++k) {
      if (uri[k] == '%' && k + 2 < uri.size()) name += char(std::strtol(uri.substr(k + 1, 2).c_str(), nullptr, 16)), k += 2;
      else name += uri[k];
    }
    // Only files next to it: a mesh has no business anywhere else on the disk.
    const std::string folder = qv::parentPath(qv::absolutePath(path_)), at = qv::joinPath(folder, name);
    if (qv::isAbsolute(name) || !qv::isInside(at, folder)) bad("its data file “" + qv::fileName(name) + "” isn't next to it");
    std::string err;
    const auto f = qv::MappedFile::open(at, err);
    if (!f) bad("its data file “" + name + "” is missing. Keep it next to the .gltf file, or export a .glb");
    return {f->data, f->data + f->size};
  }

  // The numbers of an accessor. Whole numbers also go to `whole`.
  std::vector<float> numbers(int index, int width, std::vector<uint32_t>* whole = nullptr) const {
    if (index < 0 || size_t(index) >= json_["accessors"].size()) bad("part of its data is missing");
    const Json& a = json_["accessors"][size_t(index)];
    const std::string type = a["type"].string("");
    const int w = type == "SCALAR" ? 1 : type == "VEC2" ? 2 : type == "VEC3" ? 3 : type == "VEC4" ? 4 : type == "MAT4" ? 16 : 0;
    const double count = a["count"].number(-1);
    if (w != width || !(count >= 0 && count < 2e8)) bad("part of its data is damaged");
    const size_t n = size_t(count);
    const bool norm = a["normalized"].boolean();
    const int ct = a["componentType"].integer(0);
    if (whole) whole->assign(n * size_t(w), 0);
    std::vector<float> out(whole ? 0 : n * size_t(w), 0.0f);
    auto put = [&](const Json& viewIndex, double offset, int comp, int per, size_t items, bool strides, const auto& store) {
      const int size = comp == 5120 || comp == 5121 ? 1 : comp == 5122 || comp == 5123 ? 2 : comp == 5125 || comp == 5126 ? 4 : 0;
      const Json& v = json_["bufferViews"][size_t(std::max(0, viewIndex.integer(-1)))];
      const size_t b = size_t(std::max(0, v["buffer"].integer(-1)));
      const double from = v["byteOffset"].number(0) + offset, given = v["byteStride"].number(0);
      const double stride = strides && given > 0 ? given : double(size * per);
      if (!size || b >= buffers_.size() || !(from >= 0) || from + (items ? stride * double(items - 1) + size * per : 0) > double(buffers_[b].size()))
        bad("part of its data is missing");
      const uint8_t* p = buffers_[b].data() + size_t(from);
      for (size_t i = 0; i < items; ++i, p += size_t(stride))
        for (int k = 0; k < per; ++k) store(i, k, p + k * size);
    };
    auto value = [&](const uint8_t* p, int comp, double& d) {
      auto as = [&]<class T>(T x) { std::memcpy(&x, p, sizeof x); return double(x); };
      switch (comp) {
        case 5120: d = as(int8_t()); if (norm) d = std::max(d / 127, -1.0); break;
        case 5121: d = as(uint8_t()); if (norm) d /= 255; break;
        case 5122: d = as(int16_t()); if (norm) d = std::max(d / 32767, -1.0); break;
        case 5123: d = as(uint16_t()); if (norm) d /= 65535; break;
        case 5125: d = as(uint32_t()); break;
        default: d = as(float()); break;
      }
    };
    auto keep = [&](size_t at, double d) {
      if (whole) (*whole)[at] = d >= 0 && d < 4294967295.0 ? uint32_t(d) : UINT32_MAX;
      else out[at] = float(d);
    };
    if (a.has("bufferView"))
      put(a["bufferView"], a["byteOffset"].number(0), ct, w, n, true, [&](size_t i, int k, const uint8_t* p) {
        double d;
        value(p, ct, d), keep(i * size_t(w) + size_t(k), d);
      });
    if (const Json& s = a["sparse"]; s.isObject()) {
      const size_t m = size_t(std::clamp(s["count"].number(0), 0.0, count));
      std::vector<size_t> at(m);
      const int it = s["indices"]["componentType"].integer(0);
      put(s["indices"]["bufferView"], s["indices"]["byteOffset"].number(0), it, 1, m, false, [&](size_t i, int, const uint8_t* p) {
        double d;
        auto as = [&]<class T>(T x) { std::memcpy(&x, p, sizeof x); return double(x); };
        d = it == 5121 ? as(uint8_t()) : it == 5123 ? as(uint16_t()) : as(uint32_t());
        if (d >= count) bad("part of its data is damaged");
        at[i] = size_t(d);
      });
      put(s["values"]["bufferView"], s["values"]["byteOffset"].number(0), ct, w, m, false, [&](size_t i, int k, const uint8_t* p) {
        double d;
        value(p, ct, d), keep(at[i] * size_t(w) + size_t(k), d);
      });
    }
    return out;
  }
  std::vector<Vec3f> vectors(int index) const {
    const auto v = numbers(index, 3);
    std::vector<Vec3f> out(v.size() / 3);
    if (!out.empty()) std::memcpy(static_cast<void*>(out.data()), v.data(), out.size() * 12);
    return out;
  }

  // The movements of the first animation.
  void loadAnimation(const Json& a, double& last) {
    for (const Json& c : a["channels"].items()) {
      const int n = c["target"]["node"].integer(-1);
      const std::string what = c["target"]["path"].string("");
      const Json& s = a["samplers"][size_t(std::max(0, c["sampler"].integer(-1)))];
      if (n < 0 || size_t(n) >= rest_.size() || !s.isObject()) continue;
      Channel k;
      k.node = n;
      k.what = what == "translation" ? 't' : what == "rotation" ? 'r' : what == "scale" ? 's' : what == "weights" ? 'w' : 0;
      if (!k.what) continue;
      k.step = s["interpolation"].string("") == "STEP", k.cubic = s["interpolation"].string("") == "CUBICSPLINE";
      k.times = numbers(s["input"].integer(-1), 1);
      k.values = numbers(s["output"].integer(-1), k.what == 'r' ? 4 : k.what == 'w' ? 1 : 3);
      if (k.times.empty()) continue;
      const size_t each = k.values.size() / (k.times.size() * (k.cubic ? 3 : 1));
      k.width = int(each);
      if (!each || (k.what == 'r' && each != 4) || ((k.what == 't' || k.what == 's') && each != 3)) bad("an animation is damaged");
      if (!std::is_sorted(k.times.begin(), k.times.end())) bad("an animation is damaged");
      first_ = std::min(first_, double(k.times.front())), last = std::max(last, double(k.times.back()));
      channels_.push_back(std::move(k));
    }
  }

  // One movement at a time: jump, straight, or a smooth curve.
  static void sample(const Channel& c, double time, std::vector<Pose>& pose, std::vector<std::vector<float>>& weights) {
    const auto& T = c.times;
    size_t i = size_t(std::upper_bound(T.begin(), T.end(), float(time)) - T.begin());
    i = i ? i - 1 : 0;
    const size_t j = std::min(i + 1, T.size() - 1), W = size_t(c.width);
    const float dt = T[j] - T[i];
    float u = dt > 0 ? std::clamp(float((time - T[i]) / dt), 0.0f, 1.0f) : 0.0f;
    if (c.step) u = 0;
    std::vector<float> v(W);
    const float* V = c.values.data();
    if (c.cubic) {
      const float u2 = u * u, u3 = u2 * u;
      for (size_t k = 0; k < W; ++k)
        v[k] = (2 * u3 - 3 * u2 + 1) * V[(i * 3 + 1) * W + k] + dt * (u3 - 2 * u2 + u) * V[(i * 3 + 2) * W + k] +
               (-2 * u3 + 3 * u2) * V[(j * 3 + 1) * W + k] + dt * (u3 - u2) * V[(j * 3) * W + k];
    } else {
      const float *a = V + i * W, *b = V + j * W;
      float wa = 1 - u, wb = u;
      if (c.what == 'r') {
        float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
        const float sign = d < 0 ? -1.0f : 1.0f;
        d = std::min(std::fabs(d), 1.0f);
        if (d < 0.9995f) {
          const float th = std::acos(d), s = std::sin(th);
          wa = std::sin((1 - u) * th) / s, wb = std::sin(u * th) / s;
        }
        wb *= sign;
      }
      for (size_t k = 0; k < W; ++k) v[k] = a[k] * wa + b[k] * wb;
    }
    Pose& p = pose[size_t(c.node)];
    if (c.what == 't') std::copy_n(v.data(), 3, p.t);
    else if (c.what == 's') std::copy_n(v.data(), 3, p.s);
    else if (c.what == 'r') {
      const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2] + v[3] * v[3]);
      for (int k = 0; k < 4; ++k) p.r[k] = l > 0 ? v[size_t(k)] / l : k == 3;
    } else weights[size_t(c.node)] = v;
  }

  std::string path_;
  Json json_;
  std::vector<uint8_t> inside_;
  std::vector<std::vector<uint8_t>> buffers_;
  std::vector<Pose> rest_;
  std::vector<int> parent_, order_;
  std::vector<Part> parts_;
  std::vector<Skin> skins_;
  std::vector<Channel> channels_;
  double first_ = 0;
  bool mapped_ = true;  // every part has a UV map
};

}  // namespace

std::shared_ptr<MeshSource> openGltf(const std::string& path) { return std::make_shared<Gltf>(path); }

}  // namespace mb
