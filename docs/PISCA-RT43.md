# Pisca rt43 — captura disparada pelo swap do guest, base rt42d 06403eb

Joao rt42d: menu melhorou (nao some completo), pisca resta
com leve melhora. Log urban__58: combate 900-3570 draw~15/
complete~15 snapc subindo, stale0 na maioria; menu do
combate 3630-4200 draw30/complete0, snapc/newc=0,
agemax625, stale30/30, submits=0. DISPFB nunca transiciona
(disp0 log inteiro; disp=140/10 copia, frame=0/0, zbp210):
o swap do guest NAO e transicao de DISPFB, e a fase
completa (proxy ctx!=choice) nunca vem com o guest parado
no menu. Held expira (idade>6) e o Live parcial vai pra
tela 30/30 = menu piscando.

Experimento isolado (unica mudanca de logica vs rt42d):
gpu_rt43_recapture_ok — em desenho com held expirado
(Live), se vsync do guest avancou desde o snapshot,
DISPFB estavel e NENHUM GIF novo desde o snapshot
(content_seq igual: guest parou de desenhar, frame
completo parado), recaptura SnapshotLive e renova o held
em vez de mostrar Live expirado. Com GIF novo (combate
desenhando) nada muda: rt42 segue, captura so fase
completa, snapd=0, nunca parcial. GPU+direct ON,
HUD/atlas/ABA intocados, barrier Fragments mantida.
Labels rt43; contadores rt43=recap/liveexp/agewin e
rt43win2 delta por janela.

Gate tools/check_rt43_log.py por janela >=900 direct>0:
barrier>0, snapd=0; combate snapc+recap>0 e newc+recap>0;
congelada (draw>0 snapc=0) recap>0 e liveexp=0; agewin>12
sem recap reprova nomeado; LOGFULL mat fail=0 view held>0.
Sinteticos saudavel OK, congelada sem recap FAIL nomeado,
log rt42d do Joao FAIL nomeado (labels).

Leitura (tela Joao mesma cena/clocks decide):
- Menu estavel/pisca menor = Live expirado participava.
- Igual/pior = hipotese morta; foco desenho GPU residual.
Correcao NAO declarada sem tela.

Provas: host test_gpu_sink_plan OK (teste rt43 novo),
golden D1195719. Build/snapshot: ver commit.
