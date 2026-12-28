# rt75 tudo combinada FINAL (id=rt75-tudo-combinada)

Merge em worktree nova `urban-rt75-final-wt`, branch
`rt75-tudo-combinada`, base rt74 `9c36869`:
A gráfico `fb95d35` (merge `68c9152`) +
B quit `5081293` (merge `ad663e7`) +
C cutscene `b51d64b` (merge `fcbd017`). Merges limpos,
sem conflito (manifest auto-merge B+C); manifest
regenerado união (60 entradas, hashes de A e do
relabel recalculados, 3 arquivos recomp antigos sem
entrada desde a rt57 incluídos, `sha256sum -c` OK).
Log base rt74 `urban__31__0_4csu.log`: abertura
13,41 s crash pós-Capcom/carga do filme (log corta sem
hang-diag), menu/HUD/Capcom embaralhados, combate
suave sem pisca (relato do João fora do log), áudio
pegou, atlas occ23 free_px0 largest_free0
evict=miss=varevict, exact_segs37224 na janela
Capcom, cutscene census12,86 pics6 win3/5
why=gate_window pushed0 pres0.
**NÃO entregue ao João. Correção NÃO declarada** —
só tela/log/gravação mesma sessão, mesmo clock/cena,
declara. Revisão GPT (humano) antes de teste.
Sem Eden (cancelado pelo João), sem GPL/NVDEC.

## O que entrou junto

- **A gráfico** (`fb95d35`): causa menu/HUD no bisect
  rt69 íntegro × rt70 quebrou — desvio dual C>128
  sprite para exact com feedback snapshot dst
  pré-segmento; prim sobreposta no mesmo run blendava
  dst velho e quebrava a ordem GS. Correção: sprite
  dual C>128 volta ao replay CPU rt69 (gate puro
  `rt75_dual_sprite_cpu` no core + defesa no sink
  `sprite_exact_refused`), tri dual segue exact no
  combate sem replay pesado. Shelf materializa
  não-representado exato (atlas−slots,
  `gpu_rect_minus_list` disjunto, live+free==total,
  best-fit antes do evict; rt74 desistia no clash).
  varevict protege variante referenciada por draw
  pendente (`pend_texes`+`pend_segs.tex_key`,
  `varev_blocked_pend` contado). Crash pós-Capcom:
  causa NÃO provada na frente A; instrumentado
  `crash_watch_seq/submits` no `rt75_win` e breadcrumb
  nomeado, sem inventar. Token `rt75_win`.
- **B quit produtor + crash abertura + áudio
  preservado** (`5081293`, `docs/PISCA-RT75-B.md`):
  causas em conjunto provadas no código — map
  `m_ioRegisters` sem lock (complete/D_STAT/raise/emit
  present×EE×IPU, UB; mutex recursivo), conclusão
  DMAC: flush do defer zerava TADR/limpava STR de DMA
  novo após give-up (geração CHCR preserva o canal,
  `defer_preserved`), drain IOP reentrante/sem
  limite/exceção no join noexcept→terminate (guard +
  cap64 + except item/batch `rt75iop`), unmask
  duplicava causa pendente (`dup_skip`, recheck
  worker). Nenhum arquivo de áudio tocado;
  submit/reset/pool intocados. Sem escrever ABA, sem
  fabricar SIGNAL/FINISH/vsync.
- **C cutscene serve na carga** (`b51d64b`,
  `docs/RT75-CUTSCENE-SERVE-CARGA.md`): causa — prova
  rt73 (≥10) não fechava na carga; census 12,86 s
  pics6 win3/5 why=gate_window pushed0 e a sessão
  morreu aos 13,4 s. Correção: prova ≥5 observados,
  ≥3 limpos e ≥60% com corrente limpo (pior ordem
  CCCSS prova no 6, 4/6; melhor CSCSC prova no 5,
  3/5), integridade dura intacta (dims/hash/índice/
  planos, serr fora do ring, repeat PTS/legenda
  sync), histerese revoga <50% (3/5→3/7 sem latch),
  tempestade/kill/shadow/supply MB OFF intactos,
  quem prova empurra, guest_left rt74 mantido.
  Planos validados antes do hash (hash lia w*h fora
  do vetor com dims lixo/plano curto), cópia exata
  ysz/csz/csz, poll plano curto latch `bad_dims`
  nomeado sem pres congelado, feed cap conta chunk
  `queue_overflow`, serr delta sem underflow, flags
  call_once, `feed_dead` atômico, census `rt75c`.

Preservados: combate suave, HUD vida intocado,
held180/grace3, Live parcial bloqueado, black guard
só fbw==0, contador só quadro novo, missão 2, save,
áudio que pegou, golden D1195719, sem GPL/NVDEC,
sem fabricar sinal.

## Relabel / gate unificado

5 pontos `id=rt75-tudo-combinada`
(GS-PRESENT/GS-LOGFULL/GS-RT75
watchdog/barrier/presented_fps), sem id rt74 em
string de log (tokens históricos rt74_win/rt74quit/
rt74iop/rt74c/rt73_win/rt73audio/rt73quit/rt72audio/
rt72ring/rt71ring ficam; gates dependem).
Gate novo `tools/check_rt75_tudo_log.py` combinando
A (`check_rt75_a_log`: rt75_win,
rt75_sprite_dual_cpu>0, sprite_exact_refused=0 toda
janela, shelf não cega, combate≥900 matpartial0
exact>0, unique≥3) + A73 (`check_rt73_log`:
prepare_fail_win=0 TODA janela, nz_rgb>0 após
present30, hudrefresh/hudgpu0 live0, causas rt73
somam) + B (`check_rt75_b_log`: progresso além da
abertura, áudio ready=1 peak_win/regime/coherent,
hang exige rt75quit/rt75iop + rt74quit/rt74iop +
ring frozen/keyagg/core48 + rt70wait nomeado +
defer_flush≤defer_set) + C
(`check_rt75_cutscene_log`: census rt75c serve/why=
serving/pushed≥pres>0/closes prove_at≥5) +
identidade/unique≥3 em ≥3 linhas.
Selftest OK; rejeita os logs reais rt74 `4csu` e
rt73 `1qd2` (exit1 nos dois).

## Provas host / build / artefato

- Host ASan/UBSan `-j1` TMPDIR em disco
  (`build/host-asan-j1`, RelWithDebInfo, UR_SANITIZE):
  build exit 0 (retomado apos 2 restarts da VM, 38% e 68%), **ctest 29/29 exit 0 (28 da rt74 + test_produtor_rt75)**, `golden_crc` = **D1195719**. Manifest 60 `sha256sum -c` OK.
- Sync produção OK (`sync_recomp.sh` + `--check`;
  devkitPro restaurado do backup local, /opt apagado
  no restart). Antes do build `pgrep -x ninja`/
  `ffmpeg` vazios, nunca 2 ninja no mesmo dir. Só
  `build/switch` da árvore recomp (nunca gsnull):
  11 TUs padrão rt71–rt74 `-Wformat -Werror=format`
  rc=0 (threaded -O3, deko3d_sink -O2, present/
  runtime/memory/frontend/CD/Audio/ipu_native/ipu.c/
  iop -Og), archive fresco 74/74 + IOP 27/27,
  relink libdeko3d não-debug, elf2nro --nacp rc=0.
- Artefato: `entrega-jogo/urban-gpu-rt75.nro`
  (árvore principal urban-reign-novo)
- sha256 `9fc331db53cf0396fef6d5ac24d2a666d1ae09405987a269f78862558c376e33`
- tamanho 91234360 B
- strings: `rt75-tudo-combinada`=5,
  `rt74-tudo-combinada`=0, `rt75_win`/
  `rt75_sprite_dual_cpu`/`rt75quit`/`rt75iop`/`rt75c`/
  `rt74_win`/`rt73_win`/`rt73audio` presentes,
  `MOVIE-DIRECT`=4.
- Rollback: rt69 anti-pisca, rt68 quadro novo 7–8,
  rt60 visual, rt63 desempenho (rt74 `9c36869`/NRO
  `216b9f9c` é a base). Snapshot público limpo (sem
  ISO/NRO/assets/segredo) no repo público
  joaods800-sketch/urban-reign-switch branch
  `rt75-tudo-combinada` (hash no relatório da
  integração).

## Teto honesto

Menu/HUD/Capcom sem embaralhar, abertura sem crash,
matpartial=0 em combate, prepare_fail=0, quit
repetido, áudio audível, cutscene serve/pres,
unique e pisca NÃO provados no Switch. Sprite dual
CPU do HUD pode custar matpartial no combate (gate
exige 0); crash pós-Capcom segue sem causa provada
na frente A (conjunto B ataca map/defer/drain, sem
prova de que era um deles); quit é conjunto de
causas (SIF/scheduler produção não versionados, map
fora da conclusão sem lock, dup latch, scheduler cap
do drain adia); cutscene amostra menor = confiança
menor, pres ~chegada do decoder, relógio mono,
legenda overlay GS não composto, stall>2 s fallback
resto do filme. Autoridade única GPU segue sendo o
teto arquitetural, não este corte.

## Leitura do teste controlado (se GPT liberar)

Mesma sessão, mesmo clock/cena, gravação+log:
1) abertura/menu/HUD/Capcom: passa da carga do filme
   sem crash (progresso além da abertura), imagem
   sem embaralhar/bloco/cinza, nz_rgb>0 após
   present30, prepare_fail_win=0 em TODA janela,
   sprite_exact_refused=0, shelf não cega;
2) combate presents≥900: matpartial_win0 com causas
   rt73 somando 0, exact_segs>0, hudrefresh/hudgpu0,
   live0, unique_fps≥3, HUD vida 100%, pisca na tela
   manda;
3) quit1 e quit2 repetidos voltando ao título sem
   travar (se hang: rt75quit/rt75iop + rt74quit/
   rt74iop + ring frozen/keyagg/core48 + rt70wait
   nomeado + defer_flush≤defer_set);
4) áudio audível + ready=1, rt73audio peak_win em
   regime, rt72audio coherent=1;
5) cutscene: census rt75c, prove_at≥5, serve=1
   why=serving pushed≥pres crescendo closes=1,
   fluidez/legenda na tela.
Gate `check_rt75_tudo_log.py` no log da sessão.
Qualquer item falho = correção NÃO declarada,
hipótese morta declarada, sem vender a próxima.
