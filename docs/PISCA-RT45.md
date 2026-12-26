# Pisca rt45 — HUD refresh sem cap, base rt44 d9318f0
Rt44 tela Joao: melhora absurda, restam ~30% artefatos,
menu pause quase nao buga, cenario buga menor.
Log rt44: huddefer_win 18-257 combate (cap128/orcamento
frame ainda adiava), gate rt44 FALHOU nomeado.
Mudanca unica: gpu_rt45_hud_refresh_all sem cap e sem
orcamento, deferred sempre 0; skip rect>32/px>1-8 sai;
copia RT->staging->held chunkada (staging/cmdbuf, fence
por chunk), todos os rects no mesmo present.
Ordem camadas/dirty/atlas/ABA/captura intocados.
Gate check_rt45_log.py: huddefer_win=0 TODA janela
LOGFULL>=900, snapd=0, mat_fail=0, barrier>0, labels rt45.
Correcao NAO declarada; tela do Joao decide.
