# rt76-telemetria — SO telemetria sobre a rt75 (id=rt76-telemetria)

## Identificacao

- Base: rt75 final `33f8e3a` (worktree
  `urban-rt75-final-wt`, branch `rt75-tudo-combinada`),
  NRO de referencia
  `urban-reign-novo/entrega-jogo/urban-gpu-rt75.nro`
  91.234.360 B sha256
  `9fc331db53cf0396fef6d5ac24d2a666d1ae09405987a269f78862558c376e33`
  — intacta, nao modificada (sha conferido antes/depois).
- Esta build: worktree `urban-rt76-telemetria-wt`, branch
  `rt76-telemetria`, id `rt76-telemetria` (NAO e rt76
  funcional/A/B). Artefato separado
  `urban-reign-novo/entrega-jogo/urban-gpu-rt76-telemetria.nro`
  91.250.744 B sha256
  `b8da497e68b612a225d44f08c85e473a9b6ae24e7738dcd46732bc8ce0db3306`.
- Divisao: Muse implementa, ChatGPT audita depois pelo
  pai. NAO entregue ao Joao, correcao NAO declarada.
  Sem Eden, sem A/B funcional, sem Crash/GT4, sem IOP,
  sem cutscene nova, sem GPU residente, sem skip de
  vertice, sem otimizacao.

## Problema (log rt75 dwyc)

FATO (relatorio
`proactivity/2026-12-28-rt75-log-dwyc/RELATORIO.md`):
sessao de 13,2 s, crash sem causa nomeada na carga do
filme de abertura, sem combate (`edges=0`), clock pedido
GPU 460,8/CPU 1785 MHz com rc `0x4b59` mas efetivo
GPU 768/CPU 1785/MEM 1600 MHz, `barrier_skip=43.858`,
materializacao ~2,9 s (merge 83,9%), atlas live 17,6% /
free representado 0 / nao representado 82,4% com
`shelf_mat_calls=0`, audio 387.072 frames todos silenciosos,
primeira janela `wall_ms=0`, `busy_ms`/`gpu_proxy_pct`
enganosos (idade de fence, nao GPU).

## Diagnostico / evidencias

- FATO: tentativa de clock != clock efetivo. O heartbeat
  lia o efetivo (`clkrstGetClockRate`); o boot so registrava
  a tentativa recusada. Fonte do efetivo (sys-clk/perfil)
  segue DESCONHECIDA — o log nao prova.
- FATO: `barrier_skip=43.858` nao sao barreiras de GPU.
  E o contador de chamadas de coerencia fina com touch
  que provaram disjuncao e nao materializaram
  (`Deko3dSink::barrier()`). Barreira de GPU de verdade e
  `dkCmdBufBarrier` emitida no command buffer — nao era
  contada. O salto 536 -> 38.048 numa janela de abertura
  e coerencia fina em massa, nao 37 mil barreiras GPU.
- FATO: materializacao 1.892 chamadas, 2,922 s, media
  1,545 ms, max 8,832 ms; merge 2,453 s, readback/
  preparo/espera 0,469 s. Abertura/transicao — NAO
  extrapolar para combate.
- FATO: `free_px` era so livre representado por slot;
  82,4% do atlas nao representado nao e "livre" nem
  "ocupado" — e invisivel para a shelf ate o gatilho de
  altura disparar (`shelf_mat_calls=0` no dwyc).
- EVIDENCIA PARCIAL: audio silencioso na abertura nao
  prova regressao (filme carregando, sem combate) nem som
  audivel. Origem real do stream: mix SPU2 do IOP via
  `submitAudio`; ADX separado e vozes ativas nao sao
  acessiveis no codigo versionado (unknown nomeado).
- HIPOTESE: nenhuma nova. Causa do crash dwyc segue
  DESCONHECIDA; esta build so instrumenta.
- DESCONHECIDO: fase menu/combate/missao/pause nao e
  distinguivel com certeza pelos sinais versionados.
  Sem declaracao, `fase_estimada=unknown` (boot <30
  presents e filme com present de filme recente sao os
  unicos estimados). Combate so entra por declaracao.

## O que foi instrumentado (so telemetria)

1. Clock: `recomp/src/main.cpp` versionado (unico lugar
   do `pcvSetClockRate`; valores/politica da rt75
   intocados) loga `RT76-CLOCK antes_tentativa` e
   `depois_tentativa` com efetivo CPU/MEM/GPU via
   `clkrstGetClockRate`, rc decodificado
   (modulo/descricao), solicitado separado, applet e
   dock/portatil (`appletGetOperationMode`). Heartbeat
   emite `RT76-CLOCK` com efetivo + dock/applet a cada
   janela. Divergencia solicitado x efetivo reprova a
   comparacao no gate salvo `--clock-declarado=cpu/mem/gpu`
   igual ao efetivo (declaracao do pai).
2. Fase: linha `GS-RT76 presented_fps/unique_fps/
   presented_total/unique_total/repeat_total` (unique e o
   principal; presented/repeat separados) + `fase`,
   `fase_fonte=arquivo|estimada`, `fase_estimada`.
   Declaracao: arquivo `sdmc:/switch/urban-reign/
   rt76_fase.txt` com uma palavra
   (boot/logo/menu/filme/combate/pause/quit/missao),
   lido 1/s pelo present. Intervalos present/unique em
   anel limitado de 1024 amostras, percentil exato sobre
   o retido (`present_int_p50/p95/p99_ms`,
   `unique_int_p50/p95/p99_ms`, `*_n_retido`).
3. Tempos folha: readback dividido em
   `rb_encode_us/rb_submit_us/rb_fence_wait_us/rb_copy_us`
   (+ `rb_chunks/rb_max_us`); merge com
   `merge_calls/merge_total_us/merge_avg_us/merge_max_us`;
   materializacao `mat_count/mat_total_us/mat_avg_us/
   mat_max_us`. Inclusivos/subconjuntos nomeados:
   `submit_us_incl` (inclui seed/texcopy),
   `seed_us_subset`, `texcopy_us_subset`,
   `rb_total_us_incl`, `fence_wait_us_subset` (subconjunto
   de materializacao/reciclagem — nao somar),
   `gpu_fence_age_est_us_cum`/`gpu_fence_age_est_ms`
   substituem `busy_ms`/`gpu_proxy_pct` (idade de fence,
   nao busy nem % GPU). Primeira janela:
   `wall_valid=0 wall_ms=0 wall_start_us/wall_end_us`
   nomeados (sem snapshot anterior, nao e parede zero).
   Folhas por thread no `RT76-CLOCK`: ee/gif/vu/main
   tick ms, gsw/vu/gif/eesync %, stalls
   gif_block_vu/ee_enq_block/ee_sync_vu/ee_sync_gif ms.
   VU0 tempo/utilizacao: so o tick/% ja existentes do
   heartbeat (sem instrumento novo inventado).
4. Barreiras separadas: coerencia fina
   `barrier_calls/touch/no_touch/not_real/skip_disjoint/
   skip_writeonly/skip_read_disjoint/mat_partial/
   mat_full/mat_partial_pages/mat_full_reason` (janela)
   x GPU `dk_barrier_full_cum/dk_barrier_fragments_cum/
   dk_submit_cum` + delta da janela no sink, e
   `dk_barrier_present_full/fragments_cum` no present —
   contando chamadas reais `dkCmdBufBarrier`/
   `dkQueueSubmitCommands` via wrapper (inclui bringup
   isolado do sink, declarado).
5. Materializacao: contadores acima; abertura nao
   extrapola para combate (gate exige janela combate).
6. Atlas: `atlas_live_px/atlas_free_rep_px/
   atlas_unrep_px/atlas_total_px/atlas_sum_ok`
   (live+free_rep+unrep==total), `atlas_largest_free_rep_px`,
   `atlas_largest_unrep_px` (bounded, <=512 slots; -1 =
   nao calculado), cursor `shelf_x/y/h`, `shelf_mat_calls/
   shelf_mat_px`, `shelf_nao_mat_motivo`
   (representado|materializou_e_sobrou|shelf_nao_lotou_altura).
7. Audio: `rt76audio(origem=iop_spu2_mix adx=unknown
   vozes_ativas=unknown pre_peak/pre_nonzero/pre_silent/
   pre_submitted post_peak/post_nonzero/post_silent
   first_nonzero_rel_ms first_nonzero_fase submitted/
   silent/nonzero coherent=1)`. Pre = amostra entregue
   pelo IOP antes do pool; post = aceita pelo pool.
   Silencio esperado por fase: boot/logo/menu/filme/
   unknown (nucleo puro testado); combate/missao mudo e
   sinal, nao prova. Audio nao foi alterado.
8. Breadcrumb: linha GS-RT76 com
   `breadcrumb=present/unique/repeat/fase`, `RT76-CLOCK`
   com `breadcrumb=dma/gif/cd/vsync/clock`, e
   `stage.txt` sobrescrito 1/s pelo present
   (`rt76-breadcrumb fase/fonte/presented/unique/repeat/
   dk_barrier_present_*`, fsync do `writeStageFile`,
   nunca por evento). Id exato do SIFDMA nao e acessivel
   no codigo versionado (dma/gif/cd sao contadores, nao o
   id) — desconhecido nomeado. Sem watchdog novo, sem
   mascarar deadlock.
9. Gate `tools/check_rt76_telemetria_log.py`: selftest OK,
   rejeita o log dwyc real (exit 1: crash/sem combate/
   clock/telemetria ausente/atlas). Combate valido so com
   fase=combat + span >=900 presents na fase + unique>0 +
   unique_fps>=3 + percentis ordenados + clock estavel e
   declarado + atlas soma + barreiras separadas + audio
   origem/fase + breadcrumb + `--gravacao-mesma-sessao`.
   Presented sozinho nunca passa.
10. Nucleo puro `src/gs/telemetria_rt76.hpp` + teste host
    `tests/test_telemetria_rt76.cpp` (percentis, fase,
    clock dwyc, atlas dwyc, janela combate).

Relabel: 5 pontos `id=rt76-telemetria`
(GS-PRESENT/GS-LOGFULL/GS-RT76 presented/barrier/
watchdog) + RT76-CLOCK; tokens historicos
(rt75_win/rt74_win/rt73audio/...) ficam — gates antigos
dependem e nao sao identidade da build.

## Arquivos modificados

- `src/gs/telemetria_rt76.hpp` (novo, puro)
- `tests/test_telemetria_rt76.cpp` (novo), `CMakeLists.txt`
- `src/platform/deko3d_sink.hpp/.cpp` (contadores, timers
  folha, wrappers dk, janela rt76)
- `src/integration/gs_novo_backend.hpp` (relabel)
- `recomp/runtime/ps2xRuntime/src/lib/ps2_switch_present.cpp`
  (fase/percentis/breadcrumb/dk present)
- `recomp/runtime/ps2xRuntime/src/lib/ps2_runtime.cpp`
  (RT76-CLOCK heartbeat, rt76audio)
- `recomp/runtime/ps2xRuntime/src/lib/gs/gs_threaded_backend.cpp`
  (relabel watchdog)
- `recomp/src/main.cpp` (novo versionado: clock
  antes/depois; resto identico a producao rt75)
- `tools/check_rt76_telemetria_log.py` (novo gate)
- `docs/TELEMETRIA-RT76.md` (este doc)
- `recomp/MANIFEST.sha256` (regenerado)

## Testes / resultados

- Gate: `check_rt76_telemetria_log.py --selftest` OK;
  no log dwyc real exit 1 (crash/sem combate/clock/
  telemetria ausente/atlas/gpu_proxy).
- Host ASan/UBSan `-j1` TMPDIR em disco
  (`build/host-asan-j1`, RelWithDebInfo, UR_SANITIZE;
  build retomado apos 2 restarts da VM): **ctest 30/30
  exit 0** (29 da rt75 + test_telemetria_rt76),
  `golden_crc` = **D1195719**.
- Manifest 62 entradas `sha256sum -c` OK; sync producao
  OK (sync + --check). ATENCAO corrida real: outro agente
  rt76 funcional sincronizou a arvore de producao durante
  o 1o build e o NRO saiu MISTURADO (strings
  rt76-tudo-combinada) — descartado. Build refeito apos o
  outro terminar, sync --check OK antes/durante/depois,
  strings conferem (abaixo). O NRO rt76 funcional do
  outro agente pode ter sofrido a mesma mistura (mesmo
  tamanho 91.250.744) — pai conferir.
- Build Switch so `build/switch`: 12 TUs (11 padrao
  rt71-75 + main.cpp) `-Wformat -Werror=format` rc=0
  (threaded -O3, deko3d_sink -O2, resto -Og), archive
  fresco 74 + IOP 27, relink libdeko3d nao-debug,
  elf2nro --nacp rc=0.
- Strings NRO: `rt76-telemetria`=9, `rt75-tudo-combinada`=0,
  `rt76-tudo-combinada`=0, `RT76-CLOCK`=3, `rt76audio`=1,
  `rt76_fase`=1, `gpu_fence_age_est`=2, `gpu_proxy_pct`=0.
- rt75 preservada: sha conferido antes/depois
  `9fc331db...` 91.234.360 B, worktree nao tocada.
- NAO provado no Switch: nada disto rodou no console.
  Compilou nao e funcionou; host nao e Switch.

## Comparacao rt75

Mesma base, mesmo comportamento grafico/audio/quit/
cutscene por construcao (diff so contadores/timers/log/
breadcrumb/relabel). Custo novo: timers por chunk de
readback, anel de intervalos por present, leitura de
arquivo de fase 1/s, stage.txt 1/s, maior retangulo nao
representado por janela (bounded). Nao medido no Switch.
Unique/ms so comparaveis mesma cena/clock/configuracao,
com clock efetivo declarado e estavel.

## Regressoes conhecidas / riscos

- `gpu_proxy_pct`/`busy_ms` removidos da janela (rename
  deliberado; parser antigo quebra — gate novo cobre).
- `main.cpp` versionado pela primeira vez: sync passa a
  sobrescrever a producao com esta copia (identica salvo
  bloco de clock). Divergencia futura da producao sem
  passar pelo repo sera sobrescrita — risco declarado.
- `clkrstInitialize` chamado no boot antes do pcv; se
  falhar, clock=0 e o gate reprova (honesto, nao inventa).
- Arquivo de fase esquecido no SD declara fase errada:
  log nomeia `fase_fonte=arquivo`; pai confere antes.
- stage.txt 1/s com fsync: custo nao medido no Switch.
- Crash dwyc sem causa: telemetria nao corrige nada.

## ZIP / patch reproduzivel

ZIP fonte limpo (sem ISO/NRO/assets/segredos) em
`your_files/urban-reign-projeto-rt76-telemetria.zip`;
patch = diff do commit final contra `33f8e3a`.

## Recomendacao

Teste controlado SO apos auditoria GPT liberar, com:
clock congelado declarado, mesma cena de combate,
arquivo de fase `combate` durante a janela, >=900
presents em combate, gravacao + log da mesma sessao,
quit/missao/cutscene testaveis depois da janela, gate
`check_rt76_telemetria_log.py --gravacao-mesma-sessao
--clock-declarado=cpu/mem/gpu`. Sem isso, bloqueio.
Nao prometer 30 fps. Correcao/sucesso so com tela/log/
gravacao da mesma sessao do Joao.
