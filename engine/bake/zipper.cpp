// Collects finished frames in ZIP files, compresses them on all cores, and checks them before
// anything is deleted.
#include "zipper.h"

#include "../platform/posix.h"
#include <zlib.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "common.h"

namespace mb {

namespace {

constexpr size_t kBlock = 1 << 20;       // compressed independently, one per core
constexpr uint32_t kMax32 = 0xffffffffu;

void put16(std::string& s, uint32_t v) {
  s += char(v & 255);
  s += char((v >> 8) & 255);
}
void put32(std::string& s, uint32_t v) {
  put16(s, v & 0xffff);
  put16(s, v >> 16);
}
void put64(std::string& s, uint64_t v) {
  put32(s, uint32_t(v));
  put32(s, uint32_t(v >> 32));
}
uint32_t get16(const unsigned char* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8; }
uint32_t get32(const unsigned char* p) { return get16(p) | get16(p + 2) << 16; }
uint64_t get64(const unsigned char* p) { return uint64_t(get32(p)) | uint64_t(get32(p + 4)) << 32; }

uint32_t dosTime(time_t t) {
  struct tm tm {};
  tm = px::localTime(t);
  if (tm.tm_year < 80) return (1u << 21) | (1u << 16);  // zip starts at 1980
  return uint32_t(tm.tm_year - 80) << 25 | uint32_t(tm.tm_mon + 1) << 21 | uint32_t(tm.tm_mday) << 16 |
         uint32_t(tm.tm_hour) << 11 | uint32_t(tm.tm_min) << 5 | uint32_t(tm.tm_sec / 2);
}

bool readAll(int fd, void* data, size_t n, uint64_t at) {
  char* p = static_cast<char*>(data);
  while (n > 0) {
    const ssize_t r = px::pread(fd, p, n, int64_t(at));
    if (r < 0 && errno == EINTR) continue;
    if (r <= 0) return false;
    p += r;
    at += uint64_t(r);
    n -= size_t(r);
  }
  return true;
}

// One block as a piece of a raw deflate stream; the pieces of a file join into one stream.
bool deflateBlock(const unsigned char* in, size_t n, bool last, int level, std::vector<unsigned char>& out) {
  z_stream z{};
  if (deflateInit2(&z, level, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) return false;
  out.resize(deflateBound(&z, uLong(n)) + 64);
  z.next_in = const_cast<unsigned char*>(in);
  z.avail_in = uInt(n);
  z.next_out = out.data();
  z.avail_out = uInt(out.size());
  const int r = deflate(&z, last ? Z_FINISH : Z_SYNC_FLUSH);
  const bool ok = z.avail_in == 0 && (last ? r == Z_STREAM_END : r == Z_OK && z.avail_out > 0);
  out.resize(z.total_out);
  deflateEnd(&z);
  return ok;
}

struct Fd {
  int fd;
  ~Fd() {
    if (fd >= 0) px::close(fd);
  }
};

}  // namespace

// Writes to a certain place of the file, also if the system takes it in parts.
bool ZipWriter::writeAll(const void* data, size_t n, uint64_t at, std::string& err) {
  const char* p = static_cast<const char*>(data);
  while (n > 0) {
    const ssize_t w = px::pwrite(fd_, p, n, int64_t(at));
    if (w < 0 && errno == EINTR) continue;
    if (w <= 0) {
      err = "cannot write '" + part_ + "': " + std::strerror(errno);
      return false;
    }
    p += w;
    at += uint64_t(w);
    n -= size_t(w);
  }
  return true;
}

bool ZipWriter::open(const std::string& partPath, std::string& err) {
  discard();
  part_ = partPath;
  fd_ = px::open(part_.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644);
  if (fd_ < 0) err = "cannot create '" + part_ + "': " + std::strerror(errno);
  return fd_ >= 0;
}

void ZipWriter::discard() {
  if (fd_ >= 0) {
    px::close(fd_);
    px::unlink(part_.c_str());
  }
  fd_ = -1;
  end_ = 0;
  entries_.clear();
}

// The few bytes in front of each file.
std::string ZipWriter::localHeader(const Entry& e) const {
  std::string h;
  put32(h, 0x04034b50);
  put16(h, e.big ? 45 : 20);
  put16(h, 0x0800);  // UTF-8 name
  put16(h, e.stored ? 0 : 8);
  put32(h, e.dosTime);
  put32(h, e.crc);
  put32(h, e.big ? kMax32 : uint32_t(e.packed));
  put32(h, e.big ? kMax32 : uint32_t(e.size));
  put16(h, uint32_t(e.name.size()));
  put16(h, e.big ? 20 : 0);
  h += e.name;
  if (e.big) {
    put16(h, 1);
    put16(h, 16);
    put64(h, e.size);
    put64(h, e.packed);
  }
  return h;
}

// The list at the end of a ZIP file, in the large form (ZIP64) where numbers need it.
std::string ZipWriter::directory() const {
  std::string d;
  for (const Entry& e : entries_) {
    std::string x;  // zip64 sizes and offset, only those that don't fit in 32 bits
    if (e.big) {
      put64(x, e.size);
      put64(x, e.packed);
    }
    const bool far = e.offset >= kMax32;
    if (far) put64(x, e.offset);
    const bool z64 = !x.empty();
    put32(d, 0x02014b50);
    put16(d, (3 << 8) | (z64 ? 45 : 20));  // made on Unix, so the permissions below count
    put16(d, z64 ? 45 : 20);
    put16(d, 0x0800);
    put16(d, e.stored ? 0 : 8);
    put32(d, e.dosTime);
    put32(d, e.crc);
    put32(d, e.big ? kMax32 : uint32_t(e.packed));
    put32(d, e.big ? kMax32 : uint32_t(e.size));
    put16(d, uint32_t(e.name.size()));
    put16(d, z64 ? uint32_t(x.size() + 4) : 0);
    put16(d, 0);  // comment
    put16(d, 0);  // disk
    put16(d, 0);  // internal attributes
    put32(d, (e.link ? 0120777u : 0100644u) << 16);
    put32(d, far ? kMax32 : uint32_t(e.offset));
    d += e.name;
    if (z64) {
      put16(d, 1);
      put16(d, uint32_t(x.size()));
      d += x;
    }
  }
  const uint64_t size = d.size(), n = entries_.size();
  const bool z64 = end_ >= kMax32 || size >= kMax32 || n >= 0xffff;
  if (z64) {
    const uint64_t at = end_ + size;
    put32(d, 0x06064b50);
    put64(d, 44);
    put16(d, (3 << 8) | 45);
    put16(d, 45);
    put32(d, 0);
    put32(d, 0);
    put64(d, n);
    put64(d, n);
    put64(d, size);
    put64(d, end_);
    put32(d, 0x07064b50);
    put32(d, 0);
    put64(d, at);
    put32(d, 1);
  }
  put32(d, 0x06054b50);
  put16(d, 0);
  put16(d, 0);
  put16(d, n >= 0xffff ? 0xffff : uint32_t(n));
  put16(d, n >= 0xffff ? 0xffff : uint32_t(n));
  put32(d, size >= kMax32 ? kMax32 : uint32_t(size));
  put32(d, end_ >= kMax32 ? kMax32 : uint32_t(end_));
  put16(d, 0);
  return d;
}

uint64_t ZipWriter::bytes() const { return end_ + directory().size(); }

bool ZipWriter::addFile(ThreadPool& pool, const std::string& path, const std::string& name,
                        const std::function<void(double)>& progress, std::string& err, int level) {
  const Fd in{px::open(path.c_str(), O_RDONLY)};
  px::Stat st;
  if (in.fd < 0 || px::fstat(in.fd, &st) != 0) {
    err = "cannot read '" + path + "': " + std::strerror(errno);
    return false;
  }
  auto read = [&](void* to, size_t n, uint64_t at) { return readAll(in.fd, to, n, at); };
  return add(pool, read, uint64_t(st.size), dosTime(st.mtime), name, path, progress, err, level);
}

bool ZipWriter::addData(ThreadPool& pool, const void* data, size_t size, const std::string& name,
                        const std::function<void(double)>& progress, std::string& err, int level) {
  auto read = [&](void* to, size_t n, uint64_t at) {
    std::memcpy(to, static_cast<const char*>(data) + at, n);
    return true;
  };
  return add(pool, read, size, dosTime(std::time(nullptr)), name, name, progress, err, level);
}

bool ZipWriter::add(ThreadPool& pool, const std::function<bool(void*, size_t, uint64_t)>& read, uint64_t size, uint32_t time,
                    const std::string& name, const std::string& path, const std::function<void(double)>& progress, std::string& err, int level) {
  Entry e;
  e.name = name;
  e.offset = end_;
  e.size = size;
  e.dosTime = time;
  e.stored = level == 0;
  e.big = e.size >= 0xf0000000u;  // leaves room for data that grows when compressed
  e.dataOffset = end_ + localHeader(e).size();

  const size_t blocks = std::max<size_t>(1, size_t((e.size + kBlock - 1) / kBlock));
  const size_t batch = size_t(pool.size()) * 4;
  std::vector<std::vector<unsigned char>> raw(std::min(batch, blocks)), packed(raw.size());
  std::vector<uLong> crcs(raw.size());
  std::vector<size_t> sizes(raw.size());
  uLong crc = crc32(0, nullptr, 0);
  uint64_t at = e.dataOffset;
  for (size_t first = 0; first < blocks; first += batch) {
    if (g_interrupted.load()) {
      err = "interrupted";
      return false;
    }
    const size_t n = std::min(batch, blocks - first);
    std::atomic<bool> readOk{true}, packOk{true};
    parallelFor(pool, n, 1, [&](size_t b, size_t end, int) {
      for (size_t i = b; i < end; ++i) {
        const uint64_t from = uint64_t(first + i) * kBlock;
        raw[i].resize(size_t(std::min<uint64_t>(kBlock, e.size - from)));
        if (!read(raw[i].data(), raw[i].size(), from)) {
          readOk = false;
          return;
        }
        crcs[i] = crc32(crc32(0, nullptr, 0), raw[i].data(), uInt(raw[i].size()));
        if (e.stored) packed[i].swap(raw[i]), sizes[i] = packed[i].size();
        else if (sizes[i] = raw[i].size(); !deflateBlock(raw[i].data(), raw[i].size(), first + i + 1 == blocks, level, packed[i])) packOk = false;
      }
    });
    if (!readOk || !packOk) {
      err = readOk ? "cannot compress '" + path + "'" : "cannot read '" + path + "' to the end";
      return false;
    }
    for (size_t i = 0; i < n; ++i) {
      if (!writeAll(packed[i].data(), packed[i].size(), at, err)) return false;
      at += packed[i].size();
      crc = crc32_combine(crc, crcs[i], z_off_t(sizes[i]));
    }
    if (progress) progress(double(first + n) / double(blocks));
  }
  e.crc = uint32_t(crc);
  e.packed = at - e.dataOffset;
  const std::string h = localHeader(e);
  if (!writeAll(h.data(), h.size(), e.offset, err)) return false;
  end_ = at;
  entries_.push_back(e);
  return true;
}

// Copies an entry that is compressed already, in large pieces, and notes the checksum of the copied bytes.
bool ZipWriter::addCopy(const void* packedData, uint64_t packed, uint64_t size, uint32_t crc, bool stored, const std::string& name,
                        const std::function<void(double)>& progress, std::string& err) {
  Entry e;
  e.name = name;
  e.offset = end_;
  e.size = size;
  e.packed = packed;
  e.crc = crc;
  e.stored = stored;
  e.copied = true;
  e.dosTime = dosTime(std::time(nullptr));
  e.big = e.size >= 0xf0000000u || e.packed >= 0xf0000000u;
  const std::string h = localHeader(e);
  e.dataOffset = end_ + h.size();
  const unsigned char* p = static_cast<const unsigned char*>(packedData);
  uLong c = crc32(0, nullptr, 0);
  for (uint64_t at = 0; at < packed;) {
    if (g_interrupted.load()) {
      err = "interrupted";
      return false;
    }
    const size_t n = size_t(std::min<uint64_t>(packed - at, 16 * kBlock));
    c = crc32_z(c, p + at, n);
    if (!writeAll(p + at, n, e.dataOffset + at, err)) return false;
    at += n;
    if (progress) progress(double(at) / double(packed));
  }
  e.packedCrc = uint32_t(c);
  if (!writeAll(h.data(), h.size(), e.offset, err)) return false;
  end_ = e.dataOffset + packed;
  entries_.push_back(e);
  return true;
}

// Stores a file as a link to one that is already inside.
bool ZipWriter::addLink(const std::string& name, const std::string& target, std::string& err) {
  Entry e;
  e.name = name;
  e.link = e.stored = true;
  e.offset = end_;
  e.size = e.packed = target.size();
  e.crc = uint32_t(crc32(crc32(0, nullptr, 0), reinterpret_cast<const Bytef*>(target.data()), uInt(target.size())));
  e.dosTime = dosTime(std::time(nullptr));
  const std::string h = localHeader(e);
  e.dataOffset = end_ + h.size();
  if (!writeAll(h.data(), h.size(), e.offset, err) || !writeAll(target.data(), target.size(), e.dataOffset, err))
    return false;
  end_ = e.dataOffset + target.size();
  entries_.push_back(e);
  return true;
}

void ZipWriter::removeLast() {
  end_ = entries_.back().offset;
  entries_.pop_back();
}

// Unpacks one entry from the disk again and compares it with what was put in.
bool ZipWriter::readsBack(const Entry& e) const {
  std::vector<unsigned char> in(kBlock), out(kBlock);
  const std::string want = localHeader(e);
  std::string have(want.size(), '\0');
  bool ok = readAll(fd_, have.data(), have.size(), e.offset) && have == want;
  uLong crc = crc32(0, nullptr, 0);
  if (e.copied) {
    // Its content was checked when it was packed; here only the copy counts.
    for (uint64_t left = e.packed, at = e.dataOffset; ok && left > 0 && !g_interrupted.load(std::memory_order_relaxed);) {
      const size_t n = size_t(std::min<uint64_t>(left, in.size()));
      ok = readAll(fd_, in.data(), n, at);
      crc = crc32(crc, in.data(), uInt(n));
      at += n;
      left -= n;
    }
    return ok && !g_interrupted.load() && uint32_t(crc) == e.packedCrc;
  }
  uint64_t size = 0, left = e.packed, at = e.dataOffset;
  z_stream z{};
  ok = ok && inflateInit2(&z, -15) == Z_OK;
  int r = Z_OK;
  while (ok && left > 0 && !g_interrupted.load(std::memory_order_relaxed)) {
    const size_t n = size_t(std::min<uint64_t>(left, in.size()));
    if (!readAll(fd_, in.data(), n, at)) ok = false;
    at += n;
    left -= n;
    if (e.stored) {
      crc = crc32(crc, in.data(), uInt(n));
      size += n;
      continue;
    }
    z.next_in = in.data();
    z.avail_in = uInt(n);
    do {
      z.next_out = out.data();
      z.avail_out = uInt(out.size());
      r = inflate(&z, Z_NO_FLUSH);
      if (r != Z_OK && r != Z_STREAM_END && r != Z_BUF_ERROR) ok = false;
      const size_t got = out.size() - z.avail_out;
      crc = crc32(crc, out.data(), uInt(got));
      size += got;
    } while (ok && r != Z_STREAM_END && (z.avail_in > 0 || z.avail_out == 0));
  }
  inflateEnd(&z);
  return ok && size == e.size && uint32_t(crc) == e.crc && (e.stored || r == Z_STREAM_END);
}
bool ZipWriter::checkLast(std::string& err) const {
  const bool ok = !entries_.empty() && readsBack(entries_.back());
  if (!ok) err = g_interrupted.load() ? "interrupted" : "a frame doesn't read back correctly from '" + part_ + "'";
  return ok;
}

// Reads the finished ZIP file again and compares every checksum.
bool ZipWriter::check(ThreadPool& pool, const std::function<void(double)>& progress, std::string& err) {
  std::vector<std::string> names;
  if (!zipNames(part_, names) || names.size() != entries_.size()) {
    err = "the directory of '" + part_ + "' can't be read back";
    return false;
  }
  std::atomic<size_t> done{0};
  std::atomic<int> bad{-1};
  parallelFor(
      pool, entries_.size(), 1,
      [&](size_t b, size_t end, int) {
        for (size_t i = b; i < end && bad < 0 && !g_interrupted.load(); ++i) {
          const bool ok = names[i] == entries_[i].name && readsBack(entries_[i]);
          if (g_interrupted.load()) return;
          if (!ok) bad = int(i);
          done.fetch_add(1);
        }
      },
      [&] {
        if (progress) progress(double(done.load()) / double(entries_.size()));
      });
  if (g_interrupted.load()) {
    err = "interrupted";
    return false;
  }
  if (bad >= 0) err = "'" + entries_[size_t(bad.load())].name + "' doesn't read back correctly from '" + part_ + "'";
  return bad < 0;
}

bool ZipWriter::finish(ThreadPool& pool, const std::string& finalPath, bool verify,
                       const std::function<void(double)>& progress, std::string& err) {
  const std::string d = directory();
  if (!writeAll(d.data(), d.size(), end_, err)) return false;
  // A removed last entry can leave old bytes behind the end.
  if (px::truncate(fd_, int64_t(end_ + d.size())) != 0) {
    err = "cannot finish '" + part_ + "': " + std::strerror(errno);
    return false;
  }
  if (verify && !check(pool, progress, err)) return false;
#ifdef __APPLE__
  const bool flushed = (verify && ::fcntl(fd_, F_FULLFSYNC) == 0) || px::sync(fd_) == 0;
#else
  const bool flushed = px::sync(fd_) == 0;
#endif
  if (!flushed) {
    err = "cannot save '" + part_ + "': " + std::strerror(errno);
    return false;
  }
  // Closed first: Windows doesn't rename an open file.
  px::close(fd_);
  fd_ = -1;
  end_ = 0;
  entries_.clear();
  if (px::rename(part_.c_str(), finalPath.c_str()) != 0) {
    err = "cannot rename '" + part_ + "' to '" + finalPath + "': " + std::strerror(errno);
    px::unlink(part_.c_str());
    return false;
  }
  return true;
}

// The names in a ZIP file, to see which frames are already packed.
bool zipNames(const std::string& path, std::vector<std::string>& names) {
  names.clear();
  const Fd in{px::open(path.c_str(), O_RDONLY)};
  px::Stat st;
  if (in.fd < 0 || px::fstat(in.fd, &st) != 0 || st.size < 22) return false;
  const uint64_t size = uint64_t(st.size);
  // The end record is last, before an optional comment of up to 64 KB.
  std::vector<unsigned char> tail(size_t(std::min<uint64_t>(size, 22 + 65535 + 20)));
  if (!readAll(in.fd, tail.data(), tail.size(), size - tail.size())) return false;
  size_t p = tail.size() - 22;
  while (get32(&tail[p]) != 0x06054b50) {
    if (p == 0) return false;
    --p;
  }
  uint64_t count = get16(&tail[p + 10]), len = get32(&tail[p + 12]), at = get32(&tail[p + 16]);
  if (p >= 20 && get32(&tail[p - 20]) == 0x07064b50) {
    unsigned char r[56];
    const uint64_t z = get64(&tail[p - 12]);
    if (z + sizeof r > size || !readAll(in.fd, r, sizeof r, z) || get32(r) != 0x06064b50) return false;
    count = get64(r + 32);
    len = get64(r + 40);
    at = get64(r + 48);
  }
  if (at > size || len > size - at) return false;
  std::vector<unsigned char> dir(static_cast<size_t>(len));
  if (!readAll(in.fd, dir.data(), dir.size(), at)) return false;
  size_t o = 0;
  for (uint64_t i = 0; i < count; ++i) {
    if (o + 46 > dir.size() || get32(&dir[o]) != 0x02014b50) return false;
    const size_t nameLen = get16(&dir[o + 28]), rest = get16(&dir[o + 30]) + get16(&dir[o + 32]);
    if (o + 46 + nameLen + rest > dir.size()) return false;
    names.emplace_back(reinterpret_cast<const char*>(&dir[o + 46]), nameLen);
    o += 46 + nameLen + rest;
  }
  return true;
}

}  // namespace mb
