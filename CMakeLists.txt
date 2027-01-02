cmake_minimum_required(VERSION 3.25)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# Runs before project(): see the comment inside the module.
include(GccInstallDir)

project(
  DauerCollect
  VERSION 0.1.0
  DESCRIPTION "Resilient CAN/J1939 telemetry collector for agricultural machinery"
  LANGUAGES CXX
)

# True only when this CMakeLists is the build root, and false when the project is consumed
# via add_subdirectory/FetchContent. Tests and tooling targets only make sense in the first
# case; forcing them on a downstream consumer would be intrusive.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(DAUERCOLLECT_IS_TOP_LEVEL ON)
else()
  set(DAUERCOLLECT_IS_TOP_LEVEL OFF)
endif()

option(DAUERCOLLECT_ENABLE_SANITIZERS "Enable address and undefined behavior sanitizers" OFF)
option(DAUERCOLLECT_ENABLE_CLANG_TIDY "Run clang-tidy during compilation" OFF)
option(DAUERCOLLECT_ENABLE_HARDENING "Enable libstdc++ debug mode, fortify and stack hardening" OFF)
option(DAUERCOLLECT_ENABLE_COVERAGE "Instrument for source-based coverage (clang only)" OFF)
option(DAUERCOLLECT_ENABLE_LIBFUZZER "Link the fuzz targets with libFuzzer (clang only)" OFF)
option(DAUERCOLLECT_BUILD_TESTS "Build the DauerCollect test suite" ${DAUERCOLLECT_IS_TOP_LEVEL})
option(DAUERCOLLECT_BUILD_APP "Build the DauerCollect executable" ${DAUERCOLLECT_IS_TOP_LEVEL})

set(CMAKE_CXX_EXTENSIONS OFF)

# Global, not per-target: clangd needs the app and tests in compile_commands.json, not just
# the library. As a property on a single target, the others were left out of the index
# whenever someone configured without a preset.
if(DAUERCOLLECT_IS_TOP_LEVEL)
  set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

if(DAUERCOLLECT_CLANG_GCC_ARG)
  message(
    STATUS
    "Clang tools aligned with GCC installation at ${DAUERCOLLECT_GCC_INSTALL_DIR}"
  )
endif()

set(
  DAUERCOLLECT_LIBRARY_SOURCES
  src/acquisition/j1939.cpp
  src/acquisition/simulated_reading_source.cpp
  src/app/collector.cpp
  src/app/config.cpp
  src/domain/equipment.cpp
  src/domain/reading.cpp
  src/domain/sequence_generator.cpp
  src/domain/spn.cpp
  src/domain/timestamp.cpp
  src/platform/crc32.cpp
  src/platform/logging.cpp
  src/platform/number_scanning.cpp
  src/queue/in_memory_reading_queue.cpp
  src/queue/journal_file.cpp
  src/queue/journal_format.cpp
  src/queue/journal_reading_queue.cpp
  src/serialization/reading_json.cpp
  src/uplink/mqtt_codec.cpp
  src/uplink/reconnect_backoff.cpp
)

set(
  DAUERCOLLECT_INTERNAL_HEADERS
  src/queue/journal_file.hpp
  src/queue/journal_format.hpp
  src/uplink/reconnect_backoff.hpp
)

set(
  DAUERCOLLECT_PUBLIC_HEADERS
  include/dauercollect/acquisition/j1939.hpp
  include/dauercollect/acquisition/reading_source.hpp
  include/dauercollect/acquisition/simulated_reading_source.hpp
  include/dauercollect/app/collector.hpp
  include/dauercollect/app/config.hpp
  include/dauercollect/domain/equipment.hpp
  include/dauercollect/domain/reading.hpp
  include/dauercollect/domain/sequence_generator.hpp
  include/dauercollect/domain/spn.hpp
  include/dauercollect/domain/timestamp.hpp
  include/dauercollect/platform/crc32.hpp
  include/dauercollect/platform/logging.hpp
  include/dauercollect/platform/number_scanning.hpp
  include/dauercollect/platform/posix_error.hpp
  include/dauercollect/queue/in_memory_reading_queue.hpp
  include/dauercollect/queue/journal_reading_queue.hpp
  include/dauercollect/queue/reading_queue.hpp
  include/dauercollect/serialization/reading_json.hpp
  include/dauercollect/uplink/mqtt_codec.hpp
  include/dauercollect/uplink/reading_publisher.hpp
)

# Linux-only adapters: CAN socket and MQTT uplink TCP socket. Kept in a separate list
# because the core, tests, and static gates must remain valid on any platform; only the
# adapters are omitted outside Linux, not the entire library build.
set(
  DAUERCOLLECT_LINUX_SOURCES
  src/acquisition/socketcan_io.cpp
  src/acquisition/socketcan_reading_source.cpp
  src/platform/signal_handling.cpp
  src/uplink/mqtt_reading_publisher.cpp
  src/uplink/tcp_transport.cpp
)

set(
  DAUERCOLLECT_LINUX_INTERNAL_HEADERS
  src/acquisition/socketcan_io.hpp
  src/uplink/tcp_transport.hpp
)

set(
  DAUERCOLLECT_LINUX_HEADERS
  include/dauercollect/acquisition/socketcan_reading_source.hpp
  include/dauercollect/platform/signal_handling.hpp
  include/dauercollect/uplink/mqtt_reading_publisher.hpp
)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(DAUERCOLLECT_HAS_LINUX_ADAPTERS ON)
  list(APPEND DAUERCOLLECT_LIBRARY_SOURCES ${DAUERCOLLECT_LINUX_SOURCES})
  list(APPEND DAUERCOLLECT_PUBLIC_HEADERS ${DAUERCOLLECT_LINUX_HEADERS})
  list(APPEND DAUERCOLLECT_INTERNAL_HEADERS ${DAUERCOLLECT_LINUX_INTERNAL_HEADERS})
else()
  set(DAUERCOLLECT_HAS_LINUX_ADAPTERS OFF)
  message(
    STATUS
    "Platform without SocketCAN/POSIX: CAN and MQTT adapters are excluded from this build"
  )
endif()

set(DAUERCOLLECT_APP_SOURCES apps/dauercollect.cpp)

# One executable per area rather than a single monolithic binary: failures pinpoint the
# layer before even opening the output, and `ctest -L` runs only what matters during
# development.
set(
  DAUERCOLLECT_TEST_SUITES
  domain
  serialization
  queue
  acquisition
  uplink
  app
)

# The crash-safety test relies on `fork` and `SIGKILL`; include it only where available.
if(DAUERCOLLECT_HAS_LINUX_ADAPTERS)
  list(APPEND DAUERCOLLECT_TEST_SUITES crash_safety)
endif()

set(DAUERCOLLECT_TEST_SOURCES "")
foreach(suite IN LISTS DAUERCOLLECT_TEST_SUITES)
  list(APPEND DAUERCOLLECT_TEST_SOURCES tests/${suite}_tests.cpp)
endforeach()

set(
  DAUERCOLLECT_TEST_HEADERS
  tests/support/test_harness.hpp
  tests/support/reading_fixtures.hpp
  tests/support/temporary_directory.hpp
)

# Fuzz targets. Each is an `LLVMFuzzerTestOneInput` with explicit properties rather than
# merely "did not crash" (docs/engineering/05-verification-and-ci.md, section 2). Without
# libFuzzer (GCC, Valgrind, debug presets), the same target links against
# fuzz/support/standalone_main.cpp and runs once over every file in the versioned corpus:
# this turns every past finding into a deterministic regression test in every CTest job.
set(
  DAUERCOLLECT_FUZZ_TARGETS
  config
  j1939
  journal_record
  journal_replay
  mqtt_codec
  platform
  reading_roundtrip
)

set(DAUERCOLLECT_FUZZ_SOURCES "")
foreach(fuzz_target IN LISTS DAUERCOLLECT_FUZZ_TARGETS)
  list(APPEND DAUERCOLLECT_FUZZ_SOURCES fuzz/${fuzz_target}_fuzz.cpp)
endforeach()

set(DAUERCOLLECT_FUZZ_SUPPORT_SOURCES fuzz/support/standalone_main.cpp)
set(DAUERCOLLECT_FUZZ_HEADERS fuzz/support/fuzz_input.hpp)

set(
  DAUERCOLLECT_ALL_CXX_FILES
  ${DAUERCOLLECT_PUBLIC_HEADERS}
  ${DAUERCOLLECT_INTERNAL_HEADERS}
  ${DAUERCOLLECT_LIBRARY_SOURCES}
  ${DAUERCOLLECT_APP_SOURCES}
  ${DAUERCOLLECT_TEST_HEADERS}
  ${DAUERCOLLECT_TEST_SOURCES}
  ${DAUERCOLLECT_FUZZ_HEADERS}
  ${DAUERCOLLECT_FUZZ_SOURCES}
  ${DAUERCOLLECT_FUZZ_SUPPORT_SOURCES}
)

set(
  DAUERCOLLECT_TIDY_FILES
  ${DAUERCOLLECT_LIBRARY_SOURCES}
  ${DAUERCOLLECT_APP_SOURCES}
  ${DAUERCOLLECT_TEST_SOURCES}
  ${DAUERCOLLECT_FUZZ_SOURCES}
  ${DAUERCOLLECT_FUZZ_SUPPORT_SOURCES}
)

include(Warnings)
include(Sanitizers)
include(Hardening)
include(Coverage)

if(DAUERCOLLECT_ENABLE_LIBFUZZER AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "DAUERCOLLECT_ENABLE_LIBFUZZER requires clang")
endif()

# Single target configuration point. Previously, warnings and sanitizers were repeated per
# target; any new target (adapter, second test binary) would silently miss sanitizers if
# someone forgot to copy the block.
function(dauercollect_configure_target target_name)
  dauercollect_enable_strict_warnings(${target_name})

  if(DAUERCOLLECT_ENABLE_SANITIZERS)
    dauercollect_enable_sanitizers(${target_name})
  endif()

  if(DAUERCOLLECT_ENABLE_HARDENING)
    dauercollect_enable_hardening(${target_name})
  endif()

  if(DAUERCOLLECT_ENABLE_COVERAGE)
    dauercollect_enable_coverage(${target_name})
  endif()

  # libFuzzer instrumentation on *every* target, including the library: without it in the
  # code under test, the fuzzer only sees the harness itself and explores blindly. The
  # libFuzzer `main` is linked only into fuzz executables (-fsanitize=fuzzer, below).
  if(DAUERCOLLECT_ENABLE_LIBFUZZER)
    target_compile_options(${target_name} PRIVATE -fsanitize=fuzzer-no-link)
  endif()
endfunction()

add_library(dauercollect)
add_library(DauerCollect::dauercollect ALIAS dauercollect)

target_sources(
  dauercollect
  PRIVATE
    ${DAUERCOLLECT_LIBRARY_SOURCES}
  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES ${DAUERCOLLECT_PUBLIC_HEADERS}
)

target_compile_features(dauercollect PUBLIC cxx_std_23)
set_target_properties(dauercollect PROPERTIES CXX_EXTENSIONS OFF)
dauercollect_configure_target(dauercollect)

if(DAUERCOLLECT_BUILD_APP)
  add_executable(dauercollect_app ${DAUERCOLLECT_APP_SOURCES})
  target_link_libraries(dauercollect_app PRIVATE DauerCollect::dauercollect)
  dauercollect_configure_target(dauercollect_app)
endif()

if(DAUERCOLLECT_BUILD_TESTS)
  enable_testing()

  foreach(suite IN LISTS DAUERCOLLECT_TEST_SUITES)
    add_executable(dauercollect_${suite}_tests tests/${suite}_tests.cpp)
    target_link_libraries(dauercollect_${suite}_tests PRIVATE DauerCollect::dauercollect)
    # The test harness lives in tests/support and is not a public library header.
    target_include_directories(dauercollect_${suite}_tests PRIVATE ${PROJECT_SOURCE_DIR}/tests)
    dauercollect_configure_target(dauercollect_${suite}_tests)

    add_test(NAME ${suite}_tests COMMAND dauercollect_${suite}_tests)
    set_tests_properties(${suite}_tests PROPERTIES LABELS "unit;${suite}")
  endforeach()

  # The durability proof is not a unit test: it spawns a child process, kills it with
  # SIGKILL, and reopens the journal. A separate label lets developers run only it
  # (`ctest -L integration`) or only the rest (`ctest -L unit`).
  if(TARGET dauercollect_crash_safety_tests)
    set_tests_properties(
      crash_safety_tests
      PROPERTIES LABELS "integration;durability" TIMEOUT 120
    )
  endif()

  # Labels: `fuzz` to run only fuzz regressions (`ctest -L fuzz`), the target name, and the
  # requirement IDs each target verifies (docs/engineering/05-verification-and-ci.md,
  # section 6).
  set(DAUERCOLLECT_FUZZ_LABELS_config "RF-34")
  set(DAUERCOLLECT_FUZZ_LABELS_j1939 "RF-01;RF-02;F-05;RNF-51")
  set(DAUERCOLLECT_FUZZ_LABELS_journal_record "RNF-04")
  set(DAUERCOLLECT_FUZZ_LABELS_journal_replay "RF-15;RNF-04")
  set(DAUERCOLLECT_FUZZ_LABELS_mqtt_codec "RF-13;RNF-51")
  set(DAUERCOLLECT_FUZZ_LABELS_platform "RNF-04;RNF-51")
  set(DAUERCOLLECT_FUZZ_LABELS_reading_roundtrip "RNF-04")

  # Without libFuzzer, the `main` in fuzz/support/ is shared across all targets: compile it
  # once as an object library. As a direct source on each target, it appeared once per
  # target in compile_commands.json and clang-tidy in the static job analyzed it repeatedly.
  # It does not link the library, so it does not inherit the standard and declares C++23.
  if(NOT DAUERCOLLECT_ENABLE_LIBFUZZER)
    add_library(dauercollect_fuzz_standalone OBJECT ${DAUERCOLLECT_FUZZ_SUPPORT_SOURCES})
    target_compile_features(dauercollect_fuzz_standalone PRIVATE cxx_std_23)
    dauercollect_configure_target(dauercollect_fuzz_standalone)
  endif()

  foreach(fuzz_target IN LISTS DAUERCOLLECT_FUZZ_TARGETS)
    set(fuzz_executable dauercollect_${fuzz_target}_fuzz)
    set(fuzz_corpus ${PROJECT_SOURCE_DIR}/fuzz/corpus/${fuzz_target})

    add_executable(${fuzz_executable} fuzz/${fuzz_target}_fuzz.cpp)
    target_link_libraries(${fuzz_executable} PRIVATE DauerCollect::dauercollect)
    target_include_directories(${fuzz_executable} PRIVATE ${PROJECT_SOURCE_DIR}/fuzz)
    dauercollect_configure_target(${fuzz_executable})

    if(DAUERCOLLECT_ENABLE_LIBFUZZER)
      target_link_options(${fuzz_executable} PRIVATE -fsanitize=fuzzer)
      # -runs=0: replay the corpus only, without mutating. Exploration belongs to the CI
      # `fuzz` job (ci/jobs/fuzz.sh) with a fixed seed.
      add_test(NAME fuzz_${fuzz_target} COMMAND ${fuzz_executable} -runs=0 ${fuzz_corpus})
    else()
      target_link_libraries(${fuzz_executable} PRIVATE dauercollect_fuzz_standalone)
      add_test(NAME fuzz_${fuzz_target} COMMAND ${fuzz_executable} ${fuzz_corpus})
    endif()

    set_tests_properties(
      fuzz_${fuzz_target}
      PROPERTIES LABELS "fuzz;regression;${fuzz_target};${DAUERCOLLECT_FUZZ_LABELS_${fuzz_target}}"
    )
  endforeach()
endif()

include(StaticAnalysis)

if(DAUERCOLLECT_IS_TOP_LEVEL AND DAUERCOLLECT_BUILD_APP)
  include(Packaging)
endif()
