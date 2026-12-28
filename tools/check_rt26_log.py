#!/usr/bin/env python3
"""Gate objetivo do log rt26 (plano de prevencao, log h5cb).

Uso: check_rt26_log.py LOG [--min-present 900]
Falha (exit 1) se janela de combate violar: label rt26,
dead, unprot, victimhot, resetdefrag>1, reupload>10,
tex_kb>16384, refusethrash>10, epochmis>0, bounds>0, direct_win<24/30,
stale/snapinv>0, pacing avg>50ms ou max>250ms.
Nao substitui a tela do Joao (HUD/cenario/flicker/crash).
"""
import re
import sys

def fields(line):
    return dict(re.findall(r"([A-Za-z0-9_]+)=([^\s]+)", line))

def num(d, k, default=0):
    try:
        return int(str(d.get(k, default)).split("/")[0])
    except ValueError:
        return default

def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    path = sys.argv[1]
    min_present = 900
    if "--min-present" in sys.argv:
        min_present = int(sys.argv[sys.argv.index("--min-present") + 1])
    text = open(path, errors="replace").read()
    fails = []
    if "GS-LOGFULL rt26" not in text:
        fails.append("sem GS-LOGFULL rt26")
    if "GS-PRESENT rt26" not in text:
        fails.append("sem GS-PRESENT rt26")
    if "present_exception" in text or "stream_dead" in text:
        fails.append("excecao/stream_dead nomeado no log")
    windows = 0
    for line in text.splitlines():
        if "GS-LOGFULL rt26" in line:
            d = fields(line)
            total = int(d.get("presents", "0/0").split("/")[-1])
            if total < min_present:
                continue
            windows += 1
            rt26 = re.search(
                r"rt26=hudgpu(\d+)/(\d+)/(\d+)/skip(\d+)/seen(\d+) "
                r"asm(\d+)/(\d+) hotpin(\d+) victimhot(\d+) "
                r"resetdefrag(\d+) refusethrash(\d+) "
                r"variantevict(\d+) hudredraw(\d+)/(\d+) "
                r"cpuskip(\d+) bounds(\d+) epochmis(\d+)", line)
            if not rt26:
                fails.append(f"present {total}: rt26 counters ausentes")
                continue
            v = list(map(int, rt26.groups()))
            if num(d, "dead"):
                fails.append(f"present {total}: dead=1")
            if num(d, "unprot"):
                fails.append(f"present {total}: unprot={d['unprot']}")
            if v[8]:
                fails.append(f"present {total}: victimhot={v[8]}")
            if v[9] > 1:
                fails.append(f"present {total}: resetdefrag={v[9]}")
            if v[10] > 10:
                fails.append(f"present {total}: refusethrash={v[10]}")
            if v[15]:
                fails.append(f"present {total}: bounds={v[15]}")
            if v[16]:
                fails.append(f"present {total}: epochmis={v[16]}")
            reup = num(d, "reupload")
            if reup > 10:
                fails.append(f"present {total}: reupload={reup}")
            if num(d, "tex_kb") > 16384:
                fails.append(f"present {total}: tex_kb={d['tex_kb']}")
        if "GS-PRESENT rt26" in line:
            d = fields(line)
            total = num(d, "presents")
            if total < min_present:
                continue
            if num(d, "direct_win") < 24:
                fails.append(
                    f"present {total}: direct_win={d.get('direct_win')}")
            m = re.search(r"stale(\d+)/snapinv(\d+)", line)
            if m and (int(m.group(1)) or int(m.group(2))):
                fails.append(f"present {total}: stale/snapinv={m.groups()}")
            m = re.search(r"pacing_ms avg=(\d+) max=(\d+)", line)
            if m and (int(m.group(1)) > 50 or int(m.group(2)) > 250):
                fails.append(f"present {total}: pacing={m.groups()}")
    if windows == 0:
        fails.append(f"nenhuma janela >= present {min_present}")
    if fails:
        print("RT26 LOG GATE: FALHOU")
        for f in fails:
            print("-", f)
        return 1
    print(f"RT26 LOG GATE: OK ({windows} janelas >= {min_present})")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
