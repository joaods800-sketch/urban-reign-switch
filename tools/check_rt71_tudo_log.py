#!/usr/bin/env python3
"""Gate rt71 TUDO COMBINADA (id=rt71-tudo-combinada): A grafico
8ad6cd6 + B quit/audio d78060b + C cutscene 06e3f88, base rt70
25a4e76 (log 7u0o: bloco grafico, quit1 foi/quit2 travou, audio
mudo, matpartial292, unique3-7, cutscene serve0).
- Identidade: GS-PRESENT/GS-LOGFULL/GS-RT71 id=rt71-tudo-combinada
  (5 linhas), barrier fragments, presented/unique honesto >=3;
  rejeita id rt70/rt69.
- A (check_rt71_log): matpartial_win=0 combate, seed+rb<5% base
  rt68 mesma cena/clock (--baseline-kb obrigatorio), copy_kb<
  base rt70 mesma cena/clock (--rt70-copy-kb obrigatorio),
  rt71_win copies<=exact, hudrefresh/hudgpu=0, live parcial=0,
  rt70haz writeonly delta=0.
- B (check_rt71_b_log): rt71audio out_ready=1 play_calls>0
  submitted>0 + heartbeat audio ready=1; hang exige rt71ring
  frozen=1 aggregated>0, trans48 core+rep, rt70wait nomeado
  (produtor nomeado, sem fabricar ABA/SIGNAL/FINISH).
- C (check_rt71_cutscene_log): ultimo MOVIE-DIRECT serve=1
  proven=1 why=serving pres>0 closes=1 serr_drop/win.
Correcao NAO declarada sem tela/log/gravacao mesma sessao.
matpartial=0 NAO provado ate passar em log real de combate:
teto = leitura real (cpuprim/materialize+fbmat) pode sobrar.
"""
import importlib.util, pathlib, re, sys

def _load(name):
    p = pathlib.Path(__file__).with_name(name)
    spec = importlib.util.spec_from_file_location(name[:-3], p)
    m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
    return m

def check(t, baseline_kb, rt70_copy_kb):
    fails = []
    for s in ("GS-PRESENT rt71 id=rt71-tudo-combinada",
              "GS-LOGFULL rt71 id=rt71-tudo-combinada",
              "rt70auth_win=", "rt70auth=hudblocked", "MOVIE-DIRECT ",
              "rt70haz=", "rt71_win=", "rt71audio("):
        if s not in t:
            fails.append(f"sem {s}")
    if not re.search(r"GS-RT71 id=rt71-tudo-combinada barrier_blit_cum=\d+ mode=fragments", t):
        fails.append("sem GS-RT71 barrier")
    if not re.search(r"GS-RT71 id=rt71-tudo-combinada watchdog=passive_atomic", t):
        fails.append("sem GS-RT71 watchdog")
    fps = re.findall(r"GS-RT71 id=rt71-tudo-combinada presented_fps=\d+ "
                     r"unique_fps=\d+ presented_total=\d+ unique_total=\d+ "
                     r"repeat_total=\d+ window_ms=500", t)
    if len(fps) < 3:
        fails.append(f"GS-RT71 unique_fps linhas={len(fps)}<3")
    for s in ("id=rt70-tudo-combinada", "id=rt69-tudo-combinada",
              "GS-PRESENT rt70", "GS-LOGFULL rt70", "GS-RT70"):
        if s in t:
            fails.append(f"label antigo {s} presente")
    fails += ["A: " + f for f in
              _load("check_rt71_log.py").check(t, baseline_kb, rt70_copy_kb)]
    fails += ["B: " + f for f in _load("check_rt71_b_log.py").check(t)]
    fails += ["C: " + f for f in
              _load("check_rt71_cutscene_log.py").check(t)]
    return fails

GOOD = (
    "GS-RT71 id=rt71-tudo-combinada watchdog=passive_atomic\n"
    + "GS-RT71 id=rt71-tudo-combinada presented_fps=30 unique_fps=28 "
      "presented_total=900 unique_total=840 repeat_total=60 window_ms=500\n" * 3
    + "GS-RT71 id=rt71-tudo-combinada barrier_blit_cum=10 mode=fragments\n"
    "GS-PRESENT rt71 id=rt71-tudo-combinada win presents=930 "
    "rt68pisca2_win=live0/held10/renew5/source_switch0/"
    "hud_divergent0/max_age180 rt70auth_win=repeat3/retry0/cpu_fb0/streak3\n"
    "GS-LOGFULL rt71 id=rt71-tudo-combinada win presents=30/930 "
    "seed_kb=10 rb_kb=10 matpartial_win0 "
    "rt68_blendgpu_win=gpu_segs10/exact_segs10/amplo_segs0/"
    "unsafe_drawn0/seed_kb10/rb_kb10/copy_kb100 "
    "rt70auth=hudblocked10/held10/fullmat0,0,0,0/hudrefresh0/hudgpu0 "
    "rt71_win=copies3/skip7/aliaspage2/snapsub1\n"
    "GS-GPU-SINK matpartial0 rt70haz=read0,0,0/"
    "writeonly0,0,0/wexact5,3,0/kind0,0,0,0,0,0,0\n"
    "GS-GPU-SINK matpartial0 rt70haz=read0,0,0/"
    "writeonly0,0,0/wexact9,7,0/kind0,0,0,0,0,0,0\n"
    "heartbeat audio ready=1 sub_frames=1000 dropped_nostream=0 "
    "play_calls=3 rt71audio(out_ready=1 init_rc=0x0 start_rc=0x0 "
    "append_rc=0x0 append_fail=0 play_calls=3 released=2 "
    "submitted=12288 dropped_overflow=0 playing=1)\n"
    "hang-diag rt32-load gif_age_s=9 "
    "rt70wait=flagB_clear_producer_stopped_sif_alive_rpc_stale_gif_frozen "
    "rt71ring(frozen=1 aggregated=618595) trans48["
    "10@-9000ms:k2/a0x1/b0x1/c0xffffffff/d0x20003/rep1 "
    "11@-9000ms:k9/a0x0/b0x6100/c0x7c00/d0x0/rep1 "
    "12@-9000ms:k6/a0x0/b0x10bc38/c0x0/d0x0/rep1 "
    "13@-100ms:k17/a0x0/b0x0/c0x0/d0x0/rep618596 ]\n"
    "MOVIE-DIRECT shadow=1 serve_flag=0 auto=1 serve=1 proven=1 "
    "streak=2 gen=2 occ=2/3 pushed=40 pres=25 rep=50 starved=0 "
    "drop_old=0 drop_late=0 drop_gen=0 push_full=10 push_ahead=0 "
    "late_ms=0/0 clock=mono drift_stale=0 fallback=0 reason=- "
    "closes=1 feed=1 fed_kb=1212 pics=101 rec_skip=44511 "
    "shadow_drop=10 serr_ev=31 serr_drop=31 win=21/30 "
    "feed_dead=0 why=serving\n")

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    baseline = 0
    rt70_copy = 0
    for a in sys.argv[1:]:
        if a.startswith("--baseline-kb="):
            baseline = int(a.split("=", 1)[1])
        if a.startswith("--rt70-copy-kb="):
            rt70_copy = int(a.split("=", 1)[1])
    if "--selftest" in sys.argv:
        assert check(GOOD, 1000, 1000) == [], check(GOOD, 1000, 1000)
        assert check(GOOD, 0, 1000), "sem baseline tem que reprovar"
        assert check(GOOD, 1000, 0), "sem base rt70 reprova"
        assert check(GOOD.replace("id=rt71-tudo-combinada",
                                  "id=rt70-tudo-combinada"), 1000, 1000)
        assert check(GOOD.replace("matpartial_win0",
                                  "matpartial_win292"), 1000, 1000)
        assert check(GOOD.replace("writeonly0,0,0/wexact9",
                                  "writeonly1,0,0/wexact9"), 1000, 1000)
        assert check(GOOD.replace("copy_kb100", "copy_kb5000"), 1000, 1000)
        assert check(GOOD.replace("copies3", "copies30"), 1000, 1000)
        assert check(GOOD.replace("live0/held", "live1/held"), 1000, 1000)
        assert check(GOOD.replace("hudrefresh0", "hudrefresh1"), 1000, 1000)
        assert check(GOOD.replace("frozen=1", "frozen=0"), 1000, 1000)
        assert check(GOOD.replace("aggregated=618595",
                                  "aggregated=0"), 1000, 1000)
        assert check(GOOD.replace("out_ready=1", "out_ready=0"), 1000, 1000)
        assert check(GOOD.replace("play_calls=3 released",
                                  "play_calls=0 released"), 1000, 1000)
        assert check(GOOD.replace("serve=1 proven=1",
                                  "serve=0 proven=0"), 1000, 1000)
        assert check(GOOD.replace("why=serving", "why=serr"), 1000, 1000)
        assert check(GOOD.replace("pres=25", "pres=0"), 1000, 1000)
        print("check_rt71_tudo_log selftest OK")
        return 0
    if not args:
        print(__doc__)
        return 2
    t = open(args[0], errors="replace").read()
    fails = check(t, baseline, rt70_copy)
    for f in fails:
        print("FAIL", f)
    print("rt71 tudo-combinada gate:", "OK" if not fails else "REPROVADO")
    return 0 if not fails else 1

if __name__ == "__main__":
    sys.exit(main())
