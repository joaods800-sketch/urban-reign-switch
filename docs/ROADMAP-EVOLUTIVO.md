# Roadmap evolutivo
Entregas pequenas, testáveis, reversíveis. Sequencial entre fases; paralelo só docs/instrumentação sem código compartilhado.
| Fase | Objetivo/problema | Arquivos | Dependências | Riscos/complexidade | Testes/critério |
|---|---|---|---|---|---|
| P0 bloqueios | missão2, inventário guest/VU | EE/CD/CRI/docs | log+tela | alto/desconhecido | missão1→2 repetida; mapa aprovado |
| P1 estabilidade | causa crash, flicker, join | threaded/sink/present | P0 | alto | 30min zero crash, stale=0, tela |
| P2 fidelidade | registradores, áudio, save, cutscene | src/gs, IPU/SPU | P1 | médio-alto | equivalência cena, golden |
| P3 desempenho | vai-e-volta, worker | sink/worker | P1+P2 | alto arquitetural | p95≤33ms A/B |
| P4 refinamento | 1080p interno, polish | present/sink | P3 | médio | 30fps mantido 1080p |
