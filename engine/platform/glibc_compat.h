// Linux: included first in every file (see the Makefile), so that a build with glibc 2.38 or newer runs on older
// systems down to Ubuntu 22.04. glibc 2.38 made new versions of fmod and fmodf; this binds them to the old
// ones, which every x86-64 glibc has. glibc_compat.cpp does the same for strtol and its relatives.
#pragma once
#if defined(__linux__) && defined(__x86_64__)
#include <features.h>
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 38))
__asm__(".symver fmod, fmod@GLIBC_2.2.5");
__asm__(".symver fmodf, fmodf@GLIBC_2.2.5");
#endif
#endif
