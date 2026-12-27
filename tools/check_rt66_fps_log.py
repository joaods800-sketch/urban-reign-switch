#!/usr/bin/env python3
"""Gate rt66 FPS real (id=rt66-tudo-combinada).

Prova no log: contador alimentado por presents bem-sucedidos
(direct+software), janela 500 ms, total monotonico, FPS
inteiro plausivel. Nao prova o texto na tela: gravação de
João confirma "<fps> FPS" verde no lugar do V, L3+R3.
Base fecha apos veredito rt64; este gate e so do contador,
a build combinada mantem o gate da base.
"""
import re, sys

def main():
    if len(sys.argv) < 2:
        print(__doc__); return 2
    t = open(sys.argv[1], errors="replace").read()
    rows = [tuple(int(x) for x in m) for m in re.findall(
        r"GS-RT66 id=rt66-tudo-combinada presented_fps=(\d+) "
        r"unique_fps=(\d+) presented_total=(\d+) "
        r"unique_total=(\d+) repeat_total=(\d+) window_ms=(\d+)", t)]
    fails = []
    if len(rows) < 3:
        fails.append(f"linhas GS-RT66={len(rows)} <3 contador nao rodou")
    totals = [r[2] for r in rows]
    if totals != sorted(totals):
        fails.append("presented_total nao monotonico")
    if [r[3] for r in rows] != sorted(r[3] for r in rows):
        fails.append("unique_total nao monotonico")
    for fps, unique, total, utotal, repeat, win in rows:
        if win != 500:
            fails.append(f"window_ms={win} !=500")
        if fps > 240 or unique > 240:
            fails.append(f"fps implausivel {fps}/{unique}")
        if utotal > total or repeat != total - utotal:
            fails.append("unique/repeat inconsistente")
    if rows and not any(r[1] > 0 for r in rows):
        fails.append("unique_fps=0 em todas as linhas")
    print(f"rt66_fps_lines={len(rows)} "
          f"unique_last={rows[-1][1] if rows else 0} "
          f"unique_max={max((r[1] for r in rows), default=0)} "
          f"presented_total_last={rows[-1][2] if rows else 0} "
          f"unique_total_last={rows[-1][3] if rows else 0}")
    for x in fails:
        print("-", x)
    print("RT66 FPS LOG GATE:", "FALHOU" if fails else "OK")
    return 1 if fails else 0

if __name__ == "__main__":
    sys.exit(main())
