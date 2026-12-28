# rt75 frente B — quit produtor + crash abertura + preservar áudio (branch rt75-b-quit, base rt74 9c36869)

Log base João `urban__31__0_4csu.log` (id=rt74-tudo-combinada):
abertura pós-Capcom, Start aos 10,3 s, stream do filme
(IPU FDEC ativo, SIFDMA ADX ids 564..605, CDREQ 62..64) e o
log **termina abrupto aos 13,41 s sem hang-diag** — crash,
não hang; **quit não exercitado**. Áudio na abertura só
peak_win=16/nonzero_win=1112 (ruído, não regime). O áudio
que pegou (João confirmou rt73/rt74, peak 32765 coherent=1)
fica **intocado**: nenhum arquivo de áudio, submit/reset/
pool preservados. Histórico: produtor congela flagB/ABA=0
sem produtor rt68–73, defer atômico rt74 sem prova no
Switch; quit repetido segue NÃO provado.

**NÃO entregue ao João. Correção NÃO declarada** — só
tela/log/gravação mesma sessão, quit1+quit2, abertura sem
crash e som audível declaram. Sem escrever ABA, sem
fabricar SIGNAL/FINISH/vsync, sem watchdog escrever flag,
sem GPL/Eden/NRO nesta frente.

## Causas atacadas em conjunto (buraco provado no código)

1. **Map `m_ioRegisters` sem lock (crash filme).** O emit
   rt74 só serializava emit×emit; `completeDmacChannel`
   (IPU/VIF/SIF/scratchpad), escrita D_STAT do EE, raise
   D_STAT e flush no present mexiam no mesmo
   `unordered_map` de threads distintas — `operator[]`
   concorrente é UB e a foto do 4csu é o filme (IPU DMA +
   present + EE) terminando sem log. rt75: mutex recursivo
   único de conclusão DMAC cobrindo complete/D_STAT/raise/
   emit+TADR; clearLatch do scheduler fora do lock.
2. **Flush defer apagando DMA novo.** Flush zerava TADR e
   limpava STR incondicional. Com gate segurando
   (handler/SIGNAL/worker) e STR guard em give-up
   (100 ms bloqueado/5 s — o player do filme é o caso
   documentado), o guest começa DMA novo no canal e o
   flush velho apagava TADR/STR dele: produtor acima do GS
   perde a cadeia (classe flagB ABA=0 sem produtor).
   rt75: geração CHCR por canal latched no set; canal
   reutilizado preserva STR/TADR, D_STAT+causa do DMA
   velho seguem emitidos. `rt75quit(defer_preserved=)`.
3. **Drain IOP reentrante/sem limite + exceção.**
   Callback inner (SIF/RPC) chamando flush/join reentrava
   no drain (recursão), posting contínuo prendia o EE no
   loop, e exceção atravessando `join() noexcept` (ou no
   worker) é terminate sem log — mesma foto do 4csu no
   stream ADX. rt75: guard de reentrância (volta externa
   recolhe), cap 64 voltas (resto fica na fila, nada se
   perde), exceção por item e no batch contida/contada.
   `rt75iop(drain_reentrant/drain_capped/drain_except/
   batch_except)`. submitAudio/resetAudio fora da fila:
   áudio intocado.
4. **Unmask DMAC duplicando causa.** rt74 re-enfileirava
   no unmask causa já pendente na fila de concluídas:
   handler 2× para a mesma conclusão real, a 2ª lendo
   STR/TADR do DMA seguinte. rt75: dup-skip contado
   (`dstat_unmask_dup_skip`).
5. **Recheck do worker no gate.** rt74 recheckava
   SIGNAL/handler colado no claim, mas não o worker: lote
   novo começando entre amostra e claim soltava cedo.
   rt75: `worker_recheck_held`.
6. **Gate aprovando crash.** Gate rt74 aprovava o 4csu
   (peak_win=16>0 + sem hang = OK). Gate rt75 exige
   progresso além da abertura (unique_total≥400 ou
   tick≥1500) e áudio em regime (peak_win≥1000,
   nonzero_win≥10000, coherent=1): **rejeita o 4csu
   exit 1**.

Hipótese (não provado): qual buraco disparou o crash aos
13,41 s — sem hang-diag nem dump, o log não nomeia. Os
buracos são reais no código; a atribuição ao 4csu é
conjunto, não causa provada do episódio.

## Teto honesto

- SIF.cpp/EeScheduler/headers vivem na árvore de produção
  (não versionados): SIFDMA do 4csu e scheduler/semáforo/
  event-flag do guest não atacados aqui.
- Lock rt75 cobre conclusão/D_STAT/emit; os outros ~100
  acessos a `m_ioRegisters` (EE IO em geral) seguem sem
  lock global — race residual se present/worker tocar
  registro fora da conclusão.
- Dup-skip cobre causa ainda na fila; causa já consumida
  e latched no scheduler pode duplicar no unmask.
- Cap do drain adia completude sob posting contínuo
  (próximo join), nunca descarta; exceção contida pode
  deixar estado IOP parcial — contador nomeia, não cura.
- EE totalmente bloqueado sem advance segue sem alimentar
  o IOP (teto rt73/74 mantido).
- Áudio: preservação por não-tocar + gate de regime;
  audível só a tela dele declara.

## Provas host

- `test_produtor_rt75` novo (preserve/dup/drain/recheck),
  ASan/UBSan `-j1` TMPDIR em disco: targeted
  rt69/rt70/rt73/rt74/rt75/audio/gif + golden CRC
  **D1195719** (resultado no commit).
- Gate `tools/check_rt75_b_log.py`: selftest OK; rejeita
  o log rt74 real `4csu` (exit 1).
- Sem build Switch/NRO/Eden (integração). TUs afetadas
  conferidas na integração com `-Wformat -Werror=format`
  (headers de produção fora da árvore).

## Merge (integração)

Branch `rt75-b-quit` sobre `9c36869`. Arquivos:
`src/gs/produtor_rt75.hpp` (novo), `ps2_memory.cpp`,
`ps2_runtime.cpp` (só token diag), `iop_subsystem.cpp`,
teste, CMake, gate, este doc, `recomp/MANIFEST.sha256`.
Conflito esperado só manifest/id relabel com frentes A/C.
Leitura do teste: abertura completa sem crash, quit1+
quit2 mesma sessão voltando ao título, hang (se houver)
com rt75quit/rt75iop/rt74quit/rt74iop/ring frozen e
defer_flush<=defer_set, áudio audível + peak_win em
regime. Qualquer item falho = correção NÃO declarada,
hipótese morta declarada.
