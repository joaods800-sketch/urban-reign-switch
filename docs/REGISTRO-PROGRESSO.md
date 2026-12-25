# Registro de progresso — continuidade
Último estado (25/12/2026): rt30 testada por João — missão 2 não carrega, pisca em algumas áreas persiste, menus mais fluidos. Log z5ml 341s/4410 presents sem crash nomeado, combate 80–155ms, fim loading preso cena parada.
Último commit analisado: público 73534a7 (rt30), cadeia f2c9781→b205021→10bad35→8487759→73534a7 conferida linear em main.
Últimos testes: host ASan/UBSan + golden D1195719 (relato rt30), gates rt30; hardware = sessão João acima. Auditoria atual read-only, nenhum teste novo executado.
Resolvidos: HUD voltou a atualizar (rt28b log), detach ENOSYS (rt25), format crash (rt23b), watchdog TLS delta (P1, causa crash não provada), bitset equivalência (P2 host).
Pendentes: missão2, causa morte instantânea, flicker/preto, vai-e-volta 21–25ms/present, áudio/save/cutscene, inventário guest/VU, join shutdown.
Regressões: missão2 carregava 23/12 e não carrega rt30; pacing combate segue faixa 80–176ms desde rt26.
Próxima tarefa prioritária: instrumentação mínima do loading missão2 (espera exata) sem declarar correção; depois flicker.
Última build comprovadamente funcional: nenhuma completa pelos critérios (boot+missão1+missão2+combate estável+HUD sem piscar). rt30 é última testada; funcional parcial boot/menu/combate missão1. Não inventar build boa.
