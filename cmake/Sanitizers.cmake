# Address + undefined behavior sanitizers, enabled by DAUERCOLLECT_ENABLE_SANITIZERS.

function(dauercollect_enable_sanitizers target_name)
  if(MSVC)
    return()
  endif()

  # -fno-sanitize-recover=all makes this preset a real gate. By default UBSan only prints a
  # diagnostic and lets execution continue: the binary exits 0 and `ctest --preset debug-asan`
  # passes despite detecting undefined behavior. With this flag, the first hit aborts and
  # fails the test.
  target_compile_options(
    ${target_name}
    PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
  )
  target_link_options(${target_name} PRIVATE -fsanitize=address,undefined)
endfunction()
