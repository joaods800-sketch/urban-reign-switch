#!/usr/bin/env python3
"""Gate rt73 frente B (quit causas conjunto + audio janela),
base rt72 3c4c930. Log rt72 real urban__29__0_6qiw: 14,9 s,
travou na transicao, quit NAO exercitado, flagB 511/511,
audio ready=1 coherent=1 silencio ate ~11 s peak 882/1085
no fim (audivel NAO provado). Esse log REPROVA aqui (sem
rt73audio/rt73iop): gate novo nao aceita log velho.
Exige no log novo:
- rt73audio em heartbeat: peak_win/nonzero_win de janela,
  padded/stale_flush/partial/submit_age/first_nonzero;
  alguma janela com peak_win>0 e nonzero_win>0 (regime,
  nao so acumulado da abertura);
- rt72audio coherent=1 peak>0 nonzero>0 (mantido);
- hang (se houver): rt73quit(sig_hi/defer_held_sig/
  defer_held_handler/defer_vif0/freeze_early),
  rt73iop(residue_post/drained), rt70wait nomeado,
  rt72ring keyagg/core48 + frozen. Sem hang, quit repetido
  NAO provado pelo gate: tela/log/gravacao mesma sessao,
  quit1+quit2 e som audivel decidem. Correcao NAO declarada.
"""
import re, sys

def check(t):
    fails = []
    hb = [l for l in t.splitlines()
          if "heartbeat" in l and "rt73audio(" in l]
    if not hb:
        fails.append("sem heartbeat rt73audio (log rt72 ou anterior)")
    else:
        regime = False
        for l in hb:
            m = re.search(
                r"rt73audio\(peak_win=(\d+) nonzero_win=(\d+) "
                r"silent_win=(\d+) padded=(\d+) stale_flush=(\d+) "
                r"partial=(\d+) submit_age_ms=(\d+) "
                r"first_nonzero_ms=(\d+) underrun_diag=(\d+)\)", l)
            b = re.search(r"rt72audio\(peak=(\d+) nonzero=(\d+).*?"
                          r"coherent=1\)", l)
            if m and b and int(m.group(1)) > 0 \
                    and int(m.group(2)) > 0 \
                    and int(b.group(1)) > 0 \
                    and int(b.group(2)) > 0:
                regime = True
        if not regime:
            fails.append("sem janela rt73audio com peak_win>0/"
                         "nonzero_win>0 (silencio em regime?)")
    hangs = [l for l in t.splitlines()
             if "hang-diag rt32-load" in l
             and re.search(r"gif_age_s=(\d+)", l)
             and int(re.search(r"gif_age_s=(\d+)", l).group(1)) >= 5]
    if hangs:
        last = hangs[-1]
        for tok in ("rt73quit(sig_hi=", "defer_held_sig=",
                    "defer_held_handler=", "defer_vif0=",
                    "freeze_early=", "rt73iop(residue_post=",
                    "drained=", "rt72ring(keyagg=1 core48=1)",
                    "rt71ring(frozen=1"):
            if tok not in last:
                fails.append(f"hang sem {tok}")
        wait = re.search(r"rt70wait=([A-Za-z0-9_]+)", last)
        if not wait or wait.group(1) in ("", "none", "unknown"):
            fails.append("hang rt70wait nao nomeado")
    return fails

GOOD = (
    "heartbeat audio ready=1 sub_frames=413696 "
    "dropped_nostream=0 play_calls=101 "
    "rt72audio(peak=12000 nonzero=400000 silent=13696 "
    "dropped_notready=0 discarded=0 release_unknown=0 "
    "play_order_overflow=0 coherent=1) "
    "rt73audio(peak_win=9000 nonzero_win=30000 silent_win=100 "
    "padded=12 stale_flush=1 partial=0 submit_age_ms=20 "
    "first_nonzero_ms=11000 underrun_diag=2)\n"
    "hang-diag rt32-load gif_age_s=9 "
    "rt70wait=flagB_clear_producer_stopped_sif_alive_rpc_stale_gif_frozen "
    "rt71ring(frozen=1 aggregated=99) "
    "rt72ring(keyagg=1 core48=1) "
    "rt73quit(sig_hi=3 sig_half_preserved=1 defer_held_sig=5 "
    "defer_held_handler=2 defer_vif0=40 defer_pending=0 "
    "freeze_early=1) "
    "rt73iop(residue_post=7 residue_cycles=9000 drained=500 "
    "drain_reentrant=0 drain_noworker=0) trans48[]\n")

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if "--selftest" in sys.argv:
        assert check(GOOD) == [], check(GOOD)
        assert check(GOOD.replace("peak_win=9000", "peak_win=0"))
        assert check(GOOD.split(" rt73audio")[0] + "\n")
        assert check(GOOD.replace("rt73quit(sig_hi=3", "rt73quit("))
        assert check(GOOD.replace("rt73iop(residue_post=7", "x("))
        print("check_rt73_b_log selftest OK")
        return 0
    if not args:
        print(__doc__); return 2
    t = open(args[0], errors="replace").read()
    fails = check(t)
    for f in fails:
        print("FAIL", f)
    print("rt73 frente B gate:", "OK" if not fails else "REPROVADO")
    return 0 if not fails else 1

if __name__ == "__main__":
    sys.exit(main())
