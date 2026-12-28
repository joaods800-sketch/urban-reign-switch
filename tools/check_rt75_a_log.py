#!/usr/bin/env python3
"""Gate rt75 frente A (log rt74 4csu: abertura 13,41s crash
pos-Capcom/carga filme, menu/HUD/Capcom embaralhados igual
rt73, combate suave sem pisca relato fora do log; atlas
occ23 free_px=0 largest_free=0 evict=miss=varevict,
exact_segs37224 na janela Capcom, dual_c128 cum ~87k).

Exige no log real (mesma sessao/clock/cena + tela/gravacao;
gate sozinho NAO declara correcao):
- token rt75_win= no GS-LOGFULL e rt75_sprite_dual_cpu>0
  (sprite dual CPU rt69; build rt74 reprova).
- sprite_exact_refused=0 em toda janela (defesa nao disparou:
  gate do core segurou; >0 = caminho vazou p/ exact).
- janela combate presents cum>=900: matpartial_win0 e
  exact_segs>0 (tri dual exact do combate preservado, sem
  replay pesado voltando).
- nenhuma janela occ_pct<50 com free_px=0 E
  largest_free=0 E evict>0 (shelf enxerga livre real;
  4csu occ23/free0/evict89 reprova).
- unique_fps>=3 em >=3 linhas.
Rejeita o log 4csu (sem rt75, shelf cega, sem combate>=900).
Crash pos-Capcom: causa NAO provada na frente A;
crash_watch_seq/submits no rt75_win e breadcrumb nomeado.
"""
import re, sys

def check(t):
    fails = []
    if "rt75_win=" not in t:
        fails.append("sem rt75_win (build sem frente A rt75)")
    m = re.search(r"rt75_sprite_dual_cpu=(\d+)", t)
    if not m or int(m.group(1)) == 0:
        fails.append("rt75_sprite_dual_cpu=0/ausente (sprite dual nao voltou CPU)")
    logfull = [l for l in t.splitlines() if "GS-LOGFULL" in l]
    if not logfull:
        fails.append("sem GS-LOGFULL")
    combat = 0
    for l in logfull:
        pm = re.search(r"presents=30/(\d+)", l)
        pres = int(pm.group(1)) if pm else 0
        sr = re.search(r"sprite_exact_refused(\d+)", l)
        if sr and int(sr.group(1)) > 0:
            fails.append(f"sprite_exact_refused={sr.group(1)} presents={pres}")
            break
        occ = re.search(r"occ_pct=(\d+)", l)
        free = re.search(r"free_px=(\d+)", l)
        lf = re.search(r"largest_free=(\d+)", l)
        ev = re.search(r"\bevict=(\d+)", l)
        if (occ and free and lf and ev and int(occ.group(1)) < 50
                and int(free.group(1)) == 0
                and int(lf.group(1)) == 0
                and int(ev.group(1)) > 0):
            fails.append(
                f"shelf cega occ{occ.group(1)} free0 evict{ev.group(1)} "
                f"presents={pres}")
            break
        if pres >= 900:
            mp = re.search(r"matpartial_win(\d+)", l)
            ex = re.search(r"exact_segs(\d+)", l)
            if mp and int(mp.group(1)) == 0 and ex and int(ex.group(1)) > 0:
                combat += 1
    if logfull and combat == 0:
        fails.append("sem janela combate>=900 matpartial0 exact>0")
    fps = [int(x) for x in re.findall(
        r"presented_fps=\d+ unique_fps=(\d+)", t)]
    if len([v for v in fps if v >= 3]) < 3:
        fails.append(f"unique_fps>=3 linhas={len([v for v in fps if v>=3])}<3")
    return fails

SYNTH = "\n".join([
    "[ 1.0][GS] GS-FWD rt75_sprite_dual_cpu=1234",
    "[ 1.0][GS] GS-LOGFULL rt74 id=x win presents=30/960 "
    "atlas 2048x2048 occ_pct=23 live=8 free_slots=4 live_px=1 "
    "free_px=999 largest_free=500 frag_pct=10 evict=0 "
    "matpartial_win0 "
    "rt68_blendgpu_win=gpu_segs0/exact_segs10/amplo_segs0/"
    "unsafe_drawn0/seed_kb0/rb_kb0/copy_kb100 "
    "rt75_win=sprite_exact_refused0/varev_blocked_pend2/"
    "shelf_mat_px999/shelf_mat_calls1/unrep_px0/"
    "crash_watch_seq10/crash_watch_submits20",
    "[ 1.5][GS] GS-RT73 id=x presented_fps=13 unique_fps=6",
    "[ 2.0][GS] GS-RT73 id=x presented_fps=13 unique_fps=7",
    "[ 2.5][GS] GS-RT73 id=x presented_fps=13 unique_fps=5",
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
    print("check_rt75_a:", "OK" if not fails else "REPROVADO")
    sys.exit(0 if not fails else 1)
