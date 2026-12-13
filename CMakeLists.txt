cmake_minimum_required(VERSION 3.25)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# Roda antes de project(): ver o comentario dentro do modulo.
include(GccInstallDir)

project(
  DauerCollect
  VERSION 0.1.0
  DESCRIPTION "Coletor resiliente de telemetria CAN/J1939 para equipamentos agricolas"
  LANGUAGES CXX
)

# Verdadeiro apenas quando este CMakeLists e a raiz do build, e falso quando o projeto e
# consumido via add_subdirectory/FetchContent. Testes e alvos de ferramenta so fazem
# sentido no primeiro caso; impo-los a um consumidor seria invasivo.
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

# Global, nao por alvo: o clangd precisa de app e testes no compile_commands.json, nao so
# da biblioteca. Como propriedade de um unico alvo, os demais ficavam de fora do indice
# sempre que alguem configurasse sem o preset.
if(DAUERCOLLECT_IS_TOP_LEVEL)
  set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

if(DAUERCOLLECT_CLANG_GCC_ARG)
  message(
    STATUS
    "Ferramentas clang alinhadas com a instalacao de GCC em ${DAUERCOLLECT_GCC_INSTALL_DIR}"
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
  src/queue/journal_reading_queue.cpp
  src/serialization/reading_json.cpp
  src/uplink/mqtt_codec.cpp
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

# Adaptadores que so existem sobre Linux: socket CAN e socket TCP do uplink MQTT. Ficam
# em lista separada porque o nucleo, os testes e os portoes estaticos devem continuar
# valendo em qualquer plataforma; e o binario que perde adaptador fora do Linux, nao a
# biblioteca inteira que perde build.
set(
  DAUERCOLLECT_LINUX_SOURCES
  src/acquisition/socketcan_reading_source.cpp
  src/platform/signal_handling.cpp
  src/uplink/mqtt_reading_publisher.cpp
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
else()
  set(DAUERCOLLECT_HAS_LINUX_ADAPTERS OFF)
  message(
    STATUS
    "Plataforma sem SocketCAN/POSIX: adaptadores de CAN e MQTT ficam fora deste build"
  )
endif()

set(DAUERCOLLECT_APP_SOURCES apps/dauercollect.cpp)

# Um executavel por area, e nao um binario unico: a falha aponta a camada antes de abrir
# a saida, e `ctest -L` roda so o que interessa durante o desenvolvimento.
set(
  DAUERCOLLECT_TEST_SUITES
  domain
  serialization
  queue
  acquisition
  uplink
  app
)

# O teste de queda depende de `fork` e `SIGKILL`; entra na lista so onde existem.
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

# Alvos de fuzz. Cada um e um `LLVMFuzzerTestOneInput` com propriedades explicitas, e nao so
# "nao travou" (05-verificacao-e-ci.md, secao 2). Sem libFuzzer (gcc, Valgrind, presets
# debug) o mesmo alvo e linkado com fuzz/support/standalone_main.cpp e roda uma vez cada
# arquivo do corpus versionado: e o que transforma todo achado antigo em regressao
# deterministica, em todo job que roda o CTest.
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
  message(FATAL_ERROR "DAUERCOLLECT_ENABLE_LIBFUZZER exige clang")
endif()

# Ponto unico de configuracao de alvo. Antes, warnings e sanitizers eram repetidos alvo a
# alvo; um alvo novo (adaptador, segundo binario de teste) nascia sem sanitizer se alguem
# esquecesse de copiar o bloco, e sem aviso nenhum de que ficou de fora.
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

  # Instrumentacao do libFuzzer em *todo* alvo, biblioteca inclusive: sem ela no codigo sob
  # teste o fuzzer so enxerga o proprio alvo e explora as cegas. O `main` do libFuzzer entra
  # so no link dos alvos de fuzz (-fsanitize=fuzzer, mais abaixo).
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
    # O harness de teste vive em tests/support e nao e header publico da biblioteca.
    target_include_directories(dauercollect_${suite}_tests PRIVATE ${PROJECT_SOURCE_DIR}/tests)
    dauercollect_configure_target(dauercollect_${suite}_tests)

    add_test(NAME ${suite}_tests COMMAND dauercollect_${suite}_tests)
    set_tests_properties(${suite}_tests PROPERTIES LABELS "unit;${suite}")
  endforeach()

  # A prova de durabilidade nao e um teste de unidade: ela cria um processo, mata com
  # SIGKILL e reabre o arquivo. O rotulo separado permite rodar so ela (`ctest -L
  # integration`) ou so o resto (`ctest -L unit`) durante o desenvolvimento.
  if(TARGET dauercollect_crash_safety_tests)
    set_tests_properties(
      crash_safety_tests
      PROPERTIES LABELS "integration;durability" TIMEOUT 120
    )
  endif()

  # Rotulos: `fuzz` para rodar so a regressao (`ctest -L fuzz`), o nome do alvo, e os
  # identificadores que cada alvo verifica (05-verificacao-e-ci.md, secao 6).
  set(DAUERCOLLECT_FUZZ_LABELS_config "RF-34")
  set(DAUERCOLLECT_FUZZ_LABELS_j1939 "RF-01;RF-02;F-05;RNF-51")
  set(DAUERCOLLECT_FUZZ_LABELS_journal_record "RNF-04")
  set(DAUERCOLLECT_FUZZ_LABELS_journal_replay "RF-15;RNF-04")
  set(DAUERCOLLECT_FUZZ_LABELS_mqtt_codec "RF-13;RNF-51")
  set(DAUERCOLLECT_FUZZ_LABELS_platform "RNF-04;RNF-51")
  set(DAUERCOLLECT_FUZZ_LABELS_reading_roundtrip "RNF-04")

  # Sem libFuzzer, o `main` de fuzz/support/ e o mesmo em todos os alvos: compila uma vez,
  # numa biblioteca de objetos. Como fonte de cada alvo, ele aparecia uma vez por alvo no
  # compile_commands.json, e o clang-tidy do job static o analisava outras tantas vezes. Nao
  # usa a biblioteca, entao nao herda dela o padrao: declara o mesmo C++23.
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
      # -runs=0: so executa o corpus, sem mutar. Explorar e o job `fuzz` da CI
      # (ci/jobs/fuzz.sh), com semente fixa.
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
