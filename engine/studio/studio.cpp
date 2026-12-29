// Answers every request of the page: opens files, starts jobs, runs the live view, and remembers
// settings.
#include "studio.h"
#include "headless.h"

#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <random>
#include <system_error>
#include <thread>

#ifndef _WIN32
#include <glob.h>
#endif

#include "../bake/params.h"
#include "../bake/zipper.h"
#include "../platform/posix.h"
#include "../render/nodes.h"
#include "http.h"
#include "jobs.h"
#include "live_view.h"
#include "../mesh/mesh.h"
#include "../mesh/surface.h"
#include "../volume/source.h"
#include "../volume/vt_core.h"
#include "meshes.h"
#include "project.h"
#include "render_job.h"
#include "video.h"
#include "../version.h"
#include "../platform/platform.h"

namespace qv {

namespace {
std::filesystem::path fsPath(const std::string& p) { return std::filesystem::path(reinterpret_cast<const char8_t*>(p.c_str())); }
std::string utf8(const std::filesystem::path& p) {
  const auto s = p.generic_u8string();
  return {reinterpret_cast<const char*>(s.data()), s.size()};
}
std::string hashText(const std::string& s) {
  uint64_t h = 1469598103934665603ull;
  for (const char c : s) h = (h ^ uint8_t(c)) * 1099511628211ull;
  char b[24];
  std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(h));
  return b;
}
std::string randomHex(int n) {
  std::random_device d;
  std::string s;
  while (int(s.size()) < n) s += "0123456789abcdef"[d() % 16];
  return s;
}
std::string decode64(const std::string& s) {
  std::string out;
  uint32_t v = 0;
  int bits = 0;
  for (const char c : s) {
    const char* set = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const char* at = c ? std::strchr(set, c) : nullptr;
    if (!at) continue;
    v = v << 6 | uint32_t(at - set), bits += 6;
    if (bits >= 8) bits -= 8, out += char(v >> bits & 255);
  }
  return out;
}
const char* mimeOf(const std::string& ext) {
  static const std::map<std::string, const char*> m = {{"html", "text/html; charset=utf-8"}, {"js", "text/javascript; charset=utf-8"}, {"css", "text/css; charset=utf-8"},
                                                       {"svg", "image/svg+xml"}, {"png", "image/png"}, {"jpg", "image/jpeg"}, {"json", "application/json"}, {"ttf", "font/ttf"}, {"ico", "image/x-icon"}};
  const auto i = m.find(ext);
  return i == m.end() ? "application/octet-stream" : i->second;
}
struct Dir {
  std::vector<std::string> dirs, files;
};
// What is in a folder, for the app's own file window.
Dir listDir(const std::string& path) {
  Dir d;
  std::error_code ec;
  for (std::filesystem::directory_iterator i(fsPath(path), std::filesystem::directory_options::skip_permission_denied, ec), end; !ec && i != end; i.increment(ec)) {
    const std::string n = utf8(i->path().filename());
    if (n.empty() || n[0] == '.') continue;
    std::error_code e2;
    (i->is_directory(e2) ? d.dirs : d.files).push_back(n);
  }
  auto less = [](const std::string& a, const std::string& b) {
    return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return std::tolower(uint8_t(x)) < std::tolower(uint8_t(y)); });
  };
  std::sort(d.dirs.begin(), d.dirs.end(), less);
  std::sort(d.files.begin(), d.files.end(), less);
  return d;
}
Json strings(const std::vector<std::string>& v) {
  Json a = Json::array();
  for (const auto& s : v) a.push(s);
  return a;
}

// Everything the page can ask for. Each request is a function with JSON in and out.
class Studio {
 public:
  Studio() : jobs_(events_) {
    Json s;
    std::string err;
    if (Json::parse(readText(settingsPath()), s, err) && s.isObject()) settings_ = s;
    kept_ = settings_;
    for (const char* v : kToolVariables) toolsBefore_[v] = env(v);
    useTools();
    live_.onStatus = [this](Json j) { events_.post("live", std::move(j)); };
    live_.onBounds = [this](Json j) { events_.post("bounds", std::move(j)); };
    live_.setDevice(settings_["device"].string("auto"), settings_["threads"].integer());
    // Renders get the whole graphics card and its memory.
    jobs_.onChange = [this] { live_.setPaused(jobs_.busy("render") || jobs_.busy("estimate")); };
  }
  std::string token = randomHex(32);
  std::string openFirst;
  std::mutex firstM;

  // Checks the key, then sends files of the page or answers a request.
  HttpResponse handle(const HttpRequest& q) {
    lastRequest = now();
    if (q.path.rfind("/api/", 0) != 0) return page(q);
    HttpResponse r;
    // Other programs and web pages don't know the token.
    if (q.header("x-token") != token) {
      r.status = 403, r.body = "{\"error\":\"This page belongs to an earlier session. Open QuasiVol Studio again.\"}";
      return r;
    }
    try {
      if (q.path == "/api/frame") return frame(q);
      if (q.path == "/api/preview") return previewImage(q);
      if (q.path == "/api/picture") return finishedPicture(q);
      Json in = Json::object();
      std::string err;
      if (!q.body.empty() && !Json::parse(q.body, in, err)) throw Error("Unreadable request.");
      if (q.path == "/api/surface") return surface(in);
      r.body = answer(q.path.substr(5), in, q).dump();
    } catch (Cancelled&) {
      r.body = "{\"stopped\":true}";
    } catch (std::exception& e) {
      r.body = Json::object().set("error", e.what()).dump();
    }
    return r;
  }
  std::atomic<double> lastRequest{now()};
  bool busy() { return jobs_.ownWork(); }
  std::vector<std::string> reopen;         // starts the app again after work without a window
  std::atomic<bool> leave{false}, keepDrafts{false};
  void shutDown() {
    if (const auto p = previewProcess_.lock()) p->kill();
    if (const auto p = wholeProcess_.lock()) p->kill();
    jobs_.stopAll();
  }

 private:
  Events events_;
  Jobs jobs_;
  LiveView live_;
  std::mutex m_;
  // What is in use, and what was kept as the defaults for the next start. The
  // app's own memory (recent files and so on) is always kept.
  Json settings_ = Json::object(), kept_ = Json::object();
  static bool isMemory(const std::string& k) { return k == "recent" || k == "trusted" || k == "followed" || k == "advanced" || k == "layout"; }
  static constexpr const char* kToolVariables[] = {"QUASIVOL_PYTHON", "CXX", "QUASIVOL_LEAN", "QUASIVOL_OIDN"};
  std::map<std::string, std::string> toolsBefore_;
  std::mutex previewLock_;
  std::weak_ptr<Process> previewProcess_;
  std::atomic<uint64_t> previewWanted_{0};
  int previewNumber_ = 0;
  std::mutex wholeLock_;  // the same for the tiny frames of the animation
  std::weak_ptr<Process> wholeProcess_;
  std::atomic<uint64_t> wholeWanted_{0};
  int wholeNumber_ = 0;
  std::atomic<bool> adopted_{false};
  std::atomic<int> views_{0};

  static std::string settingsPath() { return joinPath(dataDir(), "settings.json"); }
  void saveSettings() {
    Json out = Json::object();
    for (const auto& [k, v] : kept_.members())
      if (!isMemory(k)) out.set(k, v);
    for (const auto& [k, v] : settings_.members())
      if (isMemory(k)) out.set(k, v);
    writeText(settingsPath(), out.dump(1) + "\n");
  }
  // Programs chosen in the settings reach the bakes and renders through the environment.
  void useTools() {
    static const char* names[] = {"python", "cpp", "lean", "denoiser"};
    for (int i = 0; i < 4; i++) {
      const std::string v = settings_[names[i]].string("");
      setEnv(kToolVariables[i], v.empty() ? toolsBefore_[kToolVariables[i]] : v);
    }
  }
  Json found() {
    Json tools = Json::object();
    auto tool = [&](const char* name, const char* variable, std::initializer_list<const char*> programs) {
      if (const std::string v = env(variable); !v.empty()) return void(tools.set(name, exists(v) ? v : findProgram(v)));
      for (const char* p : programs)
        if (const std::string f = findProgram(p); !f.empty()) return void(tools.set(name, f));
      tools.set(name, "");
    };
    tool("python", "QUASIVOL_PYTHON", {"python3", "python"}), tool("cpp", "CXX", {"clang++", "g++", "c++", "cl"}), tool("lean", "QUASIVOL_LEAN", {"lean"});
    if (tools["lean"].string().empty() && env("QUASIVOL_LEAN").empty())
      if (const std::string e = expandHome("~/.elan/bin/lean"); exists(e)) tools.set("lean", e);
    return Json::object().set("tools", tools).set("denoiser", Denoiser::find()).set("blender", blenderPath()).set("trusted", int(settings_["trusted"].size()));
  }

  // ---- undo steps kept with a project, for the next time it is opened
  // The steps are text that repeats itself, and get about ten times smaller.
  static std::string squeeze(const std::string& s) {
    uLongf n = compressBound(uLong(s.size()));
    std::string out(8 + n, 0);
    for (int i = 0; i < 8; i++) out[size_t(i)] = char(uint64_t(s.size()) >> (8 * i));
    if (compress2(reinterpret_cast<Bytef*>(&out[8]), &n, reinterpret_cast<const Bytef*>(s.data()), uLong(s.size()), 6) != Z_OK) throw Error("Couldn't compress the undo steps.");
    out.resize(8 + n);
    return out;
  }
  static std::string unsqueeze(const std::string& s) {
    uint64_t size = 0;
    if (s.size() < 8) return {};
    for (int i = 0; i < 8; i++) size |= uint64_t(uint8_t(s[size_t(i)])) << (8 * i);
    if (size > (uint64_t(1) << 31)) return {};
    std::string out(size_t(size), 0);
    uLongf n = uLongf(size);
    if (uncompress(reinterpret_cast<Bytef*>(out.data()), &n, reinterpret_cast<const Bytef*>(s.data() + 8), uLong(s.size() - 8)) != Z_OK || n != size) return {};
    return out;
  }
  static std::string undoFile(const std::string& path) {
    uint64_t h = 1469598103934665603ull;
    for (const char c : path) h = (h ^ uint8_t(c)) * 1099511628211ull;
    char hex[24];
    std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(h));
    return joinPath(dataDir(), std::string("undo/") + hex + ".undo");
  }
  static Json stampOf(const std::string& path) {
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(fsPath(path), ec);
    return Json(std::to_string(fileSize(path)) + "-" + std::to_string(ec ? 0LL : static_cast<long long>(t.time_since_epoch().count())));
  }
  // Keeps and returns the undo steps of a project.
  Json undoHistory(const Json& in) {
    namespace fs = std::filesystem;
    const std::string dir = joinPath(dataDir(), "undo"), path = in["path"].string("");
    std::error_code ec;
    if (in["clear"].boolean()) return fs::remove_all(fsPath(dir), ec), Json::object();
    if (in["data"].isObject()) {
      makeDirs(dir);
      writeText(undoFile(path), squeeze(Json::object().set("path", path).set("stamp", stampOf(path)).set("data", in["data"]).dump()));
    }
    struct Item { fs::path p; fs::file_time_type t; uint64_t size; };
    std::vector<Item> all;
    uint64_t total = 0;
    for (const auto& e : fs::directory_iterator(fsPath(dir), ec))
      if (e.is_regular_file(ec)) all.push_back({e.path(), e.last_write_time(ec), e.file_size(ec)}), total += all.back().size;
    if (const uint64_t limit = uint64_t(std::max(0.0, in["limit"].number(0))); in["data"].isObject()) {
      std::sort(all.begin(), all.end(), [](const Item& a, const Item& b) { return a.t < b.t; });
      // The newest one was just written and is within the limit by itself.
      for (size_t i = 0; i + 1 < all.size() && total > limit; i++)
        if (fs::remove(all[i].p, ec)) total -= all[i].size;
    }
    Json r = Json::object().set("bytes", double(total)).set("count", int(all.size()));
    if (!path.empty() && !in["data"].isObject()) {
      Json f;
      std::string err;
      if (Json::parse(unsqueeze(readText(undoFile(path))), f, err) && f["path"].string("") == path && f["stamp"].string("") == stampOf(path).string("")) r.set("data", f["data"]);
    }
    return r;
  }

  // ---- files of the page
  HttpResponse page(const HttpRequest& q) {
    HttpResponse r;
    const std::string name = q.path == "/" ? "index.html" : q.path.substr(1);
    const bool safe = name.find("..") == std::string::npos && name.find('\\') == std::string::npos && name.find(':') == std::string::npos;
    if (q.path == "/" && q.param("k") != token) {
      r.status = 403, r.type = "text/plain; charset=utf-8", r.body = "Start QuasiVol Studio to open this page.";
      return r;
    }
    // The documents for Help > Guide are outside of ui/.
    const std::string doc = name.rfind("docs/", 0) == 0 ? name.substr(5) : "";
    const std::string path = resource(doc.empty() ? "ui/" + name : doc == "LICENSE" || doc == "THIRD_PARTY.md" ? doc : "docs/" + doc);
    if (q.method != "GET" || !safe || !exists(path) || isDir(path)) {
      r.status = 404, r.type = "text/plain", r.body = "Not found";
      return r;
    }
    r.type = mimeOf(fileExt(name));
    r.body = readText(path);
    r.headers["Content-Security-Policy"] = "default-src 'self'; img-src 'self' blob: data:; style-src 'self' 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'";
    return r;
  }
  // The newest live picture, as soon as there is one.
  HttpResponse frame(const HttpRequest& q) {
    HttpResponse r;
    LiveView::Frame f;
    if (!live_.frame(std::strtoull(q.param("after").c_str(), nullptr, 10), 20, f)) {
      r.status = 204;
      return r;
    }
    r.type = "application/octet-stream";
    r.body = *f.rgba;
    r.headers["X-Frame"] = std::to_string(f.number);
    r.headers["X-Revision"] = std::to_string(f.revision);
    r.headers["X-Size"] = std::to_string(f.width) + "x" + std::to_string(f.height);
    return r;
  }
  // The surface of a volume at a frame, for painting on it and for the quick displays. Little-endian numbers:
  // points, triangles, voxels along the longest side, and one that is free; three floats for each point in
  // the volume's own units; three corners for each triangle.
  HttpResponse surface(const Json& in) {
    struct Loaded : VTGridData {
      Loaded() : VTGridData{} {}
      ~Loaded() { vt_grid_free(this); }
    } d;
    FrameSource s(in["path"].string(""));
    int stored = 0;
    HttpResponse r;
    r.type = "application/octet-stream";
    mb::TriMesh m;
    int longest = 1;
    if (s.stored(int(in["frame"].integer()), SequenceEnd::hold, stored)) {
      const VdbFile f(s.open(stored, nullptr));
      int grid = -1;
      for (int i = 0; i < int(f.grids.size()); i++)
        if (const auto& g = f.grids[size_t(i)]; g.supported && g.hasBBox && g.channels == 1 && (grid < 0 || std::string(g.name) == "density")) grid = i;
      char err[VT_ERR_LEN] = "";
      if (grid < 0) throw Error("There is no density in " + fileName(in["path"].string("")) + ".");
      if (!vt_grid_load(f.handle(), grid, 0, VT_PRECISION_AUTO, size_t(2) << 30, cpuCount(), nullptr, [](void*, double) {}, nullptr, &d, err)) throw Error(err);
      for (int a = 0; a < 3; a++) longest = std::max(longest, d.bboxMax[a] - d.bboxMin[a]);
      mb::SurfaceSettings how;
      how.cell = std::max(1.0, double(longest) / double(std::clamp<int64_t>(in["detail"].integer(160), 32, 400)));
      how.level = 0.2, how.blur = 0.5, how.smooth = 2, how.threads = cpuCount();
      m = mb::findSurface(d, how, [](const char*, double) {});
      const Affine out = Affine::from(f.grids[size_t(grid)].indexToWorld);
      if (out.determinant() < 0)
        for (size_t t = 0; t < m.corners.size(); t += 3) std::swap(m.corners[t + 1], m.corners[t + 2]);
      for (auto& p : m.points) {
        const double3 v = out.point(d3(double(p.x), double(p.y), double(p.z)));
        p = {float(v.x), float(v.y), float(v.z)};
      }
    }
    const uint32_t head[4] = {uint32_t(m.points.size()), uint32_t(m.triangles()), uint32_t(longest), 0};
    static_assert(sizeof(mb::Vec3f) == 12);
    r.body.assign(reinterpret_cast<const char*>(head), sizeof head);
    r.body.append(reinterpret_cast<const char*>(m.points.data()), m.points.size() * 12);
    r.body.append(reinterpret_cast<const char*>(m.corners.data()), m.corners.size() * 4);
    return r;
  }
  HttpResponse previewImage(const HttpRequest& q) {
    HttpResponse r;
    const Json j = jobs_.get(std::atoi(q.param("job").c_str()));
    const std::string file = j["result"]["preview"].string("");
    if (file.empty()) {
      r.status = 404;
      return r;
    }
    r.type = "image/png", r.body = readText(file);
    return r;
  }

  // A finished picture of a render, as its file is. Only files that a render of this session wrote.
  HttpResponse finishedPicture(const HttpRequest& q) {
    HttpResponse r;
    const std::string file = jobs_.picture(std::atoi(q.param("job").c_str()), std::atoi(q.param("frame").c_str()), q.param("small") == "1"), x = fileExt(file);
    bool ok = false;
    if (x == "png" || x == "jpg" || x == "jpeg") r.body = readText(file, &ok);
    if (!ok) r.status = 404, r.body.clear();
    r.type = x == "png" ? "image/png" : "image/jpeg";
    return r;
  }
  Json video(const Json& in) {
    const std::string folder = in["folder"].string(""), out = in["path"].string("");
    if (!isAbsolute(folder) || !isAbsolute(out)) throw Error("Choose where to save the video.");
    std::vector<std::string> a{executablePath(), "video", folder, out, "--events", "--fps", in["fps"].dump(), "--name", in["name"].string(""), "--frames", std::to_string(in["first"].integer()) + "-" + std::to_string(in["last"].integer())};
    std::string err;
    const int id = jobs_.run("video", "Making " + fileName(out), a, Json::object().set("path", out), err);
    if (!id) throw Error("The video could not be started: " + err);
    return Json::object().set("job", id);
  }

  // ---- everything else
  Json answer(const std::string& what, const Json& in, const HttpRequest& q) {
    if (what == "events") return events_.since(std::strtoull(q.param("after").c_str(), nullptr, 10), 20);
    if (what == "hello") return hello();
    if (what == "old-copy") return in["remove"].boolean() ? removeOldCopy() : oldCopyInfo();
    if (what == "headless") return headless(in);
    if (what == "quit") {
      // Only to make room for work without a window.
      if (keepDrafts) leave = true;
      return Json::object();
    }
    if (what == "settings-file") {
      // The page checks what is in it.
      std::string path = in["path"].string();
      if (!isAbsolute(path)) throw Error("Choose a file.");
      if (in["save"].isObject()) {
        if (fileExt(path) != "json") path += ".json";
        if (!writeText(path, in["save"].dump() + "\n")) throw Error("Can't write " + path);
        return Json::object().set("path", path);
      }
      if (fileExt(path) != "json" || !exists(path)) throw Error("Choose a .json file with settings.");
      if (fileSize(path) > (4u << 20)) throw Error("This file is too large for settings.");
      Json data;
      std::string err;
      if (!Json::parse(readText(path), data, err)) throw Error("This isn't a settings file of QuasiVol Studio.");
      return Json::object().set("data", data);
    }
    if (what == "settings") {
      {
        std::lock_guard<std::mutex> l(m_);
        for (const auto& [k, v] : in["change"].members()) {
          if (k == "trusted" || k == "followed" || k == "recent") continue;
          if (v.isNull()) settings_.erase(k);
          else settings_.set(k, v);
        }
        if (in["keep"].boolean()) kept_ = settings_;
        for (const auto& k : in["forget"].items()) settings_.erase(k.string(""));
        saveSettings();
        useTools();
        live_.setDevice(settings_["device"].string("auto"), settings_["threads"].integer());
      }
      return Json::object().set("found", found());
    }
    if (what == "live") {
      Scene s = Scene::from(in["scene"]);
      const int frame = in["frame"].integer(s.timeline.current);
      s = s.at(frame);
      static const std::map<std::string, Pass> passes = {{"beauty", Pass::beauty}, {"albedo", Pass::albedo}, {"normal", Pass::normal}, {"alpha", Pass::alpha}, {"samples", Pass::samples}};
      const auto p = passes.find(in["pass"].string("beauty"));
      return Json::object().set("revision", double(live_.show(s, in["width"].integer(960), in["height"].integer(540), p == passes.end() ? Pass::beauty : p->second)));
    }
    if (what == "volume") return volume(in["path"].string());
    if (what == "standard-material") {
      std::vector<std::string> g;
      for (const auto& x : in["grids"].items()) g.push_back(x.string());
      return nodeGraphJson(standardMaterial(g));
    }
    if (what == "bake") return bake(in);
    if (what == "draft") return draft(in);
    if (what == "draft-whole") return draftWhole(in);
    if (what == "render") return render(in);
    if (what == "video") return video(in);
    if (what == "export-mesh") return exportMesh(in);
    if (what == "bake-look") {
      // Which files of a bake are there already, and a name whose files aren't.
      const std::string path = in["path"].string("");
      const int64_t first = in["first"].integer(), step = std::max<int64_t>(1, in["step"].integer(1)), last = std::min<int64_t>(in["last"].integer(), first + step * 1000000);
      const auto count = [&](const std::string& pattern, bool one) {
        int64_t n = 0;
        for (int64_t f = first; f <= last; f += step)
          if (exists(mb::framePath(pattern, int(f))) && (++n, one)) break;
        return n;
      };
      std::string free = path;
      const std::string end = fileExt(path).empty() ? "" : "." + fileExt(path), stem = path.substr(0, path.size() - end.size());
      const size_t hash = stem.find("_#");
      for (int i = 2; i < 1000 && count(free, true); i++) free = hash == std::string::npos ? stem + "_" + std::to_string(i) + end : stem.substr(0, hash) + "_" + std::to_string(i) + stem.substr(hash) + end;
      return Json::object().set("there", double(count(path, false))).set("count", double((last - first) / step + 1)).set("free", free);
    }
    if (what == "free-name") {
      // "Pictures" becomes "Pictures 2", or whichever number isn't taken.
      std::string base = in["path"].string("");
      if (const size_t i = base.find_last_not_of("0123456789"); i != std::string::npos && i + 1 < base.size() && base[i] == ' ') base.resize(i);
      int n = 2;
      while (exists(base + " " + std::to_string(n))) n++;
      return Json::object().set("path", base + " " + std::to_string(n));
    }
    if (what == "pictures") {
      Json l = Json::array();
      for (int f : jobs_.pictures(in["id"].integer())) l.push(f);
      return Json::object().set("frames", l);
    }
    if (what == "stop") return jobs_.stop(in["id"].integer()), Json::object();
    if (what == "forget") return jobs_.forget(in["id"].integer()), Json::object();
    if (what == "pick") return pick(in);
    if (what == "list") return list(in);
    if (what == "reveal") return showInFileManager(in["path"].string()), Json::object();
    if (what == "cube") return cube(in);
    if (what == "mesh") return mesh(in);
    if (what == "kernel") return kernel(in);
    if (what == "open") return open(in);
    if (what == "save") return save(in);
    if (what == "files") return Json::object().set("files", projectFiles(in["doc"]));
    if (what == "unpack") {
      const std::string folder = in["folder"].string("");
      if (!isAbsolute(folder)) throw Error("Choose a folder.");
      const Json doc = in["doc"];
      const int id = jobs_.work("unpack", "Unpacking the volumes", Json::object().set("path", folder), [=](const CancelFlag& c, const std::function<void(const std::string&, double)>& p) { return Json::object().set("doc", unpackProject(doc, folder, &c, p)); });
      return Json::object().set("job", id);
    }
    if (what == "autosave") return autosave(in);
    if (what == "history") return undoHistory(in);
    if (what == "blender") return blender(in);
    if (what == "maya") return maya(in);
    if (what == "tools") return tools(in);
    if (what == "web") {
      // Only the pages the app itself links to.
      const std::string u = in["url"].string();
      if (u.rfind("https://github.com/", 0) == 0 || u.rfind("https://www.openimagedenoise.org/", 0) == 0) openInBrowser(u);
      return Json::object();
    }
    throw Error("Unknown request " + what);
  }

  // ---- a copy that app/linux/install.sh put into the home folder
  // It stays there when the package is installed later, with an entry of its own
  // in the menu, so people go on opening it. Only the package looks for one.
  static std::string oldCopy() {
    if (std::string(kSystem) != "linux" || !isInside(executablePath(), "/usr")) return {};
    const std::string dir = expandHome("~/.local/lib/quasivol-studio");
    return exists(joinPath(dir, "quasivol")) && exists(joinPath(dir, "install.sh")) ? dir : std::string();
  }
  Json oldCopyInfo() {
    const std::string dir = oldCopy();
    if (dir.empty()) return Json::object();
    std::string v;
    runCommand({joinPath(dir, "quasivol"), "--version"}, v);
    v = v.substr(0, v.find_first_not_of("0123456789."));
    return Json::object().set("path", dir).set("version", v);
  }
  // Its own installer knows everything it put there. Projects and settings are elsewhere.
  Json removeOldCopy() {
    const std::string dir = oldCopy();
    if (dir.empty()) throw Error("The other copy is gone already.");
    std::string said;
    runCommand({"bash", joinPath(dir, "install.sh"), "--remove"}, said);
    if (exists(dir)) throw Error("The other copy couldn't be removed. Its folder is " + dir);
    return Json::object();
  }

  // The first answer: settings, nodes, programs that were found, a rescue copy.
  Json hello() {
    Json j = Json::object();
    j.set("version", kVersion).set("system", kSystem).set("cpus", cpuCount()).set("memory", totalMemory());
    Json devices = Json::array();
    for (const auto& d : listDevices()) devices.push(Json::object().set("id", d.id).set("name", d.name).set("gpu", d.gpu));
    j.set("video", canMakeVideo()).set("devices", devices).set("documents", documentsDir()).set("data", dataDir());
    const Json tools = found();
    for (const auto& [k, v] : tools.members()) j.set(k, v);
    j.set("nodes", nodeCatalogJson()).set("defaults", objectDefaults());
    Json params = Json::array();
    for (const auto& s : mb::ParamSet::specs()) {
      static const char* types[] = {"number", "integer", "bool", "choice", "text"};
      Json p = Json::object().set("name", s.name).set("type", types[int(s.type)]).set("animated", s.animatable).set("default", s.def).set("group", s.group).set("help", s.help);
      if (*s.choices) {
        Json c = Json::array();
        std::string t = s.choices;
        for (size_t at = 0; at <= t.size();) {
          const size_t e = std::min(t.find('|', at), t.size());
          c.push(t.substr(at, e - at)), at = e + 1;
        }
        p.set("choices", c);
      }
      params.push(p);
    }
    j.set("params", params);
    Json kernels = Json::array();
    for (const char* lang : {"python", "cpp", "lean"}) {
      const std::string dir = resource(std::string("kernels/") + lang);
      for (const auto& f : listDir(dir).files) {
        const std::string e = fileExt(f);
        if (f == "quasivol_kernel.py" || (e != "py" && e != "cpp" && e != "lean")) continue;
        // "suggested: power=2, iterations=9" in a formula's text: values it looks good with.
        Json suggested = Json::object();
        const std::string text = readText(joinPath(dir, f));
        if (size_t at = text.find("suggested: "); at != std::string::npos) {
          std::stringstream line(text.substr(at + 11, text.find('\n', at) - at - 11));
          for (std::string part; std::getline(line, part, ',');) {
            const size_t eq = part.find('='), from = part.find_first_not_of(' ');
            if (eq != std::string::npos && from < eq) {
              const std::string word = part.substr(eq + 1);
              const size_t a = word.find_first_not_of(" ");
              if (a != std::string::npos && std::isalpha(uint8_t(word[a]))) suggested.set(part.substr(from, eq - from), word.substr(a, word.find_last_not_of(" .") + 1 - a));
              else suggested.set(part.substr(from, eq - from), std::atof(word.c_str()));
            }
          }
        }
        kernels.push(Json::object().set("language", lang).set("name", f).set("path", joinPath(dir, f)).set("suggested", suggested));
      }
    }
    j.set("kernels", kernels);
    Json examples = Json::array();
    for (const auto& f : listDir(resource("examples")).files) {
      if (fileExt(f) != "quasi") continue;
      Json d;
      std::string err;
      const std::string p = joinPath(resource("examples"), f);
      Json::parse(readText(p), d, err);
      examples.push(Json::object().set("path", p).set("title", d["title"].string(fileStem(f))).set("about", d["about"].string("")).set("order", d["order"].integer(99)));
    }
    std::sort(examples.items().begin(), examples.items().end(), [](const Json& a, const Json& b) { return a["order"].integer() < b["order"].integer(); });
    j.set("examples", examples);
    // The file the program was started with, for the first page only.
    std::lock_guard lock(firstM);
    j.set("open", openFirst);
    openFirst.clear();
    std::lock_guard<std::mutex> l(m_);
    Json s = settings_;
    Json recent = Json::array();
    for (const auto& p : s["recent"].items())
      if (exists(p.string())) recent.push(p);
    s.set("recent", recent);
    s.erase("trusted"), s.erase("followed");
    j.set("settings", s);
    Json k = Json::object();
    for (const auto& [n, v] : kept_.members())
      if (!isMemory(n)) k.set(n, v);
    j.set("saved", k);
    Json a;
    std::string err;
    bool ok = false;
    const std::string text = readText(joinPath(dataDir(), "autosave.json"), &ok);
    if (ok && Json::parse(text, a, err) && a["doc"].isObject()) j.set("autosave", Json::object().set("name", a["name"]).set("time", a["time"]));
    return j;
  }

  Json volume(const std::string& path) {
    FrameSource s(path);
    const VdbFile f(s.open(s.frames.front(), nullptr));
    Json frames = Json::object().set("count", int(s.frames.size())).set("first", s.frames.front()).set("last", s.frames.back());
    const V3 b = bakedRotation(f.grids);
    Json r = Json::array();
    r.push(b.x), r.push(b.y), r.push(b.z);
    return Json::object().set("summary", s.summary).set("sequence", s.isSequence()).set("fps", s.fps).set("frames", frames).set("bytes", f.bytes()).set("grids", gridInfoJson(f.grids)).set("baked", r).set("own", std::any_of(f.grids.begin(), f.grids.end(), [](const VTGridInfo& g) { return g.ownFile != 0; }));
  }

  // ---- formulas in other languages are programs, so they need the user's word
  // Files that the person lets run again whenever they change.
  bool follows(const std::string& path) {
    std::lock_guard<std::mutex> l(m_);
    for (const auto& f : settings_["followed"].items())
      if (f.string() == path) return true;
    return false;
  }
  bool trusted(const std::string& path, const std::string& text) {
    if (isInside(path, resource("kernels"))) return true;
    if (follows(path)) return true;
    const std::string h = hashText(text);
    std::lock_guard<std::mutex> l(m_);
    for (const auto& t : settings_["trusted"].items())
      if (t.string() == h) return true;
    return false;
  }
  void trust(const std::string& text) {
    std::lock_guard<std::mutex> l(m_);
    Json& t = settings_.at("trusted");
    if (!t.isArray()) t = Json::array();
    t.push(hashText(text));
    if (t.size() > 500) t.items().erase(t.items().begin());
    saveSettings();
  }
  // Null when it may run; otherwise what to ask the user.
  Json permission(const Json& settings) {
    const std::string engine = settings["engine"].string("cpp"), file = settings["kernel"].string("");
    if (file.empty()) return Json();
    bool ok = false;
    const std::string text = readText(file, &ok);
    if (!ok) throw Error("The formula file " + fileName(file) + " can't be found.");
    if (trusted(file, text)) return Json();
    return Json::object().set("ask", "kernel").set("engine", engine).set("path", file).set("text", text);
  }
  // The command line of a bake, from the page's settings.
  std::vector<std::string> bakeArgs(const Json& settings, const std::string& tag) {
    std::vector<std::string> a{executablePath(), "bake", "--events", "--no-color"};
    std::string longOnes;
    for (const auto& [k, v] : settings.members()) {
      const auto* spec = mb::ParamSet::findSpec(k);
      if (!spec) continue;
      std::string t = v.type() == Json::Bool ? (v.boolean() ? "on" : "off") : v.isNumber() ? v.dump() : v.string("");
      if (t.empty()) continue;
      for (char& c : t)
        if (c == '\n' || c == '\r') c = ' ';
      // Curves with thousands of keyframes don't fit on a command line.
      if (t.size() > 1000 && (spec->animatable || k == "weights")) longOnes += k + " = " + t + "\n";
      else a.push_back("--" + k + "=" + t);
    }
    if (!longOnes.empty()) {
      const std::string f = joinPath(dataDir(), "work/" + tag + ".txt");
      makeDirs(parentPath(f));
      if (!writeText(f, longOnes)) throw Error("Can't write to " + dataDir());
      a.insert(a.begin() + 2, {"--config", f});
    }
    return a;
  }
  // Starts work of its own: here, or without the window once this program has ended.
  Json begin(const Json& in, const char* kind, const std::string& title, std::vector<std::string> a, const Json& info, const char* failed) {
    if (in["headless"].boolean()) {
      if (jobs_.busy()) throw Error("Something is still running, and closing the window would stop it. Wait for it to finish first.");
      if (headlessState()["state"].string("") == "running") throw Error("Work without a window is already running.");
      Json command = Json::array(), again = Json::array();
      for (const auto& x : a) command.push(x);
      for (const auto& x : reopen) again.push(x);
      const std::string drafts = joinPath(dataDir(), "drafts-" + std::to_string(getpid()));
      startHeadless(Json::object().set("kind", kind).set("title", title).set("argv", command).set("info", info).set("project", in["project"]).set("reopen", again).set("remove", drafts));
      keepDrafts = true;
      // Its progress in a terminal, unless that isn't wanted. The work goes on without one too.
      if (std::string why; in["terminal"].boolean() && env("QUASIVOL_NO_TERMINAL").empty() && !showHeadlessProgress(why)) std::fprintf(stderr, "warning: no terminal for the progress: %s\n", why.c_str());
      return Json::object().set("headless", true).set("reopens", !reopen.empty());
    }
    std::string err;
    const int id = jobs_.run(kind, title, a, info, err);
    if (!id) throw Error(failed + err);
    return Json::object().set("job", id);
  }
  // The page asks for work without a window that runs or has ended, with the project that is open.
  Json headless(const Json& in) {
    const Json s = headlessState();
    if (!s.isObject()) return Json::object();
    const std::string project = s["project"].string("");
    const bool mine = !project.empty() && project == in["path"].string("");
    const bool runs = s["state"].string("") == "running";
    if (in["look"].boolean()) return Json::object().set("project", project).set("state", s["state"]);
    if (adopted_ || (!runs && !mine && s["state"].string("") == "done")) return Json::object();
    Json info = s["job"]["info"].isObject() ? s["job"]["info"] : Json::object();
    info.set("headless", true).set("home", project).set("project", mine ? in["project"] : Json("another"));
    adopted_ = true;
    if (runs) watchHeadless();
    const int id = jobs_.adopt(s, info, headlessState, stopHeadless, [this, mine](const std::string& state) {
      // A finished bake waits for its project.
      if (mine || state != "done") clearHeadless();
      adopted_ = false;
    });
    return Json::object().set("job", id);
  }
  // Starts a bake or an estimate.
  Json bake(const Json& in) {
    Json s = in["settings"];
    if (const Json ask = permission(s); !ask.isNull()) return ask;
    if (jobs_.busy("bake")) throw Error("A bake is already running. Stop it first, or wait for it to finish.");
    if (in["pack"].isObject()) return bakeAndPack(in, s);
    const std::string out = s["output"].string("");
    if (!isAbsolute(out)) throw Error("Choose where to save the volume first.");
    const std::string dir = parentPath(out);
    if (!makeDirs(dir)) throw Error("The folder " + dir + " can't be created.");
    auto a = bakeArgs(s, "bake");
    if (in["estimate"].boolean()) a.push_back("--estimate");
    return begin(in, in["estimate"].boolean() ? "bake-estimate" : "bake", in["title"].string("Baking"), a, in["info"], "The bake could not be started: ");
  }
  // Bakes an animation into the project file: every frame is packed and deleted before the next one.
  Json bakeAndPack(const Json& in, Json s) {
    const Json& p = in["pack"];
    const std::string path = p["path"].string("");
    checkProjectPath(path);
    if (jobs_.busy("save")) throw Error("The project is still being saved.");
    const std::string task = joinPath(dataDir(), "work/bake-" + std::to_string(getpid())), picture = decode64(p["thumbnail"].string(""));
    makeDirs(parentPath(task));
    if (!writeText(task + ".json", Json::object().set("doc", p["doc"]).set("pack", p["what"]).set("thumbnail", picture.empty() ? "" : task + ".png").dump()) || (!picture.empty() && !writeText(task + ".png", picture))) throw Error("Can't write to " + dataDir());
    s.erase("output");
    auto a = bakeArgs(s, "bake");
    a.erase(a.begin() + 1);
    a.insert(a.begin() + 1, {"project", "bake", task + ".json", path});
    Json info = in["info"];
    info.set("pack", path);
    remember(path);
    return begin(in, "bake", in["title"].string("Baking"), a, info, "The bake could not be started: ");
  }
  // A quick low-resolution volume of one frame. A newer request replaces an older one.
  // Tiny versions of some frames of the animation. A draft is only one frame, but what drips from the
  // fractal has to know its shape on the whole, or it would jump from frame to frame.
  Json draftWhole(const Json& in) {
    Json s = in["settings"];
    if (!permission(s).isNull()) throw Error("The formula isn't allowed to run.");
    const int first = in["first"].integer(), last = in["last"].integer();
    if (last <= first) return Json::object().set("path", "");
    const uint64_t mine = ++wholeWanted_;
    if (const auto p = wholeProcess_.lock()) p->kill();
    std::lock_guard<std::mutex> one(wholeLock_);
    if (mine != wholeWanted_) throw Cancelled();
    const std::string dir = joinPath(dataDir(), "drafts-" + std::to_string(getpid()) + "/whole-" + std::to_string(wholeNumber_++ % 3));
    std::error_code ec;
    std::filesystem::remove_all(fsPath(dir), ec);
    makeDirs(dir);
    const std::string files = joinPath(dir, "frame-" + std::to_string(wholeNumber_) + "_####.vdb");
    for (const char* k : {"voxel_size", "zip_every", "zip_every_gb", "zip_delete", "resume"}) s.erase(k);
    s.set("resolution", 128).set("report", false).set("preflight", false).set("output", files).set("grids", "density");
    s.set("frames", std::to_string(first) + "-" + std::to_string(last)).set("step", std::max(1, (last - first + 14) / 15));
    auto a = bakeArgs(s, "whole");
    a.push_back("--quiet");
    std::string err;
    Process::Options o;
    o.pipeOut = o.mergeErr = true;
    const std::shared_ptr<Process> p = Process::start(a, o, err);
    if (!p) throw Error(err);
    wholeProcess_ = p;
    std::string text;
    char buf[4096];
    for (long n; (n = p->readSome(buf, sizeof buf)) > 0;)
      if (text.size() < 200'000) text.append(buf, size_t(n));
    const int code = p->wait();
    wholeProcess_.reset();
    if (mine != wholeWanted_) throw Cancelled();
    if (code != 0) throw Error(withReason("The small frames of the animation failed.", text));
    return Json::object().set("path", files);
  }

  Json draft(const Json& in) {
    if (in["stop"].boolean()) {
      ++previewWanted_;
      if (const auto p = previewProcess_.lock()) p->kill();
      return Json::object();
    }
    Json s = in["settings"];
    if (const Json ask = permission(s); !ask.isNull()) return ask;
    const uint64_t mine = ++previewWanted_;
    if (const auto p = previewProcess_.lock()) p->kill();
    std::lock_guard<std::mutex> one(previewLock_);
    if (mine != previewWanted_) throw Cancelled();
    const std::string dir = joinPath(dataDir(), "drafts-" + std::to_string(getpid()));
    makeDirs(dir);
    const std::string file = joinPath(dir, "draft-" + std::to_string(previewNumber_++ % 6) + ".vdb");
    removeFile(file);
    for (const char* k : {"voxel_size", "zip_every", "zip_every_gb", "zip_delete", "resume"}) s.erase(k);
    // The box of a mesh is often long and thin, and its drafts are quick.
    const int size = int(in["resolution"].integer(128)) * (s["mesh"].string("").empty() ? 2 : 3) / 2;
    s.set("resolution", std::clamp(size, 24, 512)).set("report", false).set("preflight", false).set("output", file);
    if (s["bounds"].string("auto").empty()) s.set("bounds", "auto");
    auto a = bakeArgs(s, "draft");
    a.push_back("--quiet");
    if (!s["mesh"].string("").empty()) a.push_back("--own-box");  // a mesh can move far, and the draft would be coarse
    if (in.has("frame")) a.push_back("--frame"), a.push_back(std::to_string(in["frame"].integer()));
    std::string err;
    Process::Options o;
    o.pipeOut = o.mergeErr = true;
    std::shared_ptr<Process> p = Process::start(a, o, err);
    if (!p) throw Error(err);
    previewProcess_ = p;
    const double t = now();
    std::string text;
    char buf[4096];
    for (long n; (n = p->readSome(buf, sizeof buf)) > 0;) {
      text.append(buf, size_t(n));
      if (text.size() > 8'000'000) text.erase(2'000'000, text.find('\n', 4'000'000) - 2'000'000);  // a formula that prints for every point
    }
    const int code = p->wait();
    previewProcess_.reset();
    if (mine != previewWanted_) throw Cancelled();
    std::string path = file, message, said;
    size_t lines = 0;
    bool finished = false;
    for (size_t at = 0; at < text.size();) {
      const size_t e = std::min(text.find('\n', at), text.size());
      Json j;
      if (text[at] == '@' && Json::parse(text.substr(at + 1, e - at - 1), j, err)) {
        if (j["event"].string("") == "error") message = j["message"].string("");
        if (j["event"].string("") == "frame") path = j["path"].string(file), finished = true;
      } else if (!finished && e > at && text.compare(at, 7, "error: ") != 0 && ++lines <= 200) {
        said += text.substr(at, std::min<size_t>(e - at, 400)) + "\n";  // what the formula printed
      }
      at = e + 1;
    }
    if (const size_t e = text.find("error: "); code != 0 && message.empty() && e != std::string::npos) message = text.substr(e + 7, text.find('\n', e) - e - 7);
    if (code != 0) throw Error(message.empty() ? "The draft failed." : withReason(message, text));
    if (!isAbsolute(path)) path = absolutePath(path);
    if (!exists(path)) throw Error("This frame is empty: nothing of the fractal is left at these settings.");
    if (lines > 200) said += "… and " + std::to_string(lines - 200) + " more lines\n";
    return Json::object().set("path", path).set("seconds", now() - t).set("said", said);
  }

  // The settings that a formula declares, or what is wrong with them.
  static Json inputsOf(const std::string& text) {
    std::vector<mb::KernelInput> all;
    std::string err;
    Json out = Json::array();
    if (!mb::parseInputs(text, all, err)) return Json::object().set("problem", err).set("list", out);
    for (const mb::KernelInput& i : all) {
      Json names = Json::array(), values = Json::array(), options = Json::array();
      for (const auto& n : i.parts()) names.push(n);
      for (const double v : i.value) values.push(v);
      for (const auto& o : i.options) options.push(o);
      Json j = Json::object().set("type", mb::inputTypeName(i.type)).set("name", i.name).set("names", names).set("value", values).set("options", options).set("help", i.help);
      if (i.ranged) j.set("low", i.low).set("high", i.high);
      out.push(j);
    }
    return Json::object().set("list", out);
  }
  static void onlyCode(const std::string& path) {
    const std::string e = fileExt(path);
    if (e != "py" && e != "cpp" && e != "cc" && e != "cxx" && e != "lean") throw Error(fileName(path) + " isn't a Python, C++ or Lean file.");
  }
  // Everything about formula files: list, read, save, check.
  Json kernel(const Json& in) {
    const std::string act = in["do"].string("read"), kept = joinPath(dataDir(), "open-code.json");
    std::string path = in["path"].string("");
    if (act == "read") {
      onlyCode(path);
      if (fileSize(path) > 2'000'000) throw Error(fileName(path) + " is too large for a formula.");
      bool ok = false;
      const std::string t = readText(path, &ok);
      if (!ok) throw Error("The file " + fileName(path) + " can't be opened.");
      if (t.find('\0') != std::string::npos) throw Error(fileName(path) + " isn't a text file.");
      return Json::object().set("text", t).set("path", path).set("inputs", inputsOf(t)).set("bundled", isInside(path, resource("kernels"))).set("trusted", trusted(path, t));
    }
    if (act == "save") {
      const std::string text = in["text"].string("");
      if (path.empty()) {
        // Without a place of its own yet: the app's folder, under a name that is free.
        const std::string dir = joinPath(dataDir(), "formulas"), name = safeName(in["name"].string("formula.py"));
        path = joinPath(dir, name);
        for (int i = 2; exists(path); i++) path = joinPath(dir, fileStem(name) + "_" + std::to_string(i) + "." + fileExt(name));
      }
      onlyCode(path);
      if (!isAbsolute(path)) throw Error("Choose where to save the formula.");
      if (isInside(path, resource("kernels"))) throw Error("This is one of the included formulas. Save your version under another name.");
      // Another editor may have changed the file since it was read here.
      if (in.has("before") && exists(path))
        if (const std::string now = readText(path); now != in["before"].string("") && now != text) return Json::object().set("changed", true).set("text", now).set("trusted", trusted(path, now));
      if (!makeDirs(parentPath(path)) || !writeText(path, text)) throw Error("Can't write " + path);
      if (in["trust"].boolean()) trust(text);
      return Json::object().set("path", path).set("trusted", trusted(path, text));
    }
    // The files that are open on the Code page, with changes that aren't saved yet.
    if (act == "keep") {
      if (!writeText(kept, Json::object().set("files", in["files"]).set("active", in["active"]).dump())) throw Error("Can't write to " + dataDir());
      return Json::object();
    }
    if (act == "kept") {
      Json k;
      std::string err;
      return Json::parse(readText(kept), k, err) && k.isObject() ? k : Json::object();
    }
    if (act == "stamp") return Json::object().set("stamp", stampOf(path)).set("missing", !exists(path)).set("follows", follows(path));
    if (act == "follow") {
      onlyCode(path);
      const std::string text = readText(path);
      if (in["on"].boolean() && !trusted(path, text)) return Json::object().set("ask", "kernel").set("engine", in["engine"].string("")).set("path", path).set("text", text);
      std::lock_guard<std::mutex> l(m_);
      Json kept = Json::array();
      for (const auto& f : settings_["followed"].items())
        if (f.string() != path && kept.size() < 200) kept.push(f);
      if (in["on"].boolean()) kept.push(path);
      settings_.set("followed", kept);
      saveSettings();
      return Json::object();
    }
    if (act == "trust") {
      bool ok = false;
      const std::string t = readText(path, &ok);
      if (!ok || t != in["text"].string()) throw Error("The file changed in the meantime.");
      trust(t);
      return Json::object();
    }
    throw Error("Unknown request");
  }

  // Starts a render.
  Json render(const Json& in) {
    if (jobs_.busy("render") || jobs_.busy("estimate")) throw Error("A render is already running.");
    const bool estimate = in["estimate"].boolean();
    const std::string dir = joinPath(dataDir(), "work"), tag = std::to_string(getpid());
    makeDirs(dir);
    const std::string folder = in["scene"]["output"]["folder"].string("");
    if (!estimate && !isAbsolute(folder)) throw Error("Choose an output folder first.");
    const std::string file = joinPath(dir, "render-" + tag + ".json"), pic = joinPath(dir, "render-" + tag + ".png");
    if (in["look"].boolean()) {
      const EarlierRender e = earlierRender(Scene::from(in["scene"]), folder);
      return Json::object().set("frames", e.frames).set("there", e.there).set("same", e.same);
    }
    Json s = Json::object().set("app", "QuasiVol Studio").set("scene", in["scene"]).set("output", folder);
    if (!writeText(file, s.dump())) throw Error("Can't write to " + dataDir());
    std::vector<std::string> a{executablePath(), "render", file, "--events", "--preview", pic, "--device", settings_["device"].string("auto")};
    if (!estimate) a.push_back("--small"), a.push_back(joinPath(dataDir(), "view-" + tag + "-" + std::to_string(++views_)));
    if (const int t = settings_["threads"].integer(); t > 0) a.push_back("--threads"), a.push_back(std::to_string(t));
    if (estimate) a.push_back("--estimate");
    else a.push_back("--output"), a.push_back(folder);
    if (in["again"].boolean()) a.push_back("--again");
    return begin(in, estimate ? "estimate" : "render", in["title"].string("Rendering"), a, in["info"], "The render could not be started: ");
  }

  // Starts making a mesh.
  Json exportMesh(const Json& in) {
    if (jobs_.busy("export") || jobs_.busy("export-estimate")) throw Error("A mesh is already being made.");
    const bool estimate = in["estimate"].boolean();
    const std::string out = in["path"].string(""), dir = joinPath(dataDir(), "work"), file = joinPath(dir, "export-" + std::to_string(getpid()) + ".json");
    if (!estimate && !isAbsolute(out)) throw Error("Choose where to save the mesh.");
    makeDirs(dir);
    if (!writeText(file, Json::object().set("scene", in["scene"]).set("export", in["settings"]).set("volume", in["volume"]).dump())) throw Error("Can't write to " + dataDir());
    std::vector<std::string> a{executablePath(), "export", file, "--events"};
    if (!out.empty()) a.push_back("-o"), a.push_back(out);
    if (estimate) a.push_back("--estimate");
    if (const int t = settings_["threads"].integer(); t > 0) a.push_back("--threads"), a.push_back(std::to_string(t));
    std::string err;
    const int id = jobs_.run(estimate ? "export-estimate" : "export", in["title"].string("Exporting a mesh"), a, in["info"], err);
    if (!id) throw Error("The mesh could not be made: " + err);
    return Json::object().set("job", id);
  }

  Json pick(const Json& in) {
    PickRequest p;
    p.mode = in["mode"].string("open"), p.title = in["title"].string("Choose"), p.start = in["start"].string(""), p.name = in["name"].string("");
    for (const auto& t : in["types"].items()) p.types.push_back(t.string());
    std::string path;
    bool cancelled = false;
    if (!pickPath(p, path, cancelled)) return Json::object().set("none", true);
    return cancelled ? Json::object().set("cancelled", true) : Json::object().set("path", path);
  }
  Json list(const Json& in) {
    std::string p = expandHome(in["path"].string(""));
    while (!p.empty() && !isDir(p) && parentPath(p) != p) p = parentPath(p);
    if (p.empty() || !isAbsolute(p)) p = documentsDir();
    const Dir d = listDir(p);
    return Json::object().set("path", p).set("parent", parentPath(p)).set("dirs", strings(d.dirs)).set("files", strings(d.files));
  }

  // ---- position, rotation and scale of a cube from Blender, Maya or a .config
  Json cube(const Json& in) {
    const std::string path = in["path"].string(""), ext = fileExt(path);
    if (!exists(path)) throw Error("The file " + fileName(path) + " can't be found.");
    Json r;
    std::string err;
    if (ext == "config" || ext == "json") {
      if (!Json::parse(readText(path), r, err) || !r["placement"].isObject()) throw Error(fileName(path) + " has no cube in it.");
      if (r["settings"].isObject()) r.at("settings").erase("kernel_tool");  // see openProject()
      return r;
    }
    std::vector<std::string> a;
    std::string mark = "QUASIVOL_CUBE ";
    const std::string result = joinPath(dataDir(), "work/cube-" + std::to_string(getpid()) + ".txt");
    makeDirs(parentPath(result));
    removeFile(result);
    if (ext == "blend") {
      const std::string b = blenderPath();
      if (b.empty()) throw Error("Reading a .blend file needs Blender, which wasn't found. Install it, or choose its program under Settings.");
      a = {b, "--background", "--factory-startup", "--disable-autoexec", "--python", resource("integrations/blender/read_cube.py"), "--", path, "--result-file", result};
    } else if (ext == "ma") {
      const std::string py = !findProgram("python3").empty() ? findProgram("python3") : findProgram("python");
      if (py.empty()) throw Error("Reading a Maya file needs Python 3, which wasn't found.");
      a = {py, resource("integrations/maya/read_cube_ma.py"), path, "--result-file", result};
    } else {
      throw Error("Choose a .blend file, a Maya ASCII file (.ma) or a .config file. Save .mb files as .ma in Maya first.");
    }
    if (const std::string o = in["object"].string(""); !o.empty()) a.push_back("--object"), a.push_back(o);
    std::string out;
    runCommand(a, out);
    const std::string t = readText(result);
    removeFile(result);
    if (t.rfind("error: ", 0) == 0) throw Error(t.substr(7, t.find('\n') - 7));
    const size_t at = t.find(mark);
    if (at == std::string::npos || !Json::parse(t.substr(at + mark.size(), t.find('\n', at) - at - mark.size()), r, err)) throw Error("The cube could not be read from " + fileName(path) + ".");
    return r;
  }

  // ---- meshes for Fractalize: {path} is a file or a folder. For a file of Blender's, first its
  // objects come back; with {object} it is converted, by a job if that wasn't done before.
  Json mesh(const Json& in) {
    std::string path = in["path"].string("");
    if (!exists(path)) throw Error("The file " + fileName(path) + " can't be found.");
    if (isDir(path)) path = meshInFolder(path);
    if (!mb::readsWithBlender(path)) return describeMesh(path);
    const std::string b = blenderPath();
    if (b.empty()) throw Error("Reading a ." + fileExt(path) + " file needs Blender, which wasn't found. Install it, or choose its program under Settings. OBJ, STL, PLY and glTF files work without it.");
    if (!in.has("object")) return listMeshes(b, path);
    const std::string object = in["object"].string("");
    if (exists(convertedMesh(path, object))) return convertMesh(b, path, object, nullptr, {});
    if (jobs_.busy("mesh")) throw Error("Another mesh is still being read.");
    const int id = jobs_.work("mesh", "Reading " + (object.empty() ? fileName(path) : object), Json::object().set("source", path), [=](const CancelFlag& c, const std::function<void(const std::string&, double)>& p) { return convertMesh(b, path, object, &c, p); });
    return Json::object().set("job", id);
  }

  // ---- projects
  void remember(const std::string& path) {
    std::lock_guard<std::mutex> l(m_);
    Json list = Json::array();
    list.push(path);
    for (const auto& p : settings_["recent"].items())
      if (p.string() != path && list.size() < 12) list.push(p);
    settings_.set("recent", list);
    saveSettings();
  }
  // Opens a project or settings of BulbC++ and VolTracer.
  Json open(const Json& in) {
    if (in["autosave"].boolean()) {
      Json a;
      std::string err;
      if (!Json::parse(readText(joinPath(dataDir(), "autosave.json")), a, err) || !a["doc"].isObject()) throw Error("There is nothing to restore.");
      return Json::object().set("doc", a["doc"]).set("notes", Json::array()).set("restored", true).set("history", a["history"]);
    }
    const std::string path = in["path"].string("");
    OpenedProject p = openProject(path);
    const bool example = isInside(path, resource("examples"));
    if (example || fileExt(path) != "quasi") p.doc.erase("path");
    else remember(path);
    return Json::object().set("doc", p.doc).set("notes", strings(p.notes)).set("example", example);
  }
  void checkProjectPath(const std::string& path) {
    if (!isAbsolute(path)) throw Error("Choose where to save the project.");
    if (isInside(path, resource("examples")) && env("QUASIVOL_DEVELOP").empty()) throw Error("Save your version of an example in a folder of your own.");
    // It would be replaced again when the bake is done, by the project as it was when the bake began.
    if (jobs_.packing(path)) throw Error("A bake is going into this file. Wait until it is done, or save under another name.");
  }
  // Saves a project, and forgets its rescue copy.
  Json save(const Json& in) {
    std::string path = in["path"].string("");
    if (!path.empty() && fileExt(path) != "quasi") path += ".quasi";
    checkProjectPath(path);
    const PackOptions o = PackOptions::from(in["pack"]);
    const std::string thumb = decode64(in["thumbnail"].string(""));
    const Json doc = in["doc"];
    auto done = [this, path](Json saved) {
      remember(path);
      removeFile(joinPath(dataDir(), "autosave.json"));
      return Json::object().set("doc", std::move(saved)).set("path", path).set("bytes", fileSize(path));
    };
    if (!o.large()) return done(saveProject(path, doc, thumb, o, nullptr, {}));
    if (jobs_.busy("save")) throw Error("The project is still being saved.");
    const int id = jobs_.work("save", "Saving " + fileName(path), Json::object().set("path", path), [=](const CancelFlag& c, const std::function<void(const std::string&, double)>& p) { return done(saveProject(path, doc, thumb, o, &c, p)); });
    return Json::object().set("job", id);
  }
  Json autosave(const Json& in) {
    const std::string f = joinPath(dataDir(), "autosave.json");
    if (in["clear"].boolean()) removeFile(f);
    else writeText(f, Json::object().set("name", in["name"]).set("time", in["time"]).set("doc", in["doc"]).set("history", in["history"]).dump());
    return Json::object();
  }

  // ---- other programs
  std::string blenderPath() {
    std::lock_guard<std::mutex> l(m_);
    std::string b = settings_["blender"].string("");
    if (fileExt(b) == "app") b = joinPath(b, "Contents/MacOS/Blender");
    return !b.empty() && exists(b) ? b : findBlender();
  }
  // Makes a .blend file with Blender's own program.
  Json blender(const Json& in) {
    const std::string b = blenderPath(), out = in["path"].string("");
    if (b.empty()) throw Error("Blender wasn't found. Install it, or choose its program under Settings.");
    if (!isAbsolute(out)) throw Error("Choose where to save the .blend file.");
    const std::string file = joinPath(dataDir(), "work/blender-" + std::to_string(getpid()) + ".json");
    makeDirs(parentPath(file));
    if (!writeText(file, Json::object().set("scene", in["scene"]).set("frame", in["frame"]).dump())) throw Error("Can't write to " + dataDir());
    std::string err;
    const int id = jobs_.run("blender", "Making " + fileName(out), {b, "--background", "--factory-startup", "--python-exit-code", "1", "--python", resource("integrations/blender/build_scene.py"), "--", file, out},
                             Json::object().set("path", out).set("open", in["open"]).set("program", b), err);
    if (!id) throw Error("Blender could not be started: " + err);
    if (in["open"].boolean())
      std::thread([this, id, b, out] {
        while (jobs_.get(id)["state"].string("") == "running") std::this_thread::sleep_for(std::chrono::milliseconds(200));
        if (jobs_.get(id)["state"].string("") != "done") return;
        std::string e;
        static std::vector<std::unique_ptr<Process>> opened;  // must outlive this program
        if (auto p = Process::start({b, out}, {}, e)) p.release();
      }).detach();
    return Json::object().set("job", id);
  }
  // The add-on for Blender as a ZIP that Blender installs, or the script for Maya.
  Json tools(const Json& in) {
    const std::string out = in["path"].string("");
    if (!isAbsolute(out)) throw Error("Choose where to save it.");
    const auto read = [](const std::string& f) {
      bool ok = false;
      std::string t = readText(resource("integrations/" + f), &ok);
      if (!ok) throw Error("integrations/" + f + " is missing from this installation.");
      return t;
    };
    std::string err;
    if (in["for"].string() == "maya") {
      if (!writeText(out, read("maya/quasivol_maya.py"))) throw Error("Can't write " + out);
      return Json::object().set("path", out);
    }
    mb::ThreadPool pool(2);
    mb::ZipWriter zip;
    bool ok = zip.open(out + ".saving", err);
    for (const char* f : {"__init__.py", "blender_manifest.toml", "build.py", "cube.py"}) {
      const std::string t = read(std::string("blender/quasivol_studio/") + f);
      ok = ok && zip.addData(pool, t.data(), t.size(), std::string("quasivol_studio/") + f, [](double) {}, err, 6);
    }
    if (!ok || !zip.finish(pool, out, false, [](double) {}, err)) throw Error("The add-on could not be saved: " + err);
    return Json::object().set("path", out);
  }

  // Writes a script that builds the scene in Maya.
  Json maya(const Json& in) {
    const std::string out = in["path"].string("");
    if (!isAbsolute(out)) throw Error("Choose where to save the Maya script.");
    bool ok = false;
    const std::string script = readText(resource("integrations/maya/quasivol_maya.py"), &ok);
    if (!ok) throw Error("The Maya script is missing from this installation.");
    const std::string data = in["scene"].dump();
    // A single file to run in Maya's Script Editor: the tool, and this scene.
    if (!writeText(out, script + "\n\n# ---- the scene, written by QuasiVol Studio\nimport_scene(json.loads(r'''" + [&] {
          std::string e;
          for (const char c : data) e += c == '\'' ? std::string("\\u0027") : std::string(1, c);
          return e;
        }() + "'''))\n"))
      throw Error("Can't write " + out);
    return Json::object().set("path", out);
  }
};

const char* kUsage = R"(usage: quasivol [serve] [options]     open the app in a web browser

  --port N       use this port (default: any free one)
  --window       open it in a window of its own, if Edge, Chrome or Chromium is there
  --no-open      print the address instead of opening a browser
  --stay         keep running after the page is closed
  --app          for wrapper apps: print the address, end when the input closes
)";
}  // namespace

std::string findBlender() {
  if (const std::string e = env("BLENDER"); !e.empty()) {
    const std::string p = findProgram(e);
    if (!p.empty()) return p;
    if (exists(e)) return e;
  }
#ifdef _WIN32
  for (const char* v : {"ProgramFiles", "ProgramW6432"}) {
    const std::string root = env(v) + "/Blender Foundation";
    auto dirs = listDir(root).dirs;
    for (size_t i = dirs.size(); i-- > 0;)
      if (const std::string p = joinPath(root, dirs[i] + "/blender.exe"); exists(p)) return p;
  }
#else
  if (std::string(kSystem) == "linux")
    if (const std::string p = findProgram("blender"); !p.empty()) return p;
  for (const char* pattern : {"/Applications/Blender*.app/Contents/MacOS/Blender", "~/Applications/Blender*.app/Contents/MacOS/Blender", "/opt/blender*/blender", "~/blender*/blender", "~/Downloads/blender*/blender",
                              "/snap/bin/blender"}) {
    glob_t g{};
    std::string found;
    if (glob(expandHome(pattern).c_str(), 0, nullptr, &g) == 0 && g.gl_pathc > 0) found = g.gl_pathv[g.gl_pathc - 1];
    globfree(&g);
    if (!found.empty()) return found;
  }
#endif
  return findProgram("blender");
}

// quasivol serve: starts the server and opens the window.
int serveMain(const std::vector<std::string>& args) {
  int port = 0;
  std::string file;
  bool openPage = true, stay = false, app = false, ownWindow = false;
  for (size_t i = 0; i < args.size(); i++) {
    if (args[i] == "--port" && i + 1 < args.size()) port = std::atoi(args[++i].c_str());
    else if (args[i] == "--file" && i + 1 < args.size()) file = absolutePath(args[++i]);
    else if (args[i] == "--no-open") openPage = false;
    else if (args[i] == "--stay") stay = true;
    else if (args[i] == "--window") ownWindow = true;
    else if (args[i] == "--app") app = true, openPage = false;
    else return std::fputs(kUsage, args[i] == "--help" || args[i] == "-h" ? stdout : stderr), args[i] == "--help" || args[i] == "-h" ? 0 : 2;
  }
  if (!exists(resource("ui/index.html"))) return std::fprintf(stderr, "error: the ui folder is missing next to the program (looked in %s)\n", resourceDir().c_str()), 1;
  // Drafts of earlier sessions that didn't end normally.
  for (const auto& d : listDir(dataDir()).dirs)
    if (d.rfind("drafts-", 0) == 0 || d.rfind("view-", 0) == 0) {
      std::error_code ec;
      const auto p = fsPath(joinPath(dataDir(), d));
      if (std::filesystem::file_time_type::clock::now() - std::filesystem::last_write_time(p, ec) > std::chrono::hours(48) && !ec) std::filesystem::remove_all(p, ec);
    }
  static Studio studio;
  static HttpServer server;
  studio.openFirst = file;
  // How to open it again after work without a window. A wrapper app is the one around this program.
  if (app) {
#ifdef __APPLE__
    const std::string self = executablePath();
    if (const size_t e = self.rfind(".app/Contents/MacOS/"); e != std::string::npos) studio.reopen = {"/usr/bin/open", "-a", self.substr(0, e + 4)};
#endif
  } else if (openPage) {
    studio.reopen = ownWindow ? std::vector<std::string>{lastingPath(), "open"} : std::vector<std::string>{lastingPath(), "serve"};
  }
  std::string err;
  port = server.listen(port, err);
  if (!port) return std::fprintf(stderr, "error: %s\n", err.c_str()), 1;
  const std::string url = "http://127.0.0.1:" + std::to_string(port) + "/?k=" + studio.token;
  static std::atomic<bool> quit{false};
  std::signal(SIGINT, [](int) { quit = true; });
  std::signal(SIGTERM, [](int) { quit = true; });
  std::thread([] { server.run([](const HttpRequest& q) { return studio.handle(q); }); }).detach();
  std::printf("%s%s\n", app ? "" : "QuasiVol Studio is running at ", url.c_str());
  std::fflush(stdout);
  const double opened = now();
  std::unique_ptr<Process> window;
  if (openPage && ownWindow) window = openWindow(url, joinPath(dataDir(), "window"));
  if (openPage && !window) openInBrowser(url);
  if (app)
    std::thread([] {
      char c;
      while (px::read(0, &c, 1) > 0) {}
      quit = true;
    }).detach();
  // In a browser there is no window to close, so it ends when the page is gone.
  while (!quit) {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    if (studio.leave) {
      std::this_thread::sleep_for(std::chrono::milliseconds(700));  // the page hears the answer and closes itself
      if (window) window->kill();
      break;
    }
    if (!app && !stay && !studio.busy() && now() - studio.lastRequest > 180) break;
    if (window && !window->running()) {
      // Closed: a bake that is still running is finished first.
      if (now() - opened > 4 && studio.lastRequest > opened) {
        if (!studio.busy()) break;
        continue;
      }
      // At once: either a window that was open already has taken the page over, or it didn't work.
      if (now() - opened < 6 && studio.lastRequest <= opened) continue;
      if (studio.lastRequest <= opened) openInBrowser(url);
      window.reset();
    }
  }
  studio.shutDown();
  std::error_code ec;
  // Small copies of pictures; a headless render that has just begun has none yet and makes the folder itself.
  for (const auto& d : listDir(dataDir()).dirs)
    if (d.rfind("view-" + std::to_string(getpid()) + "-", 0) == 0) std::filesystem::remove_all(fsPath(joinPath(dataDir(), d)), ec);
  if (!studio.keepDrafts) std::filesystem::remove_all(fsPath(joinPath(dataDir(), "drafts-" + std::to_string(getpid()))), ec);
  std::fflush(stdout);
  std::_Exit(0);
}

}  // namespace qv
