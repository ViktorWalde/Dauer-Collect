#!/usr/bin/env bash
# Installs pinned clangd (tools/editor-tools.txt) into build/editor-tools without touching
# system packages. VS Code points to it via `clangd.path` (docs/engineering/06-environment.md).
# Rebuild from scratch: rm -rf build/editor-tools && tools/setup-editor.sh
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
readonly VENV=build/editor-tools
python3 -m venv "$VENV"
"$VENV/bin/pip" install --quiet --require-hashes --only-binary=:all: -r tools/editor-tools.txt
"$VENV/bin/clangd" --version | head -1
