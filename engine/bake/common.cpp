// The shared helpers of the bake: numbers and times as text, sizes with units, memory and disk
// space.
#include "common.h"

#include "../platform/platform.h"
#include "../platform/posix.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <system_error>
#include <thread>

#ifndef _WIN32
#include <sys/resource.h>
#endif
#ifdef __APPLE__
#include <sys/clonefile.h>
#include <sys/sysctl.h>
#endif

namespace mb {

std::atomic<bool> g_interrupted{false};

double nowSeconds() {
  using clock = std::chrono::steady_clock;
  static const auto t0 = clock::now();
  return std::chrono::duration<double>(clock::now() - t0).count();
}

// printf into a string of any length.
std::string sfmt(const char* fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  va_list ap2;
  va_copy(ap2, ap);
  const int n = vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  std::string out;
  if (n < 0) {
    out.clear();
  } else if (n < int(sizeof buf)) {
    out.assign(buf, size_t(n));
  } else {
    out.resize(size_t(n) + 1);
    vsnprintf(out.data(), out.size(), fmt, ap2);
    out.resize(size_t(n));
  }
  va_end(ap2);
  return out;
}

std::string fmtBytes(double b) {
  static const char* units[] = {"B", "KB", "MB", "GB", "TB", "PB"};
  int u = 0;
  while (b >= 999.5 && u < 5) {
    b /= 1000.0;
    ++u;
  }
  if (u == 0) return sfmt("%.0f B", b);
  return sfmt(b < 9.995 ? "%.2f %s" : b < 99.95 ? "%.1f %s" : "%.0f %s", b, units[u]);
}

std::string fmtCount(double n) {
  if (n < 999.5) return sfmt("%.0f", n);
  static const char* units[] = {"", "k", "M", "B", "T"};
  int u = 0;
  while (n >= 999.5 && u < 4) {
    n /= 1000.0;
    ++u;
  }
  return sfmt(n < 9.995 ? "%.2f%s" : n < 99.95 ? "%.1f%s" : "%.0f%s", n, units[u]);
}

std::string fmtDuration(double s) {
  if (!std::isfinite(s) || s < 0) return "--:--";
  if (s < 1) return sfmt("%.2fs", s);
  if (s < 60) return sfmt("%.1fs", s);
  const long t = lround(s);
  const long h = t / 3600, m = (t / 60) % 60, sec = t % 60;
  if (h > 0) return sfmt("%ld:%02ld:%02ld", h, m, sec);
  return sfmt("%ld:%02ld", m, sec);
}

std::string fmtNum(double v, int maxDecimals) {
  std::string s = sfmt("%.*f", maxDecimals, v);
  if (s.find('.') != std::string::npos) {
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
  }
  if (s == "-0") s = "0";
  return s;
}

namespace {

// Linux: CPU name from the "model name" line of /proc/cpuinfo (x86), or the
// "Model"/"Hardware" line on some ARM boards.
[[maybe_unused]] std::string cpuNameFromProc(const char* path) {
  std::FILE* f = std::fopen(path, "r");
  if (!f) return {};
  char line[512];
  std::string name;
  while (std::fgets(line, sizeof line, f)) {
    const char* colon = std::strchr(line, ':');
    if (!colon) continue;
    std::string key(line, size_t(colon - line));
    while (!key.empty() && std::isspace(static_cast<unsigned char>(key.back()))) key.pop_back();
    if (key == "model name" || key == "Model" || (key == "Hardware" && name.empty())) {
      name = colon + 1;
      while (!name.empty() && std::isspace(static_cast<unsigned char>(name.front()))) name.erase(0, 1);
      while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back()))) name.pop_back();
      if (key == "model name") break;
    }
  }
  std::fclose(f);
  return name;
}

}  // namespace

// The computer's name, processor and memory, for the first lines of a bake.
SystemInfo querySystem() {
  SystemInfo info;
  info.logicalCores = int(std::max(1u, std::thread::hardware_concurrency()));
#ifdef __APPLE__
  char buf[256];
  size_t len = sizeof buf;
  if (sysctlbyname("machdep.cpu.brand_string", buf, &len, nullptr, 0) == 0) info.cpu.assign(buf, strnlen(buf, len));
  int v = 0;
  len = sizeof v;
  if (sysctlbyname("hw.logicalcpu", &v, &len, nullptr, 0) == 0 && v > 0) info.logicalCores = v;
  len = sizeof v;
  if (sysctlbyname("hw.perflevel0.physicalcpu", &v, &len, nullptr, 0) == 0) info.perfCores = v;
  len = sizeof v;
  if (sysctlbyname("hw.perflevel1.physicalcpu", &v, &len, nullptr, 0) == 0) info.effCores = v;
  uint64_t mem = 0;
  len = sizeof mem;
  if (sysctlbyname("hw.memsize", &mem, &len, nullptr, 0) == 0) info.ramBytes = mem;
#elif defined(_WIN32)
  info.cpu = qv::env("PROCESSOR_IDENTIFIER");
  info.ramBytes = qv::totalMemory();
#else
  info.cpu = cpuNameFromProc("/proc/cpuinfo");
  info.ramBytes = qv::totalMemory();
#endif
  if (info.cpu.empty()) info.cpu = "unknown CPU";
  return info;
}

uint64_t currentMemoryBytes() { return qv::processMemory(); }

uint64_t peakMemoryBytes() {
#ifdef _WIN32
  return qv::processMemory();
#else
  struct rusage ru {};
  getrusage(RUSAGE_SELF, &ru);
#ifdef __APPLE__
  return uint64_t(ru.ru_maxrss);  // bytes on macOS
#else
  return uint64_t(ru.ru_maxrss) * 1024;  // KB on Linux
#endif
#endif
}

std::string trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return s.substr(a, b - a);
}

std::string toLower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string normalizeKey(std::string s) {
  s = toLower(trim(s));
  for (char& c : s)
    if (c == '-') c = '_';
  return s;
}

std::string unquote(const std::string& s) {
  std::string t = trim(s);
  if (t.size() >= 2 && ((t.front() == '"' && t.back() == '"') || (t.front() == '\'' && t.back() == '\'')))
    return t.substr(1, t.size() - 2);
  return t;
}

// Splits at any of the separators and leaves out empty parts.
std::vector<std::string> splitList(const std::string& s, const char* seps) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : s) {
    if (std::strchr(seps, c)) {
      if (!trim(cur).empty()) out.push_back(trim(cur));
      cur.clear();
    } else {
      cur.push_back(c);
    }
  }
  if (!trim(cur).empty()) out.push_back(trim(cur));
  return out;
}

bool parseNumber(const std::string& s, double& out) {
  const std::string t = trim(s);
  if (t.empty()) return false;
  char* end = nullptr;
  errno = 0;
  const double v = std::strtod(t.c_str(), &end);
  if (errno != 0 || end != t.c_str() + t.size() || !std::isfinite(v)) return false;
  out = v;
  return true;
}

bool parseInteger(const std::string& s, long long& out) {
  double v;
  if (!parseNumber(s, v)) return false;
  if (std::fabs(v - std::round(v)) > 1e-9 || std::fabs(v) > 9e15) return false;
  out = static_cast<long long>(std::llround(v));
  return true;
}

bool parseBoolean(const std::string& s, bool& out) {
  const std::string t = toLower(trim(s));
  if (t == "on" || t == "true" || t == "yes" || t == "1" || t == "y") {
    out = true;
    return true;
  }
  if (t == "off" || t == "false" || t == "no" || t == "0" || t == "n") {
    out = false;
    return true;
  }
  return false;
}

bool fileExists(const std::string& path) {
  px::Stat st;
  return px::stat(path.c_str(), &st) == 0 && S_ISREG(st.mode);
}

// Compares two files byte by byte.
bool sameContents(const std::string& a, const std::string& b) {
  px::Stat sa, sb;
  if (px::stat(a.c_str(), &sa) != 0 || px::stat(b.c_str(), &sb) != 0 || sa.size != sb.size) return false;
  if (sa.dev == sb.dev && sa.ino == sb.ino) return true;
  std::FILE* fa = px::openFile(a.c_str(), "rb");
  std::FILE* fb = px::openFile(b.c_str(), "rb");
  bool same = fa && fb;
  std::vector<char> ba(1 << 20), bb(1 << 20);
  while (same) {
    const size_t na = std::fread(ba.data(), 1, ba.size(), fa), nb = std::fread(bb.data(), 1, bb.size(), fb);
    same = na == nb && std::memcmp(ba.data(), bb.data(), na) == 0 && !std::ferror(fa) && !std::ferror(fb);
    if (na < ba.size()) break;
  }
  if (fa) std::fclose(fa);
  if (fb) std::fclose(fb);
  return same;
}

double freeDiskBytes(const std::string& path) {
  // The output folder may not exist yet: ask about the nearest folder that does.
  for (std::string dir = dirName(path);; dir = dirName(dir)) {
    std::error_code ec;
    const auto v = std::filesystem::space(std::filesystem::path(reinterpret_cast<const char8_t*>(dir.c_str())), ec);
    if (!ec) return double(v.available);
    if (dir == "." || dir == dirName(dir)) return -1;
  }
}

// Makes the same file appear under a second name: as a clone, a hard link, or at worst a copy.
LinkKind linkOrCopyFile(const std::string& from, const std::string& to, std::string& err) {
  const std::string tmp = to + ".part";
  px::unlink(tmp.c_str());
  LinkKind kind = LinkKind::Failed;
#ifdef __APPLE__
  if (::clonefile(from.c_str(), tmp.c_str(), 0) == 0) kind = LinkKind::Linked;
#endif
  if (kind == LinkKind::Failed && px::link(from.c_str(), tmp.c_str()) == 0) kind = LinkKind::Linked;
  if (kind == LinkKind::Failed) {
    std::error_code ec;
    if (std::filesystem::copy_file(from, tmp, ec)) kind = LinkKind::Copied;
    else err = "cannot copy '" + from + "' to '" + tmp + "': " + ec.message();
  }
  if (kind != LinkKind::Failed && px::rename(tmp.c_str(), to.c_str()) != 0) {
    err = "cannot rename '" + tmp + "' to '" + to + "': " + std::strerror(errno);
    kind = LinkKind::Failed;
  }
  px::unlink(tmp.c_str());  // leftover of a failed copy, or of renaming onto the same file
  return kind;
}

std::string dirName(const std::string& path) { return qv::parentPath(path); }
std::string baseName(const std::string& path) { return qv::fileName(path); }

bool ensureParentDir(const std::string& path, std::string& err) {
  const std::string dir = dirName(path);
  if (dir == "." || qv::makeDirs(dir)) return true;
  err = "cannot create directory '" + dir + "'";
  return false;
}

}  // namespace mb
