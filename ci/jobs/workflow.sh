#!/usr/bin/env bash
# Build e testes de um preset: ci/jobs/workflow.sh <preset>
# shellcheck source=../lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/../lib.sh"

[[ $# -eq 1 ]] || ci_fail "uso: workflow.sh <preset>"
ci_workflow "$1"
