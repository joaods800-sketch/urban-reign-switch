#!/usr/bin/env python3
"""Gate rt69 frente B quit produtor + missao2 (base rt68 dc64c37, log ptlu gate falhou reassert=0 quit nao resolvido).

Nao exige quit resolvido sem tela: exige que o log NOMEIE a espera.
- Rejeita log rt68/ptlu (sem rt69prod/rt69sif).
- Se houver hang (hang-diag rt32-load gif_age_s>=5): exige rt69prod
  completo (SIGNAL id/caminho, SIGLBLID antes/depois, clobber,
  STR busy/idle/gaveup, TADR, download VIF1, FDR) e rt69sif, e
  pelo menos um nome de causa: clobber>0, str_gaveup>0,
  dl_chain_guard>0, q_max>0, sig_after!=3 com sig_apply>0, ou
  SIF/RPC vivos com GIF congelado (notify_age_ms<5000).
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
        for s in ("rt69prod(", "sig_path=", "sig_before=", "sig_after=",
                  "clobber=", "str_gaveup=", "tadr_last=",
                  "dl_chain_guard=", "fdr_dropped=", "rt69sif("):
            if s not in last:
                fails.append(f"hang sem {s} (log pre-rt69?)")
        def num(k):
            m = re.search(rf"{k}=(0x[0-9a-fA-F]+|\d+)", last)
            return int(m.group(1), 0) if m else 0
        named = (num("clobber") > 0 or num("str_gaveup") > 0
                 or num("dl_chain_guard") > 0 or num("q_max") > 0
                 or (num("sig_apply") > 0 and num("sig_after") != 3)
                 or num("notify_age_ms") < 5000)
        if not named:
            fails.append("hang sem causa nomeada rt69prod/rt69sif")
        print(f"hang_windows={len(hangs)} clobber={num('clobber')} "
              f"str_gaveup={num('str_gaveup')} dl_chain_guard={num('dl_chain_guard')} "
              f"q_max={num('q_max')} sig_after={num('sig_after')} "
              f"sif_notify_age_ms={num('notify_age_ms')}")
    else:
        print("hang_windows=0")
    for f in fails:
        print("-", f)
    print("RT69 QUIT LOG GATE:", "FALHOU" if fails else "OK")
    return 1 if fails else 0

if __name__ == "__main__":
    sys.exit(main())
