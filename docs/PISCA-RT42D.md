# Pisca rt42d — gate por janela, base rt42c a813dca

So gate/instrumentacao, sem atlas HUD barrier ABA e sem
logica de apresentacao nova. Labels rt42d. GS-PRESENT ganha
rt42dwin=disp/swap/corr/snapc/snapd/newc (delta da janela
de 30 presents dos contadores rt42dswap cumulativos).

Gate tools/check_rt42d_log.py, por janela presents>=900
direct_win>0:
- barrier_blit_count>0, agemax<=12, snapd janela=0;
- combate (rt23 draw>0): disp/swap/corr/snapc/newc >0 na
  janela, newc novo na janela; draw>0 com newc=0 reprova
  nomeado;
- menu (draw=0, key delta=0) e transicao (draw=0, key
  delta>0) contados a parte, sem exigir newc; barrier,
  agemax e snapd valem igual;
- toda GS-LOGFULL rt42dmat fail=0, mat>0, view held>0,
  sem morte; exige ao menos uma janela de combate.
Sinteticos: saudavel OK (combate+menu), combate newc=0
FAIL nomeado, log rt41 do Joao FAIL nomeado.
Correcao NAO declarada sem tela do Joao.
