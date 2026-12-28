cmake_minimum_required(VERSION 3.22)
project(CBReflection VERSION 2.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(CBR2_BUILD_PLUGIN "Build the JUCE plugin and app" ON)
option(CBR2_BUILD_TESTS  "Build core tests and tools" ON)
set(CBR2_SANITIZE "" CACHE STRING "address | thread | undefined | address,undefined")
option(CBR2_FUZZ         "Build libFuzzer targets (clang)" OFF)

if(CBR2_SANITIZE)
  add_compile_options(-fsanitize=${CBR2_SANITIZE} -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=${CBR2_SANITIZE})
endif()

if(CBR2_FUZZ)   # instrument the library too, not only the fuzz drivers
  add_compile_options(-fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=address,undefined)
endif()

add_subdirectory(core)
if(CBR2_BUILD_PLUGIN AND NOT CBR2_FUZZ)
  add_subdirectory(plugin)
endif()
