# Inventário de hardware PS2 — uso real pelo jogo
[FATO]/[HIPÓTESE]/[DESCONHECIDO] como no MAPA-ARQUITETURAL.md.

| Componente | Uso provado | Evidência | Teste de referência | Diferença conhecida |
|---|---|---|---|---|
| EE | Sim | Heartbeat pc/sp/gp, threads=6, spin 94% no crash rt26 | Nenhum dedicado versionado | Timing não provado equivalente |
| VU0 | [DESCONHECIDO] | 0 menções em src/recomp | Nenhum | Desconhecida |
| VU1 | [DESCONHECIDO] | 1 menção | Nenhum | Desconhecida |
| GIF | Sim | Contador gif no heartbeat; `src/gs/gif_writer.hpp`, test_gif | test_gif ASan/UBSan (2 avisos UBSan pré-existentes) | Cobertura de pacotes não inventariada |
| GS | Sim | `src/gs/*` completo; logs GS-PRESENT/LOGFULL | Golden CRC D1195719; testes alpha/depth/texture/xfer/swizzle/raster | Flicker/preto/HUD na tela = divergência visual aberta |
| DMA | Sim | Contador dma; fila de chunks | Nenhum dedicado | Semântica temporal não provada |
| IPU | Parcial | Menções em log; cutscene engasga | test_ipu_native_dup/resync | Filme não fluido; decoder definitivo em aberto (NVDEC GPL aguarda João) |
| SPU2/áudio | Parcial | CRI ADX via IOP; audio ready=0 em logs | Nenhum | Áudio não provado |
| Timers/interrupts | [DESCONHECIDO] | vsync guest contado; sem inventário | Nenhum | Desconhecida |
| Scratchpad | [DESCONHECIDO] | 0 menções | Nenhum | Desconhecida |
| RAM principal | Sim | rdram no runtime; heartbeat mem | Golden parcial | Mapa de memória guest incompleto |
| VRAM | Sim | Autoridade única pretendida; atlas GPU 4096×2048 | test_vram, golden | Três autoridades práticas (VRAM CPU, RT GPU, atlas) sincronizando — divergência arquitetural provada nos logs |

## Dependências temporais provadas
Present depende de fence/acquire; held depende de snapshot completo; HUD depende de redraw pós-snapshot; worker GS depende de fila (8/8 cheia no combate); watchdog depende de producer_seq/present_seq.
## Regra
Não implementar funcionalidade sem evidência de uso; não usar aproximação numérica silenciosa. VU0/VU1/scratchpad/timers exigem inventário antes de qualquer código.
