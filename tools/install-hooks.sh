#!/usr/bin/env bash
# Enables the versioned git hooks in tools/hooks for this clone (optional, per developer).
# Undo: git config --unset core.hooksPath
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
git config core.hooksPath tools/hooks
echo "hooks enabled from: $(git config core.hooksPath)"
