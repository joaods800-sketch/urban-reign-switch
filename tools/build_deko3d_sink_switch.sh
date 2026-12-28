#!/bin/sh
# Prova de compilacao+link do sink deko3d p/ Switch (tarefa B):
# compila src/platform/deko3d_sink.cpp com devkitA64 e linka um
# ELF minimo (main stub gerado) contra libdeko3d+libnx. NAO e o
# NRO do jogo nem prova draw no hardware (gate A, doc do sink).
# Uso: DEVKITPRO=/opt/devkitpro tools/build_deko3d_sink_switch.sh [outdir]
set -eu
cd "$(dirname "$0")/.."
DK="${DEVKITPRO:-/opt/devkitpro}"
if [ ! -x "$DK/devkitA64/bin/aarch64-none-elf-g++" ]; then
  DK="$HOME/workspace/proactivity/urban-reign-switch/devkita64/rootfs/opt/devkitpro"
fi
CXX="$DK/devkitA64/bin/aarch64-none-elf-g++"
export DEVKITPRO="$DK" DEVKITA64="$DK/devkitA64"
[ -x "$CXX" ] || { echo "devkitA64 nao encontrado (DEVKITPRO=$DK)" >&2; exit 1; }
OUT="${1:-/tmp/deko3d-sink-switch}"
mkdir -p "$OUT"
ARCH="-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE"
"$CXX" $ARCH -O2 -std=c++17 -Wall -Wextra -fno-exceptions -fno-rtti \
  -Isrc -I"$DK/libnx/include" \
  -c src/platform/deko3d_sink.cpp -o "$OUT/deko3d_sink.o"
cat > "$OUT/main_stub.cpp" <<'EOF'
// Stub de link: referencia o sink p/ o linker nao descartar a TU.
#include "platform/deko3d_sink.hpp"
int main() {
  ur::gs::Vram vram;
  ur::platform::Deko3dSink sink(nullptr, nullptr, vram);
  char buf[256];
  return sink.init() ? 0 : sink.format_stats(buf, sizeof(buf)) & 1;
}
EOF
"$CXX" $ARCH -O2 -std=c++17 -fno-exceptions -fno-rtti \
  -Isrc -I"$DK/libnx/include" \
  -c "$OUT/main_stub.cpp" -o "$OUT/main_stub.o"
"$CXX" $ARCH -specs="$DK/libnx/switch.specs" \
  "$OUT/main_stub.o" "$OUT/deko3d_sink.o" \
  -L"$DK/libnx/lib" -ldeko3d -lnx -o "$OUT/deko3d_sink_link.elf"
echo "ok: $OUT/deko3d_sink.o + $OUT/deko3d_sink_link.elf"
ls -l "$OUT/deko3d_sink.o" "$OUT/deko3d_sink_link.elf"
