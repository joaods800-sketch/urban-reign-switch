# rt69 tudo combinada (id=rt69-tudo-combinada)

Merge em worktree nova `urban-rt69-final-wt`, branch
`rt69-tudo-combinada`, base rt68 `dc64c37`:
A autoridade `a56652a` + B quit produtor `bf946e4` +
C cutscene ring `cbbed0b`. Conflitos só CMakeLists
(3 testes) e MANIFEST (regenerado, 48 entradas,
`sha256sum -c` OK).
**NÃO entregue ao João. Correção de pisca/quadro/quit/
cutscene NÃO declarada** — só tela/log/gravação mesma
sessão, mesmo clock/cena, declara. Revisão GPT humano
do pai pendente antes de qualquer entrega.

## O que entrou junto

- **A autoridade única** (`RT69-FRENTE-A-AUTORIDADE.md`):
  sem materialize antes do direct (readback+merge por
  present eliminado), HUD refresh sobre held bloqueado
  por ausência (HUD no mesmo frame guest), held
  expirado/prepare falho repete autoridade mesma chave
  (teto streak 600, sem Live parcial, sem fallback CPU
  source_switch), unique só snapshot completo novo com
  conteúdo mudado, teto full-mat contado por motivo.
- **B quit produtor + missão 2** (`RT69-QUIT-PRODUTOR.md`):
  STR leitura não destrutiva VIF0/VIF1/GIF (giveup
  contado), conclusão DMA async adiada até worker
  ocioso, SIGLBLID merge EE preserva bit pós-leitura
  (clobber/merge), SIGNAL id/path + fila por id,
  download VIF1 DIR0 chain destino real, FDR/TADR/SIF
  notify/RPC/CD callback contados
  (`rt69prod/rt69sif/rt69cdcb`). Sem escrever ABA, sem
  fabricar sinal.
- **C cutscene ring** (`RT69-CUTSCENE-RING.md`): ring3
  YUV420, CSC shader BT.601 exato, present deko3d
  direto, relógio áudio mestre (stub hoje, census
  `clock=mono` honesto), drop/repeat/starved, fence
  quarentena, fallback L2 guest a qualquer frame.

## Cutscene default (decisão integração)

João: implementar tudo, sem flag manual. Caminho
**ativo por default gated**: decode full + ring em
shadow sempre; serve só após gate provado (90 frames
íntegros consecutivos, serr=0, dims estáveis, hash
não-degenerado, índice monotônico); antes disso e em
qualquer falha (serr/dims/hash/índice/fence/guest
saiu) o guest apresenta, fallback latched nomeado até
o próximo filme, que rearma shadow (nunca serve
direto). `moviedirect.shadow` = shadow-only (nunca
serve), `moviedirect.serve` = explícito idem default,
kill-switch `moviedirect.off`/`movienative.off`
(env `URBAN_MOVIE_DIRECT=0`) vence tudo. Census
`MOVIE-DIRECT shadow=/serve_flag=/auto=/serve=/
proven=/.../reason=/closes=`. Gate é de integridade,
não pixel-vs-guest (hash CSC tap segue fatia futura);
custo real no Tegra e legenda overlay só a tela prova.

## Relabel / gates unificados

5 linhas `id=rt69-tudo-combinada` (GS-PRESENT,
GS-LOGFULL, GS-RT69 watchdog/barrier/presented_fps);
sem `id=rt68-tudo-combinada` nem `rt69-autoridade`.
Gate novo `tools/check_rt69_tudo_log.py` (A+B+C:
identidade, seed+rb<5% base rt68 mesma cena/clock via
`--baseline-kb` obrigatório, matpartial/hudrefresh/
live=0, source_switch<1%, hang nomeia causa
rt69prod/rt69sif, MOVIE-DIRECT closes=1 e serve só
proven+auto/flag, shadow=0 só kill/fallback nomeado).
Selftest OK; rejeita logs reais ptlu (rt68, hang) e
z40v (rt67); passa sintético. `check_rt69_log.py`
relabelado idem; `check_rt69_quit_log.py` mantido.

## Provas host

- ctest ASan/UBSan: **20/24 passaram** (incl.
  test_rt_authority, test_produtor_rt69,
  test_cutscene_ring com casos auto_default novos,
  test_gpu_sink_plan exact 2016 / amplo 197).
  `golden_crc` = **D1195719**.
- 4 TUs pesadas (gif/tme/gpu_classifier/tex_formats)
  OOM-killed no `build_host.sh -j` ilimitado (4 OOM);
  compiladas `-O0` sem ASan: gif/tme/tex_formats OK,
  gpu_classifier falha 8 CHECKs de blend-eq —
  **idêntico na base rt68 dc64c37** (pré-existente,
  teste defasado do blend real elegível; diff A não
  toca classify). Não é regressão rt69; também não é
  prova ASan dessas 4 — registrado honesto.
- Gates: selftests OK, ptlu/z40v rejeitados (acima).

## Build Switch / artefato

Sync produção OK (`sync_recomp.sh` + `--check`;
header IPU `recomp-cutscene` copiado manual p/
produção, cmp OK). Só `build/switch` da árvore
recomp: 8 TUs `-Wformat -Werror=format`
(gs_frontend, gs_threaded_backend -O3, ps2_ipu_native,
deko3d_sink -O2, ps2_memory, ps2_switch_present,
ps2_runtime, CD) rc=0, archive fresco 74 objetos/
74 membros, relink libdeko3d não-debug, elf2nro.
devkitPro restaurado via symlink do backup local
(VM restart apagou /opt).

- Artefato: `entrega-jogo/urban-gpu-rt69.nro`
  (na árvore principal urban-reign-novo)
- sha256 `5dfaadddc2b76d36f5a55091dfbb8c1e6df4c7fd181f37b7a2b612aa74091cf0`
- tamanho 90988600 B (mesmo tamanho rt68, sha difere)
- strings: `rt69-tudo-combinada`=5,
  `rt68-tudo-combinada`=0, `rt69-autoridade`=0,
  `MOVIE-DIRECT`=4, `rt69prod`=1, `rt69auth`=2

## Rollback / limites

Rollback: rt68 `dc64c37` / NRO `0462e3b5`, rt60
visual, rt63 desempenho. Sem prova de tela: pisca,
quadro novo, quit/missão2 e cutscene seguem não
declarados; baseline seed+rb rt68 mesma cena/clock
ainda precisa vir do log do João p/ gate A fechar.
Snapshot público limpo (sem ISO/NRO/assets) na
branch `rt69-tudo-combinada` do repo público.

## Atualização classifier — host 24/24, NRO novo (27/12/2026)

Correção honesta do registro acima (que valia p/ o
merge `b9d7dca`, ctest 20/24 + 4 O0 e NRO
`5dfaaddd`): os 8 CHECKs do `test_gpu_classifier`
foram resolvidos em `fe5e2d5` — 6 eram teste
defasado do exact feedback rt64 (C=DstAlpha `0x54`
tri/tex/sprite, premul, beta=1+C/128 elegíveis
T2/T3 amplo dual rt63 ou feedback exato
modelo==`gs_alpha_blend_eq` sink_plan; expectativas
atualizadas, unsafe segue recusando) e 2 eram bug
real rt64 (ABE+PABE/COLCLAMP=0: supported CPU pula
U_ABE, sprite desvia antes do supported,
identidade/amplo nem roteia exact; recusa
`kRejBlendEq` restaurada no classifier, prova
stream `rt69_pabe_colclamp_skip` flags ON
modelo==OFF, VRAM idêntica, desvio 0,
unsupported 4). Host ASan/UBSan `-j1`
(`build/host-asan-j1`): **ctest 24/24, exit 0**,
`golden_crc` = **D1195719**. Manifest 48
`sha256sum -c` OK.

Produção sincronizada (`sync_recomp.sh` +
`--check` OK, classifier cmp OK; devkitPro
restaurado via symlink do backup local). Rebuild
só `build/switch`, só a TU afetada pelo header
(`.d`: `gs_threaded_backend.cpp` -O3,
`-Wformat -Werror=format` rc=0), archive fresco
74 objetos/74 membros, relink libdeko3d não-debug,
elf2nro rc=0. NRO anterior `5dfaaddd` substituído.

- Artefato novo: `entrega-jogo/urban-gpu-rt69.nro`
  (árvore principal urban-reign-novo)
- sha256 `0f7400ca8ff603fe24d5a6605a0cee587a5c4de5b80078a132d5f7ef95252e9b`
- tamanho 90992696 B
- strings: `rt69-tudo-combinada`=5,
  `rt68-tudo-combinada`=0, `rt69-autoridade`=0,
  `MOVIE-DIRECT`=4, `rt69prod`=1, `rt69auth`=2

**NÃO entregue ao João. Correção de pisca/quadro
novo/quit/missão 2/cutscene NÃO declarada** — sem
tela/log/gravação mesma sessão, mesmo clock/cena,
nada se declara. Revisão GPT humano do pai segue
pendente antes de qualquer entrega.
