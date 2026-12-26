# Pisca rt38 — barrier antes do blit direct, GPU+direct ON

Mortos: guillotine rt34, held-view rt36, materialize rt37
(pisca voltou, gate OK). Fatos: rt33 GPU off sumiu; rt35
direct off melhorou menor quantidade. Restante:
selecao/blit/alternancia de fontes do present.

Investigacao por present (log rt37 do Joao): combate
alterna Held/Snapshot ~19/11 por janela de 30, stale
Live em janelas de transicao; fonte/chave/fence agregados
nao nomeavam transicao. No codigo, o blit direct
(presentImageViewInner) lia a imagem SEM barrier no mesmo
cmdbuf: artifactBarrierBeforeBlit so rodava com a flag
opt-in gs_present_barrier, nunca ligada nos testes. Sink
dava barrier+fence em cmdbuf proprio antes, mas o blit
(engine 2D) amostrar imagem recem-copiada/desenhada sem
invalidate no cmdbuf do blit e o suspeito restante.

Experimento isolado rt38 (uma mudanca sobre rt37):
- Barrier full incondicional antes do blit direct, log
  GS-RT38 barrier_blit a cada 900. GPU+direct ON,
  HUD/atlas/held/materialize intocados.
- Contadores rt38trans=mode/key/cand no GS-PRESENT rt38
  (transicao de fonte/chave fbp-fbw-psm/candidato epoch).
- Labels GS-PRESENT/GS-LOGFULL rt38, rt38snap/view/mat.
- Gate tools/check_rt38_log.py: labels rt38 + barrier,
  janela>=900, direct_win>0, rt38mat>0 fail=0,
  rt38view held>0, rt38trans mode>0, snaplive<=2, sem
  morte. Reprova log rt37 nomeado; sintetico passa.

Leitura (so a tela do Joao decide, mesma cena/clocks):
- Sumir/menor = cache/blit participava do pisca.
- Igual = barrier absolvido; foco volta selecao de
  fonte/epoch (rt38trans nomeia a alternancia real).
Correcao NAO declarada sem tela.

Provas: host test_gpu_sink_plan OK (teste rt38 novo),
test_gif OK golden D1195719 (UBSan preexistente em
test_gif.cpp:1470-1471, exit 0). Gate reprova log rt37
do Joao nomeado, sintetico passa. Sync recomp OK/check.
Build so build/switch: 3 TUs -Wformat -Werror=format
(format-truncation preexistente rebaixado a warning),
archive 74 objetos, relink libdeko3d nao-debug,
elf2nro --nacp rc0, strings GS-PRESENT/GS-LOGFULL rt38
=1/1, GS-RT38 barrier_blit=1, rt38trans=1, rt37=0.
devkitpro restaurado do backup.
NRO 90734648 B sha256
3da835b008f63e414bdc0c1d53c13c8fd046c78a0812a61beffdebee218961b2
NAO entregue; revisao GPT pai. Correcao NAO declarada
sem tela Joao mesma cena/clocks.
