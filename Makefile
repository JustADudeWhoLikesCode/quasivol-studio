# Builds QuasiVol Studio on macOS and Linux with Clang and zlib.
#   make            the engine (build/quasivol)
#   make app        the Mac app or the Linux folder, in dist/
#   make test       the checks in tests/
# Windows: see build.ps1 and CMakeLists.txt.

CXX := $(shell command -v clang++ || echo clang++)
SYSTEM := $(shell uname -s)
B := build
# Release builds run on every computer of their kind. NATIVE=1 tunes for this one.
ARCH := $(shell uname -m)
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
SRC := $(wildcard engine/*.cpp engine/*/*.cpp)
ifeq ($(SYSTEM),Darwin)
  FLAGS += -mmacosx-version-min=13.3
  SRC += $(wildcard engine/*/*.mm)
  LINK += -framework Accelerate -framework Foundation -framework Metal -framework CoreGraphics -framework ImageIO -framework IOKit -framework AVFoundation -framework CoreMedia -framework CoreVideo
else
  LINK += -ldl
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
test: $(B)/quasivol
	python3 tests/run.py
clean:
	rm -rf $(B) dist
.PHONY: app test clean
-include $(OBJ:.o=.d)
