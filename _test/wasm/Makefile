# Test Makefile for WebAssembly target (Emscripten)
#
# Requires: Emscripten SDK (source emsdk_env.sh first)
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
CODON   := /home/deli/.codon/bin/codon
CXX     := em++
CXXFLAGS := -std=c++17 -fwasm-exceptions
LDFLAGS  := -fwasm-exceptions -sALLOW_MEMORY_GROWTH=1

# Include directories
INCLUDES := -I$(CODON_ROOT) \
            -I$(CODON_ROOT)/bdwgc/include \
            -I$(CODON_ROOT)/fast_float/include

# Libraries
#   codon-light        — runtime core
#   gc                 — Boehm GC
#   cpptrace           — backtrace (limited on wasm)
#   fmt                — string formatting
# Note: libdwarf/zstd/zlib may not be needed on wasm if cpptrace
# uses a simpler backend. Adjust if link errors occur.
LIBS := -L$(BUILD_DIR) -lcodon-light \
        -L$(BUILD_DIR)/bdwgc -lgc \
        -L$(BUILD_DIR)/cpptrace -lcpptrace \
        -L$(BUILD_DIR)/fmt -lfmt

.PHONY: all clean distclean build-lib run

all: $(TEST_OUT)

# Build the codon-light library via emcmake
build-lib:
	@echo "Building codon-light (wasm)..."
	emcmake cmake -S $(CMAKE_SRC) -B $(BUILD_DIR)
	cmake --build $(BUILD_DIR)

$(BUILD_DIR)/libcodon-light.a: build-lib
	@echo "codon-light library is ready"

# Compile test.py to object file
# Note: codon must emit wasm-compatible object code.
# You may need: codon build --obj --target wasm32 $(TEST_SRC) -o $(TEST_OBJ)
$(TEST_OBJ): $(TEST_SRC)
	@echo "Compiling $(TEST_SRC) to object file..."
	$(CODON) build --obj $(TEST_SRC) -o $(TEST_OBJ)

# Link with em++
$(TEST_OUT): $(TEST_OBJ) $(BUILD_DIR)/libcodon-light.a
	@echo "Linking $(TEST_OBJ) with codon-light (wasm)..."
	$(CXX) $(CXXFLAGS) $(INCLUDES) -o $(TEST_OUT) $(TEST_OBJ) $(LIBS) $(LDFLAGS)
	@echo "Build successful: $(TEST_OUT) + test.wasm"

run: $(TEST_OUT)
	@echo "Running $(TEST_OUT) via node..."
	node $(TEST_OUT)

clean:
	rm -f $(TEST_OBJ) $(TEST_OUT) test.wasm

distclean: clean
	rm -rf $(BUILD_DIR)
