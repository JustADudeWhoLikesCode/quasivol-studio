// The renderer on Apple GPUs. Shaders are compiled at run time, so building
// needs only the command line tools, not Xcode.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <map>
#include <mutex>

#include "../platform/platform.h"
#include "device.h"

namespace qv {
namespace {

struct MetalBuffer : Buffer {
  id<MTLBuffer> b;
};
struct MetalTexture : Texture {
  id<MTLTexture> t;
};
std::string text(NSString* s) { return s ? std::string(s.UTF8String) : std::string(); }
std::string text(NSError* e) { return text(e.localizedDescription); }

// An Apple GPU. Work is sent in small pieces, so the computer stays usable.
class MetalDevice : public Device {
 public:
  // Chooses how much work a piece holds, by the kind of GPU.
  MetalDevice(id<MTLDevice> d) : dev_(d), q_([d newCommandQueue]) {
    gpu = true;
    name = text(d.name);
    const double limit = double(d.recommendedMaxWorkingSetSize);
    volumeBudget = uint64_t(std::min(limit * 0.62, double(d.maxBufferLength) * 0.95));
    largestBuffer = d.maxBufferLength;
    if (@available(macOS 15.0, *)) {
      MTLResidencySetDescriptor* r = [MTLResidencySetDescriptor new];
      r.initialCapacity = 64;
      id<MTLResidencySet> s = [d newResidencySetWithDescriptor:r error:nil];
      if (s) [q_ addResidencySet:s];
      set_ = s;
    }
    for (const char* f : {"gpu_types.h", "nodes.metal", "volume.metal", "trace.metal", "post.metal"}) {
      bool ok = false;
      src_[f] = readText(resource(std::string("shaders/") + f), &ok);
      if (!ok) src_[f] = readText(resource(std::string("engine/render/shaders/") + f), &ok);
      if (!ok) throw Error("The app is missing its shader " + std::string(f) + ". Build it again.");
    }
    post_ = compile(head() + src_["gpu_types.h"] + src_["post.metal"], "The image shaders could not be compiled: ");
  }

  BufferRef buffer(size_t n, const std::string& what) override {
    return make([dev_ newBufferWithLength:std::max<size_t>(n, 16) options:MTLResourceStorageModeShared], what, n);
  }
  BufferRef wrap(void* p, size_t n) override {
    return make([dev_ newBufferWithBytesNoCopy:p length:n options:MTLResourceStorageModeShared deallocator:nil], "voxels", n);
  }
  TextureRef texture(int w, int h, Use use, const float4* pixels) override {
    MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:use == Use::work ? MTLPixelFormatRGBA16Float : MTLPixelFormatRGBA32Float
                                                                                 width:NSUInteger(w) height:NSUInteger(h) mipmapped:NO];
    d.usage = use == Use::image ? MTLTextureUsageShaderRead : MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
    d.storageMode = use == Use::work ? MTLStorageModePrivate : dev_.hasUnifiedMemory ? MTLStorageModeShared : MTLStorageModeManaged;
    auto t = std::make_shared<MetalTexture>();
    t->width = w, t->height = h;
    t->t = [dev_ newTextureWithDescriptor:d];
    if (!t->t) throw Error("Not enough memory for a " + std::to_string(w) + " x " + std::to_string(h) + " image.");
    if (pixels) [t->t replaceRegion:MTLRegionMake2D(0, 0, NSUInteger(w), NSUInteger(h)) mipmapLevel:0 withBytes:pixels bytesPerRow:NSUInteger(w) * 16];
    return t;
  }
  void read(const TextureRef& t, float4* out) override {
    id<MTLTexture> m = static_cast<const MetalTexture&>(*t).t;
    if (m.storageMode == MTLStorageModeManaged) {
      id<MTLCommandBuffer> c = [q_ commandBuffer];
      id<MTLBlitCommandEncoder> e = [c blitCommandEncoder];
      [e synchronizeResource:m];
      [e endEncoding];
      [c commit];
      [c waitUntilCompleted];
    }
    [m getBytes:out bytesPerRow:NSUInteger(t->width) * 16 fromRegion:MTLRegionMake2D(0, 0, NSUInteger(t->width), NSUInteger(t->height)) mipmapLevel:0];
  }

  // Builds shaders for exactly this material in the background; until then a general one is used.
  bool setMaterial(const Material& m) override {
    std::string graphs = m.metal;
    auto cases = [&](const char* f) {
      std::string s;
      for (int i = 0; i < m.volumes; i++) s += "    case " + std::to_string(i) + ": return " + f + "_" + std::to_string(i) + "(V, c);\n";
      return s;
    };
    graphs += "inline Med evalGraph(constant GPUVolume& V, uint vi, thread const Ctx& c) {\n  switch (vi) {\n" + cases("graph") + "    default: return medNone(Med());\n  }\n}\n";
    graphs += "inline IMed boundGraph(constant GPUVolume& V, uint vi, thread const BCtx& c) {\n  switch (vi) {\n" + cases("bound") + "    default: return medNone(IMed());\n  }\n}\n";
    std::string volume = src_["volume.metal"];
    const std::string mark = "//@@GRAPHS@@";
    volume.replace(volume.find(mark), mark.size(), graphs);
    const std::string source = head() + "#define HAS_EMISSION " + (m.emission ? "1" : "0") + "\n#define BIASED " + (m.biased ? "1" : "0") + "\n#define NUM_VOLUMES " +
                               std::to_string(std::max(1, m.volumes)) + "\n#define VOLUME_COUNT NUM_VOLUMES\n#define INNER_STEPS 4\n" + src_["gpu_types.h"] +
                               src_["nodes.metal"] + volume + src_["trace.metal"];
    if (const auto i = programs_.find(source); i != programs_.end()) {
      pipes_ = &i->second;
      return false;
    }
    if (const std::string dump = env("QUASIVOL_DUMP_SHADER"); !dump.empty()) writeText(dump, source);
    id<MTLLibrary> lib = compile(source, "The material could not be compiled: ");
    if (programs_.size() >= 12) {
      programs_.erase(order_.front());
      order_.erase(order_.begin());
    }
    order_.push_back(source);
    pipes_ = &programs_[source];
    std::vector<std::string> names{"buildRange", "buildMajorant", "mergeMajorant", "testBounds", "trace"};
    if (m.emission) names.push_back("buildProxy");
    std::vector<id<MTLComputePipelineState>> made(names.size());
    std::vector<id<MTLComputePipelineState>>* out = &made;
    const std::vector<std::string>* list = &names;
    id<MTLDevice> dev = dev_;
    __block std::string failure;
    static std::mutex m2;
    dispatch_apply(names.size(), dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^(size_t i) {
      NSError* e = nil;
      id<MTLFunction> f = [lib newFunctionWithName:@((*list)[i].c_str())];
      id<MTLComputePipelineState> p = f ? [dev newComputePipelineStateWithFunction:f error:&e] : nil;
      const std::lock_guard<std::mutex> g(m2);
      (*out)[i] = p;
      if (!p) failure = "The material could not be prepared: " + text(e);
    });
    if (!failure.empty()) throw Error(failure);
    for (size_t i = 0; i < names.size(); i++) (*pipes_)[names[i]] = made[i];
    return true;
  }

  void setReachable(const std::vector<BufferRef>& all) override {
    reachable_ = all;
    if (@available(macOS 15.0, *)) {
      if (id<MTLResidencySet> s = set_) {
        [s removeAllAllocations];
        for (const BufferRef& b : all) [s addAllocation:static_cast<const MetalBuffer&>(*b).b];
        [s commit];
      }
    }
  }

  // Sends one kernel to the GPU and reports how long it took.
  void submit(const std::string& kernel, const Args& a, int w, int h, int d, std::function<void(double)> done) override {
    @autoreleasepool {
      id<MTLComputePipelineState> p = pipe(kernel);
      id<MTLCommandBuffer> c = [q_ commandBuffer];
      id<MTLComputeCommandEncoder> e = [c computeCommandEncoder];
      if (!c || !e) throw Error("The GPU stopped responding.");
      [e setComputePipelineState:p];
      for (const auto& x : a.entries) {
        if (x.buffer) [e setBuffer:static_cast<const MetalBuffer*>(x.buffer)->b offset:0 atIndex:NSUInteger(x.index)];
        else [e setBytes:x.bytes.data() length:x.bytes.size() atIndex:NSUInteger(x.index)];
      }
      for (const auto& [i, t] : a.textures) [e setTexture:static_cast<const MetalTexture*>(t)->t atIndex:NSUInteger(i)];
      if (!set_)
        for (const BufferRef& b : reachable_) [e useResource:static_cast<const MetalBuffer&>(*b).b usage:MTLResourceUsageRead | MTLResourceUsageWrite];
      const MTLSize group = h == 1 && d == 1 ? MTLSizeMake(std::min<NSUInteger>(64, p.maxTotalThreadsPerThreadgroup), 1, 1) : d == 1 ? MTLSizeMake(8, 8, 1) : MTLSizeMake(4, 4, 4);
      [e dispatchThreads:MTLSizeMake(NSUInteger(w), NSUInteger(h), NSUInteger(d)) threadsPerThreadgroup:group];
      [e endEncoding];
      const auto finish = done;
      const std::string name = kernel;
      std::shared_ptr<State> st = state_;
      [c addCompletedHandler:^(id<MTLCommandBuffer> b) {
        if (b.error) {
          const std::lock_guard<std::mutex> g(st->m);
          if (st->failure.empty()) st->failure = "GPU error in " + name + ": " + text(b.error);
        }
        if (finish) finish(b.GPUEndTime - b.GPUStartTime);
      }];
      [c commit];
      last_ = c;
    }
  }
  void wait() override {
    if (last_) [last_ waitUntilCompleted];
    last_ = nil;
    const std::lock_guard<std::mutex> g(state_->m);
    if (!state_->failure.empty()) {
      const std::string f = state_->failure;
      state_->failure.clear();
      throw Error(f);
    }
  }
  uint64_t memoryUsed() override { return dev_.currentAllocatedSize; }
  void* queue() override { return (__bridge void*)q_; }
  void* nativeBuffer(const Buffer& b) override { return (__bridge void*)static_cast<const MetalBuffer&>(b).b; }

 private:
  struct State {
    std::mutex m;
    std::string failure;
  };
  static std::string head() { return "#include <metal_stdlib>\nusing namespace metal;\n"; }
  BufferRef make(id<MTLBuffer> b, const std::string& what, size_t n) {
    if (!b) throw Error("Not enough memory for " + what + " (" + bytesText(double(n)) + ").");
    auto r = std::make_shared<MetalBuffer>();
    r->b = b;
    r->data = b.contents;
    r->size = b.length;
    r->address = b.gpuAddress;
    return r;
  }
  id<MTLLibrary> compile(const std::string& source, const char* why) {
    MTLCompileOptions* o = [MTLCompileOptions new];
    if (@available(macOS 15.0, *)) {
      o.languageVersion = MTLLanguageVersion3_2;
      o.mathMode = MTLMathModeFast;
    } else {
      o.languageVersion = MTLLanguageVersion3_0;
    }
    NSError* e = nil;
    id<MTLLibrary> l = [dev_ newLibraryWithSource:@(source.c_str()) options:o error:&e];
    if (!l) throw Error(why + text(e));
    return l;
  }
  id<MTLComputePipelineState> pipe(const std::string& n) {
    if (pipes_)
      if (const auto i = pipes_->find(n); i != pipes_->end()) return i->second;
    if (const auto i = postPipes_.find(n); i != postPipes_.end()) return i->second;
    id<MTLFunction> f = [post_ newFunctionWithName:@(n.c_str())];
    if (!f) throw Error("Internal error: missing GPU function " + n + ".");
    NSError* e = nil;
    id<MTLComputePipelineState> p = [dev_ newComputePipelineStateWithFunction:f error:&e];
    if (!p) throw Error("GPU error: " + text(e));
    return postPipes_[n] = p;
  }

  id<MTLDevice> dev_;
  id<MTLCommandQueue> q_;
  id set_ = nil;  // MTLResidencySet, macOS 15 and later
  std::vector<BufferRef> reachable_;
  std::map<std::string, std::string> src_;
  id<MTLLibrary> post_;
  using Pipes = std::map<std::string, id<MTLComputePipelineState>>;
  Pipes postPipes_;
  std::map<std::string, Pipes> programs_;
  std::vector<std::string> order_;
  Pipes* pipes_ = nullptr;
  id<MTLCommandBuffer> last_ = nil;
  std::shared_ptr<State> state_ = std::make_shared<State>();
};
}  // namespace

std::unique_ptr<Device> openMetalDevice(std::string& why) {
  if (@available(macOS 13.0, *)) {
    id<MTLDevice> d = MTLCreateSystemDefaultDevice();
    if (d && [d supportsFamily:MTLGPUFamilyMetal3]) return std::make_unique<MetalDevice>(d);
    why = "This Mac's GPU doesn't support Metal 3.";
    return nullptr;
  }
  why = "The GPU renderer needs macOS 13 or later.";
  return nullptr;
}

}  // namespace qv
