// Where the renderer's kernels run: a GPU, or every core of the processor.
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "gpu.h"

namespace qv {

struct Error : std::runtime_error {
  using std::runtime_error::runtime_error;
};
struct Cancelled : std::runtime_error {
  Cancelled() : std::runtime_error("Stopped.") {}
};
// Shared with the volume loader, which polls the plain integer.
struct CancelFlag {
  volatile int32_t value = 0;
  void cancel() { value = 1; }
  bool on() const { return value != 0; }
};
inline void checkCancel(const CancelFlag* c) {
  if (c && c->on()) throw Cancelled();
}
std::string bytesText(double n);  // "1.2 GB"

// Memory both the program and the kernels can see.
class Buffer {
 public:
  virtual ~Buffer() = default;
  void* data = nullptr;
  size_t size = 0;
  uint64_t address = 0;  // as kernels see it
  template <class T>
  T* as() const { return static_cast<T*>(data); }
};
using BufferRef = std::shared_ptr<Buffer>;

class Texture {
 public:
  virtual ~Texture() = default;
  int width = 0, height = 0;
};
using TextureRef = std::shared_ptr<Texture>;

struct Args {
  struct Entry {
    int index;
    const Buffer* buffer;           // or
    std::vector<unsigned char> bytes;
  };
  std::vector<Entry> entries;
  std::vector<std::pair<int, const Texture*>> textures;
  Args& set(int i, const BufferRef& b) { entries.push_back({i, b.get(), {}}); return *this; }
  template <class T>
  Args& value(int i, const T& v) {
    const auto* p = reinterpret_cast<const unsigned char*>(&v);
    entries.push_back({i, nullptr, {p, p + sizeof(T)}});
    return *this;
  }
  Args& image(int i, const TextureRef& t) { textures.push_back({i, t.get()}); return *this; }
};

struct Material {
  std::string metal;  // the graph functions, as Metal source
  int volumes = 0;
  bool emission = false, biased = false;
};

class Device {
 public:
  virtual ~Device() = default;
  std::string name;
  bool gpu = false;
  uint64_t volumeBudget = 0;   // bytes of voxels before Automatic precision goes compact
  uint64_t largestBuffer = 0;
  double firstCost = 40e-9;    // guess for the seconds one pixel sample takes

  virtual BufferRef buffer(size_t bytes, const std::string& what) = 0;
  // Uses memory from allocPages without copying; the caller keeps it alive.
  virtual BufferRef wrap(void* p, size_t bytes) = 0;
  enum class Use { image, work, output };  // read by kernels; between kernels; read back
  virtual TextureRef texture(int w, int h, Use use, const float4* pixels = nullptr) = 0;
  virtual void read(const TextureRef& t, float4* out) = 0;

  // Selects the kernels for a scene; compiles them if needed. Returns true if it had to.
  virtual bool setMaterial(const Material& m) = 0;
  // Buffers that kernels reach only through addresses.
  virtual void setReachable(const std::vector<BufferRef>& all) = 0;

  // Runs a kernel. Work submitted later starts after it. done(seconds) may be called on another thread.
  virtual void submit(const std::string& kernel, const Args& a, int w, int h = 1, int d = 1, std::function<void(double)> done = {}) = 0;
  virtual void wait() = 0;  // until everything is finished; throws if anything failed
  virtual uint64_t memoryUsed() { return 0; }
  virtual void* queue() { return nullptr; }          // for the denoiser
  virtual void* nativeBuffer(const Buffer&) { return nullptr; }

  void run(const std::string& kernel, const Args& a, int w, int h = 1, int d = 1) { submit(kernel, a, w, h, d); wait(); }
};

struct DeviceInfo {
  std::string id, name;
  bool gpu = false;
};
std::vector<DeviceInfo> listDevices();
// which: "auto", "gpu" or "cpu". threads 0 = all.
std::unique_ptr<Device> openDevice(const std::string& which, int threads = 0);
std::unique_ptr<Device> openCpuDevice(int threads);
#ifdef __APPLE__
std::unique_ptr<Device> openMetalDevice(std::string& why);  // null when there is no suitable GPU
#endif

// ---- noise removal with Open Image Denoise, if the computer has it
class Denoiser {
 public:
  // Looks in the app, in $QUASIVOL_OIDN, among system libraries and in an installed Blender.
  static std::unique_ptr<Denoiser> open(Device& d, std::string& why);
  static std::string find();  // path of the library, or empty
  ~Denoiser();
  struct Job {
    int width, height;
    BufferRef color, albedo, normal, output;
    int prefilter = 2;  // -1 the guides are clean already, 0 none, 1 fast, 2 accurate
    int quality = 2;    // 0 fast, 1 balanced, 2 high
    bool hdr = true;
  };
  void run(const Job& j);

 private:
  struct Impl;
  std::unique_ptr<Impl> d_;
};

}  // namespace qv
