# Rt56b — held expiração limitada (base rt56, GPT)

Base rt56 (`f0af986`): held sem expiração + Live parcial
bloqueado. GPT exigiu limite: held mesma chave vale até
`max_age_presents` (default 90, configurável sem rebuild
via `URBAN_HELD_MAX_AGE`, clamp 12..600). Expirado/sem
held/chave errada em desenho = Live bloqueado, nunca
exibido; cai fallback materialize+scanout CPU.
Renovação só snapshot completo aceito (`note_snapshot`,
contador `renew_complete`) ou recaptura protegida existente.
Identificador `id=rt56b-held-bounded`. Correção NÃO declarada.

Contadores `rt56bpart_win=held/blocked/live/cpu_attempt/
cpu_ok/cpu_fail/renew_complete/max_age` por janela:
attempt no bloqueio, ok no retorno do fallback CPU
(cache ou scanout), fail se frame vazio/tamanho errado.

Gate `tools/check_rt56b_log.py`: proteções rt56 + janela
≥900 held>0, blocked>0, live=0, cpu_fallback_ok>0,
max_age no clamp, ok+fail<=attempt, labels rt56b
rejeitando rt56 e anteriores. Pacing mesma cena/clocks.
