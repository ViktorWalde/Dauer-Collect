cmake_minimum_required(VERSION 3.25)

project(
  DauerCollect
  VERSION 0.1.0
  DESCRIPTION "Coletor resiliente de telemetria CAN/J1939 para equipamentos agricolas"
  LANGUAGES CXX
)

option(DAUERCOLLECT_ENABLE_SANITIZERS "Enable address and undefined behavior sanitizers" OFF)

add_library(dauercollect)
add_library(DauerCollect::dauercollect ALIAS dauercollect)

target_sources(
  dauercollect
  PRIVATE
    src/domain/equipment.cpp
    src/domain/reading.cpp
    src/domain/spn.cpp
  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
      include/dauercollect/domain/equipment.hpp
      include/dauercollect/domain/reading.hpp
      include/dauercollect/domain/spn.hpp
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

add_executable(dauercollect_app apps/dauercollect.cpp)
target_link_libraries(dauercollect_app PRIVATE DauerCollect::dauercollect)
dauercollect_enable_strict_warnings(dauercollect_app)

if(DAUERCOLLECT_ENABLE_SANITIZERS AND NOT MSVC)
  target_compile_options(dauercollect_app PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(dauercollect_app PRIVATE -fsanitize=address,undefined)
endif()

enable_testing()

add_executable(dauercollect_domain_tests tests/domain_tests.cpp)
target_link_libraries(dauercollect_domain_tests PRIVATE DauerCollect::dauercollect)
dauercollect_enable_strict_warnings(dauercollect_domain_tests)

if(DAUERCOLLECT_ENABLE_SANITIZERS AND NOT MSVC)
  target_compile_options(dauercollect_domain_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(dauercollect_domain_tests PRIVATE -fsanitize=address,undefined)
endif()

add_test(NAME domain_tests COMMAND dauercollect_domain_tests)
