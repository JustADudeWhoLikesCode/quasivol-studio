// Append-only byte stream that keeps data in RAM up to a cap and spills the
// rest to a temporary file. Used for each grid's leaf-buffer section, which is
// produced in file order while voxels are computed and copied into the final
// .vdb afterwards.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace mb {

class SpillStream {
 public:
  SpillStream() = default;
  ~SpillStream();
  SpillStream(SpillStream&& o) noexcept;
  SpillStream& operator=(SpillStream&& o) noexcept;
  SpillStream(const SpillStream&) = delete;
  SpillStream& operator=(const SpillStream&) = delete;

  // countOnly: discard data and only count bytes (used for estimates).
  void configure(bool countOnly, uint64_t memoryCap, const std::string& dir, const std::string& prefix);
  bool append(const uint8_t* data, size_t n);
  uint64_t size() const { return total_; }
  uint64_t bytesOnDisk() const { return onDisk_; }
  bool failed() const { return failed_; }
  const std::string& error() const { return err_; }

  // Hands everything (disk part, then memory part) to `out`, which returns false if it can't write.
  bool copyTo(const std::function<bool(const void*, size_t)>& out, std::string& err);
  void release();  // frees memory and deletes the temp file

  // Hands out the bytes again from the beginning, as many as are asked for.
  class Reader {
   public:
    explicit Reader(const SpillStream& s) : s_(s) {}
    bool read(uint8_t* to, size_t n, std::string& err);

   private:
    const SpillStream& s_;
    uint64_t at_ = 0;
    std::vector<uint8_t> part_;  // of the file
    size_t used_ = 0;
  };

 private:
  bool flushToDisk();
  bool countOnly_ = false;
  uint64_t cap_ = 0;
  std::string dir_, prefix_, path_;
  int fd_ = -1;
  // In-memory part, kept in fixed-size chunks so growing never copies or
  // briefly doubles the buffer the way a single std::vector would.
  static constexpr size_t kChunk = size_t(4) << 20;
  std::vector<std::unique_ptr<uint8_t[]>> chunks_;
  uint64_t memBytes_ = 0;
  uint64_t total_ = 0, onDisk_ = 0;
  bool failed_ = false;
  std::string err_;
};

}  // namespace mb
