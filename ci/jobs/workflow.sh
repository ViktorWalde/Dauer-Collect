#!/usr/bin/env bash
# Build and test a preset: ci/jobs/workflow.sh <preset>
# shellcheck source=../lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/../lib.sh"

[[ $# -eq 1 ]] || ci_fail "usage: workflow.sh <preset>"
ci_workflow "$1"
