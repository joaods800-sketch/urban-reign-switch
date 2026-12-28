# Auditoria deko3d × vcs_nx — fato × hipótese (rt41)

Experimento isolado rt41, base rt40c-gpt-gate `d089825`,
branch `rt41-barrier-fragments`. rt40c NÃO invalidada (branch
e gate dela intactos). Correção NÃO declarada; nada entregue
a João; revisão do pai (GPT). Gate final: pisca zero na tela
do João, mesma cena/clock. HUD intocado, VRAM única.

Origem: comparação com vcs_nx (GPL — só ideia, nenhum código
copiado/linkado). Quatro itens auditados:

## (a) Clip distances — hipótese fraca

- FATO: `src/platform/shaders/gs_sink_vsh.glsl` não declara
  `gl_ClipDistance` (nenhuma ocorrência de "clip" no shader);
  saídas são `gl_Position`, `outColor`, `outZuvf`, `outPx`.
- FATO: `deko3d.h` não expõe API de enable de clip distances
  ("clip" só aparece nos contadores
  `DkCounter_ClipperInput/OutputPrimitives`).
- HIPÓTESE: sem declaração no vertex shader e sem API de
  enable, não há caminho plausível p/ clip distance
  participar do pisca. Item arquivado sem mudança.

## (b) Cmdbuf Clear+AddMemory — padrão correto

- FATO: present grava com `dkCmdBufClear` +
  `dkCmdBufAddMemory(g_cmdbuf, g_cmdMemBlock,
  g_cmdSlot * kCmdSlotSize, kCmdSlotSize)` — primeiro chunk
  explícito, sem depender de memória residual da gravação
  anterior.
- FATO: slots rotativos `kCmdSlots=3`,
  `g_cmdSlot = (g_cmdSlot + 1) % kCmdSlots`, com anel de
  fences (espera do fence de 2 presents atrás no direct /
  quarentena por slot no ring) antes de reusar o slot.
- HIPÓTESE: padrão correto; nenhum sinal de reuso de chunk
  ainda em voo. Sem mudança.

## (c) Barriers — TODAS Full, zero Fragments (o experimento)

- FATO (base rt40c): todas as barriers do caminho GPU são
  `DkBarrier_Full` — 17 em `src/platform/deko3d_sink.cpp` +
  a pré-blit do present — e zero `DkBarrier_Fragments`.
- FATO: `artifactBarrierBeforeBlit`
  (`recomp/runtime/ps2xRuntime/src/lib/ps2_switch_present.cpp`)
  usava Full + invalidate total (L2|Shader|Image|
  Descriptors|Zcull) antes do blit direct (incondicional
  desde a rt38).
- FATO (deko3d.h): `DkBarrier_Fragments=2` "orders the
  processing of fragments (similar to Vulkan renderpasses)";
  `DkBarrier_Full=4` "completes all previous commands while
  disabling command list prefetch".
- HIPÓTESE (ideia vcs_nx): transferência pós-render (blit
  do RT p/ swapchain) pede ordenação de fragmentos antes —
  cache tiled Maxwell — e Full é p/ idle; Full desliga
  prefetch e pode interagir mal com o blit seguinte. É
  hipótese, não fato: só a tela decide.

### Mudança ÚNICA da rt41

- Barrier pré-blit **direct**: `DkBarrier_Full` →
  `DkBarrier_Fragments`, mesmas invalidate flags
  (L2|Shader|Image|Descriptors|Zcull). Caminho software
  opt-in (`gs_present_barrier`) segue Full. Nenhuma outra
  barrier, lógica de apresentação, HUD ou VRAM tocados.
- Prova de execução: contador existente (rt40c) mantido —
  `barrier_blit_count>0` em toda janela GS-PRESENT rt41 com
  presents>=900 e direct_win>0 — mais linha nomeada
  `GS-RT41 barrier_blit_cum=N mode=fragments` (1ª e a cada
  300). Gate `tools/check_rt41_log.py` exige os dois e
  rejeita label rt40c (build errada). O gate da rt38 falhou
  sem log; a rt40c corrigiu o contador; a rt41 herda isso.
- Labels rt41 coerentes: GS-PRESENT/GS-LOGFULL rt41,
  rt41trans/rt41snap/rt41view/rt41mat, GS-RT41. Gate rt40c
  (`tools/check_rt40c_log.py`) inalterado.
- Disassembly do ELF confirma: direct passa modo 2
  (Fragments), software modo 4 (Full), invalidate 0x1f nos
  dois.

## (d) Swapchain — já 3 por padrão

- FATO: `g_presentDouble=true` por padrão;
  `swapCount = g_presentDouble ? 3 : 2` (2 só com flag
  `gs_present_double_off`). Swapchain já é tripla; nada a
  ganhar aqui. Sem mudança.

## Leitura do teste (quando o pai liberar)

Mesma cena/clocks da rt38/rt40c, ≥900 presents, log +
gravação de tela, `tools/check_rt41_log.py`:

- Pisca zero/menor = ordenação de fragmentos participava.
- Igual/pior = hipótese (c) morta; declarar morta, voltar
  p/ rt40c como base (ela segue válida).
- Correção só se declara com pisca zero na tela do João.

## Provas e artefato

- Host `test_gpu_sink_plan` OK, golden CRC `D1195719`.
- Gate rt41 sintéticos: saudável OK; barrier=0 FAIL nomeado;
  mat fail=1 FAIL nomeado; log rt40c FAIL nomeado; sem
  `mode=fragments` FAIL nomeado. Gate rt40c segue OK no
  log rt40c sintético.
- Sync recomp OK/check OK. 3 TUs `-Wformat -Werror=format`
  rc0, archive 74 objetos, relink manual libdeko3d
  não-debug só `build/switch`, elf2nro --nacp rc0. Ninja
  completo não rodado (sync toca mtimes; padrão TU +
  archive + relink das rt anteriores).
- Strings: GS-PRESENT/GS-LOGFULL rt41=1/1,
  `GS-RT41 barrier_blit_cum`=1, `mode=fragments`=1,
  barrier_blit_count=1, labels rt40c=0.
- Artefato `entrega-jogo/urban-gpu-rt41.nro` 90.734.648 B
  sha256 `a44476235be747939f2a1a430820e775c6377aef23f2412ecc8a93e959295b9c`
  NÃO entregue; revisão GPT do pai.
