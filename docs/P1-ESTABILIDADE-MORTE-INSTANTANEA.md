# P1 Estabilidade — morte instantânea (25/12/2026, sem veredito do João)
Ordem: executar até onde a evidência permite. Fidelidade/estabilidade
antes de desempenho. Nada aqui declara correção sem prova; tela do
João é a validação final, pendente. HUD vida intocado; watchdog/
anti-thrash/held/fallback não enfraquecidos; nada GPL copiado/linkado.

## FATO (logs w1g6 rt26, 390v rt27b, dg6p rt28b, 4ooz rt29; clocks 1581/460)
- w1g6 para em 73,3s e 390v em 84,0s, combate, fila GS 8/8, sem
  nenhuma linha CRASH/exception/bad_alloc/terminate/abort nos 4 logs
  (contagem 0). Última linha é trace EE (w1g6) / heartbeat (390v).
- dg6p (185s) e 4ooz (161s) não crasharam na sessão registrada;
  dg6p degrada tarde (pacing 156–176ms, victimhot, huddrop ~11k),
  4ooz termina em cena parada (20ms, fila 0/8).
- stage.txt dg6p: worker_stage=12, present_stage=3, pending=8/8,
  stage_write_max_ms=41. stage.txt rt29: worker 0, present 3,
  pending 0, stage_write_max_ms=32. Ou seja: fsync do stage custa
  até 41ms na thread watchdog (a cada 1s) — fato medido, não causa
  de morte provada.
- mem_mb=3186/3189 constante desde o boot nos logs: é reserva, não
  prova de OOM (não cresce até a morte).

## Auditoria de caminhos (código no repo)
- Catch-all: worker (try WorkerLoop + catch por chunk com
  bad_alloc/length nomeados e declare-dead após >8), watchdog
  (try WatchdogLoop), present/presentImageView/presentDeko3d/
  acquire (catch-all nomeado). Exceção C++ nesses caminhos NÃO mata
  em silêncio — e nenhum log traz exceção. Logo a morte não veio
  por exceção capturável nesses pontos [FATO de código+log].
- Bounds: seed/tex upload/present memcpy conferidos com kill
  contado (rt26 bounds, width/height ≤1280x720, tex staging
  overflow nomeado). bounds=0 nos logs.
- OOM/quarentena: quarentena com teto 64 chunks; tex_cache teto
  128 entradas/4Mpx; fila 8 chunks. Sem crescimento sem teto
  encontrado no subset. bad_alloc repetido declara morto nomeado.
- Thread terminate: detach proibido e ausente (ENOSYS libnx,
  rt26); acquire via pthread_create sem detach/join. Destrutor faz
  join watchdog→worker: se worker preso em Execute, shutdown trava
  (auditoria #4, aberto) — é hang de saída, não a morte em combate.
- GPU fault: fence waits todos com timeout; queue error state
  nomeado e marca fila morta com fallback. dkQueueAcquireImage sem
  timeout é residual declarado, mitigado por fence prévio.
- fsync/stage: stage 1s com fsync (máx 41ms medido), crash line
  open/write/fsync, log Error/Warn com fsync. Info só fflush.
- TLS: invariante rt24c documentado no código — "primeira linha é
  o init de TLS, igual a TODAS as outras threads worker do projeto;
  TPIDR_EL0 nasce 0 e o primeiro acesso thread_local é data abort
  silencioso". Worker GS e acquire inicializam. **WatchdogLoop era
  a única thread worker sem initWorkerThreadTls** [FATO, provado
  por tools/check_thread_tls.py rc=1 antes da correção], apesar de
  chamar sleep_for/steady_clock/snprintf/log::write/writeStageFile
  (std::string+open+fsync) a cada 250ms/1s.

## HIPÓTESE isolada (não provada)
Watchdog sem bloco TLS: caminho raro que toque thread_local/errno
(malloc da string do stage, fsync falhando, fprintf) = data abort
silencioso, processo morto sem linha — assinatura exata de
w1g6/390v. Contra: watchdog sobreviveu 185s no dg6p logando
contenção, então os caminhos comuns não faultam; se std::thread do
libnx já inicializa TPIDR, o init extra é no-op equivalente ao do
worker (mesma criação). Hipótese reproduzível só no Switch.

## Alteração isolada aplicada
initWorkerThreadTls() como primeira linha do WatchdogLoop
(espelho do WorkerLoop), + tools/check_thread_tls.py como teste de
regressão do invariante (rc=1 antes, rc=0 depois). Nenhum outro
comportamento muda; watchdog/anti-thrash/held/fallback intactos.
**Não declarado correção do crash.** Integração: manter (risco
baixo, invariante do próprio projeto); prova de causa exige
sessões longas de combate na tela do João sem morte instantânea.

## DESCONHECIDO / bloqueios nomeados
1. `ps2_switch_tls.h` e o runtime completo (EE/VU/GIF/IOP/main,
   handler de crash, flags reais de compilação do NRO do jogo) não
   estão no repo: não dá para auditar catch/TLS/stack dessas
   threads nem confirmar se o sink do jogo compila com exceções
   (o script de prova usa -fno-exceptions; se o NRO também usar,
   bad_alloc dentro do sink vira terminate fora do catch do
   worker — verificar nas flags reais antes da próxima build).
2. Sem crash report do Atmosphere nem stage.txt das sessões que
   morreram (w1g6/390v são pré-stage): ponto exato da morte
   desconhecido. Próxima morte: coletar stage.txt + crash report.
3. Stack das threads std::thread (worker/watchdog) sem tamanho
   explícito no repo (acquire usa 1MB explícito): overflow de
   stack em caminho fundo de combate segue hipótese não testada;
   não mexido sem evidência (mudança de criação de thread é
   invasiva e o padrão atual já provou boot/combate).
4. Destrutor join em worker preso: aberto, sem reprodução host.

## Classificação da auditoria desta etapa
APROVADO COM RESSALVAS (correção de invariante provada por teste
estático; causa da morte NÃO provada; estabilidade em combate
segue BLOQUEADO até sessão longa na tela do João).
