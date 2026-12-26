# Missão 2/quit rt52m — bisect 23/12, watchdog thread off

Ordem João 26/12/2026: analisar a versão em que a missão 2 rodava
e o que mudou. Base rt49 (pisca intacto, menu start 99%).

## Fatos

- Build que carregou: `a23a3f6e` 23/12/2026, log
  `urban__3__0_3vng.log`, cd_max=267, missão 2 carregou.
- Primeira falha registrada: rt30 25/12, log `z5ml`, cd_max=202,
  carga parou com 2 arquivos de fase, ABA=0 sem produtor,
  AC9=0, AB9=127, quit mesma assinatura, nunca chega ao host.
- Nenhum log rt24–rt29 chegou à missão 2: janela do bisect é
  23/12 (a23a3f6e) → rt30.
- rt33 sink GPU OFF também travou na missão 2: sink/direct não
  são causa única.
- Mudanças na janela fora do desenho: watchdog acquire rt24,
  detach/TLS rt24c–rt25, watchdog independente rt27b (thread
  nova: try_lock na fila a cada 250 ms, log, stage fsync 1 s
  rt28), log completo rt22, IPU native 24/12, áudio 25/12.
- Log rt33: `queue_lock_contention held_ms~250` repetido —
  a thread watchdog disputa a fila do GS durante o jogo.
- a23a3f6e não tinha thread watchdog nenhuma.

## Candidato nomeado (hipótese, não provada)

Thread watchdog rt27b (+ stage fsync rt28 dentro dela) muda o
timing da transição quit/loading onde o guest para de submeter
GIF. Quit sem CD/IPU envolvidos aponta pra algo comum às duas
transições; watchdog é comum, IPU/CD não.

## Experimento isolado

Base rt49, única mudança: não iniciar `m_watchdog`
(`gs_threaded_backend.cpp`), label
`GS-RT52M watchdog_thread=off`. HUD/blend/ordem/Z/atlas/ABA/
captura intocados. Cobertura de crash silencioso perdida e
nomeada — diagnóstico, não promover sem tela.

Gate `tools/check_rt52m_missao2_log.py`: label presente, zero
heartbeat/contention, e (cd_max>240 + dma/gif avançando +
stale30<5) ou QuitEnd. Log z5ml e rt33 rejeitados nomeados.

Leitura: missão 2 carrega ou quit completa = watchdog
participava; igual = candidato morto, próximo da janela
(log completo/fsync, IPU, áudio).
