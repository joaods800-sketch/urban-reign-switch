# Pisca rt48 — ordem camadas cena, base rt47b 52d7bd9
Joao testou rt47b: melhora consideravel, ainda pisca certas
areas. Log urban__3__1_xihn.log: gate rt47b falhou 1 janela
(900, blend_refused_win=0, menu); demais refused max 287,
replay_ok=refused, drawn=0. Base mantida: blend real replay
CPU (rt47) + HUD refresh cap128 (rt44). Mortos nao reabertos:
captura, barrier, fonte, held, materialize, alocador,
refresh sem cap, cena no refresh. Sem mexer HUD/atlas/ABA/
captura/blend replay.

## Investigacao ordem (fato)
- Batch core: prims divertidas acumulam por state_key;
  prim CPU flush CpuPrim com touch exato, xfer flush touch,
  copia diferida flush antes de tri/sprite desviado.
- Segmentos: runs CONSECUTIVOS de mesmo GpuSegState viram
  draws; dual-pass atest por prim, na ordem. Pend aggregate:
  pend_segs append e flush_aggregate desenha na ordem do
  pend; seed strips antes dos draws excluem subrects de
  segs anteriores do agregado. Textura/CLUT snapshot no add.
- Epochs: materialize_all mergeia dirty velho antes do novo
  (dirty_seq); A-B-A cruzado materializa ativo antes de
  trocar; cross-epoch rt19 materializa/subtrai; parcial
  rt14 tem guard A-B-A (velho full se novo parcial cruza).
- Fronteira restante: cena GPU x camada transparente CPU.
  Batch BlendReal recusado replaya CPU na hora, mas o
  refuse_fine so materializa PARCIAL clipado as paginas do
  batch (bbox/footprint/touch): dirty anterior restante
  (keep rects) segue residente e mergeia DEPOIS do replay.
  Quem decide o que cruza e contabilidade de pagina/rect/
  subtract exato, nao a cronologia do guest.

## Hipotese e experimento unico
Hipotese: keep rect/clip/subtract deixa camada anterior
mergear depois do replay blend em certas areas = pisca
residual. Experimento: BlendReal recusado cujo conjunto de
paginas (bbox+footprint+touch) cruza dirty residente (pend
incluso, qualquer epoch) faz flush ordenado COMPLETO
(materialize_all keep, cronologia epochs) ANTES do replay
CPU; sem cruzamento mantem parcial rt14. Outras recusas
iguais. Custo possivel: materialize full ~refused cruzados
por janela (rt47b: 131-287/30 presents) — fps e tela decidem.
Artefato menor/sumido = ordem nessa fronteira participava;
igual/pior = fronteira morta, foco Z/formato/escala.

## Gate
Novo rt48order_win=cross/flush/kept (deltas janela LOGFULL).
tools/check_rt48_log.py: toda LOGFULL>=900 com refused>0
exige cross>0, flush>=cross, cross+kept>=refused (mecanismo
rodou na janela); refused=0 isenta (menu, licao rt47b).
Blend: segs>=refused, replay_ok>=refused, replay_fail=0,
drawn_win=0 e cumulativo drawn=0. Protecoes rt44: barrier>0,
snapd=0, mat_fail=0, hudrefresh>0, view held>0, labels rt48
rejeitando rt47b/rt47/rt44. Correcao NAO declarada; tela do
Joao decide. NAO entregue; revisao pai/GPT decide.
Build: sync OK (check OK; copias stale untracked em
recomp/.../ur_novo removidas, sobrescreviam o sync),
rebuild limpo completo 90 TUs (74 archive + 16 main)
-Wformat -Werror=format rc0, archive fresco 74, relink
libdeko3d nao-debug, elf2nro rc0. Host test_gpu_sink_plan
OK (rebuild forcado da TU), golden D1195719. Gate sintetico
(log rt47b relabelado + order injetado) OK; cross=0 falha;
log rt47b real rejeitado. NRO entrega-jogo/urban-gpu-rt48.nro
sha256 000c0c7b0704fea826178a1431dfc761b0018b3e67b103dea986ad1f162ce33b,
90951736 B, strings rt48/rt48order_win presentes, labels
rt47b ausentes. NAO entregue; revisao pai/GPT decide.
