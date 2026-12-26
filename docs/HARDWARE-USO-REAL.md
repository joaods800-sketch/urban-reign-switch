# Hardware PS2 — uso real comprovado (P0)
[FATO]/[HIPÓTESE]/[DESCONHECIDO]. Contagem de menções em src+recomp feita 25/12/2026; menção em doc não é uso.

| Componente | Uso | Evidência | Teste referência | Diferença conhecida |
|---|---|---|---|---|
| EE | [FATO] | heartbeat pc/sp/gp, threads=6, spin 94% crash rt26 | nenhum dedicado | timing não provado |
| VU0 | [DESCONHECIDO] | 0 arquivos src+recomp | nenhum | desconhecida |
| VU1 | [DESCONHECIDO] | 1 arquivo (gs_threaded_backend) | nenhum | desconhecida |
| GIF | [FATO] | contador gif, gif_writer, test_gif | ASan/UBSan, 2 avisos pré-existentes | cobertura pacotes não inventariada |
| GS | [FATO] | src/gs completo, GS-PRESENT/LOGFULL | golden D1195719, testes alpha/depth/texture/xfer/swizzle/raster/primitives | flicker/preto/HUD abertos |
| DMA | [FATO] | contador dma, fila chunks 8/8 | nenhum dedicado | semântica temporal não provada |
| IPU | [FATO parcial] | logs/docs cutscene; 0 arquivos src+recomp | test_ipu_native_dup/resync | filme engasga |
| SPU2 | [FATO parcial] | log.cpp/h mencionam; CRI ADX/IOP | nenhum | áudio não provado |
| Timers | [DESCONHECIDO] | vsync guest contado | nenhum | desconhecida |
| Interrupts | [DESCONHECIDO] | 0 arquivos src+recomp | nenhum | desconhecida |
| Scratchpad | [DESCONHECIDO] | 0 arquivos src+recomp | nenhum | desconhecida |
| RAM | [FATO] | rdram runtime | golden parcial | mapa guest incompleto |
| VRAM | [FATO] | autoridade única pretendida; atlas 4096×2048 | test_vram/golden | 3 autoridades práticas sincronizando (logs) |

## Registradores GS (correção ao inventário anterior)
SCISSOR está implementado/mencionado em 15 arquivos src+recomp (raster/gif_writer/gs_core/classifier/draw/model/sink_plan/sink/backend/present) — não é desconhecido. TRXPOS só em gs_core.hpp: uso real pelo jogo [DESCONHECIDO] sem contador dedicado. TEX0/TEX1/TEXA/FRAME/ZBUF/ALPHA/CLUT/BITBLTBUF/TRXREG/TRXDIR têm código/testes parciais; equivalência por registrador não provada.
## Dependências temporais provadas
Present↔fence/acquire; held↔snapshot completo; HUD↔redraw pós-snapshot; worker↔fila 8/8; watchdog↔producer/present seq; decode textura sob demanda (rt29, prova combate aberta).
## Regra
Sem evidência de uso, não implementar. Sem aproximação numérica silenciosa. PCSX2 só referência de ideia, GPL não copiada/linkada.
