// Finds the files behind a volume (single, numbered, folder or ZIP) and loads the frame that is
// asked for.
#include "source.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <system_error>

#include "../bake/common.h"
#include "../platform/platform.h"
#include "../render/vmath.h"

namespace qv {

namespace fs = std::filesystem;

namespace {
bool junk(const std::string& n) { return fileName(n).rfind('.', 0) == 0 || n.find("__MACOSX") != std::string::npos; }
bool endsWith(const std::string& s, const std::string& e) { return s.size() >= e.size() && s.compare(s.size() - e.size(), e.size(), e) == 0; }
std::string plural(size_t n, const char* what) { return std::to_string(n) + " " + what + (n == 1 ? "" : "s"); }

// "name_%04d.vdb" or "name_####.vdb" with the frame number filled in.
std::string expand(const std::string& p, int f) {
  size_t a = p.find('%'), b = std::string::npos;
  int width = 0;
  if (a != std::string::npos) {
    b = a + 1;
    while (b < p.size() && isdigit(static_cast<unsigned char>(p[b]))) width = width * 10 + (p[b++] - '0');
    if (b >= p.size() || p[b] != 'd') return p;
    b++;
  } else if ((a = p.find('#')) != std::string::npos) {
    b = a;
    while (b < p.size() && p[b] == '#') b++;
    width = int(b - a);
  } else {
    return p;
  }
  char num[64];
  std::snprintf(num, sizeof num, "%0*d", std::clamp(width, 1, 20), f);
  return p.substr(0, a) + num + p.substr(b);
}
}  // namespace

int64_t frameNumber(const std::string& name) {
  const std::string s = fileStem(name);
  size_t e = s.size();
  while (e > 0 && !isdigit(static_cast<unsigned char>(s[e - 1]))) e--;
  size_t b = e;
  while (b > 0 && isdigit(static_cast<unsigned char>(s[b - 1]))) b--;
  if (b == e || e - b > 9) return -1;
  return std::stoll(s.substr(b, e - b));
}

BlobRef Blob::map(const std::string& path) {
  char err[VT_ERR_LEN] = "";
  VTBlob b{};
  if (!vt_map_file(path.c_str(), &b, err)) throw Error(err);
  return std::make_shared<Blob>(b);
}

BlobRef Blob::own(std::vector<uint8_t> bytes) {
  const auto held = std::make_shared<std::vector<uint8_t>>(std::move(bytes));
  return std::make_shared<Blob>(VTBlob{held->data(), held->size(), nullptr}, held);
}
BlobRef openBytes(const std::string& path) {
  const size_t in = path.find("::");
  if (in == std::string::npos) return Blob::map(path);
  const auto z = ZipArchive::open(path.substr(0, in));
  const int i = z->find(path.substr(in + 2));
  if (i < 0) throw Error(path.substr(in + 2) + " is missing from " + fileName(path.substr(0, in)) + ".");
  return z->read(i);
}

// ------------------------------------------------------------------ archives

ZipArchive::ZipArchive(VTZip* z) : z_(z) {
  const int n = vt_zip_count(z);
  entries.reserve(size_t(n));
  for (int i = 0; i < n; i++) {
    VTZipEntry e;
    vt_zip_entry(z, i, &e);
    entries.push_back({e.name, e.isLink != 0, e.isDir != 0, e.method == 0, e.size, e.compressedSize});
    byFile_.emplace(fileName(e.name), i);
  }
}
std::shared_ptr<ZipArchive> ZipArchive::open(const std::string& path) {
  char err[VT_ERR_LEN] = "";
  VTZip* z = vt_zip_open(path.c_str(), err);
  if (!z) throw Error(err);
  return std::shared_ptr<ZipArchive>(new ZipArchive(z));
}
std::shared_ptr<ZipArchive> ZipArchive::nested(int i, const CancelFlag* c) {
  char err[VT_ERR_LEN] = "";
  VTZip* z = vt_zip_open_nested(z_, i, tempDir().c_str(), c ? &c->value : nullptr, err);
  if (!z) {
    checkCancel(c);
    throw Error(err);
  }
  std::shared_ptr<ZipArchive> a(new ZipArchive(z));
  a->parent_ = shared_from_this();
  return a;
}
BlobRef ZipArchive::read(int i, const CancelFlag* c) {
  char err[VT_ERR_LEN] = "";
  VTBlob b{};
  if (!vt_zip_read(z_, i, c ? &c->value : nullptr, &b, err)) {
    checkCancel(c);
    throw Error(err);
  }
  return std::make_shared<Blob>(b, shared_from_this());
}
VTZipRaw ZipArchive::raw(int i) const {
  char err[VT_ERR_LEN] = "";
  VTZipRaw r{};
  if (!vt_zip_raw(z_, i, &r, err)) throw Error(err);
  return r;
}
int ZipArchive::find(const std::string& name) const {
  for (size_t i = 0; i < entries.size(); i++)
    if (entries[i].name == name) return int(i);
  return -1;
}
int ZipArchive::findFile(const std::string& name) const {
  const auto i = byFile_.find(fileName(name));
  return i == byFile_.end() ? -1 : i->second;
}

// ------------------------------------------------------------------ frames

// Decides by the path what it is: a file, a folder, a numbered sequence or a ZIP.
FrameSource::FrameSource(const std::string& path) : path_(path) {
  if (path.rfind("effect:", 0) == 0) {
    openEffect(path.substr(7));
    return;
  }
  if (const size_t in = path.find("::"); in != std::string::npos) {
    path_ = path.substr(0, in);
    openZip(path.substr(in + 2));
  } else if (fileName(path).find('#') != std::string::npos && !exists(path)) {
    openFolder(parentPath(path), fileName(path));
    if (places_.empty()) throw Error("There are no frames named " + fileName(path) + " in that folder.");
  } else if (!exists(path)) {
    throw Error("The file " + fileName(path) + " can't be found. It may have been moved or renamed.");
  } else if (isDir(path)) {
    openFolder(path, "");
  } else if (const std::string e = fileExt(path); e == "zip" || e == "quasi") {
    openZip("");
  } else {
    places_[1] = {path, "", ""};
    summary = "Single VDB file";
  }
  for (const auto& [f, p] : places_) frames.push_back(f);
  if (frames.empty()) throw Error(fileName(path_) + " contains no VDB files.");
}

void FrameSource::add(const std::string& n, Place p, int fallback) {
  names_[fileName(n)] = p;
  const int64_t f = frameNumber(n);
  places_.emplace(f >= 0 ? int(f) : fallback, std::move(p));
}

// All .vdb and .zip files of a folder that fit the pattern.
void FrameSource::openFolder(const std::string& path, const std::string& pattern) {
  std::vector<std::string> items, vdbs;
  std::error_code ec;
  for (fs::directory_iterator i(fs::path(reinterpret_cast<const char8_t*>(path.c_str())), ec), end; !ec && i != end; i.increment(ec)) {
    const auto u = i->path().filename().u8string();
    std::string n(u.begin(), u.end());
    if (!junk(n)) items.push_back(n);
  }
  if (ec) throw Error("The folder " + fileName(path) + " can't be found or opened.");
  std::sort(items.begin(), items.end());
  if (!pattern.empty()) {
    const size_t a = pattern.find('#'), b = pattern.find_first_not_of('#', a);
    const std::string head = pattern.substr(0, a), tail = b == std::string::npos ? "" : pattern.substr(b);
    std::erase_if(items, [&](const std::string& n) {
      if (n.rfind(head, 0) != 0 || n.size() <= head.size()) return true;
      if (fileExt(n) == "zip") return false;  // name_0001-0100.zip, when the frames themselves were deleted
      if (!endsWith(n, tail) || n.size() <= head.size() + tail.size()) return true;
      return !std::all_of(n.begin() + long(head.size()), n.end() - long(tail.size()), [](unsigned char c) { return isdigit(c); });
    });
  }
  int i = 0;
  for (const auto& n : items)
    if (fileExt(n) == "vdb") add(n, {joinPath(path, n), "", ""}, ++i);
  const std::string label = pattern.empty() ? "Folder" : pattern;
  if (!places_.empty()) {
    summary = label + ", " + plural(places_.size(), "frame");
    return;
  }
  for (const auto& n : items) {
    if (fileExt(n) != "zip") continue;
    const std::string full = joinPath(path, n);
    const auto a = ZipArchive::open(full);
    opened_[full] = a;
    int k = 0;
    for (const auto& e : a->entries)
      if (++k; fileExt(e.name) == "vdb" && !junk(e.name)) add(e.name, {"", full, e.name}, k);
  }
  summary = label + " with " + plural(opened_.size(), "ZIP") + ", " + plural(places_.size(), "frame");
}

// The same inside a ZIP file, also for ZIP files in it.
void FrameSource::openZip(const std::string& prefix) {
  outer_ = ZipArchive::open(path_);
  auto vdbs = [&](const ZipArchive& a, const std::string& zip) {
    int k = 0;
    for (const auto& e : a.entries)
      if (e.name.rfind(prefix, 0) == 0 && fileExt(e.name) == "vdb" && !junk(e.name)) add(e.name, {"", zip, e.name}, ++k);
  };
  std::vector<const ZipArchive::Entry*> inner;
  for (const auto& e : outer_->entries)
    if (prefix.empty() && fileExt(e.name) == "zip" && !junk(e.name)) inner.push_back(&e);
  if (inner.empty()) {
    vdbs(*outer_, "");
    summary = std::string(fileExt(path_) == "quasi" ? "Packed in the project, " : "ZIP, ") + plural(places_.size(), "frame");
    if (places_.empty() && !prefix.empty()) throw Error("The volume packed in " + fileName(path_) + " is missing.");
    return;
  }
  int manifest = -1;
  for (size_t i = 0; i < outer_->entries.size(); i++) {
    const std::string n = outer_->entries[i].name;
    if (fileExt(n) != "json" || junk(n)) continue;
    if (manifest < 0 || n.find("manifest") != std::string::npos) manifest = int(i);
  }
  if (manifest < 0) {
    for (const auto* e : inner) {
      if (!e->stored)
        throw Error(fileName(path_) + " has no manifest and its inner ZIPs are compressed again, so every one would have to be unpacked just to list the frames.");
      vdbs(*archive(e->name, nullptr), e->name);
    }
    summary = "ZIP of " + plural(inner.size(), "ZIP") + ", " + plural(places_.size(), "frame");
    return;
  }
  Json m;
  std::string err;
  if (!Json::parse(outer_->read(manifest)->text(), m, err)) throw Error("The manifest in " + fileName(path_) + " can't be read: " + err);
  fps = m["fps"].number(0);
  for (const Json& f : m["frames"].items()) places_[f["frame"].integer()] = {"", f["zip"].string(), f["file"].string()};
  for (const Json& a : m["archives"].items()) {
    const std::string zip = a["zip"].string();
    const int first = a["first"].integer(), last = a["last"].integer();
    if (outer_->findFile(zip) < 0) throw Error("The manifest lists " + zip + ", but it isn't in the ZIP.");
    if (last < first || int64_t(last) - first > 10000000) throw Error("The manifest has an invalid frame range for " + zip + ".");
    if (const std::string p = a["pattern"].string(""); !p.empty()) {
      for (int f = first; f <= last; f++) places_.emplace(f, Place{"", zip, expand(p, f)});
      continue;
    }
    std::vector<std::string> v;
    for (const auto& e : archive(zip, nullptr)->entries)
      if (fileExt(e.name) == "vdb" && !junk(e.name)) v.push_back(e.name);
    std::sort(v.begin(), v.end());
    for (size_t k = 0; k < v.size() && first + int(k) <= last; k++) places_[first + int(k)] = {"", zip, v[k]};
  }
  if (places_.empty()) throw Error("The manifest in " + fileName(path_) + " lists no frames.");
  for (const auto& [f, p] : places_) names_[fileName(p.entry)] = p;
  summary = "Animation ZIP with manifest, " + plural(inner.size(), "inner ZIP") + ", " + plural(places_.size(), "frame");
}

std::shared_ptr<ZipArchive> FrameSource::archive(const std::string& zip, const CancelFlag* c) {
  if (zip.empty()) return outer_;
  if (const auto i = opened_.find(zip); i != opened_.end()) return i->second;
  const int i = outer_ ? outer_->findFile(zip) : -1;
  if (i < 0) throw Error(zip + " isn't inside " + fileName(path_) + ".");
  // Compressed inner ZIPs live in temporary storage, so keep only one.
  if (!outer_->entries[size_t(i)].stored) opened_.clear();
  return opened_[zip] = outer_->nested(i, c);
}

// Follows links between frames to where the data really is.
FrameSource::Place FrameSource::resolve(Place p, const CancelFlag* c, int depth) {
  if (!p.file.empty()) {
    std::error_code ec;
    const auto u = fs::canonical(fs::path(reinterpret_cast<const char8_t*>(p.file.c_str())), ec).generic_u8string();
    if (!ec) p.file = std::string(u.begin(), u.end());
    return p;
  }
  const auto a = archive(p.zip, c);
  int i = a->find(p.entry);
  if (i < 0) i = a->findFile(p.entry);
  if (i < 0) throw Error(p.entry + " is missing from " + fileName(p.zip.empty() ? path_ : p.zip) + ".");
  p.entry = a->entries[size_t(i)].name;
  if (!a->entries[size_t(i)].link || depth > 16) return p;
  const std::string target = a->read(i)->text();
  // Links are relative to the folder of the file inside the archive.
  if (const std::string beside = joinPath(parentPath(p.entry), fileName(target)); a->find(beside) >= 0) return resolve({"", p.zip, beside}, c, depth + 1);
  if (a->findFile(target) >= 0) return resolve({"", p.zip, fileName(target)}, c, depth + 1);
  const auto q = names_.find(fileName(target));
  if (q == names_.end()) throw Error(p.entry + " refers to " + fileName(target) + ", which isn't in the archive.");
  return resolve(q->second, c, depth + 1);
}

bool FrameSource::stored(int frame, SequenceEnd end, int& out) const {
  if (drawn_) {
    if (drawn_->there) return out = frame, false;
    const mb::FrameParams p = drawn_->params.evaluate(frame);
    return out = frame, (!p.lightning.empty() && !p.lightning[0].flashes.empty()) || (!p.drip.empty() && !p.drip[0].drops.empty()) || (!p.smoke.empty() && !p.smoke[0].breaths.empty());
  }
  const int first = frames.front(), last = frames.back();
  // Holes in a sequence show the frame before them.
  auto before = [&](int f) { return *std::prev(std::upper_bound(frames.begin(), frames.end(), std::max(f, first))); };
  if (frames.size() == 1) return out = first, true;
  if (frame >= first && frame <= last) return out = before(frame), true;
  if (end == SequenceEnd::hide) return false;
  if (end == SequenceEnd::hold) return out = frame < first ? first : last, true;
  const int64_t n = int64_t(last) - first + 1;
  out = before(int(((int64_t(frame) - first) % n + n) % n + first));
  return true;
}
// Two frames with the same key hold the same data, so it is loaded once.
std::string FrameSource::contentKey(int f) {
  const std::lock_guard<std::mutex> g(lock_);
  if (drawn_) {
    // Frames in which the flashes are equally bright and grown are equal. Drops and smoke move in every frame.
    int stored = 0;
    drawn_->around->stored(f, SequenceEnd::hold, stored);
    const std::string key = path_ + "|" + drawn_->around->contentKey(stored);
    const mb::FrameParams p = drawn_->params.evaluate(f);
    if (p.lightning.empty() || drawn_->params.animatedNames().size()) return key + "|" + std::to_string(f);
    std::string flashes;
    for (const mb::Flash& x : p.lightning[0].flashes) flashes += mb::sfmt("|%d %.5g %.5g", x.index, double(x.light), double(x.grown));
    return key + flashes;
  }
  const Place p = resolve(places_.at(f), nullptr);
  if (p.file.empty()) {
    const auto a = archive(p.zip, nullptr);
    const auto& e = a->entries[size_t(a->find(p.entry))];
    return path_ + "|" + p.zip + "|" + p.entry + "|" + std::to_string(e.size) + "|" + std::to_string(e.packed);
  }
  // Size and time make a file that was baked again count as new.
  std::error_code ec;
  const auto t = fs::last_write_time(fs::path(reinterpret_cast<const char8_t*>(p.file.c_str())), ec).time_since_epoch().count();
  return p.file + "|" + std::to_string(fileSize(p.file)) + "|" + std::to_string(int64_t(t));
}
// The bytes of a frame, from the disk without a copy where possible.
BlobRef FrameSource::open(int f, const CancelFlag* c) {
  if (drawn_) {
    const std::lock_guard<std::mutex> g(lock_);
    // One at a time works on the shape of a fractal; the others find it finished.
    static std::mutex drawing;
    const std::lock_guard<std::mutex> one(drawing);
    mb::FrameParams p = drawn_->params.evaluate(f);
    if (drawn_->together)
      for (mb::SmokeEffect& s : p.smoke)
        for (mb::Breath& b : s.breaths) b.amount *= mb::kMergedSmoke;
    return Blob::own(mb::effectsFile(p, *shapeAt(f, c)));
  }
  std::shared_ptr<ZipArchive> a;
  Place p;
  {
    const std::lock_guard<std::mutex> g(lock_);
    p = resolve(places_.at(f), c);
    if (p.file.empty()) a = archive(p.zip, c);
  }
  return a ? a->read(a->find(p.entry), c) : Blob::map(p.file);
}
std::shared_ptr<ZipArchive> FrameSource::packedEntry(int f, VTZipRaw& out, const CancelFlag* c) {
  if (drawn_) return nullptr;
  const std::lock_guard<std::mutex> g(lock_);
  const Place p = resolve(places_.at(f), c);
  if (!p.file.empty()) return nullptr;
  const auto a = archive(p.zip, c);
  const int i = a->find(p.entry);
  if (i < 0 || a->entries[size_t(i)].link) return nullptr;
  out = a->raw(i);
  return a;
}
uint64_t FrameSource::bytes(int stored) const {
  const auto i = places_.find(stored);
  if (i == places_.end()) return 0;
  const Place& p = i->second;
  if (p.zip.empty() && p.entry.empty()) return fileSize(p.file);
  if (!p.zip.empty() || !outer_) return 0;
  const int e = outer_->find(p.entry);
  return e < 0 ? 0 : outer_->entries[size_t(e)].size;
}
std::string FrameSource::frameName(int f) const {
  if (drawn_) return drawn_->grid;
  const Place& p = places_.at(f);
  return fileName(p.file.empty() ? p.entry : p.file);
}

// ------------------------------------------------------------------ effects

static bool isEffect(const std::string& grid) {
  mb::EffectKind kind;
  int number;
  std::string setting;
  return mb::isEffect(grid, kind, number, setting);
}

// {"around": the volume's path, "settings": {"drip": "on", ...}, "frames": "1-48", "fps": 24}
void FrameSource::openEffect(const std::string& text) {
  Json j;
  std::string err;
  if (!Json::parse(text, j, err)) throw Error("The settings of the effect can't be read.");
  drawn_ = std::make_unique<Drawn>();
  auto set = [&](const std::string& name, const std::string& value) {
    if (!drawn_->params.set(name, value, mb::ParamSet::kCommandLine, err)) throw Error("Effect: " + err);
  };
  set("frames", j["frames"].string("1"));
  if (j["fps"].isNumber()) set("fps", j["fps"].dump());
  for (const auto& [k, v] : j["settings"].members())
    if (isEffect(k) || k == "weights") set(k, v.isString() ? v.string() : v.dump());
  set("merge_effects", "off");
  if (!drawn_->params.finalize(err)) throw Error("Effect: " + err);
  drawn_->around = std::make_unique<FrameSource>(j["around"].string());
  if (const std::string whole = j["whole"].string(""); !whole.empty()) try {
      drawn_->whole = std::make_unique<FrameSource>(whole);
    } catch (Error&) {}  // drafts come and go; without them each frame stands for itself
  frames = {drawn_->params.frameStart()};
  drawn_->together = j["together"].boolean(false);
  // Whether the volume has it already, as part of the fractal. Then there is nothing to draw.
  if (const std::string name = j["name"].string(""); !name.empty()) {
    FrameSource& around = *drawn_->around;
    const VdbFile file(around.open(around.frames.front(), nullptr));
    for (const VTGridInfo& g : file.grids) drawn_->there |= (" " + std::string(g.merged) + " ").find(" " + name + " ") != std::string::npos;
  }
  const std::vector<std::string> names = mb::effectNames(drawn_->params.evaluate(frames[0]));
  drawn_->grid = names.empty() ? "effect" : names[0];
  summary = drawn_->grid, summary[0] = char(std::toupper(summary[0]));
}

// The grid of the fractal in a file with effects: the first that has a box. -1: none.
static int mainGrid(const VdbFile& file) {
  for (size_t i = 0; i < file.grids.size(); i++)
    if (file.grids[i].hasBBox && !isEffect(file.grids[i].name)) return int(i);
  return -1;
}
static void boxOf(const VdbFile& file, double lo[3], double hi[3]) {
  const int i = mainGrid(file);
  if (i < 0) throw Error("The size of the volume with the effect is unknown.");
  const VTGridInfo& g = file.grids[size_t(i)];
  const Affine m = Affine::from(g.indexToWorld);
  const double3 a = m.point(d3(g.ownMin[0], g.ownMin[1], g.ownMin[2])), b = m.point(d3(g.ownMax[0], g.ownMax[1], g.ownMax[2]));
  for (int k = 0; k < 3; k++) lo[k] = std::min(a[k], b[k]), hi[k] = std::max(a[k], b[k]);
}
// Whether there is something at a point.
static mb::Filled filledIn(const VdbFile& file, const CancelFlag* c) {
  const int index = mainGrid(file);
  if (index < 0 || file.grids[size_t(index)].channels != 1) return [](const double[3]) { return false; };
  struct Loaded : VTGridData {
    Loaded() : VTGridData{} {}
    ~Loaded() { vt_grid_free(this); }
  };
  auto data = std::make_shared<Loaded>();
  char err[VT_ERR_LEN] = "";
  if (!vt_grid_load(file.handle(), index, 0, VT_PRECISION_AUTO, size_t(512) << 20, cpuCount(), c ? &c->value : nullptr, [](void*, double) {}, nullptr, data.get(), err)) {
    checkCancel(c);
    throw Error(err);
  }
  return [data, in = Affine::from(file.grids[size_t(index)].indexToWorld).inverse()](const double p[3]) {
    const double3 v = in.point(d3(p[0], p[1], p[2]));
    return std::fabs(vt_grid_value(data.get(), int(std::lround(v.x)), int(std::lround(v.y)), int(std::lround(v.z))) - data->background) > 1e-6f;
  };
}

// The fractal at a frame: its box, and where it is filled. The last few are kept for all effects, so that
// trying out their settings doesn't load the volume again.
std::shared_ptr<mb::FractalShape> FrameSource::shapeAt(int frame, const CancelFlag* c) {
  FrameSource& around = *drawn_->around;
  int stored = 0;
  around.stored(frame, SequenceEnd::hold, stored);
  static std::vector<std::pair<std::string, std::shared_ptr<mb::FractalShape>>> kept;  // open() lets in one at a time
  const std::string key = around.contentKey(stored);
  auto it = std::find_if(kept.begin(), kept.end(), [&](const auto& k) { return k.first == key; });
  std::shared_ptr<mb::FractalShape> shape;
  if (it != kept.end()) {
    shape = it->second;
    kept.erase(it);
  } else {
    shape = std::make_shared<mb::FractalShape>();
    boxOf(VdbFile(around.open(stored, c)), shape->lo, shape->hi);
  }
  shape->look = [&around, stored, c] { return filledIn(VdbFile(around.open(stored, c)), c); };
  shape->first = drawn_->params.frameStart(), shape->last = drawn_->params.frameEnd();
  shape->lasting = [this, c](int from, int to) { return lastingShape(from, to, c); };
  kept.push_back({key, shape});
  if (kept.size() > 12) kept.erase(kept.begin());
  return shape;
}
// Its shape on the whole, from some of the frames. Drafts bring these as files of their own.
std::shared_ptr<const mb::LastingShape> FrameSource::lastingShape(int from, int to, const CancelFlag* c) {
  FrameSource& all = drawn_->whole ? *drawn_->whole : *drawn_->around;
  if (all.frames.size() < 2) return nullptr;
  std::string key;
  auto stored = [&](int f) {
    int s = 0;
    return all.stored(f, SequenceEnd::hold, s), s;
  };
  for (const int f : mb::LastingShape::framesOf(from, to)) key += std::to_string(f) + "|" + all.contentKey(stored(f)) + "|";
  static std::vector<std::pair<std::string, std::shared_ptr<const mb::LastingShape>>> kept;
  for (const auto& k : kept)
    if (k.first == key) return k.second;
  const auto made = mb::LastingShape::of(from, to, [&](int f) {
    const VdbFile file(all.open(stored(f), c));
    double lo[3], hi[3];
    boxOf(file, lo, hi);
    return mb::Cells(lo, hi, filledIn(file, c));
  });
  kept.push_back({key, made});
  if (kept.size() > 6) kept.erase(kept.begin());
  return made;
}

// ------------------------------------------------------------------ VDB

VdbFile::VdbFile(BlobRef b) : blob_(std::move(b)) {
  char err[VT_ERR_LEN] = "";
  f_ = vt_vdb_open(blob_->data(), blob_->size(), err);
  if (!f_) throw Error(err);
  for (int i = 0; i < vt_vdb_grid_count(f_); i++) {
    VTGridInfo g{};
    vt_vdb_grid_info(f_, i, &g);
    grids.push_back(g);
  }
}
V3 bakedRotation(const std::vector<VTGridInfo>& grids) {
  for (const auto& g : grids)
    if (g.bakedRotation[0] != 0 || g.bakedRotation[1] != 0 || g.bakedRotation[2] != 0)
      return v3(float(g.bakedRotation[0]), float(g.bakedRotation[1]), float(g.bakedRotation[2]));
  return v3(0);
}
// What the page shows about the grids of a file.
Json gridInfoJson(const std::vector<VTGridInfo>& grids) {
  Json a = Json::array();
  for (const auto& g : grids) {
    Json j = Json::object();
    j.set("name", g.name).set("type", g.type).set("class", g.gridClass).set("channels", g.channels).set("supported", g.supported != 0);
    if (!g.supported) j.set("message", g.message);
    j.set("voxels", g.activeVoxels);
    if (g.merged[0]) j.set("merged", std::string(g.merged));
    if (g.hasBBox) {
      Json size = Json::array(), lo = Json::array();
      for (int i = 0; i < 3; i++) size.push(g.bboxMax[i] - g.bboxMin[i] + 1), lo.push(g.bboxMin[i]);
      j.set("size", size).set("min", lo);
    }
    a.push(j);
  }
  return a;
}

}  // namespace qv
