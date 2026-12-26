# Pisca rt36 — snapshot exibe held, GPU+direct ON

Fatos tela João: rt33 GPU off pisca sumiu; rt34 GPU shelf
voltou; rt35 GPU desenha direct off MELHOROU menor
quantidade (gate OK 10 janelas>=900, held_win30/30,
stale0 snapblack0, suspect/guard 8-12/janela).
Interação apresentação direct x desenho/materialize.

Achado código: SnapshotLive copiava frame completo RT->
held (fence confirmada) mas exibia RT VIVO; held só no
desenho/snapblack = alternância live/held a cada fase.
Correção isolada rt36: snapshot aceito exibe imagem HELD
copiada (gpu_snapshot_show_held, mesma chave), contador
rt36view=held/live. Direct religado, GPU desenhando.
HUD/atlas/grace intocados. Sem held/chave = Live contado.

Gate tools/check_rt36_log.py: labels rt36, janela>=900,
direct_win>0, rt36view held>0, snaplive<=2, sem morte.
Reprova log rt35 nomeado.
Host test_gpu_sink_plan OK, golden D1195719.
Build só build/switch 5 TUs -Wformat -Werror=format,
archive 74, elf2nro rc0, strings rt36 present/logfull/
view=1/1/2 rt35 present=0. Sync recomp OK/check OK.
NRO 90947640 B sha256
0b116c524eb41ee06ead3ca3530c2fc7c584a9f904e25275acbeb1ff8378a55b
NÃO entregue; revisão GPT pai. Correção NÃO declarada
sem tela João mesma cena/clocks.
