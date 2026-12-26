# rt64 residente completo (base rt63 1be3e43) — alpha exato + quit resíduo
Ordem João 26/12/2026: residente COMPLETO na rt64 — alpha
exato GPU (0x44 inclusive), present direct do quadro
residente, seed/readback só por época, HUD sem voltar CPU,
tudo junto com quit 6 culpados, pisca, missão2, contador e
pico de pacing. NÃO entregue; correção NÃO declarada;
revisão pai/GPT; tela+log mesma sessão/clock/cena decidem.

## Log rt63 lido (urban__20__1_rxj4.log, 8426 linhas)
Gate OK, pacing med25/max126, fluidez sentida, quit travou.
Hang desde ~130s: sigSerial=23152/finSerial=1583 congelados,
ABA=0, AC9=0, AB9=127, gs6a=0, sigQueue=0, stall inativo
gifCont=1, handlerBusy=0, gsPending/Latched=0,
rt63quit wake=49 (subiu sem efeito) reassert=0
watchdog_sig=0 watchdog_stall=0, CSR 0x4108/0x6108 (bit3
VSINT pendente alternando), CD total 157->181 e sync
avançando (streaming vivo, buffers alternando),
status_pause/read=0 (guest nunca chama sceCdStatus),
rt63diag sem3 cnt0/255 wait1, demais cnt1; thread4 rodando
pri1 pc0x2fa728, thread1 ready inv1 pc0x2debf8, thread2
wait sem3. Blend: gpu_segs_max=231/janela, unsafe=0,
seed_kb_win_max=58535, rb_kb_win_max=64686, blocked5
cpu_ok5 renew15, held30/janela, direct_win max30.
Diagnóstico: culpados 3/4/5 (interrupção/fila/stall) sem
evidência no resíduo — nada pendente p/ reassert/release;
resíduo = 1/2/6: guest vivo em loop CD/CRI sem submeter
GIF, ABA limpa sem produtor, wake EE não destrava.

## O que entrou (numerado)
1. Alpha exato GPU feedback (0x44 inclusive): seg blend
   real válido copia GPU da região do RT residente p/
   imagem feedback (dkCmdBufCopyImage + barrier dos dois
   lados, na ordem do cmdbuf, sem CPU/seed/readback) e o
   shader lê dst texelFetch e calcula ((A-B)*C>>7)+D
   inteiro (shift aritmético), clamp/wrap COLCLAMP, PABE,
   alfa=As, C=As/Ad/FIX — bit-idêntico a gs_alpha_blend_eq
   (prova host exaustiva equações×PABE×COLCLAMP×amostras).
   Blend fixed-function desligado no seg exato; dual-source
   C>128 clampado fora do caminho. Classificador/plano/
   validate liberam toda equação válida; recusa só equação
   inválida ou feedback sem alloc (contado, replay CPU).
   Contadores janela rt64_blendgpu_win=gpu_segs/exact_segs/
   unsafe_drawn/seed_kb/rb_kb/copy_kb; gate exige
   exact_segs>0 em janela elegível, unsafe=0, copy_kb>0.
2. Present direct do residente: mantido o direct completo/
   SnapshotLive/Held180-grace3 (direct_win max30 no rt63);
   Live parcial segue bloqueado (live=0, pisca rt56) —
   direct de frame em desenho é o parcial proibido, não
   entrou por prova anterior, não por falta de tentativa.
3. Seed/readback só por época: seed só rects fora do válido
   do epoch e rb só dirty na barreira real (já era); rt64
   corta a fonte maior de invalidação — blend não recusa
   mais, então some o replay CPU + materialize/reseed da
   recusa (CpuPrim invalidava epoch). Gate reporta
   seed_kb/rb_kb por janela p/ comparar com rt63
   (58535/64686 max); queda só log mesmo clock/cena prova.
4. HUD sem voltar CPU: HUD blend (antes replay CPU quando
   fora do amplo) desenha exato no residente; HUD intocado
   (exceção barra especial segue), refresh held mantido.
5. Quit 6 culpados mantidos + resíduo: watchdog 1s wake/
   reassert/release fila/stall/CD Pause intactos, sem
   escrever ABA; soma re-disparo VSINT por nível (CSR bit3
   pendente no hang = wake EE extra nomeado, contador
   rt64quit vsint=) — o bit que o log rt63 mostrou pendente
   com wake sem efeito. Sem fabricar vsync/SIGNAL/FINISH.
6. Pico de pacing (med25/max126): ataque = fim do replay
   blend + materialize/reseed da recusa (sync CPU) e cópia
   feedback só GPU sem fence CPU; mediana/pico só tela+log
   mesmo clock/cena provam, sem promessa de 33ms.
7. Mantido: black guard só fbw (fbp=0 legítimo), held180/
   grace3 max_age==180, Live parcial bloqueado, contador
   fps inteiro mesma posição, missão2, multiplayer, VRAM
   única autoridade, nunca escrever valor artificial em ABA.

## O que não coube (motivo provado)
- Direct Live parcial: proibido por pisca (rt56, live=0 no
  gate); residente completo já apresenta direct/Held.
- Seed zero absoluto: epoch novo/CPU write desconhecida
  (CpuPrim/Xfer sem touch) exige seed do válido subtraído;
  manter válido sem subtract = pixel stale (rt21b).
- Quit produtor fabricado: escrever ABA/fabricar SIGNAL
  proibido; se vsint subir e gif seguir congelado, culpado
  é estado guest CRI/CD/main e rt64diag nomeia a espera.
- CT16 blend: exato no domínio expandido RGBA8, pack16 no
  merge segue ±1 LSB pré-pack (contador ct16_blend_segs).

## Riscos
- CopyImage RT->feedback com RT ligado como render target
  no mesmo cmdbuf (barrier Full + rebind): sem prova de
  hardware; falha = artefato/crash nomeado no log, gate
  copy_kb/exact_segs mostra se rodou.
- Descriptor set 2 imagens + binding1 uDst em todo draw do
  sink/bringup: shader recompilado uam, binds atualizados.
- Cópia por seg exato (região) custa GPU; segs muitos/
  grandes podem trocar pico CPU por custo GPU — copy_kb/
  janela e pacing decidem.
- Classificador liberando blend antes recusado muda ordem
  cena×camada: agora tudo no residente em ordem do guest.

## Gate/provas
id=rt64-tudo-combinada; tools/check_rt64_log.py rejeita log
rt63 real (rxj4), passa sintético rt64, exige por janela
exact_segs>0 elegível, unsafe=0, copy_kb>0, seed/rb
janela, max_age==180, held>0, blocked/cpu_ok mesma janela
sem cache, live=0, contadores quit/diag/vsint no hang,
pacing reportado. Host test_gpu_sink_plan (rt64 exact
exaustivo), golden CRC D1195719, build só build/switch,
-Wformat -Werror=format TUs mudadas, archive ordem
build.ninja, relink libdeko3d não-debug, elf2nro --nacp,
strings id rt64 presente/rt63 ausente, snapshot limpo.
