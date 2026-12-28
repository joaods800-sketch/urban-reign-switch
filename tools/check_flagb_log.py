#!/usr/bin/env python3
"""Gate flag B: distingue AB9 (byte vizinho) de ABA/flagB real.
FAIL nomeado se hang-diag mostra flagB=0 com GIF congelado (sem produtor).
Log antigo rt32 (sem flagB=) reprova como instrumentacao insuficiente."""
import re, sys
text = open(sys.argv[1], errors='ignore').read()
rows = [l for l in text.splitlines() if 'hang-diag rt32-load' in l or 'hang-diag rt33-load' in l]
if not rows:
    print('FLAGB GATE FAIL: sem hang-diag'); sys.exit(1)
last = rows[-1]
m = re.search(r'flagB=(\d+)', last)
if not m:
    print('FLAGB GATE FAIL: log sem flagB= (AB9 nao e a flag B; ABA=0 no rt32 qtf8)')
    sys.exit(1)
if int(m.group(1)) == 0 and 'gif_frozen' in last:
    print('FLAGB GATE FAIL: flagB=0 sem produtor, GIF congelado'); sys.exit(1)
print('FLAGB GATE PASS'); sys.exit(0)
