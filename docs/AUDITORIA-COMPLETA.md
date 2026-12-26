# Auditoria completa — Urban Reign PS2 → Switch (25/12/2026)
Read-only: nenhum código/build alterado. [FATO]=código/log/tela · [HIPÓTESE]=inferido · [DESCONHECIDO]=sem evidência. Implementação existente ≠ funcional comprovada.

## Integração verificada (não presumida)
Repo público `urban-reign-switch-repo`, branch `main`: f2c9781 (rt28b) → b205021 (rt29) → 88a9b8d (P0) → 10bad35 (P1) → 8487759 (P2) → 73534a7 (rt30), todos ancestrais de HEAD, cadeia linear conferida por `merge-base --is-ancestor`. Locais equivalentes: 4085a7b/0829a03/4a451c1/8ade384/753edf8.

## Sistemas
| Sistema | Classe | Evidência |
|---|---|---|
| Arquitetura/módulos | Parcial | src/gs+platform+integration 42 arq.; recomp subset 38; runtime completo fora do snapshot [FATO] |
| Fluxo EE→fila→worker→sink→present | Parcial | logs, fila 8/8 combate |
| EE | Parcial | heartbeat pc/sp/gp threads=6; timing não provado |
| VU0/VU1 | Desconhecido | 0/1 menções src+recomp |
| GIF | Parcial | test_gif, contador gif; cobertura pacotes não inventariada |
| GS CPU | Parcial | testes por peça, golden D1195719; flicker/preto na tela |
| Pipeline GPU deko3d | Parcial | direct 30/30 janelas; combate 80–176ms |
| VRAM | Parcial | autoridade única pretendida; 3 autoridades práticas (VRAM CPU/RT GPU/atlas) seed/rb/merge [FATO logs] |
| CPU/VU timing | Não validado | sem referência temporal |
| Sincronização | Quebrado | queue_lock_contention 250ms repetido (11× z5ml); fila 8/8 |
| Present/held/fallback | Parcial | direct+held+fallback framebuffer; stale recorrente, cena parada stale30 |
| HUD | Parcial | vida 100% João 23/12; dano pisca rt26–rt30 |
| Texturas/atlas | Parcial | 4096×2048, thrash tardio dg6p, veto rt29 sem prova tela |
| Carregamento fases | Quebrado | missão 2 não carrega rt30 (João); carregou 23/12 — regressão ou timing [HIPÓTESE] |
| Áudio/SPU2 | Não validado | CRI ADX citado, audio ready=0 |
| Cutscene/IPU | Parcial | filme engasga; NVDEC GPL aguarda João |
| Save | Desconhecido | sem evidência |
| Entidades/animação/física/IA | Desconhecido | caixa-preta guest |
| Testes automatizados | Parcial | 23 testes host + gates rt26–rt30 + golden; sem hardware automatizado |
| Desempenho Switch | Quebrado p/ 30fps | combate 80–155ms rt30; menus 21–32ms (João: fluidez melhor) |

## Preservadas (não regredir)
Golden D1195719, GIF, alpha/Z32, PSMT8, alpha test, linhas/pontos, PSMT4/PSMCT16, HUD de vida validado, VRAM única como autoridade pretendida, fallback framebuffer, watchdog.

## Dependências e regressão cruzada
HUD depende held/snapshot; present depende fence/acquire; atlas depende decode; worker depende fila; qualquer mudança em sink afeta HUD+textura+present juntos (rt28–rt30 provam). Mudança em timing EE afeta carregamento (missão 2) sem tocar GS.

## Críticos/riscos
1. Missão 2 não carrega (rt30, tela). 2. Morte instantânea causa desconhecida (rt26/rt27b crash; rt30 341s sem crash não prova correção). 3. Vai-e-volta 21–25ms/present. 4. Flicker/preto. 5. Runtime fora do snapshot = build não reproduzível do repo público.

## Testes faltantes
Sessão 30min, missão1→2 repetida, save/load, áudio, cutscene com/sem Start, shutdown worker preso, A/B mesma cena/clock, p50/p95/p99 combate.

## 5 prioridades
P0 missão2+inventário guest · P1 causa crash+flicker · P2 fidelidade registradores · P3 vai-e-volta · P4 refinamento. Detalhe ROADMAP-EVOLUTIVO.md.
