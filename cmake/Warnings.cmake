# Warnings treated as errors, applied uniformly across all project targets.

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
      # The core relies on polymorphic base classes (ports). These catch the classic
      # mistakes with that pattern: a non-virtual base destructor and a forgotten override
      # in an adapter that silently becomes a new overload.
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
