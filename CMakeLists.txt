cmake_minimum_required(VERSION 3.22)

project(
  orbipulse
  VERSION 1.0.0
  DESCRIPTION "Real-Time CCSDS Satellite Telemetry Stream Processor & Anomaly Engine"
  LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(ORBIPULSE_BUILD_TESTS "Build Catch2 unit and stress tests" ON)
option(ORBIPULSE_BUILD_APPS "Build ZeroMQ/TimescaleDB/HTTP apps when deps are available" ON)
option(ORBIPULSE_REQUIRE_APPS "Fail configuration if app dependencies (libzmq, libpq) are missing" OFF)
option(ORBIPULSE_WERROR "Treat compiler warnings as errors on project targets" OFF)
option(ORBIPULSE_ENABLE_ASAN_UBSAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(ORBIPULSE_ENABLE_TSAN "Enable ThreadSanitizer" OFF)

if(ORBIPULSE_ENABLE_ASAN_UBSAN AND ORBIPULSE_ENABLE_TSAN)
  message(FATAL_ERROR "Cannot enable ASan/UBSan and TSan simultaneously.")
endif()

include(FetchContent)
find_package(Threads REQUIRED)

function(orbipulse_apply_options target_name)
  if(MSVC)
    target_compile_options(${target_name} PRIVATE /W4 /permissive- /EHsc)
    if(ORBIPULSE_WERROR)
      target_compile_options(${target_name} PRIVATE /WX)
    endif()
  else()
    target_compile_options(${target_name} PRIVATE
      -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Wnon-virtual-dtor
    )
    if(ORBIPULSE_WERROR)
      target_compile_options(${target_name} PRIVATE -Werror)
    endif()
    if(ORBIPULSE_ENABLE_ASAN_UBSAN)
      target_compile_options(${target_name} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer -fno-optimize-sibling-calls)
      target_link_options(${target_name} PRIVATE -fsanitize=address,undefined)
    endif()
    if(ORBIPULSE_ENABLE_TSAN)
      target_compile_options(${target_name} PRIVATE -fsanitize=thread -fno-omit-frame-pointer)
      target_link_options(${target_name} PRIVATE -fsanitize=thread)
    endif()
  endif()
endfunction()

set(ORBIPULSE_CORE_SOURCES
  src/version.cpp
  src/protocol/crc16.cpp
  src/protocol/ccsds.cpp
  src/protocol/sequence_tracker.cpp
  src/anomaly/channel_catalog.cpp
  src/anomaly/detector.cpp
  src/metrics/registry.cpp
  src/pipeline/engine.cpp
)

add_library(orbipulse_core STATIC ${ORBIPULSE_CORE_SOURCES})
target_include_directories(orbipulse_core
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(orbipulse_core PUBLIC Threads::Threads)
orbipulse_apply_options(orbipulse_core)

if(ORBIPULSE_BUILD_TESTS)
  enable_testing()
  FetchContent_Declare(
    Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG v3.7.1
    GIT_SHALLOW TRUE
  )
  FetchContent_MakeAvailable(Catch2)
  list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
  include(Catch)

  add_executable(orbipulse_tests
    tests/test_smoke.cpp
    tests/test_crc16.cpp
    tests/test_ccsds.cpp
    tests/test_sequence_tracker.cpp
    tests/test_spsc_ring_buffer.cpp
    tests/test_anomaly_detector.cpp
    tests/test_pipeline.cpp
  )
  target_link_libraries(orbipulse_tests PRIVATE orbipulse_core Catch2::Catch2WithMain)
  orbipulse_apply_options(orbipulse_tests)

  if(ORBIPULSE_ENABLE_ASAN_UBSAN)
    target_compile_options(orbipulse_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(orbipulse_tests PRIVATE -fsanitize=address,undefined)
  endif()
  if(ORBIPULSE_ENABLE_TSAN)
    target_compile_options(orbipulse_tests PRIVATE -fsanitize=thread -fno-omit-frame-pointer)
    target_link_options(orbipulse_tests PRIVATE -fsanitize=thread)
  endif()

  catch_discover_tests(orbipulse_tests)
endif()

add_executable(orbipulse_eval src/eval/eval_main.cpp)
target_link_libraries(orbipulse_eval PRIVATE orbipulse_core)
orbipulse_apply_options(orbipulse_eval)

add_executable(orbipulse_bench src/bench/bench_main.cpp)
target_link_libraries(orbipulse_bench PRIVATE orbipulse_core)
orbipulse_apply_options(orbipulse_bench)

if(ORBIPULSE_BUILD_APPS AND UNIX)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(ZMQ QUIET IMPORTED_TARGET libzmq)
    pkg_check_modules(PQ QUIET IMPORTED_TARGET libpq)
  endif()

  if(ZMQ_FOUND AND PQ_FOUND)
    add_library(orbipulse_io STATIC
      src/io/zmq_transport.cpp
      src/io/timescale_sink.cpp
      src/http/server.cpp
    )
    target_link_libraries(orbipulse_io PUBLIC orbipulse_core PkgConfig::ZMQ PkgConfig::PQ)
    orbipulse_apply_options(orbipulse_io)

    add_executable(orbipulse_engine src/apps/engine_main.cpp)
    target_link_libraries(orbipulse_engine PRIVATE orbipulse_io)
    orbipulse_apply_options(orbipulse_engine)

    add_executable(orbipulse_sim src/apps/sim_main.cpp)
    target_link_libraries(orbipulse_sim PRIVATE orbipulse_io)
    orbipulse_apply_options(orbipulse_sim)
  elseif(ORBIPULSE_REQUIRE_APPS)
    message(FATAL_ERROR "ORBIPULSE_REQUIRE_APPS=ON but libzmq or libpq was not found via pkg-config.")
  else()
    message(STATUS "Skipping ZeroMQ/TimescaleDB apps (libzmq or libpq not found).")
  endif()
elseif(ORBIPULSE_REQUIRE_APPS)
  message(FATAL_ERROR "ORBIPULSE_REQUIRE_APPS=ON requires a POSIX/UNIX environment.")
endif()
