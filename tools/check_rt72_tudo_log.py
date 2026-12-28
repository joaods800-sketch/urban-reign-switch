#!/usr/bin/env python3
"""Gate rt72 TUDO COMBINADA (id=rt72-tudo-combinada): A present
dacb00f + B quit/audio 2ee2cc0 + C cutscene 9f97e24, base rt71
9ce30d5 (log xrym: prepare_fail106 nz_rgb0 boot preto, quit nao
exercitado, audio duplo-count play0 legado, census zero; log
rt70 7u0o: quit2 travou, matpartial292, cutscene serve0).
- Identidade: GS-PRESENT/GS-LOGFULL/GS-RT72 id=rt72-tudo-combinada
  (5 pontos), barrier fragments, watchdog, unique_fps>=3 em
  >=3 linhas; rejeita id rt71/rt70.
- A (check_rt72_log): rt72_win footexact/copy140_exec boot,
  nz_rgb>0 disp/frame apos present30, prepare_fail_win=0 ultima
  janela, matpartial_win=0.
- Combate: janela GS-LOGFULL presents cum>=900 com
  matpartial_win0 e hudrefresh0/hudgpu0; GS-PRESENT combate
  rt68pisca2_win live0 (Live parcial bloqueado).
- B (check_rt72_b_log): audio ready/play/peak/nonzero/coherent,
  dropped_nostream<sub; hang exige rt72ring keyagg/core48 +
  rt71ring frozen/aggregated + trans48 core + rt70wait nomeado
  (sem fabricar ABA/SIGNAL/FINISH).
- C (check_rt72_cutscene_log): census rt72c=1 why nomeado,
  ultimo serve=1 proven=1 why=serving pres>0 crescendo closes=1.
Correcao NAO declarada sem tela/log/gravacao mesma sessao,
mesmo clock/cena. matpartial=0/quit repetido/audio audivel/
cutscene fluida NAO provados ate passar em log real + tela.
"""
import importlib.util, pathlib, re, sys

def _load(name):
    p = pathlib.Path(__file__).with_name(name)
    spec = importlib.util.spec_from_file_location(name[:-3], p)
    m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
    return m

def check(t):
    fails = []
    for s in ("GS-PRESENT rt72 id=rt72-tudo-combinada",
              "GS-LOGFULL rt72 id=rt72-tudo-combinada",
              "rt72_win=footexact", "rt72_prepfail_cand=",
              "rt72audio(", "MOVIE-DIRECT "):
        if s not in t:
            fails.append(f"sem {s}")
    if not re.search(r"GS-RT72 id=rt72-tudo-combinada "
                     r"barrier_blit_cum=\d+ mode=fragments", t):
        fails.append("sem GS-RT72 barrier")
    if not re.search(r"GS-RT72 id=rt72-tudo-combinada "
                     r"watchdog=passive_atomic", t):
        fails.append("sem GS-RT72 watchdog")
    fps = [int(m.group(1)) for m in re.finditer(
        r"GS-RT72 id=rt72-tudo-combinada presented_fps=\d+ "
        r"unique_fps=(\d+) presented_total=\d+ unique_total=\d+ "
        r"repeat_total=\d+ window_ms=500", t)]
    if len(fps) < 3:
        fails.append(f"GS-RT72 unique_fps linhas={len(fps)}<3")
    elif max(fps) < 3:
        fails.append(f"unique_fps max={max(fps)}<3")
    for s in ("id=rt71-tudo-combinada", "id=rt70-tudo-combinada",
              "GS-PRESENT rt71", "GS-LOGFULL rt71", "GS-RT71"):
        if s in t:
            fails.append(f"label antigo {s} presente")
    win = 0
    for l in t.splitlines():
        if "GS-PRESENT" in l and "rt68pisca2_win=" in l:
            m = re.search(r"presents=(\d+)", l)
            if m and int(m.group(1)) >= 900:
                m = re.search(r"rt68pisca2_win=live(\d+)/", l)
                if m and int(m.group(1)):
                    fails.append(f"live parcial={m.group(1)}")
        if "GS-LOGFULL" in l and "matpartial_win" in l:
            m = re.search(r"presents=\d+/(\d+)", l)
            if not m or int(m.group(1)) < 900:
                continue
            win += 1
            mm = re.search(r"matpartial_win(\d+)", l)
            mh = re.search(r"hudrefresh(\d+)/hudgpu(\d+)", l)
            if not mm or int(mm.group(1)):
                fails.append("combate matpartial_win!=0")
            if not mh or int(mh.group(1)) or int(mh.group(2)):
                fails.append("combate hudrefresh/hudgpu!=0")
    if not win:
        fails.append("sem janela combate presents>=900")
    fails += ["A: " + f for f in _load("check_rt72_log.py").check(t)]
    fails += ["B: " + f for f in _load("check_rt72_b_log.py").check(t)]
    fails += ["C: " + f for f in
              _load("check_rt72_cutscene_log.py").check(t)]
    return fails

GOOD = (
    "GS-RT72 id=rt72-tudo-combinada watchdog=passive_atomic "
    "stage=off queue_trylock=off\n"
    + "GS-RT72 id=rt72-tudo-combinada presented_fps=30 unique_fps=28 "
      "presented_total=900 unique_total=840 repeat_total=60 "
      "window_ms=500\n" * 3
    + "GS-RT72 id=rt72-tudo-combinada barrier_blit_cum=10 "
      "mode=fragments\n"
    "GS-NZ-BUF present=45 role=disp fbp=140 fbw=10 psm=0 "
    "nz_rgb=12345 nz_alpha=0 max_rgb=255 total=286720 prims=10\n"
    "GS-PRESENT rt72 id=rt72-tudo-combinada win presents=930 "
    "direct_win=30 prepare_fail_win=0 "
    "rt68pisca2_win=live0/held10/renew5/source_switch0/"
    "hud_divergent0/max_age180 rt72_prepfail_cand=0/0/0/0\n"
    "GS-LOGFULL rt72 id=rt72-tudo-combinada win presents=30/930 "
    "matpartial_win0 rt70auth=hudblocked10/held10/"
    "fullmat0,0,0,0/hudrefresh0/hudgpu0 "
    "rt71_win=copies3/skip7/aliaspage2/snapsub1 "
    "rt72_win=footexact42\n"
    "GS-PIPE present=930 rt72_copy140_exec=1000\n"
    "heartbeat audio ready=1 sub_frames=413696 dropped_nostream=0 "
    "play_calls=101 rt71audio(out_ready=1 init_rc=0x0 start_rc=0x0 "
    "append_rc=0x0 append_fail=0 play_calls=101 released=100 "
    "submitted=413696 dropped_overflow=0 playing=1) "
    "rt72audio(peak=12000 nonzero=400000 silent=13696 "
    "dropped_notready=0 discarded=0 release_unknown=0 "
    "play_order_overflow=0 coherent=1)\n"
    "hang-diag rt32-load gif_age_s=9 "
    "rt70wait=flagB_clear_producer_stopped_sif_alive_rpc_stale_gif_frozen "
    "rt71ring(frozen=1 aggregated=799996) "
    "rt72ring(keyagg=1 core48=1) trans48["
    "10@-9000ms:k2/a0x1/b0x1/c0xffffffff/d0x20003/rep1 "
    "11@-9000ms:k15/a0x3/b0x0/c0x1/d0x0/rep1 "
    "12@-9000ms:k6/a0x0/b0x10bc38/c0x0/d0x0/rep1 "
    "13@-100ms:k17/a0x90b4/b0x0/c0x0/d0x0/rep200000 ]\n"
    "MOVIE-DIRECT shadow=1 serve_flag=0 auto=1 serve=1 proven=1 "
    "streak=2 gen=2 occ=1/3 pushed=40 pres=25 rep=300 starved=0 "
    "drop_old=0 drop_late=0 drop_gen=0 push_full=0 push_ahead=0 "
    "late_ms=4200/4800 clock=mono drift_stale=0 fallback=0 reason=- "
    "closes=1 feed=1 fed_kb=1212 pics=101 rec_skip=44511 "
    "shadow_drop=20 serr_ev=31 serr_drop=31 win=21/30 "
    "feed_dead=0 why=serving idx=101 rt72c=1\n")

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if "--selftest" in sys.argv:
        assert check(GOOD) == [], check(GOOD)
        assert check(GOOD.replace("id=rt72-tudo-combinada",
                                  "id=rt71-tudo-combinada"))
        assert check(GOOD.replace("nz_rgb=12345", "nz_rgb=0"))
        assert check(GOOD.replace("prepare_fail_win=0",
                                  "prepare_fail_win=7"))
        assert check(GOOD.replace("matpartial_win0",
                                  "matpartial_win292"))
        assert check(GOOD.replace("hudrefresh0", "hudrefresh1"))
        assert check(GOOD.replace("live0/held", "live1/held"))
        assert check(GOOD.replace("unique_fps=28", "unique_fps=2"))
        assert check(GOOD.replace("peak=12000", "peak=0"))
        assert check(GOOD.replace("coherent=1", "coherent=0"))
        assert check(GOOD.replace("rt72ring(keyagg=1 core48=1) ", ""))
        assert check(GOOD.replace("why=serving", "why=no_feed"))
        assert check(GOOD.replace("pres=25", "pres=0"))
        assert check(GOOD.replace("closes=1", "closes=0"))
        assert check(GOOD.replace("presents=30/930",
                                  "presents=30/300"))
        print("check_rt72_tudo_log selftest OK")
        return 0
    if not args:
        print(__doc__); return 2
    t = open(args[0], errors="replace").read()
    fails = check(t)
    for f in fails:
        print("FAIL", f)
    print("rt72 tudo-combinada gate:",
          "OK" if not fails else "REPROVADO")
    return 0 if not fails else 1

if __name__ == "__main__":
    sys.exit(main())
