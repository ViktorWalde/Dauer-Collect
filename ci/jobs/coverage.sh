#!/usr/bin/env bash
# Cobertura por fonte (llvm-cov) da biblioteca, com piso em ci/coverage-floor.txt.
#
# Conta so src/ e include/: teste cobrindo teste nao diz nada. O piso e uma catraca: so
# sobe. Quando a cobertura medida passa do piso, o job sugere o valor novo; quem sobe o
# piso e um PR, para que a subida seja visivel.
# shellcheck source=../lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/../lib.sh"

readonly BUILD=build/coverage
readonly FLOOR_FILE=ci/coverage-floor.txt

# A versao do llvm-cov precisa ser a do clang que instrumentou: o formato do perfil muda
# entre versoes maiores.
clang_major=$(clang++ -dumpversion | cut -d. -f1)
llvm_tool() {
  if command -v "$1-${clang_major}" >/dev/null 2>&1; then printf '%s' "$1-${clang_major}"; else printf '%s' "$1"; fi
}
LLVM_PROFDATA=$(llvm_tool llvm-profdata)
LLVM_COV=$(llvm_tool llvm-cov)

rm -rf "${BUILD}/profiles"
ci_workflow coverage

ci_log "consolidando perfis"
"$LLVM_PROFDATA" merge -sparse "${BUILD}"/profiles/*.profraw -o "${BUILD}/coverage.profdata"

objects=()
for binary in "${BUILD}"/dauercollect_*_tests; do
  objects+=(-object "$binary")
done

ignore='(^|/)(tests|apps)/'
"$LLVM_COV" report "${objects[@]:1}" -instr-profile="${BUILD}/coverage.profdata" \
  -ignore-filename-regex="$ignore" | tee "${CI_OUT}/coverage-report.txt"
"$LLVM_COV" export "${objects[@]:1}" -instr-profile="${BUILD}/coverage.profdata" \
  -ignore-filename-regex="$ignore" -format=lcov >"${CI_OUT}/lcov.info"
"$LLVM_COV" show "${objects[@]:1}" -instr-profile="${BUILD}/coverage.profdata" \
  -ignore-filename-regex="$ignore" -format=html -output-dir="${CI_OUT}/coverage-html" >/dev/null

totals=$(grep '^TOTAL' "${CI_OUT}/coverage-report.txt")
# Colunas do TOTAL: regioes(3), funcoes(3), linhas(3), ramos(3); o percentual e a terceira.
line_percent=$(awk '{print $10}' <<<"$totals" | tr -d '%')
branch_percent=$(awk '{print $13}' <<<"$totals" | tr -d '%')

# shellcheck source=/dev/null
source "$FLOOR_FILE"
ci_log "cobertura: linhas ${line_percent}% (piso ${LINES_FLOOR}%), ramos ${branch_percent}% (piso ${BRANCHES_FLOOR}%)"

below() { awk -v a="$1" -v b="$2" 'BEGIN { exit !(a + 0 < b + 0) }'; }
if below "$line_percent" "$LINES_FLOOR" || below "$branch_percent" "$BRANCHES_FLOOR"; then
  ci_fail "cobertura abaixo do piso de ${FLOOR_FILE}"
fi

# A catraca anda em pontos inteiros: sugerir subir por fracao seria ruido a cada execucao.
line_whole=${line_percent%.*}
branch_whole=${branch_percent%.*}
if ((line_whole > LINES_FLOOR || branch_whole > BRANCHES_FLOOR)); then
  printf 'cobertura acima do piso: suba %s para LINES_FLOOR=%s BRANCHES_FLOOR=%s\n' \
    "$FLOOR_FILE" "$line_whole" "$branch_whole"
fi
