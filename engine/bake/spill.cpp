// Keeps finished data in memory up to a limit, then moves it to a temporary file that removes
// itself.
#include "spill.h"

#include "../platform/posix.h"

#include <cerrno>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <utility>

namespace mb {

SpillStream::~SpillStream() { release(); }

SpillStream::SpillStream(SpillStream&& o) noexcept { *this = std::move(o); }

// Takes over the memory and the file of another stream.
SpillStream& SpillStream::operator=(SpillStream&& o) noexcept {
  if (this != &o) {
    release();
    countOnly_ = o.countOnly_;
    cap_ = o.cap_;
    dir_ = std::move(o.dir_);
    prefix_ = std::move(o.prefix_);
    path_ = std::move(o.path_);
    fd_ = o.fd_;
    chunks_ = std::move(o.chunks_);
    memBytes_ = o.memBytes_;
    total_ = o.total_;
    onDisk_ = o.onDisk_;
    failed_ = o.failed_;
    err_ = std::move(o.err_);
    o.fd_ = -1;
    o.path_.clear();
    o.total_ = o.onDisk_ = o.memBytes_ = 0;
  }
  return *this;
}

void SpillStream::configure(bool countOnly, uint64_t memoryCap, const std::string& dir, const std::string& prefix) {
  release();
  countOnly_ = countOnly;
  cap_ = memoryCap;
  dir_ = dir.empty() ? "." : dir;
  prefix_ = prefix;
  total_ = onDisk_ = 0;
  failed_ = false;
  err_.clear();
}

// Memory is full: everything so far goes into the temporary file.
bool SpillStream::flushToDisk() {
  if (fd_ < 0) {
    std::string tmpl = dir_ + "/." + prefix_ + ".spill.XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    fd_ = px::mkstemp(buf.data());
    if (fd_ < 0) {
      failed_ = true;
      err_ = "cannot create temp file in '" + dir_ + "': " + std::strerror(errno);
      return false;
    }
    path_ = buf.data();
  }
  for (size_t c = 0; c < chunks_.size(); ++c) {
    const size_t len = size_t(std::min<uint64_t>(kChunk, memBytes_ - uint64_t(c) * kChunk));
    size_t done = 0;
    while (done < len) {
      const ssize_t w = px::write(fd_, chunks_[c].get() + done, len - done);
      if (w < 0) {
        if (errno == EINTR) continue;
        failed_ = true;
        err_ = std::string("writing temp file failed: ") + std::strerror(errno);
        return false;
      }
      done += size_t(w);
    }
  }
  onDisk_ += memBytes_;
  chunks_.clear();
  memBytes_ = 0;
  return true;
}

// Adds bytes, in memory as long as there is room.
bool SpillStream::append(const uint8_t* data, size_t n) {
  total_ += n;
  if (countOnly_ || failed_) return !failed_;
  if (cap_ > 0 && memBytes_ + n > cap_ && memBytes_ > 0) {
    if (!flushToDisk()) return false;
  }
  while (n > 0) {
    const size_t used = size_t(memBytes_ - uint64_t(chunks_.size() - (chunks_.empty() ? 0 : 1)) * kChunk);
    if (chunks_.empty() || used == kChunk) {
      chunks_.emplace_back(new uint8_t[kChunk]);  // uninitialised: every byte is written before it is read
      continue;
    }
    const size_t take = std::min(n, kChunk - used);
    std::memcpy(chunks_.back().get() + used, data, take);
    memBytes_ += take;
    data += take;
    n -= take;
  }
  return true;
}

// Hands out everything in order: first the file, then what is still in memory.
bool SpillStream::copyTo(const std::function<bool(const void*, size_t)>& out, std::string& err) {
  if (failed_) {
    err = err_;
    return false;
  }
  if (fd_ >= 0 && onDisk_ > 0) {
    if (px::seek(fd_, 0) < 0) {
      err = std::string("seek in temp file failed: ") + std::strerror(errno);
      return false;
    }
    std::vector<uint8_t> buf(4u << 20);
    uint64_t left = onDisk_;
    while (left > 0) {
      const ssize_t r = px::read(fd_, buf.data(), size_t(std::min<uint64_t>(left, buf.size())));
      if (r < 0) {
        if (errno == EINTR) continue;
        err = std::string("reading temp file failed: ") + std::strerror(errno);
        return false;
      }
      if (r == 0) {
        err = "temp file ended early";
        return false;
      }
      if (!out(buf.data(), size_t(r))) {
        err = std::string("write failed: ") + std::strerror(errno);
        return false;
      }
      left -= uint64_t(r);
    }
  }
  for (size_t c = 0; c < chunks_.size(); ++c) {
    const size_t len = size_t(std::min<uint64_t>(kChunk, memBytes_ - uint64_t(c) * kChunk));
    if (!out(chunks_[c].get(), len)) {
      err = std::string("write failed: ") + std::strerror(errno);
      return false;
    }
  }
  return true;
}

bool SpillStream::Reader::read(uint8_t* to, size_t n, std::string& err) {
  while (n > 0) {
    if (at_ < s_.onDisk_) {
      if (used_ == part_.size()) {
        if (at_ == 0 && px::seek(s_.fd_, 0) < 0) return err = std::string("seek in temp file failed: ") + std::strerror(errno), false;
        part_.resize(size_t(std::min<uint64_t>(4u << 20, s_.onDisk_ - at_)));
        used_ = 0;
        for (size_t have = 0; have < part_.size();) {
          const ssize_t r = px::read(s_.fd_, part_.data() + have, part_.size() - have);
          if (r < 0 && errno == EINTR) continue;
          if (r <= 0) return err = r < 0 ? std::string("reading temp file failed: ") + std::strerror(errno) : "temp file ended early", false;
          have += size_t(r);
        }
      }
      const size_t take = std::min(n, part_.size() - used_);
      std::memcpy(to, part_.data() + used_, take);
      used_ += take, at_ += take, to += take, n -= take;
      continue;
    }
    const uint64_t i = at_ - s_.onDisk_;
    if (i >= s_.memBytes_) return err = "the blocks of the volume end early", false;
    const size_t in = size_t(i % kChunk), take = size_t(std::min<uint64_t>({uint64_t(n), uint64_t(kChunk - in), s_.memBytes_ - i}));
    std::memcpy(to, s_.chunks_[size_t(i / kChunk)].get() + in, take);
    at_ += take, to += take, n -= take;
  }
  return true;
}

void SpillStream::release() {
  if (fd_ >= 0) {
    px::close(fd_);
    fd_ = -1;
  }
  if (!path_.empty()) {
    px::unlink(path_.c_str());
    path_.clear();
  }
  std::vector<std::unique_ptr<uint8_t[]>>().swap(chunks_);
  memBytes_ = 0;
}

}  // namespace mb
