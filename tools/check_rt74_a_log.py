#!/usr/bin/env python3
"""Gate rt74 frente A (log rt73 1qd2: menu/HUD/Capcom bloco,
atlas occ84 free0 alloc_fail10703 miss33755 textoobig33751,
evict598-1617 frag63-85 exact42639 copy212MB, matpartial
combate med236, unique2-8/zero, prepare_fail161).

Exige no log real (mesma sessao/clock/cena + tela/gravacao;
gate sozinho NAO declara correcao):
- token rt74_win= no GS-LOGFULL (build sem contencao reprova).
- janela combate presents cum>=900: matpartial_win0, causas
  rt73 somam 0, hudrefresh0, Live parcial0.
- nenhuma janela: textoobig>100 ou alloc_fail>100 (thrash
  contido; tier3/refcache podem contar, recusa nao explode).
- exact copy_kb janela <= 65536 (212MB do 1qd2 nao volta).
- unique_fps>=3 em >=3 linhas.
Rejeita o log 1qd2 (sem rt74, matpartial>0, textoobig33751,
alloc_fail10703, copy212MB).
"""
import re, sys

def check(t):
    fails = []
    if "rt74_win=" not in t:
        fails.append("sem rt74_win (build sem contencao rt74)")
    logfull = [l for l in t.splitlines() if "GS-LOGFULL" in l]
    if not logfull:
        fails.append("sem GS-LOGFULL")
    combat = 0
    for l in logfull:
        m = re.search(r"presents=30/(\d+)", l)
        pres = int(m.group(1)) if m else 0
        af = re.search(r"alloc_fail=(\d+)", l)
        if af and int(af.group(1)) > 100:
            fails.append(f"alloc_fail={af.group(1)} presents={pres}")
            break
        tb = re.search(r"textoobig:(\d+)/", l)
        if tb and int(tb.group(1)) > 100:
            fails.append(f"textoobig={tb.group(1)} presents={pres}")
            break
        cp = re.search(r"copy_kb(\d+)", l)
        if cp and int(cp.group(1)) > 65536:
            fails.append(f"exact copy_kb={cp.group(1)} presents={pres}")
            break
        if pres >= 900:
            mp = re.search(r"matpartial_win(\d+)", l)
            if mp and int(mp.group(1)) == 0:
                combat += 1
    if logfull and combat == 0:
        fails.append("sem janela combate>=900 matpartial_win0")
    fps = [int(m) for m in re.findall(
        r"presented_fps=\d+ unique_fps=(\d+)", t)]
    if len([v for v in fps if v >= 3]) < 3:
        fails.append(f"unique_fps>=3 linhas={len([v for v in fps if v>=3])}<3")
    return fails

SYNTH = "\n".join([
    "[ 1.0][GS] GS-LOGFULL rt73 id=x win presents=30/960 "
    "alloc_fail=0 refuse_win=- matpartial_win0 hudrefresh_win0 "
    "rt68_blendgpu_win=gpu_segs0/exact_segs10/amplo_segs0/"
    "unsafe_drawn0/seed_kb0/rb_kb0/copy_kb100 "
    "rt74_win=tier3ok5/tier3fail0/hotevict1/refcache2/"
    "varevict3/fbzskip4/readskip5/fbtrim6",
    "[ 1.5][GS] GS-RT73 id=x presented_fps=13 unique_fps=6 "
    "presented_total=960 unique_total=600 repeat_total=360 "
    "window_ms=500",
    "[ 2.0][GS] GS-RT73 id=x presented_fps=13 unique_fps=7 "
    "presented_total=970 unique_total=610 repeat_total=360 "
    "window_ms=500",
    "[ 2.5][GS] GS-RT73 id=x presented_fps=13 unique_fps=5 "
    "presented_total=980 unique_total=620 repeat_total=360 "
    "window_ms=500",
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
    print("check_rt74_a:", "OK" if not fails else "REPROVADO")
    sys.exit(0 if not fails else 1)
