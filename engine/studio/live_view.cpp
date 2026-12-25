// The background thread of the live picture: renders sample after sample, and starts over when
// the scene changes.
#include "live_view.h"

#include <chrono>
#include <cmath>

#include "../platform/platform.h"

namespace qv {

namespace {
Json vec3(const double3& v) {
  Json a = Json::array();
  a.push(v.x), a.push(v.y), a.push(v.z);
  return a;
}
}  // namespace

void LiveView::setDevice(const std::string& which, int threads) {
  std::lock_guard<std::mutex> l(m_);
  if (which == device_ && threads == threads_) return;
  device_ = which, threads_ = threads, reopen_ = true, revision_++;
  if (cancel_) cancel_->cancel();
  wake_.notify_all();
}

// Takes a new scene. The thread notices it and starts over.
uint64_t LiveView::show(const Scene& s, int width, int height, Pass pass) {
  Request q;
  q.scene = s;
  // Names and layout don't affect the picture, so they don't restart it.
  for (auto& v : q.scene.volumes) {
    v.name.clear(), v.keys.clear();
    for (auto& n : v.graph.nodes) n.x = n.y = 0, n.label.clear();
    if (v.visible) q.files += v.id + "|" + v.path + "|" + std::to_string(int(v.precision)) + "\n";
  }
  for (auto& l : q.scene.lights) l.name.clear(), l.keys.clear();
  q.scene.camera.keys.clear();
  const OutputSettings o = q.scene.output;
  OutputSettings& k = q.scene.output = {};
  k.view = o.view, k.exposure = o.exposure, k.contrast = o.contrast, k.saturation = o.saturation, k.gamma = o.gamma;
  k.transparent = o.transparent, k.transparentGlow = o.transparentGlow, k.checkerboard = o.checkerboard;
  q.width = std::clamp(width, 16, 7680), q.height = std::clamp(height, 16, 4320), q.pass = pass;
  q.key = q.scene.json().dump() + "|" + std::to_string(q.width) + "x" + std::to_string(q.height) + "|" + std::to_string(int(pass));

  std::lock_guard<std::mutex> l(m_);
  if (q.key == request_.key) return revision_;
  // Loading is only interrupted when the files change, never because a slider moved.
  if (cancel_ && q.files != loading_) cancel_->cancel();
  request_ = std::move(q);
  revision_++;
  if (!started_) {
    started_ = true;
    std::thread([this] { loop(); }).detach();
  }
  wake_.notify_all();
  return revision_;
}

void LiveView::setPaused(bool p) {
  std::lock_guard<std::mutex> l(m_);
  if (paused_ == p) return;
  paused_ = p, revision_++;
  if (p && cancel_) cancel_->cancel();
  wake_.notify_all();
}

bool LiveView::frame(uint64_t after, double seconds, Frame& out) {
  std::unique_lock<std::mutex> l(m_);
  // A number from before a restart of the program counts as "nothing yet".
  if (after > frame_.number) after = 0;
  if (!ready_.wait_for(l, std::chrono::duration<double>(seconds), [&] { return frame_.number > after; })) return false;
  out = frame_;
  return true;
}

void LiveView::report(bool force) {
  if (!force && now() - lastStatus_ < 0.08) return;
  lastStatus_ = now();
  onStatus(status_);
}

// The thread: waits for something to draw, and reports what goes wrong.
void LiveView::loop() {
  preferFastCores();
  giveWay();  // without a graphics card it would take every core from the window
  std::unique_ptr<Renderer> r;
  uint64_t seen = 0;
  bool idle = false;
  for (;;) {
    Request q;
    std::shared_ptr<CancelFlag> flag;
    bool paused;
    std::string device;
    int threads;
    {
      std::unique_lock<std::mutex> l(m_);
      wake_.wait(l, [&] { return revision_ != seen || !idle; });
      seen = revision_;
      q = request_, paused = paused_, device = device_, threads = threads_;
      if (reopen_) r.reset(), film_.reset(), resolved_.reset(), reopen_ = false;
      cancel_ = flag = std::make_shared<CancelFlag>();
      loading_ = q.files;
    }
    idle = true;
    if (q.key.empty()) continue;
    try {
      if (paused) {
        if (r) r->releaseVolumes();
        film_.reset(), resolved_.reset();
        status_ = Json::object().set("phase", "Paused while rendering").set("paused", true);
        report(true);
        continue;
      }
      if (!r) {
        r = std::make_unique<Renderer>(openDevice(device, threads));
        r->keepUnusedGrids = true;
        cost_ = r->device().firstCost;
      }
      draw(*r, q, seen, flag.get());
    } catch (Cancelled&) {
      if (!changed(seen)) idle = false;
    } catch (std::exception& e) {
      if (flag->on()) continue;
      status_ = Json::object().set("error", e.what());
      report(true);
    }
  }
}

// One picture: coarse at first while something moves, then more and more samples.
void LiveView::draw(Renderer& r, const Request& q, uint64_t seen, const CancelFlag* cancel) {
  status_ = Json::object().set("device", r.device().name).set("gpu", r.device().gpu);
  const double began = now();
  r.prepare(q.scene, q.width, q.height, cancel, [&](const std::string& p, double f) {
    status_.set("phase", p);
    if (f >= 0) status_.set("fraction", f);
    else status_.erase("fraction");
    if (now() - began > 0.08) report();
  });
  status_.erase("phase"), status_.erase("fraction");
  status_.set("memory", r.stats.volumeBytes + r.stats.accelBytes).set("lossless", r.stats.lossless).set("voxels", r.stats.voxels).set("resolution", r.stats.resolution);

  Json all = Json::object();
  for (const auto& v : q.scene.volumes) {
    double3 lo, hi;
    if (!r.localBounds(v.id, lo, hi)) continue;
    const auto* g = r.grids(v.id);
    const V3 b = g ? bakedRotation(*g) : v3(0);
    Json around = Json::array();
    for (const double3& p : r.outline(v.id)) around.push(vec3(d3(std::round(p.x * 1e4) / 1e4, std::round(p.y * 1e4) / 1e4, std::round(p.z * 1e4) / 1e4)));
    all.set(v.id, Json::object().set("lo", vec3(lo)).set("around", around).set("hi", vec3(hi)).set("baked", vec3(d3(b.x, b.y, b.z))).set("grids", g ? gridInfoJson(*g) : Json::array()));
  }
  if (const std::string s = all.dump(); s != bounds_) bounds_ = s, onBounds(all);

  const RenderSettings& set = q.scene.render;
  const int target = std::max(1, set.viewportSamples);
  // A quick, coarser picture first whenever a full-size one would feel slow;
  // refinement starts when input pauses.
  std::vector<int> steps{1};
  if (const double full = cost_ * q.width * q.height; full > 0.03) steps.insert(steps.begin(), std::clamp(int(std::ceil(std::sqrt(full / 0.02))), 2, 8));
  for (size_t k = 0; k < steps.size(); k++) {
    const int div = steps[k], w = std::max(16, q.width / div), h = std::max(16, q.height / div);
    if (k > 0) {
      std::unique_lock<std::mutex> l(m_);
      if (wake_.wait_for(l, std::chrono::milliseconds(120), [&] { return revision_ != seen; })) return;
    }
    if (!film_ || film_->width != w || film_->height != h) {
      film_.reset(), resolved_.reset();
      film_ = std::make_unique<Film>(w, h, r.device());
      resolved_ = std::make_unique<Resolved>(w, h, r.device());
    } else {
      film_->clear();
    }
    Film& f = *film_;
    f.cost = cost_;
    r.prepare(q.scene, w, h, cancel);
    const int last = div > 1 ? 1 : target;
    double lastDenoise = 0;
    while (f.samples < last && f.active > 0) {
      const double per = std::max(f.cost * f.active, 1e-9);
      const int n = std::min(last - f.samples, f.samples == 0 ? 1 : std::max(1, std::min(f.samples, int(std::min(0.25 / per, 1e6)))));
      const bool ok = r.trace(f, n, 0.025, [&] { return changed(seen); });
      cost_ = f.cost;
      if (!ok) return;
      if (set.adaptive && f.samples >= 32) r.updateConvergence(f, set.noiseThreshold, exposureFactor(q.scene.output));
      const bool final = f.samples >= last || f.active == 0, best = final && div == 1;
      // Early previews are denoised quickly, the final one well.
      const bool wants = set.viewportDenoise && set.denoise != Denoise::off && q.pass == Pass::beauty;
      r.resolve(f, *resolved_);
      status_.set("samples", div > 1 ? 0 : f.active == 0 ? target : f.samples).set("target", target).set("speed", 1 / std::max(f.cost, 1e-12)).set("done", best);
      if (wants && (final || f.samples <= 4 || now() - lastDenoise > 0.7)) {
        if (!r.denoise(*resolved_, best ? set.denoise : Denoise::albedo, best ? set.prefilter : Prefilter::none, best ? set.denoiseQuality : Quality::fast, q.scene.output.transparent) && !r.denoiserProblem.empty())
          status_.set("note", r.denoiserProblem);
        lastDenoise = now();
      } else if (wants && !final && resolved_->denoised) {
        report();
        continue;  // keep showing the last clean picture
      }
      Renderer::PresentOptions p;
      p.pass = q.pass, p.dither = true, p.maxSamples = std::max(1, f.samples), p.checker = 12;
      const Picture pic = r.present(*resolved_, f, q.scene.output, q.scene.bloom, w, h, p);
      auto bytes = std::make_shared<std::string>(pic.px.size() * 4, char(255));
      for (size_t i = 0; i < pic.px.size(); i++) {
        const float4& c = pic.px[i];
        auto put = [&](int at, float x) { (*bytes)[i * 4 + size_t(at)] = char(uint8_t(std::clamp(x, 0.f, 1.f) * 255 + 0.5f)); };
        put(0, c.x), put(1, c.y), put(2, c.z);
      }
      {
        std::lock_guard<std::mutex> l(m_);
        frame_ = {frame_.number + 1, seen, w, h, bytes};
        ready_.notify_all();
      }
      report(final);
    }
  }
}

}  // namespace qv
