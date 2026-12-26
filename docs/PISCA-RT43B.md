# Pisca rt43b — recap_attempt × recap_ok, base rt43 d7d355d

Bloqueio GPT: na rt43 o contador de recaptura subia na
decisão, antes de a captura confirmar. Tentativa recusada
(snapshot preto/inválido, falha de materialização) contava
como recaptura no gate.

Mudança (só contadores/labels/gate, lógica rt43 intacta,
HUD/atlas/ABA intocados):
- `recap_attempt`: decisão de recapturar (vsync guest,
  DISPFB estável, sem GIF novo, held expirado mesma chave).
- `recap_ok`: só depois de present confirmado (cb_ok) com
  `snap_state27==1` e `note_snapshot` renovando o held
  (`gpu_rt43b_recap_ok` puro em gpu_sink_plan.hpp).
- Labels rt43b; log `rt43b=recap_attempt/recap_ok/liveexp/
  agewin` + `rt43bwin2` delta por janela.

Gate tools/check_rt43b_log.py por janela >=900 direct>0:
barrier>0, snapd=0; combate snapc+recap_ok>0 e
newc+recap_ok>0; congelada (draw>0 snapc=0) recap_ok>0 e
liveexp=0 (attempt sem ok reprova nomeado como recusada);
agewin>12 sem recap_ok reprova; cumulativo ok<=attempt;
LOGFULL mat_fail=0, mat>0, view held>0, sem morte.
Sintéticos: saudável OK; attempt30/ok0 FAIL nomeado;
mat fail3 FAIL; snapd2 FAIL; log rt42d do João FAIL.

Host: test_gpu_sink_plan cobre recusada (snap 2/0, cb
falho, snapshot comum) e held renovado só via
note_snapshot pós snap==1 (recusada não renova).

Correção NÃO declarada; tela do João decide. Leitura:
menu do combate estável + congelada recap_ok>0 liveexp=0
= Live expirado participava; igual/pior = hipótese morta.
