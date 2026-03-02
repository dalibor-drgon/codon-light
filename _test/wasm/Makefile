# Test Makefile for WebAssembly target (Emscripten)
#
# Requires: Emscripten SDK (emcc must be in PATH)
#
# Usage:
#   make            # build library + compile + link test
#   make run        # build and run via node
#   make clean      # remove test artifacts
#   make distclean  # also remove build directory

# Paths
CODON_ROOT     := ../..
CMAKE_SRC      := $(CODON_ROOT)/cmake/wasm
BUILD_DIR      := $(CODON_ROOT)/build/wasm
TEST_SRC       := ../test.py
TEST_OBJ       := test.o
TEST_OUT       := test.js

# Compiler and flags
CODON    := /home/deli/.codon/bin/codon
# Node 20+ has global fetch() which confuses emscripten 3.1.5's wasm loader.
# --no-experimental-fetch disables it so the loader uses fs.readFileSync instead.
NODE     ?= $(HOME)/.nvm/versions/node/v20.20.0/bin/node --no-experimental-fetch
# Wrap em++ through a patch script to fix llvm-nm parsing bug in emscripten 3.1.5.
# Remove this wrapper when upgrading to emscripten >= 3.1.30.
CXX      := python3 emcc_nm_patch.py em++
CXXFLAGS := -std=c++17 -fexceptions
LDFLAGS  := -fexceptions -sALLOW_MEMORY_GROWTH=1 -sENVIRONMENT=node

# Include directories
INCLUDES := -I$(CODON_ROOT) \
            -I$(CODON_ROOT)/bdwgc/include \
            -I$(CODON_ROOT)/fast_float/include

# Libraries (no cpptrace on wasm)
#   codon-light — runtime core
#   gc          — Boehm GC
#   fmt         — string formatting
EMSCRIPTEN_SYSLIB := $(shell em-config CACHE)/sysroot/lib/wasm32-emscripten
LIBS := -L$(BUILD_DIR) -lcodon-light \
        -L$(BUILD_DIR)/bdwgc -lgc \
        -L$(BUILD_DIR)/fmt -lfmt \
        -L$(EMSCRIPTEN_SYSLIB) -lunwind-except

.PHONY: all clean distclean build-lib run

all: $(TEST_OUT)

# Build the codon-light library via emcmake
build-lib:
	@echo "Building codon-light (wasm)..."
	emcmake cmake -S $(CMAKE_SRC) -B $(BUILD_DIR)
	cmake --build $(BUILD_DIR)

$(BUILD_DIR)/libcodon-light.a: build-lib
	@echo "codon-light library is ready"

# Compile test.py to wasm object file
$(TEST_OBJ): $(TEST_SRC)
	@echo "Compiling $(TEST_SRC) to wasm object file..."
	$(CODON) build --obj --march=wasm32 --mcpu=generic --mattr= --disable-native $(TEST_SRC) -o $(TEST_OBJ)

# Link with em++
$(TEST_OUT): $(TEST_OBJ) $(BUILD_DIR)/libcodon-light.a
	@echo "Linking $(TEST_OBJ) with codon-light (wasm)..."
	$(CXX) $(CXXFLAGS) $(INCLUDES) -o $(TEST_OUT) $(TEST_OBJ) $(LIBS) $(LDFLAGS)
	@echo "Build successful: $(TEST_OUT) + test.wasm"

run: $(TEST_OUT)
	@echo "Running $(TEST_OUT) via node..."
	$(NODE) $(TEST_OUT)

clean:
	rm -f $(TEST_OBJ) $(TEST_OUT) test.wasm

distclean: clean
	rm -rf $(BUILD_DIR)
