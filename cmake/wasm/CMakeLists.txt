# codon-light: WebAssembly target (Emscripten)
#
# Build:
#   emcmake cmake -S cmake/wasm -B build/wasm
#   cmake --build build/wasm
#
# Dependencies (all local):
#   bdwgc, fmt, fast_float
# Requires:
#   Emscripten SDK (emcmake / emcc)
#
# No cpptrace on wasm — backtrace uses _Unwind_Backtrace via
# emscripten's -fexceptions runtime (raw PCs only).

cmake_minimum_required(VERSION 3.14)
project(codon-light-wasm CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Root of the codon-light source tree
set(CODON_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)

# --- Emscripten flags ---
if(EMSCRIPTEN)
  # Use -fexceptions (sjlj-based, broadly compatible with emscripten >=2.x).
  # This provides <unwind.h> and the _Unwind_* API.
  # For newer emscripten (>=3.1.29) you can switch to -fwasm-exceptions.
  add_compile_options(-fexceptions)
  add_link_options(-fexceptions)
  # Disable pthreads unless explicitly requested
  if(NOT DEFINED CODON_WASM_THREADS)
    set(CODON_WASM_THREADS OFF)
  endif()
else()
  message(FATAL_ERROR
    "This CMakeLists.txt is for WebAssembly targets only.\n"
    "Use: emcmake cmake -S cmake/wasm -B build/wasm")
endif()

# --- Local dependencies ---

# fmt
add_subdirectory(${CODON_ROOT}/fmt ${CMAKE_CURRENT_BINARY_DIR}/fmt)

# fast_float
add_subdirectory(${CODON_ROOT}/fast_float ${CMAKE_CURRENT_BINARY_DIR}/fast_float)

# bdwgc (static, threads controlled by CODON_WASM_THREADS)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(enable_threads ${CODON_WASM_THREADS} CACHE BOOL "" FORCE)
set(build_tests OFF CACHE BOOL "" FORCE)
add_subdirectory(${CODON_ROOT}/bdwgc ${CMAKE_CURRENT_BINARY_DIR}/bdwgc)

# --- codon-light runtime (no cpptrace on wasm) ---

add_library(codon_rt_obj OBJECT
  ${CODON_ROOT}/lib.cpp
  ${CODON_ROOT}/exc.cpp
)
target_include_directories(codon_rt_obj PRIVATE
  ${CODON_ROOT}
  ${CODON_ROOT}/bdwgc/include
)
if(CODON_WASM_THREADS)
  target_compile_definitions(codon_rt_obj PRIVATE GC_THREADS)
else()
  target_compile_definitions(codon_rt_obj PRIVATE SEQ_NO_THREADS)
endif()
target_link_libraries(codon_rt_obj PRIVATE fmt::fmt fast_float)

# Bundle into a single static library
add_library(codon-light STATIC $<TARGET_OBJECTS:codon_rt_obj>)
target_link_libraries(codon-light PUBLIC gc fmt::fmt fast_float)
target_include_directories(codon-light PUBLIC
  ${CODON_ROOT}
  ${CODON_ROOT}/bdwgc/include
)
