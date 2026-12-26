# rt63 tudo combinada (base rt62 31dfbfd) — quadro residente GPU + 6 culpados quit
Diretiva Joao: nao resolver resto pisca em blend replay;
joga pra GPU, quadro residente; culpado do quit e outro.
Quit INTERMITENTE provado: rt59 quit perfeito (7v2r) e
rt59 quit falhou (tatx), AMBOS QuitBegin=0 QuitEnd=0 —
quit perfeito = guest voltar ao menu sem Quit host. Rt60/
rt59 retestadas depois falharam; rt61b zjw2 falhou.
Comparacao rt59: tatx hang flagB_clear_no_producer
gif=18675 dma=301156 congelados gif_age 40s ABA=0 AC9=0
AB9=127 csr0x6108 sigQueue0 stall0 gifCont1
sets=clears330 gs6a=0 cd total169 sync340 ainda pedindo
CD devagar, threads 4/5 alternando run, thread1 inv1
pc0x2debf8. 7v2r tambem hang-diag mas gif/dma seguiram
avancando (final gif30313 dma381073 vsync3474). Zjw2
rt61b idem tatx (gif12366 dma190201, sets=clears140).
Fato: guest vivo no hang (vsync ~42/s, present, threads
4/5/1 alternando, CD/SIF avancando devagar, ae0 subindo);
fila SIGNAL vazia, stall inativo, handlerBusy0,
seenSig/Fin=serial, pendMasked=0, gsPending/Latched=0,
audio sdCb=0 remote=0, cd status nunca chamado
(status_pause/read=0). Nao e blend, nao e fila, nao e
vsync parado, nao e scheduler morto (sleep/semaforo/
wakeupCount corretos no codigo; thread2 sem3 pri0,
4/6 sleep, 1 ready pri24 inv1, 3 suspensa, 5 running).
## Quadro residente/blend GPU (fatia maxima segura)
1. Blend AMPLO exato desenha no RT residente
   (gpu_rt63_blend_gpu_amplo): forma dual-source provada
   (supported, sem premul_unsafe) fora do dominio dual
   C>128. Inclui FIX<=128 dual e dst Zero/One (superset
   estrito do subset rt61b, prova host combos + modelo
   clampado +-1 LSB contra gs_alpha_blend_eq).
2. Fallback CPU so nao-seguro: premul_unsafe, sem forma
   dual (C=DstAlpha fora CT24, beta=1+C/128), pabe/
   colclamp, e dual C>128 — alpha 0x44 maioria com
   As>128 NAO e exato: sonda bringup reprovada no Tegra
   (probe px 0xff7f7f7f/0xffffffff, Src1Alpha clampa 1).
   Recusa contada + replay CPU, unsafe_drawn=0.
3. Plano aceito nao paga materialize/replay/reseed da
   recusa: fica residente no epoch, seed/readback/merge
   so nas barreiras reais. Contadores janela
   rt63_blendgpu_win=gpu_segs/unsafe_drawn/seed_kb/rb_kb
   provam desenho e custo residente; gate exige
   gpu_segs>0 em janela elegivel e unsafe=0.
4. Faltou p/ residente completo (numerado, nao fingido):
   (a) 0x44 As>128 exato exige RT float ou decomposicao
   sem clamp UNORM — nao coube seguro nesta fatia;
   (b) present direct segue gated (held/snapshot), quadro
   final ainda materializa na barreira; (c) seed/rb de
   epoch/textura/HUD seguem; reducao vs rt60 so a tela/
   log mesmo clock/cena prova (seed_kb/rb_kb janela).
## 6 culpados quit — correcao segura/rede+contador
Watchdog present gif/dma congelados >=1s, max 1x/s, sem
escrever ABA, sem fabricar SIGNAL/FINISH/vsync:
1. Guest parar de submeter: wake EE garantido
   postEvent ExternalWake tipo unico 0x52543336 (nao casa
   espera guest) forca checkpointPending/
   processPendingEvents/dispatchGsInterrupt +
   ps2xEeFlagBWake. Contador rt63quit wake=.
2. ABA sem produtor: re-disparo nivel (3) + release
   fila/stall (4/5) reabrem caminho do handler produtor
   0x10bc38 (seta ABA so se gs6a!=0; ABA nunca escrito).
   Diag sets/clears, gs6a, ac9_trans no hang.
3. Interrupcao GS perdida: mecanismo no codigo —
   entrega por borda (serial+latch); handler guest
   desabilitado na borda = dispatchIrq nao enfileira e
   setIrqHandlerEnabled nao re-dispara ao reabilitar;
   hardware e nivel. Correcao ps2xGsReassertPending
   Interrupt: CSR SIGNAL/FINISH pendente, fila vazia,
   handler livre -> bump serial do bit pendente + wake.
   Contadores rt63quit reassert= e rt63sig reassert=.
4. SIGNAL/FINISH: release fila ordenada com CSR/handler
   livres (ack perdido). Contadores watchdog_sig= e
   rt63sig watchdog_release=.
5. Timing/ordem submit: release stall GIF ordenado +
   diag gifCont loops/reg (cont_loops/cont_reg) e
   rt63stall selfheal/queued. Contador watchdog_stall=.
6. CD/watchdog: status Pause padrao (leitura sincrona,
   nunca Read eterno), callback dispatch, watchdog 1s
   separado do hang-diag 5s. Contadores rt63cd
   status_pause/status_read + cd total/sync no hang.
Diag novo hang: rt63diag(sem[id:cnt/max/wait] evf[bits/
wait]) + wk (wakeupCount) por thread — nomeia a espera
(thread2 sem, sleep) no proximo log. Hipotese restante
(nao provada): transicao limpa gs6a (0x10c680 AC9=0)
antes do ultimo FINISH/submit e o produtor nao volta;
reassert/wake cobrem borda/wake perdidos, nao fabricam
produtor — se wake/reassert subirem e gif seguir
congelado, culpado e estado guest (CRI/CD/main), e o
rt63diag mostra onde.
## Mantido
Black guard so fbw, held180/grace3 max_age==180, Live
parcial bloqueado, blocked/cpu_ok mesma janela sem
cache, live=0, contador fps inteiro, missao2/
multiplayer, protecoes rt44-62, HUD intocado.
## Gate/provas
id=rt63-tudo-combinada; tools/check_rt63_log.py rejeita
logs reais rt62/rt61b/rt60/rt59, passa sintetico rt63,
exige gpu_segs>0, unsafe=0, max_age==180, held>0,
blocked/cpu_ok mesma janela sem cache, live=0,
contadores dos 6 culpados no hang. Host
test_gpu_sink_plan, golden CRC D1195719, build so
build/switch, -Wformat -Werror=format TUs mudadas,
archive/relink libdeko3d nao-debug, elf2nro --nacp,
strings id rt63 presente/rt62 ausente, snapshot limpo.
Correcao NAO declarada; revisao GPT com o pai; tela/log
mesmo clock/cena decidem (quit+missao2+pisca+ms).
