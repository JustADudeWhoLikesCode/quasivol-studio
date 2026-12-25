// Reads OBJ, STL, PLY and the app's own mesh files, one by one or as numbered frames, and refuses
// damaged ones.
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include "../platform/platform.h"
#include "../platform/posix.h"
#include "mesh.h"

namespace mb {
namespace {

[[noreturn]] void fail(const std::string& path, const std::string& why) { throw std::runtime_error(qv::fileName(path) + ": " + why); }
constexpr size_t kMost = 200000000;  // points or corners; a larger number means a damaged file

// Joins points at the same place, for formats that repeat them in every triangle.
void weld(Mesh& m) {
  struct Key {
    uint32_t a, b, c;
    bool operator==(const Key&) const = default;
  };
  struct Hash {
    size_t operator()(const Key& k) const { return (k.a * 0x9E3779B97F4A7C15ull) ^ (k.b * 0xC2B2AE3D27D4EB4Full) ^ (k.c * 0x165667B19E3779F9ull); }
  };
  std::unordered_map<Key, uint32_t, Hash> at;
  at.reserve(m.points.size());
  std::vector<Vec3f> out;
  std::vector<uint32_t> to(m.points.size());
  for (size_t i = 0; i < m.points.size(); ++i) {
    Vec3f p = m.points[i];
    for (int a = 0; a < 3; ++a) p[a] += 0.0f;  // -0 and 0 are the same place
    Key k;
    std::memcpy(&k, &p, sizeof k);
    const auto [it, fresh] = at.emplace(k, uint32_t(out.size()));
    if (fresh) out.push_back(p);
    to[i] = it->second;
  }
  for (auto& c : m.corners) c = to[c];
  m.points = std::move(out);
}

void check(const std::string& path, Mesh& m) {
  for (const auto& p : m.points)
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) fail(path, "a point has no valid position");
  for (uint32_t c : m.corners)
    if (c >= m.points.size()) fail(path, "a face uses a point that doesn't exist");
  if (m.corners.empty()) fail(path, "it has no faces");
}

struct File {
  std::shared_ptr<qv::MappedFile> map;
  const char *p, *end;
  explicit File(const std::string& path) {
    std::string err;
    map = qv::MappedFile::open(path, err);
    if (!map) fail(path, err.empty() ? "it can't be opened" : err);
    p = reinterpret_cast<const char*>(map->data), end = p + map->size;
  }
};

// Reads a decimal number. Not every C++ library has from_chars for them yet.
const char* decimal(const char* p, const char* end, double& out) {
  const char* const from = p;
  bool minus = false;
  if (p < end && (*p == '-' || *p == '+')) minus = *p++ == '-';
  double v = 0;
  int digits = 0, scale = 0;
  for (; p < end && *p >= '0' && *p <= '9'; ++p, ++digits) v = v * 10 + (*p - '0');
  if (p < end && *p == '.')
    for (++p; p < end && *p >= '0' && *p <= '9'; ++p, ++digits)
      if (scale > -30) v = v * 10 + (*p - '0'), --scale;
  if (!digits) return from;
  if (p + 1 < end && (*p == 'e' || *p == 'E')) {
    int e = 0;
    const char* q = p + 1;
    if (*q == '+') ++q;
    const auto r = std::from_chars(q, end, e);
    if (r.ec == std::errc()) p = r.ptr, scale += std::clamp(e, -400, 400);
  }
  if (scale) v *= std::pow(10.0, scale);
  out = minus ? -v : v;
  return p;
}

// ---- OBJ
struct Cursor {
  const char *p, *end;
  void blanks() { while (p < end && (*p == ' ' || *p == '\t')) ++p; }
  void line() {
    while (p < end && *p != '\n') ++p;
    if (p < end) ++p;
  }
  bool number(float& v) {
    blanks();
    double d = 0;
    const char* q = decimal(p, end, d);
    if (q == p) return false;
    p = q, v = float(d);
    return true;
  }
  bool integer(long long& v) {
    const auto r = std::from_chars(p, end, v);
    if (r.ec != std::errc()) return false;
    p = r.ptr;
    return true;
  }
};

// Wavefront OBJ: points, texture places and faces with any number of corners.
Mesh readObj(const std::string& path) {
  File f(path);
  Mesh m;
  std::vector<uint32_t> face;
  std::vector<float> uv;
  std::vector<long long> faceUv;
  bool mapped = true;  // every corner has a place in the UV map
  for (Cursor c{f.p, f.end}; c.p < c.end; c.line()) {
    c.blanks();
    if (c.end - c.p > 2 && c.p[0] == 'v' && c.p[1] == 't' && (c.p[2] == ' ' || c.p[2] == '\t')) {
      c.p += 2;
      float u = 0, v = 0;
      if (c.number(u)) c.number(v);
      uv.push_back(u), uv.push_back(v);
      continue;
    }
    if (c.end - c.p < 2 || (c.p[1] != ' ' && c.p[1] != '\t')) continue;
    const char what = *c.p++;
    if (what == 'v') {
      Vec3f v;
      if (!c.number(v.x) || !c.number(v.y) || !c.number(v.z)) fail(path, "a point has no valid position");
      m.points.push_back(v);
    } else if (what == 'f') {
      face.clear(), faceUv.clear();
      for (;;) {
        // A line can go on after a backslash.
        for (c.blanks(); c.p < c.end && *c.p == '\\'; c.blanks()) c.line();
        long long i;
        if (!c.integer(i)) break;
        const long long at = i > 0 ? i - 1 : (long long)m.points.size() + i;
        if (at < 0 || at >= (long long)m.points.size()) fail(path, "a face uses a point that doesn't exist");
        face.push_back(uint32_t(at));
        long long t = 0;
        if (c.p < c.end && *c.p == '/') ++c.p, c.integer(t);
        faceUv.push_back(t > 0 ? t - 1 : t < 0 ? (long long)(uv.size() / 2) + t : -1);
        while (c.p < c.end && !std::isspace(uint8_t(*c.p))) ++c.p;  // the number of the normal
      }
      for (size_t k = 2; k < face.size(); ++k) {
        m.corners.insert(m.corners.end(), {face[0], face[k - 1], face[k]});
        for (const long long t : {faceUv[0], faceUv[k - 1], faceUv[k]}) {
          if (t < 0 || size_t(t) * 2 + 1 >= uv.size()) mapped = false;
          if (mapped) m.uv.push_back(uv[size_t(t) * 2]), m.uv.push_back(uv[size_t(t) * 2 + 1]);
        }
      }
    }
  }
  if (!mapped) m.uv.clear();
  check(path, m);
  return m;
}

// ---- STL. `joined` says whether points are shared; triangles stay in the file's order.
Mesh readStl(const std::string& path) {
  File f(path);
  Mesh m;
  const size_t n = size_t(f.end - f.p);
  uint32_t count = 0;
  if (n >= 84) std::memcpy(&count, f.p + 80, 4);
  if (n >= 84 && n >= 84 + uint64_t(count) * 50 && count > 0) {
    m.points.resize(size_t(count) * 3);
    for (size_t t = 0; t < count; ++t) std::memcpy(&m.points[t * 3], f.p + 84 + t * 50 + 12, 36);
  } else {
    for (Cursor c{f.p, f.end}; c.p < c.end; c.line()) {
      c.blanks();
      if (c.end - c.p < 7 || std::strncmp(c.p, "vertex", 6)) continue;
      c.p += 6;
      Vec3f v;
      if (!c.number(v.x) || !c.number(v.y) || !c.number(v.z)) fail(path, "a point has no valid position");
      m.points.push_back(v);
    }
    m.points.resize(m.points.size() / 3 * 3);
  }
  m.corners.resize(m.points.size());
  for (size_t i = 0; i < m.corners.size(); ++i) m.corners[i] = uint32_t(i);
  check(path, m);
  return m;
}

// ---- PLY
struct PlyType {
  int size;
  char kind;  // i, u, f
};
PlyType plyType(const std::string& s) {
  if (s == "char" || s == "int8") return {1, 'i'};
  if (s == "uchar" || s == "uint8") return {1, 'u'};
  if (s == "short" || s == "int16") return {2, 'i'};
  if (s == "ushort" || s == "uint16") return {2, 'u'};
  if (s == "int" || s == "int32") return {4, 'i'};
  if (s == "uint" || s == "uint32") return {4, 'u'};
  if (s == "float" || s == "float32") return {4, 'f'};
  if (s == "double" || s == "float64") return {8, 'f'};
  return {0, 0};
}
double plyNumber(const uint8_t* p, PlyType t, bool swap) {
  uint8_t b[8] = {};
  for (int i = 0; i < t.size; ++i) b[i] = p[swap ? t.size - 1 - i : i];
  auto as = [&]<class T>(T v) { std::memcpy(&v, b, sizeof v); return double(v); };
  if (t.kind == 'f') return t.size == 4 ? as(float()) : as(double());
  if (t.kind == 'i') return t.size == 1 ? as(int8_t()) : t.size == 2 ? as(int16_t()) : as(int32_t());
  return t.size == 1 ? as(uint8_t()) : t.size == 2 ? as(uint16_t()) : as(uint32_t());
}

// PLY, as text or binary, with any order of values.
Mesh readPly(const std::string& path) {
  File f(path);
  struct Property {
    std::string name;
    PlyType type, count{0, 0};  // count: for lists
  };
  struct Element {
    std::string name;
    size_t n = 0;
    std::vector<Property> props;
  };
  std::vector<Element> elements;
  std::string format;
  Cursor c{f.p, f.end};
  bool first = true, done = false;
  while (c.p < c.end && !done) {
    const char* from = c.p;
    c.line();
    std::vector<std::string> w;
    for (const char* q = from; q < c.p;) {
      while (q < c.p && std::isspace(uint8_t(*q))) ++q;
      const char* b = q;
      while (q < c.p && !std::isspace(uint8_t(*q))) ++q;
      if (q > b) w.emplace_back(b, q);
    }
    if (first && (w.empty() || w[0] != "ply")) fail(path, "it isn't a PLY file");
    first = false;
    if (w.empty()) continue;
    if (w[0] == "format" && w.size() > 1) format = w[1];
    else if (w[0] == "element" && w.size() > 2) {
      const double n = std::strtod(w[2].c_str(), nullptr);
      if (!(n >= 0 && n < double(kMost))) fail(path, "its header is damaged");
      elements.push_back({w[1], size_t(n), {}});
    } else if (w[0] == "property" && !elements.empty()) {
      Property p;
      if (w.size() > 4 && w[1] == "list") p.count = plyType(w[2]), p.type = plyType(w[3]), p.name = w[4];
      else if (w.size() > 2) p.type = plyType(w[1]), p.name = w[2];
      if (!p.type.size || (w[1] == "list" && !p.count.size)) fail(path, "its header is damaged");
      elements.back().props.push_back(p);
    } else if (w[0] == "end_header") done = true;
  }
  const bool ascii = format == "ascii", big = format == "binary_big_endian";
  if (!done || (!ascii && !big && format != "binary_little_endian")) fail(path, "its header is damaged");
  auto next = [&](PlyType t) -> double {
    if (ascii) {
      while (c.p < c.end && std::isspace(uint8_t(*c.p))) ++c.p;
      double v = 0;
      const char* q = decimal(c.p, c.end, v);
      if (q == c.p) fail(path, "it ends too early");
      c.p = q;
      return v;
    }
    if (c.end - c.p < t.size) fail(path, "it ends too early");
    const double v = plyNumber(reinterpret_cast<const uint8_t*>(c.p), t, big);
    c.p += t.size;
    return v;
  };
  Mesh m;
  std::vector<uint32_t> face;
  std::vector<float> uv;  // two per point
  for (const auto& e : elements) {
    const bool points = e.name == "vertex", faces = e.name == "face";
    if (points) m.points.reserve(std::min<size_t>(e.n, size_t(c.end - c.p)));
    for (size_t i = 0; i < e.n; ++i) {
      Vec3f v;
      float place[2] = {0, 0};
      int found = 0;
      for (const auto& p : e.props) {
        if (!p.count.size) {
          const double x = next(p.type);
          if (points && p.name.size() == 1 && p.name[0] >= 'x' && p.name[0] <= 'z') v[p.name[0] - 'x'] = float(x);
          if (points && (p.name == "s" || p.name == "u" || p.name == "texture_u")) place[0] = float(x), found |= 1;
          if (points && (p.name == "t" || p.name == "v" || p.name == "texture_v")) place[1] = float(x), found |= 2;
          continue;
        }
        const double k = next(p.count);
        if (!(k >= 0 && k < 1e6)) fail(path, "a face is damaged");
        const bool corners = faces && (p.name == "vertex_indices" || p.name == "vertex_index");
        if (corners) face.clear();
        for (int j = 0; j < int(k); ++j) {
          const double x = next(p.type);
          if (corners) face.push_back(x >= 0 && x < double(kMost) ? uint32_t(x) : UINT32_MAX);
        }
        if (corners)
          for (size_t j = 2; j < face.size(); ++j) m.corners.insert(m.corners.end(), {face[0], face[j - 1], face[j]});
      }
      if (points) m.points.push_back(v);
      if (points && found == 3) uv.push_back(place[0]), uv.push_back(place[1]);
      if (e.props.empty()) break;
    }
  }
  check(path, m);
  if (uv.size() == m.points.size() * 2)
    for (const uint32_t c : m.corners) m.uv.push_back(uv[size_t(c) * 2]), m.uv.push_back(uv[size_t(c) * 2 + 1]);
  return m;
}

Mesh readOne(const std::string& path) {
  const std::string e = qv::fileExt(path);
  return e == "obj" ? readObj(path) : e == "stl" ? readStl(path) : readPly(path);
}

Mesh blend(const Mesh& a, const Mesh& b, float u) {
  Mesh m = a;
  for (size_t i = 0; i < m.points.size(); ++i) m.points[i] = a.points[i] * (1 - u) + b.points[i] * u;
  return m;
}

std::vector<std::string> filesIn(const std::string& dir) {
  std::vector<std::string> out;
  std::error_code ec;
  for (const auto& e : std::filesystem::directory_iterator(std::filesystem::path(reinterpret_cast<const char8_t*>(dir.empty() ? "." : dir.c_str())), ec)) {
    const auto s = e.path().filename().u8string();
    out.emplace_back(reinterpret_cast<const char*>(s.c_str()));
  }
  return out;
}

// name_0001.obj -> all files name_<number>.obj next to it, in order.
std::vector<std::string> sequence(const std::string& path) {
  const std::string stem = qv::fileStem(path), ext = qv::fileExt(path), dir = qv::parentPath(path);
  size_t d = stem.size();
  while (d > 0 && std::isdigit(uint8_t(stem[d - 1]))) --d;
  if (d == stem.size()) return {path};
  const std::string head = stem.substr(0, d);
  std::vector<std::pair<unsigned long long, std::string>> found;
  for (const auto& f : filesIn(dir)) {
    if (qv::fileExt(f) != ext) continue;
    const std::string s = qv::fileStem(f);
    if (s.size() <= d || s.size() > d + 12 || s.compare(0, d, head) || !std::all_of(s.begin() + long(d), s.end(), [](char c) { return std::isdigit(uint8_t(c)); })) continue;
    found.emplace_back(std::stoull(s.substr(d)), qv::joinPath(dir, f));
  }
  std::sort(found.begin(), found.end());
  // "model2.obj" next to "model7.obj" are two models, not an animation: the numbers must follow each other.
  if (found.size() < 2) return {path};
  const auto step = found[1].first - found[0].first;
  for (size_t i = 1; i < found.size(); ++i)
    if (found[i].first - found[i - 1].first != step) return {path};
  if (step > 10 || (found.size() == 2 && stem.size() - d < 3)) return {path};
  std::vector<std::string> out;
  for (auto& f : found) out.push_back(f.second);
  return out;
}

// One file, or one per frame.
class Files final : public MeshSource {
 public:
  explicit Files(const std::string& path) : files_(sequence(path)) {
    const std::string e = qv::fileExt(path);
    kind = e == "obj" ? "OBJ" : e == "stl" ? "STL" : "PLY";
    yUp = e == "obj";
    soup_ = e == "stl";
    frames = int(files_.size());
    first_ = readOne(files_[0]);
    if (frames > 1) {
      // The first, middle and last frame tell whether the points stay the same ones.
      for (const size_t i : {files_.size() / 2, files_.size() - 1}) matched = matched && same(readOne(files_[i]));
    }
    if (soup_ && (frames == 1 || !matched)) weld(first_);
  }
  Mesh at(double f) const override {
    f = std::clamp(f, 0.0, double(frames - 1));
    const int a = int(f);
    const float u = float(f - a);
    const auto A = load(a);
    if (u < 1e-4f || !matched) return !matched && u >= 0.5f ? *load(a + 1) : *A;
    return blend(*A, *load(a + 1), u);
  }

 private:
  bool same(const Mesh& m) const { return m.points.size() == first_.points.size() && m.corners == first_.corners; }
  // A few frames stay in memory, because neighbours are often needed again.
  std::shared_ptr<const Mesh> load(int i) const {
    {
      std::lock_guard<std::mutex> l(m_);
      for (const auto& c : cache_)
        if (c.first == i) return c.second;
    }
    auto m = std::make_shared<Mesh>(i == 0 ? first_ : readOne(files_[size_t(i)]));
    if (i > 0 && matched && !same(*m)) fail(files_[size_t(i)], "it has other points than the first file of the animation");
    if (i > 0 && soup_ && !matched) weld(*m);
    std::lock_guard<std::mutex> l(m_);
    cache_.emplace_back(i, m);
    if (cache_.size() > 3) cache_.erase(cache_.begin());
    return m;
  }
  std::vector<std::string> files_;
  Mesh first_;
  bool soup_ = false;
  mutable std::mutex m_;
  mutable std::vector<std::pair<int, std::shared_ptr<const Mesh>>> cache_;
};

// ---- .qvmesh: "QVMESH1\n", fps (f64), frames (u32), kind (u32), then per frame:
// points (u32), triangles (u32; 0 when they are those of the frame before), positions (f32), corners (u32).
// Kind 0: other points in every frame, 1: always the same ones, 2: others, but followed by a guide:
// points (u32), triangles (u32), corners (u32), and its positions (f32) for every frame.
// At the end there may be a UV map: "UVS1", triangles (u32) of the first frame, and two f32 for each of their corners.
class Baked final : public MeshSource {
 public:
  // The app's own file, which Blender's meshes are saved in: all frames, one after the other.
  explicit Baked(const std::string& path) : path_(path), f_(path) {
    const char* p = f_.p;
    auto left = [&] { return uint64_t(f_.end - p); };
    if (left() < 24 || std::memcmp(p, "QVMESH1\n", 8)) fail(path, "it isn't a mesh this app wrote");
    uint32_t n = 0, same = 0;
    std::memcpy(&fps, p + 8, 8), std::memcpy(&n, p + 16, 4), std::memcpy(&same, p + 20, 4);
    p += 24;
    if (!n || n > 1000000 || !(fps > 0)) fail(path, "it is damaged");
    const char* corners = nullptr;
    uint32_t tris = 0;
    for (uint32_t i = 0; i < n; ++i) {
      uint32_t k[2];
      if (left() < 8) fail(path, "it ends too early");
      std::memcpy(k, p, 8), p += 8;
      const uint64_t a = uint64_t(k[0]) * 12, b = uint64_t(k[1]) * 12;
      if (left() < a + b) fail(path, "it ends too early");
      if (k[1]) corners = p + a, tris = k[1];
      if (!corners) fail(path, "it has no faces");
      if (same == 1 && i && (k[0] != at_[0].n || k[1])) fail(path, "it is damaged");
      at_.push_back({p, corners, k[0], tris});
      p += a + b;
    }
    frames = int(n), matched = same == 1, kind = "Blender";
    if (same == 2) {
      uint32_t k[2];
      if (left() < 8) fail(path, "it ends too early");
      std::memcpy(k, p, 8), p += 8;
      const uint64_t b = uint64_t(k[1]) * 12, a = uint64_t(k[0]) * 12;
      if (left() < b + a * n) fail(path, "it ends too early");
      guide_ = {p + b, p, k[0], k[1]};
      guided = true;
      p += b + a * n;
    }
    if (left() >= 8 && !std::memcmp(p, "UVS1", 4)) {
      uint32_t k = 0;
      std::memcpy(&k, p + 4, 4), p += 8;
      if (k == at_[0].tris && left() >= uint64_t(k) * 24) uv_ = p;
    }
  }
  Mesh guide(double f) const override {
    f = std::clamp(f, 0.0, double(frames - 1));
    Frame r = guide_;
    r.points += size_t(std::lround(f)) * r.n * 12;
    return get(r);
  }
  Mesh at(double f) const override {
    f = std::clamp(f, 0.0, double(frames - 1));
    const int a = int(f);
    const float u = float(f - a);
    if (u < 1e-4f) return get(at_[size_t(a)], matched || a == 0);
    if (!matched) return get(at_[size_t(std::lround(f))]);
    const Mesh A = get(at_[size_t(a)], true), B = get(at_[size_t(a) + 1]);
    if (A.points.size() != B.points.size()) return A;
    return blend(A, B, u);
  }

 private:
  struct Frame {
    const char *points = nullptr, *corners = nullptr;
    uint32_t n = 0, tris = 0;
  };
  Mesh get(const Frame& r, bool mapped = false) const {
    Mesh m;
    m.points.resize(r.n), m.corners.resize(size_t(r.tris) * 3);
    std::memcpy(m.points.data(), r.points, size_t(r.n) * 12);
    std::memcpy(m.corners.data(), r.corners, size_t(r.tris) * 12);
    if (mapped && uv_) m.uv.resize(size_t(r.tris) * 6), std::memcpy(m.uv.data(), uv_, size_t(r.tris) * 24);
    check(path_, m);
    return m;
  }
  std::string path_;
  File f_;
  std::vector<Frame> at_;
  Frame guide_{};
  const char* uv_ = nullptr;
};

}  // namespace

// Writes that file.
void writeMesh(const MeshSource& s, const std::string& path, bool turn) {
  struct Out {
    FILE* f;
    ~Out() { if (f) std::fclose(f); }
  } o{px::openFile(path.c_str(), "wb")};
  bool ok = o.f != nullptr;
  auto put = [&](const void* p, size_t n) { ok = ok && (n == 0 || std::fwrite(p, 1, n, o.f) == n); };
  auto number = [&](size_t n) { const uint32_t v = uint32_t(n); put(&v, 4); };
  auto points = [&](Mesh& m) {
    if (turn && s.yUp)
      for (Vec3f& p : m.points) p = {p.x, -p.z, p.y};
    put(m.points.data(), m.points.size() * 12);
  };
  std::vector<float> uv;
  put("QVMESH1\n", 8), put(&s.fps, 8), number(size_t(s.frames)), number(s.matched ? 1 : s.guided ? 2 : 0);
  for (int i = 0; i < s.frames && ok; ++i) {
    Mesh m = s.at(i);
    const bool again = i > 0 && s.matched;
    number(m.points.size()), number(again ? 0 : m.triangles());
    points(m);
    if (!again) put(m.corners.data(), m.corners.size() * 4);
    if (i == 0 && m.uv.size() == m.corners.size() * 2) uv = std::move(m.uv);
  }
  if (!s.matched && s.guided) {
    Mesh g = s.guide(0);
    number(g.points.size()), number(g.triangles()), put(g.corners.data(), g.corners.size() * 4);
    for (int i = 0; i < s.frames && ok; ++i) g = s.guide(i), points(g);
  }
  if (!uv.empty()) put("UVS1", 4), number(uv.size() / 6), put(uv.data(), uv.size() * 4);
  if (ok) ok = std::fflush(o.f) == 0;
  if (!ok) throw std::runtime_error("The mesh can't be written to " + qv::fileName(path) + ".");
}

bool readsDirectly(const std::string& path) {
  const std::string e = qv::fileExt(path);
  return e == "obj" || e == "stl" || e == "ply" || e == "gltf" || e == "glb" || e == "qvmesh";
}
bool readsWithBlender(const std::string& path) {
  const std::string e = qv::fileExt(path);
  return e == "blend" || e == "fbx" || e == "abc" || e == "usd" || e == "usda" || e == "usdc" || e == "usdz" || e == "dae";
}

std::shared_ptr<MeshSource> MeshSource::open(const std::string& path) {
  if (!qv::exists(path)) fail(path, "the file isn't there");
  const std::string e = qv::fileExt(path);
  if (e == "qvmesh") return std::make_shared<Baked>(path);
  if (e == "gltf" || e == "glb") return openGltf(path);
  if (e == "obj" || e == "stl" || e == "ply") return std::make_shared<Files>(path);
  if (readsWithBlender(path)) fail(path, "Blender has to read it first. Add it on the Fractal page, or use: quasivol mesh");
  fail(path, "this kind of file can't be read. Use OBJ, STL, PLY, glTF, FBX, Alembic, USD, Collada or .blend");
}

}  // namespace mb
