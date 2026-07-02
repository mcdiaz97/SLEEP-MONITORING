#!/usr/bin/env bash
# Builds Sleep Monitor on Debian/Ubuntu-based Linux distributions.
# Usage: ./scripts/build_linux.sh
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(dirname "$SCRIPT_DIR")"

echo "== Installing build dependencies (requires sudo) =="
sudo apt-get update
sudo apt-get install -y build-essential cmake pkg-config portaudio19-dev libfltk1.3-dev

echo "== Configuring =="
cd "$ROOT_DIR"
mkdir -p build
cd build
cmake -DCMAKE_BUILD_TYPE=Release ..

echo "== Building =="
cmake --build . -j"$(nproc)"

echo ""
echo "Build complete: $ROOT_DIR/build/sleep_monitor"
echo "Run it with: ./build/sleep_monitor"
