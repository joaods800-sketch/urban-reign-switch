# rt46 cena residual no refresh do held

Base rt44 d9318f0 (melhora absurda, ~30% artefatos restam,
menu pause quase nao buga, cenario ainda buga menor).
rt45b sem cap piorou na tela (gate OK huddefer0): cap128/
orcamento frame da rt44 mantido, nao voltar sem cap.

Achado: rects grandes de cena eram excluidos do refresh
do held pelo filtro HUD (hudscene2302 acumulado no log
rt44); held exibido com cena velha alternando = assinatura
do residuo de cenario. Mudanca unica: refresh usa
fresh_all (HUD+cena) via gpu_rt46_held_refresh_scene,
cap128/frame, contador rt46scene=rects/px no LOGFULL.
Atlas/ABA/captura/barrier/ordem intocados.

Gate tools/check_rt46_log.py: labels rt46, barrier janela
>=900, snapd=0, mat_fail=0, hudrefresh>0, rt46scene>0,
view held>0, sem morte. Defer contado (cap), nao gate.
Leitura: cenario menor/sumido = cena excluida participava;
igual/pior = hipotese morta, foco alpha/Z/formato/escala.
Correcao NAO declarada sem tela do Joao.
