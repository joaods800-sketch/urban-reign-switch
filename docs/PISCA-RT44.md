# Pisca rt44 — HUD refresh inteiro, base rt43f 2fd33fa
Rt43f tela mesma coisa; mortos captura/recaptura/barrier/
fonte/held/materialize/alocador. Log rt43f: huddefer
696-2071/janela, hudpend ate 83, hudrestore=huddefer.
Causa residual testada: refresh HUD fatiado (32 rects,
1/8 frame) atualiza parte do HUD/menu por present e adia
o resto — parte velha alternando no held.
Mudanca unica: gpu_rt44_hud_refresh_full cap128 orcamento
frame inteiro no Held; ordem camadas/dirty/fence/atlas/
ABA/captura intocados. Gate check_rt44_log.py exige
huddefer_win=0 janela>=900, snapd=0, mat_fail=0, barrier>0.
Correcao NAO declarada; tela do Joao decide.
