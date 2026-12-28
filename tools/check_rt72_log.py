#!/usr/bin/env python3
"""Gate rt72 Frente A present (log rt71 urban__28__0_xrym:
prepare_fail=106, nz_rgb=0 em todos buffers, refuse_feedback
490/137760, submits=0 ate present60, copia140 pulada com
scanout apresentando 140/10). Exige tokens rt72, boot com
footexact>0 ou copy140_exec>0, nz_rgb>0 em buffer disp/frame
apos present>=30, prepare_fail_win=0 na ultima janela e
matpartial_win=0 nas janelas. Rejeita o log rt71.
Correcao NAO declarada sem tela/log/gravacao mesma sessao."""
import re, sys

def check(t):
    fails = []
    if "rt72_win=footexact" not in t:
        fails.append("sem rt72_win (pre-rt72)")
    if "rt72_prepfail_cand=" not in t:
        fails.append("sem rt72_prepfail_cand")
    foot = [int(m.group(1)) for m in
            re.finditer(r"rt72_win=footexact(\d+)", t)]
    c140 = [int(m.group(1)) for m in
            re.finditer(r"rt72_copy140_exec=(\d+)", t)]
    if foot and not any(foot) and c140 and not any(c140):
        fails.append("footexact=0 e copy140_exec=0 no boot")
    nz_ok = False
    for l in t.splitlines():
        m = re.search(
            r"GS-NZ-BUF present=(\d+) role=(disp|frame0|frame1)"
            r".*nz_rgb=(\d+)", l)
        if m and int(m.group(1)) >= 30 and int(m.group(3)) > 0:
            nz_ok = True
    if not nz_ok:
        fails.append("nz_rgb=0 em disp/frame apos present30")
    pf = [int(m.group(1)) for m in
          re.finditer(r"prepare_fail_win=(\d+)", t)]
    if not pf:
        fails.append("sem GS-PRESENT")
    elif pf[-1]:
        fails.append(f"prepare_fail_win ultima janela={pf[-1]}")
    for m in re.finditer(r"matpartial_win(\d+)", t):
        if int(m.group(1)):
            fails.append(f"matpartial_win={m.group(1)}")
            break
    return fails

if __name__ == "__main__":
    t = open(sys.argv[1]).read()
    fails = check(t)
    for f in fails:
        print("FAIL", f)
    print("check_rt72:", "FALHOU" if fails else "OK")
    sys.exit(1 if fails else 0)
