# rt46b refresh integral separado da classificacao HUD/cena

Base rt46 92e4b65 (cena no refresh do held, cap128/frame da
rt44; rt44 melhora absurda ~30% artefatos restam, rt45b sem
cap piorou na tela).

Bloqueio GPT rt46: a fatia integral incluia cena, mas o
chamador ainda passava fresh_px (HUD+cena) por
gpu_hud_skip_reason, gate antigo <=32 rects e fresh_px<=1/8
do frame. Cena grande fazia PxGate/RectGate e pulava o
refresh inteiro, retendo tudo -- a cena nunca refrescava
justamente quando era grande.

Correcao rt46b: gpu_rt46b_held_refresh separa as decisoes.
Classificacao HUD/cena (>1/16 do frame = cena) e so
telemetria dos rects aceitos (hud_rects/scene_rects);
aceitacao e integral: cap128 + orcamento do frame inteiro,
excedente deferred retido pelo chamador (recolocado no
acumulador, nunca descartado). fresh_px nao passa mais pelo
limite 1/8 nem pelo teto de 32 rects. rt46scene so conta
apos fence confirmada do refresh aplicado (antes contava na
selecao, provava intencao nao aplicacao) e ganha delta de
janela rt46scene_win no LOGFULL. Labels rt46b, barrier
GS-RT46B fragments.

Teste host: cena de 20,09% do frame aceita
(skip=None, scene_rects=1; contraste: gate antigo daria
PxGate), 140 rects -> 128 aceitos + 12 deferred retidos.
Golden D1195719.

Gate tools/check_rt46b_log.py: labels rt46b rejeitando rt46,
barrier janela >=900, snapd=0, mat_fail=0, view held>0 e
rt46scene_win>0 com hudrefresh_win>0 na MESMA janela
LOGFULL >=900. Defer contado (cap128), nao gate.
Leitura: cenario menor/sumido com gate OK = cena excluida/
pulada participava; igual/pior = hipotese morta, foco
alpha/Z/formato/escala. Correcao NAO declarada sem tela
do Joao, mesma cena/clocks da rt44.
