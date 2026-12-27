# rt70 tudo combinada (id=rt70-tudo-combinada)

Merge em worktree nova `urban-rt70-final-wt`, branch
`rt70-tudo-combinada`, base rt69 `ddc9616`:
A autoridade `dfbaf45` + B quit produtor `d0650ea` +
C cutscene serve `954acdd`. Conflito só
`recomp/MANIFEST.sha256` (regenerado união B+C, depois
+3 entradas IPU = 53, `sha256sum -c` OK).
**NÃO entregue ao João. Correção de pisca/quadro novo/
quit/missão 2/cutscene NÃO declarada** — só tela/log/
gravação mesma sessão, mesmo clock/cena, declara.
Revisão GPT humano do pai pendente antes de qualquer
entrega. **matpartial=0 NÃO provado**: gate exige log
real de combate; abaixo o teto honesto.

## O que entrou junto

- **A autoridade** (`dfbaf45`): diagnóstico fl7e —
  matpartial med1086/janela pesada = barreira
  CpuPrim 15038 + Xfer 3007 (83%/17%), ciclo
  seed↔readback por prim CPU intercalada, não
  epoch/present. Elimina dst de xfer local-local
  (dir2) do matpartial: dst retangular exato
  subtrai dirty sem readback (kind `XferLocalLocal`
  write-exact), src em read_ranges intacto (hazard
  de leitura real segue materializando clip do
  src). Contadores `rt70haz=read/writeonly/wexact/
  kind` nomeiam o hazard restante por razão/kind.
- **B quit produtor SIF/IOP/ADX** (`d0650ea`, só
  instrumentação, sem correção declarada): dual
  ring quente64/transição192 (submit não expulsa
  SIGNAL/ABA/handler/ack/IMR/EE-SIGLBLID/SIF/RPC/
  audio), latch última cadeia DMA por canal,
  amostrador freeze 50ms (histograma PC thread+id1
  com insn, watch flags/gs/CRI/SIF), SIF no hang,
  `rt70wait/rt70iop/rt70audio` (áudio mudo + save
  funciona no fl7e: IOP básico vivo, stream ADX
  parado). Nada fabrica SIGNAL/ABA/vsync.
- **C cutscene serve** (`954acdd` +
  `RT70-CUTSCENE-SERVE.md`): causa pushed=0 era
  feed barrado pelo supply MB OFF + shadow sem
  consumidor travando gate90 + serr latchando.
  Feed separado do supply (supply segue OFF),
  `shadow_drop` contado, serr pausa/re-prova 90
  (latch só 3 seguidos/8 eventos), census
  `why=/feed=/fed_kb/pics/shadow_drop/serr_ev`,
  serve só após 90 íntegros. **Integração:
  `recomp-cutscene/ipu/ps2_ipu.c` +
  `ps2_ipu_compat.h` + `ps2_ipu_native.h` copiados p/
  `recomp/runtime/ps2xRuntime/src/lib/ipu/`**
  (sync_recomp não cobria; agora cobre e o
  manifest tem as 3 entradas (53)), senão pushed=0
  voltava na produção.

## Ataque CpuPrim na integração (dual -> exact)

Família nomeada maior do fl7e: `rt14_dual_cpu=
428113` prims blend_class1 (dual C>128, ex.
ALPHA=0x44) jogadas p/ CPU pelo gate rt14 porque
a sonda Tegra clampa Src1Alpha (`dual_c128_ok=0`),
intercaladas com batch GPU — cada uma é barreira
CpuPrim que materializa o dirty que lê (dst do
blend) = ciclo seed↔readback. Desde a rt68 o
sink desenha essa família **exata via feedback
GPU** (`gpu_rt68_blend_exact_needed`: não-amplo
por definição, shader calcula a equação inteira,
dual clampado não participa; modelo host ==
`gs_alpha_blend_eq`), mas o gate rt14 no core
continuava bloqueando o desvio — obsoleto.
Integração: decisão pura `rt70_dual_divert_ok`
(rt_authority) — só bloqueia sem dual **e** sem
exact; sink expõe `blend_exact_ok()` (deko3d:
`feedback_ok`; modelo host: pipe exata, default
1; desconhecido -1 = sink decide/recusa contado,
comportamento antigo). Contador novo
`rt70_dual_exact` no GS-FWD; `rt14_dual_cpu` só
conta bloqueio real. Prova host: truth table em
test_rt_authority + stream dual sonda0/exact1 em
test_gpu_classifier (desvia 1, CPU 0, VRAM
idêntica ao caminho CPU). Risco declarado: exact
paga cópia GPU por run (rt64: copy_kb alto
custou pacing) — se o log mostrar copy_kb/pacing
pior que o matpartial economizado, a tela/log
manda e o gate abaixo não fecha; não é vitória
declarada.

### Teto honesto (matpartial=0 NÃO alcançado/provado)

Restam hazards de leitura real nomeados por
`rt70haz` (read cpuprim/xfer/materialize + kind):
prim CPU que lê dst/textura/src cruzando dirty
(ex. feedback T2 replay 450520 prims/1294
batches no fl7e — sprite amostrando FB sujo;
const sprite CPU 15631; refuse_small 1560) ainda
materializa clip. Desviar/deferir/coalescer essas
famílias sem quebrar ordem/imagem não foi provado
nesta integração. Só o log rt70 de combate com
`rt70haz` diz quanto sobrou e de qual kind —
gate exige matpartial_win=0, não aceita "quase".

## Relabel / gate unificado

5 linhas `id=rt70-tudo-combinada` (GS-PRESENT,
GS-LOGFULL, GS-RT70 watchdog/barrier/
presented_fps); tokens de log rt69auth/rt69prod/
rt69sif/rt69cdcb renomeados rt70auth/rt70prod/
rt70sif/rt70cdcb e kill-switches
`PS2X_RT70_DEFER_DMAC`/`PS2X_RT70_SIG_MERGE`
(default ON igual; nome velho não vale mais).
Sem id/token rt69 no NRO (conferido abaixo; restam
3 simbolos mangled historicos rt69 de funcoes/namespace
 da rt69, sem string de log).
Gate novo `tools/check_rt70_tudo_log.py` (A+B+C:
identidade+unique, matpartial=0 combate,
seed+rb<5% base rt68 mesma cena/clock via
`--baseline-kb` obrigatório, hudrefresh/live=0,
rt70haz writeonly delta=0, hang exige rt70wait
nomeado+dual ring+freeze+rt70iop/rt70audio,
census why/serve/closes). Selftest OK; rejeita
logs reais fl7e (rt69, matpartial 243–1285/
janela) e ptlu (rt68); passa sintético.
`check_rt70_log.py`/`check_rt70_quit_log.py`
relabelados idem.

## Provas host / build / artefato

- Host ASan/UBSan `-j1` TMPDIR em disco
  (`build/host-asan-j1`): build exit 0, **ctest
  25/25 exit 0** (incl. test_rt_authority,
  test_gpu_classifier dual->exact, test_gpu_sink_plan,
  test_produtor_rt70/rt69, test_cutscene_ring),
  `golden_crc` = **D1195719**. Manifest 53
  `sha256sum -c` OK. Gates: selftests OK,
  fl7e/ptlu rejeitados (acima).
- Sync producao OK (`sync_recomp.sh` + `--check`;
  IPU .c/compat/native.h cmp OK; devkitPro
  restaurado via symlink do backup local, VM
  restart apagou /opt). So `build/switch` da
  arvore recomp: 11 TUs afetadas `-Wformat
  -Werror=format` rc=0 (gs_threaded_backend -O3,
  deko3d_sink -O2, gs_frontend, ps2_switch_present,
  ps2_runtime, ps2_memory, CD, Audio,
  ps2_ipu_native, ps2_ipu.c, iop_subsystem -Og;
  1a tentativa falhou ps2_ipu_native sem declaracao
  feed_wanted = header producao velho, corrigido
  copiando ps2_ipu_native.h), archive fresco
  74/74 + IOP 27/27, relink libdeko3d nao-debug,
  elf2nro rc=0.
- Artefato: `entrega-jogo/urban-gpu-rt70.nro`
  (arvore principal urban-reign-novo)
- sha256 `5a96f53ebac4ae0d5cda2633bf4d96c7db5865c2808d98381a8a023fbdeac6c5`
- tamanho 90992696 B (mesmo tamanho rt69, sha difere)
- strings: `rt70-tudo-combinada`=5,
  `rt69-tudo-combinada`=0, `rt70-autoridade`=0,
  `rt69auth`/`rt69prod`=0, `rt70haz`=1,
  `rt70wait`/`rt70iop`/`rt70audio`=1,
  `rt70auth`/`rt70prod`=2, `MOVIE-DIRECT`=4,
  `rt70_dual_exact`=1; rt69 so em 3 simbolos
  mangled historicos.

Preservados: pisca quase zero (held180/grace3,
Live parcial bloqueado, black guard só fbw==0),
HUD/vida intocados (amplo dual rt63, sem mexer),
contador só quadro novo, missão 2, blend
amplo+exact, golden D1195719, sem GPL/NVDEC,
sem fabricar sinal. Rollback: rt69 `ddc9616` /
NRO `0f7400ca`, rt60 visual, rt63 desempenho.
Snapshot público limpo (sem ISO/NRO/assets) na
branch `rt70-tudo-combinada` do repo público.
