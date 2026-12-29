// Renders the frames of a scene to picture files, saves progress, and carries on after a stop.
#include "render_job.h"

#include "../bake/common.h"

#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <set>
#include <system_error>

#include "../platform/platform.h"
#include "../platform/posix.h"
#include "../render/renderer.h"
#include "project.h"

namespace qv {

namespace {
constexpr const char* kSession = "QuasiVol session.json";

std::string timeText(double s) {
  char b[64];
  if (s < 60) std::snprintf(b, sizeof b, "%.1fs", s);
  else if (s < 3600) std::snprintf(b, sizeof b, "%dm %02ds", int(s) / 60, int(s) % 60);
  else std::snprintf(b, sizeof b, "%dh %02dm", int(s) / 3600, int(s) / 60 % 60);
  return b;
}

// Set by Ctrl-C and by the app's Stop button. The render then saves where it is.
CancelFlag stopping;
void onStop(int) {
  if (stopping.on()) _exit(130);  // asked twice: at once
  stopping.cancel();
}

std::string imageName(const Scene& s, int f) {
  char n[32];
  std::snprintf(n, sizeof n, "%04d.", f);
  return s.output.baseName + n + formatExtension(s.output.format);
}
// The session in the folder, or nothing if it belongs to another scene. Settings that don't change
// the pictures may differ.
Json sessionOf(const Scene& scene, const std::string& folder) {
  Json s;
  std::string err;
  const std::string p = joinPath(folder, kSession);
  if (!exists(p) || !Json::parse(readText(p), s, err)) return Json::object();
  const auto look = [&](Scene x) {
    x.timeline = scene.timeline;
    x.output.overwrite = false, x.output.checkpointSeconds = 0, x.output.folder = "";
    return x.json().dump();
  };
  return look(Scene::from(s["scene"])) == look(scene) ? s : Json::object();
}

// A render from start to end, with its messages for the page.
class Job {
 public:
  Scene scene;
  std::string folder;
  bool estimate = false, events = false, again = false;
  std::string device = "auto", preview, small;
  int threads = 0;

  void run() {
    if (std::none_of(scene.volumes.begin(), scene.volumes.end(), [](const VolumeObject& v) { return v.visible; }))
      throw Error("There is no visible volume to render.");
    keepAwake("Rendering");
    r_ = std::make_unique<Renderer>(openDevice(device, threads));
    r_->log = [this](const std::string& m) { say("log", m); };
    start_ = frameStart_ = now();
    frames_ = scene.timeline.frames();
    if (estimate) return predict();
    onStopRequest(onStop);
    render();
  }

 private:
  std::unique_ptr<Renderer> r_;
  std::vector<int> frames_;
  Json live_ = Json::object(), completed_ = Json::object();
  int kept_ = 0;
  std::map<std::string, std::string> smalls_;  // small copies, by finished file
  int smallNumber_ = 0;
  double start_ = 0, frameStart_ = 0, lastReport_ = 0, before_ = 0;
  std::string phase_;

  // ---- reporting
  void emit(const char* event, Json j) {
    if (events) {
      Json o = Json::object().set("event", event);
      for (auto& [k, v] : j.members()) o.set(k, v);
      std::printf("@%s\n", o.dump().c_str());
    } else if (std::string e = event; e == "progress") {
      std::string line = "\r  frame " + std::to_string(live_["frame"].integer()) + "  " + phase_;
      if (live_.has("fraction")) line += " " + std::to_string(int(live_["fraction"].number() * 100)) + "%";
      if (live_["totalEta"].number() > 0) line += ", about " + timeText(live_["totalEta"].number()) + " left";
      std::printf("%-78s", line.c_str());
    } else if (e == "log" || e == "warning") {
      std::printf("\r%-78s\r  %s%s\n", "", e == "warning" ? "warning: " : "", j["message"].string("").c_str());
    }
    std::fflush(stdout);
  }
  void say(const char* event, const std::string& m) { emit(event, Json::object().set("message", m)); }
  void report(bool force = false) {
    const double t = now();
    if (!force && t - lastReport_ < 0.2) return;
    lastReport_ = t;
    live_.set("phase", phase_).set("frameSeconds", t - frameStart_).set("seconds", before_ + t - start_);
    live_.set("ram", processMemory()).set("gpuMemory", r_->device().memoryUsed()).set("free", availableMemory());
    emit("progress", live_);
  }
  void phase(const std::string& p, double f = -1) {
    const bool changed = p != phase_;
    phase_ = p;
    if (f >= 0) live_.set("fraction", f);
    else live_.erase("fraction");
    report(changed);
  }

  // ---- the file that lets a render carry on where it left off
  void saveSession(bool finished) {
    Json s = Json::object();
    s.set("app", "QuasiVol Studio").set("version", 1).set("finished", finished).set("seconds", before_ + now() - start_);
    s.set("completed", completed_).set("scene", scene.json()).set("device", device).set("threads", threads);
    if (!writeText(joinPath(folder, kSession), s.dump(1) + "\n")) throw Error("Can't save the session file in the output folder.");
  }
  void loadSession() {
    if (again) return;
    const Json s = sessionOf(scene, folder);
    completed_ = s["completed"].isObject() ? s["completed"] : Json::object();
    before_ = s["seconds"].number();
  }
  std::string outputName(int f) const { return imageName(scene, f); }

  // Identical for frames that show exactly the same.
  std::string signature(int f) {
    if (!scene.output.reuseIdentical) return std::to_string(f);
    Scene e = scene.at(f);
    std::string s;
    bool timed = false;
    for (auto& v : e.volumes) {
      if (!v.visible) continue;
      int stored;
      if (!v.path.empty()) {
        FrameSource& src = r_->source(v.path);
        if (src.stored(f - v.frameOffset, v.sequenceEnd, stored)) s += src.contentKey(stored);
      }
      s += "|";
      timed |= v.graph.uses("time");
      v.keys.clear();
    }
    for (auto& l : e.lights) l.keys.clear();
    e.camera.keys.clear();
    e.timeline = {};
    if (timed) s += "t" + std::to_string(f) + "|";
    return s + e.json().dump();
  }

  // One frame after another. Those that exist are skipped if the user wants that.
  void render() {
    if (folder.empty()) throw Error("Choose an output folder first.");
    if (!makeDirs(folder)) throw Error("The output folder " + folder + " can't be created.");
    const std::string probe = joinPath(folder, ".quasivol-test");
    if (!writeText(probe, "")) throw Error("The output folder " + folder + " isn't writable.");
    removeFile(probe);
    scene.output.folder = "";
    loadSession();
    const OutputSettings& o = scene.output;
    const int w = o.pixelWidth(), h = o.pixelHeight();
    if (o.transparent && o.format == ImageFormat::jpeg) say("warning", "JPEG can't store transparency; the background will be black. Use PNG, TIFF or OpenEXR.");
    say("log", "Rendering " + std::to_string(frames_.size()) + (frames_.size() == 1 ? " frame" : " frames") + " at " + std::to_string(w) + " x " + std::to_string(h) + ", up to " +
                   std::to_string(scene.render.samples) + " samples, on " + r_->device().name);
    Film film(w, h, r_->device());
    Resolved image(w, h, r_->device());
    std::vector<std::string> sig;
    for (int f : frames_) sig.push_back(signature(f));
    std::map<std::string, std::string> made;
    std::vector<double> times;
    saveSession(false);  // from now on it can be stopped at any time
    live_.set("count", int(frames_.size())).set("targetSamples", scene.render.samples).set("width", w).set("height", h);

    for (size_t i = 0; i < frames_.size(); i++) {
      checkCancel(&stopping);
      const int f = frames_[i];
      const std::string key = std::to_string(f), name = outputName(f), path = joinPath(folder, name);
      frameStart_ = now();
      live_.set("frame", f).set("index", int(i) + 1).set("samples", 0);
      live_.erase("frameEta");
      if (!again && exists(path) && (completed_.has(key.c_str()) || !o.overwrite)) {
        made[sig[i]] = path;
        if (!completed_.has(key.c_str())) {
          if (!kept_++) say("warning", "Pictures of an earlier render are kept. Use --again to replace them.");
          say("log", "Frame " + key + ": " + name + " already exists, keeping it");
        }
        finished(f, path, completed_[key]["seconds"].number(), true, false);
        continue;
      }
      if (const auto m = made.find(sig[i]); o.reuseIdentical && m != made.end() && exists(m->second)) {
        phase("Copying identical frame");
        copy(m->second, path);
        if (o.saveRawEXR) copy(rawName(m->second), rawName(path));
        say("log", "Frame " + key + " is identical to " + fileName(m->second) + ", copied");
        finished(f, path, 0, true, true, smalls_[m->second]);
        continue;
      }
      std::set<std::string> later(sig.begin() + long(i) + 1, sig.end());
      for (size_t k = 0; k <= i; k++) later.erase(sig[k]);

      const Scene s = scene.at(f);
      r_->prepare(s, w, h, &stopping, [&](const std::string& p, double q) { phase(p, q); });
      volumeStats();
      film.clear();
      const std::string check = joinPath(folder, "." + name + ".checkpoint"), id = checkpointKey(s, sig[i]);
      if (loadCheckpoint(check, film, id)) say("log", "Frame " + key + ": carrying on at " + std::to_string(film.samples) + " samples");
      trace(film, image, s, check, id, [&](double left) {
        double each = 0;
        const size_t recent = std::min<size_t>(8, times.size());
        for (size_t k = times.size() - recent; k < times.size(); k++) each += times[k] / double(recent);
        if (!recent) each = now() - frameStart_ + left;
        live_.set("totalEta", left + each * double(later.size()));
      });
      r_->resolve(film, image);
      double t = now();
      if (scene.render.denoise != Denoise::off) {
        phase("Denoising");
        if (r_->denoise(image, scene.render.denoise, scene.render.prefilter, scene.render.denoiseQuality, o.transparent)) {
          char b[64];
          std::snprintf(b, sizeof b, "Frame %d: denoised in %.2fs", f, now() - t);
          say("log", b);
        } else if (!r_->denoiserProblem.empty()) {
          say("warning", r_->denoiserProblem);
          r_->denoiserProblem.clear();
        }
      }
      phase("Saving");
      save(image, film, s, path);
      removeFile(check);
      made[sig[i]] = path;
      showPreview(image, film, s);
      const double sec = now() - frameStart_;
      times.push_back(sec);
      double sum = 0;
      for (int k = 0; k < film.count(); k++) sum += double(film.normal->as<float4>()[k].w);
      const int average = int(std::lround(sum / film.count()));
      live_.set("samples", average);
      say("log", "Frame " + key + " finished in " + timeText(sec) + " (" + std::to_string(average) + " samples per pixel on average): " + name);
      finished(f, path, sec, false, true, saveSmall(image, film, s));
    }
    saveSession(true);
    if (!events) std::printf("\r%-78s\r  done in %s: %s\n", "", timeText(before_ + now() - start_).c_str(), folder.c_str());
    emit("done", Json::object().set("seconds", before_ + now() - start_).set("folder", folder).set("frames", int(frames_.size())));
  }
  static std::string rawName(const std::string& p) { return p.substr(0, p.rfind('.')) + "_raw.exr"; }
  static void copy(const std::string& a, const std::string& b) {
    auto u = [](const std::string& p) { return std::filesystem::path(reinterpret_cast<const char8_t*>(p.c_str())); };
    std::error_code ec;
    std::filesystem::copy_file(u(a), u(b), std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) throw Error("Couldn't copy to " + fileName(b) + ": " + ec.message());
  }
  void finished(int f, const std::string& path, double sec, bool reused, bool record, const std::string& little = "") {
    if (!little.empty()) smalls_[path] = little;
    if (record) {
      completed_.set(std::to_string(f), Json::object().set("file", fileName(path)).set("seconds", sec).set("reused", reused));
      saveSession(false);
    }
    emit("frame", Json::object().set("frame", f).set("file", path).set("index", live_["index"]).set("count", live_["count"]).set("seconds", sec).set("reused", reused).set("samples", live_["samples"]).set("small", little));
  }
  void volumeStats() {
    const RenderStats& s = r_->stats;
    live_.set("volumeBytes", s.volumeBytes).set("accelBytes", s.accelBytes).set("voxels", s.voxels).set("resolution", s.resolution).set("lossless", s.lossless);
    live_.set("emissionPercent", double(s.emissionPercent));
  }

  // Samples until the noise or the limit is reached, and saves progress on the way.
  void trace(Film& film, Resolved& image, const Scene& s, const std::string& check, const std::string& id, const std::function<void(double)>& total) {
    const RenderSettings& r = s.render;
    const int target = std::max(1, r.samples);
    double lastPreview = 0, lastCheck = now();
    phase("Rendering", double(film.samples) / target);
    while (film.samples < target && film.active > 0) {
      // Passes of about two seconds keep progress and previews lively.
      const int fit = int(std::min(2.0 / std::max(film.cost * film.active, 1e-9), 1e6));
      int n = std::max(1, std::min({target - film.samples, 64, film.samples == 0 ? std::min(2, fit) : fit}));
      // Noise is checked at fixed sample counts, never by the clock, so the
      // image doesn't depend on how busy the computer is.
      const int first = std::max(1, r.minSamples), stop = film.samples < first ? first : first + ((film.samples - first) / 16 + 1) * 16;
      if (r.adaptive) n = std::min(n, stop - film.samples);
      const int before = film.samples, active = film.active;
      r_->trace(film, n, 0.12, {}, [&](double q) {
        const double done = before + q * n, left = film.cost * active * (target - done);
        live_.set("samples", int(done)).set("fraction", done / target).set("frameEta", left).set("active", 100.0 * active / film.count()).set("rate", 1 / std::max(film.cost, 1e-12));
        total(left);
        report();
      });
      if (r.adaptive && film.samples == stop && film.samples < target) r_->updateConvergence(film, r.noiseThreshold, exposureFactor(s.output));
      live_.set("samples", film.samples).set("active", 100.0 * film.active / film.count());
      if (!preview.empty() && now() - lastPreview > 2.5) {
        r_->resolve(film, image);
        showPreview(image, film, s);
        lastPreview = now();
      }
      if (s.output.checkpointSeconds > 0 && now() - lastCheck > s.output.checkpointSeconds && film.samples < target) {
        saveCheckpoint(check, film, id);
        lastCheck = now();
      }
      if (stopping.on() && film.samples < target && film.active > 0) {
        saveCheckpoint(check, film, id);
        throw Cancelled();
      }
    }
    if (film.active == 0) say("log", "All pixels reached the noise threshold after " + std::to_string(film.samples) + " samples");
  }

  // Writes the finished picture, and the one before denoising if wanted.
  void save(Resolved& r, Film& f, const Scene& s, const std::string& path) {
    const OutputSettings& o = s.output;
    const bool linear = o.format == ImageFormat::exrHalf || o.format == ImageFormat::exrFull;
    Renderer::PresentOptions p;
    p.dither = o.format == ImageFormat::png8 || o.format == ImageFormat::jpeg;
    p.linear = linear;
    writePicture(r_->present(r, f, o, s.bloom, r.width, r.height, p), o.format, o.transparent, o.alphaMode == AlphaMode::premultiplied, path);
    if (!o.saveRawEXR) return;
    const bool d = r.denoised;
    r.denoised = false;
    p.dither = false, p.linear = true;
    writePicture(r_->present(r, f, o, {}, r.width, r.height, p), ImageFormat::exrHalf, true, true, rawName(path));
    r.denoised = d;
  }

  // A small copy of a finished picture, of which the page can show many in a second, whatever the files are.
  std::string saveSmall(Resolved& r, Film& f, const Scene& s) {
    if (small.empty()) return "";
    const double k = std::min(1.0, 1280.0 / std::max(r.width, r.height));
    const int w = std::max(1, int(r.width * k)), h = std::max(1, int(r.height * k));
    OutputSettings o = s.output;
    if (o.format == ImageFormat::exrHalf || o.format == ImageFormat::exrFull || o.view == ViewTransform::raw) o.view = ViewTransform::standard;
    const std::string to = joinPath(small, std::to_string(++smallNumber_) + ".jpg");
    try {
      Renderer::PresentOptions p;
      p.dither = true;
      writePicture(r_->present(r, f, o, s.bloom, w, h, p), ImageFormat::jpeg, false, false, to);
    } catch (Error&) {
      return "";  // the page takes the file itself
    }
    return to;
  }
  // A small picture for the page while the render runs.
  void showPreview(Resolved& r, Film& f, const Scene& s) {
    if (preview.empty()) return;
    const double k = std::min(1.0, 1280.0 / std::max(r.width, r.height));
    const int w = std::max(1, int(r.width * k)), h = std::max(1, int(r.height * k));
    OutputSettings o = s.output;
    o.alphaMode = AlphaMode::straight;
    if (o.format == ImageFormat::exrHalf || o.format == ImageFormat::exrFull || o.view == ViewTransform::raw) o.view = ViewTransform::standard;
    try {
      Renderer::PresentOptions p;
      p.dither = true, p.checker = 12;
      writePicture(r_->present(r, f, o, s.bloom, w, h, p), ImageFormat::png8, o.transparent && !o.checkerboard, false, preview);
      emit("preview", Json::object().set("file", preview));
    } catch (Error& e) {
      say("warning", std::string("Preview failed: ") + e.what());
    }
  }

  // ---- checkpoints
  std::string checkpointKey(Scene s, const std::string& sig) const {
    s.output.checkpointSeconds = 0, s.output.overwrite = false;
    s.render.samples = 0;  // more samples can be added to an old checkpoint
    return s.json().dump() + "|" + std::to_string(std::hash<std::string>()(sig.substr(0, sig.find('{'))));
  }
  void saveCheckpoint(const std::string& path, const Film& f, const std::string& id) {
    const std::string tmp = path + ".partial", head = Json::object().set("key", id).set("samples", f.samples).set("active", f.active).dump();
    FILE* o = px::openFile(tmp.c_str(), "wb");
    if (!o) return;
    const uint64_t n = head.size();
    bool ok = std::fwrite(&n, 8, 1, o) == 1 && std::fwrite(head.data(), 1, n, o) == n;
    for (const BufferRef& b : {f.color, f.half, f.albedo, f.normal, f.list}) ok = ok && std::fwrite(b->data, 1, b->size, o) == b->size;
    ok = std::fclose(o) == 0 && ok;
    if (ok && replaceFile(tmp, path)) return say("log", "Checkpoint saved at " + std::to_string(f.samples) + " samples");
    removeFile(tmp);
    say("warning", "The checkpoint could not be saved; the disk may be full");
  }
  // Goes on where a stopped render was, if nothing about it changed.
  bool loadCheckpoint(const std::string& path, Film& f, const std::string& id) {
    FILE* i = px::openFile(path.c_str(), "rb");
    if (!i) return false;
    uint64_t n = 0;
    bool ok = std::fread(&n, 8, 1, i) == 1 && n < 50000000;
    std::string head(ok ? n : 0, 0), err;
    Json h;
    ok = ok && std::fread(head.data(), 1, n, i) == n && Json::parse(head, h, err);
    if (ok && (h["key"].string("") != id || h["active"].integer() > f.count())) {
      say("log", "Ignoring a checkpoint made with different settings");
      ok = false;
    } else if (ok) {
      for (const BufferRef& b : {f.color, f.half, f.albedo, f.normal, f.list}) ok = ok && std::fread(b->data, 1, b->size, i) == b->size;
      if (!ok) f.clear();
    }
    std::fclose(i);
    if (ok) f.samples = h["samples"].integer(), f.active = h["active"].integer();
    return ok;
  }

  // ---- how long will it take?
  void predict() {
    const int w = scene.output.pixelWidth(), h = scene.output.pixelHeight();
    const RenderSettings& r = scene.render;
    Film film(w, h, r_->device());
    Resolved image(w, h, r_->device());
    std::vector<int> unique;
    std::set<std::string> seen;
    for (int f : frames_)
      if (seen.insert(signature(f)).second) unique.push_back(f);
    std::vector<int> picks = unique;
    if (picks.size() > 3) picks = {unique.front(), unique[unique.size() / 2], unique.back()};
    double seconds = 0, samples = 0;
    live_.set("count", int(picks.size()));
    for (size_t i = 0; i < picks.size(); i++) {
      live_.set("index", int(i) + 1).set("frame", picks[i]);
      frameStart_ = now();
      const Scene s = scene.at(picks[i]);
      r_->prepare(s, w, h, nullptr, [&](const std::string& p, double q) { phase(p, q); });
      volumeStats();
      const double ready = now() - frameStart_;
      film.clear();
      phase("Timing samples", 0);
      r_->trace(film, 2, 0.12);
      const int probe = std::clamp(int(std::min(4 / std::max(film.cost * film.count(), 1e-9), 1e6)), 4, std::max(4, std::min(16, r.samples))) / 2 * 2;
      double t = now();
      r_->trace(film, probe, 0.12, {}, [&](double q) { phase("Timing samples", q); });
      const double cost = (now() - t) / probe;
      const double mean = r.adaptive ? r_->predictSamples(film, r.noiseThreshold, exposureFactor(s.output), std::min(r.minSamples, r.samples), r.samples) : r.samples;
      phase("Timing denoiser and saving");
      t = now();
      r_->resolve(film, image);
      r_->denoise(image, r.denoise, r.prefilter, r.denoiseQuality, s.output.transparent);
      const std::string tmp = joinPath(tempDir(), "quasivol-estimate-" + std::to_string(getpid()) + "." + formatExtension(s.output.format));
      save(image, film, s, tmp);
      removeFile(tmp);
      removeFile(rawName(tmp));
      showPreview(image, film, s);
      seconds += (ready + cost * mean + now() - t) / double(picks.size());
      samples += mean / double(picks.size());
    }
    const double total = seconds * double(unique.size()) + 0.05 * double(frames_.size() - unique.size());
    if (!events)
      std::printf("\r%-78s\r  about %s per frame, %s for %d frames, %d samples per pixel on average\n", "", timeText(seconds).c_str(), timeText(total).c_str(), int(frames_.size()), int(samples));
    emit("estimate", Json::object().set("frameSeconds", seconds).set("seconds", total).set("count", int(frames_.size())).set("unique", int(unique.size())).set("samples", int(samples)));
  }
};

const char* kUsage = R"(usage: quasivol render PROJECT.quasi [options]
       quasivol render "FOLDER/QuasiVol session.json"     carry on with a stopped render

  --output FOLDER      where the images go
  --frames A-B[xSTEP]  frame range, or a single frame
  --size WxH           image size
  --samples N          most samples per pixel
  --device auto|gpu|cpu
  --threads N          processor threads (default: all)
  --again              replace pictures that are already there
  --estimate           measure how long it will take, without rendering
  --events             progress as JSON, for other programs
  --preview FILE.png   keep a small picture of the current state there
  --small FOLDER       keep a small JPEG of every finished picture there
)";
}  // namespace

EarlierRender earlierRender(const Scene& given, const std::string& folder) {
  Scene scene = given;
  scene.output.folder = "";
  const Json done = sessionOf(scene, folder)["completed"];
  EarlierRender r;
  for (int f : scene.timeline.frames()) {
    r.frames++;
    if (!exists(joinPath(folder, imageName(scene, f)))) continue;
    r.there++, r.same += done.has(std::to_string(f).c_str());
  }
  return r;
}

// quasivol render.
int renderMain(const std::vector<std::string>& args) {
  Job j;
  std::string input, output;
  try {
    std::vector<std::pair<std::string, std::string>> set;
    for (size_t i = 0; i < args.size(); i++) {
      const std::string& a = args[i];
      if (a == "--estimate") j.estimate = true;
      else if (a == "--events") j.events = true;
      else if (a == "--again") j.again = true;
      else if (a == "--help" || a == "-h") return std::fputs(kUsage, stdout), 0;
      else if (a.rfind("--", 0) == 0 && i + 1 < args.size()) set.push_back({a, args[++i]});
      else if (input.empty() && a.rfind("-", 0) != 0) input = absolutePath(a);
      else throw Error("Unknown option " + a);
    }
    if (input.empty()) return std::fputs(kUsage, stderr), 2;
    if (fileExt(input) == "json") {
      Json s;
      std::string err;
      if (!Json::parse(readText(input), s, err) || !s["scene"].isObject()) throw Error(fileName(input) + " is not a render session.");
      j.scene = Scene::from(s["scene"]);
      output = s["output"].string(parentPath(input));
      j.device = s["device"].string("auto"), j.threads = s["threads"].integer();
    } else {
      OpenedProject p = openProject(input);
      if (const Json& f = p.doc["fractal"]; f["settings"].isObject()) {
        const Json& t = p.doc["scene"]["timeline"];
        const int a = t["start"].integer(1), b = std::max(a, t["end"].integer(1));
        Json settings = f["settings"];
        // Painted weights, as the bake wants them: "name=x,y,z,cell,nx,ny,nz:layers".
        std::string weights;
        for (const Json& g : f["weights"].items()) {
          if (!weights.empty()) weights += " ";
          for (const char c : g["name"].string("")) weights += std::isalnum(uint8_t(c)) ? std::string(1, c) : mb::sfmt("%%%02X", unsigned(uint8_t(c)));
          weights += "=";
          for (const Json& x : g["lo"].items()) weights += x.dump() + ",";
          weights += g["cell"].dump();
          for (const Json& n : g["n"].items()) weights += "," + n.dump();
          weights += ":";
          bool more = false;
          for (const Json& layer : g["layers"].items()) weights += (more ? "." : "") + layer.string(""), more = true;
        }
        if (!weights.empty()) settings.set("weights", weights);
        Json l = Json::object().set("settings", settings).set("frames", std::to_string(a) + "-" + std::to_string(b));
        if (t["fps"].isNumber()) l.set("fps", t["fps"]);
        p.doc.at("scene").set("lightning", l);
      }
      j.scene = Scene::from(p.doc["scene"]);
      output = j.scene.output.folder;
      if (!output.empty() && !isAbsolute(output)) output = joinPath(parentPath(input), output);
    }
    for (const auto& [k, v] : set) {
      int a = 0, b = 0, c = 1;
      if (k == "--output") output = absolutePath(v);
      else if (k == "--frames") {
        const int n = std::sscanf(v.c_str(), "%d-%dx%d", &a, &b, &c);
        if (n < 1) throw Error("--frames needs a range such as 1-120");
        j.scene.timeline.start = a, j.scene.timeline.end = n > 1 ? b : a, j.scene.timeline.step = c;
      } else if (k == "--size") {
        if (std::sscanf(v.c_str(), "%dx%d", &a, &b) != 2 || a < 16 || b < 16 || a > 32768 || b > 32768) throw Error("--size needs a size such as 1920x1080");
        j.scene.output.width = a, j.scene.output.height = b, j.scene.output.percent = 100;
      } else if (k == "--samples") j.scene.render.samples = std::max(1, std::atoi(v.c_str()));
      else if (k == "--device") j.device = v;
      else if (k == "--threads") j.threads = std::atoi(v.c_str());
      else if (k == "--preview") j.preview = v;
      else if (k == "--small") j.small = v, makeDirs(v);
      else throw Error("Unknown option " + k);
    }
    j.folder = output;
    j.run();
    return 0;
  } catch (Cancelled&) {
    if (j.events) std::printf("@%s\n", Json::object().set("event", "stopped").set("stopped", true).dump().c_str());
    else std::printf("\n  Stopped. To carry on:\n  quasivol render \"%s\"\n", joinPath(j.folder, kSession).c_str());
    return 130;
  } catch (std::exception& e) {
    if (j.events) std::printf("@%s\n", Json::object().set("event", "error").set("message", e.what()).dump().c_str());
    else std::fprintf(stderr, "\nerror: %s\n", e.what());
    return 1;
  }
}

}  // namespace qv
