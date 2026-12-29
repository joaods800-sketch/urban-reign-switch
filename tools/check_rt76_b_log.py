#!/usr/bin/env python3
"""Gate rt76 frente B (quit/produtor, audio preservado),
base rt75 33f8e3a. Adocoes: CTTR MIT contador SIF sem
handler por cid (rt76sif), RECVX MIT wait orfao reportado
com produtor esperado nomeado (rt76quit/rt76wait), un5/vcs
GPL so ideia (residuo velho posta ocupado + yield do join
rt76iop, shutdown GS antes de sair, breadcrumb rt76crumb).
Exige no log novo:
- id=rt76-tudo-combinada presente, sem id rt75;
- progresso alem da abertura: unique_total>=400 ou
  heartbeat tick>=1500 (crash pos-Capcom 4csu nao passa);
- audio preservado: ready=1, peak_win>=1000,
  nonzero_win>=10000, rt72audio coherent=1 peak>=1000;
- tokens rt76 quit EXERCITADOS: rt76quit(expected_
  producer= nomeado, last_producer=), rt76wait(orphan=
  expected= last_alive=), rt76crumb(last=), rt76sif(
  nohandler_total= last_cid= top_cid=), rt76iop(
  residue_busy_post= join_yield=) -- sessao sem freeze/
  hang nao exercita e reprova por falta de prova;
- hang (se houver): rt71ring frozen, rt70wait nomeado,
  rt74quit/rt75quit com defer_flush<=defer_set, e NENHUM
  hang sem produtor nomeado (expected vazio/none reprova;
  orphan=1 com expected nomeado e reportado, nao falha
  por si -- quem decide e tela/log/gravacao do Joao).
Rejeita os logs reais rt74 4csu e rt73 1qd2 (exit 1).
Correcao NAO declarada sem tela/log/gravacao mesma sessao,
quit1+quit2 e som audivel."""
import re, sys

NAMED = r"[A-Za-z][A-Za-z0-9_]+"

def check(t):
    fails = []
    if "id=rt76-tudo-combinada" not in t:
        fails.append("sem id=rt76-tudo-combinada")
    if "id=rt75-tudo-combinada" in t:
        fails.append("id rt75 residual no log")
    prog = any(int(m.group(1)) >= 400 for m in
               re.finditer(r"unique_total=(\d+)", t)) or \
        any(int(m.group(1)) >= 1500 for m in
            re.finditer(r"heartbeat tick=(\d+)", t))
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
            if m and b and "audio ready=1" in l \
                    and int(m.group(1)) >= 1000 \
                    and int(m.group(2)) >= 10000 \
                    and int(b.group(1)) >= 1000 \
                    and int(b.group(2)) > 0:
                regime = True
        if not regime:
            fails.append("audio nao preservado em regime: "
                         "sem ready=1/peak_win>=1000/"
                         "nonzero_win>=10000 coherent=1")
    # Tokens rt76 exercitados (produtor nomeado de verdade).
    for tok, pat in (
        ("rt76quit expected_producer",
         r"rt76quit\(expected_producer=(" + NAMED + r")"),
        ("rt76quit last_producer",
         r"rt76quit\([^)]*last_producer=(" + NAMED + r")"),
        ("rt76wait orphan/expected",
         r"rt76wait\(orphan=[01] expected=(" + NAMED +
         r") last_alive=(" + NAMED + r")\)"),
        ("rt76crumb last",
         r"rt76crumb\(last=(" + NAMED + r")"),
        ("rt76sif nohandler",
         r"rt76sif\(nohandler_total=\d+ distinct=\d+ "
         r"overflow=\d+ last_cid=0x[0-9a-fA-F]+"),
        ("rt76iop residue/join_yield",
         r"rt76iop\(residue_busy_post=\d+ join_yield=\d+\)"),
    ):
        m = re.search(pat, t)
        if not m:
            fails.append(f"token rt76 nao exercitado: {tok}")
        elif m.groups() and m.group(1) in ("none",
                                           "none_named",
                                           "unknown"):
            fails.append(f"produtor nao nomeado: {tok}="
                         f"{m.group(1)}")
    hangs = [l for l in t.splitlines()
             if "hang-diag rt32-load" in l
             and re.search(r"gif_age_s=(\d+)", l)
             and int(re.search(r"gif_age_s=(\d+)", l)
                     .group(1)) >= 5]
    for last in hangs:
        for tok in ("rt71ring(frozen=1",
                    "rt74quit(defer_claim=",
                    "rt75quit(defer_preserved=",
                    "rt76quit(expected_producer=",
                    "rt76wait(orphan="):
            if tok not in last:
                fails.append(f"hang sem {tok}")
        for src in ("rt74quit", "rt75quit"):
            m = re.search(src + r"\(.*?defer_set=(\d+) "
                          r"defer_flush=(\d+)\)", last)
            if m and int(m.group(2)) > int(m.group(1)):
                fails.append(f"{src} defer_flush>defer_set: "
                             "conclusao duplicada")
        wait = re.search(r"rt70wait=([A-Za-z0-9_]+)", last)
        if not wait or wait.group(1) in ("", "none", "unknown"):
            fails.append("hang rt70wait nao nomeado")
        exp = re.search(r"rt76wait\(orphan=[01] expected="
                        r"([A-Za-z0-9_]+)", last)
        if not exp or exp.group(1) in ("none", "none_named",
                                        "unknown"):
            fails.append("hang sem produtor esperado nomeado "
                         "(rt76wait expected)")
    return fails

GOOD = (
    "GS-RT75 id=rt76-tudo-combinada presented_fps=30\n"
    "GS-RT76 presented_total=900 unique_total=700\n"
    "heartbeat tick=2000 audio ready=1 "
    "rt72audio(peak=32765 nonzero=400000 silent=13696 "
    "coherent=1) "
    "rt73audio(peak_win=9000 nonzero_win=30000 silent_win=100 "
    "padded=12 stale_flush=1 partial=0 submit_age_ms=20 "
    "first_nonzero_ms=11000 underrun_diag=2)\n"
    "rt76crumb(event=gif_freeze a=0x2 b=0 total=9 "
    "last_producer=sif_rpc_iop_completion)\n"
    "hang-diag rt32-load gif_age_s=9 "
    "rt70wait=flagB_clear_producer_stopped_sif_alive_rpc_stale_gif_frozen "
    "rt71ring(frozen=1 aggregated=99) "
    "rt74quit(defer_claim=24000 defer_stranded=2 "
    "gate_recheck_held=5 dstat_unmask_dispatch=1 "
    "defer_set=24321 defer_flush=24321) "
    "rt75quit(defer_preserved=3 dstat_unmask_dup_skip=1 "
    "worker_recheck_held=2 defer_set=24321 "
    "defer_flush=24321) "
    "rt70iop(thread=1) rt76sif(nohandler_total=2 distinct=1 "
    "overflow=0 last_cid=0x80000701 last_fn=3 last_mode=1 "
    "last_age_ms=1200 top_cid=0x80000701 top_count=2) "
    "rt76iop(residue_busy_post=1 join_yield=4) "
    "rt76quit(expected_producer=gs_handler_10bc38_flagB "
    "last_producer=sif_rpc_iop_completion "
    "last_producer_age_ms=9000 aba_age_s=9 aba_sets=100 "
    "aba_clears=99 last_set_pc=0x10bc38 last_set_thread=2 "
    "defer_pending=0 iop_queue=0 nohandler_total=2) "
    "rt76wait(orphan=1 expected=gs_handler_10bc38_flagB "
    "last_alive=none_named) "
    "rt76crumb(last=gif_freeze a=0x2 b=0 age_ms=3000 "
    "total=9) rt70freeze(hist_total=1)\n")

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if "--selftest" in sys.argv:
        assert check(GOOD) == [], check(GOOD)
        assert check(GOOD.replace("unique_total=700",
                                  "unique_total=144")
                     .replace("tick=2000", "tick=490"))
        assert check(GOOD.replace("peak_win=9000",
                                  "peak_win=16"))
        assert check(GOOD.replace("audio ready=1",
                                  "audio ready=0"))
        assert check(GOOD.replace("id=rt76-tudo-combinada",
                                  "id=rt75-tudo-combinada"))
        assert check(GOOD.replace(
            "expected=gs_handler_10bc38_flagB",
            "expected=none_named"))
        assert check(GOOD.replace("rt76sif(nohandler_total=",
                                  "rt76sif("))
        assert check(GOOD.replace("defer_flush=24321)",
                                  "defer_flush=24328)", 1))
        assert check(GOOD.replace("rt76wait(orphan=1",
                                  "rt76wait(orphan=9"))
        print("check_rt76_b_log selftest OK")
        return 0
    if not args:
        print(__doc__); return 2
    t = open(args[0], errors="replace").read()
    fails = check(t)
    for f in fails:
        print("FAIL", f)
    print("rt76 frente B gate:", "OK" if not fails
          else "REPROVADO")
    return 0 if not fails else 1

if __name__ == "__main__":
    sys.exit(main())
