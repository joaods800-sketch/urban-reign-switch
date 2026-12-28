# Pisca rt54 — resíduo combinado pós-rt53

Base: rt53 (`41a80e5`, combinada causas 2–8), tela do João
26/12/2026: "Melhorou, mas não ta resolvido", gate OK
(log `urban__10__0_ynpt.log`: 22 janelas, blend replay
completo, bias/fill/atlas/seed/interp ativos, snapblack
até 4, liveexp até 32, alloc_fail até 19). Identificador:
`id=rt54-tudo-combinada` em GS-PRESENT, GS-LOGFULL e
GS-RT54 barrier. Correção NÃO declarada sem tela.

## Mapa resíduo numerado (combinada, ordem do João)

1. **Depth igualdade residual**: bias rt52 era constante
   32 sem slope e só GEQUAL. Rt54: constante 128 + slope
   1.0, GEQUAL e GREATER reais.
2. **Fill-rule residual**: expansão rt53 1/64 só tri
   não-sprite. Rt54: 1/16 em toda prim, sprite incluso
   (diagonal do quad também fecha).
3. **Interpolação UV residual**: epsilon rt53 1/512.
   Rt54: 1/128 texel.
4. **Present parcial residual**: liveexp/snapblack no log
   rt53 = held expirava (idade 6) e parcial/preto ia pra
   tela em rajada. Rt54: idade máxima do held 12 presents.
5. **Ordem fronteira CPU/GPU residual**: rt53 flush
   completo só quando recusa cruzava dirty pelas páginas.
   Rt54: qualquer recusa com dirty residente = flush
   ordenado completo antes do replay CPU.
6. **Crop textura residual**: margem rt11 de 1 texel.
   Rt54: margem 4 texels no crop amostrado.
7. **Seed/merge borda residual**: subrect = bbox exato.
   Rt54: seed subrect expandido 1px (clipado ao frame),
   borda rasterizada nunca fora do semeado/mesclado.

Mantidos: HUD cap128, blend replay CPU, flush BlendReal,
Z efetivo, atest replay, atlas hash inteiro, refresh
coalesce. Contador `rt54res_win=depth/fill/uv/order/
heldage12/crop4` por janela + proteções rt53.

## Gate

`tools/check_rt54_log.py`: identificador obrigatório,
rejeita labels rt53 e anteriores, proteções rt53/rt52,
janela com blend exige rt54res depth/fill/uv >0 e order
flush>=cross. Log rt53 real rejeitado nomeado; sintético
(rt53 relabelado + rt54res injetado) OK.

## Leitura

Mesma cena/clocks da rt53, menu start + cenário/HUD que
piscam preto, log completo + gravação. Preto menor/sumido
= alguma das 1–7 participava (combinada não separa qual).
Igual/pior = resíduo fora deste mapa; próximo mapa novo.
Custo declarado: ordem total e held mais longo podem
custar pacing/congelar mais — pacing no log decide junto.

## Missão 2/quit — causas numeradas (janela 23/12→rt30)

Watchdog thread MORTO na rt52m (travou igual). Restantes:
1. **Log completo/fflush SD por linha** (rt22): Info agora
   bufferizado 250 ms, Warn/Error imediato+fsync.
2. **Stage fsync 1 s** (rt28): stage sem fsync, período 5 s.
3. **Watchdog tick 250 ms** disputando fila: tick 1 s.
4. **IPU native** (24/12): OFF por padrão
   (`URBAN_MOVIE_NATIVE=1` religa).
5. **Áudio** (25/12): só instrumentação entrou; callback
   nunca registrado nos logs (sdCb=0) — sem ataque, nomeado.
Leitura: missão 2 carrega (cd_max>240) ou quit completa =
alguma de 1–4 participava; igual = janela morta, foco
submit parado/AC9 do guest.

## Desempenho — o que come ms (log rt53, janela 30 presents)

Pacing médio mediano 73 ms/present (meta 33). Por janela:
busy ~1363 ms, seed ~92, readback ~260, merge ~192,
submit ~133, wait ~48, wall ~2500 ms.
1. **Vai-e-volta CPU↔GPU** seed+readback+merge ~544 ms/
   janela: ordem total rt54 revertida (protege ms), seed
   margem mantida; resíduo arquitetural declarado.
2. **Replay CPU blend** 1215 batches/janela: mantido
   (visual), custo declarado.
3. **Log fflush SD por linha**: bufferizado (item M1).
4. **Stage fsync + watchdog tick**: itens M2/M3.
5. **Submit encode/wait fence**: agregado 32 mantido
   (64 = histórico de crash rt10, não volta).
Gate pacing: comparar pacing_ms avg mesma cena/clocks
com rt53; melhora sem regressão visual = avanço, 33 ms
NÃO prometido nesta build.
