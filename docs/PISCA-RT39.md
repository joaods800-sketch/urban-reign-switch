# Pisca rt39 — fonte unica SnapshotLive, GPU+direct ON

Joao rt38: ainda piscando, quit travando. Gate rt38
FALHOU sem GS-RT38 barrier_blit, rt38trans_mode=194.

Investigacao barrier: log so a cada 900 barrierPresents
e direct cum=679 no log do Joao (presents=1560) — limiar
nunca atingido. Barrier provavelmente executou a cada
blit direct (force38 incondicional no codigo), mas o log
NAO prova nem nega: gate falhou por desenho do log, nao
por ausencia provada. rt39 loga GS-RT39 barrier_blit na
1a e a cada 300 p/ provar execucao.

Transicoes rt38: mode194/key0/cand191 — alternancia
Held/Snapshot na MESMA chave fbp/fbw/psm. Fonte unica
estavel fecha a prova: sempre SnapshotLive (copia
RT->held, exibe held rt36), eliminando alternancia de
fonte. Confundidor declarado: em fase de desenho o
snapshot copia RT parcial (snapblack rejeita preto).
HUD/atlas intocados. Quit segue separado (guest).

Gate tools/check_rt39_log.py: labels rt39 + barrier,
janela>=900, direct>0, rt39mat>0 fail=0, view held>0,
rt39trans mode=0 (fonte unica), snaplive<=2, sem morte.
Reprova log rt38 do Joao nomeado.

Leitura (tela Joao mesma cena/clocks decide):
- Sumir/menor = alternancia de fonte participava.
- Igual/pior = fonte unica absolvida; parcial/snapshot
  ou desenho residual.
Correcao NAO declarada sem tela.

Provas: host test_gpu_sink_plan ASan/UBSan OK (teste
rt39 novo), golden D1195719. Sync recomp OK/check.
Build so build/switch: 3 TUs -Wformat -Werror=format
(format-truncation preexistente warning), archive,
relink libdeko3d nao-debug, elf2nro --nacp rc0,
strings GS-PRESENT/GS-LOGFULL rt39=1/1, GS-RT39
barrier_blit=1, GS-PRESENT rt38=0.
NRO 90730552 B sha256
74c3f91ad352f975ee213521011eb7571ab295b8c8f815fdc31e5b66ff4d7bc4
NAO entregue; revisao GPT pai.
