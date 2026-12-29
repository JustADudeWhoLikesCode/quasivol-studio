// Packs finished frames into ordinary .zip files. Compression runs on every core,
// and files and archives over 4 GB use the zip64 format.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "threadpool.h"

namespace mb {

class ZipWriter {
 public:
  ZipWriter() = default;
  ~ZipWriter() { discard(); }
  ZipWriter(const ZipWriter&) = delete;
  ZipWriter& operator=(const ZipWriter&) = delete;

  // Writes to path + ".part" until finish() gives the archive its final name.
  bool open(const std::string& partPath, std::string& err);
  bool isOpen() const { return fd_ >= 0; }
  size_t count() const { return entries_.size(); }
  uint64_t bytes() const;  // size of the archive if it were finished now

  // progress(0..1) is called now and then while the file is compressed. Level 0 stores it as it is;
  // the voxels inside a .vdb are already zipped, so high levels gain little.
  bool addFile(ThreadPool& pool, const std::string& path, const std::string& name,
               const std::function<void(double)>& progress, std::string& err, int level = 3);
  bool addData(ThreadPool& pool, const void* data, size_t size, const std::string& name,
               const std::function<void(double)>& progress, std::string& err, int level = 3);
  // An entry of another ZIP as it is, still compressed: nothing is unpacked and packed again. It keeps the
  // checksum of its content, which was checked when it was first packed; check() compares the copied bytes.
  bool addCopy(const void* packedData, uint64_t packed, uint64_t size, uint32_t crc, bool stored, const std::string& name,
               const std::function<void(double)>& progress, std::string& err);
  // A symbolic link to another entry of the same archive.
  bool addLink(const std::string& name, const std::string& target, std::string& err);
  void removeLast();
  // Unpacks the entry added last and compares its checksum, before its source is deleted.
  bool checkLast(std::string& err) const;

  // Writes the directory. With verify, unpacks every entry again and compares checksums.
  bool finish(ThreadPool& pool, const std::string& finalPath, bool verify,
              const std::function<void(double)>& progress, std::string& err);
  void discard();

 private:
  struct Entry {
    std::string name;
    uint64_t offset = 0, dataOffset = 0, packed = 0, size = 0;
    uint32_t crc = 0, dosTime = 0;
    uint32_t packedCrc = 0;  // of the compressed bytes, for a copy
    bool link = false, big = false, stored = false, copied = false;
  };
  bool add(ThreadPool& pool, const std::function<bool(void*, size_t, uint64_t)>& read, uint64_t size, uint32_t time,
           const std::string& name, const std::string& path, const std::function<void(double)>& progress, std::string& err, int level);
  bool writeAll(const void* data, size_t n, uint64_t at, std::string& err);
  std::string localHeader(const Entry& e) const;
  std::string directory() const;
  bool readsBack(const Entry& e) const;
  bool check(ThreadPool& pool, const std::function<void(double)>& progress, std::string& err);

  int fd_ = -1;
  std::string part_;
  uint64_t end_ = 0;  // where the next entry goes
  std::vector<Entry> entries_;
};

// Names stored in a zip, from its directory. False if it isn't a complete zip.
bool zipNames(const std::string& path, std::vector<std::string>& names);

}  // namespace mb
