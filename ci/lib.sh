#!/usr/bin/env bash
# Funcoes comuns dos jobs. Lido com `source`; nao executa nada sozinho.
#
# Os jobs rodam dentro da imagem da CI (ci/image), chamados por ci/run-local.sh -- tanto na
# maquina de quem desenvolve quanto no GitHub Actions. Nada aqui sabe em qual dos dois esta.

set -euo pipefail

# Deterministico por construcao: fuso, locale e saida de teste nao podem variar com a
# maquina que roda.
export TZ=UTC
export LC_ALL=C.UTF-8
export CTEST_OUTPUT_ON_FAILURE=1

# Onde o job deixa relatorios (JUnit, cobertura). ci/run-local.sh monta este diretorio do
# host em /out; fora do container cai em build/ci-out.
CI_OUT="${CI_OUT:-build/ci-out}"
mkdir -p "$CI_OUT"

ci_log() { printf '\n== %s ==\n' "$*"; }

ci_fail() {
  printf 'FALHOU: %s\n' "$*" >&2
  exit 1
}

# Cache de compilacao (ccache) quando ci/run-local.sh monta um diretorio de cache. Sem ele
# (GitHub Actions, `nightly`), todo build parte do zero. A chave do ccache e o conteudo
# preprocessado + flags + compilador (CCACHE_COMPILERCHECK=content); a arvore entra sempre
# em /tmp/work, entao os caminhos absolutos coincidem entre execucoes.
if [[ -n "${CI_CACHE_DIR:-}" ]]; then
  export CCACHE_DIR="${CI_CACHE_DIR}/ccache"
  export CCACHE_BASEDIR=/tmp/work
  export CCACHE_COMPILERCHECK=content
  export CCACHE_MAXSIZE="${CCACHE_MAXSIZE:-5G}"
  export CMAKE_CXX_COMPILER_LAUNCHER=ccache
  mkdir -p "$CCACHE_DIR"
fi

# Tokens do jobserver (ver ci/jobserver.sh) para quem nao fala o protocolo sozinho, como o
# ctest. Pega ate $1 tokens sem esperar e deixa em CI_TOKENS_TAKEN quantos pegou: 0 tokens
# ainda permite rodar, porque o job ja tem o slot implicito que o escalonador pegou para
# inicia-lo. Fora do escalonador (sem CI_JOBSERVER), nao ha orcamento a respeitar.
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

# ctest com paralelismo dentro do orcamento: um teste por token, mais o slot implicito.
# Os testes sao seguros em paralelo: cada caso cria diretorio proprio com nome aleatorio
# (tests/support/temporary_directory.hpp) e nenhum usa porta fixa.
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

# Configure + build + teste de um preset, com relatorio JUnit. Equivale ao workflow preset
# de mesmo nome; os passos ficam separados so para o ctest poder gravar o relatorio.
#
# O build nao recebe -j: com MAKEFLAGS apontando o jobserver, o ninja 1.13 pega tokens dele, e
# um -j explicito o faria ignorar o orcamento e usar todos os CPUs.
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
