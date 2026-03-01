# codon-light Usage Guide

Build and link instructions for each supported target cluster.

---

## Repository Layout

```
codon-light/
  lib.cpp, lib.h          Runtime core (GC, I/O, string formatting, threading)
  exc.cpp                  Exception handling (backtrace, personality function)
  exc_symmap.h             Embedded symbol map reader (baremetal only)

  bdwgc/                   Boehm GC (local clone)
  fmt/                     fmt 11.0.2 (local clone)
  fast_float/              fast_float (local clone)
  cpptrace/                cpptrace (local clone)

  cmake/
    desktop/CMakeLists.txt    Linux, macOS, Windows
    wasm/CMakeLists.txt       WebAssembly (Emscripten)
    baremetal/CMakeLists.txt  ARM-A/M, RISC-V, x86_64 embedded

  _test/
    test.py                   Shared test program
    desktop/Makefile
    wasm/Makefile
    baremetal/Makefile

  tools/
    gen_symmap.py             Build-time ELF symbol extractor
```

---

## Cloned Libraries

All dependencies live in the repository root. No FetchContent network
downloads at build time (cpptrace still fetches libdwarf + zstd via
FetchContent internally for its DWARF backend).

| Directory | Version | Used by |
|---|---|---|
| `bdwgc/` | — | all clusters |
| `fmt/` | 11.0.2 | all clusters |
| `fast_float/` | — | all clusters |
| `cpptrace/` | latest | desktop, wasm |

---

## Target Clusters

### Desktop (Linux, macOS, Windows)

Full-featured build with cpptrace for symbolicated backtraces.

**Dependencies:**

| Library | Role | Link flag |
|---|---|---|
| codon-light | runtime core | `-lcodon-light` |
| bdwgc (gc) | garbage collector, with threads | `-lgc` |
| cpptrace | backtrace capture + symbolication | `-lcpptrace` |
| libdwarf | DWARF parsing (cpptrace transitive dep) | `-ldwarf` |
| zstd | compressed DWARF sections (cpptrace transitive dep) | `-lzstd` |
| fmt | string formatting | `-lfmt` |
| zlib | compression (libdwarf transitive dep) | `-lz` |
| libdl | dynamic linking | `-ldl` |
| pthreads | threading | `-lpthread` |

**Build:**

```bash
# From repo root
cmake -S cmake/desktop -B build/desktop
cmake --build build/desktop
```

**Link (manual):**

```bash
g++ -std=c++17 -fno-pie -o test.exe test.o \
    -Lbuild/desktop -lcodon-light \
    -Lbuild/desktop/bdwgc -lgc \
    -Lbuild/desktop/cpptrace -lcpptrace \
    -Lbuild/desktop/_deps/libdwarf-build/src/lib/libdwarf -ldwarf \
    -Lbuild/desktop/_deps/zstd-build/lib -lzstd \
    -Lbuild/desktop/fmt -lfmt \
    -lz -ldl -lm -pthread -lstdc++ -no-pie
```

**Test:**

```bash
cd _test/desktop
make        # build everything
make run    # build and run
```

---

### WebAssembly (Emscripten)

Requires the Emscripten SDK. Uses `-fwasm-exceptions` for `_Unwind_*` API
support. cpptrace provides limited symbolication on wasm.

**Dependencies:**

| Library | Role | Link flag |
|---|---|---|
| codon-light | runtime core | `-lcodon-light` |
| bdwgc (gc) | garbage collector, threads optional | `-lgc` |
| cpptrace | backtrace (limited on wasm) | `-lcpptrace` |
| fmt | string formatting | `-lfmt` |

libdwarf/zstd/zlib are typically not needed on wasm (cpptrace uses a simpler
backend). Add them if you get link errors.

**Build:**

```bash
# Source emsdk first
source /path/to/emsdk/emsdk_env.sh

# From repo root
emcmake cmake -S cmake/wasm -B build/wasm
cmake --build build/wasm
```

**Enable pthreads (optional):**

```bash
emcmake cmake -S cmake/wasm -B build/wasm -DCODON_WASM_THREADS=ON
```

**Link (manual):**

```bash
em++ -std=c++17 -fwasm-exceptions -o test.js test.o \
    -Lbuild/wasm -lcodon-light \
    -Lbuild/wasm/bdwgc -lgc \
    -Lbuild/wasm/cpptrace -lcpptrace \
    -Lbuild/wasm/fmt -lfmt \
    -sALLOW_MEMORY_GROWTH=1 -fwasm-exceptions
```

**Test:**

```bash
cd _test/wasm
make        # build everything
make run    # run via node
```

---

### Baremetal (ARM Cortex-A/M, RISC-V, x86_64 embedded)

Cross-compiled. No cpptrace — backtrace uses `_Unwind_Backtrace()` from LLVM
libunwind for raw PC capture, with optional embedded symbol map for
on-device symbolication.

**Dependencies:**

| Library | Role | Link flag |
|---|---|---|
| codon-light | runtime core | `-lcodon-light` |
| bdwgc (gc) | garbage collector, no threads | `-lgc` |
| fmt | string formatting | `-lfmt` |
| LLVM libunwind | stack unwinding + backtrace | `-lunwind` |

LLVM libunwind must be pre-built for your target architecture. See
[Providing libunwind](#providing-llvm-libunwind) below.

**Build (ARM example):**

```bash
cmake -S cmake/baremetal -B build/baremetal \
    -DCMAKE_C_COMPILER=arm-none-eabi-gcc \
    -DCMAKE_CXX_COMPILER=arm-none-eabi-g++ \
    -DCODON_BAREMETAL_ARCH=arm \
    -DLIBUNWIND_ROOT=/path/to/libunwind-arm-install
cmake --build build/baremetal
```

**Build (RISC-V example):**

```bash
cmake -S cmake/baremetal -B build/baremetal \
    -DCMAKE_C_COMPILER=riscv64-unknown-elf-gcc \
    -DCMAKE_CXX_COMPILER=riscv64-unknown-elf-g++ \
    -DCODON_BAREMETAL_ARCH=riscv
cmake --build build/baremetal
```

**Link (manual):**

```bash
arm-none-eabi-g++ -std=c++17 -fno-omit-frame-pointer -o test.elf test.o \
    -Lbuild/baremetal -lcodon-light \
    -Lbuild/baremetal/bdwgc -lgc \
    -Lbuild/baremetal/fmt -lfmt \
    -L/path/to/libunwind-arm-install/lib -lunwind \
    -lstdc++ -lm \
    -Wl,--gc-sections -specs=nosys.specs -specs=nano.specs
```

**Test:**

```bash
cd _test/baremetal
make CROSS=arm-none-eabi LIBUNWIND_ROOT=/path/to/libunwind-arm-install
make flash    # flash via openocd
```

---

## Providing LLVM libunwind

Baremetal targets require a statically-built LLVM libunwind. Build it from the
LLVM project for your target:

```bash
# Clone (once)
git clone --depth 1 https://github.com/llvm/llvm-project.git

# Build for ARM
cmake -S llvm-project/libunwind -B build-unwind-arm \
    -DCMAKE_C_COMPILER=arm-none-eabi-gcc \
    -DCMAKE_CXX_COMPILER=arm-none-eabi-g++ \
    -DCMAKE_INSTALL_PREFIX=/opt/libunwind-arm \
    -DLIBUNWIND_ENABLE_SHARED=OFF \
    -DLIBUNWIND_ENABLE_THREADS=OFF \
    -DLIBUNWIND_IS_BAREMETAL=ON
cmake --build build-unwind-arm
cmake --install build-unwind-arm

# Then pass to codon-light:
#   -DLIBUNWIND_ROOT=/opt/libunwind-arm
```

The install prefix should contain:

```
/opt/libunwind-arm/
  include/unwind.h
  lib/libunwind.a
```

---

## Embedded Symbol Map (Baremetal)

On baremetal, backtraces show raw PC addresses by default. To get function
names, source files, and line numbers on-device:

### Option 1: Embedded symbol map (on-device resolution)

```bash
# 1. Build firmware with debug info (-g)
arm-none-eabi-g++ -g -fno-omit-frame-pointer ... -o firmware.elf

# 2. Generate symbol map from ELF
pip install pyelftools                          # one-time
python3 tools/gen_symmap.py firmware.elf --with-dwarf -o symmap.bin

# 3. Embed into firmware ELF
arm-none-eabi-objcopy \
    --add-section .seq_symmap=symmap.bin \
    --set-section-flags .seq_symmap=alloc,readonly \
    firmware.elf

# 4. Set the flag at runtime
seq_flags |= SEQ_FLAG_EMBEDDED_SYMBOLS;   // (1 << 3)
```

Or use the Makefile shortcut:

```bash
cd _test/baremetal
make
make symmap   # generates + embeds symbol map
```

### Option 2: Offline symbolication (host-side resolution)

No flash overhead. Backtraces print raw PCs like `[0x0800abcd]`. Resolve
on the host with the original ELF:

```bash
addr2line -e firmware.elf -f -C 0x0800abcd 0x0800ef01

# Or with the cross toolchain version:
arm-none-eabi-addr2line -e firmware.elf -f -C 0x0800abcd
```

---

## Runtime Flags

Set via `seq_flags` before calling `seq_init()`:

| Flag | Value | Meaning |
|---|---|---|
| `SEQ_FLAG_DEBUG` | `1 << 0` | Capture backtraces on exceptions |
| `SEQ_FLAG_CAPTURE_OUTPUT` | `1 << 1` | Buffer stdout/stderr for error output |
| `SEQ_FLAG_STANDALONE` | `1 << 2` | Running as standalone binary (not JIT) |
| `SEQ_FLAG_EMBEDDED_SYMBOLS` | `1 << 3` | Resolve PCs via embedded symbol map (baremetal) |

Typical desktop initialization:

```cpp
seq_flags = SEQ_FLAG_DEBUG | SEQ_FLAG_STANDALONE;
seq_init(seq_flags);
```

Typical baremetal with embedded symbols:

```cpp
seq_flags = SEQ_FLAG_DEBUG | SEQ_FLAG_STANDALONE | SEQ_FLAG_EMBEDDED_SYMBOLS;
seq_init(seq_flags);
```

---

## Quick Reference

| Action | Desktop | WebAssembly | Baremetal |
|---|---|---|---|
| Configure | `cmake -S cmake/desktop -B build/desktop` | `emcmake cmake -S cmake/wasm -B build/wasm` | `cmake -S cmake/baremetal -B build/baremetal -DCMAKE_C_COMPILER=... -DLIBUNWIND_ROOT=...` |
| Build | `cmake --build build/desktop` | `cmake --build build/wasm` | `cmake --build build/baremetal` |
| Test dir | `_test/desktop/` | `_test/wasm/` | `_test/baremetal/` |
| Backtrace | cpptrace (full) | cpptrace (limited) | `_Unwind_Backtrace` + symmap |
| Run | `./test.exe` | `node test.js` | flash + UART |
