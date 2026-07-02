#!/usr/bin/env bash
# Builds Sleep Monitor on macOS using Homebrew.
# Usage: ./scripts/build_macos.sh
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(dirname "$SCRIPT_DIR")"

if ! command -v brew &> /dev/null; then
    echo "Homebrew is required. Install it from https://brew.sh and re-run this script."
    exit 1
fi

echo "== Installing build dependencies =="
brew install cmake pkg-config portaudio fltk

echo "== Configuring =="
cd "$ROOT_DIR"
mkdir -p build
cd build
cmake -DCMAKE_BUILD_TYPE=Release ..

echo "== Building =="
cmake --build . -j"$(sysctl -n hw.ncpu)"

echo ""
echo "Build complete: $ROOT_DIR/build/sleep_monitor"
echo "Run it with: ./build/sleep_monitor"
