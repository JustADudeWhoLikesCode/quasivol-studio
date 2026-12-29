// ZIP / ZIP64 reading (including ZIPs nested in ZIPs) and writing.
// Archives are memory-mapped read-only, so nothing here can modify them.

#include "vt_core.h"

#include "../platform/platform.h"
#include "../platform/posix.h"
#include <zlib.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

struct Error : std::runtime_error {
  using std::runtime_error::runtime_error;
};

void setErr(char* err, const std::string& s) {
  if (err) snprintf(err, VT_ERR_LEN, "%s", s.c_str());
}

template <class T>
T rd(const uint8_t* p) {
  T v;
  memcpy(&v, p, sizeof v);
  return v;
}

struct Item {
  std::string name;
  int method;
  uint32_t crc, attr;
  uint16_t madeBy;
  uint64_t csize, size, header;
};

// Bytes that a ZIP or an entry lives in: a mapped file or unpacked memory.
struct Mapping {
  std::shared_ptr<qv::MappedFile> file;
  void* p = nullptr;
  size_t n = 0;
  std::string temp;  // deleted when no longer needed
  ~Mapping() {
    if (p) qv::freePages(p, n);
    file.reset();
    if (!temp.empty()) px::unlink(temp.c_str());
  }
  const uint8_t* data() const { return p ? static_cast<const uint8_t*>(p) : file->data; }
  size_t size() const { return p ? n : file->size; }
};

struct Owned {
  std::unique_ptr<Mapping> map;
};

std::unique_ptr<Mapping> mapPath(const std::string& path) {
  auto m = std::make_unique<Mapping>();
  std::string err;
  m->file = qv::MappedFile::open(path, err);
  if (!m->file) throw Error(err);
  return m;
}

// Calls sink(ptr, len) with consecutive decompressed pieces.
template <class Sink>
void inflateEntry(const uint8_t* src, uint64_t csize, const volatile int32_t* cancel, uint8_t* buf, size_t bufN,
                  bool contiguous, uint64_t total, Sink sink) {
  z_stream z{};
  if (inflateInit2(&z, -15) != Z_OK) throw Error("Can't start decompression.");
  struct End {
    z_stream* z;
    ~End() { inflateEnd(z); }
  } end{&z};
  uint64_t in = 0, outN = 0;
  int r = Z_OK;
  while (r != Z_STREAM_END) {
    if (cancel && *cancel) throw Error("Cancelled");
    if (z.avail_in == 0 && in < csize) {
      uInt k = uInt(std::min<uint64_t>(csize - in, 1u << 26));
      z.next_in = const_cast<Bytef*>(src + in);
      z.avail_in = k;
      in += k;
    }
    uint8_t* dst = contiguous ? buf + outN : buf;
    uint64_t room = contiguous ? std::min<uint64_t>(total - outN, 1u << 26) : bufN;
    uint8_t extra;
    z.next_out = room ? dst : &extra;
    z.avail_out = uInt(room ? room : 1);
    uInt before = z.avail_out;
    r = inflate(&z, Z_NO_FLUSH);
    size_t got = before - z.avail_out;
    if (r != Z_OK && r != Z_STREAM_END) throw Error("The ZIP contains damaged compressed data.");
    if (!room && got) throw Error("A ZIP entry is larger than its listed size.");
    if (got) sink(dst, got);
    outN += got;
    if (r == Z_OK && got == 0 && z.avail_in == 0 && in >= csize)
      throw Error("A ZIP entry ends unexpectedly.");
  }
  if (outN != total) throw Error("A ZIP entry has the wrong size after unpacking.");
}

}  // namespace

// An opened ZIP file.
struct VTZip {
  std::unique_ptr<Mapping> map;
  const uint8_t* p = nullptr;
  size_t n = 0;
  std::string label;
  std::vector<Item> items;

  // Finds the list at the end of the file, in the small or the large form, and checks every entry.
  void parse() {
    auto bad = [&] { return Error(label + " is not a valid ZIP file (it may be incomplete)."); };
    if (n < 22) throw bad();
    size_t lo = n > 66000 ? n - 66000 : 0, e = n;
    for (size_t i = n - 22 + 1; i-- > lo;)
      if (rd<uint32_t>(p + i) == 0x06054b50) {
        e = i;
        break;
      }
    if (e == n) throw bad();
    uint64_t count = rd<uint16_t>(p + e + 10), size = rd<uint32_t>(p + e + 12), off = rd<uint32_t>(p + e + 16);
    if ((count == 0xffff || size == 0xffffffff || off == 0xffffffff) && e >= 20 &&
        rd<uint32_t>(p + e - 20) == 0x07064b50) {
      uint64_t z = rd<uint64_t>(p + e - 20 + 8);
      if (z > n - 56 || rd<uint32_t>(p + z) != 0x06064b50) throw bad();
      count = rd<uint64_t>(p + z + 32);
      size = rd<uint64_t>(p + z + 40);
      off = rd<uint64_t>(p + z + 48);
    }
    if (off > n || size > n - off) throw bad();
    size_t o = off, end = off + size;
    for (uint64_t i = 0; i < count; i++) {
      if (o + 46 > end || rd<uint32_t>(p + o) != 0x02014b50) throw bad();
      Item it;
      it.madeBy = rd<uint16_t>(p + o + 4);
      uint16_t flags = rd<uint16_t>(p + o + 8);
      it.method = rd<uint16_t>(p + o + 10);
      it.crc = rd<uint32_t>(p + o + 16);
      it.csize = rd<uint32_t>(p + o + 20);
      it.size = rd<uint32_t>(p + o + 24);
      size_t nl = rd<uint16_t>(p + o + 28), xl = rd<uint16_t>(p + o + 30), cl = rd<uint16_t>(p + o + 32);
      it.attr = rd<uint32_t>(p + o + 38);
      it.header = rd<uint32_t>(p + o + 42);
      if (o + 46 + nl + xl + cl > end) throw bad();
      it.name.assign(reinterpret_cast<const char*>(p + o + 46), nl);
      if (flags & 1) throw Error(label + " is password protected, which is not supported.");
      const uint8_t *x = p + o + 46 + nl, *xe = x + xl;
      while (xe - x >= 4) {
        uint16_t id = rd<uint16_t>(x), k = rd<uint16_t>(x + 2);
        x += 4;
        if (k > xe - x) break;
        if (id == 1) {
          const uint8_t *q = x, *qe = x + k;
          auto big = [&](uint64_t& v) {
            if (v == 0xffffffff && qe - q >= 8) v = rd<uint64_t>(q), q += 8;
          };
          big(it.size);
          big(it.csize);
          big(it.header);
        }
        x += k;
      }
      o += 46 + nl + xl + cl;
      items.push_back(std::move(it));
    }
  }

  const uint8_t* payload(const Item& it) const {
    if (it.header > n || n - it.header < 30 || rd<uint32_t>(p + it.header) != 0x04034b50)
      throw Error(label + " has a damaged entry: " + it.name);
    uint64_t o = it.header + 30 + rd<uint16_t>(p + it.header + 26) + rd<uint16_t>(p + it.header + 28);
    if (o > n || it.csize > n - o) throw Error(label + " is incomplete: " + it.name + " is cut off.");
    if (it.method != 0 && it.method != 8)
      throw Error("\"" + it.name + "\" uses a ZIP compression method that is not supported.");
    // The method can't make anything more than 1032 times smaller, so such an entry lies about its size.
    if ((it.method == 0 && it.csize != it.size) || it.size / 1040 > it.csize + 1) throw Error(label + " has a damaged entry: " + it.name);
    return p + o;
  }
};

// Opens a ZIP file from the disk.
VTZip* vt_zip_open(const char* path, char* err) {
  try {
    auto z = std::make_unique<VTZip>();
    z->label = qv::fileName(path);
    z->map = mapPath(path);
    z->p = z->map->data();
    z->n = z->map->size();
    z->parse();
    return z.release();
  } catch (std::exception& e) {
    setErr(err, e.what());
    return nullptr;
  }
}

VTZip* vt_zip_open_nested(VTZip* parent, int32_t entry, const char* tempDir, const volatile int32_t* cancel,
                          char* err) {
  try {
    const Item& it = parent->items.at(size_t(entry));
    const uint8_t* src = parent->payload(it);
    auto z = std::make_unique<VTZip>();
    z->label = it.name;
    if (it.method == 0) {
      z->p = src;
      z->n = it.size;
    } else {
      std::string t = std::string(tempDir) + "/quasivol-XXXXXX";
      const int fd = px::mkstemp(t.data());
      if (fd < 0) throw Error("Can't create a temporary file: " + std::string(strerror(errno)));
      try {
        std::vector<uint8_t> buf(4 << 20);
        inflateEntry(src, it.csize, cancel, buf.data(), buf.size(), false, it.size, [&](const uint8_t* d, size_t k) {
          while (k) {
            const ssize_t w = px::write(fd, d, k);
            if (w <= 0) throw Error("Not enough disk space to unpack " + it.name + ".");
            d += w;
            k -= size_t(w);
          }
        });
        px::close(fd);
      } catch (...) {
        px::close(fd);
        px::unlink(t.c_str());
        throw;
      }
      z->map = mapPath(t);
#ifdef _WIN32
      z->map->temp = t;
#else
      px::unlink(t.c_str());  // the system frees it even if the program is killed
#endif
      z->p = z->map->data();
      z->n = z->map->size();
    }
    z->parse();
    return z.release();
  } catch (std::exception& e) {
    setErr(err, e.what());
    return nullptr;
  }
}

void vt_zip_close(VTZip* z) { delete z; }
int32_t vt_zip_count(const VTZip* z) { return int32_t(z->items.size()); }

void vt_zip_entry(const VTZip* z, int32_t i, VTZipEntry* o) {
  const Item& it = z->items[size_t(i)];
  memset(o, 0, sizeof *o);
  snprintf(o->name, sizeof o->name, "%s", it.name.c_str());
  o->method = it.method;
  o->isLink = (it.madeBy >> 8) == 3 && ((it.attr >> 16) & 0170000) == 0120000;
  o->isDir = !it.name.empty() && it.name.back() == '/';
  o->compressedSize = it.csize;
  o->size = it.size;
}

// Unpacks one entry and compares its checksum.
int32_t vt_zip_read(VTZip* z, int32_t i, const volatile int32_t* cancel, VTBlob* out, char* err) {
  *out = {};
  try {
    const Item& it = z->items.at(size_t(i));
    const uint8_t* src = z->payload(it);
    if (it.method == 0) {
      out->data = src;
      out->size = it.size;
      return 1;
    }
    auto m = std::make_unique<Mapping>();
    size_t n = std::max<size_t>(it.size, 1);
    void* p = qv::allocPages(n);
    if (!p) throw Error("Not enough memory to unpack " + it.name + ".");
    m->p = p;
    m->n = n;
    uint8_t* d = static_cast<uint8_t*>(p);
    uLong crc = crc32(0, nullptr, 0);
    inflateEntry(src, it.csize, cancel, d, 0, true, it.size,
                 [&](const uint8_t* q, size_t k) { crc = crc32_z(crc, q, k); });
    if (uint32_t(crc) != it.crc) throw Error("\"" + it.name + "\" is damaged inside the ZIP (checksum mismatch).");
    out->data = d;
    out->size = it.size;
    out->handle = new Owned{std::move(m)};
    return 1;
  } catch (std::exception& e) {
    setErr(err, e.what());
    return 0;
  }
}

// The compressed bytes of an entry, checked for their place and size like those that are read.
int32_t vt_zip_raw(const VTZip* z, int32_t i, VTZipRaw* out, char* err) {
  *out = {};
  try {
    const Item& it = z->items.at(size_t(i));
    out->data = z->payload(it);
    out->compressedSize = it.csize;
    out->size = it.size;
    out->crc = it.crc;
    out->method = it.method;
    return 1;
  } catch (std::exception& e) {
    setErr(err, e.what());
    return 0;
  }
}

int32_t vt_map_file(const char* path, VTBlob* out, char* err) {
  *out = {};
  try {
    auto m = mapPath(path);
    out->data = m->data();
    out->size = m->size();
    out->handle = new Owned{std::move(m)};
    return 1;
  } catch (std::exception& e) {
    setErr(err, e.what());
    return 0;
  }
}

void vt_blob_free(VTBlob* b) {
  delete static_cast<Owned*>(b->handle);
  *b = {};
}
