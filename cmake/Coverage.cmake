# LLVM source-based coverage, enabled by DAUERCOLLECT_ENABLE_COVERAGE (coverage preset).
#
# Clang only: source-based coverage tracks regions and branches, not just lines, and is the
# format ci/jobs/coverage.sh expects. A GCC build with this option fails at configure time
# instead of producing a report in a different format that the gate cannot parse.
if(DAUERCOLLECT_ENABLE_COVERAGE AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "DAUERCOLLECT_ENABLE_COVERAGE requires clang (LLVM source-based coverage)")
endif()

function(dauercollect_enable_coverage target_name)
  target_compile_options(${target_name} PRIVATE -fprofile-instr-generate -fcoverage-mapping)
  target_link_options(${target_name} PRIVATE -fprofile-instr-generate)
endfunction()
