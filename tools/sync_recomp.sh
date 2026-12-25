#!/usr/bin/env bash
# rt24b reprodutivel (bloqueio GPT rt24): sincroniza as fontes
# deste repo p/ a arvore recomp que linka o NRO e FALHA se
# qualquer copia divergir. Uso:
#   tools/sync_recomp.sh <dir urban-reign-recomp> [--check]
# Sem --check: copia repo -> recomp (ur_novo + recomp/).
# Com --check: so confere identidade (diff), nao copia.
set -euo pipefail
REPO="$(cd "$(dirname "$0")/.." && pwd)"
RECOMP="${1:?uso: sync_recomp.sh <dir urban-reign-recomp> [--check]}"
CHECK="${2:-}"
RT="$RECOMP/runtime/ps2xRuntime"
fail=0
sync_one() { # src dst
  if [ "$CHECK" = "--check" ]; then
    if ! cmp -s "$1" "$2"; then echo "DIVERGE: $1 != $2"; fail=1; fi
  else
    mkdir -p "$(dirname "$2")"; cp "$1" "$2"
    cmp -s "$1" "$2" || { echo "SYNC FALHOU: $2"; fail=1; }
  fi
}
# ur_novo: src/ deste repo (gs/integration/platform/present/util)
for d in gs integration platform present util; do
  [ -d "$REPO/src/$d" ] || continue
  for f in "$REPO/src/$d"/*.hpp "$REPO/src/$d"/*.cpp; do
    [ -e "$f" ] || continue
    case "$(basename "$f")" in switch_main.cpp) continue;; esac
    sync_one "$f" "$RT/include/ur_novo/$d/$(basename "$f")"
  done
done
# recomp/: fontes recomp versionadas neste repo (GPL-3, ver
# recomp/README.md) p/ os caminhos reais da arvore.
while IFS= read -r f; do
  rel="${f#$REPO/recomp/}"
  sync_one "$f" "$RECOMP/$rel"
done < <(find "$REPO/recomp" -type f ! -name 'README.md' ! -name 'MANIFEST.sha256' | sort)
if [ "$fail" != 0 ]; then echo "sync_recomp: DIVERGENCIA"; exit 1; fi
echo "sync_recomp: OK ($([ "$CHECK" = "--check" ] && echo check || echo sync))"
