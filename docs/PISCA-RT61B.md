# rt61b blend+contador (base rt60 e6a8945)
GPT bloqueou rt61: held240/grace4 repete rt58 combate
preto (held preto sem renovar). Rt61b volta base rt60
held180/grace3 intocados; so blend subset GPU + contador.
Veredito rt60 (Joao 26/12): pisca melhorou bastante ainda
menor, missao2 carregou, quit ok, gate OK med114/max175.
Quit/missao2/multiplayer intocados (CD Pause, watchdog
passivo/release, stall/SIGNAL self-heal, FIFO, VIF, DMA,
IOP lag64; nunca escrever ABA; HUD intocado; GPL so ideia).
## Entrou numerado
1. Blend subset GPU (ms): rt60 refused26193 gpu_segs=0,
   add_plan recusava todo blend real; recusa cruzada paga
   materialize+subtract -> seed/rb/merge de novo. Rt61b
   recusa so blend nao-seguro (gpu_rt61b_blend_refuse);
   subset exato dst Zero/One Add coef src [0,1] desenha
   GPU (prova host exaustiva +-1LSB); dual 0x44 segue
   replay CPU ordenado, unsafe_drawn=0 no gate.
2. Contador: chave/texto fps inteiro V/N igual CPU/direct
   (decimos mudavam todo present = re-upload); staging
   invalida overlay so sem ring; posicao/escala rt60.
3. Held180/grace3, Live parcial bloqueado, fbp0 legitimo,
   protecoes rt44-60 mantidas. 240/4 NAO voltam.
## Gate/provas
id=rt61b-blend-contador; tools/check_rt61b_log.py rejeita
rt60/rt61, max_age==180 (240 reprova), held>0,
blocked/cpu_ok sem cache, live=0, blend unsafe=0 refused
replay total, gpu_segs permitido. Host, golden D1195719,
build so build/switch, snapshot limpo. Correcao NAO
declarada; tela/log/gravacao mesmo clock/cena decidem vs
med114/max175. Integracao estavel bloqueada; revisao pai.
