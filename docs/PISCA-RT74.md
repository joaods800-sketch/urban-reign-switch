# rt74 tudo combinada FINAL (id=rt74-tudo-combinada)

Merge em worktree nova `urban-rt74-final-wt`, branch
`rt74-tudo-combinada`, base rt73 `82bf67b`:
A exact/atlas `53ca948` (merge `d9102e8`) +
B quit/áudio `e53655c` (merge `d2507e2`) +
C cutscene `6ced639` (merge `0f8fd1a`). Merges limpos,
sem conflito (manifest auto-merge B+C); manifest
regenerado união (56 entradas, hashes de A e do
relabel recalculados, `sha256sum -c` OK).
Log base rt73 `urban__30__1_1qd2.log`: menu/HUD/Capcom
em bloco, atlas occ84 free0 alloc_fail10703
miss33755 textoobig33751 evict598–1617 frag63–85
exact42639 copy212MB, matpartial combate med236,
unique2–8/zero, prepare_fail161, produtor congelou
~67,7 s sem marcador quit (ABA0, defer_flush24328 >
defer_set24321), áudio pegou (João confirmou,
peak32765 coherent1), cutscene prove_at10 win24/30
pics91 serr_drop27 pushed0 pres0 why=guest_left_movie.
**NÃO entregue ao João. Correção NÃO declarada** —
só tela/log/gravação mesma sessão, mesmo clock/cena,
declara. Revisão GPT (humano) antes de teste.
Sem Eden (cancelado pelo João), sem GPL/NVDEC.

## O que entrou junto

- **A exact/atlas** (`53ca948`): contenção sem replay
  CPU pesado — shelf resto exato+cauda/fundo
  materializa sem overlap (teto32 descartava ~17%),
  tier final pós-flush assemble protege só pend+tkey
  e libera veto quente com custo preferindo fria
  (prev32+hot12 com live20–26 travava tudo,
  textoobig=replay bloco), variante velha sem pin
  hot/prev, refuse-cache anel64 com cooldown por
  chave (era 1 chave multi+assemble por draw),
  planner feedback trim maiores sem clear total,
  feedback dois planos cor+Z família separada zx,
  barrier leitura exata disjunta dirty sem matpartial
  página. Token `rt74_win`.
- **B quit/áudio preservado** (`e53655c`,
  `docs/PISCA-RT74-B.md`): conclusão duplicada provada
  no 1qd2 (defer_flush>defer_set); causas em conjunto
  — defer claim atômico exchange+encalhado pending0+
  emissão serializada EE/present
  (`defer_claim/stranded`), gate recheck por canal
  (`gate_recheck_held`), DMAC nível unmask
  (`dstat_unmask_dispatch`), SIGLBLID leitura/latch
  sob mutex+ee_w, contadores metade fila deferida,
  IOP mutex push/swap `rt74iop queue_depth/max`.
  Nenhum arquivo de áudio tocado. Sem escrever ABA,
  sem fabricar SIGNAL/FINISH/vsync.
- **C cutscene pushed** (`6ced639`,
  `docs/RT74-CUTSCENE-PUSHED.md`): causa provada —
  poll latchava guest_left (occupancy0 +
  mono−last_push>2 s com last_push=0, shadow sem
  push) no 1º vsync pós-prova, antes do próximo
  limpo, e occupancy repeat mascarava fim do filme.
  Correção: guest_left pela chegada do produtor
  (2 s sem frame novo limpo/serr), observe-once
  retry backpressure sem 2×/IndexJump, decisão
  pós-observe (quem prova empurra), serr fora ring,
  repeat PTS, legenda sync fallback guest, L2 census
  `rt74c frame_age_ms`.

Preservados: HUD vida intocado, held180/grace3,
Live parcial bloqueado, black guard só fbw==0,
contador só quadro novo, missão 2, save, golden
D1195719, sem GPL/NVDEC, sem fabricar sinal.

## Relabel / gate unificado

5 pontos `id=rt74-tudo-combinada`
(GS-PRESENT/GS-LOGFULL/GS-RT74
watchdog/barrier/presented_fps), sem id rt73 em
string de log (tokens históricos rt73_win/rt73audio/
rt73quit/rt72audio/rt72ring/rt71ring ficam; gates
dependem; comentário histórico do 1qd2 em
`produtor_rt74.hpp` não compila).
Gate novo `tools/check_rt74_tudo_log.py` combinando
A (`check_rt74_a_log`: rt74_win, alloc_fail/
textoobig≤100 e copy_kb≤65536 toda janela,
combate≥900 matpartial_win0, unique≥3) + A73
(`check_rt73_log`: prepare_fail_win=0 TODA janela,
nz_rgb>0 após present30, hudrefresh/hudgpu0 live0,
causas rt73 somam) + B (`check_rt74_b_log`: áudio
ready=1 peak_win/coherent, hang exige
rt74quit/rt74iop + ring frozen/keyagg/core48 +
rt70wait nomeado + defer_flush≤defer_set) + C
(`check_rt74_cutscene_log`: serve/why=serving/
pushed≥pres>0/closes rt74c frame_age_ms) +
identidade/unique≥3 em ≥3 linhas.
Selftest OK; rejeita o log real rt73 `1qd2` (exit1).

## Provas host / build / artefato

- Host ASan/UBSan `-j1` TMPDIR em disco
  (`build/host-asan-j1`, RelWithDebInfo, UR_SANITIZE):
  build exit 0, **ctest 28/28 exit 0 (27 da rt73 +
  test_produtor_rt74)**, `golden_crc` = **D1195719**.
  Manifest 56 `sha256sum -c` OK.
- Sync produção OK (`sync_recomp.sh` + `--check`;
  devkitPro restaurado via symlink do backup local,
  /opt apagado no restart). Antes do build
  `pgrep -x ninja`/`ffmpeg` vazios, nunca 2 ninja no
  mesmo dir. Só `build/switch` da árvore recomp
  (nunca gsnull): 11 TUs padrão rt71–rt73
  `-Wformat -Werror=format` rc=0 (threaded -O3,
  deko3d_sink -O2, present/runtime/memory/frontend/
  CD/Audio/ipu_native/ipu.c/iop -Og), archive fresco
  74/74 + IOP 27/27, relink libdeko3d não-debug,
  elf2nro --nacp rc=0.
- Artefato: `entrega-jogo/urban-gpu-rt74.nro`
  (árvore principal urban-reign-novo)
- sha256 `216b9f9c043e43bf5866879007302d5952ef68d9e6a699242e03a9234dc5a5a8`
- tamanho 91209784 B
- strings: `rt74-tudo-combinada`=5,
  `rt73-tudo-combinada`=0, `rt74_win`/`rt74quit`/
  `rt74iop`/`rt74c`/`rt73_win`/`rt73audio` presentes,
  `MOVIE-DIRECT`=4.
- Rollback: rt69 anti-pisca, rt68 quadro novo 7–8,
  rt60 visual, rt63 desempenho (rt73 `82bf67b`/NRO
  `ccdcd859` é a base). Snapshot público limpo (sem
  ISO/NRO/assets/segredo) no repo público
  joaods800-sketch/urban-reign-switch (hash no
  relatório da integração).

## Teto honesto

matpartial=0 em combate, bloco menu/HUD/Capcom,
alloc/textoobig contidos, prepare_fail=0, quit
repetido, áudio audível, cutscene serve/pres,
unique e pisca NÃO provados no Switch. Exact copy
segue por seg sobreposto e feedback/barrier sem
prova geométrica segue materializando; quit é
conjunto de causas (scheduler/sem fora versionados,
gate recheck estreita não fecha EE bloqueado sem
advance IOP); cutscene pres ~chegada 5 limpos/s,
relógio mono, legenda overlay GS não composto,
stall>2 s fallback resto do filme. Autoridade única
GPU segue sendo o teto arquitetural, não este corte.

## Leitura do teste controlado (se GPT liberar)

Mesma sessão, mesmo clock/cena, gravação+log:
1) boot/menu/HUD/Capcom: imagem sem bloco/cinza,
   nz_rgb>0 após present30, prepare_fail_win=0 em
   TODA janela, alloc_fail/textoobig≤100 e
   copy_kb≤65536 toda janela (thrash não volta);
2) combate presents≥900: matpartial_win0 com
   causas rt73 somando 0, hudrefresh/hudgpu0,
   live0, unique_fps≥3, HUD vida 100%, pisca na
   tela manda;
3) quit1 e quit2 repetidos voltando ao título sem
   travar (se hang: rt74quit/rt74iop + rt73quit/
   rt73iop + ring frozen/keyagg/core48 + rt70wait
   nomeado + defer_flush≤defer_set);
4) áudio audível + ready=1, rt73audio peak_win>0
   em regime, rt72audio coherent=1;
5) cutscene: census rt74c frame_age_ms, prove_at
   ≥10, serve=1 why=serving pushed≥pres crescendo
   closes=1, fluidez/legenda na tela.
Gate `check_rt74_tudo_log.py` no log da sessão.
Qualquer item falho = correção NÃO declarada,
hipótese morta declarada, sem vender a próxima.
