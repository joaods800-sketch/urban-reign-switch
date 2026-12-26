# Pisca rt45b — chunks HUD com tetos provados, base rt45 c74c463
Rt44 tela Joao: melhora absurda, restam ~30% artefatos.
Rt45: refresh sem cap, copia chunkada <=512 rects/chunk.
GPT bloqueou: 512 rects nao prova caber no cmdbuf e
gate so exigia hudrefresh>0 em alguma janela.
Mudanca unica: chunk <=128 rects E cmd estimado
(2 copies/rect) <=192KB do slot de 256KB E staging px;
ordem dos rects preservada (fatias contiguas).
Pior caso provado em teste host: 256 areas maximas
1024x512 -> 256 chunks de 1 rect, cmd 8704B cada;
256 rects pequenos -> 2 chunks de 128, command list
estimada 73728B <=192KB.
Telemetria rt45bchunk(_win)=chunk_count/cmd_bytes_max/
wait_us_max/fence_fail no stats e no LOGFULL (janela).
Gate check_rt45b_log.py: huddefer_win=0 TODA janela,
hudpend>0 => hudrefresh_win>0 na mesma janela,
fence_fail=0, cmd_bytes_max<=192KB, snapd=0,
mat_fail=0, barrier>0, labels rt45b.
Atlas/ABA/HUD/VRAM unica/ordem intocados.
Correcao NAO declarada; tela do Joao decide.
