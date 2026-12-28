# rt62 tudo combinada (base rt61b 3dd19ef)
Vereditos Joao: rt59 (d93997c) quit perfeito; rt60
(e6a8945) missao2+quit ok, pisca menor; rt61b quit quebrou
de novo. Log real rt61b urban__18__1_zjw2.log:
id=rt61b-blend-contador, QuitBegin=0 QuitEnd=0 (quit nunca
chegou ao host), hang-diag final flagB_clear_no_producer_
gif_frozen, ABA=0 AC9=0 AB9=127, gif=12366 dma=190201
congelados gif_age_s=35, handlerBusy=0 sigQueue=0
stall(active=0 queue=0 gifCont=1), watchdog_release=0,
aba sets=clears=140. Fila vazia: watchdog nao tinha nada
pra soltar; o guest parou de submeter.
## Bisect numerado (rt59 -> rt61b)
1. Quit/CD/watchdog: diff e SO rename de labels/contadores
   (CD.cpp, gs_frontend, gs_threaded_backend, ps2_memory,
   ps2_runtime). Nenhuma mudanca funcional no caminho quit.
2. Black guard fbp||fbw -> so fbw (rt60): pisca melhorou,
   MANTER. Overlay posicao/escala + fps inteiro: MANTER.
3. Blend subset GPU LIGADO no add_plan (rt61b:
   gpu_rt61b_blend_refuse no lugar de gpu_rt47_blend_refuse
   recusando todo blend real): UNICO suspeito funcional
   novo vs rt60 quit-ok. Muda timing/ordem de submit.
4. Elo no codigo (mecanismo provado, causalidade nao):
   plano recusado BlendReal dispara refuse_fine no sink
   (materialize_all/partial ordenado + subtract + replay
   CPU sincrono na thread GS) = backpressure no submit do
   guest; plano safe aceito nao paga isso, fica residente
   dirty e o materialize defere p/ barreira/present. Log:
   rt60 refused=26193 (3630 presents) x rt61b refused=496
   (2580 presents), pacing rt61b ~24-25ms; gpu_segs=0 no
   log rt61b inteiro (subset desenhando nao provado; o
   delta provado e a queda de recusas/flush, cena pode
   contribuir). Interleaving SIGNAL/FINISH x submit muda.
## Entrou numerado
1. Blend subset REVERTIDO: add_plan volta a recusar TODO
   blend real (gpu_rt47_blend_refuse, comportamento rt60);
   gpu_segs==0, unsafe=0, replay CPU total. Funcao safe
   fica provada host, nao desenha. Ms volta ao nivel rt60;
   33ms NAO prometido; nenhum ganho extra que toque
   quit/pisca.
2. Watchdog de release fortalecido SEM escrever ABA:
   separado do hang-diag; gif/dma congelados >=1s, no
   maximo 1x/s (antes so no hang-diag >=5s a cada 5s);
   contadores rt62quit(watchdog_sig/watchdog_stall) no
   hang-diag, que mantem 5s. E REDE, nao correcao
   declarada: no log zjw2 a fila estava vazia. CD status
   Pause e demais quit intocados.
3. Black guard so fbw, held180/grace3, overlay fps
   inteiro, protecoes rt44-60, HUD intocado.
## Gate/provas
id=rt62-tudo-combinada; tools/check_rt62_log.py rejeita
log rt61b (zjw2) e rt60 (mz87), exige id rt62,
max_age==180, held>0, blocked/cpu_ok mesma janela sem
cache, live=0, blend gpu_segs==0 unsafe=0 replay total,
rt62quit no hang quando houver hang. Host
test_gpu_sink_plan, golden CRC D1195719, build so
build/switch, -Wformat -Werror=format nas TUs mudadas,
archive/relink libdeko3d nao-debug, elf2nro, strings id
rt62 presente e rt61b ausente, snapshot limpo.
Correcao NAO declarada; revisao GPT com o pai; tela/log
mesmo clock/cena decidem (quit + missao2 + pisca).
