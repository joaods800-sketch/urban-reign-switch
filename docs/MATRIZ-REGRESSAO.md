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

## rt32 pisca snapblack (branch equipe-pisca-rt32)
| Área preservada | Dependências | Teste | Comparação |
|---|---|---|---|
| Snapblack held | held/chave/streak<=6 | test_rt32_pure ASan/UBSan + gate sintético bom/pisca | snapblack5@1410 held, 7º Live, chave divergente Live |
| Held desenho/graça rt31 | idade<=6, chave, nondirect | test_rt31_pure + test_rt32_pure | idade não renova, graça intacta |
| HUD vida/especial | held/redraw intocado | gate huddrop0_win=0 + tela João | classe0=0 (0en4), sem toque de HUD |
| Present/fallback | fence/acquire/view | gate direct_win/pacing/snaplive | fallback preservado, sem cópia nova |
| Congelado complete=0 | quit/cena parada (outra equipe) | gate sintético congelado | contado nomeado, fora do flicker |
| Golden/VRAM única | GS CPU, sink/atlas | golden_crc D1195719 + log seed/rb | CRC idêntico, autoridade declarada |
