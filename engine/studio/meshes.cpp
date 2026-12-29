// Finds meshes and folders of frames for Fractalize, and asks Blender for the formats that only
// it can read.
#include "meshes.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <map>
#include <thread>

#include "../mesh/mandelbox.h"
#include "../mesh/mesh.h"
#include "../platform/platform.h"
#include "../platform/posix.h"
#include "studio.h"

namespace qv {

namespace {
namespace fs = std::filesystem;
fs::path fsPath(const std::string& p) { return fs::path(reinterpret_cast<const char8_t*>(p.c_str())); }

std::vector<std::string> meshFiles(const std::string& folder) {
  std::vector<std::string> out;
  std::error_code ec;
  for (fs::directory_iterator i(fsPath(folder), fs::directory_options::skip_permission_denied, ec), end; !ec && i != end; i.increment(ec)) {
    const auto n = i->path().filename().u8string();
    const std::string name(n.begin(), n.end());
    if (!name.empty() && name[0] != '.' && mb::readsDirectly(name) && i->is_regular_file(ec)) out.push_back(name);
  }
  std::sort(out.begin(), out.end());
  return out;
}

// Runs read_mesh.py and returns its JSON.
Json ask(const std::string& blender, const std::string& path, const std::vector<std::string>& more, const CancelFlag* cancel, const std::function<void(const std::string&, double)>& progress) {
  static std::atomic<int> number{0};
  const std::string result = joinPath(dataDir(), "work/mesh-" + std::to_string(getpid()) + "-" + std::to_string(number++) + ".txt");
  makeDirs(parentPath(result));
  removeFile(result);
  std::vector<std::string> a{blender, "--background", "--factory-startup", "--disable-autoexec", "--python", resource("integrations/blender/read_mesh.py"), "--", path, "--result-file", result};
  a.insert(a.end(), more.begin(), more.end());
  std::string err, line;
  Process::Options o;
  o.pipeOut = o.mergeErr = true;
  const auto p = Process::start(a, o, err);
  if (!p) throw Error("Blender could not be started: " + err);
  std::atomic<bool> over{false};
  std::thread stop([&] {
    while (!over && !(cancel && cancel->on())) std::this_thread::sleep_for(std::chrono::milliseconds(60));
    if (!over) p->kill();
  });
  char buf[4096];
  for (long n; (n = p->readSome(buf, sizeof buf)) > 0;)
    for (long i = 0; i < n; ++i) {
      if (buf[i] != '\n') {
        if (line.size() < 4096) line += buf[i];
        continue;
      }
      int at = 0, all = 0;
      if (progress && std::sscanf(line.c_str(), "QUASIVOL_FRAME %d %d", &at, &all) == 2 && all > 0) progress("Reading frame " + std::to_string(at) + " of " + std::to_string(all), double(at) / all);
      line.clear();
    }
  p->wait();
  over = true;
  stop.join();
  const std::string t = readText(result);
  removeFile(result);
  checkCancel(cancel);
  if (t.rfind("error: ", 0) == 0) throw Error(t.substr(7, t.find('\n') - 7));
  const std::string mark = "QUASIVOL_MESH ";
  Json r;
  if (t.rfind(mark, 0) != 0 || !Json::parse(t.substr(mark.size(), t.find('\n') - mark.size()), r, err)) throw Error("Blender could not read " + fileName(path) + ".");
  return r;
}

// Old conversions make room for new ones.
void tidy(const std::string& folder, const std::string& keep) {
  struct One {
    fs::path path;
    fs::file_time_type time;
    uint64_t size;
  };
  std::vector<One> all;
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(fsPath(folder), ec))
    if (e.is_regular_file(ec)) all.push_back({e.path(), e.last_write_time(ec), e.file_size(ec)});
  std::sort(all.begin(), all.end(), [](const One& a, const One& b) { return a.time > b.time; });
  uint64_t sum = 0;
  const auto now = fs::file_time_type::clock::now();
  for (const One& o : all) {
    sum += o.size;
    // A week, because a project that isn't saved yet may still use it.
    if (sum > (uint64_t(4) << 30) && o.path != fsPath(keep) && now - o.time > std::chrono::hours(24 * 7)) fs::remove(o.path, ec);
  }
}
}  // namespace

// The numbered frames in a folder, as one name with # signs.
std::string meshInFolder(const std::string& folder) {
  const auto files = meshFiles(folder);
  if (files.empty()) throw Error("There is no mesh in " + fileName(folder) + " that can be read directly. Use OBJ, STL, PLY or glTF files.");
  // The most files that have the same name apart from their number.
  std::map<std::string, std::vector<std::string>> sets;
  for (const auto& f : files) {
    std::string s = fileStem(f);
    while (!s.empty() && s.back() >= '0' && s.back() <= '9') s.pop_back();
    sets[s + "|" + fileExt(f)].push_back(f);
  }
  const std::vector<std::string>* best = nullptr;
  for (const auto& [k, v] : sets)
    if (!best || v.size() > best->size()) best = &v;
  if (best->size() == 1 && files.size() > 1) throw Error("The files in " + fileName(folder) + " aren't numbered, so their order isn't clear. Name them like mesh_001.obj, mesh_002.obj, or choose a single file.");
  const std::string first = joinPath(folder, best->front());
  if (best->size() > 1 && mb::MeshSource::open(first)->frames != int(best->size()))
    throw Error("The numbers of the files in " + fileName(folder) + " have gaps, so some frames are missing. They must follow each other, like mesh_001.obj, mesh_002.obj.");
  return first;
}

// What the page shows about a mesh: frames, triangles, holes, UV map.
Json describeMesh(const std::string& path) {
  const auto s = mb::MeshSource::open(path);
  const mb::Mesh m = s->at(0);
  if (!m.triangles()) throw Error("There are no faces in " + fileName(path) + ".");
  // The space that the whole movement needs, where the box of the first frame goes from 0 to 1.
  double lo[3], hi[3], all[2][3];
  const int step = std::max(1, s->frames / 60);
  for (int f = 0; f < s->frames; f += step) {
    double a[3] = {1e30, 1e30, 1e30}, b[3] = {-1e30, -1e30, -1e30};
    for (const auto& p : f ? s->at(f).points : m.points) {
      const double q[3] = {p.x, s->yUp ? -p.z : p.y, s->yUp ? p.y : p.z};
      for (int k = 0; k < 3; ++k) a[k] = std::min(a[k], q[k]), b[k] = std::max(b[k], q[k]);
    }
    for (int k = 0; k < 3; ++k) {
      if (!f) lo[k] = all[0][k] = a[k], hi[k] = all[1][k] = b[k];
      all[0][k] = std::min(all[0][k], a[k]), all[1][k] = std::max(all[1][k], b[k]);
    }
  }
  int boxes, others;
  mb::BoxParts::count(m.points, m.corners, boxes, others);
  const double most = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2], 1e-9});
  Json room = Json::array();
  for (int e = 0; e < 2; ++e) {
    Json c = Json::array();
    for (int k = 0; k < 3; ++k) c.push((all[e][k] - lo[k]) / std::max(hi[k] - lo[k], 0.05 * most));
    room.push(c);
  }
  return Json::object().set("room", room).set("mesh", path).set("frames", s->frames).set("fps", s->fps).set("triangles", int(m.triangles())).set("uv", !m.uv.empty()).set("boxes", boxes).set("others", others).set("handles", mb::handlesOf(m.points, m.corners)).set("follows", s->matched ? "points" : s->guided ? "guide" : "place");
}

Json listMeshes(const std::string& blender, const std::string& path) {
  Json r = ask(blender, path, {"--list"}, nullptr, {});
  if (!r["objects"].size()) throw Error("There is no mesh in " + fileName(path) + ".");
  return r;
}

// Where the converted copy of a file is kept. A changed file gets another name.
std::string convertedMesh(const std::string& path, const std::string& object) {
  std::error_code ec;
  const auto t = fs::last_write_time(fsPath(path), ec);
  const std::string about = path + "\n" + std::to_string(ec ? 0LL : static_cast<long long>(t.time_since_epoch().count())) + "\n" + std::to_string(fileSize(path)) + "\n" + object + "\n1";
  uint64_t h = 1469598103934665603ull;
  for (const char c : about) h = (h ^ uint8_t(c)) * 1099511628211ull;
  char hex[24];
  std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(h));
  std::string name = object.empty() ? fileStem(path) : object;
  for (char& c : name)
    if (static_cast<unsigned char>(c) < 32 || std::string("/\\:*?\"<>|.").find(c) != std::string::npos) c = '_';
  if (name.size() > 60) name = "mesh";
  return joinPath(dataDir(), "meshes/" + name + "-" + hex + ".qvmesh");
}

// Lets Blender write the mesh of one object, with its modifiers, for all frames.
Json convertMesh(const std::string& blender, const std::string& path, const std::string& object, const CancelFlag* cancel, const std::function<void(const std::string&, double)>& progress) {
  const std::string out = convertedMesh(path, object);
  std::error_code ec;
  if (exists(out)) {
    try {
      const Json r = describeMesh(out);
      fs::last_write_time(fsPath(out), fs::file_time_type::clock::now(), ec);
      return r;
    } catch (std::exception&) {  // damaged: make it again
    }
  }
  if (!makeDirs(parentPath(out))) throw Error("Can't write to " + dataDir());
  std::vector<std::string> a{"--mesh", out};
  if (!object.empty()) a.insert(a.end(), {"--object", object});
  try {
    ask(blender, path, a, cancel, progress);
  } catch (...) {
    removeFile(out + ".part");
    throw;
  }
  tidy(parentPath(out), out);
  return describeMesh(out);
}

// quasivol mesh.
int meshMain(const std::vector<std::string>& args) {
  std::string file, object, out;
  bool list = false, bad = args.empty(), help = false;
  for (size_t i = 0; i < args.size(); ++i) {
    if (args[i] == "--object" && i + 1 < args.size()) object = args[++i];
    else if ((args[i] == "-o" || args[i] == "--output") && i + 1 < args.size()) out = args[++i];
    else if (args[i] == "--list") list = true;
    else if (args[i] == "--help" || args[i] == "-h") help = true;
    else if (args[i][0] == '-' || !file.empty()) bad = true;
    else file = args[i];
  }
  if (help || bad || file.empty() || (!list && out.empty())) {
    std::fputs("usage: quasivol mesh FILE --list                             the objects in a .blend, FBX, Alembic, USD or Collada file\n"
               "       quasivol mesh FILE -o OUT.qvmesh [--object NAME]      every frame of it, for quasivol bake --mesh OUT.qvmesh\n\n"
               "Needs Blender. OBJ, STL, PLY and glTF files can be baked directly.\n", help ? stdout : stderr);
    return help ? 0 : 2;
  }
  try {
    file = absolutePath(file);
    if (!exists(file)) throw Error("The file " + fileName(file) + " can't be found.");
    if (!mb::readsWithBlender(file)) throw Error("Only .blend, FBX, Alembic, USD and Collada files need this. Give others to: quasivol bake --mesh FILE");
    const std::string b = findBlender();
    if (b.empty()) throw Error("Blender wasn't found. Install it, or name its program in the environment variable BLENDER.");
    if (list) {
      const Json r = listMeshes(b, file);
      for (const Json& o : r["objects"].items()) std::printf("%s\n", o["name"].string().c_str());
      return 0;
    }
    std::vector<std::string> a{"--mesh", absolutePath(out)};
    if (!object.empty()) a.insert(a.end(), {"--object", object});
    const Json r = ask(b, file, a, nullptr, {});
    std::printf("%s, %lld frames\n", out.c_str(), static_cast<long long>(r["frames"].integer()));
    return 0;
  } catch (std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
  }
}

}  // namespace qv
