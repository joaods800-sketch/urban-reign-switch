# Pisca rt42 — captura no swap do guest, GPU+direct ON

Joao rt41: pisca continua. Mortos: guillotine, held-view,
materialize, fonte unica, barrier Full/Fragments.
rt33 GPU off sumiu, rt35 direct off melhorou.

Ideia Freekstyle NX (GPL, so ideia, relatorio 26/12):
capturavam VRAM a cada vsync, as vezes a meio desenho;
captura passou ao swap de buffers do guest.

Evidencia no log rt41 do Joao: janelas de combate
rt23=draw30/complete0, snapblack_win=30, snap=0 — todo
present em fase de desenho e todo snapshot preto rejeitado.
Ou seja: desde rt39 (fonte unica) capturamos a meio
desenho todo present; o held exibido e velho e, expirado
o teto snapblack, alterna com o RT parcial = pisca.

Experimento isolado (unica mudanca de logica vs rt41):
gpu_rt42_capture_mode — SnapshotLive SO na fase completa
(swap do guest: DISPFB ja aponta frame pronto); em
desenho, gate decide Held/Live sem capturar parcial.
HUD/atlas intocados, barrier Fragments rt41 mantida,
materialize rt37 mantido. Labels rt42.

Gate tools/check_rt42_log.py: labels rt42, barrier
Fragments provada por janela >=900, mat fail=0,
view held>0, sem morte. Alternancia Held/Snapshot
esperada e nao gateia. Reprova log rt41 nomeado.

Leitura (tela Joao mesma cena/clocks decide):
- Sumir/menor = captura a meio desenho participava.
- Igual/pior = hipotese morta; foco volta desenho GPU
  residual / HUD pendente.
Correcao NAO declarada sem tela.

Provas: host test_gpu_sink_plan OK (teste rt42 novo),
golden D1195719. Sync recomp OK/check OK. Build so
build/switch: 5 TUs -Wformat -Werror=format rc0, archive
74 objetos, relink libdeko3d nao-debug, elf2nro rc0.
Strings GS-PRESENT rt42=1, rt41=0, GS-RT42 barrier=1.
NRO 90951736 B sha256
349031dcd32826c1f250aab946f14d8ccddb11ff5d9aef0b2b68b079e077ecf0
NAO entregue; revisao GPT pai.

## rt42b gate GPT (so instrumentacao/gate)
Prova captura swap real: rt42bswap=disp/swap/snapc/snapd/
new/agemax no GS-PRESENT rt42b. disp=transicoes DISPFB,
swap=drawing->complete, snapc=SnapshotLive fase completa,
snapd=SnapshotLive em desenho (gate exige 0), new=capturas
novas confirmadas, agemax=idade maxima held (presents).
Gate check_rt42b_log.py exige swap>0 snapc>0 snapd=0 new>0
+ barrier/mat/view rt42. Sem atlas/HUD/barrier/ABA.
