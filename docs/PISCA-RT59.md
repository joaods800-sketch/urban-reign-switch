# rt59 tudo combinada (base rt57, rt58 revertida no visual)

Veredito rt58 (João): combate tudo preto, pacing172, gate falhou.
Log rt58: held_age127 frame0/0 held30 renew0 liveexp34, blendgpu0.
Culpados numerados: 1) held240+grace4 segurando held preto;
2) blend subset (gpu_segs0, não exercitado); 3) fila16 pacing pior;
4) CD/watchdog sem relação visual. Rt59: held180 grace3 (rt57),
blend replay CPU total, fila8, black guard fbp/fbw zero invalida
held, mantém CD status/watchdog passivo/release/rb excl merge.

Veredito rt57 (João, 26/12/2026): menu pause estável nos
vídeos, quit travou novamente, missão 2 não confirmado.
Log `urban__14__0_dwjn.log`, id=rt57-tudo-combinada.
Gate rt57 FALHOU só nas janelas LOGFULL 930/960/990
(menu: blend refused 24/33/19, submits/tris=0, counters
de desenho zero). Hang: flagB_clear_no_producer_gif_frozen
gif=26121 dma=556164 ABA=0 AC9=0 AB9=127 handlerBusy=0
sigQueue=0 csr=0x4108, cd 164→176 com gif/dma congelados,
zero QuitBegin/End (host nunca saiu; quit guest não chega
ao host). Threads hang: t1 Ready inv1 pc0x2debf8, t2
Waiting pc0x333ea8, t3 Ready pc0x2de700, t4 Running poll
pc0x2fa7xx, t5 Waiting, t6 WaitingSuspended.
Pacing PRESENT med39/max417 (avg/janela); combate
wall med2398ms/30 presents, rb med269 (incluía merge),
merge med181, seed med91, submit med130, wait med66.
Ordem João: tudo numa build, causas numeradas, id no log
id=rt59-tudo-combinada. Nunca escrever valor em ABA.
HUD 100% não mexer, VRAM única, GPU necessária, fallback
CPU mantido, GPL só ideia. 1080p só depois dos 30 fps.

## Entrou — pisca resíduo HUD/cenário

1. Held expirava 180 e fonte trocava held GPU ↔ fallback
   CPU (blocked máx 3/janela combate, renew_complete 15,
   graceinv 1 no log rt57): default 180→240, ainda
   limitado, clamp 12..600, renovação só snapshot
   completo, Live parcial segue bloqueado.
2. Graça nondirect 3→4: fallback isolado não invalida
   held; 5º consecutivo invalida.
3. Gate janela sem desenho corrigido (causa do FALHOU
   rt57): proteções de desenho (bias/fill/atlas/seed/
   interp/res) só em janela elegível submits>0 ou
   tris>0; blend/order/replay exigidos em qualquer
   janela com refused>0 (menu 930–990 replay_ok=refused).
4. Proteções rt44–rt57 mantidas: blend/atest replay CPU,
   flush ordenado, Z efetivo, depth bias GEQUAL,
   fill/UV/crop, barrier Fragments, HUD defer cap128
   (hudrefresh máx 2, huddefer não é o resíduo medido).

## Entrou — quit/missão 2 guest

5. sceCdStatus retornava Read(6) para sempre com leitura
   síncrona (flag cd_status_pause_on desligada): quem
   espera sair de Read gira; cd subia 164→176 pós-freeze
   (pares 1+134 setores). Padrão Pause(0x0A, igual IOP),
   PS2X_CD_STATUS_PAUSE_ON=0 volta; contadores
   rt59cd(status_pause/status_read) no hang-diag.
6. Watchdog release perdido: fila SIGNAL/FINISH ou stall
   GIF com CSR/handler livres só esperava ack já feito e,
   sem pacote novo (hang), ninguém soltava (rt57 soltava
   no próximo SIGNAL/FINISH). Present loop, gif congelado
   ≥5 s: ps2xGsReleaseQueuedIfUnblocked + stall
   needs-release, ordem do guest, sem escrever ABA nem
   fabricar evento; rt59quit(watchdog_sig/watchdog_stall)
   + rt59sig(watchdog_release) no hang-diag.
7. Hang-diag curto (5 s) enriquecido: threads com
   wait/entry/pri/sp, stall, cdReq+rt59cd, scheduler —
   antes só no census de 30 s (log acabou antes do
   próximo census). CDREQ log a cada 16 após 128 (era
   512: leituras pós-freeze invisíveis).
8. Mantidos rt57: stall/SIGNAL/FINISH self-heal,
   GifArbiter FIFO, VIF FLUSH/FLUSHA, DMA CALL overflow
   contado, IOP lag64, CD callback queueInvocation
   (cbRegs=0 no log: no-op), sceCdSync síncrono.

## Entrou — ms vai-e-volta/replay/flush/fila

9. rb_ms incluía merge (conta dupla: rb med269 já
   continha merge med181): rb exclui merge, função pura
   testada; leitura honesta do vai-e-volta.
10. Coalesce full rt57 rodou (coal_calls máx 76) com
    saved_px=0: dirty rects já disjuntos, sem ganho —
    mantido contado, não vendido como ganho.
11. Replay/flush mantidos: replay_ok máx 272/janela,
    order cross/flush 17/17 (flush só no cruzamento).

## Não coube — com motivo

12. 1080p: ordem João, só depois dos 30 fps. Não agora.
13. Materialize pipeline (submit chunk N+1 antes do
    merge N): fence wait por chunk serializa, mas
    reordenar merge/ordem VRAM sem prova na tela arrisca
    regressão de ordem; fica p/ build própria medida.
14. Aggregate segs cap32→48: rt10 baixou 64→32 sem
    motivo registrado aqui; subir sem medição mesma
    cena/clocks é chute.
15. IOP lag64→32: rt57 já cortou 512→64 (~1,8 ms EE);
    metade pode custar join/ms sem evidência no log.
16. Cutscene IPU native: desligado rt54 com prova;
    religar sem prova nova quebra filme. Census mantido.
17. Áudio: sdCb=0, remote=0, ready=0/dropped_nostream
    no heartbeat — EE stubs não usados, IOP IRX manda;
    sceSdCallBack sem semântica provada (args/callback)
    não se inventa disparo. Block status por chamada
    mantido (taxa real desconhecida).
18. Save/memory card: fora dos mirrors recomp, sem bug
    nomeado no log rt57; mexer sem prova arrisca save.
19. Log PRESENT/LOGFULL a cada 30: reduzir perde a
    prova do gate; ganho de ms não medido.

## Gate

tools/check_rt59_log.py: labels rt59 rejeitando rt57 e
anteriores, janela elegível (item 3), proteções rt57
quando elegível, blocked/cpu_ok sem cache, max_age>=240,
coal_calls>0, pacing, hang exige rt59quit/rt59cd/
rt59sig/threads wait (sem hang não reprova). Log rt57
reprova; sintético rt59 (log rt57 re-rotulado + counters)
passa com eligible_windows=32. Gate OK não prova
correção; tela, log e gravação de João decidem.
Correção NÃO declarada. Integração estável bloqueada.

## Caminho 33 ms — maior fatia segura (sem prometer 33)

Fato rt57: combate direct_win=30/30 (quadro residente já
apresenta), pacing combate med78 ms; sink/janela seed91 +
rb269 (com merge) + merge181 + submit130 + wait66;
publish_wait 51363 ms/2607 esperas; blend replay 272/
janela. 33 ms não prometido: EE/VU/GIF + worker seguem.

20. Blend GPU subset seguro exato: dst Zero/One, op Add,
    coef src em [0,1] p/ todo C, sem dual-source/premul
    nocivo; prova host exaustiva modelo clampado ±1 LSB
    vs CPU. Blend dual 0x44 (maioria, suspeito rt47 que
    curou pisca ao sair da GPU) segue replay CPU.
    rt59blendgpu_win=gpu_segs/unsafe_drawn, unsafe=0 gate.
21. Fila GS 8→16 chunks (512 KB→1 MB backlog, ordem
    preservada, gs_queue_8 reverte): EE espera menos
    publish; present_async coalescido mantido.
22. Residente sem seed/rb/merge por frame: já é o direct
    30/30; rb/merge restantes são barreiras (blend replay
    cruzando dirty, feedback, HUD, snapshot) — item 20
    reduz recusas/flush; eliminar barreira sem prova
    reordena camada (rt48) e volta pisca. Não coube:
    blend dual GPU total, materialize pipeline, aggregate
    cap — motivos itens 13/14/20.

## Bisect missão 2 — tabela (23/12 passou × rt30 falhou)

| Marco | Commit/NRO | Missão 2 | Diferença relevante |
|---|---|---|---|
| 23/12 passou | 413b441 / a23a3f6e, log 3vng cd_max267 | carregou, fluidez boa | sem sink GPU, sem thread watchdog, present CPU |
| p95/trinques | 0d5885f..24ce4f1 | sem log missão2 | SIMD/pal64, filme resync, SAT, present ring flag off |
| GPU sink | 087eaef..01d6350 rt5 | sem log missão2 | sink/direct ON, blend dual GPU, barreiras |
| rt10–rt22 | d2d9729..282dcb0 | sem log missão2 | atlas/epochs/held/log completo janela |
| rt24–rt28 | 2e0bbbd..2079a04 | sem log missão2 | watchdog acquire/publish, detach/TLS, watchdog independente rt27b try_lock fila, stage fsync rt28, HUD fatiado |
| rt30 falhou | 753edf8, log z5ml cd_max202 | parou, ABA=0 sem produtor | watchdog TLS P1 + bitset512 sobre rt29 |
| rt33 diag | 0681626 GPU OFF | travou igual | sink/direct não são causa única |
| rt52m | 8e3f77a base rt49 | experimento não mergeado | watchdog off isolado, sem veredito tela |
| rt54 | cf05915 | não confirmado | stage sem fsync, watchdog tick1s/stage5s |
| rt57 | e0a781a log dwjn cd176 | quit travou, missão2 n/c | self-heals SIGNAL/stall/FIFO/VIF/CD |

Diferença causal nomeada (hipótese mais forte, não
provada): thread watchdog rt27b + stage SD — única
mudança comum a quit e missão2, fora do desenho, com
contention de fila ~250 ms no log rt33; a23a3f6e não
tinha watchdog nenhum e rt33 GPU-off mata sink como
causa única. Correção rt59: watchdog passivo atômico
(sem try_lock de observação, sem stage SD, progresso
por m_workerChunkSeq; declarar morto segue
gpu_stall_decision), label GS-RT59 watchdog=passive_atomic.
Cobertura de stall nomeado mantida; se igual, candidato
morto e próximo é log completo/IPU/áudio da janela.
