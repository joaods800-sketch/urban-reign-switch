# rt69 frente B — quit produtor + missão 2

Base: rt68-tudo-combinada `dc64c37`. Log base:
`urban__25__0_ptlu.log` (gate rt68 FALHOU só por
`rt68pisca2 held sem renew_complete` nas janelas 1560–1710,
as do hang; unique med combate 7, pacing med 25 ms).
Estudo PC 2026-12-27: GPL só ideia, nada copiado.

## O que o log ptlu prova

- Hang a partir de ~97,6 s: GIF congelado (20879), ABA=0,
  SIGLBLID=0, último SIGNAL kind1 id1 mask1, handler_in=
  handler_out=25119, fila SIGNAL vazia, CSR 0x4108/0x6108
  (VSINT mascarado IMR 0x7c00), reassert=0, watchdog sem
  fonte (skip contado). Watchdog GS correto em não agir:
  produtor parou acima do GS.
- SIF/CD vivos durante o hang: sifDma ok 7607 (90 s) →
  14144 (120 s), CD total 146 → 160, threads 4/5 ciclando
  em SIF/CD, thread 1 esperando. Não é CD morto; pode ser
  protocolo de bloco SIF/ADX esperando algo que não vem.
- ABA sets=clears=448 (equilibrado), último set pc
  0x103db8, último clear pc 0x2fa818.
- GIF CHCR 0x80440065 (STR=0), TADR 0xc66940; VIF1 CHCR
  0x70000045 (STR=0). Stall gifCont=1, cont_loops=20068.

## Bugs provados no código versionado (corrigidos)

1. **STR apagado na leitura (causa PC n.1).** A leitura
   genérica de CHCR apagava o bit STR no registrador
   guardado e devolvia 0. Após o give-up de
   `gifStillRunningOnGs` (bloqueado >100 ms ou worker >5 s)
   o EE lia STR=0 com worker ocupado — outro produtor
   podia intercalar cadeia e sobrescrever TADR, apesar do
   comentário dizer "o EE vê o STR real". rt69: VIF0/VIF1/
   GIF leem via `chcr_read` (produtor_rt69.hpp), nunca
   apagam STR guardado; give-up continua, contado em
   `str_gaveup`. Canais legados (SIF/IPU/SPR) mantêm o
   comportamento, contado em `str_legacy_clear`.
2. **Download VIF1 DIR=0 em chain envenenava o VIF1
   (causa PC n.3).** Só MOD=0 era tratado como download;
   DIR=0 com MOD≠0 caía no walk genérico de chain e
   alimentava o VIF1 com o buffer destino como VIFcodes.
   rt69: não alimenta, não inventa dado, conta
   `dl_chain_guard` e completa o canal.
3. **Clobber RMW SIGLBLID (causa PC n.2) corrigido.**
   Escrita do EE sob o mesmo mutex da aplicação SIGNAL/
   LABEL, preservando bits aplicados depois da última
   leitura do EE (`siglblid_ee_merge`, contado em
   clobber/merge; `PS2X_RT69_SIG_MERGE=0` volta rt68).
   LABEL também virou aplicação travada no ps2_memory.
4. **Conclusão DMA cedo na origem (causa PC n.1).** Com
   async, D_STAT+STR=0 saíam no enqueue, antes do GS
   consumir. Agora conclusão adiada até worker ocioso,
   emitida em IO read/write e no present, contada
   defer_set/flush/pending (`PS2X_RT69_DEFER_DMAC=0` volta).
5. **Download VIF1 chain de verdade (causa PC n.3).**
   Walk de tags de destino copiando bytes GS→FIFO para
   cada destino (dl_chain_done), sem alimentar VIF1.
6. **SIGNAL sem caminho.** `ps2xGsSignal` não recebia o
   path; impossível separar id2 PATH2 de id1 PATH3 no log.
   rt69: path amostrado no writeRegister do frontend,
   guardado na fila e latcheado na aplicação.

## Instrumentação nova (só leitura/contagem)

`rt69prod(...)` no hang-diag: sig_apply, sig_id/mask/path,
SIGLBLID antes/depois da aplicação, fila por id (q_id1/
q_id2/q_other/q_max), leitura/escrita SIGLBLID do EE com
antes/depois e handlerBusy, **clobber** (escrita do EE que
sobrescreve bit aplicado depois da última leitura dele —
causa PC n.2, detectada exata), label, leituras STR
(busy/idle/gaveup/legacy_clear), TADR (valor/canal/idade),
download VIF1 (normal/chain_guard/short), FDR
(set/clear/bytes descartados no clear).
`rt69sif(...)`: notify SIF, RPC IOP total/NOWAIT e idades
— separa SIF vivo ciclando de bloco perdido (causa PC n.5).
Sem escrever ABA, sem fabricar SIGNAL/FINISH/vsync.

## Não provado / fora do versionado

- `ps2xGsSetHandlerBusy` não tem chamador neste repo, mas
  o log mostra handler_in=25119: o chamador vive na árvore
  recomp externa (EeScheduler), fora daqui. A proteção RMW
  depende dele; o clobber agora mede se ela falha.
- SIF.cpp/IOP seção crítica (I_CTRL) e CD callback
  reentrante vivem fora do versionado; aqui só contagem
  notify/RPC. Bloco SIF id continua no sifDma diag externo.
- Conclusão DMA adiada usa pipelineBusy/vu1Busy como
  sinal de consumo (sem callback asyncvif externo);
  validar no Switch que não atrasa kick de cadeia.
- Callback CD já era queueInvocation (nunca reentrante);
  rt69 conta por razão (rt69cdcb). SIF/I_CTRL IOP segue
  externo, só contagem notify/RPC aqui.
- Correção NÃO declarada: sem NRO, sem tela. Gate:
  `tools/check_rt69_quit_log.py` rejeita ptlu e exige que
  hang futuro nomeie a causa; host test
  `test_produtor_rt69` cobre a lógica pura.
