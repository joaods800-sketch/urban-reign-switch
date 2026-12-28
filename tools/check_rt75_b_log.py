#!/usr/bin/env python3
"""Gate rt75 frente B (quit produtor, audio preservado),
base rt74 9c36869. Log rt74 real urban__31__0_4csu:
abertura pos-Capcom, Start 10,3 s, stream do filme
(IPU/SIFDMA ADX) e log termina abrupto aos 13,41 s sem
hang-diag (crash), quit nao exercitado, audio so
peak_win=16. O gate rt74 APROVAVA esse log (peak_win>0 +
sem hang): aqui ele REPROVA (sem progresso alem da
abertura, audio fora de regime, sem rt75quit/rt75iop).
Exige no log novo:
- progresso alem da abertura: unique_total>=400 ou
  heartbeat tick>=1500 (crash abrupto nao passa);
- audio preservado em regime: peak_win>=1000,
  nonzero_win>=10000, rt72audio coherent=1 peak>=1000;
- hang (se houver): rt75quit(defer_preserved/
  dstat_unmask_dup_skip/worker_recheck_held) e
  rt75iop(drain_reentrant/drain_capped/drain_except/
  batch_except), rt74quit/rt74iop mantidos,
  defer_flush<=defer_set, rt70wait nomeado, ring frozen.
Sem hang, quit repetido NAO provado pelo gate: tela/log/
gravacao mesma sessao, quit1+quit2 e som audivel decidem.
Correcao NAO declarada."""
import re, sys

def check(t):
    fails = []
    prog = False
    for m in re.finditer(r"unique_total=(\d+)", t):
        if int(m.group(1)) >= 400:
            prog = True
    for m in re.finditer(r"heartbeat tick=(\d+)", t):
        if int(m.group(1)) >= 1500:
            prog = True
    if not prog:
        fails.append("sem progresso alem da abertura "
                     "(unique_total<400 e tick<1500: crash/"
                     "abertura como 4csu)")
    hb = [l for l in t.splitlines()
          if "heartbeat" in l and "rt73audio(" in l]
    if not hb:
        fails.append("sem heartbeat rt73audio")
    else:
        regime = False
        for l in hb:
            m = re.search(r"rt73audio\(peak_win=(\d+) "
                          r"nonzero_win=(\d+)", l)
            b = re.search(r"rt72audio\(peak=(\d+) nonzero=(\d+)"
                          r".*?coherent=1\)", l)
            if m and b and int(m.group(1)) >= 1000 \
                    and int(m.group(2)) >= 10000 \
                    and int(b.group(1)) >= 1000 \
                    and int(b.group(2)) > 0:
                regime = True
        if not regime:
            fails.append("audio nao preservado em regime: "
                         "sem peak_win>=1000/nonzero_win>="
                         "10000 coherent=1 (4csu peak_win=16)")
    hangs = [l for l in t.splitlines()
             if "hang-diag rt32-load" in l
             and re.search(r"gif_age_s=(\d+)", l)
             and int(re.search(r"gif_age_s=(\d+)", l)
                     .group(1)) >= 5]
    if hangs:
        last = hangs[-1]
        for tok in ("rt75quit(defer_preserved=",
                    "dstat_unmask_dup_skip=",
                    "worker_recheck_held=",
                    "rt75iop(drain_reentrant=",
                    "drain_capped=", "drain_except=",
                    "batch_except=",
                    "rt74quit(defer_claim=",
                    "rt74iop(queue_depth=",
                    "rt71ring(frozen=1"):
            if tok not in last:
                fails.append(f"hang sem {tok}")
        m = re.search(r"rt75quit\(.*?defer_set=(\d+) "
                      r"defer_flush=(\d+)\)", last)
        if m and int(m.group(2)) > int(m.group(1)):
            fails.append("defer_flush>defer_set: conclusao "
                         "duplicada")
        wait = re.search(r"rt70wait=([A-Za-z0-9_]+)", last)
        if not wait or wait.group(1) in ("", "none", "unknown"):
            fails.append("hang rt70wait nao nomeado")
    return fails

GOOD = (
    "GS-RT75 presented_total=900 unique_total=700\n"
    "heartbeat tick=2000 audio ready=1 "
    "rt72audio(peak=32765 nonzero=400000 silent=13696 "
    "coherent=1) "
    "rt73audio(peak_win=9000 nonzero_win=30000 silent_win=100 "
    "padded=12 stale_flush=1 partial=0 submit_age_ms=20 "
    "first_nonzero_ms=11000 underrun_diag=2)\n"
    "hang-diag rt32-load gif_age_s=9 "
    "rt70wait=flagB_clear_producer_stopped_sif_alive_rpc_stale_gif_frozen "
    "rt71ring(frozen=1 aggregated=99) "
    "rt74quit(defer_claim=24000 defer_stranded=2 "
    "gate_recheck_held=5 dstat_unmask_dispatch=1 "
    "defer_set=24321 defer_flush=24321) "
    "rt75quit(defer_preserved=3 dstat_unmask_dup_skip=1 "
    "worker_recheck_held=2 defer_set=24321 "
    "defer_flush=24321) "
    "rt74iop(queue_depth=0 queue_max=12) "
    "rt75iop(drain_reentrant=1 drain_capped=0 "
    "drain_except=0 batch_except=0) trans48[]\n")

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if "--selftest" in sys.argv:
        assert check(GOOD) == [], check(GOOD)
        assert check(GOOD.replace("unique_total=700",
                                  "unique_total=144")
                     .replace("tick=2000", "tick=490"))
        assert check(GOOD.replace("peak_win=9000",
                                  "peak_win=16"))
        assert check(GOOD.replace("defer_flush=24321)",
                                  "defer_flush=24328)"))
        assert check(GOOD.replace("rt75quit(defer_preserved=",
                                  "rt75quit("))
        assert check(GOOD.replace("rt75iop(drain_reentrant=",
                                  "x("))
        print("check_rt75_b_log selftest OK")
        return 0
    if not args:
        print(__doc__); return 2
    t = open(args[0], errors="replace").read()
    fails = check(t)
    for f in fails:
        print("FAIL", f)
    print("rt75 frente B gate:", "OK" if not fails
          else "REPROVADO")
    return 0 if not fails else 1

if __name__ == "__main__":
    sys.exit(main())
