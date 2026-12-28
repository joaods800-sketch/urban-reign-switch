#!/usr/bin/env bash
# tools/build_host.sh — compila e roda os testes host (lógica, não GPU) e imprime o CRC esperado.
set -euo pipefail
cd "$(dirname "$0")/.."
cmake -S . -B build/host -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build/host -j
ctest --test-dir build/host --output-on-failure
./build/host/golden_crc
