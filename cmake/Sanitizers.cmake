# Address + undefined sanitizer, ligados por DAUERCOLLECT_ENABLE_SANITIZERS.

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
