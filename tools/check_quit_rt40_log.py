#!/usr/bin/env python3
"""Gate rt40 quit/missao2: exige instrumentacao rt40 no hang-diag.
PASS = hang-diag com rt40(aba_age_s/ac9_trans/ab9_signed/gs/threads)
ou sequencia quit completa. Nao prova correcao; tela do Joao decide.
Leitura: ac9_trans parado + gs6a=0 + aba_age_s subindo = guarda de
submit 0x122378 nao roda mais e handler 0x10bc38 nao pode setar ABA."""
import sys
text = open(sys.argv[1], errors='ignore').read()
fails = []
hang = [l for l in text.splitlines() if 'hang-diag rt32-load' in l]
need = ['rt40(aba_age_s=', 'ac9_trans=', 'ab9_signed=', 'gs(6a=', 'threads[']
if hang and not any(all(n in l for n in need) for l in hang):
    fails.append('hang-diag sem rt40 completo: ' + ','.join(need))
seq = ['QuitBegin', 'JoinBegin', 'JoinEnd', 'SwapchainShutdownBegin', 'QuitEnd']
pos = [text.find('[quit-rt37] ' + s) for s in seq]
if any(p >= 0 for p in pos) and not all(p >= 0 for p in pos):
    fails.append('sequencia quit incompleta: ' + ','.join(s for s, p in zip(seq, pos) if p < 0))
if pos[0] >= 0 and pos != sorted(pos):
    fails.append('sequencia quit fora de ordem')
if not hang and pos[0] < 0:
    fails.append('sem hang-diag nem QuitBegin (instrumentacao nao provada)')
if fails:
    print('QUIT RT40 GATE FAIL'); [print('-', f) for f in fails]; sys.exit(1)
print(f'QUIT RT40 GATE OK hang={len(hang)} quit_seq={all(p>=0 for p in pos)}')
