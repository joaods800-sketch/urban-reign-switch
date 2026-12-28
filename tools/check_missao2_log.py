#!/usr/bin/env python3
"""Gate missao 2 (equipe missao2, rt30 z5ml).

PASS somente se o log prova carga da fase: rajada CD (total>240),
dma/gif avancando ate o fim, setter flag B crescendo e sem janela
final stale=30 sustentada (loading preso). Sem isso, FAIL nomeado.
Nao declara correcao: so classifica o log.
"""
import re, sys

def main(path):
    txt = open(path, errors="ignore").read()
    fails = []
    cd = [int(m) for m in re.findall(r"cd=(\d+)/0", txt)]
    dma = [int(m) for m in re.findall(r"dma=(\d+) gif=(\d+)", txt) for m in [m[0]]]
    gif = [int(m[1]) for m in re.findall(r"dma=(\d+) gif=(\d+)", txt)]
    setter = [int(m) for m in re.findall(r"setter_set_by_class=(\d+)/", txt)]
    stale30 = len(re.findall(r"stale30/", txt))
    if not cd or max(cd) <= 240:
        fails.append(f"sem rajada CD de fase: cd_max={max(cd) if cd else 0} (gate >240)")
    if len(dma) >= 2 and dma[-1] == dma[-2]:
        fails.append(f"dma congelado no fim: {dma[-1]}")
    if len(gif) >= 2 and gif[-1] == gif[-2]:
        fails.append(f"gif congelado no fim: {gif[-1]}")
    if len(setter) >= 2 and setter[-1] == setter[-2]:
        fails.append(f"setter flag B congelado: {setter[-1]}")
    if stale30 >= 5:
        fails.append(f"stale30 sustentado x{stale30} (loading preso)")
    if "AB9=127" in txt and stale30 >= 5:
        fails.append("assinatura pos-filme AB9=127 + stale30")
    print("cd_max", max(cd) if cd else 0, "dma_last", dma[-1] if dma else 0,
          "gif_last", gif[-1] if gif else 0, "stale30", stale30)
    if fails:
        print("MISSAO2 GATE FAIL"); [print("-", f) for f in fails]; return 1
    print("MISSAO2 GATE PASS"); return 0

if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
