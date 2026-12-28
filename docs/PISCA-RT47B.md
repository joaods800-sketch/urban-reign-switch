# Pisca rt47b — gate janela blend, base rt47 9a86c88
Rt47 recusava blend real p/ replay CPU mas o gate lia
cumulativo: recusa numa janela e replay noutra passava.
Rt47b so instrumentacao/gate, logica rt47 e protecoes
rt44 intactas (refresh HUD cap128, barrier Fragments,
snapd=0, mat_fail=0, huddefer contado nao gate).
Novo: rt47bblend_win=refused/segs/replay_ok/replay_fail/
drawn deltas da janela no LOGFULL; core reporta desfecho
do replay CPU do batch blend recusado ao sink
(note_rt47b_blend_replay, virtual append-only; ok=todas
prims replayadas). Gate check_rt47b_log.py: toda
LOGFULL>=900 refused_win>0, segs_win>=refused_win,
replay_ok_win>=refused_win, replay_fail_win=0,
drawn_win=0, cumulativo drawn=0, labels rt47b.
Artefato menor/sumido = blend GPU participava; igual/
pior = alpha morto, foco Z/formato/escala. Correcao
NAO declarada; tela do Joao decide.
Rebuild limpo completo (vtable nova): sync OK, 90 TUs
(74 archive + 16 main) -Wformat -Werror=format rc0,
archive fresco 74, relink libdeko3d nao-debug, elf2nro
rc0, strings rt47b/rt47bblend_win presentes. Hash mudou:
b7d1e487 (parcial 5 TUs) -> 38be54a88a96280ac931791612efa572d40f3a544782491c94003470a53f2228,
90951736 B. NAO entregue; revisao pai/GPT decide.
