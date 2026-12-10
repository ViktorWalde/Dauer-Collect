#!/usr/bin/env bash
# Liga os hooks versionados em tools/hooks neste clone (opcional, por desenvolvedor).
# Desfazer: git config --unset core.hooksPath
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
git config core.hooksPath tools/hooks
echo "hooks ativos a partir de: $(git config core.hooksPath)"
