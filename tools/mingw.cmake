# Builds the Windows program on Linux, with Clang and the MinGW-w64 libraries, to test it with Wine
# without a Windows computer (tools/windows_on_linux.sh). The real release is built on Windows (build.ps1).
#   sudo apt install clang lld mingw-w64 cmake ninja-build wine
#   cmake -S . -B build/mingw -G Ninja -DCMAKE_TOOLCHAIN_FILE=tools/mingw.cmake
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(QV_TRIPLE x86_64-w64-mingw32)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_C_COMPILER_TARGET ${QV_TRIPLE})
set(CMAKE_CXX_COMPILER_TARGET ${QV_TRIPLE})
set(CMAKE_RC_COMPILER ${QV_TRIPLE}-windres)
# The posix variant of MinGW's libraries has every part of std::thread.
set(CMAKE_C_FLAGS_INIT "--gcc-install-dir=/usr/lib/gcc/${QV_TRIPLE}/13-posix")
set(CMAKE_CXX_FLAGS_INIT "--gcc-install-dir=/usr/lib/gcc/${QV_TRIPLE}/13-posix")
# lld under any of its names (Ubuntu calls it ld.lld-18).
find_program(QV_LLD NAMES ld.lld ld.lld-20 ld.lld-19 ld.lld-18 ld.lld-17 REQUIRED)
set(CMAKE_EXE_LINKER_FLAGS_INIT "--ld-path=${QV_LLD} -static")
set(CMAKE_FIND_ROOT_PATH /usr/${QV_TRIPLE})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
