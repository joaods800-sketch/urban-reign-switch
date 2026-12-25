# Bisect do pisca — primeira versão com relato × anterior

Ordem de João (25/12/2026): olhar a primeira versão em que o piscar
apareceu na tela e a versão anterior; o que mudou é, logicamente, o
candidato causal.

## Linha do tempo dos vereditos (fato)

| Versão | Veredito de tela registrado |
|---|---|
| rt11 | "Menos bugs, mas ainda existem" (cutscene/combate) — sem relato de piscar |
| rt12c–rt16b | logs analisados, nenhum relato de piscar registrado |
| **rt17** | **"A textura ta piscando, ficando bugado" — primeiro relato** |
| rt18b | "Ainda piscando" |
| rt19 | cenário sumindo/voltando em camadas |
| rt20d–rt22 | pisca persiste |
| rt23c | pisca quase sumiu; HUD de dano esquisito; travou |
| rt26–rt32 | HUD/cenário/áreas piscando, mesma coisa |

Ressalva: ausência de relato em rt12–rt16b não prova ausência do
pisca; prova só que não foi relatado. rt16 foi uma pilha grande
(atlas 2048, subtract exato, merge/seed pares, feedback por plano).

## O que mudou rt16b → rt17 (fato, commit be7eb01)

Só dois arquivos de código:

1. `src/gs/gpu_sink_plan.hpp` — alocador do atlas trocado:
   shelf/free-slot com teto de split 32px → **guillotine/free-rect
   best-fit** (`GpuTexAtlasT::alloc`, `split_rest`, `alloc_evict`,
   `alloc_evict_multi`, `empty`). `alloc_evict` passou a liberar a
   vítima, coalescer e realocar por best-fit em vez de reusar o slot
   da vítima na origem.
2. `src/platform/deko3d_sink.cpp` — só telemetria: timers
   `rt17_us`, histograma small, censo de imagens. Nenhuma mudança de
   desenho, present, HUD ou fallback.

## Candidato causal nomeado (hipótese)

`GpuTexAtlasT::alloc_evict`/`alloc` guillotine: com best-fit, textura
nova pode ocupar área liberada/coalescida diferente da origem da
vítima, e o multi-evict destrutivo medido no log rt17 (evict 9,3/p,
retry 1,7/p, 4,03 vítimas/retry com 51% livre fragmentado) expulsava
textura viva do working set, que caía e re-subia — textura piscando.

Contra-evidência registrada: correções de atlas rt18/rt18b/rt21c e
atlas 4096 com reupload=0 na rt22 **não** apagaram o pisca. Logo o
guillotine pode ter sido o gatilho que expôs o sintoma, mas não é
causa única provada do pisca atual (held/snapshot/HUD seguem abertos).

## Experimento de reversão isolada (proposto, não executado)

Uma mudança só: flag de diagnóstico que volta o alocador do atlas ao
comportamento shelf/free-slot pré-rt17, sem tocar held/HUD/present.
Mesma cena/clocks da rt32, gate: evict/retry/reupload + stale/
snapblack + veredito de tela. Se o pisca cair com shelf e voltar com
guillotine, candidato vira causa; se ficar igual, hipótese morre e o
foco segue held/snapshot. Nada declarado sem tela de João.
