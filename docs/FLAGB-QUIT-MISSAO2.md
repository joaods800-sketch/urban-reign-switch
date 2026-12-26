# Flag B quit/missão2 — rt32 hang-diag

Fato: log qtf8 hang-diag `AB9=127 ABA=0`, setter set=1427/clear=1428
congelado, sigSerial=20166/finSerial=1428 vistos e entregues,
handlerBusy=0 sigQueue=0, sdCb=0 (áudio morto como hipótese).
AB9 (0x35A279) é byte vizinho; flag B real é ABA (0x35A27A)=0,
limpa esperando produtor (handler GS 0x10bc38). Wait candidate
antigo `flagB_nonzero` nomeava errado.

Experimento isolado: hang-diag passa a ler flagB=ABA explícito e
nomear `flagB_clear_no_producer_gif_frozen`; gate
`tools/check_flagb_log.py`. Sem tocar held/HUD, sem correção
declarada. Próxima pergunta: por que nenhum GIF/SIGNAL novo chega
ao handler após quit/loading — produtor guest ou entrega SIGNAL.
