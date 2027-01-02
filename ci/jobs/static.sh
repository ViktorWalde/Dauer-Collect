#!/usr/bin/env bash
# Static gates: formatting, clang-tidy, cppcheck, layer dependency rules, architecture
# dependency graph, compile database consistency, shell scripts, and workflows.
# shellcheck source=../lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/../lib.sh"

ci_log "layer dependency rules"
python3 -I ci/checks/layers.py

ci_log "architecture dependency graph check"
python3 -I ci/checks/architecture_graph.py --check

ci_log "configure"
# With a mounted cache (local CI), per-file passing clang-tidy verdicts are reused across
# runs; see ci/tidy_cache.py. Without it, every file is analyzed.
tidy_cache=()
if [[ -n "${CI_CACHE_DIR:-}" ]]; then
  tidy_cache=(-DDAUERCOLLECT_TIDY_CACHE_DIR="${CI_CACHE_DIR}/tidy")
  export TIDY_CACHE_LOG="${CI_OUT}/tidy-cache.log"
  : >"$TIDY_CACHE_LOG"
fi
cmake --preset debug "${tidy_cache[@]}" >/dev/null

ci_log "compile database: each source once, single -std"
python3 -I ci/checks/compile_db.py build/debug/compile_commands.json

ci_log "clang-format + clang-tidy (versions from ci/image/static-tools.txt)"
cmake --build --preset debug-gates
if [[ -n "${TIDY_CACHE_LOG:-}" ]]; then
  printf 'clang-tidy cache: %s hits, %s analyzed, %s bypassed\n' \
    "$(grep -c '^hit ' "$TIDY_CACHE_LOG" || true)" \
    "$(grep -c '^miss ' "$TIDY_CACHE_LOG" || true)" \
    "$(grep -c '^bypass ' "$TIDY_CACHE_LOG" || true)"
fi

ci_log "cppcheck"
cmake --build --preset debug-cppcheck

ci_log "shellcheck"
# Use `find`, not `git ls-files`: inside the container the tree arrives without `.git`.
mapfile -t shell_scripts < <(find . -path ./build -prune -o -type f \( -name '*.sh' -o -path './tools/hooks/*' -o -path './packaging/debian/*' \) -print | sort)
shellcheck --external-sources "${shell_scripts[@]}"

ci_log "actionlint"
if command -v actionlint >/dev/null 2>&1; then
  # Explicit files: without `.git` in the copy, actionlint cannot locate the repo on its own.
  actionlint -shellcheck=shellcheck .github/workflows/*.yml
else
  ci_fail "actionlint missing from image (static job only runs on x86_64)"
fi
