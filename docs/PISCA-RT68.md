# rt68 quit1-6 + pisca1-8 (branch rt68-quit-pisca, base rt67 6613f42)

Base: log do João `urban__24__0_z40v.log` (rt67, 158 s).
**Correção de quit NÃO declarada. Correção de pisca NÃO
declarada.** Só tela/log/gravação do João, mesmo
clock/cena, declara. Esta branch NÃO relabela a build
(id segue rt67) para não conflitar com a frente quadro
novo; relabel rt68 + NRO são da integração do pai.

## Leitura do log z40v (rt67)

- Gate rt67 FALHOU só por `blocked=0`/`cpu_ok=0` nas
  janelas ≥900: mecanismo de bloqueio do Live parcial
  não exercitado no combate (held válido), não falha
  de pisca. `live=0` em todas as janelas.
- Pacing mediano 108 ms / max 128 ms (janelas ≥900);
  unique combate 4–6, presented 8–11, repeat alto:
  gargalo é produzir quadro novo (frente quadro novo),
  não apresentar. Seed max 58811 KB, rb max 83975 KB,
  copy max 5896 KB por janela; exact max 336, amplo
  presente, unsafe=0.
- Pisca contadores: held max 23/30, renew_complete
  max 15, source_switch max 30, hud_divergent max 23,
  snap_inc_black max 3, snap_inc_blocked max 2 (janelas
  iniciais), snap_inc_invalid=0. Alternância held×novo
  é a assinatura visível; parcial/época/alpha/ordem
  limpos nos contadores (live=0, epochmis=0, unsafe=0,
  refused/cross=0, hudredraw completo, huddrop=0).
  Textura: alloc_fail/retry_fail 1 na última janela,
  evict ativo, reupload ativo.
- Quit NÃO exercitado na sessão: sem hang-diag
  rt32-load, GIF submetendo até o fim (158 s), ABA
  alternando, handler_in==handler_out, IMR=0x7c00,
  stream CD init/active/paused=0 sempre, produced/
  consumed=0. Nada no log prova nem mata o quit.

## Quit 1–6 (sinal/produtor/evento/interrupção/CD/flag)

Provado no código, corrigido nesta branch:

1. **Sinal perdido / interrupção**: IMR mascara CSR
   bits0–4 nos bits8–12 (`imr>>8`, igual
   `EeScheduler::pendingGsInterruptEvents`). A rt67
   testava `imr & 0x8` (bit baixo) no vsint e na fonte
   do wake, e o reassert ignorava o IMR: com
   imr=0x7c00 (VSINT mascarado no bit11) acordava a EE
   à toa e podia re-disparar SIGNAL/FINISH mascarado.
   Rt68: máscara correta nos três pontos, contador
   `rt68sig(reassert_masked_skip=)`.
2. **Produtor / flag**: idade do watchdog era resetada
   por GIF **ou** DMA; DMA de CD/SIF/VIF avançando
   mascarava GIF congelado e o watchdog/hang-diag
   podia nunca disparar. Rt68: idade do GIF separada
   (`rt68quit(gif_age_s=/dma_age_s=)`), decisão só
   pelo GIF. ABA nunca escrita, nenhum sinal fabricado.
3. **Evento**: ExternalWake + flagB wake mantidos só
   com fonte existente desmascarada/fila/stall/
   release/CD; sem fonte = skip contado (rt67).
4. **Interrupção**: re-disparo por nível só bits
   pendentes desmascarados, fila vazia, handler livre
   (helpers puros `gpu_rt68_reassert_bits`).
5. **CD**: wake por estado (`ps2xCdQuitWakeState`):
   0=sem stream (skip contado
   `cd_no_stream_skip`, caso z40v), 1=despausou,
   2=não pausado (skip contado). Sem callback/setor
   fabricado.
6. **Flag**: trace ring/EOP/handler/ack/IMR/CHCR da
   rt67 mantidos; hang exige `rt68quit` + `rt68sig`.

Não provado / fora desta branch: handler guest
desabilitado na borda só se recupera no próximo
SIGNAL/FINISH ou no watchdog de 1 s com GIF congelado
(`setIrqHandlerEnabled` não re-dispara nível; arquivo
EeScheduler não versionado neste repo — integração
decide se versiona). Guest que para de submeter com
fila vazia/CSR limpo segue sem produtor fabricável.

## Pisca 1–8 (parcial/época/HUD/held/ordem/alpha/camada/textura)

Preservado da rt67 (provado antes): Live parcial
bloqueado, held180/grace3, black guard só fbw, HUD
inteiro/amplo dual, exact só não-amplo, ordem
flush antes de replay, alpha unsafe nunca desenhado,
refresh HUD completo, atlas com proteção do pendente.
Novo: token `rt68pisca_win=live/held/renew/
source_switch/hud_divergent/max_age` na linha de
present (buffer 2048→2560, token no fim não trunca) e
gate rt68 que não reprova mecanismo não exercitado
(blocked/cpu_ok=0 com live=0), mas reprova live>0,
unsafe>0, max_age≠180 e held sem renew_complete.
Resíduo source_switch/hud_divergent do z40v é
alternância held×quadro novo: cai com produção de
quadro novo (outra frente), não com mais trava aqui.

## Coordenação / conflito com quadro novo

Arquivos tocados: `src/gs/gpu_sink_plan.hpp` (só
helpers puros no fim + máscara vsint),
`src/integration/gs_novo_backend.hpp` (token/buffer),
`recomp/.../ps2_memory.cpp`, `ps2_runtime.cpp`,
`Kernel/Stubs/CD.cpp`, `tests/test_gpu_sink_plan.cpp`,
`tools/check_rt68_log.py`, este doc, `docs/LICOES.md`
(append), `recomp/MANIFEST.sha256`.
Sem relabel, sem sync para a árvore de produção, sem
build/NRO nesta branch: produção conferida em
27/12/2026 (`sync_recomp.sh --check` OK contra
`urban-reign-recomp`, NRO rt67 c418c35f 90759224 B,
strings rt67=5/rt66=0) e não tocada.

## Provas

- Host: `tools/build_host.sh` (ver relatório; golden
  CRC esperado D1195719).
- Gate `tools/check_rt68_log.py`: rejeita z40v real
  (rt67), passa sintético transformado do z40v
  (relabel + token injetado; prova o gate, não a
  correção).
- Build Switch/NRO: pendente da integração (relabel
  rt68, sync, TUs -Wformat, archive, relink, elf2nro,
  strings rt68 sem rt67).

## Rollback

- rt60 visual, rt63 desempenho, rt67 6613f42 base.

## Integracao final (27/12/2026)

Merge com quadro novo cb5966c na branch
`rt68-tudo-combinada`: relabel id=rt68-tudo-combinada
do quadro mantido; token novo desta frente virou
`rt68pisca2_win` (colidia com `rt68pisca_win`
snap_inc do quadro), hang novo `rt68quit3` (colidia
com `rt68quit2` EOP) e `rt68sig` estendido com
`reassert_masked_skip`. Manifest regenerado, sync
producao OK, host OK golden D1195719, gate rejeita
z40v real e passa sintetico, build Switch 8 TUs
-Wformat archive74 relink elf2nro, NRO sha256
0462e3b50153d71ce57165acedc9ea9c7d217ee438577cbd1479e48ca655c8c7
90988600 B, strings rt68=5 rt67=0. NAO entregue,
correcao quit/pisca/quadro NAO declarada sem tela
do Joao.
