#!/usr/bin/env python3
"""Gate rt75 TUDO COMBINADA (id=rt75-tudo-combinada): A
grafico fb95d35 + B quit 5081293 + C cutscene b51d64b,
base rt74 9c36869 (log 4csu: crash pos-Capcom 13,41s,
menu/HUD/Capcom embaralhados, combate suave sem pisca
relato Joao fora do log, audio pegou, cutscene
gate_window pushed0 pres0, shelf cega occ23 free0).
- Identidade: GS-PRESENT/GS-LOGFULL/GS-RT75
  id=rt75-tudo-combinada (5 pontos), barrier fragments,
  watchdog, unique_fps>=3 em >=3 linhas; rejeita id
  rt74/rt73/rt72/rt71 (tokens historicos rt74_win/
  rt74quit/rt74iop/rt74c/rt73_win/rt73audio/rt73quit/
  rt72audio/rt72ring/rt71ring ficam).
- A (check_rt75_a + check_rt73_log): rt75_win presente,
  rt75_sprite_dual_cpu>0 (sprite dual menu/HUD/Capcom
  replay CPU rt69), sprite_exact_refused=0 TODA janela,
  shelf nao cega (occ<50 free0 largest0 evict>0
  reprova), combate>=900 matpartial_win0 exact_segs>0
  (tri dual exact preservado), prepare_fail_win=0 TODA
  janela, nz_rgb>0 apos present30, hudrefresh/hudgpu0
  live0 causas rt73 somam, unique>=3.
- B (check_rt75_b): progresso alem da abertura
  (unique_total>=400 ou tick>=1500; crash 4csu nao
  passa), audio ready=1 + peak_win>=1000/
  nonzero_win>=10000 regime + rt72audio coherent=1
  peak>=1000; hang exige rt75quit/rt75iop +
  rt74quit/rt74iop + ring frozen/keyagg/core48 +
  rt70wait nomeado + defer_flush<=defer_set (sem
  fabricar ABA/SIGNAL/FINISH).
- C (check_rt75_cutscene): census rt75c, ultimo serve=1
  proven=1 why=serving pushed>=pres>0 closes=1
  prove_at>=5 (prova >=5/>=3/60% na carga).
Correcao NAO declarada sem tela/log/gravacao mesma
sessao, mesmo clock/cena. Menu/HUD sem embaralhar,
matpartial0 combate, quit repetido, audio audivel,
cutscene serve/pres, unique/pisca e abertura sem crash
NAO provados ate passar em log real + tela. Rejeita os
logs reais 4csu (rt74) e 1qd2 (rt73).
"""
import importlib.util, pathlib, re, sys

def _load(name):
    p = pathlib.Path(__file__).with_name(name)
    spec = importlib.util.spec_from_file_location(name[:-3], p)
    m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
    return m

def check(t):
    fails = []
    for s in ("GS-PRESENT rt75 id=rt75-tudo-combinada",
              "GS-LOGFULL rt75 id=rt75-tudo-combinada",
              "rt75_win=", "rt75_sprite_dual_cpu=",
              "rt73_prepfail=", "rt73_win=",
              "rt73audio(", "MOVIE-DIRECT ", "rt75c=1"):
        if s not in t:
            fails.append(f"sem {s}")
    if not re.search(r"GS-RT75 id=rt75-tudo-combinada "
                     r"barrier_blit_cum=\d+ mode=fragments", t):
        fails.append("sem GS-RT75 barrier")
    if not re.search(r"GS-RT75 id=rt75-tudo-combinada "
                     r"watchdog=passive_atomic", t):
        fails.append("sem GS-RT75 watchdog")
    fps = [int(m.group(1)) for m in re.finditer(
        r"GS-RT75 id=rt75-tudo-combinada presented_fps=\d+ "
        r"unique_fps=(\d+) presented_total=\d+ unique_total=\d+ "
        r"repeat_total=\d+ window_ms=500", t)]
    if len(fps) < 3:
        fails.append(f"GS-RT75 unique_fps linhas={len(fps)}<3")
    elif len([v for v in fps if v >= 3]) < 3:
        fails.append("unique_fps>=3 em <3 linhas")
    for s in ("id=rt74-tudo-combinada", "id=rt73-tudo-combinada",
              "id=rt72-tudo-combinada",
              "id=rt71-tudo-combinada",
              "GS-PRESENT rt74", "GS-LOGFULL rt74", "GS-RT74",
              "GS-PRESENT rt73", "GS-LOGFULL rt73", "GS-RT73",
              "GS-PRESENT rt72", "GS-LOGFULL rt72", "GS-RT72",
              "GS-PRESENT rt71", "GS-LOGFULL rt71", "GS-RT71"):
        if s in t:
            fails.append(f"label antigo {s} presente")
    # Audio ready (alem do peak/regime/coherent do gate B).
    hb = [l for l in t.splitlines()
          if "heartbeat" in l and "rt73audio(" in l]
    if hb and not any(re.search(r"audio ready=1\b", l) for l in hb):
        fails.append("audio ready!=1 no heartbeat rt73audio")
    # Hang: ring keyagg/core48 alem do frozen do gate B.
    hangs = [l for l in t.splitlines()
             if "hang-diag rt32-load" in l
             and re.search(r"gif_age_s=(\d+)", l)
             and int(re.search(r"gif_age_s=(\d+)", l)
                     .group(1)) >= 5]
    if hangs:
        for tok in ("rt72ring(keyagg=", "core48="):
            if tok not in hangs[-1]:
                fails.append(f"hang sem {tok}")
    fails += ["A75: " + f for f in
              _load("check_rt75_a_log.py").check(t)]
    fails += ["A73: " + f for f in
              _load("check_rt73_log.py").check(t)]
    fails += ["B: " + f for f in
              _load("check_rt75_b_log.py").check(t)]
    fails += ["C: " + f for f in
              _load("check_rt75_cutscene_log.py").check(t)]
    return fails

GOOD = (
    "GS-RT75 id=rt75-tudo-combinada watchdog=passive_atomic "
    "stage=off queue_trylock=off\n"
    + "GS-RT75 id=rt75-tudo-combinada presented_fps=30 unique_fps=28 "
      "presented_total=930 unique_total=840 repeat_total=90 "
      "window_ms=500\n" * 3
    + "GS-RT75 id=rt75-tudo-combinada barrier_blit_cum=10 "
      "mode=fragments\n"
    "GS-FWD rt75_sprite_dual_cpu=1234\n"
    "GS-NZ-BUF present=45 role=disp fbp=210 fbw=10 psm=1 "
    "nz_rgb=12345 nz_alpha=0 max_rgb=255 total=286720 prims=10\n"
    "GS-PRESENT rt75 id=rt75-tudo-combinada win presents=930 "
    "direct_win=30 prepare_fail_win=0 disp=210/1 "
    "rt68pisca2_win=live0/held10/renew5/source_switch0/"
    "hud_divergent0/max_age180 "
    "rt73_prepfail=noepoch0/wrongkey0/wrongpsm0/nofbw0/"
    "zalias0/staleempty0/seedfb0/heldkey0/other0 "
    "lastfail=disp0/choice0/psm0/cand-99\n"
    "GS-LOGFULL rt75 id=rt75-tudo-combinada win presents=30/930 "
    "atlas 2048x2048 occ_pct=23 live=8 free_slots=4 live_px=1 "
    "free_px=999 largest_free=500 frag_pct=10 evict=0 "
    "alloc_fail=0 refuse_win=textoobig:0/0 copy_kb100 "
    "matpartial_win0 hudrefresh0/hudgpu0 "
    "rt68_blendgpu_win=gpu_segs0/exact_segs10/amplo_segs0/"
    "unsafe_drawn0/seed_kb0/rb_kb0/copy_kb100 "
    "rt73_win=matfb0/matrefuse0/matbarrier0/matwo0/"
    "fbnohit0/fbsnap0/fbplane0/exactskip12/residentskip0/"
    "decode0/prepfail0/noepoch0/wrongkey0/staleempty0/"
    "bootseed1/bootkb1120 "
    "rt74_win=tier3ok5/tier3fail0/hotevict1/refcache2/"
    "varevict3/fbzskip4/readskip5/fbtrim6 "
    "rt75_win=sprite_exact_refused0/varev_blocked_pend2/"
    "shelf_mat_px999/shelf_mat_calls1/unrep_px0/"
    "crash_watch_seq10/crash_watch_submits20\n"
    "heartbeat tick=2000 audio ready=1 sub_frames=413696 "
    "dropped_nostream=0 play_calls=101 "
    "rt72audio(peak=32765 nonzero=400000 silent=13696 "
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
    "rt74quit(defer_claim=24000 defer_stranded=2 "
    "gate_recheck_held=5 dstat_unmask_dispatch=1 "
    "defer_set=24321 defer_flush=24321) "
    "rt75quit(defer_preserved=3 dstat_unmask_dup_skip=1 "
    "worker_recheck_held=2 defer_set=24321 "
    "defer_flush=24321) "
    "rt73iop(residue_post=7 residue_cycles=9000 drained=500 "
    "drain_reentrant=0 drain_noworker=0) "
    "rt74iop(queue_depth=0 queue_max=12) "
    "rt75iop(drain_reentrant=1 drain_capped=0 "
    "drain_except=0 batch_except=0) trans48[]\n"
    "MOVIE-DIRECT shadow=1 serve_flag=0 auto=1 serve=1 proven=1 "
    "streak=2 gen=2 occ=1/3 pushed=61 pres=61 rep=666 starved=0 "
    "drop_old=0 drop_late=0 drop_gen=0 push_full=0 push_ahead=0 "
    "late_ms=4200/4800 clock=mono drift_stale=0 fallback=0 reason=- "
    "closes=1 feed=1 fed_kb=125 pics=101 rec_skip=5360 "
    "shadow_drop=3 serr_ev=27 serr_drop=27 win=21/30 "
    "feed_dead=0 why=serving idx=91 rt72c=1 "
    "rt73c=1 prewarm=1 seen_tot=91 clean_tot=64 prove_at=6 "
    "prove_ev=1 revoke_ev=0 rt74c=1 frame_age_ms=120 rt75c=1\n")

# Fragmentos nos padroes dos logs reais rt74 4csu e rt73
# 1qd2 (rejeitados tambem rodando o gate nos arquivos).
BAD_4CSU = (
    "GS-PRESENT rt74 id=rt74-tudo-combinada win presents=300 "
    "prepare_fail_win=0 rt68pisca2_win=live0/held1 "
    "rt73_prepfail=noepoch0\n"
    "GS-LOGFULL rt74 id=rt74-tudo-combinada win presents=30/300 "
    "atlas 2048x2048 occ_pct=23 live=8 free_px=0 "
    "largest_free=0 evict=89 matpartial_win0 "
    "hudrefresh0/hudgpu0 exact_segs37224\n"
    "heartbeat tick=490 audio ready=1 rt72audio(peak=100 "
    "nonzero=10 coherent=1) rt73audio(peak_win=16 "
    "nonzero_win=100)\n"
    "MOVIE-DIRECT shadow=1 serve_flag=0 auto=1 serve=0 proven=0 "
    "occ=0/3 pushed=0 pres=0 rep=0 drop_late=0 closes=1 feed=1 "
    "fed_kb=65 pics=6 rec_skip=3324 shadow_drop=3 serr_ev=2 "
    "serr_drop=2 win=3/5 feed_dead=0 why=gate_window idx=5 "
    "rt72c=1 rt73c=1 prewarm=1 seen_tot=5 clean_tot=3 "
    "prove_at=-1 prove_ev=0 revoke_ev=0 rt74c=1 "
    "frame_age_ms=15\n")
BAD_1QD2 = (
    "GS-PRESENT rt73 id=rt73-tudo-combinada win presents=930 "
    "prepare_fail_win=161 rt68pisca2_win=live0/held1 "
    "rt73_prepfail=noepoch1\n"
    "GS-LOGFULL rt73 id=rt73-tudo-combinada win presents=30/930 "
    "alloc_fail=10703 refuse_win=textoobig:33751/33755 copy_kb212000 "
    "matpartial_win236 hudrefresh0/hudgpu0 "
    "rt73_win=matfb236/matrefuse0/matbarrier0/matwo0/"
    "fbnohit236/fbsnap0/fbplane0/\n"
    "heartbeat audio ready=1 rt72audio(peak=32765 nonzero=1 "
    "coherent=1) rt73audio(peak_win=9000 nonzero_win=1)\n"
    "hang-diag rt32-load gif_age_s=67 rt70wait=unknown "
    "rt71ring(frozen=1) rt73quit(sig_hi=0) "
    "rt73iop(residue_post=0)\n"
    "MOVIE-DIRECT shadow=1 serve_flag=0 auto=1 serve=0 proven=1 "
    "occ=0/3 pushed=0 pres=0 rep=0 drop_late=0 closes=1 feed=1 "
    "fed_kb=601 pics=91 rec_skip=1 shadow_drop=0 serr_ev=27 "
    "serr_drop=27 win=24/30 feed_dead=0 why=guest_left_movie "
    "idx=91 rt72c=1 rt73c=1 prewarm=1 seen_tot=91 clean_tot=64 "
    "prove_at=10 prove_ev=1 revoke_ev=0\n")

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if "--selftest" in sys.argv:
        assert check(GOOD) == [], check(GOOD)
        assert check(BAD_4CSU), "padrao 4csu nao rejeitado"
        assert check(BAD_1QD2), "padrao 1qd2 nao rejeitado"
        assert check(GOOD.replace("id=rt75-tudo-combinada",
                                  "id=rt74-tudo-combinada"))
        assert check(GOOD.replace("rt75_sprite_dual_cpu=1234",
                                  "rt75_sprite_dual_cpu=0"))
        assert check(GOOD.replace("sprite_exact_refused0",
                                  "sprite_exact_refused1"))
        assert check(GOOD.replace("free_px=999 largest_free=500 "
                                  "frag_pct=10 evict=0",
                                  "free_px=0 largest_free=0 "
                                  "frag_pct=10 evict=89"))
        assert check(GOOD.replace("exact_segs10", "exact_segs0"))
        assert check(GOOD.replace("nz_rgb=12345", "nz_rgb=0"))
        assert check(GOOD.replace("prepare_fail_win=0",
                                  "prepare_fail_win=161"))
        assert check(GOOD.replace("matpartial_win0",
                                  "matpartial_win236"))
        assert check(GOOD.replace("matfb0", "matfb1"))
        assert check(GOOD.replace("hudrefresh0", "hudrefresh1"))
        assert check(GOOD.replace("live0/held", "live1/held"))
        assert check(GOOD.replace("unique_fps=28", "unique_fps=2"))
        assert check(GOOD.replace("unique_total=840",
                                  "unique_total=144")
                     .replace("tick=2000", "tick=490"))
        assert check(GOOD.replace("audio ready=1",
                                  "audio ready=0"))
        assert check(GOOD.replace("peak_win=9000", "peak_win=16"))
        assert check(GOOD.replace("coherent=1", "coherent=0"))
        assert check(GOOD.replace("defer_flush=24321)",
                                  "defer_flush=24328)"))
        assert check(GOOD.replace("rt75quit(defer_preserved=",
                                  "rt75quit("))
        assert check(GOOD.replace("rt75iop(drain_reentrant=",
                                  "x("))
        assert check(GOOD.replace("rt72ring(keyagg=1",
                                  "rt72ring("))
        assert check(GOOD.replace("why=serving",
                                  "why=gate_window"))
        assert check(GOOD.replace("pushed=61", "pushed=0"))
        assert check(GOOD.replace("pres=61", "pres=0"))
        assert check(GOOD.replace("closes=1", "closes=0"))
        assert check(GOOD.replace("prove_at=6", "prove_at=-1"))
        assert check(GOOD.replace(" rt75c=1", ""))
        assert check(GOOD.replace("presents=30/930",
                                  "presents=30/300"))
        print("check_rt75_tudo_log selftest OK")
        return 0
    if not args:
        print(__doc__); return 2
    t = open(args[0], errors="replace").read()
    fails = check(t)
    for f in fails:
        print("FAIL", f)
    print("rt75 tudo-combinada gate:",
          "OK" if not fails else "REPROVADO")
    return 0 if not fails else 1

if __name__ == "__main__":
    sys.exit(main())
