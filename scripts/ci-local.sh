#!/usr/bin/env bash
# Compatibility wrapper kept for existing callers. Local CI now lives in ci/run-local.sh,
# the same entry point used by GitHub Actions; legacy job names remain accepted
# (debug, debug-clang, release, sanitizers, gates, mqtt).
exec "$(dirname "${BASH_SOURCE[0]}")/../ci/run-local.sh" "$@"
