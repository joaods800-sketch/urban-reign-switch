#!/usr/bin/env python3
"""Gate rt52m missao2/quit: watchdog thread off (bisect 23/12).

PASS missao2: label GS-RT52M watchdog_thread=off, nenhuma linha
GS-WATCHDOG de heartbeat/contention da thread, rajada CD >240,
dma/gif avancando no fim, sem stale30 sustentado.
PASS quit: label presente e [quit-rt37] QuitEnd no log.
Sem isso FAIL nomeado. Nao declara correcao: classifica o log.
"""
import re, sys

def main(path):
    txt = open(path, errors="ignore").read()
    fails = []
    if "GS-RT52M watchdog_thread=off" not in txt:
        fails.append("sem label GS-RT52M watchdog_thread=off (experimento nao rodou)")
    wd = len(re.findall(r"GS-WATCHDOG rt\d+ (heartbeat_armed|queue_lock_contention)", txt))
    if wd:
        fails.append(f"thread watchdog ativa no log x{wd}")
    cd = [int(m) for m in re.findall(r"cd=(\d+)/0", txt)]
    pairs = re.findall(r"dma=(\d+) gif=(\d+)", txt)
    dma = [int(p[0]) for p in pairs]; gif = [int(p[1]) for p in pairs]
    stale30 = len(re.findall(r"stale30/", txt))
    quit_end = "[quit-rt37] QuitEnd" in txt
    missao2 = bool(cd) and max(cd) > 240 and stale30 < 5 and \
        len(dma) >= 2 and dma[-1] != dma[-2] and gif[-1] != gif[-2]
    print(f"cd_max={max(cd) if cd else 0} dma_last={dma[-1] if dma else 0} "
          f"gif_last={gif[-1] if gif else 0} stale30={stale30} "
          f"watchdog_lines={wd} quit_end={int(quit_end)}")
    if not missao2 and not quit_end:
        if not cd or max(cd) <= 240:
            fails.append(f"sem rajada CD de fase: cd_max={max(cd) if cd else 0} (gate >240)")
        if stale30 >= 5:
            fails.append(f"stale30 sustentado x{stale30} (loading preso)")
        if len(dma) >= 2 and dma[-1] == dma[-2]:
            fails.append(f"dma congelado no fim: {dma[-1]}")
        if len(gif) >= 2 and gif[-1] == gif[-2]:
            fails.append(f"gif congelado no fim: {gif[-1]}")
        fails.append("quit sem QuitEnd")
    if fails:
        print("RT52M MISSAO2 GATE: FALHOU"); [print("-", f) for f in fails]; return 1
    print("RT52M MISSAO2 GATE: OK"); return 0

if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
