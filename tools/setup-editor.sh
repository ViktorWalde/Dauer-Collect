#!/usr/bin/env bash
# Instala o clangd fixado (tools/editor-tools.txt) em build/editor-tools, sem tocar o sistema.
# O VS Code aponta para ele em `clangd.path` (docs/engenharia/06-ambiente.md).
# Refazer do zero: rm -rf build/editor-tools && tools/setup-editor.sh
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
readonly VENV=build/editor-tools
python3 -m venv "$VENV"
"$VENV/bin/pip" install --quiet --require-hashes --only-binary=:all: -r tools/editor-tools.txt
"$VENV/bin/clangd" --version | head -1
