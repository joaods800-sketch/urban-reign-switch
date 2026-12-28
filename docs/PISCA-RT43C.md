# Pisca rt43c — attempt_win × ok_win por janela, base rt43b 8bc0f0b

Bloqueio GPT: a rt43b separou recap_attempt (decisão) de
recap_ok (só pós snap_state27==1 + note_snapshot, held
renovado), mas janela attempt30/ok1 passava no gate —
29 recapturas recusadas (snapshot preto/inválido, falha de
materialização) mascaradas por 1 ok. Provado com sintético:
check_rt43b_log.py aprova attempt30/ok1.

Mudança (só labels/gate, lógica rt43/rt43b intacta,
HUD/atlas/ABA intocados):
- Labels rt43c (GS-PRESENT/GS-LOGFULL/GS-RT43C barrier
  Fragments); função renomeada gpu_rt43c_recap_ok.
- Gate tools/check_rt43c_log.py: por janela >=900
  direct>0, attempt_win>ok_win reprova nomeado
  (qualquer draw, menu incluso); barrier>0, snapd=0;
  combate snapc+recap_ok>0, newc+recap_ok>0, liveexp=0;
  congelada (draw>0 snapc=0) recap_ok>0; agewin>12 sem
  recap_ok reprova; cumulativo ok<=attempt; LOGFULL
  mat_fail=0, mat>0, view held>0, sem morte; labels
  rt43/rt43b rejeitados.

Sintéticos: saudável (attempt1/ok1 congelada) OK;
attempt30/ok1 FAIL nomeado (29 recusadas); snapd2 FAIL;
mat fail3 FAIL; liveexp5 FAIL; barrier0 FAIL;
label rt43b FAIL.

Correção NÃO declarada; tela do João decide. Leitura:
menu do combate estável + congelada recap_ok>0
attempt_win=ok_win liveexp=0 = Live expirado
participava; igual/pior = hipótese morta.
