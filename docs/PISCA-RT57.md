# rt57 tudo combinada (base rt56d)

Veredito rt56d (João, 26/12/2026 16:27): "melhorou a ponto de
quase sumir o piscar, mas ainda existe, o jogo ainda trava
quando passa pra missão 2". Log `urban__13__0_enx1.log`, gate
rt56d OK, pacing mediano 88 ms, máximo 128 ms,
part_held_max=30, part_blocked_max=7, cpu_ok_max=7,
cpu_cache_max=0, cpu_fail_max=0, renew_complete_max=23.
Ordem de João: atacar todas as causas numa build só, causas
numeradas, identificador no log. id=rt57-tudo-combinada.

## Pisca resíduo — causas numeradas

1. Held expirava aos 90 presents e a fonte trocava held GPU
   ↔ fallback CPU (blocked até 7/janela no log rt56d):
   default 90→180, ainda limitado, clamp 12..600, renovação
   só snapshot completo, Live parcial segue bloqueado.
2. Graça nondirect de 1 present: 2 fallbacks seguidos
   invalidavam o held e o present seguinte caía em Live
   bloqueado/fallback: graça 1→3, 4º consecutivo invalida.
3. HUD pendente/refresh residual: huddefer mediano 0 no log
   rt56d, cap128 mantido (sem cap piorou rt45b, cena no
   refresh piorou rt46b — não voltar).
4. Snapshot/recaptura e proteções rt44–rt56d mantidas:
   blend/atest replay CPU, flush ordenado, Z efetivo, depth
   bias, fill/UV/crop, barrier Fragments.

## Missão 2 / quit — causas numeradas

Assinatura: ABA=0 limpa sem produtor, AC9=0, gs6a=0,
handlerBusy=0, sigQueue=0, quit sem chegar ao host,
stall queue=1 bytes=16 gifCont=1 por trechos longos.
Nunca escrever valor artificial em ABA.

1. Interrupção GS / stall SIGNAL: pacote novo enfileirava
   atrás de stall ativo sem rechecar ack; release perdido
   prendia resto de 16 B. Self-heal: stall ativo mas não
   bloqueado solta o resto antes de enfileirar o novo,
   contadores rt57stall(selfheal/queued) no hang-diag.
2. SIGNAL/FINISH: fila só liberava em ack CSR/handler busy;
   ack perdido prendia a fila. Self-heal em ps2xGsSignal/
   ps2xGsFinish: CSR livre solta a fila antes de enfileirar.
3. GifArbiter: drain ordenava por prioridade de path,
   reordenando submissão entre paths (SIGNAL/FINISH fora da
   ordem do guest). FIFO de submissão; única regra mantida:
   DIRECTHL espera PATH3 IMAGE já submetida.
4. GIFtag/continuação: continuação global mantida; com FIFO
   e stall self-heal, tag parcial não fica atrás de stall
   morto. Nenhuma mudança de formato de tag.
5. VIF FLUSH/FLUSHA eram no-op: FLUSH drena arbiter e solta
   stall ackado; FLUSHA também descarrega Path3 mascarado;
   FLUSHE segue no-op.
6. DMA chain CALL com pilha ASR cheia (asp=2) descartava o
   retorno em silêncio e pulava sem volta: encerra a chain
   contado, rt57dma(call_overflow) no hang-diag.
7. IOP async: lag máximo 512→64 batches (~14 ms → ~1,8 ms
   EE); interação segue joinando.
8. CD: callback registrado despacha por padrão
   (queueInvocation, nunca reentrante; PS2X_CD_CALLBACK_ON=0
   desliga). Log rt56d cbRegs=0: sem registro = no-op.
   sceCdSync síncrono mantido.
9. Watchdog/log/fsync/IPU: já atacados rt52m/rt54, mortos
   ou sem efeito na missão 2 — não voltar.

## Ms — fatores numerados (rt56d med88/max128)

1. Readback mediano 327,5 ms/janela de combate e merge
   208 ms/janela dominam o vai-e-volta CPU↔GPU.
2. Materialize full não coalescia dirty rects (parcial já
   coalescia exato): coalesce exato também no full,
   rt57all_win=coal_saved_px/coal_calls no LOGFULL.
3. Seed mediano 108 ms, submit 150 ms, wait 98 ms/janela:
   mantidos nesta build; 33 ms não prometido. Comparar só
   mesma cena/clocks com rt56d med88/max128.

## Gate

tools/check_rt57_log.py: labels rt57 rejeitando rt56d e
anteriores, proteções rt56d (blocked/cpu_ok sem cache,
blend/order/bias/rt53), max_age>=180, coal_calls>0,
pacing reportado. Gate OK não prova correção; tela, log e
gravação de João decidem. Integração estável bloqueada.
