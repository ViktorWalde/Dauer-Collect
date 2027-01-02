# libstdc++ debug mode and binary hardening, enabled by DAUERCOLLECT_ENABLE_HARDENING
# (debug-hardened preset).
#
# _GLIBCXX_DEBUG turns standard-library misuse -- invalidated iterators, out-of-bounds
# indexing, `front()` on an empty container, non-strict-weak-ordering comparators -- into
# an immediate abort with diagnostics instead of sporadic undefined behavior. It changes
# container ABI, so it applies to every target in the build at once; since the project links
# no third-party C++ libraries, there is no ABI mismatch.
#
# -ftrivial-auto-var-init=pattern fills uninitialized locals with a fixed pattern so
# invalid reads fail consistently rather than depending on stack garbage.
function(dauercollect_enable_hardening target_name)
  if(MSVC)
    return()
  endif()

  target_compile_definitions(
    ${target_name}
    PRIVATE _GLIBCXX_DEBUG _GLIBCXX_DEBUG_PEDANTIC _GLIBCXX_ASSERTIONS
  )

  # -U before -D: distros such as Arch and Fedora predefine _FORTIFY_SOURCE in the compiler,
  # and redefining it without undefining emits a warning -- which is an error here. FORTIFY
  # only takes effect with optimization enabled.
  target_compile_options(
    ${target_name}
    PRIVATE
      -O1
      -U_FORTIFY_SOURCE
      -D_FORTIFY_SOURCE=3
      -fstack-protector-strong
      -fstack-clash-protection
      -ftrivial-auto-var-init=pattern
  )

  if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    target_compile_options(${target_name} PRIVATE -fcf-protection=full)
  endif()

  target_link_options(${target_name} PRIVATE -Wl,-z,relro,-z,now)
endfunction()
