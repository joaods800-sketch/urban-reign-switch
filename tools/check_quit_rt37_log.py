#!/usr/bin/env python3
"""Gate rt37 quit/missao2 observe: exige instrumentacao presente.
PASS = hang-diag com rt37aba(sets/clears/last_set/last_clear pc/ra)
ou sequencia QuitBegin->JoinBegin->JoinEnd->Swapchain->QuitEnd.
Nao prova correcao; tela do Joao decide."""
import sys
text = open(sys.argv[1], errors='ignore').read()
fails = []
hang = [l for l in text.splitlines() if 'hang-diag rt32-load' in l]
if hang and not any('rt37aba(sets=' in l and 'last_set(thread=' in l for l in hang):
    fails.append('hang-diag sem rt37aba produtor ABA pc/ra')
seq = ['QuitBegin', 'JoinBegin', 'JoinEnd', 'SwapchainShutdownBegin', 'QuitEnd']
pos = [text.find('[quit-rt37] ' + s) for s in seq]
if any(p >= 0 for p in pos) and not all(p >= 0 for p in pos):
    fails.append('sequencia quit incompleta: ' + ','.join(s for s, p in zip(seq, pos) if p < 0))
if pos[0] >= 0 and pos != sorted(pos):
    fails.append('sequencia quit fora de ordem')
if not hang and pos[0] < 0:
    fails.append('sem hang-diag nem QuitBegin (instrumentacao nao provada)')
if fails:
    print('QUIT RT37 GATE FAIL'); [print('-', f) for f in fails]; sys.exit(1)
print(f'QUIT RT37 GATE OK hang={len(hang)} quit_seq={all(p>=0 for p in pos)}')
