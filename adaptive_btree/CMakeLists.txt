cmake_minimum_required(VERSION 3.16)
project(adaptive_btree CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(MSVC)
  add_compile_options(/W4 /permissive-)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
  set(CMAKE_CXX_FLAGS_RELEASE "-O3 -DNDEBUG")
endif()

include_directories(include)

set(ADB_SOURCES
  src/SlottedPage.cpp
  src/AdaptiveBTree.cpp
  src/BaselineBTree.cpp
  src/DatasetGenerator.cpp
  src/Benchmark.cpp
)

add_library(adb_core STATIC ${ADB_SOURCES})

add_executable(adaptive_btree src/main.cpp)
target_link_libraries(adaptive_btree PRIVATE adb_core)

add_executable(correctness_tests tests/CorrectnessTests.cpp)
target_link_libraries(correctness_tests PRIVATE adb_core)

enable_testing()
add_test(NAME correctness COMMAND correctness_tests)
