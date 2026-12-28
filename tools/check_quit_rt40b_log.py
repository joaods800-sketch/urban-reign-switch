#!/usr/bin/env python3
"""Gate rt40b quit/missao2: separa INSTRUMENTACAO de HIPOTESE.

INSTRUMENTATION OK/FAIL (exit): hang-diag rt40b completo
(aba_age_s/ac9_trans/submit_gif/submit_dma/handler_sig/
handler_fin/aba_sets/aba_clears/gs/threads) ou sequencia quit
completa e ordenada. So isso decide o exit code.

HYPOTHESIS (relato, nunca exit): compara primeira/ultima
amostra hang-diag. SUPPORTED = submit+handler+ac9 parados,
gs6a=0 e aba_age_s subindo (guarda submit nao roda, handler
nao pode setar ABA). WEAKENED = algum contador avancou.
INCONCLUSIVE = amostra unica. Nao prova correcao; tela decide.
Nenhum valor e escrito em ABA pela instrumentacao."""
import re, sys
text = open(sys.argv[1], errors='ignore').read()
fails = []
hang = [l for l in text.splitlines() if 'hang-diag rt32-load' in l]
need = ['rt40b(aba_age_s=', 'ac9_trans=', 'submit_gif=', 'submit_dma=',
        'handler_sig=', 'handler_fin=', 'aba_sets=', 'aba_clears=',
        'gs(6a=', 'threads[']
good = [l for l in hang if all(n in l for n in need)]
if hang and not good:
    fails.append('hang-diag sem rt40b completo: ' + ','.join(need))
seq = ['QuitBegin', 'JoinBegin', 'JoinEnd', 'SwapchainShutdownBegin', 'QuitEnd']
pos = [text.find('[quit-rt37] ' + s) for s in seq]
if any(p >= 0 for p in pos) and not all(p >= 0 for p in pos):
    fails.append('sequencia quit incompleta: ' + ','.join(s for s, p in zip(seq, pos) if p < 0))
if pos[0] >= 0 and pos != sorted(pos):
    fails.append('sequencia quit fora de ordem')
if not hang and pos[0] < 0:
    fails.append('sem hang-diag nem QuitBegin (instrumentacao nao provada)')

def fields(line):
    d = {}
    for k in ('aba_age_s', 'ac9_trans', 'submit_gif', 'submit_dma',
              'handler_sig', 'handler_fin', 'aba_sets', 'aba_clears'):
        m = re.search(k + r'=(\d+)', line)
        d[k] = int(m.group(1)) if m else None
    m = re.search(r'gs\(6a=(\d+)', line)
    d['gs6a'] = int(m.group(1)) if m else None
    return d

hyp = 'INCONCLUSIVE (sem amostras rt40b comparaveis)'
if len(good) >= 2:
    a, b = fields(good[0]), fields(good[-1])
    counters = ('ac9_trans', 'submit_gif', 'submit_dma',
                'handler_sig', 'handler_fin', 'aba_sets', 'aba_clears')
    advanced = [k for k in counters if a[k] is not None and b[k] is not None and b[k] > a[k]]
    if advanced:
        hyp = 'WEAKENED (avancou: ' + ','.join(advanced) + ')'
    elif b['gs6a'] == 0 and a['aba_age_s'] is not None and b['aba_age_s'] > a['aba_age_s']:
        hyp = 'SUPPORTED (submit/handler/ac9 parados, gs6a=0, aba_age_s subindo)'
    else:
        hyp = 'INCONCLUSIVE (contadores parados sem gs6a=0+idade subindo)'
elif len(good) == 1:
    hyp = 'INCONCLUSIVE (amostra unica)'

if fails:
    print('QUIT RT40B INSTRUMENTATION: FAIL')
    [print('-', f) for f in fails]
    print('QUIT RT40B HYPOTHESIS:', hyp)
    sys.exit(1)
print(f'QUIT RT40B INSTRUMENTATION: OK hang={len(hang)} quit_seq={all(p>=0 for p in pos)}')
print('QUIT RT40B HYPOTHESIS:', hyp)
