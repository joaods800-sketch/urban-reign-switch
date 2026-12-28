# Rt56 — tudo numa build (base rt54)

Base rt54 (`cf05915`), não rt55: rt54 pisca melhorou,
pacing med73/max114; rt55 vídeos camada inteira menu/cenário
some/volta, pacing med128/max164, gate OK. Log rt55 combate
draw30/complete0/stale30/liveexp30: held expirava idade>12 e
Live parcial ia pra tela 30/30 = quadro incompleto exibido.
Identificador `id=rt56-tudo-combinada`. Correção NÃO declarada.

## Pisca numerado
1. Held mesma chave nunca expira em desenho (idade só
   telemetria); renova no próximo snapshot completo.
2. Live parcial em desenho bloqueado (`gpu_rt56_block_partial`):
   sem held/chave errada cai fallback materialize+scanout CPU.
3. Snapshot só fase completa/recapture protegido (mantido).
4. HUD refresh cap128, blend/atest replay, flush ordenado,
   bias128+slope, fill1/16, crop4 (mantidos rt54).
Risco nomeado: cena held pode congelar se completo nunca vem;
HUD segue refresh; contador `rt56part_win=held/blocked/live`,
gate exige live=0 e held>0 em janela ≥900.

## Missão 2/quit numerado (mantido rt54, sem escrita em ABA)
1. Log Info bufferizado 250ms, Warn/Error imediato+fsync.
2. Stage sem fsync 5s, watchdog tick 1s (watchdog morto rt52m).
3. IPU native OFF padrão. Áudio só instrumentação, sdCb=0.
Restantes se hang igual: interrupção GS perdida, fila
SIGNAL/FINISH, GifArbiter, GIFtag, VIF FLUSH, DMA CALL, IOP, CD.

## Ms numerado (meta 33, não prometido)
1. Base rt54 reverte custo rt55 (DATE replay/region/subrect).
2. Held em desenho sem flush do parcial nem materialize.
3. Vai-e-volta seed/readback/merge arquitetural mantido.
Gate pacing mesma cena/clocks vs rt54 med73/max114.

## Gate
`tools/check_rt56_log.py`: identificador, rejeita rt55/rt54 e
anteriores, proteções rt54, `rt56part_win` live=0 held>0,
pacing presente. Log rt55 real rejeitado nomeado.
