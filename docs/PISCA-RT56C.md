# Rt56c — prova do fallback CPU (base rt56b, GPT)

Base rt56b (`a77bf08`): held expiração limitada 90
configurável, Live parcial bloqueado. GPT exigiu prova
fechada do fallback. Identificador
`id=rt56c-cpu-fallback-proof`. Correção NÃO declarada.

- `cpu_attempt` nasce no bloqueio do Live, antes de
  qualquer prepare/direct, e resolve no mesmo present.
- `cpu_ok` só materialização+scanout CPU entregando frame
  válido (`gpu_rt56c_cpu_delivery_ok`: tamanho exato e
  pixels completos).
- Cache hit resolve a tentativa em contador separado
  `cpu_cache`, nunca `cpu_ok`; cache vazio/inválido cai
  em `cpu_fail`.
- `cpu_fail` = frame vazio/tamanho errado na entrega CPU.
- Gate `tools/check_rt56c_log.py`: por janela ≥900,
  `attempt>=blocked`, `attempt==ok+cache+fail`,
  `fail=0`, `live=0`, blocked>0 exige tentativa e sucesso
  (ok+cache) na mesma janela; proteções rt56b mantidas,
  labels rt56b rejeitados.
- Teste host: expiração 90 sem snapshot novo (held até
  snap+90, Live bloqueado em 191/200/1000 sem renovar
  sozinho), entrega válida/inválida e janela CPU.
