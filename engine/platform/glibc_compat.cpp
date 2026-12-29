// Linux: lets a program built with glibc 2.38 or newer run on older systems down to Ubuntu 22.04 (glibc 2.35).
//
// From 2.38 on, glibc's headers turn strtol, sscanf and their relatives into new functions that only it has
// (__isoc23_strtol, ...). Here those names lead to the old functions. The C++ library that STATIC=1 puts
// into the program asks for arc4random, which glibc has since 2.36; it is made here from getrandom (2.25).
// fmod is in glibc_compat.h. Nothing changes for a build on an older system, where all of this is left out.
#if defined(__linux__) && defined(__x86_64__) && defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 38))

#include <sys/random.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <ctime>

extern "C" {
// The versions that every x86-64 glibc has.
long qv_strtol(const char*, char**, int);
long long qv_strtoll(const char*, char**, int);
unsigned long qv_strtoul(const char*, char**, int);
unsigned long long qv_strtoull(const char*, char**, int);
int qv_vsscanf(const char*, const char*, va_list);
int qv_vfscanf(FILE*, const char*, va_list);
__asm__(".symver qv_strtol, strtol@GLIBC_2.2.5");
__asm__(".symver qv_strtoll, strtoll@GLIBC_2.2.5");
__asm__(".symver qv_strtoul, strtoul@GLIBC_2.2.5");
__asm__(".symver qv_strtoull, strtoull@GLIBC_2.2.5");
__asm__(".symver qv_vsscanf, vsscanf@GLIBC_2.2.5");
__asm__(".symver qv_vfscanf, vfscanf@GLIBC_2.2.5");

long __isoc23_strtol(const char* s, char** end, int base) { return qv_strtol(s, end, base); }
long long __isoc23_strtoll(const char* s, char** end, int base) { return qv_strtoll(s, end, base); }
unsigned long __isoc23_strtoul(const char* s, char** end, int base) { return qv_strtoul(s, end, base); }
unsigned long long __isoc23_strtoull(const char* s, char** end, int base) { return qv_strtoull(s, end, base); }
int __isoc23_vsscanf(const char* s, const char* format, va_list a) { return qv_vsscanf(s, format, a); }
int __isoc23_sscanf(const char* s, const char* format, ...) {
  va_list a;
  va_start(a, format);
  const int n = qv_vsscanf(s, format, a);
  va_end(a);
  return n;
}
uint32_t arc4random(void) {
  uint32_t v = 0;
  if (getrandom(&v, sizeof v, 0) == ssize_t(sizeof v)) return v;
  timespec t{};  // without getrandom (very old kernels): not secret, but different every time
  clock_gettime(CLOCK_REALTIME, &t);
  return uint32_t(t.tv_nsec) ^ uint32_t(t.tv_sec) * 2654435761u;
}

int __isoc23_vfscanf(FILE* f, const char* format, va_list a) { return qv_vfscanf(f, format, a); }
int __isoc23_fscanf(FILE* f, const char* format, ...) {
  va_list a;
  va_start(a, format);
  const int n = qv_vfscanf(f, format, a);
  va_end(a);
  return n;
}
}

#endif
