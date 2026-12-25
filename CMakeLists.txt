# The same program as the Makefile builds; needed on Windows, and works everywhere.
#   cmake -S . -B build/cmake -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release
#   cmake --build build/cmake
cmake_minimum_required(VERSION 3.21)
project(QuasiVolStudio LANGUAGES C CXX)
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "QuasiVol Studio needs Clang: add -DCMAKE_CXX_COMPILER=clang++")
endif()
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
option(NATIVE "Tune for this computer only" OFF)

# Windows: Microsoft's libraries go into the program, as not every computer has them.
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)

find_package(Threads REQUIRED)
find_package(ZLIB)
if(NOT ZLIB_FOUND)
  # Windows has no zlib of its own. This is the only thing the build ever downloads.
  include(FetchContent)
  set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(zlib URL https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz
    URL_HASH SHA256=9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23)
  set(CMAKE_POLICY_VERSION_MINIMUM 3.5)  # zlib 1.3.1 names an older one than CMake 4 accepts
  FetchContent_MakeAvailable(zlib)
  target_include_directories(zlibstatic INTERFACE ${zlib_SOURCE_DIR} ${zlib_BINARY_DIR})
  add_library(ZLIB::ZLIB ALIAS zlibstatic)
endif()

file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS engine/*.cpp)
if(APPLE)
  enable_language(OBJCXX)
  file(GLOB_RECURSE MAC_SOURCES CONFIGURE_DEPENDS engine/*.mm)
  list(APPEND SOURCES ${MAC_SOURCES})
endif()
add_executable(quasivol ${SOURCES})
target_include_directories(quasivol PRIVATE engine)
target_compile_features(quasivol PRIVATE cxx_std_20)
target_compile_options(quasivol PRIVATE -O3 -fno-math-errno -ffp-contract=fast -Wall -Wextra -Wno-unused-parameter)
if(NATIVE)
  target_compile_options(quasivol PRIVATE -march=native)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
  target_compile_options(quasivol PRIVATE -march=x86-64-v3)
endif()
target_link_libraries(quasivol PRIVATE ZLIB::ZLIB Threads::Threads ${CMAKE_DL_LIBS})
if(APPLE)
  target_compile_options(quasivol PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
  foreach(f Accelerate Foundation Metal CoreGraphics ImageIO IOKit AVFoundation CoreMedia CoreVideo)
    target_link_libraries(quasivol PRIVATE "-framework ${f}")
  endforeach()
elseif(WIN32)
  enable_language(RC)
  target_sources(quasivol PRIVATE app/windows/quasivol.rc)
  target_compile_definitions(quasivol PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE _ENABLE_EXTENDED_ALIGNED_STORAGE _USE_MATH_DEFINES NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(quasivol PRIVATE ws2_32 shell32 ole32 psapi advapi32 user32 dbghelp)
  # As much stack as on the other systems; 1 MB is the default here.
  target_link_options(quasivol PRIVATE "LINKER:/STACK:8388608")
  # Names and lines for the report of a crash; they are in a file of their own (.pdb).
  target_compile_options(quasivol PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-gline-tables-only> $<$<COMPILE_LANGUAGE:CXX>:-gcodeview>)
  target_link_options(quasivol PRIVATE -g)
  # Starts quasivol.exe without a console window.
  add_executable(launcher WIN32 app/windows/launcher.cpp app/windows/quasivol.rc)
  set_target_properties(launcher PROPERTIES OUTPUT_NAME "QuasiVol Studio")
  target_compile_features(launcher PRIVATE cxx_std_20)
  target_compile_definitions(launcher PRIVATE UNICODE _UNICODE)
  # The start of the setup program; build.ps1 adds the app to it.
  file(STRINGS engine/version.h QV_VERSION REGEX "kVersion = ")
  string(REGEX REPLACE ".*\"(.*)\".*" "\\1" QV_VERSION "${QV_VERSION}")
  add_executable(setup WIN32 app/windows/setup.cpp app/windows/quasivol.rc app/windows/setup.manifest)
  target_compile_features(setup PRIVATE cxx_std_20)
  target_compile_definitions(setup PRIVATE UNICODE _UNICODE NOMINMAX "QV_VERSION=L\"${QV_VERSION}\"")
endif()
