# Pisca rt47 — alpha/blend camada transparente, base rt44 d9318f0
Rt44 melhor tela (~30% artefatos restam, menu pause quase
nao buga); rt45b sem cap piorou, rt46b cena refresh piorou.
Causa testada: blend real GPU dual-source (premul shader +
fator Src1Alpha, C=As ate 255/128) em camada transparente.
Mudanca unica: gpu_rt47_blend_refuse — batch ABE
nao-identidade recusa BlendReal contado
(rt47blend=refused/refused_segs/drawn) e replay CPU
bit-exato; identidade/sem ABE segue GPU, refresh HUD
cap128 da rt44 intacto, atlas/ABA/captura/ordem intocados.
Gate check_rt47_log.py: refused>0 e drawn=0 toda
LOGFULL>=900, barrier>0, snapd=0, mat_fail=0.
Artefato menor/sumido = blend GPU participava; igual/pior
= alpha morto, foco Z/formato/escala. Correcao NAO
declarada; tela do Joao decide.
