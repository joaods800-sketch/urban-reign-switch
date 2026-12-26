# Pisca rt43d — gatilho menu sem desenho, base rt43c ed3dfa1

Bloqueio GPT: recaptura só disparava com held expirado
(Live parcial já na tela) e o gate não provava o menu
congelado em si; disp/swap/corr eram parseados sem
validação (contrato morto).

Mudança (HUD/atlas/ABA intocados, proteções mantidas):
- Gatilho menu sem desenho do guest
  (`gpu_rt43d_menu_recapture_ok`): drawing_phase, gate
  Held idade>=4 (antes do teto 6) ou Live, held mesma
  chave, nenhum GIF novo desde o snapshot, vsync guest
  avançou, DISPFB estável. Recaptura renova o held antes
  de expirar. Com GIF novo (combate) nada muda: captura
  só fase completa, snapd=0, nunca parcial.
- `menu_recap_attempt/menu_recap_ok` cumulativo + delta
  por janela; ok só pós snap_state27==1 + note_snapshot
  (captura aceita, held renovado). Attempt geral segue.
- disp/swap/corr fora do contrato do gate (DISPFB nunca
  transiciona no combate, log rt42d disp0; exigir seria
  impossível): telemetria cumulativa apenas, removidos
  do campo de janela.
- Labels rt43d. Gate tools/check_rt43d_log.py: janela
  >=900 direct>0 attempt<=ok e menu_attempt<=menu_ok,
  barrier>0, snapd=0, combate snapc/newc+recap_ok>0
  liveexp=0; menu congelado (draw>0 snapc=0)
  menu_attempt>0 menu_ok>0 attempt==ok liveexp=0;
  agewin>12 sem menu_ok reprova; exige >=1 janela menu
  congelado; LOGFULL mat_fail=0 mat>0 view held>0.

Sintéticos: menu saudável attempt5/ok5 OK; attempt5/ok1
FAIL nomeado (4 recusadas); attempt0 FAIL nomeado
(gatilho não disparou); log rt42d do João FAIL labels.
Host test_gpu_sink_plan OK, golden D1195719.

Correção NÃO declarada; tela do João decide. Leitura:
menu estável + menu_attempt=menu_ok>0 liveexp=0 = Live
expirado participava; igual/pior = hipótese morta.
