#!/usr/bin/env python3
"""Gate rt71 Frente A grafico (log rt70: exact med2067/janela,
copy_kb med52671, matpartial cum10117). Herda rt70 e exige
rt71_win presente, copies<=exact_segs por janela combate e
copy_kb/janela < base rt70 mesma cena (--rt70-copy-kb). Janelas de combate
(GS-LOGFULL presents cum>=900): matpartial_win=0,
seed_kb+rb_kb <5% da base rt68 mesma cena/clock
(--baseline-kb obrigatorio), hudrefresh/hudgpu=0, live
parcial=0 (GS-PRESENT), rt70haz presente no GS-GPU-SINK e
delta writeonly=0 entre primeira/ultima linha do sink em
combate (escrita exata nunca materializa). Rejeita o log
real fl7e (matpartial med1086/janela, sem rt70haz).
Correcao NAO declarada sem tela/gravacao mesma sessao."""
import re, sys

HAZ = re.compile(
    r"rt70haz=read(\d+),(\d+),(\d+)/writeonly(\d+),(\d+),(\d+)/"
    r"wexact(\d+),(\d+),(\d+)/kind(\d+),(\d+),(\d+),(\d+),"
    r"(\d+),(\d+),(\d+)")

def check(t, baseline_kb, rt70_copy_kb=0):
    fails = []
    if not baseline_kb:
        fails.append("sem --baseline-kb rt68 mesma cena/clock")
    if not rt70_copy_kb:
        fails.append("sem --rt70-copy-kb base mesma cena/clock")
    win = 0
    for l in t.splitlines():
        if "GS-PRESENT" in l and "rt68pisca2_win=" in l:
            m = re.search(r"presents=(\d+)", l)
            if not m or int(m.group(1)) < 900:
                continue
            m = re.search(r"rt68pisca2_win=live(\d+)/", l)
            if m and int(m.group(1)):
                fails.append(f"live parcial={m.group(1)}")
        if "GS-LOGFULL" in l and "matpartial_win" in l:
            m = re.search(r"presents=\d+/(\d+)", l)
            if not m or int(m.group(1)) < 900:
                continue
            win += 1
            ms = re.search(r"seed_kb=(\d+) rb_kb=(\d+)", l)
            mm = re.search(r"matpartial_win(\d+)", l)
            mh = re.search(r"hudrefresh(\d+)/hudgpu(\d+)", l)
            if not (ms and mm):
                fails.append("janela LOGFULL sem seed/rb/matpartial")
                continue
            seed, rb = int(ms.group(1)), int(ms.group(2))
            if baseline_kb and (seed + rb) * 20 >= baseline_kb:
                fails.append(
                    f"seed+rb={seed+rb}kb >=5% base {baseline_kb}kb")
            if int(mm.group(1)):
                fails.append(f"matpartial_win={mm.group(1)}")
            if mh and (int(mh.group(1)) or int(mh.group(2))):
                fails.append("hud refresh sobre held != 0")
            m71 = re.search(
                r"exact_segs(\d+).*copy_kb(\d+).*"
                r"rt71_win=copies(\d+)/skip(\d+)/"
                r"aliaspage(\d+)/snapsub(\d+)", l)
            if not m71:
                fails.append("janela sem rt71_win (pre-rt71)")
            else:
                exact, copy_kb, copies = (int(m71.group(1)),
                    int(m71.group(2)), int(m71.group(3)))
                if copies > exact:
                    fails.append(
                        f"rt71 copies={copies} > exact={exact}")
                if rt70_copy_kb and exact and \
                        copy_kb >= rt70_copy_kb:
                    fails.append(
                        f"copy_kb={copy_kb} >= base rt70 "
                        f"{rt70_copy_kb}")
    if not win:
        fails.append("sem janela combate presents>=900")
    haz = [tuple(map(int, m.groups()))
           for l in t.splitlines() if "GS-GPU-SINK" in l
           for m in [HAZ.search(l)] if m]
    if not haz:
        fails.append("sem rt70haz no GS-GPU-SINK (pre-rt70)")
    else:
        wo = sum(haz[-1][3:6]) - sum(haz[0][3:6])
        if wo:
            fails.append(f"rt70 writeonly_mat delta={wo}")
    return fails

GOOD = (
    "GS-PRESENT rt70 id=rt70-tudo-combinada win presents=930 "
    "rt68pisca2_win=live0/held10/renew5/source_switch0/"
    "hud_divergent0/max_age180\n"
    "GS-LOGFULL rt70 id=rt70-tudo-combinada win presents=30/930 "
    "seed_kb=10 rb_kb=10 matpartial_win0 "
    "rt68_blendgpu_win=gpu_segs10/exact_segs10/amplo_segs0/"
    "unsafe_drawn0/seed_kb10/rb_kb10/copy_kb100 "
    "rt71_win=copies3/skip7/aliaspage2/snapsub1 "
    "rt70auth=hudblocked10/held10/fullmat0,0,0,0/"
    "hudrefresh0/hudgpu0\n"
    "GS-GPU-SINK matpartial0 rt70haz=read0,0,0/"
    "writeonly0,0,0/wexact5,3,0/kind0,0,0,0,0,0,0\n"
    "GS-GPU-SINK matpartial0 rt70haz=read0,0,0/"
    "writeonly0,0,0/wexact9,7,0/kind0,0,0,0,0,0,0\n")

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
        assert check(GOOD.replace("matpartial_win0",
                                  "matpartial_win1086"), 1000, 1000)
        assert check(GOOD.replace("seed_kb=10", "seed_kb=900"),
                     1000, 1000)
        assert check(GOOD.replace("writeonly0,0,0/wexact9",
                                  "writeonly1,0,0/wexact9"), 1000, 1000)
        assert check(GOOD.replace("rt70haz=", "rt70hazX="), 1000, 1000)
        assert check(GOOD.replace("copies3", "copies30"),
                     1000, 1000)
        assert check(GOOD.replace("copy_kb100", "copy_kb5000"),
                     1000, 1000)
        assert check(GOOD.replace("rt71_win=", "rt71_winX="),
                     1000, 1000)
        print("check_rt71_log selftest OK")
        return 0
    if not args:
        print(__doc__)
        return 2
    t = open(args[0], errors="replace").read()
    fails = check(t, baseline, rt70_copy)
    for f in fails:
        print("FAIL", f)
    print("rt71 frente A gate:", "OK" if not fails else "REPROVADO")
    return 0 if not fails else 1

if __name__ == "__main__":
    sys.exit(main())
