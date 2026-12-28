# rt60 tudo combinada (base rt59 quit perfeito, pisca voltou)
Veredito rt59 (João 26/12): quit executado perfeitamente,
multiplayer combate rodou direitinho, acredita missão2 agora
vai; problema ms e piscar, contador fps também buga.
Log urban__16__0_7v2r.log id=rt59: gate FALHOU held desenho=0
+ hudrefresh0, pacing med93/max151, blocked15 cpu_ok15
renew28, cd211. Causa nomeada: black guard rt59
fbp==0||fbw==0 invalidava held todo present — fbp=0 é
endereço legítimo (testes held fbp0). Held nunca segurava
desenho -> Live parcial bloqueado -> fallback CPU alternando
fonte = pisca voltou + overlay alternando direct/CPU (posição/
escala diferentes) = contador buga. Blend subset gpu_segs=0
(inocente, já recusado total no add_plan).
## Entrou numerado
1. Pisca: guard só fbw==0 (fbp0 legítimo), held180 grace3
   rt56d/57, Live parcial bloqueado, proteções rt44-57.
2. Contador: overlay direct mesma posição/escala do CPU
   (origem 2,2 escalada dst/src); staging sempre invalida
   textura overlay (re-upload próximo direct).
3. Quit/multiplayer/missão2 mantidos sem tocar: CD status
   Pause, watchdog passivo/release, stall/SIGNAL self-heal,
   FIFO, VIF, DMA, IOP lag64. Nunca escrever em ABA.
4. Ms: sem fallback alternando (blocked15/janela some se
   held voltar), blend replay total, rb excl merge, coalesce.
   33ms não prometido; comparar mesma cena/clocks vs med93.
## Gate/provas
tools/check_rt60_log.py: labels rt60 rejeita rt59, held
desenho>0, blocked/cpu_ok sem cache, blendgpu=0, live=0.
Log rt59 reprova; sintético rt60 passa. Host
test_gpu_sink_plan OK, golden D1195719, sync recomp OK,
7 TUs -Wformat -Werror=format, archive74 receita ninja,
relink libdeko3d não-debug, elf2nro --nacp, strings id rt60=4
rt59=0. Correção NÃO declarada; tela/log/gravação decidem.
Integração estável bloqueada.
