#!/usr/bin/env bash
# Caca a teste intermitente (noturno): cada teste repetido ate falhar, em ordem aleatoria.
#
# Teste intermitente e defeito com prioridade de bug. Este job existe para que ele apareca
# aqui, numa execucao dedicada, e nao como "rodar de novo" num PR.
# shellcheck source=../lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/../lib.sh"

readonly REPEAT="${FLAKY_REPEAT:-50}"

for preset in debug debug-asan; do
  ci_log "preset ${preset}: ${REPEAT} repeticoes por teste, ordem aleatoria"
  cmake --preset "$preset" >/dev/null
  cmake --build --preset "$preset"
  ci_ctest "$preset" --repeat "until-fail:${REPEAT}" --schedule-random \
    --output-junit "$(realpath "$CI_OUT")/junit-flaky-${preset}.xml"
done
