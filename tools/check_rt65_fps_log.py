#!/usr/bin/env python3
"""Gate rt65 FPS real (id=rt65-tudo-combinada).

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
    rows = [(int(a), int(b), int(c)) for a, b, c in re.findall(
        r"GS-RT65 id=rt65-tudo-combinada presented_fps=(\d+) "
        r"presented_total=(\d+) window_ms=(\d+)", t)]
    fails = []
    if len(rows) < 3:
        fails.append(f"linhas GS-RT65={len(rows)} <3 contador nao rodou")
    totals = [r[1] for r in rows]
    if totals != sorted(totals) or len(set(totals)) != len(totals):
        fails.append("presented_total nao monotonico estrito")
    for fps, total, win in rows:
        if win != 500:
            fails.append(f"window_ms={win} !=500")
        if fps > 240:
            fails.append(f"presented_fps={fps} implausivel")
    if rows and not any(r[0] > 0 for r in rows):
        fails.append("presented_fps=0 em todas as linhas")
    print(f"rt65_fps_lines={len(rows)} "
          f"fps_last={rows[-1][0] if rows else 0} "
          f"fps_max={max((r[0] for r in rows), default=0)} "
          f"presented_total_last={rows[-1][1] if rows else 0}")
    for x in fails:
        print("-", x)
    print("RT65 FPS LOG GATE:", "FALHOU" if fails else "OK")
    return 1 if fails else 0

if __name__ == "__main__":
    sys.exit(main())
