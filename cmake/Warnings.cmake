# Avisos tratados como erro, iguais para todos os alvos do projeto.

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
