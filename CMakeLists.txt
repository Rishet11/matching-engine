cmake_minimum_required(VERSION 3.20)
project(matching_engine VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(ME_BUILD_TESTS "Build unit / differential tests" ON)
option(ME_BUILD_BENCH "Build benchmarks and tools" ON)
option(ME_NATIVE "Compile with -march=native" ON)
option(ME_SANITIZE "Build with AddressSanitizer + UBSan" OFF)
option(ME_LONG_TESTS "Register the 10M-order differential test (ctest -L long)" OFF)

# Header-only core library: everything the engines need lives in include/me.
add_library(me INTERFACE)
target_include_directories(me INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(me INTERFACE cxx_std_20)

# Common flags applied to every target through this interface library.
add_library(me_flags INTERFACE)
target_compile_options(me_flags INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)
if(ME_NATIVE)
  target_compile_options(me_flags INTERFACE -march=native)
endif()
if(ME_SANITIZE)
  target_compile_options(me_flags INTERFACE -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
  target_link_options(me_flags INTERFACE -fsanitize=address,undefined)
endif()
target_link_libraries(me INTERFACE me_flags)

enable_testing()

if(ME_BUILD_TESTS)
  add_subdirectory(tests)
endif()
if(ME_BUILD_BENCH)
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/bench/CMakeLists.txt)
    add_subdirectory(bench)
  endif()
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/CMakeLists.txt)
    add_subdirectory(tools)
  endif()
endif()
