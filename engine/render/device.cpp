// Runs the renderer's kernels on all cores of the processor, and chooses between that and a GPU.
#include "device.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>

#include "../bake/threadpool.h"
#include "../platform/platform.h"
#include "cpu_kernels.h"

#ifndef _WIN32
#include <glob.h>
#endif

namespace qv {

std::string bytesText(double n) {
  const char* unit[] = {"bytes", "KB", "MB", "GB", "TB"};
  int i = 0;
  while (n >= 1000 && i < 4) n /= 1000, i++;
  char b[48];
  std::snprintf(b, sizeof b, i && n < 100 ? "%.1f %s" : "%.0f %s", n, unit[i]);
  return b;
}

// ------------------------------------------------------------------ processor

namespace {
struct CpuBuffer : Buffer {
  bool owned = false;
  ~CpuBuffer() override {
    if (owned) freePages(data, size);
  }
};
struct CpuTexture : Texture {
  std::vector<float4> px;
};

// The processor as a device: every kernel runs over rows of pixels on all cores.
class CpuDevice : public Device {
 public:
  explicit CpuDevice(int threads) : pool_(threads > 0 ? threads : cpuCount()) {
    name = "Processor, " + std::to_string(pool_.size()) + " threads";
    volumeBudget = totalMemory() * 6 / 10;
    largestBuffer = ~uint64_t(0);
    firstCost = 8e-6 / pool_.size();
  }
  BufferRef buffer(size_t n, const std::string& what) override {
    auto b = std::make_shared<CpuBuffer>();
    b->size = std::max<size_t>(n, 16);
    b->data = allocPages(b->size);
    if (!b->data) throw Error("Not enough memory for " + what + " (" + bytesText(double(n)) + ").");
    b->owned = true;
    b->address = uint64_t(uintptr_t(b->data));
    return b;
  }
  BufferRef wrap(void* p, size_t n) override {
    auto b = std::make_shared<CpuBuffer>();
    b->data = p;
    b->size = n;
    b->address = uint64_t(uintptr_t(p));
    return b;
  }
  TextureRef texture(int w, int h, Use, const float4* pixels) override {
    auto t = std::make_shared<CpuTexture>();
    t->width = w, t->height = h;
    t->px.resize(size_t(w) * size_t(h));
    if (pixels) std::copy(pixels, pixels + t->px.size(), t->px.begin());
    return t;
  }
  void read(const TextureRef& t, float4* out) override {
    const auto& p = static_cast<const CpuTexture&>(*t).px;
    std::copy(p.begin(), p.end(), out);
  }
  bool setMaterial(const Material& m) override {
    material_ = m;
    return false;
  }
  void setReachable(const std::vector<BufferRef>&) override {}
  void submit(const std::string& kernel, const Args& a, int w, int h, int d, std::function<void(double)> done) override {
    const CpuKernel fn = findCpuKernel(kernel, material_.emission, material_.biased, material_.volumes > 1);
    if (!fn) throw Error("Internal error: missing function " + kernel + ".");
    CpuArgs c;
    // Values may hold vectors, so they are copied to aligned memory.
    std::vector<std::vector<float4>> held;
    for (const auto& e : a.entries) {
      if (e.buffer) {
        c.data[e.index] = e.buffer->data;
        continue;
      }
      held.emplace_back(e.bytes.size() / 16 + 1);
      std::memcpy(held.back().data(), e.bytes.data(), e.bytes.size());
      c.data[e.index] = held.back().data();
    }
    for (const auto& [i, t] : a.textures) {
      auto& p = const_cast<CpuTexture&>(static_cast<const CpuTexture&>(*t));
      c.image[i] = {p.px.data(), uint32_t(p.width), uint32_t(p.height)};
    }
    const auto t0 = std::chrono::steady_clock::now();
    if (h == 1 && d == 1) {
      mb::parallelFor(pool_, size_t(w), kernel == "trace" ? 64 : 2048, [&](size_t b, size_t e, int) { fn(c, uint32_t(b), uint32_t(e), 0, 0); });
    } else {
      mb::parallelFor(pool_, size_t(h) * size_t(d), 1, [&](size_t b, size_t e, int) {
        for (size_t i = b; i < e; i++) fn(c, 0, uint32_t(w), uint32_t(i % size_t(h)), uint32_t(i / size_t(h)));
      });
    }
    if (done) done(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
  }
  void wait() override {}

 private:
  mb::ThreadPool pool_;
  Material material_;
};
}  // namespace

std::unique_ptr<Device> openCpuDevice(int threads) { return std::make_unique<CpuDevice>(threads); }

std::unique_ptr<Device> openDevice(const std::string& which, int threads) {
  if (which != "cpu") {
    std::string why = "This build has no GPU renderer.";
#ifdef __APPLE__
    if (auto d = openMetalDevice(why)) return d;
#endif
    if (which == "gpu") throw Error(why);
  }
  return openCpuDevice(threads);
}

std::vector<DeviceInfo> listDevices() {
  std::vector<DeviceInfo> r;
#ifdef __APPLE__
  std::string why;
  if (auto d = openMetalDevice(why)) r.push_back({"gpu", d->name, true});
#endif
  r.push_back({"cpu", "Processor, " + std::to_string(cpuCount()) + " threads", false});
  return r;
}

// ------------------------------------------------------------------ denoiser

namespace {
using Handle = void*;
constexpr int kFloat3 = 3, kCpuDevice = 1;
struct Api {
  Handle (*newMetalDevice)(const void* const* queues, int n);
  Handle (*newDevice)(int type);
  void (*commitDevice)(Handle);
  int (*getError)(Handle, const char**);
  void (*releaseDevice)(Handle);
  Handle (*newFilter)(Handle, const char*);
  void (*releaseFilter)(Handle);
  Handle (*newMetalBuffer)(Handle, void*);
  Handle (*newSharedBuffer)(Handle, void*, size_t);
  void (*releaseBuffer)(Handle);
  void (*setImage)(Handle, const char*, Handle, int, size_t, size_t, size_t, size_t, size_t);
  void (*setBool)(Handle, const char*, bool);
  void (*setInt)(Handle, const char*, int);
  void (*commitFilter)(Handle);
  void (*execute)(Handle);
};
}  // namespace

struct Denoiser::Impl {
  Api a{};
  Handle dev = nullptr;
  Device* owner = nullptr;
  bool metal = false;
};
Denoiser::~Denoiser() {
  if (d_ && d_->dev) d_->a.releaseDevice(d_->dev);
}

// Looks for Open Image Denoise: the user's choice, beside the app, in Blender, in the system.
std::string Denoiser::find() {
#ifdef _WIN32
  const std::vector<std::string> names{"OpenImageDenoise.dll"};
#elif defined(__APPLE__)
  const std::vector<std::string> names{"libOpenImageDenoise.dylib", "libOpenImageDenoise.2.dylib"};
#else
  const std::vector<std::string> names{"libOpenImageDenoise.so.2", "libOpenImageDenoise.so"};
#endif
  std::vector<std::string> dirs;
  if (const std::string e = env("QUASIVOL_OIDN"); !e.empty()) {
    if (e == "none") return {};
    if (exists(e) && !isDir(e)) return e;
    dirs.push_back(e);
    dirs.push_back(joinPath(e, "lib"));
    dirs.push_back(joinPath(e, "bin"));
  }
  dirs.push_back(resource("denoiser"));
  dirs.push_back(joinPath(dataDir(), "denoiser"));
  dirs.push_back(joinPath(dataDir(), "denoiser/lib"));
#ifdef _WIN32
  dirs.push_back(joinPath(dataDir(), "denoiser/bin"));
  for (const char* v : {"ProgramFiles", "ProgramW6432"})
    for (int major = 5; major >= 4; major--)
      for (int minor = 9; minor >= 0; minor--)
        dirs.push_back(env(v) + "/Blender Foundation/Blender " + std::to_string(major) + "." + std::to_string(minor) + "/blender.shared");
#else
  for (const char* pattern : {"/opt/homebrew/lib", "/usr/local/lib", "/usr/lib64", "/usr/lib", "/usr/lib/*-linux-gnu", "/Applications/Blender*.app/Contents/Resources/lib",
                              "/opt/blender*/lib", "/usr/share/blender*/lib", "/snap/blender/current/lib"}) {
    glob_t g{};
    if (glob(pattern, 0, nullptr, &g) == 0)
      for (size_t i = g.gl_pathc; i-- > 0;) dirs.push_back(g.gl_pathv[i]);
    globfree(&g);
  }
#endif
  for (const std::string& d : dirs)
    for (const std::string& n : names)
      if (exists(joinPath(d, n))) return joinPath(d, n);
  return {};
}

// Loads the library when the app runs, so the app also works without it.
std::unique_ptr<Denoiser> Denoiser::open(Device& owner, std::string& why) {
  const std::string path = find();
  if (path.empty()) {
    why = "Open Image Denoise isn't installed, so the image is not denoised. See \"Denoising\" in the README.";
    return nullptr;
  }
  void* lib = loadLibrary(path);
  if (!lib) {
    why = "The denoiser at " + path + " can't be loaded.";
    return nullptr;
  }
  std::unique_ptr<Denoiser> d(new Denoiser);
  d->d_ = std::make_unique<Impl>();
  Api& a = d->d_->a;
  d->d_->owner = &owner;
  bool ok = true;
  auto get = [&](auto& f, const char* n, bool needed = true) {
    f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(librarySymbol(lib, n));
    ok &= f || !needed;
  };
  get(a.newMetalDevice, "oidnNewMetalDevice", false);
  get(a.newDevice, "oidnNewDevice");
  get(a.commitDevice, "oidnCommitDevice");
  get(a.getError, "oidnGetDeviceError");
  get(a.releaseDevice, "oidnReleaseDevice");
  get(a.newFilter, "oidnNewFilter");
  get(a.releaseFilter, "oidnReleaseFilter");
  get(a.newMetalBuffer, "oidnNewSharedBufferFromMetal", false);
  get(a.newSharedBuffer, "oidnNewSharedBuffer");
  get(a.releaseBuffer, "oidnReleaseBuffer");
  get(a.setImage, "oidnSetFilterImage");
  get(a.setBool, "oidnSetFilterBool");
  get(a.setInt, "oidnSetFilterInt");
  get(a.commitFilter, "oidnCommitFilter");
  get(a.execute, "oidnExecuteFilter");
  if (!ok) {
    why = "The denoiser at " + path + " is not version 2 of Open Image Denoise.";
    return nullptr;
  }
  // The GPU version works on the renderer's own buffers. The processor version is the fallback.
  const char* msg = nullptr;
  if (owner.queue() && a.newMetalDevice && a.newMetalBuffer) {
    const void* q[1] = {owner.queue()};
    if (Handle h = a.newMetalDevice(q, 1)) {
      a.commitDevice(h);
      if (a.getError(h, &msg) == 0) {
        d->d_->dev = h;
        d->d_->metal = true;
        return d;
      }
      a.releaseDevice(h);
    }
  }
  d->d_->dev = a.newDevice(kCpuDevice);
  if (d->d_->dev) a.commitDevice(d->d_->dev);
  if (!d->d_->dev || a.getError(d->d_->dev, &msg) != 0) {
    why = std::string("The denoiser could not start: ") + (msg ? msg : "unknown error");
    return nullptr;
  }
  return d;
}

// Cleans one picture, with color and direction as guides.
void Denoiser::run(const Job& j) {
  const Api& a = d_->a;
  const size_t w = size_t(j.width), h = size_t(j.height);
  const int quality = 4 + j.quality;
  std::string failure;
  auto check = [&] {
    const char* msg = nullptr;
    if (a.getError(d_->dev, &msg) != 0 && failure.empty()) failure = std::string("Denoising failed: ") + (msg ? msg : "unknown error");
  };
  std::vector<Handle> made;
  auto open = [&](const BufferRef& b) -> Handle {
    if (!b) return nullptr;
    made.push_back(d_->metal ? a.newMetalBuffer(d_->dev, d_->owner->nativeBuffer(*b)) : a.newSharedBuffer(d_->dev, b->data, w * h * 16));
    return made.back();
  };
  const Handle color = open(j.color), out = j.output == j.color ? color : open(j.output), alb = open(j.albedo), nrm = open(j.normal);
  check();
  auto image = [&](Handle f, const char* n, Handle b) { a.setImage(f, n, b, kFloat3, w, h, 0, 16, 16 * w); };
  // Cleaning the guide images first lets the main pass trust them fully.
  auto prefilter = [&](const char* n, Handle b) {
    if (!b || !failure.empty()) return;
    Handle f = a.newFilter(d_->dev, "RT");
    image(f, n, b);
    image(f, "output", b);
    a.setInt(f, "quality", j.prefilter == 1 ? 4 : quality);
    a.commitFilter(f);
    a.execute(f);
    a.releaseFilter(f);
    check();
  };
  if (j.prefilter > 0) prefilter("albedo", alb), prefilter("normal", nrm);
  if (failure.empty()) {
    Handle f = a.newFilter(d_->dev, "RT");
    image(f, "color", color);
    if (alb) image(f, "albedo", alb);
    if (alb && nrm) image(f, "normal", nrm);
    image(f, "output", out);
    a.setBool(f, "hdr", j.hdr);
    a.setBool(f, "cleanAux", j.prefilter != 0 && alb);
    a.setInt(f, "quality", quality);
    a.commitFilter(f);
    a.execute(f);
    a.releaseFilter(f);
    check();
  }
  for (Handle b : made) a.releaseBuffer(b);
  if (!failure.empty()) throw Error(failure);
}

}  // namespace qv
