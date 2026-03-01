# Test Makefile for desktop target (Linux/macOS/Windows)
#
# Usage:
#   make            # build library + compile + link test
#   make run        # build and run
#   make clean      # remove test artifacts
#   make distclean  # also remove build directory

# Paths
CODON_ROOT     := ../..
CMAKE_SRC      := $(CODON_ROOT)/cmake/desktop
BUILD_DIR      := $(CODON_ROOT)/build/desktop
TEST_SRC       := ../test.py
TEST_OBJ       := test.o
TEST_OUT       := test.exe

# Compiler and flags
CODON   := /home/deli/.codon/bin/codon
CXX     := g++
CXXFLAGS := -std=c++17 -fno-pie
LDFLAGS  := -pthread -no-pie

# Include directories
INCLUDES := -I$(CODON_ROOT) \
            -I$(CODON_ROOT)/bdwgc/include \
            -I$(CODON_ROOT)/fast_float/include

# Libraries
#   codon-light        — runtime core
#   gc                 — Boehm GC
#   cpptrace           — backtrace capture + symbolication
#   dwarf + zstd + z   — cpptrace transitive deps (DWARF parsing, compression)
#   fmt                — string formatting
LIBS := -L$(BUILD_DIR) -lcodon-light \
        -L$(BUILD_DIR)/bdwgc -lgc \
        -L$(BUILD_DIR)/cpptrace -lcpptrace \
        -L$(BUILD_DIR)/_deps/libdwarf-build/src/lib/libdwarf -ldwarf \
        -L$(BUILD_DIR)/_deps/zstd-build/lib -lzstd \
        -L$(BUILD_DIR)/fmt -lfmt \
        -lz -ldl -lm -pthread -lstdc++

.PHONY: all clean distclean build-lib run

all: $(TEST_OUT)

# Build the codon-light library
build-lib:
	@echo "Building codon-light (desktop)..."
	cmake -S $(CMAKE_SRC) -B $(BUILD_DIR)
	cmake --build $(BUILD_DIR)

$(BUILD_DIR)/libcodon-light.a: build-lib
	@echo "codon-light library is ready"

# Compile test.py to object file
$(TEST_OBJ): $(TEST_SRC)
	@echo "Compiling $(TEST_SRC) to object file..."
	$(CODON) build --obj $(TEST_SRC) -o $(TEST_OBJ)

# Link
$(TEST_OUT): $(TEST_OBJ) $(BUILD_DIR)/libcodon-light.a
	@echo "Linking $(TEST_OBJ) with codon-light (desktop)..."
	$(CXX) $(CXXFLAGS) $(INCLUDES) -o $(TEST_OUT) $(TEST_OBJ) $(LIBS) $(LDFLAGS)
	@echo "Build successful: $(TEST_OUT)"

run: $(TEST_OUT)
	@echo "Running $(TEST_OUT)..."
	./$(TEST_OUT)

clean:
	rm -f $(TEST_OBJ) $(TEST_OUT)

distclean: clean
	rm -rf $(BUILD_DIR)
