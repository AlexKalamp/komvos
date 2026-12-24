cmake_minimum_required(VERSION 3.24)
project(komvos LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Default to an optimised build with debug symbols and sanitizers: right for
# testing. For timing, use: -DCMAKE_BUILD_TYPE=Release -DKOMVOS_SANITIZE=OFF
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()
option(KOMVOS_SANITIZE "Address and undefined-behaviour sanitizers" ON)
option(KOMVOS_TESTS "Build the tests (downloads Catch2)" ON)

add_library(komvos_options INTERFACE)
target_compile_options(komvos_options INTERFACE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
if(KOMVOS_SANITIZE)
  target_compile_options(komvos_options INTERFACE
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  target_link_options(komvos_options INTERFACE -fsanitize=address,undefined)
endif()

add_library(komvos_solver STATIC
  src/value.cpp src/parser.cpp src/topology.cpp src/lu.cpp src/dc.cpp)
target_include_directories(komvos_solver PUBLIC include)
target_link_libraries(komvos_solver PRIVATE komvos_options)

add_executable(komvos cli/main.cpp)
target_link_libraries(komvos PRIVATE komvos_solver komvos_options)

if(KOMVOS_TESTS)
  include(CTest)
  include(FetchContent)
  FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG 08092139210881f01a34e60c5f2fd6afa0ea4024) # v3.16.1
  FetchContent_MakeAvailable(Catch2)
  list(APPEND CMAKE_MODULE_PATH ${Catch2_SOURCE_DIR}/extras)
  include(Catch)

  add_executable(komvos_tests
    tests/test_value.cpp tests/test_parser.cpp tests/test_topology.cpp
    tests/test_lu.cpp tests/test_dc.cpp)
  target_link_libraries(komvos_tests PRIVATE komvos_solver komvos_options Catch2::Catch2WithMain)
  catch_discover_tests(komvos_tests)

  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_FOUND)
    add_test(NAME validation
      COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/../validation/validate.py
              --komvos $<TARGET_FILE:komvos>)
  endif()
endif()
