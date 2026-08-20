cmake_minimum_required(VERSION 3.25)

# Descobre o diretorio da instalacao de GCC que fornece a libstdc++ deste build.
#
# clang, clang-tidy e clangd nao trazem headers de C++ nem libstdc++ proprios: usam os da
# instalacao de GCC de maior versao que encontrarem. Quando existe um diretorio de GCC mais
# novo sem libstdc++ (ex.: libgcc-N-dev ou gfortran-N instalados sem libstdc++-N-dev), eles
# selecionam essa versao e falham em achar tanto os headers quanto -lstdc++. Passar
# --gcc-install-dir explicitamente alinha as ferramentas clang ao mesmo GCC que compila o
# projeto, em vez de fixar um caminho na mao.
#
# A pergunta vai sempre ao g++, nunca ao compilador do build: clang++ responderia com a
# instalacao que ele proprio escolheu errado, que e justamente o que se quer corrigir.
#
# Tudo isto roda antes de project() de proposito: o teste de ABI do compilador acontece
# dentro de project(), e opcao por alvo chegaria tarde demais para ele.
function(dauercollect_detect_gcc_install_dir out_var)
  set(${out_var} "" PARENT_SCOPE)

  find_program(DAUERCOLLECT_GXX_EXE NAMES g++)
  if(NOT DAUERCOLLECT_GXX_EXE)
    return()
  endif()

  execute_process(
    COMMAND ${DAUERCOLLECT_GXX_EXE} -print-libgcc-file-name
    OUTPUT_VARIABLE libgcc_path
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE query_result
  )

  if(NOT query_result EQUAL 0 OR NOT EXISTS "${libgcc_path}")
    return()
  endif()

  cmake_path(GET libgcc_path PARENT_PATH gcc_install_dir)
  set(${out_var} "${gcc_install_dir}" PARENT_SCOPE)
endfunction()

dauercollect_detect_gcc_install_dir(DAUERCOLLECT_GCC_INSTALL_DIR)

set(DAUERCOLLECT_CLANG_GCC_ARG "")
if(DAUERCOLLECT_GCC_INSTALL_DIR)
  set(DAUERCOLLECT_CLANG_GCC_ARG "--gcc-install-dir=${DAUERCOLLECT_GCC_INSTALL_DIR}")
endif()

# Somente o clang aceita a flag; o g++ nao a conhece. O compilador ainda nao foi
# identificado neste ponto, entao a decisao usa o que o preset ou o ambiente pediu.
if(DAUERCOLLECT_CLANG_GCC_ARG AND "${CMAKE_CXX_COMPILER}$ENV{CXX}" MATCHES "clang")
  set(CMAKE_CXX_FLAGS_INIT "${DAUERCOLLECT_CLANG_GCC_ARG}")
endif()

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

set(
  DAUERCOLLECT_ALL_CXX_FILES
  ${DAUERCOLLECT_PUBLIC_HEADERS}
  ${DAUERCOLLECT_LIBRARY_SOURCES}
  ${DAUERCOLLECT_APP_SOURCES}
  ${DAUERCOLLECT_TEST_HEADERS}
  ${DAUERCOLLECT_TEST_SOURCES}
)

set(
  DAUERCOLLECT_TIDY_FILES
  ${DAUERCOLLECT_LIBRARY_SOURCES}
  ${DAUERCOLLECT_APP_SOURCES}
  ${DAUERCOLLECT_TEST_SOURCES}
)

function(dauercollect_enable_strict_warnings target_name)
  if(MSVC)
    target_compile_options(${target_name} PRIVATE /W4 /WX /permissive-)
    return()
  endif()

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
      -Wcast-qual
      -Wold-style-cast
      -Woverloaded-virtual
      # O nucleo depende de classes base polimorficas (as portas). Estas duas pegam
      # justamente o erro classico dessa forma: destrutor nao virtual na base e override
      # esquecido no adaptador, que silenciosamente vira sobrecarga nova.
      -Wnon-virtual-dtor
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
        -Wsuggest-override
    )
  elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(
      ${target_name}
      PRIVATE
        -Wextra-semi
        -Wnewline-eof
        -Wdocumentation
        -Winconsistent-missing-override
    )
  endif()
endfunction()

function(dauercollect_enable_sanitizers target_name)
  if(MSVC)
    return()
  endif()

  # -fno-sanitize-recover=all e o que torna o preset um portao de verdade. Por padrao o
  # UBSan apenas imprime o diagnostico e deixa o processo seguir: o binario termina com
  # codigo 0 e o `ctest --preset debug-asan` passa mesmo tendo detectado comportamento
  # indefinido. Com esta flag, a primeira deteccao aborta e o teste reprova.
  target_compile_options(
    ${target_name}
    PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
  )
  target_link_options(${target_name} PRIVATE -fsanitize=address,undefined)
endfunction()

# Ponto unico de configuracao de alvo. Antes, warnings e sanitizers eram repetidos alvo a
# alvo; um alvo novo (adaptador, segundo binario de teste) nascia sem sanitizer se alguem
# esquecesse de copiar o bloco, e sem aviso nenhum de que ficou de fora.
function(dauercollect_configure_target target_name)
  dauercollect_enable_strict_warnings(${target_name})

  if(DAUERCOLLECT_ENABLE_SANITIZERS)
    dauercollect_enable_sanitizers(${target_name})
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
endif()

# Alvo indisponivel nao pode ser alvo ausente. Sem isto, `--target check-format` numa
# maquina sem clang-format falha com "unknown target", que se le como erro de digitacao;
# a rotina documentada no README passava a nao existir em silencio.
function(dauercollect_add_unavailable_tool_target target_name tool_name)
  add_custom_target(
    ${target_name}
    COMMAND
      ${CMAKE_COMMAND} -E echo
      "Alvo '${target_name}' indisponivel: '${tool_name}' nao foi encontrado no PATH."
    COMMAND
      ${CMAKE_COMMAND} -E echo
      "Instale '${tool_name}' e rode o configure de novo para reativar este portao."
    COMMAND ${CMAKE_COMMAND} -E false
    COMMENT "Portao '${target_name}' indisponivel: falta ${tool_name}"
    VERBATIM
  )
endfunction()

if(DAUERCOLLECT_IS_TOP_LEVEL)
  find_program(DAUERCOLLECT_CLANG_FORMAT_EXE NAMES clang-format)
  if(DAUERCOLLECT_CLANG_FORMAT_EXE)
    add_custom_target(
      format
      COMMAND ${DAUERCOLLECT_CLANG_FORMAT_EXE} -i ${DAUERCOLLECT_ALL_CXX_FILES}
      WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
      COMMENT "Formatting C++ sources with clang-format"
      VERBATIM
    )

    add_custom_target(
      check-format
      COMMAND
        ${DAUERCOLLECT_CLANG_FORMAT_EXE} --dry-run --Werror ${DAUERCOLLECT_ALL_CXX_FILES}
      WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
      COMMENT "Checking C++ formatting with clang-format"
      VERBATIM
    )
  else()
    message(STATUS "clang-format nao encontrado: alvos 'format' e 'check-format' inativos")
    dauercollect_add_unavailable_tool_target(format clang-format)
    dauercollect_add_unavailable_tool_target(check-format clang-format)
  endif()

  find_program(DAUERCOLLECT_CLANG_TIDY_EXE NAMES clang-tidy)

  # Argumentos comuns ao clang-tidy rodando durante a compilacao (preset debug-tidy) e ao
  # alvo `tidy`. Sem --gcc-install-dir, o clang-tidy nao acha a stdlib e transforma todo
  # arquivo em erro de parse, o que gera falso positivo em vez de silencio.
  set(DAUERCOLLECT_CLANG_TIDY_EXTRA_ARGS --extra-arg=-Wno-unknown-warning-option)
  if(DAUERCOLLECT_CLANG_GCC_ARG)
    list(APPEND DAUERCOLLECT_CLANG_TIDY_EXTRA_ARGS --extra-arg=${DAUERCOLLECT_CLANG_GCC_ARG})
  endif()

  if(DAUERCOLLECT_ENABLE_CLANG_TIDY)
    if(NOT DAUERCOLLECT_CLANG_TIDY_EXE)
      message(FATAL_ERROR "DAUERCOLLECT_ENABLE_CLANG_TIDY is ON, but clang-tidy was not found")
    endif()

    set(
      DAUERCOLLECT_CLANG_TIDY_COMMAND
      ${DAUERCOLLECT_CLANG_TIDY_EXE}
      --config-file=${PROJECT_SOURCE_DIR}/.clang-tidy
      ${DAUERCOLLECT_CLANG_TIDY_EXTRA_ARGS}
    )

    set_property(
      TARGET dauercollect
      PROPERTY CXX_CLANG_TIDY "${DAUERCOLLECT_CLANG_TIDY_COMMAND}"
    )
    if(TARGET dauercollect_app)
      set_property(
        TARGET dauercollect_app
        PROPERTY CXX_CLANG_TIDY "${DAUERCOLLECT_CLANG_TIDY_COMMAND}"
      )
    endif()
    if(TARGET dauercollect_domain_tests)
      set_property(
        TARGET dauercollect_domain_tests
        PROPERTY CXX_CLANG_TIDY "${DAUERCOLLECT_CLANG_TIDY_COMMAND}"
      )
    endif()
  endif()

  if(DAUERCOLLECT_CLANG_TIDY_EXE)
    # Um comando por arquivo, cada um com seu stamp, em vez de uma unica chamada com a
    # lista inteira. O clang-tidy nao paraleliza sozinho e reanalisa toda a libstdc++ por
    # arquivo; em serie, o portao levava ~40 s para seis arquivos e cresceria linearmente.
    # Como comandos independentes, o ninja distribui pelos jobs disponiveis e so refaz o
    # que ficou desatualizado, entao editar um arquivo custa uma analise, nao todas.
    #
    # A dependencia inclui todos os headers do projeto, e nao apenas o .cpp: o clang-tidy
    # nao produz depfile, e um stamp que ignorasse headers ficaria valido depois de uma
    # mudanca de header, escondendo aviso novo justamente onde ele apareceria.
    set(DAUERCOLLECT_TIDY_STAMPS "")
    foreach(tidy_source IN LISTS DAUERCOLLECT_TIDY_FILES)
      set(tidy_stamp "${PROJECT_BINARY_DIR}/tidy-stamps/${tidy_source}.stamp")
      cmake_path(GET tidy_stamp PARENT_PATH tidy_stamp_dir)

      add_custom_command(
        OUTPUT ${tidy_stamp}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${tidy_stamp_dir}
        COMMAND
          ${DAUERCOLLECT_CLANG_TIDY_EXE}
          -p ${PROJECT_BINARY_DIR}
          --quiet
          ${DAUERCOLLECT_CLANG_TIDY_EXTRA_ARGS}
          ${tidy_source}
        COMMAND ${CMAKE_COMMAND} -E touch ${tidy_stamp}
        DEPENDS
          ${PROJECT_SOURCE_DIR}/${tidy_source}
          ${DAUERCOLLECT_PUBLIC_HEADERS}
          ${DAUERCOLLECT_TEST_HEADERS}
          ${PROJECT_SOURCE_DIR}/.clang-tidy
        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
        COMMENT "clang-tidy: ${tidy_source}"
        VERBATIM
      )

      list(APPEND DAUERCOLLECT_TIDY_STAMPS ${tidy_stamp})
    endforeach()

    add_custom_target(tidy DEPENDS ${DAUERCOLLECT_TIDY_STAMPS})
  else()
    message(STATUS "clang-tidy nao encontrado: alvo 'tidy' inativo")
    dauercollect_add_unavailable_tool_target(tidy clang-tidy)
  endif()

  # Um alvo para os dois portoes estaticos, para a rotina de fechar mudanca nao depender
  # de lembrar a lista certa de alvos na ordem certa.
  add_custom_target(gates COMMENT "Rodando portoes estaticos: check-format e tidy")
  add_dependencies(gates check-format tidy)
endif()
