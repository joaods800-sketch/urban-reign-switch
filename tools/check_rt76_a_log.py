#!/usr/bin/env python3
"""Gate rt76 frente A grafico/atlas (CTTR MIT pools kept x
transiente + protecao batch + guarda serial; GT4 MIT reuso
so apos fence+3 presents; CTTR snapshot intersecao/Exact
word-set). Base rt75 33f8e3a, logs reais rt74 4csu / rt73
1qd2 rejeitados.

Exige no log real (mesma sessao/clock/cena + tela/gravacao;
gate sozinho NAO declara correcao):
- id=rt76-tudo-combinada e token rt76_win= no GS-LOGFULL.
- sprite_exact_refused=0 em toda janela (defesa rt75 intacta).
- janela combate presents cum>=900: matpartial_win0 e
  exact_segs>0 (tri dual exact preservado).
- nenhuma janela shelf cega (occ<50 free_px=0 largest=0
  evict>0).
- tokens rt76 exercitados >0 em alguma janela: kept_slots,
  (quar_reused+quar_blocked), isect_saved_px; word_merged e
  kept_blocked reportados (podem ser 0 sem thrash).
- unique_fps>=3 em >=3 linhas.
"""
import re, sys

def _n(pat, line):
    m = re.search(pat, line)
    return int(m.group(1)) if m else 0

def check(t):
    fails = []
    if "id=rt76-tudo-combinada" not in t:
        fails.append("sem id=rt76-tudo-combinada")
    if "rt76_win=" not in t:
        fails.append("sem rt76_win (build sem frente A rt76)")
    logfull = [l for l in t.splitlines() if "GS-LOGFULL" in l]
    if not logfull:
        fails.append("sem GS-LOGFULL")
    combat = 0
    kept = quar = isect = 0
    for l in logfull:
        pres = _n(r"presents=30/(\d+)", l)
        if _n(r"sprite_exact_refused(\d+)", l) > 0:
            fails.append(f"sprite_exact_refused>0 presents={pres}")
            break
        occ = _n(r"occ_pct=(\d+)", l)
        if (occ < 50 and _n(r"free_px=(\d+)", l) == 0
                and _n(r"largest_free=(\d+)", l) == 0
                and _n(r"\bevict=(\d+)", l) > 0):
            fails.append(f"shelf cega occ{occ} presents={pres}")
            break
        kept = max(kept, _n(r"kept_slots(\d+)", l))
        quar += (_n(r"quar_reused(\d+)", l)
                 + _n(r"quar_blocked(\d+)", l))
        isect += _n(r"isect_saved_px(\d+)", l)
        if pres >= 900 and _n(r"matpartial_win(\d+)", l) == 0 \
                and "matpartial_win" in l \
                and _n(r"exact_segs(\d+)", l) > 0:
            combat += 1
    if logfull and combat == 0:
        fails.append("sem janela combate>=900 matpartial0 exact>0")
    if logfull and kept == 0:
        fails.append("kept_slots=0 (pool kept nao exercitado)")
    if logfull and quar == 0:
        fails.append("quar_reused+quar_blocked=0 (quarentena nao exercitada)")
    if logfull and isect == 0:
        fails.append("isect_saved_px=0 (intersecao nao exercitada)")
    fps = [int(x) for x in re.findall(
        r"presented_fps=\d+ unique_fps=(\d+)", t)]
    if len([v for v in fps if v >= 3]) < 3:
        fails.append(f"unique_fps>=3 linhas={len([v for v in fps if v>=3])}<3")
    return fails

SYNTH = "\n".join([
    "[ 1.0][GS] GS-LOGFULL rt75 id=rt76-tudo-combinada win "
    "presents=30/960 atlas 2048x2048 occ_pct=23 live=8 "
    "free_slots=4 live_px=1 free_px=999 largest_free=500 "
    "frag_pct=10 evict=3 matpartial_win0 "
    "rt68_blendgpu_win=gpu_segs0/exact_segs10/amplo_segs0/"
    "unsafe_drawn0/seed_kb0/rb_kb0/copy_kb100 "
    "rt75_win=sprite_exact_refused0/varev_blocked_pend2/"
    "shelf_mat_px999/shelf_mat_calls1/unrep_px0/"
    "crash_watch_seq10/crash_watch_submits20 "
    "rt76_win=kept_slots5/kept_px12345/kept_blocked2/"
    "batch_blocked1/quar_slots1/quar_blocked3/quar_reused4/"
    "quar_escape0/kept_promoted5/isect_saved_px9999/word_merged7",
    "[ 1.5][GS] GS-RT75 id=rt76-tudo-combinada presented_fps=13 unique_fps=6",
    "[ 2.0][GS] GS-RT75 id=rt76-tudo-combinada presented_fps=13 unique_fps=7",
    "[ 2.5][GS] GS-RT75 id=rt76-tudo-combinada presented_fps=13 unique_fps=5",
])

if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "--selftest":
        f = check(SYNTH)
        print("selftest:", "OK" if not f else f"FALHOU {f}")
        sys.exit(0 if not f else 1)
    t = open(sys.argv[1], errors="ignore").read()
    fails = check(t)
    for f in fails:
        print("FAIL:", f)
    print("check_rt76_a:", "OK" if not fails else "REPROVADO")
    sys.exit(0 if not fails else 1)
