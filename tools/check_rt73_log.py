#!/usr/bin/env python3
"""Gate rt73 frente A (log rt72 6qiw: boot direct30/30,
janela300 prepare_fail13 cand=-1 DISPFB troca chave
140/10 -> 0/210 CT24, matpartial med31 cum398 100%
feedback textura rt8_fbmat-cross_full, barrier/rt70haz=0).

Exige no log real (mesma sessao/clock/cena + tela/gravacao;
gate sozinho NAO declara correcao):
- rt73 tokens: GS-PRESENT rt73_prepfail= e GS-LOGFULL
  rt73_win= (build sem nomeacao reprova).
- prepare_fail_win=0 em TODA janela GS-PRESENT (transicao
  inclusa; bootstrap seed VRAM ou epoch residente).
- nz_rgb>0 apos present30 (GS-NZ-BUF).
- combate: janela GS-LOGFULL presents cum>=900 com
  matpartial_win0, hudrefresh0/hudgpu0 e soma das causas
  rt73 (fb+refuse+barrier+wo) == matpartial_win (0) e
  fbnohit+fbsnap+fbplane == matfb (nomeacao fecha).
- Live parcial=0 (rt68pisca2_win live0) em janela >=900.
- unique_fps>=3 em >=3 linhas presented_fps.
Rejeita o log 6qiw (prepare_fail13, matpartial>0, sem rt73,
sem janela combate>=900).
"""
import re, sys

def check(t):
    fails = []
    if "rt73_prepfail=" not in t:
        fails.append("sem rt73_prepfail (build sem nomeacao)")
    if "rt73_win=" not in t:
        fails.append("sem rt73_win (build sem nomeacao)")
    pres = [l for l in t.splitlines() if "GS-PRESENT" in l]
    if not pres:
        fails.append("sem GS-PRESENT")
    for l in pres:
        m = re.search(r"prepare_fail_win=(\d+)", l)
        if not m:
            fails.append("GS-PRESENT sem prepare_fail_win")
            break
        if int(m.group(1)):
            p = re.search(r"presents=(\d+)", l)
            fails.append(
                f"prepare_fail_win={m.group(1)} "
                f"presents={p.group(1) if p else '?'}")
            break
    nz = [(int(a), int(b)) for a, b in re.findall(
        r"GS-NZ-BUF present=(\d+).*?nz_rgb=(\d+)", t)]
    if not any(p > 30 and v > 0 for p, v in nz):
        fails.append("nz_rgb>0 apos present30 ausente")
    fps = [int(m) for m in re.findall(
        r"presented_fps=\d+ unique_fps=(\d+)", t)]
    if len([v for v in fps if v >= 3]) < 3:
        fails.append(f"unique_fps>=3 linhas={len([v for v in fps if v>=3])}<3")
    live_ok = False
    for l in pres:
        m = re.search(r"presents=(\d+)", l)
        if m and int(m.group(1)) >= 900:
            mm = re.search(r"rt68pisca2_win=live(\d+)/", l)
            if mm and int(mm.group(1)) == 0:
                live_ok = True
            elif mm:
                fails.append(f"live parcial={mm.group(1)} combate")
    if not live_ok:
        fails.append("sem janela combate>=900 live0")
    win = 0
    for l in t.splitlines():
        if "GS-LOGFULL" not in l or "matpartial_win" not in l:
            continue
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
        c = re.search(
            r"rt73_win=matfb(\d+)/matrefuse(\d+)/matbarrier(\d+)/"
            r"matwo(\d+)/fbnohit(\d+)/fbsnap(\d+)/fbplane(\d+)/", l)
        if not c:
            fails.append("combate sem rt73_win causas")
        elif mm:
            cause = sum(int(c.group(i)) for i in range(1, 5))
            fbhit = sum(int(c.group(i)) for i in range(5, 8))
            if cause != int(mm.group(1)):
                fails.append(
                    f"causa rt73 soma={cause} != "
                    f"matpartial_win={mm.group(1)} (ponto cego)")
            if fbhit != int(c.group(1)):
                fails.append(
                    f"fb hit soma={fbhit} != matfb={c.group(1)}")
    if not win:
        fails.append("sem janela combate presents>=900")
    return fails

GOOD = (
    "GS-NZ-BUF present=45 role=disp fbp=210 fbw=10 psm=1 "
    "nz_rgb=12345 nz_alpha=0 max_rgb=255 total=286720 prims=10\n"
    + "GS-RT73 id=rt73 presented_fps=30 unique_fps=28 "
      "presented_total=900 unique_total=840 repeat_total=60 "
      "window_ms=500\n" * 3
    + "GS-PRESENT rt73 win presents=930 direct_win=30 "
      "prepare_fail_win=0 disp=210/1 "
      "rt68pisca2_win=live0/held10/renew5/source_switch0/"
      "hud_divergent0/max_age180 "
      "rt73_prepfail=noepoch0/wrongkey0/wrongpsm0/nofbw0/"
      "zalias0/staleempty0/seedfb0/heldkey0/other0 "
      "lastfail=disp0/choice0/psm0/cand-99\n"
      "GS-LOGFULL rt73 win presents=30/930 matpartial_win0 "
      "hudrefresh0/hudgpu0 "
      "rt73_win=matfb0/matrefuse0/matbarrier0/matwo0/"
      "fbnohit0/fbsnap0/fbplane0/exactskip12/residentskip0/"
      "decode0/prepfail0/noepoch0/wrongkey0/staleempty0/"
      "bootseed1/bootkb1120\n")

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if "--selftest" in sys.argv:
        assert check(GOOD) == [], check(GOOD)
        assert check(GOOD.replace("prepare_fail_win=0",
                                  "prepare_fail_win=13"))
        assert check(GOOD.replace("matpartial_win0",
                                  "matpartial_win31"))
        assert check(GOOD.replace("nz_rgb=12345", "nz_rgb=0"))
        assert check(GOOD.replace("hudrefresh0", "hudrefresh1"))
        assert check(GOOD.replace("live0/held", "live1/held"))
        assert check(GOOD.replace("unique_fps=28", "unique_fps=2"))
        assert check(GOOD.replace("presents=30/930",
                                  "presents=30/300"))
        # Causa nao fecha com matpartial = ponto cego novo.
        assert check(GOOD.replace("matfb0", "matfb1"))
        assert check(GOOD.replace("fbnohit0", "fbnohit1"))
        assert check(GOOD.replace("rt73_win=", "rt72_win="))
        print("check_rt73_log selftest OK")
        return 0
    if not args:
        print(__doc__); return 2
    t = open(args[0], errors="replace").read()
    fails = check(t)
    for f in fails:
        print("FAIL", f)
    print("rt73 frente A gate:", "OK" if not fails else "REPROVADO")
    return 0 if not fails else 1

if __name__ == "__main__":
    sys.exit(main())
