# Pisca rt37 — materialize antes do direct, GPU+direct ON

Fatos tela João: rt33 GPU off pisca sumiu; rt34 GPU shelf
voltou; rt35 GPU desenha direct off MELHOROU menor
quantidade (gate OK, held_win30/30, suspect/guard
8-12/janela no scanout CPU); rt36 held-view GPU+direct
pisca VOLTOU (gate OK, direct_win30, rt36view held115,
snaplive0; combate direct 30/30 draw/held/snap ~15/15/15,
suspect/guard0 nas janelas estáveis). Quit travou na rt36
(frente separada).

Investigação: suspect/guard só existem no fallback CPU
(scanout); no direct estável rt36 eles são 0 e o pisca
voltou, então o residual não é o guard em si. Suspeita
restante nomeada: desenho/materialize — RT exibido pode
divergir da VRAM autoridade (dirty GPU não mergeado, seed
de gaps de VRAM pré-merge, epoch vizinho), e o snapshot
held copia esse RT. Rt35 forçava materialize+scanout todo
present e melhorou; rt36 sem esse sync voltou.

Experimento isolado rt37 (uma mudança sobre rt36):
- `materialize_all(keep_epoch=true)` antes de todo direct
  não-Held (Live/SnapshotLive), via helper puro
  `gpu_rt37_materialize_before_direct`. Held intocado: sem
  tocar epoch vivo, HUD e atlas intocados, GPU+direct ON.
- Falha de materialize = fallback nomeado contado
  (`rt37mat=N/failM`), nunca direct divergente silencioso.
- Labels GS-PRESENT/GS-LOGFULL rt37, rt37snap/rt37view.
- Gate tools/check_rt37_log.py: labels rt37, janela>=900,
  direct_win>0, rt37mat>0 fail=0, rt37view held>0,
  snaplive<=2, sem morte. Reprova log rt36 nomeado;
  sintético saudável passa.

Leitura (só a tela do João decide, mesma cena/clocks):
- Pisca sumir/menor ⇒ divergência RT x VRAM/materialize
  participava do pisca.
- Pisca igual ⇒ desenho/materialize absolvido; foco volta
  seleção/blit/held alternância.
Ressalva: readback/merge todo direct não-Held piora
pacing/fps esperado — diagnóstico, não build de fps.
Correção NÃO declarada sem tela.

Provas: host test_gpu_sink_plan OK (teste rt37 novo),
golden D1195719. Sync recomp OK/check OK. Build só
build/switch, 5 TUs -Wformat -Werror=format rc0, archive
74, elf2nro rc0, strings GS-PRESENT/GS-LOGFULL rt37=1/1,
rt37mat=2, GS-PRESENT rt36=0. devkitpro restaurado do
backup (VM tinha restartado).
NRO 90947640 B sha256
394134955dacc4e8a2944ccfa6acc96ff5af5c9535010f36d3e6035334887831
NÃO entregue; revisão GPT pai. Correção NÃO declarada
sem tela João mesma cena/clocks.

Merge rt37 (pisca 5ad4f88 + quit 92bdcb5/89af297):
labels rt37 coerentes, host sink_plan OK, golden
D1195719, sync recomp OK/check, ps2_runtime TU
-Wformat -Werror=format rc0, archive+relink libdeko3d
nao-debug so build/switch, elf2nro --nacp rc0, strings
GS-PRESENT/GS-LOGFULL rt37=1/1 rt37mat=2 QuitBegin/
QuitEnd/flagB_clear presentes GS-PRESENT rt36=0, gates
check_rt37/check_quit_rt37 reprovam log rt36 nomeado.
NRO merge 90734648 B sha256
5af34171ee5a62947867de966e1f5c3774e0fea19f85653e1b03c2142db84c3b
NAO entregue; revisao GPT pai. Correcao NAO declarada.
