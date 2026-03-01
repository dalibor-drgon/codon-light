# Test Makefile for baremetal target (ARM Cortex-M/A, RISC-V, x86_64 embedded)
#
# Requires: Cross-compilation toolchain (e.g. arm-none-eabi-gcc)
#
# Usage:
#   make                          # build library + compile + link
#   make CROSS=riscv64-unknown-elf  # use RISC-V toolchain
#   make flash                    # flash via openocd (edit FLASH_CMD)
#   make symmap                   # generate + embed symbol map
#   make clean
#   make distclean

# --- Toolchain ---
# Set CROSS to your toolchain prefix, e.g.:
#   arm-none-eabi      (Cortex-M/A)
#   riscv64-unknown-elf (RISC-V)
#   x86_64-elf          (x86_64 embedded)
CROSS  ?= arm-none-eabi
CC      := $(CROSS)-gcc
CXX     := $(CROSS)-g++
OBJCOPY := $(CROSS)-objcopy
SIZE    := $(CROSS)-size

# Paths
CODON_ROOT     := ../..
CMAKE_SRC      := $(CODON_ROOT)/cmake/baremetal
BUILD_DIR      := $(CODON_ROOT)/build/baremetal
TEST_SRC       := ../test.py
TEST_OBJ       := test.o
TEST_OUT       := test.elf
SYMMAP_BIN     := symmap.bin
GEN_SYMMAP     := $(CODON_ROOT)/tools/gen_symmap.py

# Compiler and flags
CODON    := /home/deli/.codon/bin/codon
CXXFLAGS := -std=c++17 -fno-omit-frame-pointer -ffunction-sections -fdata-sections
LDFLAGS  := -Wl,--gc-sections -specs=nosys.specs -specs=nano.specs

# Set LIBUNWIND_ROOT if you have a pre-built LLVM libunwind for your target
# Example: LIBUNWIND_ROOT=/opt/libunwind-arm
LIBUNWIND_ROOT ?=

# Include directories
INCLUDES := -I$(CODON_ROOT) \
            -I$(CODON_ROOT)/bdwgc/include \
            -I$(CODON_ROOT)/fast_float/include

# Libraries (no cpptrace on baremetal)
LIBS := -L$(BUILD_DIR) -lcodon-light \
        -L$(BUILD_DIR)/bdwgc -lgc \
        -L$(BUILD_DIR)/fmt -lfmt \
        -lstdc++ -lm

# Add libunwind if provided
ifneq ($(LIBUNWIND_ROOT),)
  INCLUDES += -I$(LIBUNWIND_ROOT)/include
  LIBS     += -L$(LIBUNWIND_ROOT)/lib -lunwind
  CMAKE_EXTRA := -DLIBUNWIND_ROOT=$(LIBUNWIND_ROOT)
endif

# Flash command (edit for your board)
FLASH_CMD ?= openocd -f board.cfg -c "program $(TEST_OUT) verify reset exit"

.PHONY: all clean distclean build-lib flash symmap

all: $(TEST_OUT)

# Build the codon-light library with the cross toolchain
build-lib:
	@echo "Building codon-light (baremetal, $(CROSS))..."
	cmake -S $(CMAKE_SRC) -B $(BUILD_DIR) \
	    -DCMAKE_C_COMPILER=$(CC) \
	    -DCMAKE_CXX_COMPILER=$(CXX) \
	    -DCODON_BAREMETAL_ARCH=$(CROSS) \
	    $(CMAKE_EXTRA)
	cmake --build $(BUILD_DIR)

$(BUILD_DIR)/libcodon-light.a: build-lib
	@echo "codon-light library is ready"

# Compile test.py to object file
# Note: codon must emit target-compatible object code.
$(TEST_OBJ): $(TEST_SRC)
	@echo "Compiling $(TEST_SRC) to object file..."
	$(CODON) build --obj $(TEST_SRC) -o $(TEST_OBJ)

# Link
$(TEST_OUT): $(TEST_OBJ) $(BUILD_DIR)/libcodon-light.a
	@echo "Linking $(TEST_OBJ) with codon-light (baremetal)..."
	$(CXX) $(CXXFLAGS) $(INCLUDES) -o $(TEST_OUT) $(TEST_OBJ) $(LIBS) $(LDFLAGS)
	$(SIZE) $(TEST_OUT)
	@echo "Build successful: $(TEST_OUT)"

# Generate and embed symbol map for on-device backtrace symbolication
symmap: $(TEST_OUT)
	@echo "Generating symbol map..."
	python3 $(GEN_SYMMAP) $(TEST_OUT) --with-dwarf -o $(SYMMAP_BIN)
	@echo "Embedding symbol map into ELF..."
	$(OBJCOPY) --add-section .seq_symmap=$(SYMMAP_BIN) \
	           --set-section-flags .seq_symmap=alloc,readonly \
	           $(TEST_OUT)
	$(SIZE) $(TEST_OUT)
	@echo "Symbol map embedded. Set SEQ_FLAG_EMBEDDED_SYMBOLS at runtime."

# Flash to device
flash: $(TEST_OUT)
	@echo "Flashing $(TEST_OUT)..."
	$(FLASH_CMD)

clean:
	rm -f $(TEST_OBJ) $(TEST_OUT) $(SYMMAP_BIN)

distclean: clean
	rm -rf $(BUILD_DIR)
