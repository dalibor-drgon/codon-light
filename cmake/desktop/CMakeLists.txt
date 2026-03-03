# codon-light: Desktop target (Linux, macOS, Windows)
#
# Build:
#   cmake -S cmake/desktop -B build/desktop
#   cmake --build build/desktop
#
# Dependencies (all local):
#   bdwgc, fmt, fast_float, cpptrace
# System:
#   libz, libdl, pthreads

cmake_minimum_required(VERSION 3.14)
project(codon-light-desktop CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Root of the codon-light source tree
set(CODON_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)

# --- Local dependencies ---

# fmt
add_subdirectory(${CODON_ROOT}/fmt ${CMAKE_CURRENT_BINARY_DIR}/fmt)

# fast_float
add_subdirectory(${CODON_ROOT}/fast_float ${CMAKE_CURRENT_BINARY_DIR}/fast_float)

# bdwgc (static, with threads)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(enable_threads ON CACHE BOOL "" FORCE)
set(build_tests OFF CACHE BOOL "" FORCE)
add_subdirectory(${CODON_ROOT}/bdwgc ${CMAKE_CURRENT_BINARY_DIR}/bdwgc)

# cpptrace (static)
set(CPPTRACE_STATIC ON CACHE BOOL "" FORCE)
set(CPPTRACE_BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory(${CODON_ROOT}/cpptrace ${CMAKE_CURRENT_BINARY_DIR}/cpptrace)

# --- codon-light runtime ---

add_library(codon_rt_obj OBJECT
  ${CODON_ROOT}/lib.cpp
  ${CODON_ROOT}/exc.cpp
  ${CODON_ROOT}/threading.cpp
)
target_include_directories(codon_rt_obj PRIVATE
  ${CODON_ROOT}
  ${CODON_ROOT}/bdwgc/include
)
target_compile_definitions(codon_rt_obj PRIVATE GC_THREADS)
target_link_libraries(codon_rt_obj PRIVATE fmt::fmt fast_float cpptrace::cpptrace)

# Bundle into a single static library
add_library(codon-light STATIC $<TARGET_OBJECTS:codon_rt_obj>)
target_link_libraries(codon-light PUBLIC gc fmt::fmt fast_float cpptrace::cpptrace)
target_include_directories(codon-light PUBLIC
  ${CODON_ROOT}
  ${CODON_ROOT}/bdwgc/include
)
