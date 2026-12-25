#!/usr/bin/env python3
"""Gate objetivo do log rt33 (EXPERIMENTO A diagnostico
pisca: sink GPU totalmente OFF forcado sem arquivo flag,
present scanout CPU, log GS-RT33DIAG por present; veredito
Joao rt32 "pisca mesma coisa". Correcao NAO declarada --
o gate prova o experimento, nao o conserto).

Uso: check_rt33_log.py LOG [--min-present 900]
Falha (exit 1) se:
- sem a linha de boot GS-RT33DIAG sink=OFF forced
  experimentoA direct=0 (build errada/flag);
- sink ligado em qualquer linha (sink=deko3d ON ou
  direct_present=1) -- experimento contaminado;
- menos de --min-present linhas GS-RT33DIAG por present,
  ou buraco/duplicata na sequencia present= (log por
  present tem que cobrir todos);
- qualquer diag com fonte=direct, direct!=0, sink!=off,
  fence!=na_cpu ou epoch!=na_sink_off (nomeados, sem
  inventar epoch/fence no caminho CPU);
- GS-PRESENT rt33 com direct_win>0 ou cum direct>0;
- morte/stall nomeados (watchdog rt33).
Imprime contagem por fonte (cpu_scanout/held/cache) e
transicoes de chave fbp/fbw/psm/w/h -- e o dado do
experimento: pisca com fonte/chave estavel = causa fora
do sink; pisca casando com troca de fonte/chave = pista.
Nao substitui a tela do Joao.
"""
import re
import sys
from collections import Counter

DIAG = re.compile(
    r"GS-RT33DIAG present=(\d+) fonte=(\S+) sink=(\S+) "
    r"direct=(\d+) epoch=(\S+) content_seq=(\d+) "
    r"fbp=(\d+) fbw=(\d+) psm=(\d+) w=(\d+) h=(\d+) "
    r"snapshot=(\S+) fence=(\S+)")


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    path = sys.argv[1]
    min_present = 900
    if "--min-present" in sys.argv:
        min_present = int(sys.argv[sys.argv.index("--min-present") + 1])
    text = open(path, errors="replace").read()
    fails = []

    if "GS-RT33DIAG sink=OFF forced experimentoA direct=0" not in text:
        fails.append("sem boot GS-RT33DIAG sink=OFF forced "
                     "experimentoA direct=0 (build/flag errada)")
    if "gs_gpu sink=deko3d ON" in text:
        fails.append("sink=deko3d ON no log (experimento "
                     "contaminado: sink tinha que estar OFF)")
    if "direct_present=1" in text:
        fails.append("direct_present=1 no log (direct tinha "
                     "que estar desarmado)")
    if "GS-PRESENT rt33" not in text:
        fails.append("sem GS-PRESENT rt33 (labels/build errada)")
    for dead in ("worker_stall_dead", "producer_stall_dead",
                 "queue_lock_stall_dead", "stream_dead",
                 "present_exception", "worker_thread_exception",
                 "watchdog_thread_exception", "worker_exception"):
        if dead in text:
            fails.append(f"{dead} nomeado no log (stall/morte nomeada)")

    fontes = Counter()
    seq = []
    chave_prev = None
    transicoes = 0
    for line in text.splitlines():
        m = DIAG.search(line)
        if m:
            (present, fonte, sink, direct, epoch, _cseq,
             fbp, fbw, psm, w, h, _snap, fence) = m.groups()
            seq.append(int(present))
            fontes[fonte] += 1
            if fonte == "direct" or direct != "0":
                fails.append(f"present {present}: fonte={fonte} "
                             f"direct={direct} (direct proibido "
                             f"no experimento A)")
            if sink != "off":
                fails.append(f"present {present}: sink={sink}")
            if fence != "na_cpu":
                fails.append(f"present {present}: fence={fence} "
                             f"(CPU nao tem fence; nomeado na_cpu)")
            if epoch != "na_sink_off":
                fails.append(f"present {present}: epoch={epoch} "
                             f"(epoch GPU mora no sink OFF)")
            chave = (fbp, fbw, psm, w, h)
            if chave_prev is not None and chave != chave_prev:
                transicoes += 1
            chave_prev = chave
        if "GS-PRESENT rt33" in line:
            dw = re.search(r"direct_win=(\d+)", line)
            cum = re.search(r"cum direct=(\d+)", line)
            if dw and int(dw.group(1)):
                fails.append(f"GS-PRESENT direct_win={dw.group(1)}")
            if cum and int(cum.group(1)):
                fails.append(f"GS-PRESENT cum direct={cum.group(1)}")

    if len(seq) < min_present:
        fails.append(f"GS-RT33DIAG por present: {len(seq)} linhas "
                     f"< min-present {min_present}")
    if seq:
        esperado = list(range(seq[0], seq[0] + len(seq)))
        if seq != esperado:
            buracos = sorted(set(esperado) - set(seq))[:10]
            dups = [p for p, c in Counter(seq).items() if c > 1][:10]
            fails.append(f"sequencia present= com buraco {buracos} "
                         f"duplicata {dups} (log por present "
                         f"incompleto)")
    print(f"diag presents={len(seq)} fontes={dict(fontes)} "
          f"transicoes_chave={transicoes}")
    if fails:
        print("RT33 LOG GATE: FALHOU")
        for f in fails:
            print("-", f)
        return 1
    print(f"RT33 LOG GATE: OK (sink OFF, direct 0, "
          f"{len(seq)} presents diagnosticados)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
