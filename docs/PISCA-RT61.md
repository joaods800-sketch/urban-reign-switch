# rt61 tudo combinada (base rt60 e6a8945)
Veredito rt60 (João 26/12): pisca melhorou bastante, ainda
menor; missão2 carregou sucesso; quit ok; gate OK pacing
med114/max175. Manter quit/missão2/multiplayer intocados
(CD status Pause, watchdog passivo/release, stall/SIGNAL
self-heal, FIFO, VIF, DMA, IOP lag64; nunca escrever ABA;
HUD intocado; GPL só ideia).
Log urban__17__0_mz87.log id=rt60: gate OK, held desenho
max26, blocked max10, cpu_ok max10, renew max22, view
held1040, blend refused26193 gpu_segs=0, seed_kb4474545
readback_kb5633842 merge_us26,1s seed_us15,9s rb_us11,4s
mat_us37,5s (acumulado sessão).
## Causas numeradas
1. Pisca resíduo: held240/grace4 da rt60 eram só
   comentário — constantes seguiam 180/3 e log mostra
   max_age=180. Expiração held -> blocked -> fallback CPU
   alternando fonte = resíduo. Rt61 aplica 240/4 reais
   (limitado, renovação só snapshot completo, Live parcial
   bloqueado, fbp0 legítimo mantido).
2. Ms/quadro residente: blend subset seguro definido e
   provado host mas add_plan recusava TODO blend real
   (gpu_segs=0, refused26193). Cada recusa cruzada paga
   materialize_all + subtract_valid -> próximo seed/rb/
   merge integral (seed+rb ~2,8MB/present). Rt61 liga o
   subset exato (dst Zero/One, Add, coef src em [0,1],
   prova exaustiva +-1LSB); blend não-seguro (dual 0x44)
   segue replay CPU total ordenado. Maior fatia segura sem
   tocar seed/readback/merge/replay dos não-seguros.
3. Contador overlay: chave em décimos mudava a cada
   present (re-upload) e staging invalidava overlay mesmo
   com ring (tex não sobrescrita). Rt61: texto/chave em
   fps inteiro V/N igual CPU/direct, invalidação só sem
   ring, posição/escala rt60 mantidas.
4. Quit/missão2/multiplayer: sem tocar (só rename label).
## Gate/provas
tools/check_rt61_log.py: labels rt61 rejeita rt60,
max_age>=240, held>0, blocked/cpu_ok sem cache, live=0,
blend unsafe=0 refused replay total, gpu_segs permitido.
Log rt60 mz87 reprova; sintético rt61 passa. Host tests,
golden D1195719, build só build/switch -Wformat
-Werror=format, archive/relink libdeko3d não-debug,
elf2nro. Correção NÃO declarada; tela/log/gravação de
João mesmo clock/cena decidem (comparar med114/max175).
Integração estável bloqueada. Não entregue a João;
revisão GPT pelo pai antes.
