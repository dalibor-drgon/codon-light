# codon-light: WebAssembly target (Emscripten)
#
# Build:
#   emcmake cmake -S cmake/wasm -B build/wasm
#   cmake --build build/wasm
#
# Dependencies (all local):
#   bdwgc, fmt, fast_float, cpptrace
# Requires:
#   Emscripten SDK (emcmake / emcc)

cmake_minimum_required(VERSION 3.14)
project(codon-light-wasm CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Root of the codon-light source tree
set(CODON_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)

# --- Emscripten flags ---
if(EMSCRIPTEN)
  # Enable wasm exceptions (provides _Unwind_* API)
  add_compile_options(-fwasm-exceptions)
  add_link_options(-fwasm-exceptions)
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

# cpptrace (static, limited symbolication on wasm)
set(CPPTRACE_STATIC ON CACHE BOOL "" FORCE)
set(CPPTRACE_BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory(${CODON_ROOT}/cpptrace ${CMAKE_CURRENT_BINARY_DIR}/cpptrace)

# --- codon-light runtime ---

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
endif()
target_link_libraries(codon_rt_obj PRIVATE fmt::fmt fast_float cpptrace::cpptrace)

# Bundle into a single static library
add_library(codon-light STATIC $<TARGET_OBJECTS:codon_rt_obj>)
target_link_libraries(codon-light PUBLIC gc fmt::fmt fast_float cpptrace::cpptrace)
target_include_directories(codon-light PUBLIC
  ${CODON_ROOT}
  ${CODON_ROOT}/bdwgc/include
)
