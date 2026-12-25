# Registro de progresso — continuidade
Último estado (25/12/2026): rt30 testada por João — missão 2 não carrega, pisca em algumas áreas persiste, menus mais fluidos. Log z5ml 341s/4410 presents sem crash nomeado, combate 80–155ms, fim loading preso cena parada.
Último commit analisado: público 73534a7 (rt30), cadeia f2c9781→b205021→10bad35→8487759→73534a7 conferida linear em main.
Últimos testes: host ASan/UBSan + golden D1195719 (relato rt30), gates rt30; hardware = sessão João acima. Auditoria atual read-only, nenhum teste novo executado.
Resolvidos: HUD voltou a atualizar (rt28b log), detach ENOSYS (rt25), format crash (rt23b), watchdog TLS delta (P1, causa crash não provada), bitset equivalência (P2 host).
Pendentes: missão2, causa morte instantânea, flicker/preto, vai-e-volta 21–25ms/present, áudio/save/cutscene, inventário guest/VU, join shutdown.
Regressões: missão2 carregava 23/12 e não carrega rt30; pacing combate segue faixa 80–176ms desde rt26.
Próxima tarefa prioritária: instrumentação mínima do loading missão2 (espera exata) sem declarar correção; depois flicker.
Última build comprovadamente funcional: nenhuma completa pelos critérios (boot+missão1+missão2+combate estável+HUD sem piscar). rt30 é última testada; funcional parcial boot/menu/combate missão1. Não inventar build boa.

## Merge equipes pisca + missão2 (25/12/2026)
- Merge local `22028d9`: pisca rt31 `93a1dbb` (público `fb70a92`) + missão2 `80fd4a6` (`docs/MISSAO2-LOADING.md`, `tools/check_missao2_log.py`), sem tocar código do pisca.
- Gates: `check_missao2_log.py` no z5ml = FAIL nomeado esperado (cd_max=202, dma/gif/setter congelados, stale30, AB9=127); `check_rt31_log.py` no z5ml = FAIL esperado (log rt30 sem labels/contadores rt31). Host ctest 21/21 após buildar `test_present_ring`; golden CRC D1195719.
- Nenhuma build nova gerada, nada entregue, nenhuma correção declarada sem tela de João.

## Merge rt32 pisca + quit/missão2 (25/12/2026)
- Merge local `203f8f5` (pisca rt32 snapblack held) + `5c4246d` (quit/missão2 hang-diag), labels rt32 coerentes (hang-diag rt32-load, strings rt31=0).
- Provas: test_gpu_sink_plan OK (rt31_pure + rt32_pure), golden D1195719; gates check_rt32/check_missao2 reprovam log rt31 0en4 nomeado como esperado.
- Rebuild só build/switch: 5 TUs -Wformat -Werror=format rc0, archive 74, relink libdeko3d não-debug, elf2nro rc0. NRO 90943544 B sha256 0c87263e24d450b03ac03fc0d314b049d256ea519a472a778376776c08a718c6, NÃO entregue, aguardando revisão GPT.
- Nenhuma correção declarada: pisca e quit/missão2 aguardam tela de João + gate rt32.

## rt33 diagnóstico pisca — Experimento A sink OFF (25/12/2026)
- Veredito João rt32: pisca mesma coisa. Branch `rt33-diag-sink-off` (master eea2c90): UMA mudança — `gpuOff=true` forçado sem arquivo flag, bringup pulado, tiers OFF, sink nunca instalado, direct desarmado, present scanout CPU; grace/atlas/HUD/watchdog intocados. Log GS-RT33DIAG por present (fonte/epoch=na_sink_off nomeado/content_seq/chave fbp/fbw/psm/w/h/snapshot/fence=na_cpu), labels rt33 nas strings, gate `tools/check_rt33_log.py` (sink OFF/direct 0/diag sem buraco).
- Provas: gate sintético OK+FAIL nomeado; host test_gpu_sink_plan OK, golden D1195719, TU host com backend chamando Present (diag/present, gpu=0); ctest completo NÃO rodou (build host thrashou/OOM na VM carregada, cortado p/ prova direcionada). Build só build/switch: 4 TUs -Wformat -Werror=format rc0, archive fresco 74, relink libdeko3d não-debug, elf2nro rc0 (devkitPro restaurado do backup após restart da VM). Strings rt33 presentes, rt32 de log = 0, `urban v13`=0.
- NRO `entrega-jogo/urban-gpu-rt33.nro` 90722360 B sha256 09abb61e9244f8c2ce665f7b08ab54bc7c260f118aa1abd450a2d858a18efec6, NÃO entregue, aguardando revisão GPT (pai). Correção NÃO declarada: experimento de isolamento — piscar igual = causa fora do sink; parar = sink/direct.
