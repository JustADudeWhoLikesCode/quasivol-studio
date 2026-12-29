# Builds QuasiVol Studio on macOS and Linux with Clang and zlib.
#   make            the engine (build/quasivol)
#   make app        the Mac app or the Linux folder, in dist/
#   make installer  files to share: a .dmg for every Mac; an AppImage and a .deb on Linux
#   make test       the checks in tests/
# Windows: see build.ps1 and CMakeLists.txt.

CXX := $(shell command -v clang++ || echo clang++)
SYSTEM := $(shell uname -s)
B := build
# Release builds run on every computer of their kind. NATIVE=1 tunes for this one.
ARCH := $(shell uname -m)
OTHER := $(if $(filter arm64,$(ARCH)),x86_64,arm64)
ifeq ($(NATIVE),1)
  TUNE := -march=native
  ifeq ($(ARCH),arm64)
    TUNE := -mcpu=native
  endif
else ifeq ($(ARCH),x86_64)
  TUNE := -march=x86-64-v3
endif
FLAGS := -std=c++20 -O3 -DNDEBUG $(TUNE) -fno-math-errno -ffp-contract=fast -Wall -Wextra -Wno-unused-parameter -MMD -MP
LINK := -lz -lpthread
# STATIC=1 puts the libraries of the compiler and zlib into the program, so that it needs only glibc (Linux).
ifeq ($(STATIC),1)
  LINK := -static-libstdc++ -static-libgcc -l:libz.a -lpthread
endif
SRC := $(wildcard engine/*.cpp engine/*/*.cpp)
ifeq ($(SYSTEM),Darwin)
  FLAGS += -mmacosx-version-min=13.3
  SRC += $(wildcard engine/*/*.mm)
  LINK += -framework Accelerate -framework Foundation -framework Metal -framework CoreGraphics -framework ImageIO -framework IOKit -framework AVFoundation -framework CoreMedia -framework CoreVideo
else
  LINK += -ldl
  # Runs on older Linux systems than the one it was built on (see the file).
  FLAGS += -include engine/platform/glibc_compat.h
endif
OBJ := $(patsubst engine/%,$(B)/obj/%.o,$(SRC))

$(B)/quasivol: $(OBJ)
	$(CXX) $(FLAGS) -o $@ $^ $(LINK)

$(B)/obj/%.cpp.o: engine/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(FLAGS) -c -o $@ $<
$(B)/obj/%.mm.o: engine/%.mm
	@mkdir -p $(dir $@)
	$(CXX) $(FLAGS) -fobjc-arc -c -o $@ $<

app: $(B)/quasivol
	bash tools/package.sh
# The Mac app for both kinds of Macs, in a disk image.
installer: $(B)/quasivol
ifeq ($(SYSTEM),Darwin)
	$(MAKE) B=build/other ARCH=$(OTHER) CXX="$(CXX) -arch $(OTHER)" build/other/quasivol
	UNIVERSAL=build/other/quasivol bash tools/package.sh
	bash tools/dmg.sh
else
	bash tools/package.sh
	bash tools/linux_apps.sh
endif
test: $(B)/quasivol
	python3 tests/run.py
clean:
	rm -rf $(B) dist
.PHONY: app installer test clean
-include $(OBJ:.o=.d)
