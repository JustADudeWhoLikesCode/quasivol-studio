// Reads HDR and EXR pictures, on a Mac also PNG, JPEG and TIFF, and writes PNG, JPEG, TIFF and EXR.
#include "images.h"

#include <zlib.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../platform/half.h"
#include "../platform/platform.h"
#include "../platform/posix.h"
#include "../volume/source.h"
#include "environment.h"

#ifdef __APPLE__
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#endif

namespace qv {

using Bytes = std::vector<uint8_t>;

namespace {
void be32(Bytes& o, uint32_t v) { for (int s = 24; s >= 0; s -= 8) o.push_back(uint8_t(v >> s)); }
void le16(Bytes& o, uint32_t v) { o.push_back(uint8_t(v)), o.push_back(uint8_t(v >> 8)); }
void le32(Bytes& o, uint32_t v) { le16(o, v), le16(o, v >> 16); }
void le64(Bytes& o, uint64_t v) { le32(o, uint32_t(v)), le32(o, uint32_t(v >> 32)); }
void add(Bytes& o, const void* p, size_t n) { o.insert(o.end(), static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n); }

// A zlib stream made in parallel pieces.
Bytes zip(const Bytes& in, int level) {
  constexpr size_t kPiece = 1 << 20;
  const int n = int(std::max<size_t>(1, (in.size() + kPiece - 1) / kPiece));
  std::vector<Bytes> out(static_cast<size_t>(n));
  std::vector<uLong> sums(static_cast<size_t>(n));
  parallelRows(n, [&](int i) {
    const size_t b = size_t(i) * kPiece, k = std::min(kPiece, in.size() - b);
    z_stream z{};
    deflateInit2(&z, level, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
    Bytes& o = out[size_t(i)];
    o.resize(deflateBound(&z, uLong(k)) + 16);
    z.next_in = const_cast<uint8_t*>(in.data() + b);
    z.avail_in = uInt(k);
    z.next_out = o.data();
    z.avail_out = uInt(o.size());
    deflate(&z, i + 1 == n ? Z_FINISH : Z_SYNC_FLUSH);
    o.resize(z.total_out);
    deflateEnd(&z);
    sums[size_t(i)] = adler32(1, in.data() + b, uInt(k));
  });
  Bytes r{0x78, 0x5e};
  uLong sum = 1;
  for (int i = 0; i < n; i++) {
    add(r, out[size_t(i)].data(), out[size_t(i)].size());
    sum = adler32_combine(sum, sums[size_t(i)], z_off_t(std::min(kPiece, in.size() - size_t(i) * kPiece)));
  }
  be32(r, uint32_t(sum));
  return r;
}

// Writes under another name first, so that a stopped program leaves no half picture.
void save(const Bytes& b, const std::string& path) {
  const std::string tmp = path + ".partial";
  const int fd = px::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) throw Error("Couldn't create " + fileName(path) + ". Check that the output folder still exists and is writable.");
  size_t at = 0;
  while (at < b.size()) {
    const auto w = px::write(fd, b.data() + at, std::min<size_t>(b.size() - at, 1 << 26));
    if (w <= 0) break;
    at += size_t(w);
  }
  const bool ok = px::close(fd) == 0 && at == b.size();
  if (!ok) removeFile(tmp);
  if (!ok || !replaceFile(tmp, path)) throw Error("Couldn't write " + fileName(path) + ". The disk may be full or the folder read-only.");
}

// ------------------------------------------------------------------ PNG

// PNG. The rows are compressed in parallel and joined.
Bytes png(const Bytes& pixels, int w, int h, int channels, int bits, int level) {
  const size_t bpp = size_t(channels * bits / 8), row = size_t(w) * bpp;
  Bytes f((row + 1) * size_t(h));
  parallelRows(h, [&](int y) {
    const uint8_t* cur = pixels.data() + size_t(y) * row;
    const uint8_t* up = y ? cur - row : nullptr;
    uint8_t* out = f.data() + size_t(y) * (row + 1);
    // The filter with the smallest differences usually packs best.
    long best = -1;
    Bytes t(row);
    for (int kind = 0; kind < 5; kind++) {
      long sum = 0;
      for (size_t i = 0; i < row; i++) {
        const int a = i >= bpp ? cur[i - bpp] : 0, b = up ? up[i] : 0, c = up && i >= bpp ? up[i - bpp] : 0;
        int p = 0;
        if (kind == 1) p = a;
        else if (kind == 2) p = b;
        else if (kind == 3) p = (a + b) / 2;
        else if (kind == 4) {
          const int q = a + b - c, da = std::abs(q - a), db = std::abs(q - b), dc = std::abs(q - c);
          p = da <= db && da <= dc ? a : db <= dc ? b : c;
        }
        t[i] = uint8_t(cur[i] - p);
        sum += std::abs(int(int8_t(t[i])));
      }
      if (best < 0 || sum < best) {
        best = sum;
        out[0] = uint8_t(kind);
        std::memcpy(out + 1, t.data(), row);
      }
    }
  });
  Bytes o{0x89, 'P', 'N', 'G', 13, 10, 26, 10};
  auto chunk = [&](const char* name, const Bytes& d) {
    be32(o, uint32_t(d.size()));
    const size_t at = o.size();
    add(o, name, 4);
    add(o, d.data(), d.size());
    be32(o, uint32_t(crc32(0, o.data() + at, uInt(o.size() - at))));
  };
  Bytes head;
  be32(head, uint32_t(w)), be32(head, uint32_t(h));
  for (int v : {bits, channels == 4 ? 6 : 2, 0, 0, 0}) head.push_back(uint8_t(v));
  chunk("IHDR", head);
  chunk("sRGB", {0});
  chunk("IDAT", zip(f, level));
  chunk("IEND", {});
  return o;
}

// ------------------------------------------------------------------ TIFF, 16 bits

// TIFF with 16 bits per channel.
Bytes tiff(const std::vector<uint16_t>& px, int w, int h, int channels, bool premultiplied) {
  Bytes o{'I', 'I', 42, 0, 0, 0, 0, 0};
  const int rows = 64, strips = (h + rows - 1) / rows;
  std::vector<uint32_t> at, len;
  for (int s = 0; s < strips; s++) {
    const int n = std::min(rows, h - s * rows);
    Bytes raw(size_t(n) * size_t(w * channels) * 2);
    for (int y = 0; y < n; y++) {
      const uint16_t* q = px.data() + size_t(s * rows + y) * size_t(w * channels);
      for (int i = 0; i < w * channels; i++) {
        const uint16_t d = uint16_t(q[i] - (i >= channels ? q[i - channels] : 0));
        uint8_t* t = raw.data() + (size_t(y) * size_t(w * channels) + size_t(i)) * 2;
        t[0] = uint8_t(d), t[1] = uint8_t(d >> 8);
      }
    }
    const Bytes z = zip(raw, 3);
    at.push_back(uint32_t(o.size()));
    len.push_back(uint32_t(z.size()));
    add(o, z.data(), z.size());
    if (o.size() & 1) o.push_back(0);
  }
  auto block = [&](auto fill) {
    const uint32_t p = uint32_t(o.size());
    fill();
    return p;
  };
  const uint32_t bits = block([&] { for (int i = 0; i < channels; i++) le16(o, 16); });
  const uint32_t offs = block([&] { for (uint32_t v : at) le32(o, v); });
  const uint32_t lens = block([&] { for (uint32_t v : len) le32(o, v); });
  const uint32_t ifd = uint32_t(o.size());
  for (int i = 0; i < 4; i++) o[size_t(4 + i)] = uint8_t(ifd >> (8 * i));
  struct Tag {
    int id, type;
    uint32_t n, v;
  };
  std::vector<Tag> t{{256, 4, 1, uint32_t(w)}, {257, 4, 1, uint32_t(h)}, {258, 3, uint32_t(channels), bits}, {259, 3, 1, 8}, {262, 3, 1, 2},
                     {273, 4, uint32_t(strips), strips == 1 ? at[0] : offs}, {277, 3, 1, uint32_t(channels)}, {278, 4, 1, uint32_t(rows)},
                     {279, 4, uint32_t(strips), strips == 1 ? len[0] : lens}, {284, 3, 1, 1}, {317, 3, 1, 2}};
  if (channels == 4) t.push_back({338, 3, 1, premultiplied ? 1u : 2u});
  le16(o, uint32_t(t.size()));
  for (const Tag& x : t) le16(o, uint32_t(x.id)), le16(o, uint32_t(x.type)), le32(o, x.n), le32(o, x.v);
  le32(o, 0);
  return o;
}

// ------------------------------------------------------------------ OpenEXR

// OpenEXR with ZIP compression, 16 lines in each piece.
Bytes exr(const Picture& p, bool half, bool alpha) {
  const int w = p.width, h = p.height, lines = 16, chunks = (h + lines - 1) / lines;
  Bytes o;
  le32(o, 20000630), le32(o, 2);
  auto attr = [&](const char* name, const char* type, const Bytes& v) {
    add(o, name, std::strlen(name) + 1);
    add(o, type, std::strlen(type) + 1);
    le32(o, uint32_t(v.size()));
    add(o, v.data(), v.size());
  };
  const std::string names = alpha ? "ABGR" : "BGR";
  Bytes ch, box, one, zero2;
  for (char c : names) {
    ch.push_back(uint8_t(c)), ch.push_back(0);
    le32(ch, half ? 1 : 2), le32(ch, 0), le32(ch, 1), le32(ch, 1);
  }
  ch.push_back(0);
  le32(box, 0), le32(box, 0), le32(box, uint32_t(w - 1)), le32(box, uint32_t(h - 1));
  const float f1 = 1, f0[2] = {0, 0};
  add(one, &f1, 4), add(zero2, f0, 8);
  attr("channels", "chlist", ch);
  attr("compression", "compression", {3});
  attr("dataWindow", "box2i", box);
  attr("displayWindow", "box2i", box);
  attr("lineOrder", "lineOrder", {0});
  attr("pixelAspectRatio", "float", one);
  attr("screenWindowCenter", "v2f", zero2);
  attr("screenWindowWidth", "float", one);
  o.push_back(0);
  const size_t size = half ? 2 : 4, row = size_t(w) * names.size() * size;
  std::vector<Bytes> data(static_cast<size_t>(chunks));
  parallelRows(chunks, [&](int c) {
    const int y0 = c * lines, n = std::min(lines, h - y0);
    Bytes raw(row * size_t(n)), t(raw.size());
    uint8_t* q = raw.data();
    for (int y = y0; y < y0 + n; y++)
      for (char k : names) {
        const int i = k == 'R' ? 0 : k == 'G' ? 1 : k == 'B' ? 2 : 3;
        for (int x = 0; x < w; x++, q += size) {
          const float v = p.at(x, y)[i];
          const uint16_t v16 = half ? floatToHalf(v) : uint16_t(0);
          if (half) std::memcpy(q, &v16, 2);
          else std::memcpy(q, &v, 4);
        }
      }
    // Even bytes, then odd bytes, then differences: what readers expect.
    for (size_t i = 0; i < raw.size(); i++) t[i / 2 + (i & 1 ? (raw.size() + 1) / 2 : 0)] = raw[i];
    for (size_t i = t.size(); i-- > 1;) t[i] = uint8_t(t[i] - t[i - 1] + 128);
    Bytes& d = data[size_t(c)];
    uLongf m = compressBound(uLong(t.size()));
    d.resize(m);
    compress2(d.data(), &m, t.data(), uLong(t.size()), 4);
    d.resize(m);
    if (d.size() >= raw.size()) d = raw;
  });
  uint64_t at = o.size() + size_t(chunks) * 8;
  for (const Bytes& d : data) le64(o, at), at += d.size() + 8;
  for (int c = 0; c < chunks; c++) {
    le32(o, uint32_t(c * lines)), le32(o, uint32_t(data[size_t(c)].size()));
    add(o, data[size_t(c)].data(), data[size_t(c)].size());
  }
  return o;
}

// Reads numbers from a file's bytes and stops at the end instead of running past it.
struct Cursor {
  const uint8_t *p, *e;
  template <class T>
  T get() {
    T v{};
    if (size_t(e - p) < sizeof v) throw Error("The image file is cut off.");
    std::memcpy(&v, p, sizeof v);
    p += sizeof v;
    return v;
  }
  std::string text() {
    const uint8_t* b = p;
    while (p < e && *p) p++;
    if (p >= e) throw Error("The image file is damaged.");
    return {reinterpret_cast<const char*>(b), size_t(p++ - b)};
  }
};

// Scanline files with no, RLE or ZIP compression.
bool readExr(const uint8_t* data, size_t size, Picture& out) {
  Cursor c{data, data + size};
  if (c.get<uint32_t>() != 20000630) return false;
  if (c.get<uint32_t>() & 0x1a00) return false;  // tiled, deep or multi-part
  struct Channel {
    int type, to;
  };
  std::vector<Channel> ch;
  int comp = -1, box[4] = {0, 0, -1, -1};
  bool grey = false;
  for (std::string n; !(n = c.text()).empty();) {
    const std::string type = c.text();
    const uint32_t len = c.get<uint32_t>();
    if (len > size_t(c.e - c.p)) return false;
    Cursor a{c.p, c.p + len};
    c.p += len;
    if (n == "channels") {
      for (std::string k; !(k = a.text()).empty();) {
        const int t = a.get<int32_t>();
        a.get<uint32_t>();
        if (a.get<int32_t>() != 1 || a.get<int32_t>() != 1 || t < 0 || t > 2) return false;
        ch.push_back({t, k == "R" ? 0 : k == "G" ? 1 : k == "B" ? 2 : k == "A" ? 3 : k == "Y" ? 4 : -1});
        grey |= k == "Y";
      }
    } else if (n == "compression") comp = a.get<uint8_t>();
    else if (n == "dataWindow")
      for (int& v : box) v = a.get<int32_t>();
  }
  const int64_t w = int64_t(box[2]) - box[0] + 1, h = int64_t(box[3]) - box[1] + 1;
  if (comp < 0 || comp > 3 || w < 1 || h < 1 || w > 65536 || h > 65536 || ch.empty()) return false;
  const int lines = comp == 3 ? 16 : 1;
  size_t row = 0;
  for (const Channel& k : ch) row += size_t(w) * (k.type == 1 ? 2 : 4);
  out = Picture(int(w), int(h));
  for (float4& v : out.px) v.w = 1;
  const int64_t chunks = (h + lines - 1) / lines;
  for (int64_t i = 0; i < chunks; i++) {
    const uint64_t at = c.get<uint64_t>();
    if (at + 8 > size) return false;
    Cursor d{data + at, data + size};
    const int64_t y0 = int64_t(d.get<int32_t>()) - box[1];
    const uint32_t len = d.get<uint32_t>();
    if (y0 < 0 || y0 >= h || len > size_t(d.e - d.p)) return false;
    const int64_t n = std::min<int64_t>(lines, h - y0);
    Bytes raw(row * size_t(n));
    if (len == raw.size() || comp == 0) {
      if (len != raw.size()) return false;
      std::memcpy(raw.data(), d.p, len);
    } else {
      Bytes t(raw.size());
      if (comp == 1) {
        size_t o = 0;
        for (const uint8_t *q = d.p, *e = d.p + len; q < e;) {
          const int k = int8_t(*q++);
          if (k < 0) {
            if (e - q < -k || o + size_t(-k) > t.size()) return false;
            std::memcpy(t.data() + o, q, size_t(-k)), q += -k, o += size_t(-k);
          } else {
            if (q >= e || o + size_t(k) + 1 > t.size()) return false;
            std::memset(t.data() + o, *q++, size_t(k) + 1), o += size_t(k) + 1;
          }
        }
        if (o != t.size()) return false;
      } else {
        uLongf m = uLongf(t.size());
        if (uncompress(t.data(), &m, d.p, len) != Z_OK || m != t.size()) return false;
      }
      for (size_t j = 1; j < t.size(); j++) t[j] = uint8_t(t[j - 1] + t[j] - 128);
      for (size_t j = 0; j < t.size(); j++) raw[j] = t[j / 2 + (j & 1 ? (t.size() + 1) / 2 : 0)];
    }
    const uint8_t* q = raw.data();
    for (int64_t y = y0; y < y0 + n; y++)
      for (const Channel& k : ch)
        for (int64_t x = 0; x < w; x++) {
          float v;
          if (k.type == 1) {
            uint16_t b;
            std::memcpy(&b, q, 2), q += 2;
            v = halfToFloat(b);
          } else {
            uint32_t b;
            std::memcpy(&b, q, 4), q += 4;
            v = k.type == 2 ? __builtin_bit_cast(float, b) : float(b);
          }
          float4& o = out.at(int(x), int(y));
          if (k.to == 4 && grey) o.x = o.y = o.z = v;
          else if (k.to >= 0 && k.to < 4) o[k.to] = v;
        }
  }
  return true;
}

// ------------------------------------------------------------------ Radiance .hdr

// Radiance .hdr with its simple packing.
bool readHdr(const uint8_t* data, size_t size, Picture& out) {
  const std::string head(reinterpret_cast<const char*>(data), std::min<size_t>(size, 4096));
  if (head.rfind("#?", 0) != 0) return false;
  const size_t gap = head.find("\n\n");
  if (gap == std::string::npos) return false;
  const size_t end = head.find('\n', gap + 2);
  int w = 0, h = 0;
  if (end == std::string::npos || std::sscanf(head.c_str() + gap + 2, "-Y %d +X %d", &h, &w) != 2 || w < 1 || h < 1 || w > 65536 || h > 65536) return false;
  const uint8_t *p = data + end + 1, *e = data + size;
  out = Picture(w, h);
  Bytes row(size_t(w) * 4);
  auto cut = [] { return Error("The HDR image is cut off."); };
  for (int y = 0; y < h; y++) {
    if (e - p < 4) throw cut();
    if (w >= 8 && w < 32768 && p[0] == 2 && p[1] == 2 && (p[2] << 8 | p[3]) == w) {
      p += 4;
      for (int k = 0; k < 4; k++)
        for (int x = 0; x < w;) {
          if (e - p < 2) throw cut();
          int n = *p++;
          const bool run = n > 128;
          if (run) n -= 128;
          if (n == 0 || x + n > w || (!run && e - p < n)) throw cut();
          for (int i = 0; i < n; i++) row[size_t(x++) * 4 + size_t(k)] = run ? *p : p[i];
          p += run ? 1 : n;
        }
    } else {
      for (int x = 0, shift = 0; x < w; p += 4) {
        if (e - p < 4) throw cut();
        if (p[0] == 1 && p[1] == 1 && p[2] == 1 && x > 0) {
          for (int n = p[3] << shift; n > 0 && x < w; n--, x++) std::memcpy(&row[size_t(x) * 4], &row[size_t(x - 1) * 4], 4);
          shift += 8;
        } else {
          std::memcpy(&row[size_t(x++) * 4], p, 4), shift = 0;
        }
      }
    }
    for (int x = 0; x < w; x++) {
      const uint8_t* q = &row[size_t(x) * 4];
      const float s = q[3] ? std::ldexp(1.f, int(q[3]) - 136) : 0;
      out.at(x, y) = msl::vec<float4>(float(q[0]) * s, float(q[1]) * s, float(q[2]) * s, 1.f);
    }
  }
  return true;
}

// ------------------------------------------------------------------ JPEG, baseline 4:4:4

// JPEG, without loss of color resolution: 8 by 8 blocks, a cosine transform, and fixed Huffman tables.
Bytes jpeg(const Bytes& rgb, int w, int h, int quality) {
  static const uint8_t zig[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
                                  35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
  static const uint8_t base[2][64] = {
      {16, 11, 10, 16, 24,  40,  51,  61,  12, 12, 14, 19, 26,  58,  60,  55,  14, 13, 16, 24, 40,  57,  69,  56,  14, 17, 22, 29, 51,  87,  80,  62,
       18, 22, 37, 56, 68,  109, 103, 77,  24, 35, 55, 64, 81,  104, 113, 92,  49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99},
      {17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
       99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99}};
  static const uint8_t dcN[2][16] = {{0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0}, {0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0}};
  static const uint8_t dcV[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
  static const uint8_t acN[2][16] = {{0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d}, {0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77}};
  static const uint8_t acV[2][162] = {
      {0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1,
       0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39,
       0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75,
       0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
       0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8,
       0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa},
      {0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09,
       0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38,
       0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74,
       0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5,
       0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6,
       0xd7, 0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa}};
  struct Code {
    uint16_t bits = 0;
    uint8_t len = 0;
  };
  Code dc[2][256], ac[2][256];
  auto build = [](const uint8_t* n, const uint8_t* v, Code* c) {
    uint16_t code = 0;
    for (int l = 1; l <= 16; l++, code = uint16_t(code << 1))
      for (int i = 0; i < n[l - 1]; i++) c[*v++] = {code++, uint8_t(l)};
  };
  for (int i = 0; i < 2; i++) build(dcN[i], dcV, dc[i]), build(acN[i], acV[i], ac[i]);
  const int scale = quality < 50 ? 5000 / quality : 200 - quality * 2;
  uint8_t q[2][64];
  for (int t = 0; t < 2; t++)
    for (int i = 0; i < 64; i++) q[t][i] = uint8_t(std::clamp((base[t][i] * scale + 50) / 100, 1, 255));

  Bytes o{0xff, 0xd8, 0xff, 0xe0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0};
  auto two = [&](int v) { o.push_back(uint8_t(v >> 8)), o.push_back(uint8_t(v)); };
  for (int t = 0; t < 2; t++) {
    two(0xffdb), two(67), o.push_back(uint8_t(t));
    for (int i = 0; i < 64; i++) o.push_back(q[t][zig[i]]);
  }
  two(0xffc0), two(17), o.push_back(8), two(h), two(w), o.push_back(3);
  for (int i = 0; i < 3; i++) o.push_back(uint8_t(i + 1)), o.push_back(0x11), o.push_back(uint8_t(i > 0));
  for (int t = 0; t < 2; t++) {
    two(0xffc4), two(31), o.push_back(uint8_t(t)), add(o, dcN[t], 16), add(o, dcV, 12);
    two(0xffc4), two(181), o.push_back(uint8_t(0x10 | t)), add(o, acN[t], 16), add(o, acV[t], 162);
  }
  two(0xffda), two(12), o.push_back(3);
  for (int i = 0; i < 3; i++) o.push_back(uint8_t(i + 1)), o.push_back(i ? 0x11 : 0);
  o.push_back(0), o.push_back(63), o.push_back(0);

  float cosine[8][8];
  for (int u = 0; u < 8; u++)
    for (int x = 0; x < 8; x++) cosine[u][x] = float(std::cos((2 * x + 1) * u * 3.14159265358979 / 16) * (u ? 0.5 : 0.353553390593));
  uint64_t acc = 0;
  int filled = 0;
  auto put = [&](Code c) {
    acc = acc << c.len | c.bits;
    filled += c.len;
    while (filled >= 8) {
      const uint8_t b = uint8_t(acc >> (filled - 8));
      o.push_back(b);
      if (b == 0xff) o.push_back(0);
      filled -= 8;
    }
  };
  auto value = [&](int v, int n) { put({uint16_t((v < 0 ? v - 1 : v) & ((1 << n) - 1)), uint8_t(n)}); };
  auto size = [](int v) { return v ? 32 - __builtin_clz(unsigned(std::abs(v))) : 0; };
  int last[3] = {0, 0, 0};
  for (int by = 0; by < h; by += 8)
    for (int bx = 0; bx < w; bx += 8) {
      float px[3][64];
      for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
          const uint8_t* s = rgb.data() + (size_t(std::min(by + y, h - 1)) * size_t(w) + size_t(std::min(bx + x, w - 1))) * 3;
          const float r = s[0], g = s[1], b = s[2];
          px[0][y * 8 + x] = 0.299f * r + 0.587f * g + 0.114f * b - 128;
          px[1][y * 8 + x] = -0.168736f * r - 0.331264f * g + 0.5f * b;
          px[2][y * 8 + x] = 0.5f * r - 0.418688f * g - 0.081312f * b;
        }
      for (int c = 0; c < 3; c++) {
        const int t = c > 0;
        float tmp[64], f[64];
        for (int y = 0; y < 8; y++)
          for (int u = 0; u < 8; u++) {
            tmp[y * 8 + u] = 0;
            for (int x = 0; x < 8; x++) tmp[y * 8 + u] += px[c][y * 8 + x] * cosine[u][x];
          }
        for (int v = 0; v < 8; v++)
          for (int u = 0; u < 8; u++) {
            f[v * 8 + u] = 0;
            for (int y = 0; y < 8; y++) f[v * 8 + u] += tmp[y * 8 + u] * cosine[v][y];
          }
        int z[64];
        for (int i = 0; i < 64; i++) z[i] = int(std::lround(f[zig[i]] / float(q[t][zig[i]])));
        const int d = z[0] - last[c], n = size(d);
        last[c] = z[0];
        put(dc[t][n]);
        if (n) value(d, n);
        int end = 63, run = 0;
        while (end > 0 && z[end] == 0) end--;
        for (int i = 1; i <= end; i++) {
          if (z[i] == 0) { run++; continue; }
          for (; run > 15; run -= 16) put(ac[t][0xf0]);
          const int m = size(z[i]);
          put(ac[t][run << 4 | m]);
          value(z[i], m);
          run = 0;
        }
        if (end < 63) put(ac[t][0]);
      }
    }
  if (filled) put({0x7f, uint8_t(8 - filled)});
  two(0xffd9);
  return o;
}
}  // namespace

// ------------------------------------------------------------------ interface

Picture halfSize(const Picture& p) {
  Picture r(std::max(1, p.width / 2), std::max(1, p.height / 2));
  for (int y = 0; y < r.height; y++)
    for (int x = 0; x < r.width; x++) {
      const int x1 = std::min(x * 2 + 1, p.width - 1), y1 = std::min(y * 2 + 1, p.height - 1);
      r.at(x, y) = (p.at(x * 2, y * 2) + p.at(x1, y * 2) + p.at(x * 2, y1) + p.at(x1, y1)) * 0.25f;
    }
  return r;
}

// By the file's first bytes, not by its name. A Mac reads the usual formats too.
Picture readPicture(const std::string& path) {
  const BlobRef f = openBytes(path);
  Picture p;
  if (readHdr(f->data(), f->size(), p) || (f->size() > 8 && readExr(f->data(), f->size(), p))) return p;
#ifdef __APPLE__
  CFDataRef d = CFDataCreate(nullptr, f->data(), CFIndex(f->size()));
  CGImageSourceRef src = CGImageSourceCreateWithData(d, nullptr);
  const void *k[] = {kCGImageSourceShouldAllowFloat}, *v[] = {kCFBooleanTrue};
  CFDictionaryRef o = CFDictionaryCreate(nullptr, k, v, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  CGImageRef img = src ? CGImageSourceCreateImageAtIndex(src, 0, o) : nullptr;
  if (img) {
    p = Picture(int(CGImageGetWidth(img)), int(CGImageGetHeight(img)));
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceExtendedLinearSRGB);
    CGContextRef c = CGBitmapContextCreate(p.px.data(), size_t(p.width), size_t(p.height), 32, size_t(p.width) * 16, cs,
                                           uint32_t(kCGImageAlphaPremultipliedLast) | uint32_t(kCGBitmapFloatComponents) | uint32_t(kCGBitmapByteOrder32Little));
    if (c) CGContextDrawImage(c, CGRectMake(0, 0, p.width, p.height), img);
    else p = Picture();
    if (c) CGContextRelease(c);
    CGColorSpaceRelease(cs);
    CGImageRelease(img);
  }
  CFRelease(o);
  if (src) CFRelease(src);
  CFRelease(d);
  if (p.width > 0) return p;
#endif
  throw Error("The image " + fileName(path) + " has a format that can't be read here. Use an .hdr file, or an .exr with ZIP, RLE or no compression.");
}

// Any of the formats, from linear or finished colors.
void writePicture(const Picture& p, ImageFormat f, bool alpha, bool premultiplied, const std::string& path) {
  if (f == ImageFormat::exrHalf || f == ImageFormat::exrFull) return save(exr(p, f == ImageFormat::exrHalf, alpha), path);
  const int channels = alpha && f != ImageFormat::jpeg ? 4 : 3, bits = f == ImageFormat::png8 || f == ImageFormat::jpeg ? 8 : 16;
  const float top = bits == 8 ? 255 : 65535;
  const size_t row = size_t(p.width) * size_t(channels);
  std::vector<uint16_t> v(row * size_t(p.height));
  parallelRows(p.height, [&](int y) {
    uint16_t* o = v.data() + size_t(y) * row;
    for (int x = 0; x < p.width; x++)
      for (int k = 0; k < channels; k++) *o++ = uint16_t(std::clamp(p.at(x, y)[k], 0.f, 1.f) * top + 0.5f);
  });
  if (f == ImageFormat::tiff16) return save(tiff(v, p.width, p.height, channels, premultiplied), path);
  Bytes b(v.size() * size_t(bits / 8));
  if (bits == 8) std::copy(v.begin(), v.end(), b.begin());
  else
    for (size_t i = 0; i < v.size(); i++) b[i * 2] = uint8_t(v[i] >> 8), b[i * 2 + 1] = uint8_t(v[i]);
  save(f == ImageFormat::jpeg ? jpeg(b, p.width, p.height, 95) : png(b, p.width, p.height, channels, bits, 4), path);
}

std::vector<uint8_t> pictureFile(const std::vector<uint8_t>& rgb, int width, int height, int quality) { return quality > 0 ? jpeg(rgb, width, height, quality) : png(rgb, width, height, 3, 8, 6); }
std::vector<uint8_t> shownBytes(const std::vector<float3>& linear) {
  std::vector<uint8_t> out(linear.size() * 3);
  for (size_t i = 0; i < linear.size(); i++)
    for (int k = 0; k < 3; k++) {
      const float v = std::clamp(linear[i][k], 0.f, 1.f);
      out[i * 3 + size_t(k)] = uint8_t(255 * (v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f) + 0.5f);
    }
  return out;
}

}  // namespace qv
