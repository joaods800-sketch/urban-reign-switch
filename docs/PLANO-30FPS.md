# Plano 30 FPS (p95 ≤33ms combate, Switch real)
Regras: uma mudança por experimento; p50/p95/p99 sempre; rejeitar se regressão visual/estabilidade; sem % GPU isolado; técnica só com justificativa medida; mesma cena/clock (1581/460 registrado) em A/B.
## Gargalos quantificados [FATO]
CPU/worker: fila 8/8, pacing combate 80–176ms. Memória/transferência: seed+rb+merge 21–25ms/present, ~100–150MB/janela 30. Sync: queue_lock 250ms episódios. GPU: proxy fence-busy apenas, tempo real por estágio [DESCONHECIDO]. Atlas/decode: thrash tardio dg6p.
## Experimentos (ordem, um por vez)
1. Reduzir região seed/rb (só células tocadas provadas) — esperado pacing↓ proporcional KB↓; rejeitar se preto/stale↑.
2. Autoridade única RT residente sem readback combate — só com equivalência visual provada; fallback mantido.
3. Worker: timer por estágio antes de paralelizar/SIMD/AOT — técnica sem estágio dominante = rejeitada.
4. Batching: só se histograma provar fragmentação dominante.
5. Atlas/decode: provar rt29 combate antes de novo delta.
Critério 30fps: p95≤33ms combate 10min, zero crash/preto/pisca, HUD 100%. Mediana janela leve não conta.
