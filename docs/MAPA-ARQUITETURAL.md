# Mapa arquitetural — Urban Reign (SLUS-21209) → Switch
Fase: entendimento (25/12/2026). Nada implementado nesta fase.
Legenda: [FATO] provado em código/log/doc · [HIPÓTESE] inferido · [DESCONHECIDO] sem evidência.

## Executável e entry
- [FATO] Jogo PS2 SLUS-21209; boot carrega `sdmc:/switch/urban-reign/game_data/SLUS_212.09` (logs rt26–rt29, `[BOOT] runtime initialized; loading ...`).
- [FATO] Projeto novo do zero desde 19/12/2026; projeto antigo cancelado/arquivado, só referência (README.md).
- [FATO] Código versionado neste repo: `src/` (GS, present, platform deko3d, integration, demo, ui, util; 42 arquivos) e `recomp/` (subset: gs_threaded_backend, ps2_switch_present, log; manifest 38 arquivos). Runtime recompilado completo NÃO está integralmente neste repo — build usa archive em `build/switch` (74 objetos).
- [DESCONHECIDO] Entry points, endereços e funções principais do executável original: não há inventário de funções/endereços neste repo. Heartbeat mostra pc/ra/sp/gp guest (ex.: gp=0x713970, threads=6), sem símbolos.
- [DESCONHECIDO] Arquitetura interna do executável (módulos, overlays, libs): sem evidência versionada.

## Sistemas do jogo
| Sistema | Estado | Evidência |
|---|---|---|
| Entidades | [DESCONHECIDO] | Nenhum código/doc de entidades no repo |
| Animação | [DESCONHECIDO] | Sem mapa; só observação visual em hardware |
| Física/colisões | [DESCONHECIDO] | Sem mapa |
| IA | [DESCONHECIDO] | Sem mapa |
| Memória/alocação guest | [HIPÓTESE] | Heartbeat: sp≈0x1fffe00, threads=6; sem mapa de heap/alocador |
| Áudio | [FATO parcial] | Log: CRI ADX Driver via IOP/SPU; `audio ready=0`, dropped_nostream alto em logs antigos — áudio não provado funcional |
| Arquivos/fases | [FATO parcial] | Carrega SLUS_212.09; missão 2 carrega (veredito João 23/12); formato de assets/fases [DESCONHECIDO] |
| Renderização | [FATO] | GS emulado CPU (`src/gs/`) + sink GPU deko3d (`src/platform/deko3d_sink.cpp`) + present direto/held |
| Cutscenes/IPU | [FATO parcial] | IPU citado em logs; desenho em docs de cutscene; filme engasga (tela João) |

## Comunicação EE/VU/GIF/GS/DMA
- [FATO] Heartbeat conta dma/gif/vif crescendo; gsQueue 8/8 no combate (fila GS cheia, logs dg6p/4ooz).
- [FATO] Worker GS em thread própria com fila de chunks, watchdog stall worker/producer/queue_lock (rt27b), quarentena por epoch.
- [FATO] Present: direct GPU com held/snapshot, fallback framebuffer CPU, acquire em thread pthread sem detach (rt25).
- [DESCONHECIDO] VU0/VU1: nenhuma referência em `src/`/`recomp/` além de 1 menção VU1; uso real pelo jogo não inventariado.
- [DESCONHECIDO] Dependências temporais EE↔VU↔GIF e semântica DMA completa: sem testes de referência dedicados neste repo.

## Dependências entre sistemas (provadas)
EE produz chunks → fila GS (worker) → sink GPU/atlas/held → present direto ou fallback. HUD depende de redraw sobre held. Atlas de texturas depende de decode CPU sob demanda (rt29). Watchdog observa producer/worker/queue_lock.

## Não compreendido (bloqueia declarar port fiel)
Inventário de funções do executável; entidades/animação/física/IA; alocador guest; formato de fases/assets; VU0/VU1; áudio funcional; save; causa da morte instantânea no combate (rt26–rt28b).

## Atualização P0 (25/12/2026)
Inventário executável, sistemas e hardware-uso-real entregues (INVENTARIO-EXECUTAVEL.md, SISTEMAS-JOGO.md, HARDWARE-USO-REAL.md). P0 fechou: PCs guest observados sem símbolo, SCISSOR implementado (correção), VU0/scratchpad/interrupts com 0 menções em src+recomp. Segue bloqueando P1: causa morte instantânea, veredito tela rt29, inventário de funções guest, sistemas guest caixa-preta, áudio/save.
