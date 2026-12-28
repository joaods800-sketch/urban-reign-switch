# rt73 frente B — quit produtor + áudio (branch rt73-frente-b, base rt72 3c4c930)

Log base João `urban__29__0_6qiw.log` (id=rt72): 14,9 s,
travou na transição, quit NÃO exercitado, flagB equilibrado
511/511, log corta meio scanout sem shutdown. Áudio:
ready=1, coherent=1, silêncio total até ~11 s
(silent 363008 em 10,9 s), nonzero só no fim (6220 em
12,9 s, 23114 em 14,9 s), peak 882→1085. Maioria silêncio
é consistente com abertura/logos antes do menu — NÃO é
prova de bug; peak baixo (-30 dBFS) e audível NÃO provado
(João: áudio mudo antes). Histórico quit intermitente
rt59–rt70 (funcionou 1×, travou na 2ª mesma sessão rt70):
ABA=0 AC9=0 AB9=127 sigQueue=0 reassert=0 correto (nada
pendente desmascarado), produtor acima do GS parado, SIF
vivo RPC stale.

**NÃO entregue ao João. Correção de quit/áudio NÃO
declarada** — só tela/log/gravação mesma sessão, quit
repetido (quit1+quit2) e som audível no Switch declaram.
Sem escrever ABA, sem fabricar SIGNAL/FINISH/vsync, sem
watchdog escrever flag, sem GPL.

## Causas atacadas em conjunto (ordem João: todos)

Provado no código rt72 (buraco real, corrigido):

1. **SIGNAL sobrescrito — metade alta.** Escrita EE 32-bit
   em SIGLBLID off=4 (LBLID) fazia `*reg=(hi<<32)|lo`
   sem lock, com lo lido antes: SIGNAL aplicado no meio
   sumia. Idem caminho IO. rt73: `siglblid_half_write`
   (produtor_rt73.hpp) sob o mutex da aplicação,
   preservando outra metade atual + bits mudados após a
   leitura do EE. Contadores `sig_hi`,
   `sig_half_preserved`.
2. **STR/TADR cedo — gate do defer.** Conclusão DMA
   adiada (rt69) soltava só com worker ocioso; com SIGNAL
   na fila/handler rodando, D_STAT+STR=0 liberavam o canal
   e outro produtor intercalava cadeia sobrescrevendo
   TADR. VIF0 nem adiava. rt73: gate worker ocioso + fila
   vazia + handler livre (`defer_hold`, CSR pendente NÃO
   segura p/ não criar deadlock), VIF0 adia igual (bit2).
   Contadores `defer_held_sig/defer_held_handler/
   defer_vif0/defer_pending`. Kill-switch
   `PS2X_RT73_DEFER_GATE=0`.
3. **SIF/ADX perdido — drain reentrante + sem worker.**
   `DeferringHost::drain` iterava `m_queue` direto;
   callback do inner enfileirando de novo invalidava a
   iteração. `join()` sem worker nunca drenava. rt73:
   swap-out em loop + drain no join sem worker.
   Contadores `drained/drain_reentrant/drain_noworker`.
4. **IOP seção crítica / resíduo encalhado.** Ciclos EE
   abaixo do limiar de batch (8192) ficavam pendentes até
   a próxima interação RPC/SIF; EE girando esperando
   completude ADX sem interagir = IOP nunca roda o
   resíduo. rt73: resíduo ≥2 ms com worker ocioso posta
   igual. Contadores `residue_post/residue_cycles`.
   Teto: EE totalmente bloqueado sem chamar advance segue
   sem alimentar o IOP (relógio IOP independente não
   existe aqui; pump de outra thread seria corrida com
   RPC do EE — não feito).
5. **Produtor parou / ring transição.** Agregação por
   chave rt72 mantida (sem inundação SIF, snapshot
   freeze). rt73 congela já no 1º sinal do watchdog
   (≥1 s, sem sobrescrever episódio) em vez de ≥2 s —
   transição do quit não sai do snapshot. Contador
   `freeze_early`. Wait nomeado mantido (`rt70wait=...`,
   ex. `flagB_clear_producer_stopped_sif_alive_rpc_stale`).
6. **Áudio — parcial preso + janela.** Parcial de até
   4095 frames (~85 ms) ficava no pool quando o stream
   parava (quit/transição); flush rt72 só no resetAudio e
   com data_size não-múltiplo de 0x1000 (audout pode
   recusar). rt73: flush padded (silêncio contado em
   `padded`, fora de submitted/silent do guest) no
   reset e stale ≥150 ms checado no present loop a cada
   250 ms (`stale_flush`). Janela por heartbeat
   `rt73audio(peak_win/nonzero_win/silent_win/partial/
   submit_age_ms/first_nonzero_ms/underrun_diag)` separa
   abertura silenciosa de stream mudo em regime;
   peak/nonzero/coherent rt72 mantidos. Sem ganho
   inventado: peak 1085 pode ser blip de menu; se em
   regime peak_win seguir ~1k com nonzero alto, aí é
   ganho/SPU2 e o próximo log nomeia.

Hipótese (não provado): produtor guest acima do GS é a
causa do hang de quit; os buracos 1–4 são reais no código
mas nenhum log prova que um deles disparou no quit do
João. Quit repetido e som audível seguem NÃO provados.

## Provas host

- `test_produtor_rt73` novo + `test_audio_out_pool`
  estendido (janela/padded), ASan/UBSan `-j1` TMPDIR em
  disco: targeted 4/4 (rt69/rt70/rt73/audio) + golden
  CRC **D1195719**. (Full ctest não rodado: targeted é o escopo da frente; integração roda o resto.)
- Gate `tools/check_rt73_b_log.py`: selftest OK; rejeita
  o log rt72 real `6qiw` (exit 1, sem rt73audio).
- Sem build Switch/NRO (integração). TUs afetadas
  conferidas na integração com `-Wformat`.

## Merge (integração)

Branch `rt73-frente-b` sobre `3c4c930`. Arquivos:
`src/gs/produtor_rt73.hpp` (novo),
`src/platform/audio_out_pool.hpp`,
`recomp/.../ps2_memory.cpp`, `ps2_runtime.cpp`,
`recomp/.../iop_subsystem.cpp`, testes, CMake, gate,
este doc, `recomp/MANIFEST.sha256` (hashes atualizados +
produtor_rt73). Conflito esperado só manifest/id relabel
com frentes A/C. Leitura do teste: quit1+quit2 mesma
sessão voltando ao título, hang (se houver) com
rt73quit/rt73iop/rt70wait/ring frozen, áudio audível +
janela peak_win>0 em regime. Qualquer item falho =
correção NÃO declarada, hipótese morta declarada.
