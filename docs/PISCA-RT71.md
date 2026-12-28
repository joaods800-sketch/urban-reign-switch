# rt71 tudo combinada (id=rt71-tudo-combinada)

Merge em worktree nova `urban-rt71-final-wt`, branch
`rt71-tudo-combinada`, base rt70 `25a4e76`:
A gráfico `8ad6cd6` + B quit/áudio `d78060b` +
C cutscene `06e3f88`. Conflito só
`recomp/MANIFEST.sha256` (regenerado união B+C,
54 entradas, `sha256sum -c` OK; hashes de A
recalculados junto).
Log base rt70 `urban__27__1_7u0o.log`: bloco
gráfico, quit1 foi / quit2 travou, áudio mudo,
matpartial292, unique3-7, cutscene serve0.
**NÃO entregue ao João. Correção de gráfico/
quadro novo/quit/áudio/cutscene NÃO declarada**
— só tela/log/gravação mesma sessão, mesmo
clock/cena, declara. **matpartial=0 NÃO
provado**: gate exige log real de combate;
abaixo o teto honesto.

## O que entrou junto

- **A gráfico** (`8ad6cd6`): planner feedback
  válido cover-valid zero cópia disjunto
  (copia só bboxes cover-valid dos tris, skip
  disjunto, invalida escrita de cor, cap8
  união cover), alias página cheia
  palavra-cheia subtrai célula dirty cor/z
  sem materializar (CT24/Z24/T8H fora; resto
  alias materializa), snapshot fino com crop
  disjunto/subrects, mask0 (ZbOnly/fbmsk) não
  valida cor seed/dirty. Contadores
  `rt71_win=copies/skip/aliaspage/snapsub`.
  Sem replay CPU.
- **B quit+áudio** (`d78060b`): ring de
  transição agrega repetidos (k17 SIF/k16
  DMA-SIF/k18 RPC/vsint/wake, rep/ms_last;
  SIGNAL/handler/ABA nunca agregam) +
  snapshot freeze no início do episódio
  (`rt71ring(frozen/aggregated)`, diag lê o
  snapshot), produtor nomeado
  `flagB_clear_producer_stopped_sif_alive_rpc_stale_gif_frozen`
  **sem fabricar** ABA/SIGNAL/FINISH/vsync —
  correção do produtor guest NÃO declarada.
  Áudio host audout 48k stereo int16
  (`src/platform/audio_out_pool.hpp` puro,
  sync cobre; ready=1 só com rc0,
  submitAudio IOP -> pool 4x4096 frames ->
  audoutAppend, release FIFO, overflow
  contado sem bloquear IOP, `rt71audio`
  ready/play no heartbeat).
- **C cutscene** (`06e3f88`): gate janela
  20/30 limpos sai do `why=serr`, frame serr
  dropado do ring (repeat cobre PTS/
  sync/legenda, integridade dims/hash/índice
  em todos), latch só tempestade (10 seguidos
  ou janela<=10/30), fallback guest/L2
  kill-switch intactos, supply MB OFF padrão
  preservado, census `serr_drop/win`.

## Teto honesto (leitura real)

**matpartial=0 não provado nesta integração.**
A ataca cópia/feedback/alias/snapshot/mask0,
mas hazard de **leitura real** pode sobrar:
prim CPU/materialize que lê dst/textura
cruzando dirty + fbmat (no log rt70:
read cpuprim1442/mat1997, fbmat2080 do
matpartial cum10117). `deko3d_sink.cpp` não
compilava no host da frente A (sem
devkitPro) — compilado aqui na TU Switch.
Quit2 repetido e som só provam na tela/log
do João (audout applet/rc e formato stereo
do submitAudio só no Switch); cutscene
serve/pres provados só no host. Gate exige
matpartial_win=0, não aceita "quase".

## Relabel / gate unificado

5 linhas `id=rt71-tudo-combinada`
(GS-PRESENT/GS-LOGFULL/GS-RT71
watchdog/barrier/presented_fps), sem
`id=rt70-tudo-combinada` no código/NRO.
Tokens históricos rt70haz/rt70wait/rt70auth
ficam (gates das frentes dependem deles).
Gate novo `tools/check_rt71_tudo_log.py`
(A+B+C: identidade+unique>=3, matpartial=0,
writeonly delta=0, hudrefresh/hudgpu=0,
live parcial=0, seed+rb<5% base rt68 via
`--baseline-kb`, copy_kb<base rt70 via
`--rt70-copy-kb`, rt71_win copies<=exact,
rt71audio ready/play, hang exige rt71ring
frozen/aggregated+core/rep+rt70wait nomeado,
cutscene serve/why=serving/pres>0/closes).
Selftest sintético OK; rejeita logs reais
rt70 `7u0o` e rt69 `fl7e` (exit1).

## Provas host / build / artefato

- Host ASan/UBSan `-j1` TMPDIR em disco
  (`build/host-asan-j1`, RelWithDebInfo como
  rt70/frente C): build exit 0, **ctest
  26/26 exit 0** (25 da rt70 +
  test_audio_out_pool; incl.
  test_gpu_sink_plan, test_produtor_rt70,
  test_cutscene_ring), `golden_crc` =
  **D1195719**. Manifest 54 `sha256sum -c`
  OK. Gates: 4 selftests OK, `7u0o`/`fl7e`
  rejeitados exit1. Teto de teste: em Debug
  (assert ligado) `test_alpha_test` aborta
  no FbOnly (assert linha 53) — arquivo não
  tocado pela rt71 (alpha_test.hpp/sinks/
  teste fora do diff), pré-existente
  mascarado pelo NDEBUG do RelWithDebInfo;
  não corrigido nesta integração.
- Sync produção OK (`sync_recomp.sh` +
  `--check`; devkitPro restaurado via
  symlink do backup local após restart).
  Só `build/switch` da árvore recomp: 11
  TUs afetadas `-Wformat -Werror=format`
  rc=0 (threaded -O3, deko3d_sink -O2 —
  TU da frente A compilada aqui —, present/
  runtime/memory/frontend/CD/Audio/
  ipu_native/ipu.c/iop -Og), archive fresco
  74/74 + IOP 27/27, relink libdeko3d
  não-debug, elf2nro rc=0. (1ª tentativa
  morreu no restart do serviço no meio da
  TU threaded; refeita inteira rc=0.)
- Artefato: `entrega-jogo/urban-gpu-rt71.nro`
  (árvore principal urban-reign-novo)
- sha256 `fa27c6fc2a015304a13311f2b58a96ab32fc06ed9d775fd854fd9d0b3d0e93d6`
- tamanho 91181112 B
- strings: `rt71-tudo-combinada`=5,
  `rt70-tudo-combinada`=0, `rt71_win`=1,
  `rt71audio`=1, `rt71ring`=1,
  `serr_drop`=1, `rt70haz`=1, `rt70wait`=1,
  `MOVIE-DIRECT`=4.

Preservados: HUD/vida intocados, held180/
grace3, Live parcial bloqueado, black guard
só fbw==0, contador só quadro novo, missão
2, save, blend amplo+exact, golden
D1195719, sem GPL/NVDEC, sem fabricar
sinal. Rollback: rt70 `25a4e76`/NRO
`5a96f53e`, rt60 visual, rt63 desempenho.
Snapshot público limpo (sem ISO/NRO/assets/
segredo) na branch `rt71-tudo-combinada`
do repo público.
