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
if(EMSCRIPTEN)
  set(KOMVOS_SANITIZE OFF)
  set(KOMVOS_TESTS OFF)
endif()
option(KOMVOS_SANITIZE "Address and undefined-behaviour sanitizers" ON)
option(KOMVOS_TESTS "Build the tests (downloads Catch2)" ON)

add_library(komvos_options INTERFACE)
target_compile_options(komvos_options INTERFACE -Wall -Wextra -Wpedantic -Wconversion -Wshadow
  # Never fuse a*b+c into one operation. WebAssembly cannot, some native
  # processors can, and we want both builds to give the same digits.
  -ffp-contract=off)
if(KOMVOS_SANITIZE)
  target_compile_options(komvos_options INTERFACE
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  target_link_options(komvos_options INTERFACE -fsanitize=address,undefined)
endif()

add_library(komvos_solver STATIC
  src/value.cpp src/formula.cpp src/parser.cpp src/import.cpp src/topology.cpp src/lu.cpp src/sparse.cpp src/waveform.cpp
  src/coils.cpp src/logic.cpp src/mna.cpp src/devices.cpp src/newton.cpp src/dc.cpp src/transient.cpp src/fourier.cpp src/ac.cpp src/sweep.cpp src/explain.cpp)
target_include_directories(komvos_solver PUBLIC include)
target_link_libraries(komvos_solver PRIVATE komvos_options)

if(EMSCRIPTEN)
  # The importer refuses a model with an exception, which Emscripten turns into a crash unless asked not to.
  target_compile_options(komvos_options INTERFACE -fwasm-exceptions)
  target_link_options(komvos_options INTERFACE -fwasm-exceptions)
  # The browser build: komvos.mjs, komvos.wasm and TypeScript definitions.
  set(WEB_OUT ${CMAKE_CURRENT_SOURCE_DIR}/../web/src/wasm)
  file(MAKE_DIRECTORY ${WEB_OUT})
  add_executable(komvos_wasm wasm/bindings.cpp)
  target_link_libraries(komvos_wasm PRIVATE komvos_solver komvos_options)
  target_link_options(komvos_wasm PRIVATE
    -lembind -sMODULARIZE -sEXPORT_ES6 -sENVIRONMENT=web,worker
    -sALLOW_MEMORY_GROWTH -sMAXIMUM_MEMORY=512MB -sSTACK_SIZE=1MB
    # Lets the tests load the .wasm file in Node, which cannot fetch it.
    -sINCOMING_MODULE_JS_API=wasmBinary
    --emit-tsd ${WEB_OUT}/komvos.d.mts)
  set_target_properties(komvos_wasm PROPERTIES
    OUTPUT_NAME komvos SUFFIX .mjs RUNTIME_OUTPUT_DIRECTORY ${WEB_OUT})
  # The benchmarks of report/, to run in a browser. Built only on request.
  add_executable(komvos_bench EXCLUDE_FROM_ALL bench/bench.cpp)
  target_include_directories(komvos_bench PRIVATE src)
  target_link_libraries(komvos_bench PRIVATE komvos_solver komvos_options)
  target_link_options(komvos_bench PRIVATE -lembind -sMODULARIZE -sEXPORT_ES6 -sENVIRONMENT=web,worker,node
    -sALLOW_MEMORY_GROWTH -sMAXIMUM_MEMORY=512MB -sSTACK_SIZE=1MB)
  set_target_properties(komvos_bench PROPERTIES SUFFIX .mjs)
  return()
endif()

# The same benchmarks natively, and the numerical experiments of report/.
add_executable(komvos_bench EXCLUDE_FROM_ALL bench/bench.cpp)
target_include_directories(komvos_bench PRIVATE src)
target_link_libraries(komvos_bench PRIVATE komvos_solver komvos_options)
add_executable(komvos_experiments EXCLUDE_FROM_ALL bench/experiments.cpp)
target_link_libraries(komvos_experiments PRIVATE komvos_solver komvos_options)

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
    tests/test_value.cpp tests/test_formula.cpp tests/test_parser.cpp tests/test_topology.cpp
    tests/test_lu.cpp tests/test_sparse.cpp tests/test_dc.cpp tests/test_waveform.cpp tests/test_transient.cpp
    tests/test_nonlinear.cpp tests/test_opamp.cpp tests/test_real_opamp.cpp tests/test_mosfet.cpp tests/test_charge.cpp tests/test_parts.cpp tests/test_ac.cpp tests/test_sweep.cpp tests/test_live.cpp tests/test_logic.cpp tests/test_fourier.cpp tests/test_explain.cpp
    tests/test_real_transistor.cpp tests/test_subcircuit.cpp tests/test_import.cpp)
  target_compile_definitions(komvos_tests PRIVATE KOMVOS_MODELS="${CMAKE_CURRENT_SOURCE_DIR}/../validation/models")
target_link_libraries(komvos_tests PRIVATE komvos_solver komvos_options Catch2::Catch2WithMain)
  catch_discover_tests(komvos_tests)

  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_FOUND)
    add_test(NAME validation
      COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/../validation/validate.py
              --komvos $<TARGET_FILE:komvos>)
  endif()
endif()
