# Auditoria adversarial — tentar provar errado
| Cenário | Risco | Arquivos | Reproduzir | Teste |
|---|---|---|---|---|
| rt30 sem crash 341s prova P1 | falso positivo | gs_threaded_backend | sessões repetidas combate | N sessões, stage |
| Menus fluidos = desempenho resolvido | mediana engana | sink/present | combate p95 | p50/p95/p99 |
| HUD atualiza = HUD correto | contador≠tela | deko3d_sink | dano contínuo tela | veredito João |
| Direct 30/30 = frame correto | held velho | present | stale/epochmis | stale=0+tela |
| Golden passa = GS fiel | cobertura parcial | src/gs | cena real | equivalência visual |
| Missão2 é só timing | causa inventada | EE/CD/CRI | repetir load | gate cd rajada |
| Bitset host = ganho Switch | extrapolação | gpu_sink_plan | A/B mesma cena | pacing antes/depois |
| Fallback nunca usado = removível | regressão oculta | present | forçar falha GPU | apresenta |
## Classificação final
APROVADO COM RESSALVAS: boot/menu/combate entrada, P1 delta, P2 equivalência, processo/gates.
BLOQUEADO: missão2 progressão, estabilidade definitiva, fidelidade gráfica, 30fps, áudio/save/cutscene, declarar port fiel. Sem suavizar.
