// Opens and saves .quasi files, packs volumes, meshes, code and pictures into them, and unpacks
// them safely.
#include "project.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <initializer_list>
#include <map>
#include <set>

#include "../bake/bake_main.h"
#include "../bake/common.h"
#include "../bake/zipper.h"
#include "../mesh/mesh.h"
#include "../platform/platform.h"
#include "../platform/posix.h"
#include "../volume/source.h"
#include "scene.h"

namespace qv {

namespace {
const std::string kPacked = "packed:";
}  // namespace

std::string safeName(std::string s) {
  for (char& c : s)
    if (static_cast<unsigned char>(c) < 32 || std::string("/\\:*?\"<>|").find(c) != std::string::npos) c = '_';
  return s.empty() || s[0] == '.' ? "_" + s : s;
}

namespace {
// Every place in a project that names a file of the scene.
void eachPath(Json& doc, const std::function<void(Json& holder, const char* key, bool volume)>& fn) {
  if (!doc["scene"].isObject()) return;
  Json& scene = doc.at("scene");
  if (scene["volumes"].isArray())
    for (Json& v : scene.at("volumes").items()) fn(v, "path", true);
  if (scene["environment"].isObject()) fn(scene.at("environment"), "hdriPath", false);
}
std::string stem(const std::string& path) { return fileStem(path); }
}  // namespace

PackOptions PackOptions::from(const Json& j) {
  PackOptions o;
  // Until 0.1.31 there was only one switch, for everything that is large.
  o.volumes = j["volumes"].boolean();
  o.sequences = j["sequences"].boolean(o.volumes);
  o.mesh = j["mesh"].boolean(o.volumes);
  o.meshFrames = j["meshFrames"].boolean(o.volumes);
  o.images = j["images"].boolean(o.volumes);
  o.code = j["code"].boolean(true);
  o.thumbnail = j["thumbnail"].boolean(true);
  auto pick = [](const std::string& s, std::initializer_list<const char*> names) {
    int i = 0;
    for (const char* n : names) {
      if (s == n) return i;
      i++;
    }
    return 0;
  };
  o.compression = pick(j["compression"].string(""), {"none", "fast", "balanced", "smallest"});
  o.precision = pick(j["precision"].string(""), {"exact", "high", "compact"});
  return o;
}

namespace {
bool isPacked(const std::string& path) { return path.find("::") != std::string::npos; }
int zipLevel(const PackOptions& o) { return o.compression == 0 ? 0 : o.compression == 1 ? 1 : o.compression == 2 ? 6 : 9; }
// Whether a volume's place holds several frames. A file that is missing counts as one.
bool hasFrames(const std::string& path) {
  try {
    return FrameSource(path).isSequence();
  } catch (std::exception&) {
    return isDir(path) || fileName(path).find('#') != std::string::npos;
  }
}
bool wanted(const PackOptions& o, const std::string& path, bool volume) {
  if (!volume) return o.images;
  return o.volumes == o.sequences ? o.volumes : hasFrames(path) ? o.sequences : o.volumes;
}
bool meshMoves(const std::string& path) {
  try {
    return mb::MeshSource::open(path)->frames > 1;
  } catch (std::exception&) {
    return isDir(path);
  }
}

// How the packed files of a project were written: the same choice gives the same bytes. Saved as
// "packedWith" in project.json, so that the next save can copy them instead of packing them again.
const char* const kCompressions[] = {"none", "fast", "balanced", "smallest"};
const char* const kPrecisions[] = {"exact", "high", "compact"};
Json packedWith(const PackOptions& o) { return Json::object().set("compression", kCompressions[o.compression]).set("precision", kPrecisions[o.precision]); }
struct PackedWith {
  int compression = -1, precision = -1;  // -1: not known, as in projects of 0.1.42 and before
};
PackedWith packedWithIn(const std::string& archive) {
  PackedWith w;
  try {
    const auto z = ZipArchive::open(archive);
    const int i = z->find("project.json");
    Json j;
    std::string err;
    if (i < 0 || !Json::parse(z->read(i)->text(), j, err) || !j["packedWith"].isObject()) return w;
    auto pick = [](const std::string& s, const auto& names) {
      for (int k = 0; k < int(std::size(names)); k++)
        if (s == names[k]) return k;
      return -1;
    };
    w.compression = pick(j["packedWith"]["compression"].string(""), kCompressions);
    w.precision = pick(j["packedWith"]["precision"].string(""), kPrecisions);
  } catch (std::exception&) {
  }
  return w;
}
// Whether a file packed in another project can be copied as it is. Volumes depend on the compression and
// the precision, pictures only on the compression.
class Copies {
 public:
  explicit Copies(const PackOptions& o) : o_(o) {}
  bool alike(const std::string& source, bool volume) {
    const size_t at = source.find("::");
    if (at == std::string::npos) return false;
    const std::string archive = source.substr(0, at);
    auto i = known_.find(archive);
    if (i == known_.end()) i = known_.emplace(archive, packedWithIn(archive)).first;
    return i->second.compression == o_.compression && (!volume || i->second.precision == o_.precision);
  }

 private:
  const PackOptions& o_;
  std::map<std::string, PackedWith> known_;
};
}  // namespace

// Everything a project uses, with sizes and whether it is there.
Json projectFiles(const Json& given) {
  Json doc = given, all = Json::array();
  auto add = [&](const char* kind, const std::string& name, const std::string& path, double bytes, int frames, bool missing) {
    all.push(Json::object().set("kind", kind).set("name", name).set("path", path).set("bytes", bytes).set("frames", frames).set("missing", missing).set("inside", isPacked(path)));
  };
  std::set<std::string> seen;
  eachPath(doc, [&](Json& h, const char* key, bool volume) {
    const std::string p = h[key].string("");
    if (p.empty() || p.rfind("effect:", 0) == 0 || !seen.insert(p).second) return;
    const std::string name = volume ? h["name"].string(fileName(p)) : fileName(p);
    if (!volume) return add("images", name, p, double(fileSize(p)), 1, !isPacked(p) && !exists(p));
    try {
      const FrameSource s(p);
      double bytes = 0;
      for (const int f : s.frames) bytes += double(s.bytes(f));
      add(s.isSequence() ? "sequences" : "volumes", name, p, bytes, int(s.frames.size()), s.frames.empty());
    } catch (std::exception&) {
      add(hasFrames(p) ? "sequences" : "volumes", name, p, 0, 0, true);
    }
  });
  const Json& set = doc["fractal"]["settings"];
  if (const std::string m = set["mesh"].string(""); !m.empty()) {
    const double bytes = double(fileSize(m));
    const bool there = exists(m);
    add(there && meshMoves(m) ? "meshFrames" : "mesh", fileName(m), m, bytes, 1, !there);
  }
  if (const std::string k = set["kernel"].string(""); !k.empty() && !isInside(k, resource("kernels"))) add("code", fileName(k), k, double(fileSize(k)), 1, !exists(k));
  return all;
}

// Reads a project and finds its files again, also if the folder was moved.
OpenedProject openProject(const std::string& path) {
  OpenedProject r;
  std::string err;
  if (!exists(path)) throw Error("The project " + fileName(path) + " can't be found.");
  const std::string folder = parentPath(path);
  if (fileExt(path) == "voltracer") {
    Json scene;
    if (!Json::parse(readText(path), scene, err) || !scene["volumes"].isArray()) throw Error(fileName(path) + " is not a VolTracer project.");
    r.doc = Json::object().set("app", "QuasiVol Studio").set("format", kProjectFormat).set("name", stem(path));
    r.doc.set("scene", Scene::from(scene).json());
    r.notes.push_back("Imported a VolTracer scene. Save it to make it a QuasiVol project.");
  } else {
    // Projects without packed volumes may also be plain JSON, like the examples.
    std::string text;
    if (const BlobRef b = Blob::map(path); b->size() && b->data()[0] == '{') {
      text = b->text();
    } else {
      std::shared_ptr<ZipArchive> z;
      try {
        z = ZipArchive::open(path);
      } catch (Error&) {
        throw Error(fileName(path) + " is not a QuasiVol project, or it is damaged.");
      }
      const int i = z->find("project.json");
      if (i < 0) throw Error(fileName(path) + " is not a QuasiVol project.");
      if (z->entries[size_t(i)].size > (256u << 20)) throw Error(fileName(path) + " is damaged: its settings are far too large.");
      text = z->read(i)->text();
    }
    if (!Json::parse(text, r.doc, err) || !r.doc.isObject() || r.doc["app"].string("") != "QuasiVol Studio") throw Error(fileName(path) + " is not a QuasiVol project" + (err.empty() ? "." : ": " + err));
    if (r.doc["format"].integer(1) > kProjectFormat) r.notes.push_back("This project is from a newer version. Anything new in it was skipped.");
    r.doc.at("scene") = (r.doc["scene"].isObject() ? Scene::from(r.doc["scene"]) : Scene::standard()).json();
  }
  std::set<std::string> missing;
  eachPath(r.doc, [&](Json& h, const char* key, bool) {
    std::string p = h[key].string("");
    if (p.empty()) return;
    if (p.rfind(kPacked, 0) == 0) p = path + "::" + p.substr(kPacked.size());
    else {
      if (!isAbsolute(p)) p = absolutePath(joinPath(folder, p));
      // A file that moved together with its project is found next to it.
      const std::string beside = joinPath(folder, fileName(p));
      const bool pattern = fileName(p).find('#') != std::string::npos;
      if (!pattern && !exists(p)) {
        if (exists(beside)) p = beside;
        else missing.insert(fileName(p));
      }
    }
    h.set(key, p);
  });
  for (const auto& m : missing) r.notes.push_back("The file " + m + " wasn't found. Choose it again in the Scene page.");

  // The mesh of Fractalize. One that travels inside the project is put into the data folder.
  if (r.doc["fractal"]["settings"]["mesh"].isString()) {
    Json& s = r.doc.at("fractal").at("settings");
    std::string m = s["mesh"].string();
    if (m.rfind(kPacked, 0) == 0) {
      try {
        const BlobRef b = openBytes(path + "::" + m.substr(kPacked.size()));
        uint64_t h = 1469598103934665603ull;
        for (size_t i = 0; i < b->size(); i++) h = (h ^ b->data()[i]) * 1099511628211ull;
        char hex[24];
        std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(h));
        const std::string at = joinPath(dataDir(), std::string("meshes/") + hex + "-" + safeName(fileName(m)));
        if (fileSize(at) != b->size() && (!makeDirs(parentPath(at)) || !writeText(at, std::string(reinterpret_cast<const char*>(b->data()), b->size())))) throw Error("");
        m = at;
      } catch (Error&) {
        r.notes.push_back("The mesh in this project could not be unpacked. Choose it again on the Fractal page.");
      }
    } else if (!m.empty()) {
      if (!isAbsolute(m)) m = absolutePath(joinPath(folder, m));
      if (const std::string beside = joinPath(folder, fileName(m)); !exists(m)) {
        if (exists(beside)) m = beside;
        else r.notes.push_back("The mesh " + fileName(m) + " wasn't found. Choose it again on the Fractal page.");
      }
    }
    s.set("mesh", m);
    if (Json& f = r.doc.at("fractal"); f["mesh"].isObject())
      if (const std::string from = f["mesh"]["file"].string(""); !from.empty() && !isAbsolute(from))
        if (const std::string at = absolutePath(joinPath(folder, from)); exists(at)) f.at("mesh").set("file", at);
  }

  // A formula in Python, C++ or Lean travels inside the project as text. It is
  // put into the data folder here, but only a bake that the user starts and
  // confirms ever runs it.
  if (r.doc["fractal"].isObject()) {
    Json& f = r.doc.at("fractal");
    // Which program runs a formula is a matter of this computer. A project that
    // names one could start anything as soon as it is opened.
    if (f["settings"].isObject()) f.at("settings").erase("kernel_tool");
    if (const std::string b = f["baked"]["path"].string(""); !b.empty() && !isAbsolute(b)) f.at("baked").set("path", absolutePath(joinPath(folder, b)));
    const Json& k = f["kernelSource"];
    if (const std::string at = f["settings"]["kernel"].string(""); k.isNull() && at.rfind("kernels/", 0) == 0 && at.find("..") == std::string::npos && exists(resource(at))) f.at("settings").set("kernel", resource(at));
    if (std::string at = f["settings"]["kernel"].string(""); k.isNull() && !at.empty() && f["settings"].isObject()) {
      // Not packed: only its place is known.
      if (!isAbsolute(at)) at = absolutePath(joinPath(folder, at));
      if (const std::string beside = joinPath(folder, fileName(at)); !exists(at) && exists(beside)) at = beside;
      if (!exists(at)) r.notes.push_back("The code file " + fileName(at) + " wasn't found. Choose it again on the Fractal page.");
      f.at("settings").set("kernel", at);
    }
    if (k["text"].isString() && f["settings"].isObject()) {
      Json& s = f.at("settings");
      std::string at = s["kernel"].string("");
      if (!at.empty() && !isAbsolute(at)) at = absolutePath(joinPath(folder, at));
      bool ok = false;
      const std::string there = at.empty() ? "" : readText(at, &ok);
      if (!ok || there != k["text"].string()) {
        uint64_t h = 1469598103934665603ull;
        for (const char c : k["text"].string()) h = (h ^ uint8_t(c)) * 1099511628211ull;
        char hex[24];
        std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(h));
        const std::string dir = joinPath(dataDir(), std::string("project-kernels/") + hex);
        at = joinPath(dir, safeName(k["name"].string("kernel")));
        if (!makeDirs(dir) || !writeText(at, k["text"].string())) r.notes.push_back("The project's own formula could not be unpacked.");
      }
      s.set("kernel", at);
      f.set("kernelFromProject", true);
    }
  }
  r.doc.set("path", path);
  return r;
}

namespace {
// Puts one volume into the archive. With a precision or a good compression, the small-block
// compression inside the VDB is undone first (and values rounded): the ZIP then finds much more to save.
bool packFrame(mb::ZipWriter& zip, mb::ThreadPool& pool, const BlobRef& b, const std::string& name, const std::string& temp, const PackOptions& o, const CancelFlag* cancel,
               const std::function<void(double)>& tell, std::string& err) {
  const int level = zipLevel(o), steps = o.precision == 0 ? 0 : o.precision == 1 ? 1023 : 255;
  if (steps == 0 && o.compression < 2) return zip.addData(pool, b->data(), b->size(), name, tell, err, level);
  const VdbFile v(b);
  int fd = px::open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) throw Error("Can't write in the folder " + parentPath(temp) + ".");
  char e[VT_ERR_LEN] = "";
  std::function<void(double)> half = [&](double q) { tell(q * 0.6); };
  const int ok = vt_vdb_repack(v.handle(), steps, o.compression >= 1, cpuCount(), cancel ? &cancel->value : nullptr,
                               [](void* u, double q) { (*static_cast<std::function<void(double)>*>(u))(q); }, &half,
                               [](void* u, const void* p, size_t k) -> int32_t {
                                 const char* c = static_cast<const char*>(p);
                                 while (k) {
                                   const auto w = px::write(*static_cast<int*>(u), c, std::min<size_t>(k, 1 << 26));
                                   if (w <= 0) return 0;
                                   c += w, k -= size_t(w);
                                 }
                                 return 1;
                               },
                               &fd, nullptr, e);
  px::close(fd);
  const bool added = ok && zip.addFile(pool, temp, name, [&](double q) { tell(0.6 + 0.4 * q); }, err, level);
  removeFile(temp);
  if (!ok) {
    checkCancel(cancel);
    throw Error(e);
  }
  return added;
}

// The frames of a running bake, while a project is being written.
struct LiveFrames {
  std::function<int(mb::FrameTaker&)> bake;
  int code = 1;             // what it ended with
  std::vector<int> frames;  // what is packed
  std::string path;         // where the project went
};
// One message for the app, as the bake sends them.
void send(const char* event, Json j) {
  j.set("event", event);
  std::printf("@%s\n", j.dump().c_str());
  std::fflush(stdout);
}
// Packs a frame, reads it back, and only then deletes the file.
class FramePacker : public mb::FrameTaker {
 public:
  FramePacker(mb::ZipWriter& zip, mb::ThreadPool& pool, std::string folder, std::string temp, const PackOptions& o, LiveFrames& now)
      : zip_(zip), pool_(pool), folder_(std::move(folder)), temp_(std::move(temp)), o_(o), now_(now) {}
  bool take(int frame, int count, const std::string& path, std::string& err) override {
    CancelFlag stop;
    double sent = 0;
    const auto tell = [&](double q) {
      if (mb::g_interrupted.load()) stop.cancel();
      if (mb::nowSeconds() - sent < 0.15) return;
      sent = mb::nowSeconds();
      send("progress", Json::object().set("frame", frame).set("index", int(now_.frames.size()) + 1).set("count", count).set("phase", "Packing").set("fraction", q));
    };
    bool ok = false;
    try {
      const BlobRef b = Blob::map(path);
      if (packFrame(zip_, pool_, b, name(path), temp_, o_, &stop, tell, err) && !(ok = zip_.checkLast(err))) zip_.removeLast();
    } catch (Cancelled&) {
      err = "interrupted";
    } catch (std::exception& e) {
      err = e.what();
    }
    // Also when it failed: a full disk needs the room, and the frame can be baked again.
    removeFile(path);
    if (ok) now_.frames.push_back(frame);
    return ok;
  }
  bool repeat(int frame, const std::string& path, const std::string& same, std::string& err) override {
    if (!zip_.addLink(name(path), fileName(name(same)), err)) return false;
    now_.frames.push_back(frame);
    return true;
  }

 private:
  std::string name(const std::string& path) const { return folder_ + safeName(fileName(path)); }
  mb::ZipWriter& zip_;
  mb::ThreadPool& pool_;
  std::string folder_, temp_;
  const PackOptions& o_;
  LiveFrames& now_;
};
// A name beside the project for the frames of a stopped bake.
std::string partialName(const std::string& path, int first, int last) {
  const std::string base = joinPath(parentPath(path), fileStem(path)) + (first == last ? " frame " + std::to_string(first) : " frames " + std::to_string(first) + "-" + std::to_string(last));
  std::string p = base + ".quasi";
  for (int i = 2; exists(p); i++) p = base + " (" + std::to_string(i) + ").quasi";
  return p;
}

Json writeProject(const std::string& path, Json doc, const std::string& thumbnail, const PackOptions& o, const CancelFlag* cancel, const Progress& progress, LiveFrames* now) {
  const std::string folder = parentPath(path);
  if (!isDir(folder)) throw Error("The folder " + folder + " doesn't exist.");
  doc.erase("path");
  doc.set("app", "QuasiVol Studio").set("format", kProjectFormat).set("name", stem(path)).set("packedWith", packedWith(o));
  Json live = doc;
  if (doc["fractal"].isObject()) {
    Json& f = doc.at("fractal");
    // Where the last bake is. A packed one is found through the scene instead.
    if (f["baked"].isObject()) {
      const std::string b = f["baked"]["path"].string("");
      f.at("baked").set("path", b.empty() || isPacked(b) || wanted(o, b, true) ? "" : relativeTo(b, folder));
    }
    f.erase("kernelSource");
    f.erase("kernelFromProject");
    if (f["settings"].isObject()) f.at("settings").erase("kernel_tool");
    const std::string k = f["settings"]["kernel"].string("");
    bool ok = false;
    const std::string text = k.empty() ? "" : readText(k, &ok);
    if (const std::string own = resource("kernels") + "/"; k.rfind(own, 0) == 0) {
      // One of the included formulas: every installation has it.
      f.at("settings").set("kernel", "kernels/" + k.substr(own.size()));
    } else if (ok && !o.code && !isInside(k, dataDir())) {
      f.at("settings").set("kernel", relativeTo(k, folder));
    } else if (ok && text.size() < 4000000) {
      // Also without being asked if the only copy is in the data folder, where nobody would find it.
      f.set("kernelSource", Json::object().set("name", fileName(k)).set("text", text));
      f.at("settings").set("kernel", relativeTo(k, folder));
    }
  }

  if (o.volumes || o.sequences) {
    // A project packed for other people doesn't name folders of this computer.
    if (doc["scene"]["output"].isObject()) doc.at("scene").at("output").set("folder", "");
    if (doc["fractal"]["settings"].isObject()) {
      Json& s = doc.at("fractal").at("settings");
      if (const std::string v = s["kernel"].string(""); isAbsolute(v) && doc["fractal"]["kernelSource"].isObject()) s.set("kernel", fileName(v));
    }
    if (isAbsolute(doc["fractal"]["output"].string(""))) doc.at("fractal").set("output", "");
    if (doc["fractal"]["cube"].isObject()) {
      Json& c = doc.at("fractal").at("cube");
      c.set("file", fileName(c["file"].string("")));
    }
  }

  // Which volumes go inside, each file only once.
  struct Item {
    std::string source, folder;
    bool volume;
  };
  std::vector<Item> items;
  std::map<std::string, std::string> placed;
  eachPath(doc, [&](Json& h, const char* key, bool volume) {
    const std::string p = h[key].string("");
    if (p.empty()) return;
    const bool pack = p == kLiveFrames || wanted(o, p, volume);
    if (!pack && !isPacked(p)) {
      h.set(key, relativeTo(p, folder));
      return;
    }
    if (!pack) throw Error((volume ? "The volume " + h["name"].string("") : "The picture " + fileName(p)) + " only exists inside a project. Keep packing it, or copy it out first with File > Unpack the volumes.");
    if (auto [i, fresh] = placed.try_emplace(p, ""); fresh) {
      const std::string where = volume ? "volumes/" + std::to_string(placed.size()) + "/" : "images/" + std::to_string(placed.size()) + "-" + safeName(fileName(p));
      i->second = where;
      items.push_back({p, where, volume});
    }
    h.set(key, kPacked + placed[p]);
  });
  // The mesh of Fractalize goes along with a packed project, and also when it only exists in the
  // data folder, because it came out of a .blend or another project.
  struct Temporary {
    std::string path;
    ~Temporary() { if (!path.empty()) removeFile(path); }
  } meshCopy;
  if (const std::string m = doc["fractal"]["settings"]["mesh"].string(""); !m.empty()) {
    Json& s = doc.at("fractal").at("settings");
    if (((o.mesh == o.meshFrames ? o.mesh : meshMoves(m) ? o.meshFrames : o.mesh) || isInside(m, dataDir()) || isInside(m, resource("examples"))) && exists(m)) {
      std::string from = m;
      if (fileExt(m) != "qvmesh") {
        from = meshCopy.path = path + ".mesh";
        try {
          mb::writeMesh(*mb::MeshSource::open(m), from, s["mesh_up"].string("auto") == "auto");
        } catch (std::exception& e) {
          throw Error(std::string("The mesh could not be packed: ") + e.what());
        }
      }
      // Without the marks that the data folder puts around the name.
      std::string name = fileStem(m);
      auto hex = [&](size_t at) { return name.size() > at + 16 && std::all_of(name.begin() + long(at), name.begin() + long(at) + 16, [](char c) { return std::isxdigit(static_cast<unsigned char>(c)); }); };
      if (hex(0) && name[16] == '-') name = name.substr(17);
      if (name.size() > 17 && name[name.size() - 17] == '-' && std::all_of(name.end() - 16, name.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)); })) name.resize(name.size() - 17);
      const std::string where = "meshes/" + safeName(name) + ".qvmesh";
      items.push_back({from, where, false});
      s.set("mesh", kPacked + where);
    } else {
      s.set("mesh", relativeTo(m, folder));
    }
    if (doc["fractal"]["mesh"].isObject()) {  // where it came from
      Json& about = doc.at("fractal").at("mesh");
      const std::string f = about["file"].string("");
      about.set("file", o.volumes || o.sequences || f.empty() ? fileName(f) : relativeTo(f, folder));
    }
  }
  eachPath(live, [&](Json& h, const char* key, bool) {
    if (const auto i = placed.find(h[key].string("")); i != placed.end()) h.set(key, path + "::" + i->second);
  });

  std::string err;
  mb::ThreadPool pool(cpuCount());
  mb::ZipWriter zip;
  auto need = [&](bool ok) {
    checkCancel(cancel);
    if (!ok) throw Error("The project could not be saved: " + err);
  };
  const auto tick = [&](double) {};
  need(zip.open(path + ".saving", err));
  const std::string mime = "application/vnd.quasivol.project";
  need(zip.addData(pool, mime.data(), mime.size(), "mimetype", tick, err, 0));
  const auto addSettings = [&] {
    const std::string text = doc.dump(1) + "\n";
    need(zip.addData(pool, text.data(), text.size(), "project.json", tick, err, 6));
  };
  if (!now) addSettings();  // otherwise at the end, when it is known how far the bake came
  if (!thumbnail.empty() && o.thumbnail) need(zip.addData(pool, thumbnail.data(), thumbnail.size(), "thumbnail.png", tick, err, 0));

  std::stable_partition(items.begin(), items.end(), [](const Item& i) { return i.source != kLiveFrames; });  // the bake comes last
  Copies copies(o);
  std::vector<std::unique_ptr<FrameSource>> sources;
  double files = 0, done = 0;
  for (const Item& i : items) {
    sources.push_back(i.volume && i.source != kLiveFrames ? std::make_unique<FrameSource>(i.source) : nullptr);
    files += sources.back() ? double(sources.back()->frames.size()) : 1;
  }
  for (size_t n = 0; n < items.size(); n++) {
    const Item& it = items[n];
    auto step = [&](const std::string& what, double f) {
      checkCancel(cancel);
      if (progress) progress("Packing " + what, (done + f) / files);
    };
    if (it.source == kLiveFrames) {
      FramePacker packer(zip, pool, it.folder, path + ".packing", o, *now);
      now->code = now->bake(packer);
      continue;
    }
    if (!it.volume) {
      if (copies.alike(it.source, false)) {
        // Packed already, as this save would pack it: copied without unpacking it.
        const size_t at = it.source.find("::");
        const auto z = ZipArchive::open(it.source.substr(0, at));
        if (const int e = z->find(it.source.substr(at + 2)); e >= 0 && !z->entries[size_t(e)].link) {
          const VTZipRaw r = z->raw(e);
          need(zip.addCopy(r.data, r.compressedSize, r.size, r.crc, r.method == 0, it.folder, tick, err));
          done++;
          continue;
        }
      }
      const BlobRef b = openBytes(it.source);
      need(zip.addData(pool, b->data(), b->size(), it.folder, tick, err, zipLevel(o)));
      done++;
      continue;
    }
    std::map<std::string, std::string> written;  // content -> name, for frames that share data
    // A volume whose grids didn't change is inside the project already: its frames are copied as they are,
    // which takes as long as reading them once, instead of unpacking, rounding and compressing them again.
    const bool copy = copies.alike(it.source, true);
    for (const int f : sources[n]->frames) {
      const std::string name = it.folder + safeName(sources[n]->frameName(f)), key = sources[n]->contentKey(f);
      if (const auto w = written.find(key); w != written.end()) {
        need(zip.addLink(name, w->second, err));
        done++;
        continue;
      }
      written[key] = fileName(name);
      const std::string file = fileName(name);
      const auto tell = [&](double q) {
        if (progress && !(cancel && cancel->on())) progress("Packing " + file, (done + q) / files);
      };
      step(file, 0);
      VTZipRaw r{};
      if (const auto keep = copy ? sources[n]->packedEntry(f, r, cancel) : nullptr) need(zip.addCopy(r.data, r.compressedSize, r.size, r.crc, r.method == 0, name, tell, err));
      else need(packFrame(zip, pool, sources[n]->open(f, cancel), name, path + ".packing", o, cancel, tell, err));
      done++;
    }
  }
  sources.clear();
  checkCancel(cancel);
  std::string to = path;
  if (now) {
    if (now->frames.empty()) return live;  // nothing to keep: what was begun is removed
    mb::g_interrupted = false;             // the stop was for the bake, what it made is still written
    if (now->code != 0) {
      to = partialName(path, now->frames.front(), now->frames.back());
      if (Json& f = doc.at("fractal"); f["baked"].isObject()) f.at("baked").set("first", now->frames.front()).set("last", now->frames.back());
      doc.set("name", stem(to));
    }
    addSettings();
    now->path = to;
  }
  need(zip.finish(pool, to, !items.empty() && !now, [&](double) {}, err));  // a bake's frames were checked one by one
  live.set("path", path);
  return live;
}
}  // namespace

// Writes to a temporary file and swaps it in at the end, so a stop never costs the old project.
Json saveProject(const std::string& path, Json doc, const std::string& thumbnail, const PackOptions& o, const CancelFlag* cancel, const Progress& progress) {
  return writeProject(path, std::move(doc), thumbnail, o, cancel, progress, nullptr);
}

BakedInto bakeIntoProject(const std::string& path, const Json& doc, const std::string& thumbnail, const PackOptions& o, std::vector<std::string> options) {
  // The loose frames are on the project's disk, in a folder that is gone afterwards.
  const std::string folder = path + ".frames";
  for (const char* s : {"--resume=off", "--zip_every=0", "--zip_every_gb=0", "--report=off"}) options.push_back(s);
  options.push_back("--output=" + joinPath(folder, safeName(fileStem(path)) + "_####.vdb"));
  if (!makeDirs(folder)) throw Error("Can't write in the folder " + parentPath(path) + ".");
  LiveFrames now;
  now.bake = [&](mb::FrameTaker& t) {
    std::string name = "bake";
    std::vector<char*> argv{name.data()};
    for (std::string& s : options) argv.push_back(s.data());
    return bakeMain(int(argv.size()), argv.data(), &t);
  };
  struct Clean {
    std::string folder;
    ~Clean() { removeFile(folder); }  // only if it is empty
  } clean{folder};
  BakedInto r;
  r.doc = writeProject(path, doc, thumbnail, o, nullptr, {}, &now);
  r.code = now.code, r.path = now.path, r.frames = int(now.frames.size());
  if (r.frames) r.first = now.frames.front(), r.last = now.frames.back();
  return r;
}

// Copies packed files into a folder and points the project to them.
Json unpackProject(Json doc, const std::string& out, const CancelFlag* cancel, const Progress& progress) {
  struct Item {
    std::string to;
    std::function<BlobRef()> read;
  };
  std::vector<Item> items;
  std::set<std::string> used;  // two volumes may have the same name
  std::map<std::string, std::string> placed;
  eachPath(doc, [&](Json& h, const char* key, bool volume) {
    const std::string from = h[key].string("");
    if (from.find("::") == std::string::npos) return;
    if (auto p = placed.find(from); p != placed.end()) return void(h.set(key, p->second));
    std::string to;
    if (!volume) {
      to = joinPath(out, fileName(from));
      items.push_back({to, [from] { return openBytes(from); }});
    } else {
      const std::string base = safeName(h["name"].string("volume"));
      std::string name = base;
      for (int i = 2; !used.insert(name).second; i++) name = base + " " + std::to_string(i);
      const std::string dir = joinPath(out, name);
      auto s = std::make_shared<FrameSource>(from);
      for (int f : s->frames) items.push_back({joinPath(dir, s->frameName(f)), [s, f] { return s->open(f, nullptr); }});
      to = s->frames.size() == 1 ? items.back().to : dir;
    }
    placed[from] = to;
    h.set(key, to);
  });
  for (size_t i = 0; i < items.size(); i++) {
    checkCancel(cancel);
    if (exists(items[i].to)) throw Error(items[i].to + " is already there. Choose an empty folder.");
    if (progress) progress(fileName(items[i].to), double(i) / items.size());
    if (!makeDirs(parentPath(items[i].to)) || !writeText(items[i].to, items[i].read()->text())) throw Error("Can't write " + items[i].to);
  }
  if (doc["pack"].isObject()) doc.at("pack").set("volumes", false).set("sequences", false).set("images", false);
  return doc;
}

// quasivol project.
int projectMain(const std::vector<std::string>& args) {
  const std::string cmd = args.empty() ? "" : args[0];
  auto option = [&](const char* name, const std::string& def) {
    for (size_t i = 1; i + 1 < args.size(); i++)
      if (args[i] == name) return args[i + 1];
    return def;
  };
  try {
    if (cmd == "info" && args.size() > 1) {
      const OpenedProject p = openProject(absolutePath(args[1]));
      std::printf("%s\n", p.doc.dump(1).c_str());
      for (const auto& n : p.notes) std::fprintf(stderr, "note: %s\n", n.c_str());
      return 0;
    }
    if (cmd == "pack" && args.size() > 2) {
      const OpenedProject p = openProject(absolutePath(args[1]));
      Json want = Json::object().set("volumes", true).set("compression", option("--compression", "fast")).set("precision", option("--precision", "exact"));
      if (const std::string only = option("--only", ""); !only.empty()) {
        for (const char* k : {"volumes", "sequences", "mesh", "meshFrames", "images", "code", "thumbnail"}) want.set(k, ("," + only + ",").find("," + std::string(k) + ",") != std::string::npos);
      }
      const PackOptions o = PackOptions::from(want);
      saveProject(absolutePath(args[2]), p.doc, "", o, nullptr, {});
      std::printf("%s, %s\n", args[2].c_str(), bytesText(double(fileSize(args[2]))).c_str());
      return 0;
    }
    if (cmd == "unpack" && args.size() > 2) {
      const OpenedProject p = openProject(absolutePath(args[1]));
      const std::string out = absolutePath(args[2]);
      const Json doc = unpackProject(p.doc, out, nullptr, [](const std::string& what, double) { std::printf("%s\n", what.c_str()); });
      saveProject(joinPath(out, fileStem(args[1]) + ".quasi"), doc, "", PackOptions{}, nullptr, {});
      return 0;
    }
    // For the app: "bake TASK.json OUT.quasi OPTIONS", with the document, what to pack and the picture in the task.
    if (cmd == "bake" && args.size() > 2) {
      Json task;
      std::string err;
      if (!Json::parse(readText(args[1]), task, err)) throw Error("The bake can't be read: " + err);
      const std::string picture = task["thumbnail"].string("");
      const BakedInto r = bakeIntoProject(args[2], task["doc"], picture.empty() ? "" : readText(picture), PackOptions::from(task["pack"]), {args.begin() + 3, args.end()});
      if (!r.path.empty()) {
        Json volumes = Json::array();
        for (const Json& v : r.doc["scene"]["volumes"].items()) volumes.push(Json::object().set("id", v["id"]).set("path", v["path"]));
        const Json places = Json::object().set("volumes", volumes).set("environment", Json::object().set("hdriPath", r.doc["scene"]["environment"]["hdriPath"]));
        send("packed", Json::object().set("path", r.path).set("bytes", double(fileSize(r.path))).set("complete", r.code == 0).set("frames", r.frames).set("first", r.first).set("last", r.last).set("doc", Json::object().set("scene", places)));
      }
      return r.code;
    }
    const bool asked = !args.empty() && (args[0] == "--help" || args[0] == "-h");
    std::fprintf(asked ? stdout : stderr,
                 "usage: quasivol project info FILE.quasi\n"
                 "       quasivol project pack FILE.quasi OUT.quasi [--compression none|fast|balanced|smallest] [--precision exact|high|compact]\n"
                 "                             [--only volumes,sequences,mesh,meshFrames,images,code,thumbnail]\n"
                 "       quasivol project unpack FILE.quasi FOLDER\n");
    return asked ? 0 : 2;
  } catch (std::exception& e) {
    if (cmd == "bake") send("error", Json::object().set("message", e.what()));
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
  }
}

}  // namespace qv
