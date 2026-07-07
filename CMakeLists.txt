cmake_minimum_required(VERSION 3.25)

project(
  DauerCollect
  VERSION 0.1.0
  DESCRIPTION "Coletor resiliente de telemetria CAN/J1939 para equipamentos agricolas"
  LANGUAGES CXX
)

option(DAUERCOLLECT_ENABLE_SANITIZERS "Enable address and undefined behavior sanitizers" OFF)
option(DAUERCOLLECT_ENABLE_CLANG_TIDY "Run clang-tidy during compilation" OFF)

set(CMAKE_CXX_EXTENSIONS OFF)

set(
  DAUERCOLLECT_LIBRARY_SOURCES
  src/domain/equipment.cpp
  src/domain/reading.cpp
  src/domain/spn.cpp
)

set(
  DAUERCOLLECT_PUBLIC_HEADERS
  include/dauercollect/acquisition/reading_source.hpp
  include/dauercollect/domain/equipment.hpp
  include/dauercollect/domain/reading.hpp
  include/dauercollect/domain/spn.hpp
  include/dauercollect/queue/reading_queue.hpp
  include/dauercollect/uplink/reading_publisher.hpp
)

set(DAUERCOLLECT_APP_SOURCES apps/dauercollect.cpp)
set(DAUERCOLLECT_TEST_SOURCES tests/domain_tests.cpp)

set(
  DAUERCOLLECT_ALL_CXX_FILES
  ${DAUERCOLLECT_PUBLIC_HEADERS}
  ${DAUERCOLLECT_LIBRARY_SOURCES}
  ${DAUERCOLLECT_APP_SOURCES}
  ${DAUERCOLLECT_TEST_SOURCES}
)

set(
  DAUERCOLLECT_TIDY_FILES
  ${DAUERCOLLECT_LIBRARY_SOURCES}
  ${DAUERCOLLECT_APP_SOURCES}
  ${DAUERCOLLECT_TEST_SOURCES}
)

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
set_target_properties(
  dauercollect
  PROPERTIES
    CXX_EXTENSIONS OFF
    EXPORT_COMPILE_COMMANDS ON
)

function(dauercollect_enable_strict_warnings target_name)
  if(MSVC)
    target_compile_options(${target_name} PRIVATE /W4 /WX /permissive-)
  else()
    target_compile_options(
      ${target_name}
      PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Wconversion
        -Wsign-conversion
        -Wshadow
        -Wdouble-promotion
        -Wformat=2
        -Wundef
        -Wcast-align
        -Wold-style-cast
        -Woverloaded-virtual
        -Wnull-dereference
        -Wimplicit-fallthrough
        -Werror
    )

    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU")
      target_compile_options(
        ${target_name}
        PRIVATE
          -Wduplicated-cond
          -Wduplicated-branches
          -Wlogical-op
          -Wuseless-cast
      )
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
      target_compile_options(
        ${target_name}
        PRIVATE
          -Wextra-semi
          -Wnewline-eof
          -Wdocumentation
      )
    endif()
  endif()
endfunction()

dauercollect_enable_strict_warnings(dauercollect)

if(DAUERCOLLECT_ENABLE_SANITIZERS AND NOT MSVC)
  target_compile_options(dauercollect PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(dauercollect PRIVATE -fsanitize=address,undefined)
endif()

add_executable(dauercollect_app ${DAUERCOLLECT_APP_SOURCES})
target_link_libraries(dauercollect_app PRIVATE DauerCollect::dauercollect)
dauercollect_enable_strict_warnings(dauercollect_app)

if(DAUERCOLLECT_ENABLE_SANITIZERS AND NOT MSVC)
  target_compile_options(dauercollect_app PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(dauercollect_app PRIVATE -fsanitize=address,undefined)
endif()

enable_testing()

add_executable(dauercollect_domain_tests ${DAUERCOLLECT_TEST_SOURCES})
target_link_libraries(dauercollect_domain_tests PRIVATE DauerCollect::dauercollect)
dauercollect_enable_strict_warnings(dauercollect_domain_tests)

if(DAUERCOLLECT_ENABLE_SANITIZERS AND NOT MSVC)
  target_compile_options(dauercollect_domain_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(dauercollect_domain_tests PRIVATE -fsanitize=address,undefined)
endif()

add_test(NAME domain_tests COMMAND dauercollect_domain_tests)

find_program(CLANG_FORMAT_EXE NAMES clang-format)
if(CLANG_FORMAT_EXE)
  add_custom_target(
    format
    COMMAND ${CLANG_FORMAT_EXE} -i ${DAUERCOLLECT_ALL_CXX_FILES}
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    COMMENT "Formatting C++ sources with clang-format"
  )

  add_custom_target(
    check-format
    COMMAND ${CLANG_FORMAT_EXE} --dry-run --Werror ${DAUERCOLLECT_ALL_CXX_FILES}
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    COMMENT "Checking C++ formatting with clang-format"
  )
endif()

find_program(CLANG_TIDY_EXE NAMES clang-tidy)
if(DAUERCOLLECT_ENABLE_CLANG_TIDY)
  if(NOT CLANG_TIDY_EXE)
    message(FATAL_ERROR "DAUERCOLLECT_ENABLE_CLANG_TIDY is ON, but clang-tidy was not found")
  endif()

  set(
    DAUERCOLLECT_CLANG_TIDY_COMMAND
    ${CLANG_TIDY_EXE}
    --config-file=${CMAKE_SOURCE_DIR}/.clang-tidy
    --extra-arg=-Wno-unknown-warning-option
  )

  set_target_properties(
    dauercollect
    dauercollect_app
    dauercollect_domain_tests
    PROPERTIES CXX_CLANG_TIDY "${DAUERCOLLECT_CLANG_TIDY_COMMAND}"
  )
endif()

if(CLANG_TIDY_EXE)
  add_custom_target(
    tidy
    COMMAND
      ${CLANG_TIDY_EXE}
      -p ${CMAKE_BINARY_DIR}
      --quiet
      --extra-arg=-Wno-unknown-warning-option
      ${DAUERCOLLECT_TIDY_FILES}
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    COMMENT "Running clang-tidy over project sources"
  )
endif()
