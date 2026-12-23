#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PREFIX="${1:-$HOME/.local}"

cmake -S "$SCRIPT_DIR" -B "$SCRIPT_DIR/build" -G Ninja -DCMAKE_INSTALL_PREFIX="$PREFIX"
cmake --build "$SCRIPT_DIR/build" -j"$(nproc)"
cmake --install "$SCRIPT_DIR/build"

echo "Installed snipping-tool to $PREFIX/bin/snipping-tool"
