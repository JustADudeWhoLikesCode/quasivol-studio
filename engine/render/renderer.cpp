// Loads a scene's volumes, prepares light and materials, traces the picture sample by sample, and
// removes its noise.
#include "renderer.h"

#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <numbers>

#include "../platform/platform.h"

namespace qv {

using msl::vec;
using namespace gpu;

namespace {
std::string fmt(const char* f, auto... a) {
  char b[512];
  std::snprintf(b, sizeof b, f, a...);
  return b;
}
constexpr double kPi = std::numbers::pi;
constexpr int64_t kMaxCells = 6000000;
}  // namespace

float exposureFactor(const OutputSettings& o) { return std::exp2(o.exposure); }

// ------------------------------------------------------------------ volumes

struct Renderer::Grid {
  VTGridData data{};
  VTGridInfo info{};
  Affine toWorld;
  BufferRef top, nodes, leaves;
  std::vector<double3> outline;
  ~Grid() { vt_grid_free(&data); }
  uint64_t bytes() const { return data.topBytes + data.nodeBytes + data.leafBytes; }
};

// A volume in memory: its grids, its material, and how much light can be stopped where.
struct Renderer::Volume {
  VolumeObject object;
  std::string contentKey;
  std::vector<VTGridInfo> infos;
  uint64_t fileBytes = 0;
  std::map<GridSlot, std::shared_ptr<Grid>> grids;
  GraphCompiler compiler;
  std::string structure;
  // geometry
  std::string gridKey, majKey;
  int boxMin[3] = {0, 0, 0}, boxDim[3] = {1, 1, 1}, majDim[3] = {1, 1, 1};
  int cell = 8;
  Affine refI2L;
  std::vector<BufferRef> ranges;
  BufferRef maj, emit, params, luts, program;

  Affine refToLocal() const { return refI2L * Affine::translate(d3(boxMin[0], boxMin[1], boxMin[2]) - 0.5); }
  Affine refToWorld() const { return Affine::from(object.matrix(bakedRotation(infos))) * refToLocal(); }
  int64_t cells() const { return int64_t(majDim[0]) * majDim[1] * majDim[2]; }
  uint64_t gridBytes() const {
    uint64_t n = 0;
    for (const auto& [k, g] : grids) n += g->bytes();
    return n;
  }
};

Renderer::Renderer(std::unique_ptr<Device> d) : dev_(std::move(d)) {
  const float4 black = vec<float4>(0.f);
  dummy_ = dev_->texture(1, 1, Device::Use::image, &black);
}
Renderer::~Renderer() {
  try {
    dev_->wait();
  } catch (...) {
  }
}

FrameSource& Renderer::source(const std::string& path) {
  auto& s = sources_[path];
  if (!s) {
    try {
      s = std::make_unique<FrameSource>(path);
    } catch (...) {
      sources_.erase(path);
      throw;
    }
  }
  return *s;
}

void Renderer::releaseVolumes() {
  volumes_.clear();
  active_.clear();
  emitBuffer_ = volumeBuffer_ = nullptr;
  emitKey_.clear();
  updateReachable();
  stats = {};
}

const std::vector<VTGridInfo>* Renderer::grids(const std::string& id) const {
  const auto i = volumes_.find(id);
  return i == volumes_.end() ? nullptr : &i->second->infos;
}

void Renderer::updateReachable() {
  std::vector<BufferRef> all;
  for (const auto& [id, v] : volumes_) {
    for (const auto& [k, g] : v->grids) all.insert(all.end(), {g->top, g->nodes, g->leaves});
    all.insert(all.end(), v->ranges.begin(), v->ranges.end());
    for (const auto& b : {v->maj, v->emit, v->params, v->luts, v->program})
      if (b) all.push_back(b);
  }
  if (emitBuffer_) all.push_back(emitBuffer_);
  dev_->setReachable(all);
}

template <class T>
BufferRef Renderer::upload(const std::vector<T>& v, const std::string& what, const BufferRef& reuse) {
  const size_t n = v.size() * sizeof(T);
  const BufferRef b = reuse && reuse->size >= n && reuse->size < n * 4 + 4096 ? reuse : dev_->buffer(n, what);
  std::memcpy(b->data, v.data(), n);
  return b;
}

// Runs a kernel over many items in pieces short enough to keep the screen responsive.
void Renderer::pieces(const std::string& kernel, int64_t count, int64_t piece, const CancelFlag* c, const std::function<Args(uint32_t)>& args) {
  for (int64_t first = 0; first < count; first += piece) {
    if (c && c->on()) dev_->wait();
    checkCancel(c);
    dev_->submit(kernel, args(uint32_t(first)), int(std::min(piece, count - first)));
  }
  dev_->wait();
}

// Gets everything ready for a frame. What didn't change since the last one is used again.
void Renderer::prepare(const Scene& s, int width, int height, const CancelFlag* cancel, const Status& status) {
  std::vector<const VolumeObject*> visible;
  for (const auto& v : s.volumes)
    if (v.visible && visible.size() < 8) visible.push_back(&v);
  std::erase_if(volumes_, [&](const auto& e) { return std::none_of(visible.begin(), visible.end(), [&](const VolumeObject* v) { return v->id == e.first; }); });
  active_.clear();
  for (const VolumeObject* v : visible)
    if (auto x = loadVolume(*v, s.timeline.current, cancel, status)) active_.push_back(x);
  setMaterial(s.render, status);
  for (size_t i = 0; i < active_.size(); i++) buildBounds(*active_[i], int(i), s, cancel, status);
  buildEmission(s, cancel, status);

  // Strength, rotation and visibility don't change the image itself.
  EnvironmentSettings e = s.environment;
  e.strength = 1, e.rotation = 0, e.visibleToCamera = true;
  Scene only;
  only.environment = e;
  const std::string key = only.json()["environment"].dump();
  if (!env_ || key != envKey_) {
    env_ = std::make_unique<EnvironmentMap>(e, *dev_);
    envKey_ = key;
  }
  buildLights(s);
  fillFrame(s, width, height);
  updateReachable();

  stats.volumeBytes = stats.accelBytes = stats.fileBytes = 0;
  stats.voxels = 0;
  stats.lossless = true;
  for (const auto& v : active_) {
    stats.volumeBytes += v->gridBytes();
    stats.fileBytes += v->fileBytes;
    for (const auto& b : v->ranges) stats.accelBytes += b->size;
    for (const auto& b : {v->maj, v->emit})
      if (b) stats.accelBytes += b->size;
    for (const auto& g : v->infos)
      if (g.activeVoxels > 0) {
        stats.voxels += g.activeVoxels;
        break;
      }
    for (const auto& [k, g] : v->grids) stats.lossless &= !(g->data.usedCompact && g->data.maxError > 0);
  }
  if (emitBuffer_) stats.accelBytes += emitBuffer_->size;
  stats.resolution = active_.empty() ? "" : fmt("%d x %d x %d", active_[0]->boxDim[0], active_[0]->boxDim[1], active_[0]->boxDim[2]);
}

// Loads the grids that the material asks for.
std::shared_ptr<Renderer::Volume> Renderer::loadVolume(const VolumeObject& v, int frame, const CancelFlag* cancel, const Status& status) {
  auto& held = volumes_[v.id];
  if (!held) held = std::make_shared<Volume>();
  const std::shared_ptr<Volume> s = held;
  std::unique_ptr<VdbFile> file;
  int stored = 0;
  if (v.path.empty()) {
    s->contentKey.clear();
    s->infos.clear();
  } else {
    FrameSource& src = source(v.path);
    if (!src.stored(frame - v.frameOffset, v.sequenceEnd, stored)) return nullptr;
    const std::string key = src.contentKey(stored);
    if (key != s->contentKey || s->infos.empty()) {
      status("Opening " + (src.isSequence() ? "frame " + std::to_string(stored) + " of " : std::string()) + v.name, -1);
      s->grids.clear();  // free the previous frame first to keep the peak low
      s->contentKey.clear();
      updateReachable();
      file = std::make_unique<VdbFile>(src.open(stored, cancel));
      s->infos = file->grids;
      s->fileBytes = file->bytes();
      s->contentKey = key;
    }
  }
  s->object = v;
  std::set<std::string> known, vectors;
  for (const auto& g : s->infos) {
    if (g.supported) known.insert(g.name);
    if (g.channels == 3) vectors.insert(g.name);
  }
  s->compiler = GraphCompiler(v.graph, known, vectors);
  s->structure = GraphCompiler::structure(v.graph);
  if (!s->compiler.error.empty()) throw Error(s->compiler.error);

  // Load exactly the channels the material reads.
  const auto& slots = s->compiler.slots;
  auto needed = [&](const GridSlot& k) { return std::find(slots.begin(), slots.end(), k) != slots.end(); };
  uint64_t others = 0;
  for (const auto& [id, x] : volumes_)
    if (x != s) others += x->gridBytes();
  const uint64_t total = others + s->gridBytes(), budget = dev_->volumeBudget;
  const bool missing = std::any_of(slots.begin(), slots.end(), [&](const GridSlot& k) { return !s->grids.count(k); });
  // The live view keeps grids a material stopped using, while there is plenty
  // of room, so reconnecting a node is instant.
  if (!keepUnusedGrids || total > budget / 3 || (total > budget / 6 && missing)) std::erase_if(s->grids, [&](const auto& e) { return !needed(e.first); });
  for (size_t n = 0; n < slots.size(); n++) {
    const GridSlot& slot = slots[n];
    if (s->grids.count(slot)) continue;
    checkCancel(cancel);
    if (!file) file = std::make_unique<VdbFile>(source(v.path).open(stored, cancel));
    const std::string label = "Loading " + slot.name + (slots.size() > 1 ? fmt(" (%d of %d)", int(n) + 1, int(slots.size())) : "");
    status(label, 0);
    int index = 0;
    while (index < int(file->grids.size()) && slot.name != file->grids[size_t(index)].name) index++;
    const uint64_t used = others + s->gridBytes();
    const double t = now();
    auto g = std::make_shared<Grid>();
    char err[VT_ERR_LEN] = "";
    const std::function<void(double)> progress = [&](double f) { status(label, f); };
    const int ok = vt_grid_load(file->handle(), index, slot.channel, int(v.precision), size_t(budget > used ? (budget - used) / (slots.size() - n) : 0), cpuCount(),
                                cancel ? &cancel->value : nullptr, [](void* u, double f) { (*static_cast<const std::function<void(double)>*>(u))(f); },
                                const_cast<std::function<void(double)>*>(&progress), &g->data, err);
    checkCancel(cancel);
    if (!ok) throw Error(err);
    if (g->data.leafBytes > dev_->largestBuffer)
      throw Error("This volume needs " + bytesText(double(g->data.leafBytes)) + " of voxel data, more than the GPU can address at once. Set Voxel precision to Compact and try again.");
    g->info = file->grids[size_t(index)];
    g->toWorld = Affine::from(g->info.indexToWorld);
    // Evenly spread directions.
    constexpr int kDirections = 96;
    double dirs[kDirections * 3], points[kDirections * 3];
    for (int i = 0; i < kDirections; i++) {
      const double z = 1 - (2 * i + 1) / double(kDirections), r = std::sqrt(1 - z * z), a = i * 2.399963229728653;
      dirs[i * 3] = r * std::cos(a), dirs[i * 3 + 1] = r * std::sin(a), dirs[i * 3 + 2] = z;
    }
    if (vt_grid_outline(&g->data, kDirections, dirs, points))
      for (int i = 0; i < kDirections; i++) {
        const double3 p = g->toWorld.point(d3(points[i * 3], points[i * 3 + 1], points[i * 3 + 2]));
        if (std::none_of(g->outline.begin(), g->outline.end(), [&](const double3& q) { return length(q - p) < 1e-9; })) g->outline.push_back(p);
      }
    g->top = dev_->wrap(g->data.top, g->data.topBytes);
    g->nodes = dev_->wrap(g->data.nodes, g->data.nodeBytes);
    g->leaves = dev_->wrap(g->data.leaves, g->data.leafBytes);
    s->grids[slot] = g;
    log(fmt("Loaded %s: %llu blocks, %s in memory, %s in %.2fs", slot.name.c_str(), static_cast<unsigned long long>(g->data.leafCount), bytesText(double(g->bytes())).c_str(),
            g->data.usedCompact ? fmt("compact (largest error %.2g)", g->data.maxError).c_str() : "lossless", now() - t));
  }
  return s;
}

void Renderer::setMaterial(const RenderSettings& r, const Status& status) {
  Material m;
  m.volumes = int(active_.size());
  m.biased = r.mode == TraceMode::biased;
  for (size_t i = 0; i < active_.size(); i++) {
    if (dev_->gpu) m.metal += active_[i]->compiler.metal(int(i));
    m.emission |= active_[i]->compiler.emission;
  }
  hasEmission_ = m.emission;
  if (dev_->gpu) status("Compiling material", -1);
  const double t = now();
  if (dev_->setMaterial(m)) log(fmt("Compiled material in %.2fs", now() - t));
}

// A volume as the shaders read it.
gpu::GPUVolume Renderer::describe(const Volume& s) const {
  GPUVolume g{};
  const Affine w = s.refToWorld(), l = s.refToLocal();
  auto dims = [](const int* d, float last) { return vec<float4>(float(d[0]), float(d[1]), float(d[2]), last); };
  g.refToWorld = w.single();
  g.worldToRef = w.inverse().single();
  g.refToLocal = l.single();
  g.boxMax = dims(s.boxDim, float(s.cell));
  for (int i = 0; i < 3; i++) g.majDim[i] = s.majDim[i];
  g.majDim.w = int(s.object.interpolation);
  g.normScale = vec<float4>(1 / g.boxMax.x, 1 / g.boxMax.y, 1 / g.boxMax.z, float(w.meanScale()));
  auto address = [](const BufferRef& b) { return b ? b->address : 0; };
  g.maj = address(s.maj);
  g.emitMax = address(s.emit);
  g.params = address(s.params);
  g.luts = address(s.luts);
  g.program = address(s.program);
  for (size_t i = 0; i < s.compiler.slots.size(); i++) {
    const auto it = s.grids.find(s.compiler.slots[i]);
    if (it == s.grids.end()) continue;
    const Grid& q = *it->second;
    const VTGridData& d = q.data;
    GPUGrid& o = g.grids[i];
    o.top = q.top->address;
    o.nodes = q.nodes->address;
    o.leaves = q.leaves->address;
    o.range = i < s.ranges.size() ? s.ranges[i]->address : 0;
    const double tol = s.refI2L.meanScale() * 1e-6;
    auto close = [&](double3 a, double3 b, double k) { return std::fabs(a.x - b.x) <= k && std::fabs(a.y - b.y) <= k && std::fabs(a.z - b.z) <= k; };
    const bool same = close(q.toWorld.x, s.refI2L.x, tol) && close(q.toWorld.y, s.refI2L.y, tol) && close(q.toWorld.z, s.refI2L.z, tol) && close(q.toWorld.t, s.refI2L.t, tol * 1000);
    for (int k = 0; k < 3; k++) o.topMin[k] = d.topMin[k], o.topDim[k] = d.topDim[k], o.offset[k] = s.boxMin[k];
    o.topMin.w = same ? 1 : 0;
    o.refToGrid = (Affine::translate(d3(0.5)) * q.toWorld.inverse() * l).single();
    o.scale = d.valueScale;
    o.outside = d.background;
  }
  return g;
}

// The colors of single points, for exporting a mesh.
void Renderer::shade(const std::string& volume, const std::vector<float3>& at, float wide, int frame, float fps, std::vector<float4>& color, std::vector<float4>& light, const CancelFlag* cancel) {
  size_t index = 0;
  while (index < active_.size() && active_[index]->object.id != volume) index++;
  if (index == active_.size() || dev_->gpu) throw Error("This volume isn't ready.");
  const Affine toRef = active_[index]->refToLocal().inverse();
  const size_t n = at.size();
  color.resize(n), light.resize(n);
  if (!n) return;
  const BufferRef in = dev_->buffer(n * sizeof(float4), "places"), out = dev_->buffer(n * 2 * sizeof(float4), "colors");
  for (size_t i = 0; i < n; i++) in->as<float4>()[i] = vec<float4>(f3(toRef.point(d3(at[i]))), wide);
  BuildArgs a;
  a.volume = uint32_t(index), a.frame = float(frame), a.time = float(frame) / fps;
  pieces("shade", int64_t(n), 1 << 18, cancel, [&](uint32_t first) {
    a.first = first;
    return Args().set(0, volumeBuffer_).value(1, a).set(2, in).set(3, out);
  });
  for (size_t i = 0; i < n; i++) color[i] = out->as<float4>()[2 * i], light[i] = out->as<float4>()[2 * i + 1];
}

void Renderer::uploadVolumes() {
  std::vector<GPUVolume> v;
  for (const auto& a : active_) v.push_back(describe(*a));
  if (v.empty()) v.push_back({});
  volumeBuffer_ = upload(v, "volumes");
}

// Upper limits of the density in every cell. They let rays pass empty space in one step.
void Renderer::buildBounds(Volume& s, int index, const Scene& scene, const CancelFlag* cancel, const Status& status) {
  const auto& slots = s.compiler.slots;
  const float frame = float(scene.timeline.current);
  std::string key = s.contentKey + "|";
  for (const auto& k : slots) key += k.name + "." + std::to_string(k.channel) + ",";
  key += fmt("|%d|%d", int(s.object.interpolation), int(s.object.precision));
  if (key != s.gridKey || !s.maj) {
    // Shared voxel space: the finest grid, covering every used grid.
    const Grid* ref = nullptr;
    for (const auto& k : slots) {
      const Grid* g = s.grids.at(k).get();
      if (!ref || g->toWorld.meanScale() < ref->toWorld.meanScale()) ref = g;
    }
    const VTGridInfo* any = nullptr;
    for (const auto& g : s.infos)
      if (g.hasBBox && !any) any = &g;
    if (ref) {
      s.refI2L = ref->toWorld;
      double3 lo = d3(INFINITY), hi = d3(-INFINITY);
      for (const auto& k : slots) {
        const Grid& g = *s.grids.at(k);
        double3 a, b;
        const int *p = g.data.bboxMin, *q = g.data.bboxMax;
        (s.refI2L.inverse() * g.toWorld).box(d3(p[0], p[1], p[2]) - 0.5, d3(q[0], q[1], q[2]) - 0.5, a, b);
        lo = lower(lo, a), hi = upper(hi, b);
      }
      for (int i = 0; i < 3; i++) {
        s.boxMin[i] = int(std::floor((lo[i] - 1.5) / 8) * 8);
        s.boxDim[i] = int(std::ceil((hi[i] + 2.5) / 8) * 8) - s.boxMin[i];
      }
    } else if (any) {
      s.refI2L = Affine::from(any->indexToWorld);
      for (int i = 0; i < 3; i++) s.boxMin[i] = any->bboxMin[i], s.boxDim[i] = any->bboxMax[i] - any->bboxMin[i] + 1;
    } else {
      // No file: a procedural volume in a cube two units wide.
      s.refI2L = Affine::scale(1.0 / 128) * Affine::translate(d3(0.5));
      for (int i = 0; i < 3; i++) s.boxMin[i] = -128, s.boxDim[i] = 256;
    }
    s.cell = 8;
    auto measure = [&] { for (int i = 0; i < 3; i++) s.majDim[i] = (s.boxDim[i] + s.cell - 1) / s.cell; };
    measure();
    while (s.cells() > kMaxCells) s.cell *= 2, measure();
    const size_t bytes = size_t(s.cells()) * 4;
    s.ranges.clear();
    s.maj = s.emit = nullptr;
    for (size_t i = 0; i < slots.size(); i++) s.ranges.push_back(dev_->buffer(bytes, "bounds"));
    s.maj = dev_->buffer(bytes, "the step grid");
    s.gridKey = key;
    s.majKey.clear();
    if (!slots.empty()) {
      status("Measuring empty space", -1);
      const double t = now();
      uploadVolumes();
      updateReachable();
      for (size_t i = 0; i < slots.size(); i++) {
        BuildArgs a;
        a.volume = uint32_t(index), a.slot = uint32_t(i);
        pieces("buildRange", s.cells(), 1 << 20, cancel, [&](uint32_t first) {
          a.first = first;
          return Args().set(0, volumeBuffer_).value(1, a);
        });
      }
      log(fmt("Bounds for %d x %d x %d cells of %d voxels in %.2fs", s.majDim[0], s.majDim[1], s.majDim[2], s.cell, now() - t));
    }
  }

  const auto params = s.compiler.params(s.object.graph), luts = s.compiler.tables(s.object.graph);
  auto raw = [](const auto& v) { return std::string(reinterpret_cast<const char*>(v.data()), v.size() * sizeof(v[0])); };
  std::string k = raw(params) + s.structure + fmt("|%.17g|%g|%d", s.refToWorld().meanScale(), s.object.graph.uses("time") ? double(frame) : 0.0, int(hasEmission_));
  for (const Node& n : s.object.graph.nodes)
    if (n.hasRamp) k += n.ramp.mode + raw(n.ramp.stops);
  if (s.object.graph.uses("coords")) {
    const msl::float4x4 m = s.refToWorld().single();
    k += std::string(reinterpret_cast<const char*>(&m), sizeof m);
  }
  if (k == s.majKey) return;
  s.params = upload(params, "parameters", s.params);
  s.luts = upload(luts, "color tables", s.luts);
  s.program = upload(s.compiler.program(), "the material", s.program);
  if (hasEmission_ && !s.emit) s.emit = dev_->buffer(size_t(s.cells()) * 4, "emission bounds");
  uploadVolumes();
  updateReachable();
  BuildArgs a;
  a.volume = uint32_t(index);
  a.frame = frame;
  a.time = frame / std::max(1.0f, scene.timeline.fps);
  pieces("buildMajorant", s.cells(), 1 << 21, cancel, [&](uint32_t first) {
    a.first = first;
    return Args().set(0, volumeBuffer_).value(1, a);
  });
  a.first = 0;
  dev_->run("mergeMajorant", Args().set(0, volumeBuffer_).value(1, a), (s.majDim[0] + 15) / 16, (s.majDim[1] + 15) / 16, (s.majDim[2] + 15) / 16);
  s.majKey = k;
}

// ------------------------------------------------------------------ emission

namespace {
// GPU threads finish in any order. Sorting the cells by position makes every
// render of the same scene identical.
void appendSorted(const GPUEmitCell* c, size_t n, const uint32_t dim[3], std::vector<GPUEmitCell>& out) {
  struct Item {
    uint32_t key, at;
  };
  std::vector<Item> a(n), t(n);
  for (size_t i = 0; i < n; i++) a[i] = {((c[i].xy & 0xffff) * dim[1] + (c[i].xy >> 16)) * dim[2] + (c[i].zv & 0xffff), uint32_t(i)};
  for (int shift : {0, 11, 22}) {
    std::vector<size_t> start(2049, 0);
    for (const Item& e : a) start[((e.key >> shift) & 2047) + 1]++;
    for (size_t i = 1; i <= 2048; i++) start[i] += start[i - 1];
    for (const Item& e : a) t[start[(e.key >> shift) & 2047]++] = e;
    a.swap(t);
  }
  for (const Item& e : a) out.push_back(c[e.at]);
}
}  // namespace

// A coarse map of the volume's own light, so that rays are aimed at the bright parts.
void Renderer::buildEmission(const Scene& scene, const CancelFlag* cancel, const Status& status) {
  uploadVolumes();
  if (!hasEmission_ || active_.empty()) {
    emitBuffer_ = nullptr;
    emitKey_.clear();
    emit_ = {};
    stats.emissionPercent = 0;
    stats.emissionCells = 0;
    return;
  }
  std::string key = fmt("%g", double(scene.render.emissionResolution));
  for (const auto& v : active_) key += "#" + v->gridKey + v->majKey;
  if (key == emitKey_) return;
  status("Preparing emission lighting", -1);
  const double t0 = now();
  const float percent = std::clamp(scene.render.emissionResolution, 0.1f, 100.f);
  const float frame = float(scene.timeline.current);
  updateReachable();
  std::vector<GPUEmitCell> cells;
  std::vector<float> sizes;
  float worst = percent;
  const size_t room = size_t(kMaxCells) / active_.size();
  for (size_t vi = 0; vi < active_.size(); vi++) {
    const Volume& s = *active_[vi];
    float size = 100 / percent;
    uint32_t d[3];
    auto measure = [&] {
      double n = 1;
      for (int i = 0; i < 3; i++) d[i] = uint32_t(std::ceil(float(s.boxDim[i]) / size)), n *= d[i];
      return n;
    };
    while (measure() > 4e8) size *= 1.1f;  // keeps the number of candidates reasonable for huge volumes
    for (int attempt = 0; attempt < 6; attempt++) {
      const int64_t total = int64_t(measure());
      const BufferRef counter = upload(std::vector<uint32_t>{0, 0, 0, 0}, "a counter"), out = dev_->buffer(room * sizeof(GPUEmitCell), "emission cells");
      ProxyArgs a;
      a.volume = uint32_t(vi), a.capacity = uint32_t(room);
      a.dim = {d[0], d[1], d[2]};
      a.size = size, a.frame = frame, a.time = frame / std::max(1.0f, scene.timeline.fps);
      pieces("buildProxy", total, 1 << 22, cancel, [&](uint32_t first) {
        a.first = first;
        return Args().set(0, volumeBuffer_).value(1, a).set(2, counter).set(3, out);
      });
      const size_t n = *counter->as<uint32_t>();
      if (n <= room) {
        appendSorted(out->as<GPUEmitCell>(), n, d, cells);
        break;
      }
      size *= std::max(1.05f, float(std::cbrt(double(n) / double(room))) * 1.03f);
    }
    sizes.push_back(size);
    worst = std::min(worst, 100 / size);
  }
  // Weights in reference units; the world scale is applied when a frame is set up.
  const size_t nv = active_.size();
  EmitInfo e;
  e.luminance.assign(nv, 0);
  e.center.assign(nv, d3(0));
  std::vector<double3> lo(nv, d3(INFINITY)), hi(nv, d3(-INFINITY));
  std::vector<double> scale(nv);
  for (size_t i = 0; i < nv; i++) scale[i] = std::pow(active_[i]->refToWorld().meanScale(), 3);
  std::vector<float> w(cells.size());
  for (size_t i = 0; i < cells.size(); i++) {
    const GPUEmitCell& c = cells[i];
    const size_t v = c.zv >> 16;
    const float l = (float(c.rgb & 511) * 0.2126f + float((c.rgb >> 9) & 511) * 0.7152f + float((c.rgb >> 18) & 511) * 0.0722f) * std::exp2(float(c.rgb >> 27) - 24);
    const double size3 = std::pow(double(sizes[v]), 3);
    w[i] = l * float(size3 * scale[v]);
    const double3 q = (d3(c.xy & 0xffff, c.xy >> 16, c.zv & 0xffff) + 0.5) * double(sizes[v]);
    e.luminance[v] += double(l) * size3;
    e.center[v] += q * (double(l) * size3);
    lo[v] = lower(lo[v], q), hi[v] = upper(hi[v], q);
  }
  const AliasTable table(w);
  for (size_t i = 0; i < cells.size(); i++) cells[i].prob = table.prob[i], cells[i].alias = table.alias[i];
  emitBuffer_ = cells.empty() ? nullptr : upload(cells, "emission cells");
  e.count = int64_t(cells.size());
  e.size = sizes;
  for (size_t i = 0; i < nv; i++) {
    const bool lit = e.luminance[i] > 0;
    e.center[i] = lit ? e.center[i] / e.luminance[i] : d3(0);
    e.radius.push_back(lit ? length(hi[i] - lo[i]) / 2 : 0);
  }
  emit_ = e;
  emitKey_ = key;
  stats.emissionPercent = worst;
  stats.emissionCells = int64_t(cells.size());
  log(fmt("Emission lighting: %lld cells at %.1f%% resolution in %.2fs", static_cast<long long>(cells.size()), double(worst), now() - t0));
}

// ------------------------------------------------------------------ lights and camera

// The lamps as the shaders read them.
void Renderer::buildLights(const Scene& s) {
  std::vector<GPULight> l;
  for (const auto& o : s.lights) {
    if (!o.visible || o.power <= 0 || l.size() >= VT_MAX_LIGHTS) continue;
    const bool sun = o.kind == LightKind::sun;
    const float half = std::clamp(o.spotAngle, 0.5f, 179.f) * float(kPi) / 360;
    const float3 forward = -rotationMatrix(o.transform.rotation)[2].xyz;
    GPULight g{};
    g.position = vec<float4>(o.transform.position, float(int(o.kind)));
    g.direction = vec<float4>(msl::normalize(forward), sun ? std::cos(std::max(o.sunAngle, 0.f) * float(kPi) / 360) : std::max(o.radius, 0.f));
    g.color = vec<float4>(o.color * (sun ? o.power : o.power / float(4 * kPi)), std::cos(half));
    g.extra = vec<float4>(std::cos(half * (1 - std::clamp(o.spotBlend, 0.f, 1.f))), 0.f, 0.f, 0.f);
    l.push_back(g);
  }
  frame_.numLights = uint32_t(l.size());
  if (l.empty()) l.push_back({});
  lightBuffer_ = upload(l, "lights");
}

// Camera and settings of the frame.
void Renderer::fillFrame(const Scene& s, int width, int height) {
  GPUFrame f{};
  f.numLights = frame_.numLights;
  f.numVolumes = uint32_t(active_.size());
  const CameraObject& c = s.camera;
  const RenderSettings& r = s.render;
  const float k = c.sensorWidth / (2 * std::max(c.focalLength, 0.1f)), a = float(width) / float(height);
  const float ex = a >= 1 ? k : k * a, ey = a >= 1 ? k / a : k;
  Transform t = c.transform;
  t.scale = v3(1);
  f.camToWorld = matrixOf(t);
  f.camera = vec<float4>(ex, ey, c.depthOfField ? c.focalLength / (2000 * std::max(c.fStop, 0.05f)) : 0.f, std::max(c.focusDistance, 1e-3f));
  f.film = vec<float4>(float(width), float(height), std::max(0.01f, r.filterWidth), 2 * ex / float(width));
  const float rot = s.environment.rotation * float(kPi) / 180, strength = std::max(0.f, s.environment.strength);
  f.envRotation = vec<float4>(std::cos(rot), std::sin(rot), strength, env_->meanLuminance * strength);
  f.envW = uint32_t(env_->cellW);
  f.envH = uint32_t(env_->cellH);
  f.envVisible = s.environment.visibleToCamera && !s.output.transparent;
  if (emitBuffer_ && emit_.count > 0) {
    f.emitCells = emitBuffer_->address;
    f.emitCount = sampleEmission ? uint32_t(emit_.count) : 0;
    double total = 0, rad = 0;
    double3 ctr = d3(0);
    for (size_t i = 0; i < active_.size(); i++) {
      const Affine w = active_[i]->refToWorld();
      const double q = emit_.luminance[i] * std::pow(w.meanScale(), 3);
      total += q;
      ctr += w.point(emit_.center[i]) * q;
    }
    ctr /= std::max(total, 1e-30);
    for (size_t i = 0; i < active_.size(); i++) {
      const Affine w = active_[i]->refToWorld();
      const float m = float(w.meanScale()) * emit_.size[i];
      if (emit_.luminance[i] > 0) rad = std::max(rad, length(w.point(emit_.center[i]) - ctr) + emit_.radius[i] * w.meanScale());
      f.emitSize[i] = emit_.size[i];
      f.emitVolume[i] = m * m * m;
      f.emitNear[i] = sampleEmission ? m * 1.5f : 1e30f;
    }
    f.emitTotal = float(total);
    f.emitCenter = vec<float4>(f3(ctr), float(std::max(rad, 1e-6)));
  }
  f.seed = uint32_t(r.seed) * 7919u + (r.animateSeed ? uint32_t(s.timeline.current) * 104729u : 0u);
  f.maxBounces = uint32_t(std::max(0, r.maxBounces));
  f.rrStart = uint32_t(std::max(1, r.rouletteStart));
  f.simStart = r.simplifyAfter > 0 ? uint32_t(r.simplifyAfter) : ~0u;
  f.simAmount = 1 - std::clamp(r.simplifyAmount, 0.f, 1.f);
  f.clampDirect = std::max(0.f, r.clampDirect);
  f.clampIndirect = std::max(0.f, r.clampIndirect);
  f.stepRate = std::max(0.05f, r.stepRate);
  f.shadowStepRate = std::max(0.05f, r.shadowStepRate);
  f.maxSteps = uint32_t(std::max(1, r.maxSteps));
  f.frame = float(s.timeline.current);
  f.time = f.frame / std::max(1.0f, s.timeline.fps);
  frame_ = f;
}

// ------------------------------------------------------------------ film

// The sums of all samples so far, for each pixel.
Film::Film(int w, int h, Device& d) : width(w), height(h), cost(d.firstCost) {
  const size_t n = size_t(w) * size_t(h);
  const std::string what = "a " + std::to_string(w) + " x " + std::to_string(h) + " image";
  for (BufferRef* b : {&color, &half, &albedo, &normal}) *b = d.buffer(n * 16, what);
  flags = d.buffer(n, what);
  list = d.buffer(n * 4, what);
  // Pixels in Z-order blocks, so neighbouring threads trace similar rays.
  order.reserve(n);
  constexpr int kTile = 32;
  for (int by = 0; by < h; by += kTile)
    for (int bx = 0; bx < w; bx += kTile)
      for (int i = 0; i < kTile * kTile; i++) {
        int x = 0, y = 0;
        for (int k = 0; k < 5; k++) x |= ((i >> (2 * k)) & 1) << k, y |= ((i >> (2 * k + 1)) & 1) << k;
        if (bx + x < w && by + y < h) order.push_back(uint32_t((by + y) * w + bx + x));
      }
  clear();
}
void Film::clear() {
  for (const BufferRef& b : {color, half, albedo, normal}) std::memset(b->data, 0, b->size);
  std::memcpy(list->data, order.data(), order.size() * 4);
  active = count();
  samples = 0;
}
void Film::compact() {
  uint32_t* l = list->as<uint32_t>();
  const uint8_t* f = flags->as<uint8_t>();
  int n = 0;
  for (int i = 0; i < active; i++)
    if (f[l[i]]) l[n++] = l[i];
  active = n;
}
Resolved::Resolved(int w, int h, Device& d) : width(w), height(h) {
  for (BufferRef* b : {&color, &albedo, &normal, &output}) *b = d.buffer(size_t(w) * size_t(h) * 16, "the image");
}

// Adds samples, in portions that take about as long as asked for.
bool Renderer::trace(Film& f, int samples, double jobSeconds, const std::function<bool()>& stop, const std::function<void(double)>& progress) {
  std::mutex m;
  std::condition_variable cv;
  int running = 0;
  int64_t completed = 0, first = 0;
  const int64_t total = f.active;
  while (first < total) {
    double cost;
    {
      std::unique_lock<std::mutex> l(m);
      cv.wait(l, [&] { return running < 2; });
      cost = f.cost;
    }
    if (stop && stop()) break;
    const int64_t n = std::min(total - first, std::max<int64_t>(2048, int64_t(jobSeconds / (cost * samples)) / 64 * 64));
    GPUDispatch d{};
    d.base = uint32_t(first);
    d.samples = uint32_t(samples);
    Args a;
    a.value(0, frame_).set(1, volumeBuffer_).set(2, lightBuffer_).set(3, env_->cells).set(4, f.list).value(5, d);
    a.set(6, f.color).set(7, f.half).set(8, f.albedo).set(9, f.normal).image(0, env_->texture);
    {
      const std::lock_guard<std::mutex> l(m);
      running++;
    }
    dev_->submit("trace", a, int(n), 1, 1, [&, n](double t) {
      const std::lock_guard<std::mutex> l(m);
      if (t > 0) f.cost = f.cost * 0.4 + 0.6 * t / double(n * samples);
      completed += n;
      running--;
      cv.notify_all();
    });
    first += n;
    if (progress) {
      double q;
      {
        const std::lock_guard<std::mutex> l(m);
        q = double(completed) / double(std::max<int64_t>(total, 1));
      }
      progress(q);
    }
  }
  {
    std::unique_lock<std::mutex> l(m);
    cv.wait(l, [&] { return running == 0; });
  }
  dev_->wait();
  if (first < total) return false;
  f.samples += samples;
  return true;
}

// ------------------------------------------------------------------ after tracing

void Renderer::updateConvergence(Film& f, float threshold, float exposure) {
  const ConvergeArgs a{uint32_t(f.width), uint32_t(f.height), threshold, exposure, 0};
  dev_->run("convergence", Args().set(0, f.color).set(1, f.half).set(2, f.normal).set(3, f.flags).value(4, a).set(5, f.flags), f.width, f.height);
  f.compact();
}

// Predicts the average samples adaptive rendering will need: noise falls with
// the square root of the sample count.
double Renderer::predictSamples(Film& f, float threshold, float exposure, int low, int high) {
  const BufferRef err = dev_->buffer(size_t(f.count()) * 4, "the error map");
  const ConvergeArgs a{uint32_t(f.width), uint32_t(f.height), threshold, exposure, 1};
  dev_->run("convergence", Args().set(0, f.color).set(1, f.half).set(2, f.normal).set(3, f.flags).value(4, a).set(5, err), f.width, f.height);
  double sum = 0;
  for (int i = 0; i < f.count(); i++) {
    const double k = double(err->as<float>()[i] / std::max(threshold, 1e-6f));
    sum += std::clamp(f.samples * k * k, double(low), double(high));
  }
  return sum / f.count();
}

void Renderer::resolve(Film& f, Resolved& r) {
  dev_->run("resolve", Args().set(0, f.color).set(1, f.albedo).set(2, f.normal).set(3, r.color).set(4, r.albedo).set(5, r.normal), f.count());
  r.denoised = false;
}

// Cleans the picture and, if wanted, its guides first.
bool Renderer::denoise(Resolved& r, Denoise mode, Prefilter pre, Quality q, bool alpha) {
  if (mode == Denoise::off) return false;
  if (!denoiser_ && !denoiserTried_) {
    denoiserTried_ = true;
    denoiser_ = Denoiser::open(*dev_, denoiserProblem);
  }
  if (!denoiser_) return false;
  Denoiser::Job j{r.width, r.height, r.color, mode == Denoise::color ? nullptr : r.albedo, mode == Denoise::full ? r.normal : nullptr, r.output, int(pre), int(q), true};
  denoiser_->run(j);
  // The denoiser only writes color. Alpha comes from the render, or for
  // transparent images gets a pass of its own using the same clean guides.
  const size_t n = size_t(r.width) * size_t(r.height);
  const float4* c = r.color->as<float4>();
  float4* o = r.output->as<float4>();
  if (alpha) {
    const BufferRef m = dev_->buffer(n * 16, "transparency");
    float4* a = m->as<float4>();
    for (size_t i = 0; i < n; i++) a[i] = c[i].wwww;
    j.color = j.output = m;
    j.hdr = false;
    if (j.prefilter > 0) j.prefilter = -1;
    denoiser_->run(j);
    for (size_t i = 0; i < n; i++) o[i].w = std::clamp(a[i].x, 0.f, 1.f);
  } else {
    for (size_t i = 0; i < n; i++) o[i].w = c[i].w;
  }
  r.denoised = true;
  return true;
}

// Blurs the bright parts in ever smaller copies and adds them up.
TextureRef Renderer::bloom(const BufferRef& src, int w, int h, const BloomSettings& b) {
  const int levels = std::clamp(int(std::log2(double(std::min(w, h)))) - 2, 1, 9);
  const int w0 = std::max(1, w / 2), h0 = std::max(1, h / 2);
  if (bloomDown_.empty() || bloomDown_[0]->width != w0 || bloomDown_[0]->height != h0) {
    bloomDown_.clear(), bloomUp_.clear();
    for (int i = 0; i < levels; i++)
      for (auto* list : {&bloomDown_, &bloomUp_}) list->push_back(dev_->texture(std::max(1, w >> (i + 1)), std::max(1, h >> (i + 1)), Device::Use::work));
  }
  GPUBloom a{};
  a.threshold = std::max(0.f, b.threshold), a.knee = std::max(1e-3f, b.knee), a.scatter = std::clamp(b.size, 0.f, 0.98f), a.clampMax = 1e4f;
  a.tint = vec<float4>(b.tint, 1.f);
  auto go = [&](const char* k, const Args& args, const TextureRef& t) { dev_->submit(k, args, t->width, t->height); };
  go("bloomPrefilter", Args().set(0, src).value(1, a).value(2, vec<msl::uint2>(w, h)).image(0, bloomDown_[0]), bloomDown_[0]);
  for (size_t i = 1; i < size_t(levels); i++) go("bloomDown", Args().image(0, bloomDown_[i - 1]).image(1, bloomDown_[i]), bloomDown_[i]);
  for (int i = levels - 2; i >= 0; i--) {
    const size_t k = size_t(i);
    go("bloomUp", Args().value(0, a).image(0, i == levels - 2 ? bloomDown_[k + 1] : bloomUp_[k + 1]).image(1, bloomDown_[k]).image(2, bloomUp_[k]), bloomUp_[k]);
  }
  return levels > 1 ? bloomUp_[0] : bloomDown_[0];
}

// From light to a picture: bloom, exposure, color look.
Picture Renderer::present(Resolved& r, Film& f, const OutputSettings& o, const BloomSettings& b, int w, int h, const PresentOptions& q) {
  const BufferRef src = q.pass == Pass::albedo ? r.albedo : q.pass == Pass::normal ? r.normal : r.final();
  const bool glow = b.enabled && b.intensity > 0 && q.pass == Pass::beauty;
  const TextureRef light = glow ? bloom(src, r.width, r.height, b) : dummy_;
  if (!presentTo_ || presentTo_->width != w || presentTo_->height != h) presentTo_ = dev_->texture(w, h, Device::Use::output);
  GPUPost p{};
  p.width = uint32_t(r.width), p.height = uint32_t(r.height);
  p.outW = uint32_t(w), p.outH = uint32_t(h);
  p.exposure = q.linear ? 1 : exposureFactor(o);
  p.contrast = o.contrast, p.saturation = o.saturation, p.gamma = std::max(0.05f, o.gamma);
  p.transform = q.linear ? uint32_t(ViewTransform::raw) : uint32_t(o.view);
  p.transparent = o.transparent;
  p.glowAlpha = o.transparentGlow;
  p.premultiply = o.alphaMode == AlphaMode::premultiplied;
  p.checker = o.checkerboard ? q.checker : 0;
  p.bloom = glow ? b.intensity : 0;
  p.dither = q.dither;
  p.source = 1;
  p.pass = uint32_t(q.pass);
  p.maxSamples = float(q.maxSamples);
  dev_->run("present", Args().set(0, src).value(1, p).set(2, f.normal).image(0, light).image(1, presentTo_), w, h);
  Picture out(w, h);
  dev_->read(presentTo_, out.px.data());
  return out;
}

// ------------------------------------------------------------------ measuring

std::vector<double3> Renderer::outline(const std::string& id) const {
  std::vector<double3> r;
  if (const auto i = volumes_.find(id); i != volumes_.end())
    for (const auto& [slot, g] : i->second->grids) r.insert(r.end(), g->outline.begin(), g->outline.end());
  return r;
}
bool Renderer::localBounds(const std::string& id, double3& lo, double3& hi) const {
  const auto i = volumes_.find(id);
  if (i == volumes_.end() || i->second->gridKey.empty()) return false;
  const Volume& s = *i->second;
  s.refToLocal().box(d3(0), d3(s.boxDim[0], s.boxDim[1], s.boxDim[2]), lo, hi);
  return true;
}

// For the self test: no density may be above its limit.
Renderer::BoundsCheck Renderer::verifyBounds(int points) {
  BoundsCheck r;
  for (size_t i = 0; i < active_.size(); i++) {
    const BufferRef b = upload(std::vector<uint32_t>(8, 0), "a test");
    BuildArgs a;
    a.volume = uint32_t(i);
    a.frame = frame_.frame, a.time = frame_.time;
    pieces("testBounds", points, 1 << 20, nullptr, [&](uint32_t first) {
      a.seed = 42 + first;
      return Args().set(0, volumeBuffer_).value(1, a).set(2, b);
    });
    const uint32_t* v = b->as<uint32_t>();
    r.above += v[0], r.below += v[1], r.filled += v[2], r.candidates += v[4];
    r.tightest = std::max(r.tightest, v[3] / 1000.0);
  }
  return r;
}

}  // namespace qv
