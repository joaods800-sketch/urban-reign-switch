#!/usr/bin/env python3
"""Gate rt74 frente B (quit produtor, audio preservado),
base rt73 82bf67b. Log rt73 real urban__30__1_1qd2:
produtor congelou ~67,7 s sem marcador quit, hang
flagB_clear_no_producer ABA=0 AB9=127 handler0 sigQueue0
reassert0, SIGNAL id1 SIGLBLID 2->3 EE 3->0,
defer_flush=24328 > defer_set=24321 (conclusao duplicada:
buraco provado), audio PEGOU (Joao confirmou, peak=32765
coherent=1). Esse log REPROVA aqui (sem rt74quit/rt74iop e
flush>set): gate novo nao aceita log velho.
Exige no log novo:
- audio preservado: rt73audio janela peak_win>0/
  nonzero_win>0 e rt72audio coherent=1 peak>0 (regime);
- hang (se houver): rt74quit(defer_claim/defer_stranded/
  gate_recheck_held/dstat_unmask_dispatch) com invariante
  defer_flush<=defer_set, rt74iop(queue_depth/queue_max),
  rt73quit/rt73iop mantidos, rt70wait nomeado, ring frozen.
Sem hang, quit repetido NAO provado pelo gate: tela/log/
gravacao mesma sessao, quit1+quit2 e som audivel decidem.
Correcao NAO declarada."""
import re, sys

def check(t):
    fails = []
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
            if m and b and int(m.group(1)) > 0 \
                    and int(m.group(2)) > 0 \
                    and int(b.group(1)) > 0 \
                    and int(b.group(2)) > 0:
                regime = True
        if not regime:
            fails.append("audio nao preservado: sem janela "
                         "peak_win>0/nonzero_win>0 coherent=1")
    hangs = [l for l in t.splitlines()
             if "hang-diag rt32-load" in l
             and re.search(r"gif_age_s=(\d+)", l)
             and int(re.search(r"gif_age_s=(\d+)", l)
                     .group(1)) >= 5]
    if hangs:
        last = hangs[-1]
        for tok in ("rt74quit(defer_claim=",
                    "defer_stranded=", "gate_recheck_held=",
                    "dstat_unmask_dispatch=",
                    "rt74iop(queue_depth=", "queue_max=",
                    "rt73quit(sig_hi=", "rt73iop(residue_post=",
                    "rt71ring(frozen=1"):
            if tok not in last:
                fails.append(f"hang sem {tok}")
        m = re.search(r"rt74quit\(.*?defer_set=(\d+) "
                      r"defer_flush=(\d+)\)", last)
        if m and int(m.group(2)) > int(m.group(1)):
            fails.append("defer_flush>defer_set: conclusao "
                         "duplicada (buraco rt73 aberto)")
        wait = re.search(r"rt70wait=([A-Za-z0-9_]+)", last)
        if not wait or wait.group(1) in ("", "none", "unknown"):
            fails.append("hang rt70wait nao nomeado")
    return fails

GOOD = (
    "heartbeat audio ready=1 sub_frames=413696 "
    "rt72audio(peak=32765 nonzero=400000 silent=13696 "
    "coherent=1) "
    "rt73audio(peak_win=9000 nonzero_win=30000 silent_win=100 "
    "padded=12 stale_flush=1 partial=0 submit_age_ms=20 "
    "first_nonzero_ms=11000 underrun_diag=2)\n"
    "hang-diag rt32-load gif_age_s=9 "
    "rt70wait=flagB_clear_producer_stopped_sif_alive_rpc_stale_gif_frozen "
    "rt71ring(frozen=1 aggregated=99) "
    "rt73quit(sig_hi=0 sig_half_preserved=0 defer_held_sig=0 "
    "defer_held_handler=10 defer_vif0=1 defer_pending=0 "
    "freeze_early=1) "
    "rt74quit(defer_claim=24000 defer_stranded=2 "
    "gate_recheck_held=5 dstat_unmask_dispatch=1 "
    "defer_set=24321 defer_flush=24321) "
    "rt73iop(residue_post=7 residue_cycles=9000 drained=500 "
    "drain_reentrant=0 drain_noworker=0) "
    "rt74iop(queue_depth=0 queue_max=12) trans48[]\n")

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if "--selftest" in sys.argv:
        assert check(GOOD) == [], check(GOOD)
        assert check(GOOD.replace("peak_win=9000",
                                  "peak_win=0"))
        assert check(GOOD.replace("defer_flush=24321",
                                  "defer_flush=24328"))
        assert check(GOOD.replace("rt74quit(defer_claim=",
                                  "rt74quit("))
        assert check(GOOD.replace("rt74iop(queue_depth=",
                                  "x("))
        print("check_rt74_b_log selftest OK")
        return 0
    if not args:
        print(__doc__); return 2
    t = open(args[0], errors="replace").read()
    fails = check(t)
    for f in fails:
        print("FAIL", f)
    print("rt74 frente B gate:", "OK" if not fails
          else "REPROVADO")
    return 0 if not fails else 1

if __name__ == "__main__":
    sys.exit(main())
