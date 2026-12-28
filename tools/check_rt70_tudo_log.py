#!/usr/bin/env python3
"""Gate rt70 TUDO COMBINADA (id=rt70-tudo-combinada): A autoridade
+ B quit produtor SIF/IOP/ADX + C cutscene serve. Base rt69
ddc9616 (dfbaf45+d0650ea+954acdd + dual->exact integracao).
- Identidade: GS-PRESENT/GS-LOGFULL/GS-RT70 id=rt70-tudo-combinada
  (5 linhas), barrier fragments, presented/unique honesto >=3;
  rejeita id rt69/rt70-autoridade e tokens rt69auth/rt69prod.
- A: check_rt70_log (matpartial=0 combate, seed+rb<5% base rt68
  mesma cena/clock via --baseline-kb obrigatorio, hudrefresh/
  hudgpu=0, live=0, rt70haz writeonly delta=0).
- B: sem hang passa; com hang exige rt70wait nomeado + dual ring
  trans>0/trans48 nao vazio + chains + rt70freeze hist_total>0 +
  watch + sifDma + rt70prod/rt70iop/rt70audio. Sem ABA/SIGNAL
  fabricado e do codigo, nao do log.
- C: MOVIE-DIRECT census com why=/feed=/fed_kb/pics/shadow_drop/
  serr_ev, closes=1; serve=1 exige proven=1, why=serving,
  pushed>0 e (auto=1 ou serve_flag=1); why=no_feed com feed=1
  reprova (bug rt69 pushed=0); shadow=0 so kill/fallback nomeado.
Correcao NAO declarada sem tela/log/gravacao mesma sessao/clock/cena.
matpartial=0 NAO provado ate este gate passar em log real de combate.
"""
import importlib.util, pathlib, re, sys

def _load(name):
    p = pathlib.Path(__file__).with_name(name)
    spec = importlib.util.spec_from_file_location(name[:-3], p)
    m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
    return m

def check(t, baseline_kb):
    fails = []
    for s in ("GS-PRESENT rt70 id=rt70-tudo-combinada",
              "GS-LOGFULL rt70 id=rt70-tudo-combinada",
              "rt70auth_win=", "rt70auth=hudblocked", "MOVIE-DIRECT ",
              "rt70haz="):
        if s not in t:
            fails.append(f"sem {s}")
    if not re.search(r"GS-RT70 id=rt70-tudo-combinada barrier_blit_cum=\d+ mode=fragments", t):
        fails.append("sem GS-RT70 barrier")
    if not re.search(r"GS-RT70 id=rt70-tudo-combinada watchdog=passive_atomic", t):
        fails.append("sem GS-RT70 watchdog")
    fps = re.findall(r"GS-RT70 id=rt70-tudo-combinada presented_fps=\d+ "
                     r"unique_fps=\d+ presented_total=\d+ unique_total=\d+ "
                     r"repeat_total=\d+ window_ms=500", t)
    if len(fps) < 3:
        fails.append(f"GS-RT70 unique_fps linhas={len(fps)}<3")
    for s in ("id=rt69-tudo-combinada", "id=rt70-autoridade",
              "GS-PRESENT rt69", "GS-LOGFULL rt69", "GS-RT69",
              "rt69auth", "rt69prod", "rt69sif"):
        if s in t:
            fails.append(f"label antigo {s} presente")
    # A (autoridade / matpartial)
    fails += ["A: " + f for f in _load("check_rt70_log.py").check(t, baseline_kb)]
    # B (quit produtor): hang tem que nomear a espera rt70
    hangs = [l for l in t.splitlines() if "hang-diag rt32-load" in l
             and re.search(r"gif_age_s=(\d+)", l)
             and int(re.search(r"gif_age_s=(\d+)", l).group(1)) >= 5]
    if hangs:
        last = hangs[-1]
        for s in ("rt70wait=", "rt70prod(", "trans48[", "chains[",
                  "rt70freeze(", "hist_total=", "top[", "watch[",
                  "sifDma", "rt70iop(", "run_age_ms=", "rt70audio(",
                  "remote_age_ms="):
            if s not in last:
                fails.append(f"B: hang sem {s}")
        def num(k):
            m = re.search(rf"{k}=(0x[0-9a-fA-F]+|\d+)", last)
            return int(m.group(1), 0) if m else 0
        if num("trans") == 0:
            fails.append("B: dual ring sem eventos de transicao")
        if num("hist_total") == 0:
            fails.append("B: histograma de PC vazio no freeze")
        if "trans48[]" in last.replace(" ", ""):
            fails.append("B: trans48 vazio: transicao nao sobreviveu")
        wait = re.search(r"rt70wait=([A-Za-z0-9_]+)", last)
        if not wait or wait.group(1) in ("", "none", "unknown"):
            fails.append("B: rt70wait nao nomeado")
    # C (cutscene serve + why census)
    movie = [l for l in t.splitlines() if "MOVIE-DIRECT shadow=" in l]
    if not movie:
        fails.append("C: sem census MOVIE-DIRECT")
    for l in movie:
        m = re.search(r"MOVIE-DIRECT shadow=(\d) serve_flag=(\d) auto=(\d) "
                      r"serve=(\d) proven=(\d).*pushed=(\d+).*reason=(\S+) "
                      r"closes=(\d) feed=(\d) fed_kb=(\d+) pics=(\d+) "
                      r"rec_skip=(\d+) shadow_drop=(\d+) serr_ev=(\d+) "
                      r"feed_dead=(\d+) why=(\S+)", l)
        if not m:
            fails.append("C: census sem why/feed/shadow_drop (pre-rt70?)")
            continue
        (shadow, sflag, auto, serve, proven, pushed, reason, closes,
         feed, fed_kb, pics, _rs, _sd, _se, _fd, why) = m.groups()
        if closes != "1":
            fails.append("C: contadores ring nao fecham (closes=0)")
        if serve == "1" and proven != "1":
            fails.append("C: serve sem gate provado")
        if serve == "1" and auto != "1" and sflag != "1":
            fails.append("C: serve sem auto/serve_flag")
        if serve == "1" and why != "serving":
            fails.append(f"C: serve=1 mas why={why}")
        if serve == "1" and int(pushed) == 0:
            fails.append("C: serve=1 mas pushed=0")
        if why == "no_feed" and feed == "1":
            fails.append("C: why=no_feed com feed=1 (bug pushed=0 rt69)")
        if shadow == "0" and reason == "-" and why != "killswitch":
            fails.append("C: shadow=0 sem kill/fallback nomeado")
    return fails

GOOD = (
    "GS-RT70 id=rt70-tudo-combinada watchdog=passive_atomic\n"
    + "GS-RT70 id=rt70-tudo-combinada presented_fps=30 unique_fps=28 "
      "presented_total=900 unique_total=840 repeat_total=60 window_ms=500\n" * 3
    + "GS-RT70 id=rt70-tudo-combinada barrier_blit_cum=10 mode=fragments\n"
    "GS-PRESENT rt70 id=rt70-tudo-combinada win presents=930 "
    "rt68pisca2_win=live0/held10/renew5/source_switch0/"
    "hud_divergent0/max_age180 rt70auth_win=repeat3/retry0/cpu_fb0/streak3\n"
    "GS-LOGFULL rt70 id=rt70-tudo-combinada win presents=30/930 "
    "seed_kb=10 rb_kb=10 matpartial_win0 "
    "rt70auth=hudblocked10/held10/fullmat0,0,0,0/hudrefresh0/hudgpu0\n"
    "GS-GPU-SINK matpartial0 rt70haz=read0,0,0/"
    "writeonly0,0,0/wexact5,3,0/kind0,0,0,0,0,0,0\n"
    "GS-GPU-SINK matpartial0 rt70haz=read0,0,0/"
    "writeonly0,0,0/wexact9,7,0/kind0,0,0,0,0,0,0\n"
    "MOVIE-DIRECT shadow=1 serve_flag=0 auto=1 serve=1 proven=1 "
    "streak=120 gen=1 occ=1/3 pushed=120 pres=60 rep=59 starved=0 "
    "drop_old=0 drop_late=0 drop_gen=0 push_full=0 push_ahead=0 "
    "late_ms=0/0 clock=mono drift_stale=0 fallback=0 reason=- closes=1 "
    "feed=1 fed_kb=900 pics=120 rec_skip=0 shadow_drop=30 serr_ev=0 "
    "feed_dead=0 why=serving\n")

HANG = ("hang-diag rt32-load gif_age_s=9 rt70wait=flagB_clear_iop_starved "
        "rt70prod(trans=10 trans_evicted=0 hot=3) trans48[submit] "
        "chains[gif] rt70freeze(hist_total=100 top[pc=0x1 insn=0]) "
        "watch[aba=0] sifDma rt70iop(run_age_ms=9000) "
        "rt70audio(remote_age_ms=9000)\n")

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    baseline = 0
    for a in sys.argv[1:]:
        if a.startswith("--baseline-kb="):
            baseline = int(a.split("=", 1)[1])
    if "--selftest" in sys.argv:
        assert check(GOOD, 1000) == [], check(GOOD, 1000)
        assert check(GOOD, 0), "sem baseline tem que reprovar"
        assert check(GOOD.replace("id=rt70-tudo-combinada",
                                  "id=rt69-tudo-combinada"), 1000)
        assert check(GOOD.replace("matpartial_win0",
                                  "matpartial_win1086"), 1000)
        assert check(GOOD.replace("writeonly0,0,0/wexact9",
                                  "writeonly1,0,0/wexact9"), 1000)
        assert check(GOOD.replace("serve=1 proven=1",
                                  "serve=1 proven=0"), 1000)
        assert check(GOOD.replace("why=serving", "why=no_feed"), 1000)
        assert check(GOOD.replace("closes=1", "closes=0"), 1000)
        assert check(GOOD + HANG, 1000) == [], check(GOOD + HANG, 1000)
        assert check(GOOD + HANG.replace("rt70wait=", "rt70waitX="), 1000)
        print("check_rt70_tudo_log selftest OK")
        return 0
    if not args:
        print(__doc__); return 2
    t = open(args[0], errors="replace").read()
    fails = check(t, baseline)
    for f in fails:
        print("FAIL", f)
    print("rt70 tudo-combinada gate:", "OK" if not fails else "REPROVADO")
    return 0 if not fails else 1

if __name__ == "__main__":
    sys.exit(main())
