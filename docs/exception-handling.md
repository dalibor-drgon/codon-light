# Exception Handling in codon-light

Cross-platform exception handling with backtrace support for
Linux, Windows, macOS, WebAssembly, and baremetal targets.

---

## Background and Motivation

The original Codon runtime (`exc_big.cpp`) depended on:

- **LLVM headers** (`llvm/BinaryFormat/Dwarf.h`, `llvm/BinaryFormat/MachO.h`) for
  DWARF exception-encoding constants and Apple Silicon JIT workarounds.
- **libbacktrace** (`<backtrace.h>`) for runtime stack trace capture and
  symbolication.
- **JIT infrastructure** — Apple Silicon dynamic-unwind registration, JIT error
  callbacks, and dual code paths for standalone vs. JIT execution.

These dependencies made the runtime impossible to build for baremetal or
WebAssembly targets, and required a full LLVM installation at build time.

### Design goals for the replacement

| Goal | Solution |
|---|---|
| Remove LLVM build dependency | Inline the ~15 DWARF `DW_EH_PE_*` constants directly |
| Remove libbacktrace dependency | Use **cpptrace** on OS platforms |
| Support baremetal (ARM-A, ARM-M, RISC-V, x86_64) | Use `_Unwind_Backtrace()` from LLVM libunwind (statically linked) |
| Support WebAssembly | cpptrace + `-fwasm-exceptions` for `_Unwind_*` API |
| No JIT | Remove all JIT code paths, Apple Silicon workarounds, JIT error callbacks |
| Preserve output format | Identical ANSI-colored terminal output |

---

## Architecture Overview

```
                    +-----------------+
                    |    exc.cpp      |
                    |  (all platforms)|
                    +--------+--------+
                             |
              +--------------+--------------+
              |                             |
     OS platforms                    Baremetal
     (Linux/Win/macOS/wasm)          (ARM/RISC-V/x86)
              |                             |
     +--------+--------+          +--------+--------+
     |    cpptrace      |          | _Unwind_Backtrace|
     | (full symbolicn) |          |  (raw PCs)       |
     +-----------------+          +--------+--------+
                                           |
                                  +--------+--------+
                                  |  exc_symmap.h    |
                                  | (optional lookup)|
                                  +-----------------+
```

### Platform detection (compile-time)

```cpp
#if defined(__wasm__) || defined(__wasm32__) || defined(__wasm64__)
  #define SEQ_PLATFORM_WASM
#elif !defined(__linux__) && !defined(_WIN32) && !defined(__APPLE__)
  #define SEQ_PLATFORM_BAREMETAL
#endif
```

This selects the backtrace backend:

| Macro defined | Backtrace method | Symbolication |
|---|---|---|
| *(none — OS platform)* | cpptrace | Full: function, file, line |
| `SEQ_PLATFORM_WASM` | cpptrace | Full (where available) |
| `SEQ_PLATFORM_BAREMETAL` | `_Unwind_Backtrace` | Raw PCs, or embedded symbol map |

---

## File Reference

| File | Purpose |
|---|---|
| `exc.cpp` | Main exception handling implementation |
| `exc_symmap.h` | Embedded symbol map reader (baremetal only) |
| `tools/gen_symmap.py` | Build-time ELF symbol extractor |
| `lib.h` | Runtime types, flags, and function declarations |

---

## Runtime Flags

Defined in `lib.h` and extended in `exc.cpp`:

| Flag | Value | Meaning |
|---|---|---|
| `SEQ_FLAG_DEBUG` | `1 << 0` | Enable backtrace capture on exceptions |
| `SEQ_FLAG_CAPTURE_OUTPUT` | `1 << 1` | Prepend captured stdout/stderr to error output |
| `SEQ_FLAG_STANDALONE` | `1 << 2` | Running as standalone binary (not JIT) |
| `SEQ_FLAG_EMBEDDED_SYMBOLS` | `1 << 3` | Resolve PCs via embedded symbol map (baremetal) |

Set flags at initialization:

```cpp
seq_flags = SEQ_FLAG_DEBUG | SEQ_FLAG_STANDALONE;
// On baremetal with embedded map:
seq_flags |= SEQ_FLAG_EMBEDDED_SYMBOLS;
```

---

## Dependencies

### All platforms

- **C++17 compiler** (GCC, Clang, or MSVC)
- **`<unwind.h>`** — Itanium C++ ABI unwinder (provided by the system or LLVM
  libunwind)
- **bdwgc** — Boehm garbage collector (provides `seq_alloc` / `seq_free`)

### OS platforms (Linux, Windows, macOS, WebAssembly)

- **cpptrace** — Cross-platform stack trace library
  - GitHub: https://github.com/jeremy-rifkin/cpptrace
  - CMake integration:
    ```cmake
    FetchContent_Declare(cpptrace
      GIT_REPOSITORY https://github.com/jeremy-rifkin/cpptrace.git
      GIT_TAG v0.7.4   # or latest
    )
    set(CPPTRACE_STATIC ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(cpptrace)
    target_link_libraries(codon_rt_obj PRIVATE cpptrace::cpptrace)
    ```

### Baremetal targets

- **LLVM libunwind** (statically linked) — provides the `_Unwind_*` API
  including `_Unwind_Backtrace` for stack walking. Supports:
  - ARM Cortex-A (DWARF or EHABI)
  - ARM Cortex-M (ARM EHABI via `.ARM.exidx`)
  - RISC-V (DWARF `.eh_frame`)
  - x86_64 (DWARF `.eh_frame`)
- **pyelftools** (build-time only, optional) — for `gen_symmap.py`

### WebAssembly

- Compile with `-fwasm-exceptions` (Emscripten or standalone clang) to get
  `_Unwind_*` support.
- cpptrace provides symbolication where the environment supports it.

---

## Exception Lifecycle

### 1. Allocation (`seq_alloc_exc`)

```
caller throws  -->  seq_alloc_exc(obj)
                      |
                      +-- allocate CodonBaseException via seq_alloc
                      +-- set exception_class = SEQ_EXCEPTION_CLASS
                      +-- set cleanup handler
                      +-- if SEQ_FLAG_DEBUG:
                      |     capture_backtrace(&bt)
                      |     if SEQ_FLAG_EMBEDDED_SYMBOLS:  (baremetal only)
                      |       resolve_backtrace_symbols(&bt)
                      +-- return &unwindException
```

### 2. Throwing (`seq_throw`)

```
seq_throw(exc)
  |
  +-- _Unwind_RaiseException(exc)
  |     |
  |     +-- phase 1: search for handler
  |     |     calls seq_personality per frame
  |     |
  |     +-- phase 2: unwind + cleanup
  |           calls seq_personality per frame
  |           executes landing pads
  |
  +-- if _Unwind_RaiseException fails:
        seq_terminate(exc)  -->  print + abort
```

### 3. Personality function (`seq_personality`)

The personality function is called by the unwinder for each frame during both
the search and cleanup phases. It:

1. Reads the LSDA (Language-Specific Data Area) from the frame
2. Parses the call-site table to find a landing pad for the current PC
3. Reads the action table to determine if a catch clause matches the exception
   type (using `isinstance` for Codon's RTTI)
4. In the search phase: returns `_URC_HANDLER_FOUND` if a match exists
5. In the cleanup phase: installs the landing pad via `_Unwind_SetIP`

### 4. Termination (`seq_terminate`)

When no handler is found (or the exception is uncaught), `seq_terminate`:

1. Extracts the exception type name, message, source location
2. Formats the error with ANSI colors
3. If `SEQ_FLAG_DEBUG`: appends the backtrace
4. Writes to stderr and calls `abort()`

Special case: `SystemExit` exceptions call `exit(status)` instead.

---

## Output Format

The terminal output uses ANSI color codes:

```
<bold>ExceptionType: <normal>error message

<bold>Raised from:<normal> <green>function_name<normal>
source_file.py:42:10

<bold>Backtrace:<normal>
  [<yellow>0x7f1234<normal>] <green>inner_func<normal> at <cyan>file.py<normal>:<yellow>10<normal>
  [<yellow>0x7f5678<normal>] <green>outer_func<normal> at <cyan>file.py<normal>:<yellow>25<normal>
```

On baremetal without embedded symbols, the backtrace shows raw PCs:

```
<bold>Backtrace:<normal>
  [<yellow>0x0800abcd<normal>] <green><invalid><normal> at <cyan><invalid><normal>
```

These can be resolved offline:

```bash
addr2line -e firmware.elf -f 0x0800abcd 0x0800ef01
```

---

## DWARF Constants

The LSDA parsing code uses DWARF exception-handling pointer encodings. These
are standard values from the DWARF v5 specification (Section 7.9) and GNU
`.eh_frame` extensions. They are inlined in `exc.cpp` to avoid any LLVM
dependency:

```cpp
namespace dwarf {
enum : uint8_t {
  DW_EH_PE_omit    = 0xFF,  // value is not present

  // Value format (low nibble)
  DW_EH_PE_absptr  = 0x00,  // absolute pointer
  DW_EH_PE_uleb128 = 0x01,  // unsigned LEB128
  DW_EH_PE_udata2  = 0x02,  // unsigned 16-bit
  DW_EH_PE_udata4  = 0x03,  // unsigned 32-bit
  DW_EH_PE_udata8  = 0x04,  // unsigned 64-bit
  DW_EH_PE_sleb128 = 0x09,  // signed LEB128
  DW_EH_PE_sdata2  = 0x0A,  // signed 16-bit
  DW_EH_PE_sdata4  = 0x0B,  // signed 32-bit
  DW_EH_PE_sdata8  = 0x0C,  // signed 64-bit

  // Relative offset applied to value (bits 4-6)
  DW_EH_PE_pcrel   = 0x10,  // relative to current position
  DW_EH_PE_textrel = 0x20,  // relative to .text section
  DW_EH_PE_datarel = 0x30,  // relative to .data section
  DW_EH_PE_funcrel = 0x40,  // relative to function start
  DW_EH_PE_aligned = 0x50,  // aligned to natural boundary

  // Indirection (bit 7)
  DW_EH_PE_indirect = 0x80, // value is a pointer to the actual value
};
}
```

---

## Baremetal: Embedded Symbol Map

### Overview

For baremetal targets where OS-level symbolication is unavailable, an optional
embedded symbol map provides on-device function name, source file, and line
number resolution.

### Binary format

The symbol map is a compact binary blob (little-endian):

```
Offset  Size  Field
------  ----  -----
0       4     magic = 0x53594D53 ("SYMS")
4       4     entry_count
8       4     string_table_offset (from start of blob)
12      20*N  entries (sorted by addr_start):
                addr_start   u32
                addr_size    u32
                name_off     u32  (into string table)
                file_off     u32  (into string table)
                line         u32
strtab  ...   packed null-terminated strings
```

Lookup is O(log N) binary search over the sorted entries.

### Generating the symbol map

Requires `pyelftools`:

```bash
pip install pyelftools
```

Basic usage (function names only):

```bash
python3 tools/gen_symmap.py firmware.elf -o symmap.bin
```

With DWARF file/line info (requires `-g` at compile time):

```bash
python3 tools/gen_symmap.py firmware.elf --with-dwarf -o symmap.bin
```

Filter out small helper functions:

```bash
python3 tools/gen_symmap.py firmware.elf --with-dwarf --min-size 16 -o symmap.bin
```

### Embedding into firmware

**Option A: objcopy (post-link)**

```bash
arm-none-eabi-objcopy \
    --add-section .seq_symmap=symmap.bin \
    --set-section-flags .seq_symmap=alloc,readonly \
    firmware.elf
```

**Option B: Linker script**

Add to your linker script's `SECTIONS`:

```ld
.seq_symmap : ALIGN(4) {
    __seq_symmap_start = .;
    KEEP(*(.seq_symmap))
    __seq_symmap_end = .;
} > FLASH
```

Then convert the binary to an object file:

```bash
arm-none-eabi-objcopy -I binary -O elf32-littlearm \
    --rename-section .data=.seq_symmap,alloc,readonly \
    symmap.bin symmap.o
```

Link `symmap.o` into your firmware.

### Weak linkage

The section boundary symbols are declared `__attribute__((weak))`:

```cpp
extern "C" const uint8_t __seq_symmap_start[] __attribute__((weak));
extern "C" const uint8_t __seq_symmap_end[]   __attribute__((weak));
```

If no `.seq_symmap` section is present, these resolve to `nullptr` and
`symmap_lookup()` returns `false`. The backtrace falls back to raw PC output.

### Runtime control

Set `SEQ_FLAG_EMBEDDED_SYMBOLS` at initialization to enable map-based
resolution:

```cpp
seq_flags = SEQ_FLAG_DEBUG | SEQ_FLAG_STANDALONE | SEQ_FLAG_EMBEDDED_SYMBOLS;
```

Without this flag, baremetal backtraces always show raw PCs regardless of
whether an embedded map is present.

---

## Baremetal: Stack Walking

Stack walking on baremetal uses `_Unwind_Backtrace()` from LLVM libunwind.
This function reads unwind tables (`.eh_frame` on DWARF platforms,
`.ARM.exidx` on ARM EHABI platforms) to walk the call stack.

### Requirements

1. **LLVM libunwind** must be statically linked into the firmware. Build it
   for your target:

   ```bash
   cmake -S llvm-project/libunwind -B build-unwind \
       -DCMAKE_C_COMPILER=arm-none-eabi-gcc \
       -DCMAKE_CXX_COMPILER=arm-none-eabi-g++ \
       -DLIBUNWIND_ENABLE_SHARED=OFF \
       -DLIBUNWIND_ENABLE_THREADS=OFF \
       -DLIBUNWIND_IS_BAREMETAL=ON
   cmake --build build-unwind
   ```

2. **Unwind tables** must be present in the binary. The compiler generates
   these by default (`.eh_frame` for DWARF, `.ARM.exidx` for ARM EHABI).
   Do **not** pass `-fno-unwind-tables` or `-fno-asynchronous-unwind-tables`.

3. For best results, compile with **`-fno-omit-frame-pointer`** (not strictly
   required if unwind tables are present, but improves reliability).

### Supported architectures

| Architecture | Unwind format | Section |
|---|---|---|
| ARM Cortex-A | ARM EHABI | `.ARM.exidx` + `.ARM.extab` |
| ARM Cortex-M | ARM EHABI | `.ARM.exidx` + `.ARM.extab` |
| RISC-V | DWARF | `.eh_frame` |
| x86_64 | DWARF | `.eh_frame` |

---

## Unwinding and the Personality Function

The exception mechanism uses the Itanium C++ ABI unwinding protocol:

| Platform | Unwinder provider | Notes |
|---|---|---|
| Linux | System libc / libgcc | `<unwind.h>` from the system |
| macOS | System libunwind | Built into the OS |
| Windows (MinGW/GCC) | libgcc_eh | Itanium ABI via GCC |
| Windows (MSVC) | LLVM libunwind | Statically linked; or SEH adaptation |
| WebAssembly | Emscripten / clang | `-fwasm-exceptions` flag required |
| Baremetal | LLVM libunwind | Statically linked for the target |

The personality function (`seq_personality`) implements Codon's custom
exception matching by parsing the compiler-generated LSDA tables. It uses
Codon's RTTI (`isinstance`) to match exception types against catch clauses,
supporting the full type hierarchy via `parent_ids`.

---

## Differences from the Original Implementation (exc_big.cpp)

| Feature | Original (exc_big.cpp) | New (exc.cpp) |
|---|---|---|
| DWARF constants | `llvm/BinaryFormat/Dwarf.h` | Inlined `namespace dwarf` enum |
| Backtrace (OS) | libbacktrace (`backtrace_full`) | cpptrace |
| Backtrace (baremetal) | Not supported | `_Unwind_Backtrace` + embedded symbol map |
| Apple Silicon JIT fix | Fake mach header + dynamic unwind | Removed (no JIT) |
| JIT error callback | `jitErrorCallback` + `JITError` throw | Removed (no JIT) |
| `seq_terminate` paths | Standalone (stderr+abort) or JIT (throw) | Standalone only |
| `seq_exc_init` | Apple Silicon unwind registration | No-op |
| Backtrace callbacks | `seq_backtrace_full_callback` etc. | Internal to `capture_backtrace` |
| Thread safety (state) | `std::mutex` + `backtrace_state*` | Handled internally by cpptrace |

---

## Build Integration

### CMakeLists.txt additions

```cmake
# Add cpptrace for OS-platform backtrace support
if(NOT DEFINED SEQ_BAREMETAL)
  FetchContent_Declare(cpptrace
    GIT_REPOSITORY https://github.com/jeremy-rifkin/cpptrace.git
    GIT_TAG v0.7.4
  )
  set(CPPTRACE_STATIC ON CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(cpptrace)
  target_link_libraries(codon_rt_obj PRIVATE cpptrace::cpptrace)
endif()

# For baremetal: link LLVM libunwind
if(DEFINED SEQ_BAREMETAL)
  target_link_libraries(codon_rt_obj PRIVATE unwind)
endif()
```

### Baremetal build workflow

```bash
# 1. Build firmware with debug info
arm-none-eabi-g++ -g -fno-omit-frame-pointer ... -o firmware.elf

# 2. Generate symbol map
python3 tools/gen_symmap.py firmware.elf --with-dwarf -o symmap.bin

# 3. Embed symbol map
arm-none-eabi-objcopy \
    --add-section .seq_symmap=symmap.bin \
    --set-section-flags .seq_symmap=alloc,readonly \
    firmware.elf

# 4. Flash
openocd -f board.cfg -c "program firmware.elf verify reset exit"
```

### Offline symbolication (without embedded map)

If `SEQ_FLAG_EMBEDDED_SYMBOLS` is not set, backtraces print raw addresses.
Resolve them on the host:

```bash
# Single address
addr2line -e firmware.elf -f -C 0x0800abcd

# From a captured backtrace log
addr2line -e firmware.elf -f -C 0x0800abcd 0x0800ef01 0x08001234
```

Or use `arm-none-eabi-addr2line` for cross-compiled binaries.
