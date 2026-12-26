# Falhas gráficas e travamentos — linha do tempo
Watchdog nunca removido; fallback preservado; menor alteração por falha.
| Quando | Falha | Causa | Classe | Menor alteração |
|---|---|---|---|---|
| 20/12 | travamento pós-filme | flag B/espera stream | provável | instrumentar espera |
| 23/12 | HUD 100%, missão2 carrega | — | fato tela | preservar |
| rt23b | crash present30 | format args log | comprovada | realinhar + -Wformat |
| rt24c | tudo preto | detach ENOSYS libnx | comprovada | pthread sem detach |
| rt25 | crash combate, thrash | atlas evict/reupload | comprovada log | anti-thrash rt26 |
| rt26/27b | crash, HUD pisca, preto volta | overflow HUD parcial; crash desconhecida | parcial/desconhecida | HUD fatiado rt28b |
| rt28b | degradação tardia 156–176ms | decode inútil+thrash+HUD drop | provável log | rt29 |
| rt29 | combate 87–175ms | vai-e-volta | fato log | P2 quantificou |
| rt30 | missão2 não carrega, pisca áreas, menus fluidos | espera sinal/timing | hipótese | instrumentação mínima loading |
Sintoma≠causa: stale/preto/pisca são sintomas de throughput/fase até prova contrária.
