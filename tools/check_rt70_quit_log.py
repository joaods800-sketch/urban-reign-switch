#!/usr/bin/env python3
"""Gate rt70 frente B quit produtor (base rt69 ddc9616, log
urban__26__0_fl7e: quit travou, ABA=0, fila vazia, clobber=0,
ring rt68 so com submit k1 -- transicao expulsa).

Nao exige quit resolvido sem tela: exige que o log NOMEIE a
espera com a instrumentacao rt70.
- Rejeita log pre-rt70 (sem rt70prod/rt70freeze/rt70wait).
- Se houver hang (hang-diag rt32-load gif_age_s>=5): exige
  rt70wait nomeado, dual ring com transicao presente
  (trans>0 e trans48 nao vazio), cadeias por canal, SIF no
  hang (sifDma), histograma de PC amostrado (hist_total>0,
  top com pc/insn) e watch com variaveis vigiadas.
- Sem hang: passa (quit/missao2 nao travaram nesta sessao).
Correcao NAO declarada sem tela/gravacao mesma sessao."""
import re, sys

def main():
    if len(sys.argv) < 2:
        print(__doc__); return 2
    t = open(sys.argv[1], errors="replace").read()
    fails = []
    hangs = [l for l in t.splitlines()
             if "hang-diag rt32-load" in l
             and int(re.search(r"gif_age_s=(\d+)", l).group(1)) >= 5
             ] if "hang-diag rt32-load" in t else []
    if hangs:
        last = hangs[-1]
        for s in ("rt70wait=", "rt70prod(", "trans48[", "chains[",
                  "rt70freeze(", "hist_total=", "top[", "watch[",
                  "sifDma", "rt70prod(", "rt70iop(", "run_age_ms=", "rt70audio(", "remote_age_ms="):
            if s not in last:
                fails.append(f"hang sem {s} (log pre-rt70?)")
        def num(k):
            m = re.search(rf"{k}=(0x[0-9a-fA-F]+|\d+)", last)
            return int(m.group(1), 0) if m else 0
        wait = re.search(r"rt70wait=([A-Za-z0-9_]+)", last)
        if num("trans") == 0:
            fails.append("dual ring sem eventos de transicao")
        if num("hist_total") == 0:
            fails.append("histograma de PC vazio no freeze")
        if "trans48[]" in last.replace(" ", ""):
            fails.append("trans48 vazio: transicao nao sobreviveu")
        print(f"hang_windows={len(hangs)} "
              f"rt70wait={wait.group(1) if wait else '?'} "
              f"trans={num('trans')} trans_evicted={num('trans_evicted')} "
              f"hot={num('hot')} hist_total={num('hist_total')} "
              f"iop_run_age_ms={num('run_age_ms')} sif_age_ms={num('sif_age_ms')}")
    else:
        print("hang_windows=0")
    for f in fails:
        print("-", f)
    print("RT70 QUIT LOG GATE:", "FALHOU" if fails else "OK")
    return 1 if fails else 0

if __name__ == "__main__":
    sys.exit(main())
