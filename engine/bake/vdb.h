// Minimal, dependency-free OpenVDB file writer (file format version 224, read
// by every OpenVDB from 6.0 on, including the one inside Blender).
//
// Grids are FloatGrids ("Tree_float_5_4_3"), optionally stored as 16-bit half
// floats ("_HalfFloat" suffix, exactly like OpenVDB's saveFloatAsHalf).
// Value buffers use active-mask compression, optionally followed by zlib.
#pragma once

#include <zlib.h>

#include <cstdint>
#include <string>
#include <vector>

namespace mb {

struct GridOutput;
struct VolumeGeometry;
struct FrameParams;

enum : uint32_t { VDB_COMPRESS_NONE = 0, VDB_COMPRESS_ZIP = 0x1, VDB_COMPRESS_ACTIVE_MASK = 0x2 };

// Reusable zlib deflater producing OpenVDB "zip chunks": an int64 byte count
// followed by zlib data, or a negative count followed by raw bytes.
class ZipCompressor {
 public:
  explicit ZipCompressor(int level);
  ~ZipCompressor();
  ZipCompressor(const ZipCompressor&) = delete;
  ZipCompressor& operator=(const ZipCompressor&) = delete;
  void appendChunk(const uint8_t* data, size_t n, std::vector<uint8_t>& out);

 private:
  z_stream zs_{};
  bool ok_ = false;
  std::vector<uint8_t> tmp_;
};

uint16_t floatToHalf(float f);
float halfToFloat(uint16_t h);

// Appends `count` values the way io::writeCompressedValues writes its data
// block (after the per-node metadata byte). zip == nullptr means uncompressed.
void encodeValues(const float* values, uint32_t count, bool half, ZipCompressor* zip,
                  std::vector<uint8_t>& out, std::vector<uint16_t>& scratch);

// Approximate in-memory size of a FloatGrid once OpenVDB has loaded it.
uint64_t openvdbMemoryBytes(uint64_t leaves, uint64_t nodes4, uint64_t nodes5);

struct VdbWriteResult {
  uint64_t fileBytes = 0;
  std::vector<uint64_t> gridBytes;
};

// The file as bytes, for small volumes that are only looked at.
std::vector<uint8_t> vdbBytes(std::vector<GridOutput>& grids, const VolumeGeometry& geo, const FrameParams& fp);

// Writes all grids to `path` (via a temporary file that is renamed at the end).
bool writeVdbFile(const std::string& path, std::vector<GridOutput>& grids, const VolumeGeometry& geo,
                  const FrameParams& fp, VdbWriteResult& result, std::string& err);

}  // namespace mb
