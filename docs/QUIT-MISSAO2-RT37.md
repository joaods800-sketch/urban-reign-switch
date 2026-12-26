# Quit/missão2 observe rt37 — equipe separada, merge com pisca depois

Fatos: quit travou rt31/rt32/rt36 (João); missão 2 travou até com
GPU off rt33; flag real ABA=0 sem produtor, sdCb=0 (áudio morto).
AB9=127 é vizinho, não a flag.

Instrumentação (só observação, nenhum valor escrito):
- Produtor ABA amostrado por present: transições set/clear contadas,
  último set/clear com thread/pc/ra do thread rodando, campo
  `rt37aba(...)` no hang-diag. Leitura: sets parados + ABA=0 =
  produtor não executa; clear após set sem consumo = ordem/reset.
- Shutdown host: `[quit-rt37] QuitBegin→JoinBegin→JoinEnd→
  SwapchainShutdownBegin→present::shutdown→End→QuitEnd` em
  `ps2_runtime.cpp` run(). Se quit guest nunca chega ao host,
  ausência de QuitBegin + hang-diag nomeia espera guest, não join.
- Watchdog/held/HUD/atlas intocados.

Gate: `tools/check_quit_rt37_log.py` reprova log rt32 qtf8
(sem rt37aba) e passa sintético completo. Correção NÃO declarada;
merge com equipe pisca + revisão GPT pelo pai antes de entregar.
Build NRO não gerada nesta branch (worktree sem build/switch);
pai builda no merge.
