# Cobertura por fonte do LLVM, ligada por DAUERCOLLECT_ENABLE_COVERAGE (preset coverage).
#
# So clang: a cobertura por fonte conta regioes e ramos, nao so linhas, e e a que
# ci/jobs/coverage.sh sabe ler. Um build gcc com a opcao ligada falha no configure em vez de
# produzir um relatorio em outro formato que o portao nao entenderia.
if(DAUERCOLLECT_ENABLE_COVERAGE AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "DAUERCOLLECT_ENABLE_COVERAGE exige clang (cobertura por fonte do LLVM)")
endif()

function(dauercollect_enable_coverage target_name)
  target_compile_options(${target_name} PRIVATE -fprofile-instr-generate -fcoverage-mapping)
  target_link_options(${target_name} PRIVATE -fprofile-instr-generate)
endfunction()
