// Shared helpers: formatting, system queries, string parsing.
#pragma once

#include "../version.h"
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace mb {

using qv::kVersion;

// Set by the SIGINT handler; every long loop checks it so Ctrl-C stops cleanly.
extern std::atomic<bool> g_interrupted;

double nowSeconds();

std::string sfmt(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
std::string fmtBytes(double bytes);     // decimal units, like Finder: 1 MB = 1e6 B
std::string fmtCount(double n);         // 1.23k, 4.5M, 2.1B
std::string fmtDuration(double seconds);
std::string fmtNum(double v, int maxDecimals = 4);  // trims trailing zeros

struct SystemInfo {
  std::string cpu;
  int logicalCores = 1;
  int perfCores = 0;
  int effCores = 0;
  uint64_t ramBytes = 0;
};
SystemInfo querySystem();
uint64_t currentMemoryBytes();  // physical footprint of this process
uint64_t peakMemoryBytes();     // peak resident size of this process

std::string trim(const std::string& s);
std::string toLower(std::string s);
std::string normalizeKey(std::string s);  // lower-case, '-' -> '_'
std::string unquote(const std::string& s);
std::vector<std::string> splitList(const std::string& s, const char* seps);
bool parseNumber(const std::string& s, double& out);
bool parseInteger(const std::string& s, long long& out);
bool parseBoolean(const std::string& s, bool& out);

bool fileExists(const std::string& path);
bool sameContents(const std::string& a, const std::string& b);
double freeDiskBytes(const std::string& path);  // on the disk `path` is or will be on; < 0 if unknown
bool ensureParentDir(const std::string& path, std::string& err);
std::string dirName(const std::string& path);
// Makes `to` the same file as `from` without copying its data where the disk can
// (a clone on APFS, else a hard link); falls back to a real copy.
enum class LinkKind { Failed, Linked, Copied };
LinkKind linkOrCopyFile(const std::string& from, const std::string& to, std::string& err);
std::string baseName(const std::string& path);

}  // namespace mb
