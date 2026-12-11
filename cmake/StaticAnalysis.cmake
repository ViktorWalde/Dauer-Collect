# Portoes estaticos: clang-format, clang-tidy e cppcheck. So no build de topo.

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
    #
    # Com DAUERCOLLECT_TIDY_CACHE_DIR, cada analise passa por ci/tidy_cache.py, que guarda o
    # veredito de sucesso fora do build/ e o reaproveita entre containers da CI. A chave
    # cobre as mesmas entradas deste DEPENDS, listadas em tidy-inputs.txt.
    set(DAUERCOLLECT_TIDY_CACHE_DIR "" CACHE PATH "Cache de resultado do clang-tidy (vazio = desligado)")
    set(tidy_launcher "")
    if(DAUERCOLLECT_TIDY_CACHE_DIR)
      find_package(Python3 REQUIRED COMPONENTS Interpreter)
      set(tidy_inputs_file "${PROJECT_BINARY_DIR}/tidy-inputs.txt")
      set(tidy_inputs ${DAUERCOLLECT_PUBLIC_HEADERS} ${DAUERCOLLECT_TEST_HEADERS} ${DAUERCOLLECT_FUZZ_HEADERS} ${PROJECT_SOURCE_DIR}/.clang-tidy)
      list(JOIN tidy_inputs "\n" tidy_inputs_text)
      file(WRITE "${tidy_inputs_file}" "${tidy_inputs_text}\n")
    endif()

    set(DAUERCOLLECT_TIDY_STAMPS "")
    foreach(tidy_source IN LISTS DAUERCOLLECT_TIDY_FILES)
      if(DAUERCOLLECT_TIDY_CACHE_DIR)
        set(
          tidy_launcher
          ${Python3_EXECUTABLE}
          -I
          ${PROJECT_SOURCE_DIR}/ci/tidy_cache.py
          --cache-dir
          ${DAUERCOLLECT_TIDY_CACHE_DIR}
          --inputs-file
          ${tidy_inputs_file}
          --source
          ${tidy_source}
          --build-dir
          ${PROJECT_BINARY_DIR}
          --
        )
      endif()
      set(tidy_stamp "${PROJECT_BINARY_DIR}/tidy-stamps/${tidy_source}.stamp")
      cmake_path(GET tidy_stamp PARENT_PATH tidy_stamp_dir)

      add_custom_command(
        OUTPUT ${tidy_stamp}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${tidy_stamp_dir}
        COMMAND
          ${tidy_launcher}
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
          ${DAUERCOLLECT_FUZZ_HEADERS}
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

  # cppcheck: segundo analisador estatico, com motor proprio (nao e clang). Pega classes de
  # erro diferentes das do clang-tidy -- fluxo de valor entre funcoes, recurso nao liberado
  # em caminho de erro. Fica fora de `gates` porque sua versao vem do distro e nao ha wheel
  # fixavel como a do clang; o veredito e o da imagem da CI (ci/image), onde a versao e fixa.
  find_program(DAUERCOLLECT_CPPCHECK_EXE NAMES cppcheck)
  if(DAUERCOLLECT_CPPCHECK_EXE)
    add_custom_target(
      cppcheck
      COMMAND
        ${DAUERCOLLECT_CPPCHECK_EXE}
        --project=${PROJECT_BINARY_DIR}/compile_commands.json
        --enable=warning,performance,portability
        --inline-suppr
        --error-exitcode=1
        --quiet
        --suppressions-list=${PROJECT_SOURCE_DIR}/cmake/cppcheck-suppressions.txt
        -i${PROJECT_BINARY_DIR}
      WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
      COMMENT "Analise estatica com cppcheck"
      VERBATIM
    )
  else()
    message(STATUS "cppcheck nao encontrado: alvo 'cppcheck' inativo")
    dauercollect_add_unavailable_tool_target(cppcheck cppcheck)
  endif()

  # Um alvo para os dois portoes estaticos, para a rotina de fechar mudanca nao depender
  # de lembrar a lista certa de alvos na ordem certa.
  add_custom_target(gates COMMENT "Rodando portoes estaticos: check-format e tidy")
  add_dependencies(gates check-format tidy)
endif()
