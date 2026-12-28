#!/usr/bin/env python3
"""Gate rt73 TUDO COMBINADA (id=rt73-tudo-combinada): A
present/feedback 93c296f + B quit/audio 5f683e6 + C
cutscene 04727f1, base rt72 3c4c930 (log 6qiw 14,9s:
matpartial cum398=100% feedback textura, prepare_fail13
transicao chave 140/10->0/210, quit nao exercitado, audio
peak882/1085 silencio ate 11s, census win6/10 gate_window
serve0; log rt71 xrym: boot quebrado).
- Identidade: GS-PRESENT/GS-LOGFULL/GS-RT73
  id=rt73-tudo-combinada (5 pontos), barrier fragments,
  watchdog, unique_fps>=3 em >=3 linhas; rejeita id
  rt72/rt71 (tokens historicos rt72c/rt72audio/rt72ring/
  rt71ring ficam).
- A (check_rt73_log): prepare_fail_win=0 TODA janela,
  nz_rgb>0 apos present30, combate>=900 matpartial_win0
  hudrefresh/hudgpu0 live0, causas rt73 somam
  matpartial e fb hit soma matfb, unique>=3.
- B (check_rt73_b_log): rt73audio peak_win/nonzero_win>0
  em regime + rt72audio coherent/peak; hang exige
  rt73quit/rt73iop/rt72ring/rt71ring frozen + rt70wait
  nomeado (sem fabricar ABA/SIGNAL/FINISH).
- C (check_rt73_cutscene_log): census rt73c prove_at>=10,
  ultimo serve=1 proven=1 why=serving pres>0 crescendo
  closes=1 (checker rt72 rejeitaria win19/30; este e o
  componente C trocado).
Correcao NAO declarada sem tela/log/gravacao mesma sessao,
mesmo clock/cena. matpartial0 combate/quit repetido/
audio audivel/cutscene serve/unique/pisca NAO provados
ate passar em log real + tela.
"""
import importlib.util, pathlib, re, sys

def _load(name):
    p = pathlib.Path(__file__).with_name(name)
    spec = importlib.util.spec_from_file_location(name[:-3], p)
    m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
    return m

def check(t):
    fails = []
    for s in ("GS-PRESENT rt73 id=rt73-tudo-combinada",
              "GS-LOGFULL rt73 id=rt73-tudo-combinada",
              "rt73_prepfail=", "rt73_win=", "rt73audio(",
              "MOVIE-DIRECT ", "rt73c=1"):
        if s not in t:
            fails.append(f"sem {s}")
    if not re.search(r"GS-RT73 id=rt73-tudo-combinada "
                     r"barrier_blit_cum=\d+ mode=fragments", t):
        fails.append("sem GS-RT73 barrier")
    if not re.search(r"GS-RT73 id=rt73-tudo-combinada "
                     r"watchdog=passive_atomic", t):
        fails.append("sem GS-RT73 watchdog")
    fps = [int(m.group(1)) for m in re.finditer(
        r"GS-RT73 id=rt73-tudo-combinada presented_fps=\d+ "
        r"unique_fps=(\d+) presented_total=\d+ unique_total=\d+ "
        r"repeat_total=\d+ window_ms=500", t)]
    if len(fps) < 3:
        fails.append(f"GS-RT73 unique_fps linhas={len(fps)}<3")
    elif max(fps) < 3:
        fails.append(f"unique_fps max={max(fps)}<3")
    for s in ("id=rt72-tudo-combinada", "id=rt71-tudo-combinada",
              "GS-PRESENT rt72", "GS-LOGFULL rt72", "GS-RT72",
              "GS-PRESENT rt71", "GS-LOGFULL rt71", "GS-RT71"):
        if s in t:
            fails.append(f"label antigo {s} presente")
    fails += ["A: " + f for f in _load("check_rt73_log.py").check(t)]
    fails += ["B: " + f for f in _load("check_rt73_b_log.py").check(t)]
    fails += ["C: " + f for f in
              _load("check_rt73_cutscene_log.py").check(t)]
    return fails

GOOD = (
    "GS-RT73 id=rt73-tudo-combinada watchdog=passive_atomic "
    "stage=off queue_trylock=off\n"
    + "GS-RT73 id=rt73-tudo-combinada presented_fps=30 unique_fps=28 "
      "presented_total=900 unique_total=840 repeat_total=60 "
      "window_ms=500\n" * 3
    + "GS-RT73 id=rt73-tudo-combinada barrier_blit_cum=10 "
      "mode=fragments\n"
    "GS-NZ-BUF present=45 role=disp fbp=210 fbw=10 psm=1 "
    "nz_rgb=12345 nz_alpha=0 max_rgb=255 total=286720 prims=10\n"
    "GS-PRESENT rt73 id=rt73-tudo-combinada win presents=930 "
    "direct_win=30 prepare_fail_win=0 disp=210/1 "
    "rt68pisca2_win=live0/held10/renew5/source_switch0/"
    "hud_divergent0/max_age180 "
    "rt73_prepfail=noepoch0/wrongkey0/wrongpsm0/nofbw0/"
    "zalias0/staleempty0/seedfb0/heldkey0/other0 "
    "lastfail=disp0/choice0/psm0/cand-99\n"
    "GS-LOGFULL rt73 id=rt73-tudo-combinada win presents=30/930 "
    "matpartial_win0 hudrefresh0/hudgpu0 "
    "rt73_win=matfb0/matrefuse0/matbarrier0/matwo0/"
    "fbnohit0/fbsnap0/fbplane0/exactskip12/residentskip0/"
    "decode0/prepfail0/noepoch0/wrongkey0/staleempty0/"
    "bootseed1/bootkb1120\n"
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
    "drain_reentrant=0 drain_noworker=0) trans48[]\n"
    "MOVIE-DIRECT shadow=1 serve_flag=0 auto=1 serve=1 proven=1 "
    "streak=2 gen=2 occ=1/3 pushed=57 pres=57 rep=958 starved=0 "
    "drop_old=0 drop_late=0 drop_gen=0 push_full=0 push_ahead=0 "
    "late_ms=4200/4800 clock=mono drift_stale=0 fallback=0 reason=- "
    "closes=1 feed=1 fed_kb=125 pics=101 rec_skip=5360 "
    "shadow_drop=7 serr_ev=37 serr_drop=37 win=19/30 "
    "feed_dead=0 why=serving idx=101 rt72c=1 "
    "rt73c=1 prewarm=1 seen_tot=101 clean_tot=64 prove_at=11 "
    "prove_ev=1 revoke_ev=0\n")

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if "--selftest" in sys.argv:
        assert check(GOOD) == [], check(GOOD)
        assert check(GOOD.replace("id=rt73-tudo-combinada",
                                  "id=rt72-tudo-combinada"))
        assert check(GOOD.replace("nz_rgb=12345", "nz_rgb=0"))
        assert check(GOOD.replace("prepare_fail_win=0",
                                  "prepare_fail_win=13"))
        assert check(GOOD.replace("matpartial_win0",
                                  "matpartial_win31"))
        assert check(GOOD.replace("matfb0", "matfb1"))
        assert check(GOOD.replace("hudrefresh0", "hudrefresh1"))
        assert check(GOOD.replace("live0/held", "live1/held"))
        assert check(GOOD.replace("unique_fps=28", "unique_fps=2"))
        assert check(GOOD.replace("peak_win=9000", "peak_win=0"))
        assert check(GOOD.replace("coherent=1", "coherent=0"))
        assert check(GOOD.replace("rt73quit(sig_hi=3", "rt73quit("))
        assert check(GOOD.replace("rt73iop(residue_post=7", "x("))
        assert check(GOOD.replace("why=serving", "why=gate_window"))
        assert check(GOOD.replace("pres=57", "pres=0"))
        assert check(GOOD.replace("closes=1", "closes=0"))
        assert check(GOOD.replace("prove_at=11", "prove_at=-1"))
        assert check(GOOD.replace("presents=30/930",
                                  "presents=30/300"))
        print("check_rt73_tudo_log selftest OK")
        return 0
    if not args:
        print(__doc__); return 2
    t = open(args[0], errors="replace").read()
    fails = check(t)
    for f in fails:
        print("FAIL", f)
    print("rt73 tudo-combinada gate:",
          "OK" if not fails else "REPROVADO")
    return 0 if not fails else 1

if __name__ == "__main__":
    sys.exit(main())
