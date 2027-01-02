# Detect the GCC installation directory that provides libstdc++ for this build.
#
# clang, clang-tidy, and clangd do not ship their own C++ headers or libstdc++: they pick
# the highest-version GCC installation they find. When a newer GCC directory exists without
# libstdc++ (e.g., libgcc-N-dev or gfortran-N installed without libstdc++-N-dev), they pick
# that version and fail to locate both headers and -lstdc++. Passing --gcc-install-dir
# explicitly aligns Clang tools with the same GCC compiling the project, instead of
# hardcoding a path.
#
# Always query g++, never the build compiler: clang++ would report the broken installation
# it picked itself, which is precisely what we are fixing.
#
# This runs before project() intentionally: the compiler ABI check happens inside project(),
# and a per-target option would arrive too late for it.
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

# Only Clang accepts this flag; g++ rejects it. The compiler has not been identified yet at
# this point, so the decision uses what the preset or environment requested.
if(DAUERCOLLECT_CLANG_GCC_ARG AND "${CMAKE_CXX_COMPILER}$ENV{CXX}" MATCHES "clang")
  set(CMAKE_CXX_FLAGS_INIT "${DAUERCOLLECT_CLANG_GCC_ARG}")
endif()
