// The few POSIX file calls the engine uses, with stand-ins for Windows.
#pragma once

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>

#ifndef _WIN32
#include <dirent.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#ifndef O_BINARY
#define O_BINARY 0
#endif
#else

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
//
#include <BaseTsd.h>
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
// Old names of the Windows headers that are ordinary words here.
#undef near
#undef far
#undef small
#undef NEAR
#undef FAR
#define NEAR
#define FAR

typedef SSIZE_T ssize_t;
#ifndef STDIN_FILENO
#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
#endif
#ifndef S_ISREG
#define S_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#endif
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#endif

// File calls under one name on every system. On Windows they handle UTF-8 paths and files over 2 GB.
namespace px {
// A UTF-8 path for the C++ streams.
inline std::filesystem::path pathOf(const std::string& p) { return std::filesystem::path(reinterpret_cast<const char8_t*>(p.c_str())); }
struct Stat {
  uint64_t size = 0;
  int mode = 0;
  uint64_t dev = 0, ino = 0;
  int64_t mtime = 0;
};
int open(const char* path, int flags, int mode = 0);
int close(int fd);
ssize_t read(int fd, void* p, size_t n);
ssize_t write(int fd, const void* p, size_t n);
int64_t seek(int fd, int64_t at);
FILE* openFile(const char* path, const char* mode);  // fopen
int seekFile(FILE* f, int64_t at, int from);  // fseek for files of any size
int fstat(int fd, Stat* s);
int stat(const char* path, Stat* s);
ssize_t pread(int fd, void* p, size_t n, int64_t at);
ssize_t pwrite(int fd, const void* p, size_t n, int64_t at);
int truncate(int fd, int64_t n);
int sync(int fd);
int rename(const char* from, const char* to);  // replaces an existing file
int unlink(const char* path);
int link(const char* from, const char* to);
int mkstemp(char* pattern);
struct tm localTime(time_t t);
}  // namespace px
