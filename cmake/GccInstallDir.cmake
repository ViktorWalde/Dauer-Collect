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
