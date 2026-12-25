// Loads volumes, builds what the path tracer needs, traces, denoises and
// grades. Used by the live view and by final renders.
#pragma once

#include <map>
#include <memory>
#include <optional>

#include "../volume/source.h"
#include "device.h"
#include "environment.h"
#include "images.h"
#include "nodes.h"
#include "vmath.h"

namespace qv {

struct RenderStats {
  uint64_t volumeBytes = 0, accelBytes = 0, fileBytes = 0;
  int64_t voxels = 0, emissionCells = 0;
  std::string resolution;
  bool lossless = true;
  float emissionPercent = 0;  // 0: no emission
};

// The image being accumulated.
struct Film {
  int width, height;
  BufferRef color, half, albedo, normal, flags, list;
  std::vector<uint32_t> order;
  int active = 0;   // pixels still being sampled
  int samples = 0;
  double cost;      // seconds per pixel sample, measured as we go
  Film(int w, int h, Device& d);
  int count() const { return width * height; }
  void clear();
  void compact();   // keeps only pixels still flagged as noisy
};
struct Resolved {
  int width, height;
  BufferRef color, albedo, normal, output;
  bool denoised = false;
  const BufferRef& final() const { return denoised ? output : color; }
  Resolved(int w, int h, Device& d);
};

enum class Pass { beauty, albedo, normal, alpha, samples };

class Renderer {
 public:
  using Status = std::function<void(const std::string&, double)>;  // fraction < 0: unknown

  explicit Renderer(std::unique_ptr<Device> d);
  ~Renderer();
  Device& device() { return *dev_; }
  std::function<void(const std::string&)> log = [](const std::string&) {};
  RenderStats stats;
  bool keepUnusedGrids = false;  // the live view keeps grids for quick changes
  bool sampleEmission = true;    // tests turn this off to compare with brute force

  FrameSource& source(const std::string& path);
  void releaseVolumes();

  // Brings everything in line with the scene. Only what changed is rebuilt.
  void prepare(const Scene& s, int width, int height, const CancelFlag* cancel = nullptr, const Status& status = [](const std::string&, double) {});
  // Adds samples to every active pixel in short jobs. False if stop() ended it early.
  bool trace(Film& f, int samples, double jobSeconds, const std::function<bool()>& stop = {}, const std::function<void(double)>& progress = {});
  void updateConvergence(Film& f, float threshold, float exposure);
  double predictSamples(Film& f, float threshold, float exposure, int low, int high);
  void resolve(Film& f, Resolved& r);
  // False when there is no denoiser; `why` explains once.
  bool denoise(Resolved& r, Denoise mode, Prefilter pre, Quality q, bool alpha = false);
  std::string denoiserProblem;
  struct PresentOptions {
    Pass pass = Pass::beauty;
    bool dither = false, linear = false;
    int maxSamples = 1;
    float checker = 0;
  };
  Picture present(Resolved& r, Film& f, const OutputSettings& o, const BloomSettings& b, int w, int h, const PresentOptions& p);

  const std::vector<VTGridInfo>* grids(const std::string& volume) const;
  bool localBounds(const std::string& volume, double3& lo, double3& hi) const;
  std::vector<double3> outline(const std::string& volume) const;  // points around what is really there, in the volume's own space
  struct BoundsCheck {
    uint64_t above = 0, below = 0, filled = 0, candidates = 0;
    double tightest = 0;
  };
  BoundsCheck verifyBounds(int points);  // no sample may exceed its bound
  // Color (w: density) and own light of a prepared volume at places in its own space, averaged over
  // `wide` voxels. Only on the processor.
  void shade(const std::string& volume, const std::vector<float3>& at, float wide, int frame, float fps, std::vector<float4>& color, std::vector<float4>& light, const CancelFlag* cancel);

 private:
  struct Grid;
  struct Volume;
  std::shared_ptr<Volume> loadVolume(const VolumeObject& v, int frame, const CancelFlag* c, const Status& status);
  void setMaterial(const RenderSettings& r, const Status& status);
  gpu::GPUVolume describe(const Volume& v) const;
  void uploadVolumes();
  void buildBounds(Volume& v, int index, const Scene& s, const CancelFlag* c, const Status& status);
  void buildEmission(const Scene& s, const CancelFlag* c, const Status& status);
  void buildLights(const Scene& s);
  void fillFrame(const Scene& s, int w, int h);
  void updateReachable();
  void pieces(const std::string& kernel, int64_t count, int64_t piece, const CancelFlag* c, const std::function<Args(uint32_t)>& args);
  template <class T>
  BufferRef upload(const std::vector<T>& v, const std::string& what, const BufferRef& reuse = {});
  TextureRef bloom(const BufferRef& src, int w, int h, const BloomSettings& b);

  std::unique_ptr<Device> dev_;
  std::map<std::string, std::unique_ptr<FrameSource>> sources_;
  std::map<std::string, std::shared_ptr<Volume>> volumes_;
  std::vector<std::shared_ptr<Volume>> active_;
  BufferRef volumeBuffer_, lightBuffer_, emitBuffer_;
  std::unique_ptr<EnvironmentMap> env_;
  std::string envKey_, emitKey_;
  struct EmitInfo {
    int64_t count = 0;
    std::vector<double> luminance, radius;
    std::vector<double3> center;
    std::vector<float> size;
  } emit_;
  gpu::GPUFrame frame_{};
  bool hasEmission_ = false;
  std::unique_ptr<Denoiser> denoiser_;
  bool denoiserTried_ = false;
  std::vector<TextureRef> bloomDown_, bloomUp_;
  TextureRef presentTo_, dummy_;
};

float exposureFactor(const OutputSettings& o);

}  // namespace qv
