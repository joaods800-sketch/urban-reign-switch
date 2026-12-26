# Inventário do executável — SLUS-21209 (P0, 25/12/2026)
Sem implementar código. [FATO]=código/log/doc workspace · [HIPÓTESE]=inferido · [DESCONHECIDO]=sem evidência. Endereço só quando aparece em log/código; nenhum símbolo inventado.

## Arquitetura e entry
- [FATO] Executável PS2 SLUS-21209 carregado de `sdmc:/switch/urban-reign/game_data/SLUS_212.09`; imagem `Urban Reign.iso` no SD do usuário (log 4ooz boot). ISO/assets NÃO estão neste repo.
- [FATO] Boot do port: `urban v30.1`, stack 16MB, TLS probe, memória 3189MB, clocks tentados GPU 460,8/CPU 1785MHz (result 0x4b59 no log; clocks medidos no combate 1581/460).
- [FATO] Runtime recompilado completo não está integralmente versionado: repo tem `src/` (GS/present/platform/integration/demo/ui/util) + `recomp/` (gs_threaded_backend, ps2_switch_present, log; manifest 38). Build usa archive 74 objetos em build/switch.
- [DESCONHECIDO] Entry point guest, módulos/overlays/libs, tabela de funções: nenhum inventário de símbolos no workspace.

## Endereços guest observados (heartbeat, sem símbolo)
PCs frequentes nos logs rt26–rt29 (amostra, não função identificada): 0x100008 (74×), 0x333d88, 0x2fe560, 0x1293e0, 0x333ea8, 0x2de700, 0x107258, 0x1298a0, 0x128e20, 0x2f05d4. sp≈0x1fffe00–0x1fffff0, gp citado 0x713970, threads=6.
- [HIPÓTESE] 0x100008 recorrente = espera/spin de sincronização (spin 94% no crash rt26, flagb). Não provado sem desassembly/símbolo.
- [DESCONHECIDO] Nome, entrada, saída e dependência de cada PC. Não declarar função principal por frequência de PC.

## Funções do port (identificadas, não do jogo)
EE produz chunks → fila GS 8/8 → worker `gs_threaded_backend` → sink `deko3d_sink` (atlas/held/direct) → `ps2_switch_present` (acquire pthread sem detach, fallback framebuffer). Watchdog worker/producer/queue_lock + stage.txt (rt27b/rt28b). Entradas: chunks GIF/GS, redraw HUD; saídas: present direto/held/fallback, log/stage.
## Chamadas não compreendidas
Sistemas guest (entidades/animação/física/IA/alocador), VU0/VU1, timers/interrupts, formato fases/assets, save, áudio funcional, causa morte instantânea.
## Identificado vs inferido
Identificado: caminho EE→GS→GPU→present e contadores. Inferido: tudo dentro do executável guest. P0 não fecha inventário de funções sem desassembly/símbolos aprovados — bloqueio explícito para declarar port fiel.
