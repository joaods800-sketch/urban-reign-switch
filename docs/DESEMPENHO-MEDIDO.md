# Desempenho medido (logs rt26–rt29, clocks CPU 1581/GPU 460 MHz)
Comparação só mesmo clock; cena de combate não é idêntica entre sessões — tratar como faixa, não ranking fino.

| Build/log | Duração/present | Pacing combate avg | Tela (João) |
|---|---|---|---|
| rt26 w1g6 | 73s/1140 | 83–88ms | Crash combate, HUD pisca, cenário preto volta |
| rt27b 390v | 84s/1260 | 89–117ms | Crash, mesma coisa |
| rt28b dg6p | 185s/2100 | 82–118ms, fim 156–176ms | Veredito pendente; degradação tardia no log |
| rt29 4ooz | 161s/2280 | 87–175ms combate; fim cena parada 20ms | Veredito pendente |

## Gargalos quantificados [FATO]
1. Vai-e-volta CPU↔GPU: seed ~38–80MB + readback ~64–79MB por janela de 30 presents (dg6p/4ooz); rb_ms+merge_ms+seed_ms dominam a janela. Estágio: materialize/readback/merge no sink. Hipótese verificável: reduzir sincronização seed/rb baixa pacing proporcionalmente; teste = mesma cena/clock, seed+rb KB e pacing antes/depois.
2. Fila GS cheia: gsQueue 8/8, gsw ~99%, vsync 17→12,6/s na degradação (dg6p). Estágio: worker GS. Hipótese: worker é o teto de throughput; teste = tempo por chunk/estágio.
3. Decode de textura inútil (dg6p): tex_dec 1100–1500/janela vs tex_up 42–156 a partir de P1860. rt29 atacou; prova no 4ooz ainda não fechada (decskip=0 nas janelas paradas; combate exige leitura dedicada).
4. Atlas thrash tardio (dg6p): victimhot 60–94, reupload 106–121, frag 89–95%. rt29 veto; prova pendente.
5. HUD: refresh=0 até rt28b (overflow), depois 17–24/janela com huddrop ~11k; rt29 classe0/coalesce, prova de tela pendente.
6. Fase desenho×completa: draw26/complete4 no fim do dg6p → stale exp. Sintoma de throughput [HIPÓTESE fundamentada], não causa raiz provada.

## Não provado
30fps (33ms) em combate: nunca medido; mediana 33ms em janela leve não conta. 20fps apareceu em horas boas (João, rt23c). Ganho de qualquer otimização isolada rt27–rt29 em pacing de combate: não demonstrado — pacing piorou ou ficou na faixa.
