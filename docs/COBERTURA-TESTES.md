# Cobertura de testes
Sem golden inventado: único golden CRC D1195719. Esperado/real/CRC/antes-depois registrados por mudança; concorrência e reprodutibilidade declaradas.
| Área | Unitário host | Integração | Hardware | Falta |
|---|---|---|---|---|
| VRAM/FRAME/DISPFB | test_vram/scanout | golden | tela | DISPFB chave dedicada |
| ZBUF/Z32/depth | test_depth/z32/z16 | golden | tela | equivalência cena |
| TEX0/PSMT/CLUT | test_texture/tex_formats/tme | golden | tela | cobertura formatos |
| Transferências xfer | test_xfer | golden | log KB | TRXPOS uso real |
| Alpha/alpha test | test_alpha/alpha_test | golden | tela | blending cena |
| GIF | test_gif (2 UBSan pré-existentes) | fila | log | pacotes cobertura |
| HUD | sink_plan oráculo | gate log | tela João | dano sem piscar provado |
| Sync/present/fallback | test_present_ring | gates rt26–30 | Switch | shutdown/join, 30min |
| IPU | test_ipu dup/resync | — | cutscene | fluidez |
Reprodutibilidade: runtime completo fora snapshot público = build não reproduzível só do repo [FATO]. Concorrência: ASan/UBSan host não prova race Tegra.
