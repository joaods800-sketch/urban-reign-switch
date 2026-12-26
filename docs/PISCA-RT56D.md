# Rt56d — gate CPU ok sem cache (base rt56c, GPT)

Base rt56c (`d6362c9`): prova do fallback CPU, mas o gate
aceitava `ok+cache>0` — cache podia substituir o `cpu_ok`
materializado. GPT exigiu fechar. Identificador
`id=rt56d-cpu-ok-no-cache`. Correção NÃO declarada.

- Labels rt56c → rt56d (present/logfull/barrier/contadores),
  identificador novo no log; gate rejeita labels rt56c.
- Helper `gpu_rt56d_cpu_window_ok`: janela de prova
  `blocked>0`, `attempt>=blocked`,
  `attempt==ok+cache+fail`, `cpu_ok>0`, `fail=0`, `live=0`.
  Cache nunca substitui `cpu_ok`.
- Gate `tools/check_rt56d_log.py`: `blocked>0` no conjunto
  e, em toda janela ≥900 com `blocked>0`, `attempt>=blocked`,
  `attempt==ok+cache+fail`, `cpu_ok>0` na mesma janela,
  `fail=0`, `live=0`; proteções rt56c mantidas.
- Teste host: janela só cache
  (`blocked10/attempt10/ok0/cache10/fail0/live0`) reprova;
  `ok1/cache9` passa. Sintético do gate: saudável OK,
  só cache FALHOU nomeado.
