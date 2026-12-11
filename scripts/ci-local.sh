#!/usr/bin/env bash
# Atalho mantido para quem ja usa este caminho. A CI local agora mora em ci/run-local.sh, o
# mesmo ponto de entrada que o GitHub Actions chama; os nomes antigos de job continuam
# aceitos (debug, debug-clang, release, sanitizers, gates, mqtt).
exec "$(dirname "${BASH_SOURCE[0]}")/../ci/run-local.sh" "$@"
