# Matriz de regressão
Por mudança: listar componentes afetados, dependências, testes e comparação antes/depois. Sem linha preenchida, não integra.
| Área preservada | Dependências | Teste | Comparação |
|---|---|---|---|
| Golden D1195719 | GS CPU inteiro | golden_crc | CRC idêntico |
| VRAM única | sink/present/atlas | test_vram + log seed/rb | autoridade declarada, KB janela |
| HUD vida/especial | held/redraw | tela João + hudrefresh/stale | sem piscar, segmentada |
| Texturas/PSMT8/PSMT4/PSMCT16 | CLUT/decode/atlas | test_tex_formats/texture | CRC/cena |
| Alpha/Z32/alpha test | pixel_pipe/depth | test_alpha/test_z32/test_alpha_test | golden |
| GIF | gif_writer/worker | test_gif | pacotes |
| Framebuffer/DISPFB | present direct chave | gate epochmis/stale | tela sem preto |
| Present/fallback | fence/acquire | boot+fallback forçado | apresenta sempre |
| Sync/watchdog | fila/producer | contention/stall log | zero stream_dead |
| Linhas/pontos/primitivas | raster | test_primitives/raster | golden |
| Carregamento missão2 | EE/CD/CRI/timing | missão1→2 repetida | carrega (gate cd rajada) |
