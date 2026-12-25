# Pipeline gráfico GS/GIF → deko3d (estado atual)
## Implementado hoje [FATO, por arquivo]
- Registradores/contexto: FRAME, TEX0/TEX1/TEXA, ZBUF, TEST, ALPHA, CLUT, BITBLTBUF, TRXREG/TRXDIR, PRIM, DISPFB/DISPLAY/PMODE aparecem em `src/gs/`+`src/platform/` (contagem de menções: FRAME 67, CLUT 53, TEX0 21, ALPHA 11, PRIM 10, ZBUF 8, TEX1 8, TEXA 7).
- [DESCONHECIDO] SCISSOR e TRXPOS: 0 menções em src/recomp — cobertura não provada.
- GS CPU: raster, pixel_pipe, alpha/alpha_test, depth/zplane, texture/clut, swizzle, xfer, scanout (`src/gs/*.hpp`), com testes host por peça e golden D1195719.
- Sink GPU: classificador (`gpu_classifier.hpp`), plano puro (`gpu_sink_plan.hpp`, testado ASan/UBSan), atlas 4096×2048, held/snapshot anti-preto (célula 4×4 rt28), HUD por redraw fatiado/classe0 (rt28b/rt29), decode de textura sob demanda (rt29).
- Present: direto da GPU quando janela completa; fallback framebuffer; acquire pthread sem detach; watchdog/fence com timeout nomeado.

## Autoridade de VRAM
Pretendida única; na prática três estados sincronizados (VRAM CPU, render target GPU, atlas). [FATO] seed/readback/merge por janela nos logs provam a sincronização custosa. Risco de leitura desatualizada: stale recorrente (rt27b 1–13, rt29 cena parada stale30), epochmis, held expirado mostrando parcial — tela: cenário preto que volta, HUD piscando (João, rt26/rt27b).

## Concorrência CPU×GPU
Fila de chunks + worker; queue_lock_contention 250ms repetido (3× dg6p, 4× 4ooz); quarentena por epoch pós-morte; destrutor com join em worker preso segue aberto desde rt24b [risco].

## Medições: disponíveis vs faltantes
Disponíveis nos logs: pacing avg/max/hist, present_int p50/p95/p99, wall/busy/wait/submit/seed/rb/merge/texcopy ms, seed/rb/tex KB, draws/submits/segs/tris/batches, atlas occ/frag, gpu_proxy_pct (proxy fence-busy, % real inacessível via deko3d/libnx — declarado).
Faltantes: tempo GPU real por estágio, tempo de sincronização isolado, CPU por função, tráfego total de memória, p50/p95/p99 de frame time de combate comparável mesma cena/clock entre builds.
Regra: GPU ocupada ≠ aceleração; só redução de tempo total medido conta. Combate segue 100–176ms — sem aceleração provada ao nível de 30fps.
