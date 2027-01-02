# Static gates: clang-format, clang-tidy, and cppcheck. Top-level build only.

# An unavailable tool target must not be a missing target. Otherwise `--target check-format`
# on a machine without clang-format fails with "unknown target", which reads like a typo and
# makes the documented workflow silently disappear.
function(dauercollect_add_unavailable_tool_target target_name tool_name)
  add_custom_target(
    ${target_name}
    COMMAND
      ${CMAKE_COMMAND} -E echo
      "Target '${target_name}' is unavailable: '${tool_name}' was not found in PATH."
    COMMAND
      ${CMAKE_COMMAND} -E echo
      "Install '${tool_name}' and re-run configure to enable this gate."
    COMMAND ${CMAKE_COMMAND} -E false
    COMMENT "Gate '${target_name}' unavailable: missing ${tool_name}"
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
    message(STATUS "clang-format not found: 'format' and 'check-format' targets disabled")
    dauercollect_add_unavailable_tool_target(format clang-format)
    dauercollect_add_unavailable_tool_target(check-format clang-format)
  endif()

  find_program(DAUERCOLLECT_CLANG_TIDY_EXE NAMES clang-tidy)

  # Common arguments for clang-tidy running during compilation (debug-tidy preset) and the
  # `tidy` target. Without --gcc-install-dir, clang-tidy cannot find the stdlib and turns
  # every file into a parse error instead of analyzing it cleanly.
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
    # One command per file, each with its own stamp, instead of a single invocation over the
    # entire list. clang-tidy does not parallelize on its own and re-parses libstdc++ per
    # file; serially, the gate took ~40 s for six files and would grow linearly. As
    # independent commands, Ninja distributes them across available jobs and only re-runs
    # stale files, so editing one file costs one analysis, not all of them.
    #
    # Dependencies include every project header, not just the .cpp: clang-tidy does not emit
    # a depfile, and a stamp ignoring headers would remain valid after a header edit, hiding
    # new warnings right where they would appear.
    #
    # With DAUERCOLLECT_TIDY_CACHE_DIR set, each run goes through ci/tidy_cache.py, which
    # stores passing verdicts outside build/ and reuses them across CI containers. The key
    # covers the same inputs listed in DEPENDS via tidy-inputs.txt.
    set(DAUERCOLLECT_TIDY_CACHE_DIR "" CACHE PATH "clang-tidy result cache directory (empty = disabled)")
    set(tidy_launcher "")
    if(DAUERCOLLECT_TIDY_CACHE_DIR)
      find_package(Python3 REQUIRED COMPONENTS Interpreter)
      set(tidy_inputs_file "${PROJECT_BINARY_DIR}/tidy-inputs.txt")
      set(tidy_inputs ${DAUERCOLLECT_PUBLIC_HEADERS} ${DAUERCOLLECT_INTERNAL_HEADERS} ${DAUERCOLLECT_TEST_HEADERS} ${DAUERCOLLECT_FUZZ_HEADERS} ${PROJECT_SOURCE_DIR}/.clang-tidy)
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
          ${DAUERCOLLECT_INTERNAL_HEADERS}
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
    message(STATUS "clang-tidy not found: 'tidy' target disabled")
    dauercollect_add_unavailable_tool_target(tidy clang-tidy)
  endif()

  # cppcheck: second static analyzer with its own engine (non-Clang). Catches different bug
  # classes than clang-tidy -- interprocedural value flow, leaked resources on error paths.
  # Kept out of `gates` because its version comes from the distro with no pinnable wheel like
  # Clang; the authoritative verdict comes from the CI image (ci/image) where it is pinned.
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
      COMMENT "Static analysis with cppcheck"
      VERBATIM
    )
  else()
    message(STATUS "cppcheck not found: 'cppcheck' target disabled")
    dauercollect_add_unavailable_tool_target(cppcheck cppcheck)
  endif()

  # Single target for both static gates so the pre-merge routine does not rely on
  # remembering the exact target list and order.
  add_custom_target(gates COMMENT "Running static gates: check-format and tidy")
  add_dependencies(gates check-format tidy)
endif()
