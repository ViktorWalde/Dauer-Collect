#!/usr/bin/env bash
# Shared helpers for CI jobs. Loaded via `source`; does nothing when executed directly.
#
# Jobs run inside the CI image (ci/image), invoked by ci/run-local.sh -- both on developer
# machines and on GitHub Actions. Nothing here knows or cares which environment it is in.

set -euo pipefail

# Deterministic by construction: timezone, locale, and test output must not vary by host.
export TZ=UTC
export LC_ALL=C.UTF-8
export CTEST_OUTPUT_ON_FAILURE=1

# Where the job writes reports (JUnit, coverage). ci/run-local.sh bind-mounts this host
# directory at /out; outside the container it falls back to build/ci-out.
CI_OUT="${CI_OUT:-build/ci-out}"
mkdir -p "$CI_OUT"

ci_log() { printf '\n== %s ==\n' "$*"; }

ci_fail() {
  printf 'FAILED: %s\n' "$*" >&2
  exit 1
}

# Compilation cache (ccache) when ci/run-local.sh mounts a cache directory. Without it
# (GitHub Actions, `nightly`), every build starts clean. The ccache key covers preprocessed
# source + flags + compiler content (CCACHE_COMPILERCHECK=content); the source tree always
# unpacks to /tmp/work so absolute paths match across runs.
if [[ -n "${CI_CACHE_DIR:-}" ]]; then
  export CCACHE_DIR="${CI_CACHE_DIR}/ccache"
  export CCACHE_BASEDIR=/tmp/work
  export CCACHE_COMPILERCHECK=content
  export CCACHE_MAXSIZE="${CCACHE_MAXSIZE:-5G}"
  export CMAKE_CXX_COMPILER_LAUNCHER=ccache
  mkdir -p "$CCACHE_DIR"
fi

# Jobserver tokens (see ci/jobserver.sh) for tools that do not speak the protocol natively,
# such as ctest. Acquires up to $1 tokens without blocking and stores the count in
# CI_TOKENS_TAKEN: 0 tokens still allows running because the job already holds the implicit
# slot acquired by the scheduler to start it. Outside the scheduler (no CI_JOBSERVER),
# there is no budget to enforce.
ci_tokens_acquire() {
  local wanted="$1"
  CI_TOKENS_TAKEN=0
  if [[ -z "${CI_JOBSERVER:-}" ]]; then
    CI_TOKENS_TAKEN="$wanted"
    return
  fi
  exec {CI_TOKEN_FD}<>"$CI_JOBSERVER"
  while ((CI_TOKENS_TAKEN < wanted)) && read -r -N 1 -t 0.05 -u "$CI_TOKEN_FD" _; do
    CI_TOKENS_TAKEN=$((CI_TOKENS_TAKEN + 1))
  done
}

ci_tokens_release() {
  local count="$1" index
  [[ -n "${CI_JOBSERVER:-}" ]] || return 0
  for ((index = 0; index < count; index++)); do printf '+' >&"$CI_TOKEN_FD"; done
  exec {CI_TOKEN_FD}>&-
}

# Run ctest in parallel within the budget: one test per token, plus the implicit slot.
# Tests are safe to run in parallel: each case creates its own randomized temp directory
# (tests/support/temporary_directory.hpp) and none binds a fixed port.
ci_ctest() {
  local preset="$1"
  shift
  local tests extra rc=0
  tests=$(ctest --preset "$preset" -N | awk '/^Total Tests:/ { print $3 }')
  ci_tokens_acquire $((tests > 1 ? tests - 1 : 0))
  extra="$CI_TOKENS_TAKEN"
  ctest --preset "$preset" --parallel $((extra + 1)) "$@" || rc=$?
  ci_tokens_release "$extra"
  return "$rc"
}

# Configure + build + test a preset, producing a JUnit report. Equivalent to the matching
# workflow preset; steps stay separate only so ctest can write the JUnit file.
#
# The build takes no -j: with MAKEFLAGS pointing at the jobserver, ninja 1.13 draws tokens
# from it, and an explicit -j would make ninja ignore the budget and use all CPUs.
ci_workflow() {
  local preset="$1"
  ci_log "preset ${preset}"
  cmake --preset "$preset"
  cmake --build --preset "$preset"
  ci_ctest "$preset" --output-junit "$(realpath "$CI_OUT")/junit-${preset}.xml"
  if [[ -n "${CI_CACHE_DIR:-}" ]]; then
    ccache --show-stats | grep -E '^(Cacheable calls|  Hits|  Misses)' || true
  fi
}
