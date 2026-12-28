#!/bin/sh
# Regenera src/platform/cutscene_shaders.hpp a partir dos GLSL em
# src/platform/shaders/cutscene_yuv_{vsh,fsh}.glsl usando o uam do
# devkitPro (deko3d zlib). Uso:
#   DEVKITPRO=/opt/devkitpro tools/gen_cutscene_shaders.sh
set -eu
cd "$(dirname "$0")/.."
DK="${DEVKITPRO:-/opt/devkitpro}"
if [ ! -x "$DK/tools/bin/uam" ]; then
  DK="$HOME/workspace/proactivity/urban-reign-switch/devkita64/rootfs/opt/devkitpro"
fi
UAM="$DK/tools/bin/uam"
[ -x "$UAM" ] || { echo "uam nao encontrado (DEVKITPRO=$DK)" >&2; exit 1; }
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
"$UAM" -s vert -o "$TMP/cutscene_yuv_vsh.dksh" src/platform/shaders/cutscene_yuv_vsh.glsl
"$UAM" -s frag -o "$TMP/cutscene_yuv_fsh.dksh" src/platform/shaders/cutscene_yuv_fsh.glsl
python3 - "$TMP" > src/platform/cutscene_shaders.hpp <<'PY'
import sys, os
tmp = sys.argv[1]
print("// GERADO por tools/gen_cutscene_shaders.sh (uam, deko3d zlib).")
print("// Nao editar: fonte em src/platform/shaders/cutscene_yuv_{vsh,fsh}.glsl.")
print("#pragma once")
print("#include <cstdint>")
print("namespace ur::platform::cutscene_shaders {")
for name in ("cutscene_yuv_vsh", "cutscene_yuv_fsh"):
    data = open(os.path.join(tmp, name + ".dksh"), "rb").read()
    print(f"inline constexpr uint8_t k_{name}[] = {{")
    for i in range(0, len(data), 16):
        print("    " + ",".join(str(b) for b in data[i:i+16]) + ",")
    print("};")
    print(f"inline constexpr uint32_t k_{name}_size = {len(data)};")
print("}  // namespace ur::platform::cutscene_shaders")
PY
echo "ok: src/platform/cutscene_shaders.hpp"
