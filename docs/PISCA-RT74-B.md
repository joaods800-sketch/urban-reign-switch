# rt74 frente B — quit produtor + preservar áudio (branch rt74-b, base rt73 82bf67b)

Log base João `urban__30__1_1qd2.log` (id=rt73-tudo-combinada):
produtor congelou ~67,7 s (unique_fps=0 desde 67,17 s;
gif=15215 dma=245731 congelados daí em diante), **sem
marcador quit**. Hang: `flagB_clear_no_producer_gif_frozen`,
ABA=0 AB9=127 AC8=0 AC9=0 ACA=0, handlerBusy=0 sigQueue=0
reassert=0, CSR=0x6108 IMR=0x7c00, SIGNAL id1 aplicado
SIGLBLID 2→3, EE leu 3 e escreveu 0, sig_hi=0
sig_half_preserved=0, defer_pending=0,
defer_held_handler=111036 defer_held_sig=0 defer_vif0=1,
**defer_flush=24328 > defer_set=24321**, SIF vivo
(notify_age=13 ms, drained=25248, residue_post=310) RPC
stale (rpc_age=20 s, last sid 0x80000903 fn1 nowait),
sem3 cnt0/255 wait1, thread4 rodando pri1, id1 ready inv1,
dstat=0x317 mask=0, pending_ee=365864.
**Áudio pegou** (João confirmou; peak=32765 coherent=1,
peak_win>0 em regime, nonzero_win~80k/heartbeat mesmo no
hang): **nenhum arquivo de áudio tocado** — audio_out_pool,
Rt71AudioOut, submitAudio/resetAudio intocados.

**NÃO entregue ao João. Correção de quit NÃO declarada** —
só tela/log/gravação mesma sessão, quit repetido
(quit1+quit2) e som audível no Switch declaram. Sem
escrever ABA, sem fabricar SIGNAL/FINISH/vsync, sem
watchdog escrever flag, sem GPL. Sem Eden nesta frente:
integração prova imagem antes de entregar.

## Causas atacadas em conjunto (ordem João: todos)

Provado no log/código rt73 (buraco real, corrigido):

1. **Defer duplicado/perdido/encalhado.** Flush da
   conclusão DMA adiada roda na thread EE (IO read/write)
   E no present, count plain sem lock: dois flush liam o
   mesmo n e emitiam a conclusão 2× — **flush>set por 7
   no log prova que aconteceu**; set entre leitura e zero
   perdia a conclusão nova; pending limpo após o set
   encalhava count com pending=0 e o early-return nem
   entrava. Handler duplicado/perdido = produtor acima do
   GS esperando o que já foi (ou nunca foi) entregue, com
   filas vazias e handler livre — a foto do hang. rt74:
   count atômico, claim por exchange (concorrente leva 0),
   flush olha count além de pending (encalhado recupera,
   `defer_stranded`), emissão serializada EE×present.
   Invariante no log novo: `defer_flush<=defer_set`.
   Contadores `rt74quit(defer_claim/defer_stranded/...)`.
2. **Gate check-then-act.** sigQueued/handlerBusy
   amostrados 1× antes dos 3 canais; handler começando ou
   SIGNAL enfileirando entre amostra e conclusão soltava
   STR/D_STAT cedo — o que o gate rt73 (held_handler=
   111036 no log, gate trabalhando) queria impedir. rt74:
   recheck por canal colado no claim, `gate_recheck_held`.
3. **DMAC nível no unmask.** D_STAT status pendente com
   máscara desligada; guest liga a máscara (toggle) e nada
   re-disparava o handler — hardware afirma a causa
   (nível status&mask) na hora. rt74: bits recém-ligados
   com status setado enfileiram a causa real já concluída,
   `dstat_unmask_dispatch`. No hang dstat mask=0: não
   dispararia lá; é conjunto, não causa provada do 1qd2.
4. **SIGLBLID leitura/latch e diag.** Leitura+latch fora
   do mutex da aplicação cruzava com SIGNAL aplicado no
   worker (merge preservando/apagando bit errado); escrita
   metade rt73 não atualizava ee_w_before/after/busy
   (diag podia mostrar escrita velha). rt74: leitura+latch
   sob o mutex, contadores atualizados no caminho metade.
5. **Fila deferida IOP sem mutex.** Worker push_back × EE
   swap no drain: callback do inner durante o drain pode
   postar batch novo e o push concorre com o swap (vector
   race, completude SIF/RPC perdida/corrompida). rt74:
   push/swap/hasPending sob mutex, inner fora do lock,
   profundidade no diag `rt74iop(queue_depth/queue_max)`
   (no hang pending_ee=365864, profundidade era cega).
   submitAudio/resetAudio fora da fila: áudio intocado.

Hipótese (não provado): qual buraco disparou no congelamento
~67,7 s. O defer duplicado está provado como fato do log,
não como causa do hang. Quit repetido segue NÃO provado.

## Teto honesto

- Scheduler/semáforo/event-flag/vsync do guest vivem fora
  dos arquivos versionados desta frente (EeScheduler/
  Syscalls na árvore de produção): sem3 wait1 e thread4
  girando podem ser espera legítima ou wake perdido lá —
  não atacado aqui, não declarado resolvido.
- EE totalmente bloqueado sem chamar advance segue sem
  alimentar o IOP (teto rt73 mantido); watchdog não roda
  IOP no present (handler guest na thread errada).
- Gate recheck estreita a janela, não a fecha: handler
  pode começar após o recheck e antes da emissão (emissão
  serializada, claim já levado). Fechar de vez exigiria
  segurar o mutex do SIGNAL durante a emissão — risco de
  deadlock com complete→fila de causas; não feito.
- Áudio: preservação é por não-tocar + gate exigir janela
  em regime; audível no Switch só a tela dele declara.

## Provas host

- `test_produtor_rt74` novo (claim/stranded/recheck/
  unmask), ASan/UBSan `-j1` TMPDIR em disco: targeted
  rt69/rt70/rt73/rt74/audio + golden CRC **D1195719**.
- Gate `tools/check_rt74_b_log.py`: selftest OK; rejeita
  o log rt73 real `1qd2` (exit 1, sem rt74quit e
  flush>set).
- Sem build Switch/NRO/Eden (integração). TUs afetadas
  conferidas na integração com `-Wformat -Werror=format`.

## Merge (integração)

Branch `rt74-b` sobre `82bf67b`. Arquivos:
`src/gs/produtor_rt74.hpp` (novo),
`recomp/.../ps2_memory.cpp`, `ps2_runtime.cpp` (só token
diag), `recomp/.../iop_subsystem.cpp`, teste, CMake, gate,
este doc, `recomp/MANIFEST.sha256`. Conflito esperado só
manifest/id relabel com frentes A/C. Leitura do teste:
quit1+quit2 mesma sessão voltando ao título, hang (se
houver) com rt74quit/rt74iop/rt70wait/ring frozen e
defer_flush<=defer_set, áudio audível + peak_win>0 em
regime. Qualquer item falho = correção NÃO declarada,
hipótese morta declarada.
