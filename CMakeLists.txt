cmake_minimum_required(VERSION 3.14)
project(codon-light CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

# Fetch fmt library
FetchContent_Declare(fmt
  GIT_REPOSITORY https://github.com/fmtlib/fmt.git
  GIT_TAG 11.0.2
)
FetchContent_MakeAvailable(fmt)

# Build fast_float from local directory
add_subdirectory(fast_float)

# Build bdwgc as a static library
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(enable_threads ON CACHE BOOL "" FORCE)
set(build_tests OFF CACHE BOOL "" FORCE)
add_subdirectory(bdwgc)

# Build cpptrace as a static library
set(CPPTRACE_STATIC ON CACHE BOOL "" FORCE)
set(CPPTRACE_BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory(cpptrace)

# Build lib.cpp and related runtime files as an object library
add_library(codon_rt_obj OBJECT
  lib.cpp
  exc.cpp
  threading.cpp
)
target_include_directories(codon_rt_obj PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/bdwgc/include
)
target_compile_definitions(codon_rt_obj PRIVATE GC_THREADS)
target_link_libraries(codon_rt_obj PRIVATE fmt::fmt fast_float cpptrace::cpptrace)

# Bundle codon_rt_obj + bdwgc into a single static library
add_library(codon-light STATIC $<TARGET_OBJECTS:codon_rt_obj>)
target_link_libraries(codon-light PUBLIC gc fmt::fmt fast_float cpptrace::cpptrace)
target_include_directories(codon-light PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/bdwgc/include
)
