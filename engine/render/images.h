// Reading and writing pictures, without outside libraries other than zlib.
#pragma once

#include <string>
#include <vector>

#include "../studio/scene.h"

namespace qv {

struct Picture {
  int width = 0, height = 0;
  std::vector<float4> px;
  Picture() = default;
  Picture(int w, int h) : width(w), height(h), px(size_t(w) * size_t(h), msl::vec<float4>(0.f)) {}
  float4& at(int x, int y) { return px[size_t(y) * size_t(width) + size_t(x)]; }
  const float4& at(int x, int y) const { return px[size_t(y) * size_t(width) + size_t(x)]; }
};
Picture halfSize(const Picture& p);

// Linear colors. Reads .hdr and .exr everywhere; on a Mac also PNG, JPEG and TIFF.
Picture readPicture(const std::string& path);

// The file appears only once it is complete. premultiplied: noted in formats that can say so.
void writePicture(const Picture& p, ImageFormat f, bool alpha, bool premultiplied, const std::string& path);
std::string encodePng8(const uint8_t* rgba, int w, int h, bool alpha, int level = 3);

}  // namespace qv
