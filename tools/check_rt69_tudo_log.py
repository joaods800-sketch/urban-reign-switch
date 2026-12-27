#!/usr/bin/env python3
"""Gate rt69 TUDO COMBINADA (id=rt69-tudo-combinada): A autoridade
unica + B quit produtor/missao2 + C cutscene ring default gated.
Base rt68 dc64c37 (a56652a+bf946e4+cbbed0b).
- Identidade: GS-PRESENT/GS-LOGFULL/GS-RT69 id=rt69-tudo-combinada,
  barrier fragments, presented/unique honesto; rejeita id rt68 e
  rt69-autoridade.
- A: check_rt69_log (seed+rb<5% base rt68 mesma cena/clock via
  --baseline-kb obrigatorio, matpartial=0, hudrefresh=0, live=0,
  source_switch<1%).
- B: sem hang passa; com hang exige rt69prod/rt69sif completos e
  causa nomeada (clobber/str_gaveup/dl_chain_guard/q_max/sig/SIF).
  Sem ABA fabricada e do codigo, nao do log.
- C: MOVIE-DIRECT presente, closes=1, serve=1 exige proven=1 e
  (auto=1 ou serve_flag=1); shadow=0 so com kill/fallback nomeado
  (reason != -) -- default ativo sem flag manual.
Correcao NAO declarada sem tela/log/gravacao mesma sessao/clock/cena.
"""
import importlib.util, pathlib, re, sys

def _load(name):
    p = pathlib.Path(__file__).with_name(name)
    spec = importlib.util.spec_from_file_location(name[:-3], p)
    m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
    return m

def check(t, baseline_kb):
    fails = []
    for s in ("GS-PRESENT rt69 id=rt69-tudo-combinada",
              "GS-LOGFULL rt69 id=rt69-tudo-combinada",
              "rt69auth_win=", "rt69auth=hudblocked", "MOVIE-DIRECT "):
        if s not in t:
            fails.append(f"sem {s}")
    if not re.search(r"GS-RT69 id=rt69-tudo-combinada barrier_blit_cum=\d+ mode=fragments", t):
        fails.append("sem GS-RT69 barrier")
    fps = re.findall(r"GS-RT69 id=rt69-tudo-combinada presented_fps=\d+ "
                     r"unique_fps=\d+ presented_total=\d+ unique_total=\d+ "
                     r"repeat_total=\d+ window_ms=500", t)
    if len(fps) < 3:
        fails.append(f"GS-RT69 unique_fps linhas={len(fps)}<3")
    for s in ("id=rt68-tudo-combinada", "id=rt69-autoridade",
              "GS-PRESENT rt68", "GS-LOGFULL rt68", "GS-RT68"):
        if s in t:
            fails.append(f"label antigo {s} presente")
    # A (autoridade)
    fails += ["A: " + f for f in _load("check_rt69_log.py").check(t, baseline_kb)]
    # B (quit produtor): hang tem que nomear a espera
    hangs = [l for l in t.splitlines() if "hang-diag rt32-load" in l
             and re.search(r"gif_age_s=(\d+)", l)
             and int(re.search(r"gif_age_s=(\d+)", l).group(1)) >= 5]
    if hangs:
        last = hangs[-1]
        for s in ("rt69prod(", "sig_path=", "sig_before=", "sig_after=",
                  "clobber=", "str_gaveup=", "tadr_last=",
                  "dl_chain_guard=", "dl_chain_done=", "fdr_dropped=",
                  "rt69sif("):
            if s not in last:
                fails.append(f"B: hang sem {s}")
        def num(k):
            m = re.search(rf"{k}=(0x[0-9a-fA-F]+|\d+)", last)
            return int(m.group(1), 0) if m else 0
        named = (num("clobber") > 0 or num("str_gaveup") > 0
                 or num("dl_chain_guard") > 0 or num("q_max") > 0
                 or (num("sig_apply") > 0 and num("sig_after") != 3)
                 or num("notify_age_ms") < 5000)
        if not named:
            fails.append("B: hang sem causa nomeada rt69prod/rt69sif")
    # C (cutscene default gated)
    for l in t.splitlines():
        if "MOVIE-DIRECT shadow=" not in l:
            continue
        m = re.search(r"MOVIE-DIRECT shadow=(\d) serve_flag=(\d) auto=(\d) "
                      r"serve=(\d) proven=(\d).*reason=(\S+) closes=(\d)", l)
        if not m:
            fails.append("C: census MOVIE-DIRECT sem auto/closes (pre-rt69-tudo?)")
            continue
        shadow, sflag, auto, serve, proven, reason, closes = m.groups()
        if closes != "1":
            fails.append("C: contadores ring nao fecham (closes=0)")
        if serve == "1" and proven != "1":
            fails.append("C: serve sem gate provado")
        if serve == "1" and auto != "1" and sflag != "1":
            fails.append("C: serve sem auto/serve_flag")
        if shadow == "0" and reason == "-":
            fails.append("C: shadow=0 sem kill/fallback nomeado (default ativo)")
    return fails

GOOD = (
    "GS-RT69 id=rt69-tudo-combinada watchdog=passive_atomic\n"
    + "GS-RT69 id=rt69-tudo-combinada presented_fps=30 unique_fps=28 "
      "presented_total=900 unique_total=840 repeat_total=60 window_ms=500\n" * 3
    + "GS-RT69 id=rt69-tudo-combinada barrier_blit_cum=10 mode=fragments\n"
    "GS-PRESENT rt69 id=rt69-tudo-combinada win presents=930 "
    "rt68pisca2_win=live0/held10/renew5/source_switch0/hud_divergent0/"
    "max_age180 rt69auth_win=repeat3/retry0/cpu_fb0/streak3\n"
    "GS-LOGFULL rt69 id=rt69-tudo-combinada win presents=30/930 "
    "seed_kb=10 rb_kb=10 matpartial_win0 "
    "rt69auth=hudblocked10/held10/fullmat0,0,0,0/hudrefresh0/hudgpu0\n"
    "MOVIE-DIRECT shadow=1 serve_flag=0 auto=1 serve=1 proven=1 "
    "streak=120 gen=1 occ=1/3 pushed=120 pres=60 rep=59 starved=0 "
    "drop_old=0 drop_late=0 drop_gen=0 push_full=0 push_ahead=0 "
    "late_ms=0/0 clock=mono drift_stale=0 fallback=0 reason=- closes=1\n")

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    baseline = 0
    for a in sys.argv[1:]:
        if a.startswith("--baseline-kb="):
            baseline = int(a.split("=", 1)[1])
    if "--selftest" in sys.argv:
        assert check(GOOD, 1000) == [], check(GOOD, 1000)
        assert check(GOOD, 0), "sem baseline tem que reprovar"
        assert check(GOOD.replace("id=rt69-tudo-combinada",
                                  "id=rt68-tudo-combinada"), 1000)
        assert check(GOOD.replace("serve=1 proven=1",
                                  "serve=1 proven=0"), 1000)
        assert check(GOOD.replace("closes=1", "closes=0"), 1000)
        assert check(GOOD.replace("shadow=1", "shadow=0"), 1000)
        hang = GOOD + ("hang-diag rt32-load gif_age_s=9 rt69prod(sig_path=3 "
                       "sig_before=0x1 sig_after=0x3 clobber=2 str_gaveup=0 "
                       "tadr_last=0x10 dl_chain_guard=0 dl_chain_done=0 "
                       "fdr_dropped=0 q_max=0 sig_apply=1) "
                       "rt69sif(notify_age_ms=9000)\n")
        assert check(hang, 1000) == [], check(hang, 1000)
        print("check_rt69_tudo_log selftest OK")
        return 0
    if not args:
        print(__doc__); return 2
    t = open(args[0], errors="replace").read()
    fails = check(t, baseline)
    for f in fails:
        print("FAIL", f)
    print("rt69 tudo-combinada gate:", "OK" if not fails else "REPROVADO")
    return 0 if not fails else 1

if __name__ == "__main__":
    sys.exit(main())
