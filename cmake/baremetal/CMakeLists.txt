# codon-light: Baremetal target (ARM Cortex-A/M, RISC-V, x86_64 embedded)
#
# Build (example for ARM Cortex-M4):
#   cmake -S cmake/baremetal -B build/baremetal \
#       -DCMAKE_TOOLCHAIN_FILE=your-arm-toolchain.cmake \
#       -DCODON_BAREMETAL_ARCH=arm
#   cmake --build build/baremetal
#
# Dependencies (all local):
#   bdwgc, fmt, fast_float
# External (must be pre-built or provided):
#   LLVM libunwind — statically linked, provides _Unwind_* API
#
# No cpptrace on baremetal. Backtrace uses _Unwind_Backtrace + optional
# embedded symbol map (see exc_symmap.h and tools/gen_symmap.py).

cmake_minimum_required(VERSION 3.14)

# Cross-compilation: skip linking during compiler test (baremetal has no libc _exit)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

project(codon-light-baremetal CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Root of the codon-light source tree
set(CODON_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)

# --- Baremetal architecture hint (for documentation / optional logic) ---
# Set CODON_BAREMETAL_ARCH to: arm, riscv, or x86_64
if(NOT DEFINED CODON_BAREMETAL_ARCH)
  set(CODON_BAREMETAL_ARCH "arm" CACHE STRING "Target architecture: arm, riscv, x86_64")
endif()

# --- LLVM libunwind ---
# The user must provide a pre-built libunwind for their target, or set
# LIBUNWIND_ROOT to the install prefix containing lib/libunwind.a and
# include/unwind.h.
#
# Example:
#   cmake ... -DLIBUNWIND_ROOT=/path/to/libunwind-arm-install
if(DEFINED LIBUNWIND_ROOT)
  find_library(UNWIND_LIB unwind PATHS ${LIBUNWIND_ROOT}/lib NO_DEFAULT_PATH)
  if(NOT UNWIND_LIB)
    message(FATAL_ERROR "libunwind.a not found in ${LIBUNWIND_ROOT}/lib")
  endif()
  set(UNWIND_INCLUDE ${LIBUNWIND_ROOT}/include)
else()
  # Fallback: assume system/toolchain provides <unwind.h> and -lunwind
  set(UNWIND_LIB unwind)
  set(UNWIND_INCLUDE "")
endif()

# --- Local dependencies ---

# fmt
add_subdirectory(${CODON_ROOT}/fmt ${CMAKE_CURRENT_BINARY_DIR}/fmt)

# fast_float
add_subdirectory(${CODON_ROOT}/fast_float ${CMAKE_CURRENT_BINARY_DIR}/fast_float)

# bdwgc (static, no threads on baremetal)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(enable_threads OFF CACHE BOOL "" FORCE)
set(build_tests OFF CACHE BOOL "" FORCE)
add_subdirectory(${CODON_ROOT}/bdwgc ${CMAKE_CURRENT_BINARY_DIR}/bdwgc)

# --- codon-light runtime (no cpptrace) ---

add_library(codon_rt_obj OBJECT
  ${CODON_ROOT}/lib.cpp
  ${CODON_ROOT}/exc.cpp
)
target_include_directories(codon_rt_obj PRIVATE
  ${CODON_ROOT}
  ${CODON_ROOT}/bdwgc/include
)
if(UNWIND_INCLUDE)
  target_include_directories(codon_rt_obj PRIVATE ${UNWIND_INCLUDE})
endif()
# No GC_THREADS on baremetal
target_compile_definitions(codon_rt_obj PRIVATE SEQ_NO_THREADS)
target_link_libraries(codon_rt_obj PRIVATE fmt::fmt fast_float)

# Compiler flags for reliable stack walking
target_compile_options(codon_rt_obj PRIVATE -fno-omit-frame-pointer)

# Bundle into a single static library
add_library(codon-light STATIC $<TARGET_OBJECTS:codon_rt_obj>)
target_link_libraries(codon-light PUBLIC gc fmt::fmt fast_float ${UNWIND_LIB})
target_include_directories(codon-light PUBLIC
  ${CODON_ROOT}
  ${CODON_ROOT}/bdwgc/include
)
if(UNWIND_INCLUDE)
  target_include_directories(codon-light PUBLIC ${UNWIND_INCLUDE})
endif()
