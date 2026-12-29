// Where volume frames come from: a VDB file, a numbered sequence, a folder, a
// ZIP (also a ZIP of ZIPs with a manifest), or volumes packed in a project.
// Archives are only read, never changed.
#pragma once

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "../bake/draw_effects.h"
#include "../render/device.h"
#include "../studio/scene.h"
#include "vt_core.h"

namespace qv {

// Bytes of a file or archive entry; keeps whatever they live in open.
class Blob {
 public:
  Blob(VTBlob b, std::shared_ptr<void> keep = {}) : raw_(b), keep_(std::move(keep)) {}
  ~Blob() { vt_blob_free(&raw_); }
  Blob(const Blob&) = delete;
  static std::shared_ptr<Blob> map(const std::string& path);
  static std::shared_ptr<Blob> own(std::vector<uint8_t> bytes);
  const uint8_t* data() const { return raw_.data; }
  size_t size() const { return raw_.size; }
  std::string text() const { return {reinterpret_cast<const char*>(raw_.data), raw_.size}; }

 private:
  VTBlob raw_;
  std::shared_ptr<void> keep_;
};
using BlobRef = std::shared_ptr<Blob>;
BlobRef openBytes(const std::string& path);  // a file, or "archive::name" for one inside an archive

class ZipArchive : public std::enable_shared_from_this<ZipArchive> {
 public:
  struct Entry {
    std::string name;
    bool link, dir, stored;
    uint64_t size, packed;
  };
  static std::shared_ptr<ZipArchive> open(const std::string& path);
  std::shared_ptr<ZipArchive> nested(int entry, const CancelFlag* c);
  ~ZipArchive() { vt_zip_close(z_); }
  BlobRef read(int entry, const CancelFlag* c = nullptr);
  // The entry still compressed, to copy it into another ZIP. Throws if it is damaged.
  VTZipRaw raw(int entry) const;
  int find(const std::string& name) const;      // by full name, -1 when missing
  int findFile(const std::string& name) const;  // by the last part of the name
  std::vector<Entry> entries;

 private:
  explicit ZipArchive(VTZip* z);
  VTZip* z_;
  std::shared_ptr<ZipArchive> parent_;
  std::map<std::string, int> byFile_;
};

// The last run of digits before the extension, used as the frame number. -1 if none.
int64_t frameNumber(const std::string& name);

class FrameSource {
 public:
  // "effect:{…}" is drawn when it is asked for: an in-house effect with its settings, on the volume named in it.
  // "file.vdb", "folder", "folder/name_####.vdb", "file.zip", or "project.quasi::volumes/1/"
  explicit FrameSource(const std::string& path);
  std::string summary;
  std::vector<int> frames;
  double fps = 0;
  bool isSequence() const { return frames.size() > 1; }
  // The stored frame to show at a time. False: the volume is empty then.
  bool stored(int frame, SequenceEnd end, int& out) const;
  std::string contentKey(int stored);  // the same for frames that share their data
  BlobRef open(int stored, const CancelFlag* c);
  // A frame that is inside a ZIP, as it is stored there. Null for a file on the disk or a drawn effect.
  // The archive it returns keeps the bytes in `out` valid.
  std::shared_ptr<ZipArchive> packedEntry(int stored, VTZipRaw& out, const CancelFlag* c);
  std::string frameName(int stored) const;
  uint64_t bytes(int stored) const;  // of its file, 0 if that isn't known

 private:
  struct Place {
    std::string file;        // on disk, or
    std::string zip, entry;  // zip "" = the outer archive
  };
  void add(const std::string& name, Place p, int fallback);
  void openFolder(const std::string& path, const std::string& pattern);
  void openZip(const std::string& prefix);
  std::shared_ptr<ZipArchive> archive(const std::string& zip, const CancelFlag* c);
  Place resolve(Place p, const CancelFlag* c, int depth = 0);

  // An effect: its settings, and the volume it belongs to.
  struct Drawn {
    mb::ParamSet params;
    std::unique_ptr<FrameSource> around, whole;  // whole: some frames of the animation, if `around` is only one of them
    std::string grid;    // its name
    bool there = false;  // the volume has it already
    bool together = false;  // smoke as thick as it is when it is part of the fractal
  };
  void openEffect(const std::string& json);
  std::shared_ptr<mb::FractalShape> shapeAt(int frame, const CancelFlag* c);  // of the volume around it
  std::shared_ptr<const mb::LastingShape> lastingShape(int from, int to, const CancelFlag* c);
  std::unique_ptr<Drawn> drawn_;

  std::string path_;
  std::map<int, Place> places_;
  std::map<std::string, Place> names_;
  std::shared_ptr<ZipArchive> outer_;
  std::map<std::string, std::shared_ptr<ZipArchive>> opened_;
  std::mutex lock_;
};

// ---- an opened VDB file
class VdbFile {
 public:
  explicit VdbFile(BlobRef b);
  ~VdbFile() { vt_vdb_close(f_); }
  std::vector<VTGridInfo> grids;
  const VTFile* handle() const { return f_; }
  size_t bytes() const { return blob_->size(); }

 private:
  BlobRef blob_;
  VTFile* f_ = nullptr;
};
V3 bakedRotation(const std::vector<VTGridInfo>& grids);  // degrees
Json gridInfoJson(const std::vector<VTGridInfo>& grids);

}  // namespace qv
