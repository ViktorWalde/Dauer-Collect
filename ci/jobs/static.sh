#!/usr/bin/env bash
# Portoes estaticos: formatacao, clang-tidy, cppcheck, regra de camadas, base de
# compilacao coerente, shell e workflows.
# shellcheck source=../lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/../lib.sh"

ci_log "regra de dependencia entre camadas"
python3 -I ci/checks/layers.py

ci_log "configure"
# Com cache montado (CI local), o veredito de sucesso do clang-tidy por arquivo e
# reaproveitado entre execucoes; ver ci/tidy_cache.py. Sem ele, tudo e analisado.
tidy_cache=()
if [[ -n "${CI_CACHE_DIR:-}" ]]; then
  tidy_cache=(-DDAUERCOLLECT_TIDY_CACHE_DIR="${CI_CACHE_DIR}/tidy")
  export TIDY_CACHE_LOG="${CI_OUT}/tidy-cache.log"
  : >"$TIDY_CACHE_LOG"
fi
cmake --preset debug "${tidy_cache[@]}" >/dev/null

ci_log "base de compilacao: cada fonte uma vez, um so -std"
python3 -I ci/checks/compile_db.py build/debug/compile_commands.json

ci_log "clang-format + clang-tidy (versoes de ci/image/static-tools.txt)"
cmake --build --preset debug-gates
if [[ -n "${TIDY_CACHE_LOG:-}" ]]; then
  printf 'cache do clang-tidy: %s reaproveitados, %s analisados, %s sem cache\n' \
    "$(grep -c '^hit ' "$TIDY_CACHE_LOG" || true)" \
    "$(grep -c '^miss ' "$TIDY_CACHE_LOG" || true)" \
    "$(grep -c '^bypass ' "$TIDY_CACHE_LOG" || true)"
fi

ci_log "cppcheck"
cmake --build --preset debug-cppcheck

ci_log "shellcheck"
# `find`, e nao `git ls-files`: dentro do container a arvore chega sem `.git`.
mapfile -t shell_scripts < <(find . -path ./build -prune -o -type f \( -name '*.sh' -o -path './tools/hooks/*' \) -print | sort)
shellcheck --external-sources "${shell_scripts[@]}"

ci_log "actionlint"
if command -v actionlint >/dev/null 2>&1; then
  # Arquivos explicitos: sem .git na copia, o actionlint nao acha o projeto sozinho.
  actionlint -shellcheck=shellcheck .github/workflows/*.yml
else
  ci_fail "actionlint ausente na imagem (job static so roda em x86_64)"
fi
