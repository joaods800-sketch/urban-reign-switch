#!/usr/bin/env python3
"""Gate rt69 Frente A autoridade unica RT residente (estudo PC
2026-12-27 itens 1+2+6): present fonte unica, HUD mesmo frame,
unique honesto. Exige, nas janelas de combate (presents>=900):
seed_kb+rb_kb <5% da base rt68 mesma cena/clock
(--baseline-kb obrigatorio, sem base reprova), matpartial_win=0,
hudrefresh/hudgpu=0 (refresh sobre held por ausencia),
live parcial=0, source_switch <1% da janela (30 presents =>
0), rt69auth presente. Rejeita log rt68 e anteriores.
Correcao NAO declarada sem tela/gravacao mesma sessao."""
import re, sys

def check(t, baseline_kb):
    fails = []
    for s in ("GS-PRESENT rt69 id=rt69-tudo-combinada", "rt69auth_win=",
              "rt69auth=hudblocked"):
        if s not in t:
            fails.append(f"sem {s}")
    for s in ("GS-PRESENT rt68", "id=rt68-tudo-combinada"):
        if s in t:
            fails.append(f"label {s} presente (log antigo)")
    if not baseline_kb:
        fails.append("sem --baseline-kb rt68 mesma cena/clock")
    win = 0
    for l in t.splitlines():
        if "GS-PRESENT rt69" in l:
            m = re.search(r"presents=(\d+)", l)
            if not m or int(m.group(1)) < 900:
                continue
            win += 1
            m = re.search(r"rt68pisca2_win=live(\d+)/held\d+/renew\d+/"
                          r"source_switch(\d+)/hud_divergent\d+", l)
            if not m:
                fails.append("janela sem rt68pisca2_win")
            else:
                if int(m.group(1)):
                    fails.append(f"live parcial={m.group(1)}")
                if int(m.group(2)) * 100 >= 30:
                    fails.append(f"source_switch={m.group(2)} >=1% janela")
        if "GS-LOGFULL" in l and "rt69auth=" in l:
            m = re.search(r"presents=\d+/(\d+)", l)
            if not m or int(m.group(1)) < 900:
                continue
            ms = re.search(r"seed_kb=(\d+) rb_kb=(\d+)", l)
            mm = re.search(r"matpartial_win(\d+)", l)
            mh = re.search(r"rt69auth=hudblocked\d+/held\d+/"
                           r"fullmat[\d,]+/hudrefresh(\d+)/hudgpu(\d+)", l)
            if not (ms and mm and mh):
                fails.append("janela LOGFULL sem seed/rb/matpartial/rt69auth")
                continue
            seed, rb = int(ms.group(1)), int(ms.group(2))
            if baseline_kb and (seed + rb) * 20 >= baseline_kb:
                fails.append(f"seed+rb={seed+rb}kb >=5% base {baseline_kb}kb")
            if int(mm.group(1)):
                fails.append(f"matpartial_win={mm.group(1)}")
            if int(mh.group(1)) or int(mh.group(2)):
                fails.append("hud refresh sobre held != 0")
    if not win:
        fails.append("sem janela combate presents>=900")
    return fails

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    baseline = 0
    for a in sys.argv[1:]:
        if a.startswith("--baseline-kb="):
            baseline = int(a.split("=", 1)[1])
    if "--selftest" in sys.argv:
        good = (
            "GS-PRESENT rt69 id=rt69-tudo-combinada win presents=930 "
            "rt68pisca2_win=live0/held10/renew5/source_switch0/"
            "hud_divergent0/max_age180 rt69auth_win=repeat3/retry0/"
            "cpu_fb0/streak3\n"
            "GS-LOGFULL rt69 id=rt69-tudo-combinada win presents=30/930 seed_kb=10 "
            "rb_kb=10 matpartial_win0 rt69auth=hudblocked10/held10/"
            "fullmat0,0,0,0/hudrefresh0/hudgpu0\n")
        assert check(good, 1000) == [], check(good, 1000)
        assert check(good, 0), "sem base tem que reprovar"
        bad = good.replace("seed_kb=10", "seed_kb=900")
        assert check(bad, 1000), "seed alto tem que reprovar"
        bad = good.replace("hudrefresh0", "hudrefresh2")
        assert check(bad, 1000), "hud refresh tem que reprovar"
        print("check_rt69_log selftest OK")
        return 0
    if not args:
        print(__doc__)
        return 2
    t = open(args[0], errors="replace").read()
    fails = check(t, baseline)
    for f in fails:
        print("FAIL", f)
    print("rt69 frente A gate:", "OK" if not fails else "REPROVADO")
    return 0 if not fails else 1

if __name__ == "__main__":
    sys.exit(main())
