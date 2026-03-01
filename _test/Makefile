# Makefile for compiling test.py with codon-light library

# Paths
CODON_LIGHT_BUILD := ../build
CODON_LIGHT_LIB := $(CODON_LIGHT_BUILD)/libcodon-light.a
TEST_SRC := test.py
TEST_OBJ := test.o
TEST_OUT := test.exe

# Compiler and flags
CODON := /home/deli/.codon/bin/codon
CXX := g++
CXXFLAGS := -std=c++17 -fno-pie
LDFLAGS := -pthread -no-pie

# Include directories
INCLUDES := -I../bdwgc/include \
            -I../fast_float/include

# Libraries to link - all dependencies are embedded in codon-light static library
LIBS := -L$(CODON_LIGHT_BUILD) -lcodon-light \
        -L$(CODON_LIGHT_BUILD)/bdwgc -lgc \
        -L$(CODON_LIGHT_BUILD)/cpptrace -lcpptrace \
        -L$(CODON_LIGHT_BUILD)/_deps/libdwarf-build/src/lib/libdwarf -ldwarf \
        -L$(CODON_LIGHT_BUILD)/_deps/zstd-build/lib -lzstd \
        -L$(CODON_LIGHT_BUILD)/_deps/fmt-build -lfmt \
        -lz -ldl -lm -pthread -lstdc++

.PHONY: all clean build-lib

all: $(TEST_OUT)

# Build the codon-light library if it doesn't exist
build-lib:
	@echo "Building codon-light library..."
	cd .. && cmake -B build && cmake --build build

$(CODON_LIGHT_LIB): build-lib
	@echo "codon-light library is ready"

# Compile Python to object file
$(TEST_OBJ): $(TEST_SRC)
	@echo "Compiling $(TEST_SRC) to object file..."
	$(CODON) build --obj $(TEST_SRC) -o $(TEST_OBJ)

# Link object file with codon-light library
$(TEST_OUT): $(TEST_OBJ) $(CODON_LIGHT_LIB)
	@echo "Linking $(TEST_OBJ) with codon-light library..."
	$(CXX) $(CXXFLAGS) $(INCLUDES) -o $(TEST_OUT) $(TEST_OBJ) $(LIBS) $(LDFLAGS)
	@echo "Build successful! Executable: $(TEST_OUT)"

# Run the executable
run: $(TEST_OUT)
	@echo "Running $(TEST_OUT)..."
	./$(TEST_OUT)

# Clean up
clean:
	@echo "Cleaning up..."
	rm -f $(TEST_OBJ) $(TEST_OUT)

# Deep clean (also removes build directory)
distclean: clean
	rm -rf $(CODON_LIGHT_BUILD)

.PHONY: run
