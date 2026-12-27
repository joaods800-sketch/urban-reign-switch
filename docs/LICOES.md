# Lições do projeto cancelado (referência histórica, não base)

Correção do Victor (19/12/2026): ele NÃO quer o jogo rodando da forma como
roda agora. Projeto novo do zero DE VERDADE — nada de reaproveitar a
arquitetura/renderização atual, nada de portar o card deko3d nem as duas
cópias. O arquivo do velho é só referência histórica; o NRO rodável é só
preservação, não base. Arquitetura nova decidida pelo Claude a partir da
pesquisa dos ports; código novo escrito por ele.

## O que falhou
- **Duas cópias de VRAM** (mirror CPU × targets GPU, desde a v16.4):
  artefatos em blocos nasceram aí. Versão antiga limpa a ~2 fps tinha uma
  memória só; ao saltar pra ~5 fps com duas cópias, os blocos vieram e
  nunca saíram, apesar de dezenas de builds (v16–v30.1).
- **Sincronização como gargalo**: mais da metade do tempo era espera entre
  as duas cópias. Dual mirror cortou fence mas explodiu re-upload 16× —
  ganho líquido zero, "mesma coisa" na tela do Victor repetidas vezes.
- **Fallback anti-blocos v30.1**: disparou 81 mil regiões e a tela não
  mudou. Correção especulativa sem capturar o primeiro bloco não fecha.
- **Relink parcial** (v30): mudar layout de struct sem recompilar todos os
  TUs que incluem o header corrompeu heap e o jogo nem abriu.
- **Eden não prova o card**: emulador aborta por limite do processo host
  (bad_alloc relendo shaders), igual em v20.1/v28/v29.1. Só o Switch prova.
- **Contador interno mente**: ritmo interno já superestimou quadros reais
  ×1,48. Métrica é quadro novo exibido por segundo + sensação do Victor.
- **Build sem prova** (v21): pior versão em muito tempo. Nunca entregar
  sem prova; exceção só com o Victor mandando e sabendo do risco.

## O que funcionou (conhecimento, não código pra copiar)
- AOT do VU1 e FMAC em double com fallback exato: combate saiu de ~0,8
  pra ~6 quadros reais/s (v18.3). VU interpretado em long double era parede.
- Comando 1 clique = 1 clique (fila de bordas, v18.2), padrão PlayStation.
- Instrumentação saudável é possível (observer 2,14%, mismatch zero) —
  medir antes de corrigir; soak no host com ASan prova lógica, não GPU.
- Pesquisa dos ports PS2 com IA: todos usam **uma autoridade só de imagem**;
  nenhum otimiza cópia entre duas VRAMs. Port de Vita do DBZ roda luta a
  ~45 fps em hardware abaixo do Switch: a parede era a camada gráfica.
- Claude como maestro com arquivos/dados funciona; resumo colado sem diff
  limita o veredito — sempre mandar arquivo de verdade.

## ABI vtable — virtual novo só no fim (crash aca82fe0, 23/12/2026)
Build aca82fe0 crashou no boot do Switch (bad_alloc 1,31s, present=1). Causa: c4e0e8a inseriu `RawGifAcceptsUnaligned()` no meio de `GSRasterBackend` (recomp `gs_backend.h`), deslocando RawGif/VSync/GsReset. Rebuild manual só da TU gs_threaded_backend: gs_frontend.o antigo chamava VSync e caía em RawGif com tamanho lixo; RawGif caía no slot novo e sumia. Correção: virtual movido pro fim da classe (slots antigos intactos) + recompilar TUs de backend/frontend que definem vtable/chamam os slots. Regra: rebuild parcial de 1 TU exige ABI compatível com objetos já compilados — virtual novo append-only, ou rebuild de todos os dependentes.

## Rebuild parcial não basta — 48db28f1 morreu igual (23/12/2026)
Build 48db28f1 (virtual já append-only, 6 TUs recompiladas) morreu no
mesmo ponto do boot (log urban_2_6w2a: 1,15s, present=1, sem erro).
Auditoria: 73 objetos stale vs gs_backend.h (39 runtime, 8 main,
26 game/vu1/huge); nenhum compilado na janela do virtual no meio e
slots append-only são compatíveis, mas layout de GSThreadedBackend
mudou na pilha (present async inseriu membros antes de m_queueMutex)
com TUs antigas acessando membros inline — rebuild de 6 TUs não
fecha ABI. Correção: rebuild limpo serial das 116 TUs
runtime+IOP+main (+3 pequenas) com headers atuais, backend -O3,
archive+relink+elf2nro = candidato 29ad83e0. Restam stale só
game/vu1/huge (26) vs gs_backend.h append-only; nm confirma 0
referências a GSRasterBackend/GSThreadedBackend neles. Regra: mudou
header de classe com layout/vtable, rebuild de TODOS os dependentes
runtime/main — nunca só a TU editada. Eden sem memória (~1GB) não
provou boot; prova é o Switch do Victor.

## Missao 2 nao carrega (23/12/2026, frente B maestros)
- pc 0x2fe560 nao e loop: e pos-jal sceCd... em sub_002FE2B8, maquina de
  estados de 32 entradas em 0x6aad0 (stride 0x40), poll 0x2fe624.
  byte1==1 ativo, byte2==1 DMA em voo: poll chama sceSifDmaStat
  (syscall 0x76, entry+0x2c); v0>=0 = ocupado (retorna), v0<0 = done.
  Start (byte2==0): monta descritor entry+0x1c (src/dest/size dos
  objetos stream entry+4/+8 via vtable 0x18/0x1c), chama
  sceSifSetDma (syscall 0x77, a1=1); retorno 0 => byte2 fica 0 e o
  poll re-tenta o start p/ sempre (pc amostrado 0x2fe560).
  Suspeita principal: SetDma retornando 0 (src-range/dest-not-iop/
  size/copy-failed no stub). DmaStat do runtime retorna -1 (done),
  semantica certa. Instrumentado: [SIFDMA] id/ra/desc/result/reason
  (falha sempre, ok so ra 0x2fe000-0x2ff000, cap 64) + [CDREQ]
  id/lbn/sectors/buf/ra/ok (cap 128, falha sempre) em
  recomp Stubs/SIF.cpp+CD.cpp (arvore recomp suja pre-existente,
  sem commit la). Nao forcado callback/timeout.

## Missao 2 pos-DMA (23/12/2026, frente B, log p6ac 211s, candidato 3e0ffa77)
- SetDma NAO falha: sifDma ok=19880 fail=0, ultimo ra=0x2fe594
  (bnez apos jal sceSifSetDma 0x334220 em 0x2fe58c; sucesso grava
  trid em entry+0x2c e byte2=1 em 0x2fe5fc). pc amostrado 0x2fe560
  e o build do descritor (src&0x0fffffff->entry+0x1c, dest+0x20,
  size+0x24), nao retry. Poll 0x2fe628: loop1 entry byte1==1&&
  byte2==1 chama sceSifDmaStat(entry+0x2c) 0x334200; v0>=0 sai da
  funcao, v0<0 (stub sempre -1) segue; loop2 byte0==1 chama start
  0x2fe2b8, que consome conclusao (byte2==1: vtable+0x20, acc
  entry+0x3c+=entry+0x10, byte2=0) ou inicia proximo chunk.
- O jogo NAO estava parado desde 40s: heartbeat cd 134->173 e
  dma/gif crescendo de 41s a ~197s (carga em gotejo, ~2 CD/8s),
  congelando dma=561767/gif=45291 so aos ~197s, cd ainda +3 ate
  176. CDREQ parou em id=128 = cap da instrumentacao, nao do jogo.
- Threads: id4/id6 wait pc=0x333d88 = jr ra apos syscall 0x32
  SleepThread (via 0x2dec98), NAO WaitSema (0x44). Quem acorda e
  WakeupThread/iWakeupThread (0x33/-0x34). id5 roda loop 0x2e59b8
  (40 entries stride 0x60 em 0x68d2a0, chama 0x2e57b0).
- Elo suspeito: sceCdCallback era stub que descartava o callback
  (retornava 0, nunca chamava). Leitura sincrona + sceCdSync=0
  cobre polling, mas avanco so-por-callback nunca dispararia.
  NAO chamado ainda (sem prova; sincrono reentraria no sceCdRead).
- Instrumentacao nova (recomp sujo pre-existente, sem commit la;
  syntax-check 5/5 OK c/ aarch64-none-elf-g++ do backup devkita64,
  /opt/devkitpro ausente): CD.cpp ring ultimas 16 CDREQ+total/fail
  no hang-diag, log a cada 512, [CDCB] registra func/ra do
  sceCdCallback; SIF.cpp ring ultimos 8 SetDma + DmaStat
  calls/trid/ra no hang-diag, amostra ok 1/4096; Sync.cpp
  Signal/Wait/PollSema contadores+ultimo id/ra; Thread.cpp
  Sleep/Wakeup/iWakeup contadores+ultimo/ra; ps2_runtime.cpp
  hang-diag ganha cdReq/sema/thr + dump entries ativas 0x6aad0
  (idx:b0b1b2 pend+0x10 tot+0x38 acc+0x3c trid+0x2c), hangLine
  3072->8192. TUs p/ rebuild do coordenador: CD.cpp, SIF.cpp,
  Sync.cpp, Thread.cpp, ps2_runtime.cpp (sem header novo = sem
  stale de ABI). NRO nao rebuildado aqui (outro agente no mesmo
  entrega-jogo/urban.nro).
- Proximo log decide: cbRegs>0 com func!=0 => callback e o elo
  (chamar apos leitura completa, fora do sceCdRead); entries com
  byte2=1 preso => conclusao nao consumida (byte0!=1 no loop2);
  wake parado com sleep crescendo => quem acorda morreu.

## Missao 2 callback CD atras de flag (23/12/2026, sem ativar)
- Suspeito confirmado na semantica: libcdvd chama o callback registrado
  na conclusao de cada N-command com a razao no a0 (SCECdvdCallbackReason
  ps2sdk: Read=1 ReadCDDA=2 GetToc=3 Seek=4 Standby=5 Stop=6 Pause=7
  Break=8; lado IOP iop_cdvd.cpp ja fazia isso c/ 1/4, EE descartava).
  sceCdCallback retorna o anterior e func=0 remove; stub EE retornava 0.
- Correcao preparada SO em recomp Stubs/CD.cpp (arvore suja pre-existente,
  sem commit la, 1 TU, nenhum header = sem stale de ABI), padrao OFF =
  comportamento atual identico (nem retorno previous muda). Flag: arquivo
  sdmc:/switch/urban-reign/cd_callback_on criado ANTES de abrir o jogo
  (leitura unica cacheada; host PS2X_CD_CALLBACK_ON=1).
- Com flag: dispatchCdCallback (CD.cpp:85) enfileira GuestInvocation
  (kind RpcCallback reusado, tag 0xCDCB0000|reason) via queueInvocation —
  mesmo padrao MPEG/SIF: roda no checkpoint do scheduler como invocation
  (sp de invocation, ra=0), nunca reentrante dentro do sceCdRead; pending
  so dispara sem invocation ativa, entao callback que le de novo serializa.
  Chamadas: Read/ReadChain ok=1, GetToc=3, Seek=4, Standby=5, Stop=6,
  Pause=7, Break=8. Falha de leitura NAO chama (espelha IOP). func sem
  funcao recompilada = recusa logada. sceCdInit limpa registro (so flag).
  Log [CDCB] registro c/ prev/flag, call c/ reason/calls (cap 32+1/512),
  sceCdInitEeCB loga prio/stack/size; hang-diag ganha cbCalls/cbOn.
- Syntax-check OK: aarch64-none-elf-g++ do backup devkita64 (/opt sumiu
  em restart; flags compile_commands build/switch) + g++ host (linux).
  NRO NAO rebuildado, entrega-jogo/urban.nro intocado (b24a27fb).
- Ativar so com prova do log do Victor (candidato b24a27fb): [CDCB]
  sceCdCallback func!=0 (cbRegs>0 no hang-diag) + carga congelando com
  CDREQ ok=1 = avanco so-por-callback provado -> rebuild 1 TU + flag.
  cbRegs=0 mata o suspeito; func=0 e remocao, nao registro.

## Missao 2 outros elos: sceCdStatus=Read eterno + auditoria (23/12/2026)
- NOVO suspeito forte: sceCdStatus EE retornava 6 p/ sempre apos init.
  6=SCECdStatRead, 0x0A=SCECdStatPause (ps2sdk libcdvd-common.h); lado
  IOP ja retorna Pause (kCdvdStatusPause). Leitura e sincrona, entao ao
  retornar o drive nunca esta lendo: quem espera sair de Read gira p/
  sempre. Correcao na mesma TU CD.cpp:869 atras de flag SEPARADA
  sdmc:/switch/urban-reign/cd_status_pause_on (host
  PS2X_CD_STATUS_PAUSE_ON=1), OFF=6 identico; log [CDCB] sceCdStatus
  calls/ra/ret (1a + 1/4096) e stCalls/stPause no hang-diag provam poll.
  Flag separada p/ atribuir efeito a um elo de cada vez: testar callback
  e status em rodadas distintas, nao os dois juntos de primeira.
- Elos auditados e OK (nao mexer): sceCdSync/SyncS=0 concluido (correto
  c/ leitura sincrona; contador+ra novos no hang-diag), sceCdDiskReady/
  NcmdDiskReady=2=SCECdComplete (igual IOP), sceSifDmaStat=-1 done e
  SetDma ok fail=0 ja provado, Sleep/Wakeup/iWakeup c/ wakeupCount e
  retorno tid (EeScheduler sleepCurrent/wakeupThread + Thread.cpp),
  sceCdGetError limpa em registerCdFile ok e sceCdInit.
- Elos menores anotados, sem correcao: sceCdDelayThread retorna 0 sem
  atrasar (busy-loop, nao trava), sceCdChangeThreadPriority=1 sem efeito,
  sceCdInitEeCB nao cria thread (invocation cumpre; log novo mostra uso),
  falha de sceCdRead nao dispara callback (espelha IOP; se log mostrar
  CDREQ ok=0 no congelamento, reavaliar), sem sceCdStCb/stream callback.
- Leitura do proximo log: cbRegs>0 func!=0 -> flag callback; stCalls
  crescendo c/ ret=6 no congelamento -> flag status; syncCalls crescendo
  -> poll de sync nao e o elo (retorna done); wake parado c/ sleep
  crescendo e cbRegs=0/stCalls=0 -> quem acorda morreu fora do CD.

## Candidato proximo a23a3f6e (23/12/2026, NAO entregue; Victor testa b24a27fb)
- NRO entrega-jogo/urban-proximo.nro sha256
  a23a3f6e0261afdddd613c5eee716c3b1f5e1508b8093961f478024b29630709
  (90669112 B) sobre HEAD ce255a2; entrega-jogo/urban.nro intocado
  b24a27fb114559b5740959510f57a929d048d661f1224cb54eef9cb3ed0db612.
- Entrou: 5 cortes GS (33bac45 tri generico span analitico, 403a364
  blend SWAR, 27778eb fill_triangle span analitico, 5ddda39 sprite
  direto chunk por coluna, ce255a2 setup vertice ST Q=1.0) via sync
  headers gs_core/pixel_pipe/raster p/ copias ur_novo do recomp +
  CD.cpp missao2 (f5fde12 callback + 66be211 status) com flags
  cd_callback_on/cd_status_pause_on OFF por padrao (arquivo em
  sdmc:/switch/urban-reign/; strings presentes no ELF novo, ausentes
  no b24a27fb). Sem mudanca de layout/vtable nos headers (grep diff:
  nenhum virtual/class/struct novo); unica TU que inclui o nucleo e
  gs_threaded_backend.
- Build: devkitPro restaurado do backup devkita64 p/ /opt/devkitpro;
  CD.cpp flags exatas compile_commands build/switch rc0;
  gs_threaded_backend -O3 (+include ur_novo) rc0 120s, 1 TU por vez,
  sem ninja; ar qc+ranlib libps2_runtime.a (74 objetos lista
  build.ninja); relink manual comando build.ninja p/
  bin/urban-proximo.elf rc0; elf2nro --nacp bin/urban.nacp rc0,
  header HOMEBREW. HUD intocado.
- Testes host frescos -O1 (g++ -std=c++17 -ffp-contract=off): build+run
  rc0 em test_gif, test_primitives (crc=3430257c), test_band_pool,
  test_xfer, test_scanout_stats, test_pixel_pipe, test_raster.

## Marco: missao 2 carregou + present p50 33ms (23/12/2026, Victor)
- Build a23a3f6e (entrega-jogo/urban-proximo.nro, sha256
  a23a3f6e0261afdddd613c5eee716c3b1f5e1508b8093961f478024b29630709)
  testada por Victor no Switch: missao 2 CARREGOU e fluidez boa;
  foco dele agora e FPS ("bora atacar").
- Log urban__3__0_3vng.log (23/12/2026): present_int p50=33ms,
  p95=75ms; p50 so por janelas leves (menus/loading tfeed
  12-25ms/present). Combate t=37-160s: tfeed 48-69ms/present
  (ttri 27-39, tspr 18-25, timg 2-3), vsync 15-18/s, fila
  gs_q27=8/8 frequente, gsw 95-101%, clocks max 1785/1600/768.
- GS-FINE combate/present: tri_bbox 1,35-2,39M, cov 409-723k,
  zrej 104-233k, shaded 305-490k, blend 102-214k, spr_try
  ~1,05-1,35M, spr_written 518-989k, tri_setup 7,5-9,3k
  prims/present, pal_rebuilds 118-179/present, xfer_px
  533-752k, const_fill 208-275k disparando. p95=75ms = janelas
  de combate; proximo ataque e pilha de cortes provados em host
  antes de UMA build nova (ordem Victor 23/12/2026). HUD
  aprovado 100% por Victor: intocado.

## Pilha p95 + candidato urban-p95 8c581d97 (23/12/2026, NAO entregue)
- Ordem Victor: tudo que der resultado antes de UMA build; gate
  p95<=33 sem regressao HUD (meta, nao promessa). Bench host de
  combate (tri IIP pal_raw MODULATE 6500 prims cov383k shaded273k
  blend109k; sprite spr_try1,34M const_fill258k; xfer 640k px;
  pal 3200 flat 160 cores), CRC VRAM identico em todos os cortes.
- Cortes provados, commit separado cada: 0d5885f paleta modulada
  8->64 slots (log 3vng rebuilds 118-179/present; bench sprite
  rebuild 700->24, -1,9ms); 134da01 MODULATE SIMD NEON/SSE2
  (tfx=0 100% bbox; tri -5,3%, rebuild paleta -42%); 3f26ad3
  blend SIMD lanes s32 NEON/SSE4.1, SWAR fallback (tri -4,4%,
  sprite -7%). Equivalencia: test_pal_slots 8 vs 64 VRAM
  identica; test_modulate_simd exaustivo 256x256; test_blend_swar
  todas eqs x colclamp/pabe vs escalar. Testes host frescos -O1
  rc0: test_gif (golden D1195719), primitives crc=3430257c,
  band_pool, xfer, scanout_stats, pixel_pipe, raster.
- Filme/cutscene (Victor: engasgadas): log 3vng native decode
  OFF(mismatch) apos compared=2001 served=5308 fallback=3562 --
  mismatch no 1o spot-check desligava o nativo pro resto do filme.
  Correcao no recomp ps2_ipu_native.cpp (sem commit la, arvore
  suja pre-existente): mismatch volta p/ COMPARE (SERVE so apos
  2000 compares limpos consecutivos, saida emulada exata no
  COMPARE); desliga de vez so apos 8 mismatches. Se desalinhamento
  permanente, pior caso = comportamento antigo. Ganho depende do
  mismatch ser transiente -- proximo log movie-census decide
  (served voltando a crescer = recuperou).
- Adiados com motivo (Gemini x GPT conferidos com dado):
  dedup draws ampliado -- dedup_px=0 no combate, sem contador de
  oportunidade e chute (GPT); tile/HZ min/max Z -- risco
  bordas/special preto/HUD, invalidacao em todo write, sem prova
  host; cache display list estatica -- sem contador de repeticao;
  present async/GPU blit -- espera nao domina (gsw 95-101% raster);
  mais workers/bandas menores -- bench host limiar tri 3072->256
  piorou (claim/contencao), limiares Switch mantidos; col int32 e
  micro setup/feed -- A/B host dentro do ruido, revertidos;
  const_fill ja e memset bandado (volume != custo).
- Build unica: headers gs_core/pixel_pipe sincronizados ur_novo
  (unica TU que inclui = gs_threaded_backend, conferido grep);
  gs_threaded_backend -O3 rc0 + ps2_ipu_native flags
  compile_commands rc0; ar fresco 73 objs + ranlib (sem ninja),
  relink manual build.ninja DEVKITPRO=/opt/devkitpro (restaurado
  do backup devkita64, restart VM apagou /opt), elf2nro --nacp.
  NEON conferido no objeto (umin/smax/xtn), strings GS-FINE/
  GS-PIPE/movie-census no ELF. NRO entrega-jogo/urban-p95.nro
  sha256 8c581d97cb3a0b1bc14eda8f284e64579a14d2bfdfe206ad9f40568b25db2b29
  (90648632 B). urban.nro b24a27fb e urban-proximo.nro a23a3f6e
  intocados. HUD intocado. NAO entregue ao Victor.

## Filme: raiz do mismatch nativo = registro fantasma + outcome em retry (23/12/2026)
- Log 4pr0 (build p95 c/ recuperacao): mismatch=8, compared=0,
  served=5380 -- nao era transiente: todo compare pos-mismatch
  mismatcheia. Comparacao logs antigos: sempre compared~2000 limpos,
  serve ~5,3k, 1 mismatch no mesmo ponto do stream (~idx 10761-10872).
- Prova offline (tap ipu_tap_final.bin, decoder nativo host): registro
  10761 = B x1y3 cbp61 = o BDEC do gate9; online rec10761 cbp5 =
  offline 10760. Fila online tem +1 registro fantasma antes dai
  (gate7: 9 duplicados no slice1 da picture I 9262, x0..8 re-emitidos;
  gate9: I exato 1120, +1 dentro da B 10382..10759). NAO e decode:
  qmat/qup/DC/AC/CSC/clamp exonerados (2000 compares limpos, HDR
  mismatch, dequant nativo==emulado formula a formula; Play! BSD-2
  confere semantica BDEC mas oddificacao dele difere dos dois).
  Chunking do push nao muda nada: registros identicos whole/128/16B
  (213623 registros, hash por MB) -- diferenca e o feed DMA online
  (over-feed/skip-range) vs tap, ou re-open de slice.
- Bug 2 provado por contabilidade: compared+served+fallback excedia o
  idx do mismatch em 80-91 (gate7/8/9): note_* contava dentro da
  tentativa starved, que o snap_restore re-executa; decode zero-padded
  podia registrar mismatch espurio a cada retry e queimar o orcamento
  de 8 num BDEC so.
- Correcao no recomp (sem commit la, arvore suja pre-existente;
  ps2_ipu.c, ps2_ipu_compat.h, ps2_ipu_native.{h,cpp},
  native_mpeg2/mpeg2_decoder.{h,cpp}): (1) outcome nativo so no commit
  do BDEC (native_pend); (2) supressao de registro duplicado/
  nao-monotonico na mesma picture (pic_index+mb_x/y no registro,
  predicado ps2_ipu_native_rec_dup; 0 drops no stream limpo de
  213623 registros); (3) census ganha dup=/serr=/lead= e mm=HDR|PIX@idx
  bdec=i/c/f/q rec=pic x,y/i/c/f diff=blk[idx]emu->rec (ps2_log nao
  chega no log do Switch). Teste host test_ipu_native_dup OK;
  sintaxe host dos TUs OK; sem compile Switch (devkitpro apagado no
  restart) e sem build NRO nesta frente. Proximo log decide: dup>0 e
  served crescendo = fantasma era duplicado; mm= com rec x,y fora de
  ordem crescente = fantasma de outra especie (feed).
- NVDEC/deko3d (avaliacao, nada integrado): nvtegra do averne no
  switch-ffmpeg do devkitPro decodifica MPEG-1/2 em hardware (night100
  PS2 recomp usa p/ filme), mas o hwaccel e GPL-2.0+ (--enable-gpl):
  linkar torna o NRO GPL -- decisao do Victor, nao integrar sem ele.
  deko3d e zlib (present/blit sem trava). NVDEC nao e drop-in do BDEC:
  decodifica frame inteiro, exigiria interceptar o filme acima do IPU.

## Log 4pr0 vs 3vng: sem ganho na tela = clock + cena (23/12/2026)
- Victor na 8c581d97: "Nao vi ganho nenhum". Comparacao honesta:
  sessao 4pr0 CPU 1581/GPU 460 o run inteiro vs 3vng 1785/768
  (-11% CPU come o bench host da pilha pal64/modulate/blend) e cena
  bbox +22%; ganho normalizado por clock/cobertura ~0-3%. p50
  present 33->50 e um degrau de vsync, nao medida fina.
- Onde o ms esta (combate 4pr0): wall ~75-79ms/present, tfeed 88%
  do wall (fila 8/8, gsw 94-99%, publish_wait crescendo = GS worker
  e o gargalo, EE/VU a frente na fila); ttri amostrado ~46ms/latch,
  tspr ~23, timg 2,5, present/blit ~2,2. bbox 2,24Mpx p/ shaded
  0,537M NAO e varredura: span analitico ja itera so cov (~0,62M);
  custo e setup serial (~8k tri/present) + loop por px coberto.
  pal_rebuilds nao caiu (100-143/present): 64 slots nao era o custo.
- Tile geometrico SAT (desenho proprio, ideia geral trivial-reject
  de tile rasterizer; nenhum codigo de terceiro): tri c/ bbox
  cruzando borda do scissor mas provado sem pixel coberto (max da
  funcao de aresta nos centros do retangulo < limiar top-left) e
  rejeitado antes de pipe/gradientes. So provado fora = HUD seguro
  por construcao. Bench host stream combate: 20 rejeicoes/8000,
  tempo neutro (gate so bbox cruzando borda); contador tri_sat_rej
  no GS-FINE decide no Switch. Equivalencia test_tri_sat_reject
  on/off VRAM identica + golden D1195719 (test_gif rc0).
- Bandas eqcov (particao por cobertura) testadas e REVERTIDAS:
  large200 host 9,16->9,58ms (+4,6%, varredura de larguras+claim);
  sem ganho medido nao entra.
- Licencas (cacador GitHub 23/12): entra so MIT/zlib/BSD com prova.
  deko3d zlib (present passo1); eternal-ring MIT hibrido referencia;
  vcs_nx/celosia-nx referencia de arquitetura; crystal-engine GPL =
  SO ideia/classificacao GS->GPU marcada, NAO linkar/copiar sem
  Victor decidir GPL; Highway nao agora.

## Degraus GPU passo1+passo2 (23/12/2026, Victor "nos trinques")
- Passo1 present deko3d (zlib): present ja era deko3d staging desde
  v9, mas staging+tex unicos com espera do ultimo fence todo
  present. Novo anel de upload 3 frames (staging+tex por slot)
  atras de flag gs_deko_present (default OFF = caminho atual
  intacto, fallback framebuffer segue): slot reescrito so apos
  fence do submit de 3 atras (quarentena GT4; logica pura
  src/present/present_ring.hpp, prova host test_present_ring:
  escala/quarentena simulada GPU atrasada/frame byte-identico).
  Recomp ps2_switch_present.cpp (sem commit la): alocacao do anel
  so com flag, falha = ring off e present atual; overlay/direct
  seguem no staging/tex legados; VRAM unica autoridade, HUD
  intocado. Syntax Switch da TU rc0 (devkitpro restaurado backup).
- Passo2 classificacao GS->GPU desenhado em
  docs/PASSO2-CLASSIFICACAO-GS-GPU.md (classes por volume do log
  4pr0, invariantes, ordem de degraus; GPL so referencia marcada,
  nada linkado).
- Revisao GPT+Gemini incorporada no desenho: passo1 fundacao sem
  promessa de fps (present 2,2ms), fallback explicito no log
  (gs_deko_present ON/OFF/FAILED), telemetria separada
  deko-ring classify/submit/present/wait a cada 600 presents,
  marcos 0-5 e gates A-D pixel/golden/HUD/missao2 no passo2.
- Build unica trinques: filme 7fde9fb + SAT 211760e + passo1
  ba73a61. Headers sync ur_novo (gs_core/integration/present_ring);
  TUs recompiladas 1 por vez: gs_threaded_backend -O3,
  ps2_switch_present, ps2_ipu, ps2_ipu_native, mpeg2_decoder
  (flags compile_commands, devkitpro restaurado do backup
  devkita64); ar r+ranlib libps2_runtime.a 73 objs; relink manual
  comando build.ninja sem ninja; elf2nro --nacp, header HOMEBREW;
  strings gs_deko_present/deko-ring/tri_sat_rej/movie-census no
  ELF. NRO entrega-jogo/urban-trinques.nro sha256
  b9674fdfe315ae2deec7e51644290cf944d62e878637a0774ace4bef42445a80
  (90656824 B). urban.nro/proximo/p95 intocados. HUD intocado.
  NAO entregue ao Victor; flag gs_deko_present default OFF.

## Log wwxf (b9674fdf trinques): combate sem ganho real; filme resync HDR (23/12/2026)
- Combate mesmo clock (wwxf 1785/768 de 55s em diante; antes
  1581/460; 3vng a23a3f6e 1785/768 o run inteiro; 4pr0 8c581d97
  1581/460): janelas de 300 presents casadas setup~9,0-9,2k tri,
  shaded 440-505k: wall/present wwxf 65,8/68,9/70,0ms vs 3vng
  69,2/69,3/67,7; tfeed 56,5/60,0/61,9 vs 60,2/60,5/59,5; ttri
  33,3/36,0/41,1 vs 34,9/37,4/39,3; heartbeat combate vsync
  15,6 vs 15,8/s, gsw 96 vs 97%, fila 8/8, wait 31,8 vs 32,2.
  p50=33/p95=75 identicos (degraus de vsync). Veredito: SAT+pilha
  SEM ganho real mensuravel no combate. SAT rejeitou so 9-13
  tri/present (0,1% do setup, bench host ja dizia neutro). Pilha:
  pal_rebuilds 160-180 -> 103-120/present e tspr/px menor, mas
  absorvido na cena/ttri; wall e tfeed nao caem. Gargalo segue
  GS worker serial (setup ~9k tri + loop px), nao present.
- Filme wwxf: native OFF(mismatch) mismatch=8 served=5252
  fallback=3510 dup=0 serr=52 lead=16 mm=HDR@10769 bdec=i0/c4/f0/q7
  rec=B14,3/i0/c8/f0. Leitura: fantasma NAO era duplicado (dup=0;
  outcome-no-commit funcionou: served+fallback+compares+mismatch
  fecha no idx, sem o excesso 80-91). mm@10769 = ultimo dos 8
  (10762..10769), shift +1 consistente c/ gate9. serr = slice_errors
  do decoder nativo, crescendo 27->40->52 DEPOIS do OFF: worker
  continuava decodificando o filme inteiro sem consumidor (feed
  ignorava g_disabled) e a fila nunca drenava (note_bdec so popava
  seq==idx, peek early-return disabled): q=66407 registros (~51MB)
  acumulados no census final. lead=16 e so queued-bdec (worker
  16 MB a frente em contagem), nao mede shift. Offline tap host
  (chunk 4KB): 213623 registros, serr=0, dup=0 -- decoder limpo;
  o +1 e os serr online vem do feed DMA (lookahead/skip-range),
  nao do decode. NVDEC GPL segue nao integrado (decisao Victor).
- Correcao no recomp (sem commit la; ps2_ipu_native.{h,cpp},
  ps2_ipu.c nb 192->256 p/ census nao truncar mm): (1) resync HDR:
  mismatch de header dropa o registro frontal deslocado e offseta
  a seq efetiva (eff=seq-drops, teto 64 resyncs, census resync=);
  forca COMPARE (compared=0), SERVE so apos 2000 compares de pixel
  limpos -- drop na direcao errada so mismatcheia de novo e o
  orcamento de 8 desliga como hoje; (2) re-ganhar SERVE re-ganha o
  orcamento de mismatch (fantasma por GOP nao acumula ate OFF);
  (3) OFF de vez: feed_bits vira no-op, worker nao decodifica,
  fila/input limpos (libera os ~51MB e o core); reset reabilita;
  (4) note_bdec drena stale (eff<=idx), frente velha nao trava a
  fila. HUD/GS intocados, sem build NRO nesta frente.
- Prova host (decoder real + ipu_tap_final.bin, ps2_ipu_native.cpp
  linkado): baseline 213623 registros serr=0 dup=0; avanco 100
  BDECs alinhados; HDR mismatch injetado -> resync=1, peek raw
  seq=102 eff=101=idx, modo COMPARE; +7 mismatches -> OFF q=0;
  feed apos OFF nao muda q/decblocks/serr; reset+stream limpo =
  213623/serr0 identico ao baseline (equivalencia de registros).
  test_ipu_native_resync (helpers) + test_ipu_native_dup OK;
  sintaxe host ps2_ipu.c rc0. Proximo log decide: resync>=1 e
  served crescendo alem de ~5,3k = filme nativo recuperado;
  serr parando apos OFF confirma o corte de feed.
- Passo2 marcos2+3 host (23/12, Victor "agora vamos nessa gpu"):
  classifier puro gpu_classifier.hpp (familias por estado, recusa
  com bit contado, chave de batch; flat/iip nao quebra batch --
  1a versao submetia 42x p/ 58 tris, corrigido p/ 3 submits),
  survey GS-SURVEY/GS-SURVEY-REJ no backend (prims+bbox_px por
  familia, elegivel tier1, recusa px por motivo, runs ge8/ge32,
  classify_us amostrado; bench host classify+note ~24ns/prim),
  draw opaco tier1 atras de gs_gpu_opaque_tri default OFF (tri sem
  TME ABE0 sem atest/fbmsk/FBA/DATE FRAME CT32 Z24/Z32 ou sem Z;
  sprite/HUD CT24-Z16 software), batch+barreiras de ordem, sink
  recusa/ausente = replay CPU contado. FBA/SCANMSK/DTHE agora
  rastreados so p/ recusar (core ignorava). Prova: test_gpu_
  classifier pixel a pixel VRAM identica CPU vs sink-modelo
  (seed/merge) vs replay vs sem-sink, test_gif rc0 golden
  D1195719. Modelo nao prova raster Tegra: gate A CRC A/B no
  Switch antes de expandir. Sem build NRO; falta sink deko3d +
  fiacao flag no recomp + sync headers.
- Candidato urban-gpu (23/12/2026): filme resync 8bf33aa + passo2
  survey/classifier 204ad35 sobre trinques. Headers sync ur_novo
  (gs_core/integration + gpu_classifier/gpu_draw/gpu_model novos;
  GsStats mudou tamanho = recompilar TODAS TUs que veem o header,
  licao ABI: so gs_threaded_backend inclui, mas recompiladas as 5
  do padrao trinques: threaded -O3, present, ps2_ipu.c,
  ps2_ipu_native, mpeg2_decoder; compile_commands + -I ur_novo,
  sem isso gs/clut.hpp nao resolve). ar fresco 73 objs, relink
  manual build.ninja sem ninja (exportar DEVKITPRO, specs exige),
  elf2nro --nacp HOMEBREW, strings GS-SURVEY/gs_gpu no ELF.
  Survey ON default, gs_gpu_opaque_tri OFF sem sink deko3d (nao e
  draw real). NRO entrega-jogo/urban-gpu.nro sha256
  c92ca133c0ec26afaae52d27b82afc3dded6cd2e1d43924981cd8a67830f3f07
  (90669112 B). Testes host rc0 test_gif golden D1195719 +
  test_gpu_classifier + test_ipu_native_resync. Anteriores
  intactas, HUD intocado, NAO entregue.

## Log mkhy (c92ca133 urban-gpu): filme resync provado devolve orcamento (23/12/2026)
- Census mkhy: native OFF(mismatch) served=27970 (era 5252 no wwxf)
  fallback=22523 mismatch=8 resync=12 dup=0 serr=46 decblocks=64548
  mm=HDR@64534 bdec=i0/c63/f0/q12 rec=B0,4/i0/c2/f0, lead negativo
  so porque idx passou do OFF (feed cortado funcionou: serr/decblocks
  congelados em todos os census seguintes, q=0). Resync FUNCIONOU;
  quem desligou foi o orcamento: re-ganhar SERVE+orcamento exigia
  2000 compares limpos consecutivos e o fantasma do feed DMA recorre
  antes disso no fim do filme. Conta no OFF: idx=64535 = served
  27970 + fallback 22523 + compares ~14030 + mismatches 12; inicial
  + 4 re-ganhos = 10000 compares, sobram ~4000 compares limpos entre
  os 8 mismatches finais (~500/fantasma) -- cada resync realinhou e
  verificou pixel, mas os 8 acumularam ate OFF. Nao era desalinhamento
  permanente (seriam 8 consecutivos, ~0 compares entre) nem dup.
- Correcao no recomp (sem commit la; ps2_ipu_native.{h,cpp}, GS/GPU
  intocados, NVDEC GPL nao integrado): resync HDR provado por 128
  compares de pixel limpos devolve 1 do orcamento (census refund=) e
  re-ganha SERVE nos mesmos 128 (decoder ja provado pelos compares
  do run; 128 so re-prova alinhamento; todo MB servido segue com
  check HDR + spot-check pixel a cada 4096). So o resync mais recente
  e reembolsavel: fantasma dentro da janela de prova continua
  acumulando e tempestade/desalinhamento permanente queima 8 e
  desliga como antes. Mismatch PIX: sem refund, limiar estrito 2000.
  Teto de resyncs 64 -> 262144 (sanidade > 213623 registros do filme;
  a 12 resyncs em idx 64535 com intervalo encurtando, o teto 64 seria
  o proximo OFF; a guarda real e o orcamento nao-provado).
- Prova host: test_ipu_native_resync estendido (padrao mkhy 40
  fantasmas a cada 500 compares sem acumular; tempestade a cada 50
  desliga; PIX/HDR-sem-drop estritos) + test_ipu_native_dup OK.
  Full-path decoder real + ipu_tap_final.bin + matrizes SETIQ fixas
  (sem elas o parse ES le lixo de heap e pixel diverge entre resets,
  contagem igual): baseline 213623 registros serr=0 dup=0; injecao
  HDR a cada 500 BDECs x40 = resync=40 refund=40 mismatch=0
  served=14836 sem OFF, conta fecha idx=213583 (cada injecao consome
  2 registros/1 idx); tempestade a cada 50 = OFF mismatch=8 refund=0
  q=0; reset+stream limpo = hash de registros identico ao baseline
  (equivalencia). Sem build NRO nesta frente. Proximo log decide:
  refund ~= resync, mismatch baixo, served alem de 27970 e native on
  ate o fim do filme = fechado; serr segue >0 (fantasma do feed DMA
  continua existindo, so nao desliga mais o nativo).

## 23/12/2026 -- Passo2 redesenho por tiers (log mkhy, tarefa A)

- Log c92ca133 present=3000: elig=0, blendtri 8,62M prims/2,056B
  bbox_px, sprconst 36,9k/1,259B, sprtexop 710k/1,026B. Tier1
  opaco era familia vazia; combate real = tri IIP+TME+FGE+ABE com
  ALPHA=0xa identidade (blend que nao mistura), HUD = sprite
  T4HH blend real 0x44 em CT32 (CT24/Z16 nao protegia sozinho).
- Tiers atras de flag default OFF: T1 gs_gpu_opaque_tri (mantido),
  T2 gs_gpu_sprite (const/texop CT32, blend identidade, atest
  Keep; indexado/blend real = HUD software), T3
  gs_gpu_texblend_tri (T4/T8 MODULATE/DECAL + blend identidade +
  fog + atest Keep). Blend real/HIGHLIGHT/fonte CT-T8H-T4H/
  atest fail!=Keep/fbmsk/feedback = tier 4, recusado contado.
  CPU ignora fog/TEX1: modelo/sink tambem (nearest, sem fog) p/
  pixel-identico; fog/FOGCOL/TEX1 viajam e sao medidos. Elegivel
  e subconjunto do que a CPU desenha; strict golden nao desvia.
- Feedback agora pela regiao UV amostrada + wrap (textura inteira
  superestimava: survey mede feedback_whole_only). Survey novo
  GS-SURVEY tier1/2/3/0 + REJ que bloqueia T1-T3 + SUB1/SUB2
  (equacao A/B/C/D, tfx, textura/CLUT, z, atest, feedback, fog,
  TEX1, clamp): proximo log decide tier 4. Batch carrega estado
  completo + snapshot CLUT; sink de tier limitado recusa outro
  tier (replay CPU contado) -- conversao do sink deko3d (tarefa
  B) precisa gate por st.tier antes de ligar flag. Replay restaura
  estado capturado e redesenha pelo caminho CPU exato.
- Prova host test_gpu_classifier rc0 (Release+ASan/UBSan): stream
  familia real identico palavra a palavra VRAM em flags OFF,
  T2+T3+modelo (9 submits, div2=9 div3=32), replay do 1o submit,
  sem sink, so T2; strict nao desvia. test_gif rc0 golden
  D1195719 intacto; test_gpu_sink_plan (B) rc0 com batch novo.
  Modelo prova formula inteira/batch/ordem/seed/merge, nao Tegra
  nem fps. Sem build NRO; filme/sink intocados; flags nao fiadas
  no recomp; gate A no Switch pendente.

## Motosserra GPU fiada: urban-gpu2 00df92f6 (23/12/2026, aprovacao Victor)
- Gate de tier em gpu_plan_from_batch_gated: T1 tri opaco, T3 tri
  indexado T4/T8 MODULATE/DECAL blend identidade (abe off exato)
  atest Keep discard shader fog off (core ignora) CLUT snapshot,
  T2 sprite const quad cobertura CPU exata + texop CT32 so
  alinhado UV 1:1 (fora = SpriteAlign). Blend real/clamp region/
  tier fora/HUD indexado recusam contado -> replay CPU.
- Fiacao recomp: headers sync ur_novo (+gpu_sink_plan/tfx/platform
  deko3d_sink, orfa removida), CMake TU sink + -I ur_novo,
  MakeDefault le flags arquivo gs_gpu_opaque_tri/gs_gpu_sprite/
  gs_gpu_texblend_tri default OFF; ON+present deko -> sink dono no
  backend install_gpu_sink tiers, init falhou log nomeado tiers
  OFF nunca ON sem sink; GS-GPU-SINK no diag 300 presents;
  on_dead -> noteQueueDead.
- Build sem stale: threaded -O3 + ps2_ipu_native (refund filme
  78a893d) + deko3d_sink -O2, ar fresco 74 objs, relink manual,
  elf2nro nacp; strings gs_gpu/GS-GPU-SINK/tier no ELF. devkitPro
  restaurado do backup (VM restart apagou /opt).
- Testes host rc0: test_gif golden D1195719, test_gpu_classifier,
  test_gpu_sink_plan (+tier_gate, ASan/UBSan). NRO
  entrega-jogo/urban-gpu2.nro sha256
  00df92f68d3939813a49dfb159d4bc2db91b2e75af3a45e0df58c3dc279fc544
  (90710072 B). NAO entregue ao Victor; gate A Switch pendente:
  ligar flags uma a uma (T3/T2 volume real; T1 elig=0), mesmo
  clock/cena, HUD 100%, missao 2, diverted=submit+fallback.

## urban-gpu2-on: T2/T3 ligados por padrao (23/12/2026)
- Victor nao conseguiu baixar os arquivos de flag: MakeDefault
  (recomp gs_threaded_backend.cpp, arvore suja sem commit la)
  liga gs_gpu_sprite (T2) + gs_gpu_texblend_tri (T3) por padrao,
  sem arquivo; arquivo gs_gpu_off desliga tudo (log nomeado);
  T1 gs_gpu_opaque_tri segue opt-in por arquivo (elig=0 mkhy).
  Sink init falhou/sem present deko = log nomeado, tiers OFF,
  CPU segue; recusa = replay CPU contado; HUD software, VRAM
  unica autoridade.
- Build sem stale: TU threaded -O3 (+-I ur_novo) recompilada,
  ar 74 objs, relink manual bin/urban-gpu2-on.elf, elf2nro nacp;
  strings gs_gpu_off/default ON/GS-GPU-SINK no ELF. devkitPro
  restaurado do backup (/opt apagado de novo).
- NRO entrega-jogo/urban-gpu2-on.nro sha256
  9bab518cba093395ed2c96c6d473e7e8eef2a9d2042f8376c3a67739685fdd6e
  (90710072 B). Gate A no Switch pendente: log deve mostrar
  sink=deko3d ON sprite=1 texblend_tri=1 sem nenhum arquivo,
  HUD 100%, missao 2, diverted=submit+fallback, present p50/p95
  mesmo clock/cena.

## urban-gpu3: ordem de init do sink GPU (log u4kk, 23/12/2026)
- Build 5cc01f5 (urban-gpu2-on 9bab518c) no Switch do Victor:
  boot "gs_gpu flags ON (t1=0 t2=1 t3=1) sem present deko3d:
  tiers OFF, CPU segue" -- T2/T3 default ON mas NENHUM submit.
  Sessao 734,7s, present p50/p95/p99 50/75/75ms, fila mediana
  2/8 (cheia em ~33% das janelas), clocks 1020/307 -> 1581/460
  (nao comparavel com 1785/768). Veredito Victor na tela:
  "Igual" em combate/HUD/cutscene, sem ganho sentido --
  confirma tiers OFF, nao e veredito sobre o sink.
- Causa raiz: ordem de boot. GS ctor -> GSThreadedBackend::
  MakeDefault() constroi o backend ANTES de
  PS2Runtime::initialize() chamar ps2_switch_present::
  initialize(); device/queue/gpuPresentReady() ainda nulos.
  Correcao minima (recomp gs_threaded_backend.cpp, arvore suja
  sem commit la): MakeDefault chama
  ps2_switch_present::initialize() antes de checar -- idempotente
  (early-return se deko/fb prontos; 2a chamada no PS2Runtime so
  reloga diag flags), seguro ali (libnx/nwindow de pe antes do
  main). Falha loga motivo separado: "sem present deko3d
  (init=%d device=%d queue=%d ready=%d)". force_sw_present =
  init=1 device=0, tiers OFF nomeado. T2/T3 default ON sem
  arquivo, gs_gpu_off desliga, T1 opt-in: inalterados.
- GS-GPU-SINK confirmado no diag do backend (present <=3 e a
  cada 300, so com sink instalado): submits/tris/seed/readback/
  submit_us/wait_us + recusas z32/blend/tex/dead/notready/tier;
  fallback replay contado no GS-SURVEY (diverted/submit/
  fallback_replay). HUD software, VRAM unica autoridade.
- Build sem stale: so a TU threaded mudou (sem header/ABI novo);
  recompilada -O3 (compile_commands + -I ur_novo), ar 74 objs,
  relink manual (DEVKITPRO exportado), elf2nro nacp; strings
  sink ON/init=/GS-GPU-SINK/gs_gpu_off no ELF e TU referencia
  ps2_switch_present::initialize. devkitPro restaurado do backup
  (/opt apagado de novo, VM restart).
- Testes host rc0: test_gif (golden D1195719), golden_crc
  D1195719, test_gpu_classifier, test_gpu_sink_plan.
- NRO entrega-jogo/urban-gpu3.nro sha256
  c1f70d49c122238fabe71c2a3a5b00cf9564df0f57cd512fcfea9099f4c1ff33
  (90710072 B). NAO entregue ao Victor; gate A pendente: boot
  deve mostrar "gs_gpu sink=deko3d ON sprite=1 texblend_tri=1",
  GS-GPU-SINK submits>0, HUD 100%, missao 2, diverted=
  submit+fallback, present p50/p95 mesmo clock/cena (1785/768).

## urban-gpu3 TRAVOU o Switch — GPU OFF por padrão (23/12/2026)
- Victor: build c1f70d49 (T2/T3 default ON, sink engatado) travou o
  Switch, precisou reiniciar. Sem log do travamento ainda.
- Auditoria sink: fence wait síncrono 2s no GS worker por batch
  (stall repetido = fila 8/8, tela congelada); fila compartilhada
  com present só serializa submit (record cmdbuf próprio ok);
  initialize() idempotente conferido (sem recursão/recriação);
  textura sem flag UsageTexture não é causa (flag nem existe nesta
  versão deko3d). Suspeitos restantes sem prova: fault GPU no
  draw/copy depth ZF32, descriptor/uniform layout, shader.
- Segurança: T2/T3 voltam OFF por padrão (opt-in gs_gpu_on/flags,
  gs_gpu_off desliga), watchdog fence >250ms desliga sink com
  replay CPU contado. Nenhuma build GPU ON sem prova nova.
- Build segura urban-segura.nro sha256 f33e7b67 (90710072 B):
  GPU OFF padrao, watchdog dentro, testes host rc0 golden
  D1195719. Ressalva log ramo OFF diz "arquivo gs_gpu_off"
  mesmo sem arquivo (default OFF) -- nao concluir arquivo no SD.

## urban-gpu4: causa do fence do gpu3 provada; default ON bloqueado (23/12/2026)
- Log xull (c1f70d49): sink ON sprite=1 texblend=1; present2
  tier2 sprite const 2/524288px recusado refuse_z32 (zpsm Z32
  0x30, zte ALWAYS + zmsk sem escrita = depth irrelevante);
  present300 submits=1 tris=20 seed_kb=2240 (640x448 cor+depth)
  wait_us=2000046 fence timeout 2s dead=1, refuse_dead depois;
  jogo seguiu em CPU ate ~70s (present1445, pc missao2), log
  corrompe no fim. Victor: travou o Switch, reiniciou.
- CAUSA RAIZ (provada por codigo+licao anterior, nao por chute):
  faltava dkQueueFlush no submit do sink. SubmitCommands/
  SignalFence so anexam ao cmdbuf interno da fila; flush=true do
  SignalFence e flush de cache, nao kickoff -- licao ja provada
  do card (gs_card_deko.cpp v16.4/§8.100, tela preta v16.3).
  Present nunca sofre: PresentImage/Flush apos cada submit.
  Sink esperava o fence sincrono no GS worker (thread do
  present direto): nada empurrava a fila, timeout 2s certo.
  Agravante: on_dead declarava a fila COMPARTILHADA do present
  morta; fallback framebuffer falhou (swapchain dono do
  nwindow), presents pararam = tela congelada com jogo em CPU.
  Nao foi shader/descriptor/depth ZF32/textura: o trabalho nem
  saiu da fila (tex_kb=0, 20 tris, queue sem erro reportado).
- Correcoes gpu4: dkQueueFlush apos submit+signal; fila PROPRIA
  do sink no device do present (Graphics|Compute, 1MB cmdmem,
  padrao card/present; falha = init false/CPU, nunca fila
  compartilhada); on_dead so loga, nunca noteQueueDead;
  watchdog fence 250ms (timeout curto, sink morre contado,
  replay CPU, present intacto); barreiras copy->draw e
  draw->readback DkBarrier_Full; Z32 com depth irrelevante
  (gpu_plan_depth_needed: so zwrite ou ztest func!=ALWAYS)
  desenha sem depth -- tier2 fullscreen do present2 submete.
  GS-GPU-SINK ganhou ownq=.
- BLOQUEIO HONESTO default ON (direcao agente3): seed/readback
  por batch + fence sincrono por batch segue sendo o padrao
  errado de performance. RT persistente + ring async 3 slots +
  submit agregado por barreira + batch pequeno em CPU +
  materializar/invalidar so em xfer/present/feedback exige
  interface nova no core (hoje contrato submit=materializado
  ao voltar; flush_gpu_batch com batch vazio nem chama o sink,
  logo barreira nao chega ao sink; CPU prim/xfer escrevem VRAM
  sem invalidar RT) e prova host pixel/golden do modelo com
  invalidacao. Sem essa prova, GPU default ON NAO sai: gpu4
  mantem opt-in gs_gpu_on/flags, gs_gpu_off desliga, T1 opt-in,
  HUD software, VRAM unica, fallback contado. Proximo passo e
  a refatoracao com modelo host provado, nao ligar o padrao.
- Prova host rc0: test_gpu_sink_plan (Z32 irrelevante passa,
  Z32 com teste/escrita recusa), test_gpu_classifier,
  test_gif golden D1195719 (compilados -O1 sem ASan; build
  CMake ASan do classifier nao terminou em 13min e foi parado).
  TU sink Switch compila+linka (tools/build_deko3d_sink_switch.sh,
  nm: dkQueueFlush/dkQueueCreate referenciados).
- Build urban-gpu4.nro sha256 d8898abc (90710072 B, HOMEBREW,
  entrega-jogo/, NAO entregue): TUs sink -O2 + threaded -O3
  recompiladas sem stale (headers gpu_sink_plan/deko3d_sink
  mudaram ABI do Config; unicas TUs que os incluem), ar 74 objs,
  relink manual build.ninja (+-lnx -lm), elf2nro --nacp,
  strings opt-in/ownq/sink-dead no ELF, sem "default ON".
  Log esperado sem arquivo: "gs_gpu OFF (default; opt-in
  gs_gpu_on)"; com gs_gpu_on: sink ON sprite=1 texblend_tri=1,
  GS-GPU-SINK ownq=1 submits>0 wait_max_us<<250000 dead=0,
  refuse_z32 sem o clear fullscreen; se dead=1, presents
  CONTINUAM (fila propria) e replay CPU contado.

## urban-gpu5-on: truques P0/P1 dos ports, GPU ON padrao (23/12/2026)
- Victor: "So builda depois dos agentes acabarem" + GPU ligada.
  Agentes: ports >30fps (GT4 60 stock MIT, Naruto 50, MC2 ~45-50,
  Scooby 50-60, Celosia ate 60; GPL so ideia) e truques deko3d
  (RT residente, fence async ring 3, submit por barreira, batch
  pequeno CPU, nunca readback por draw).
- Aplicado agora (minimo seguro, semantica intacta): T2/T3 ON por
  padrao sem arquivo (gs_gpu_off desliga, T1 opt-in); dkQueueFlush
  + fila propria (gpu4); watchdog fence 250->100ms (timeout curto
  desliga sink contado, replay CPU, present intacto); limiar de
  batch (gpu_plan_worth_gpu: regiao >=32k px, ou >=8k px com
  >=64 tris; menor = recusa SmallBatch contada, CPU rasteriza --
  seed/readback/fence custam mais que poucos kpx); seed-skip
  full-cover (quad unico cobrindo a regiao, sem blend/atest:
  seed cor pulado; depth idem ALWAYS+escrita/irrelevante;
  GEQUAL/blend/atest seguem semeando). GS-GPU-SINK ganhou
  seed_skip= e refuse_small=.
- LIMITE HONESTO: RT residente entre batches + ring async +
  submit agregado NAO entrou: sem epoch/invalidacao do core,
  CPU prim/xfer escreve VRAM sem invalidar RT = segunda
  autoridade. RT ja e alocado 1x no init; seed/readback seguem
  sincronos por batch grande (bbox apenas). Ganho so se le no
  log do Switch mesmo clock/cena: submits/seed_skip/refuse_small/
  wait_max_us + present p50/p95; HUD software, VRAM unica.
- Prova host rc0: test_gpu_sink_plan (ports_tricks limiar +
  seed-skip), test_gpu_classifier, test_gif golden D1195719.
- Build urban-gpu5-on.nro sha256 23e36245 (90714168 B, HOMEBREW,
  entrega-jogo/, NAO entregue): headers sync ur_novo, sink -O2 +
  threaded -O3 -I ur_novo recompilados sem stale, ar 74 objs,
  relink manual DEVKITPRO, elf2nro --nacp, strings default ON/
  watchdog 100ms/refuse_small/seed_skip no ELF.

## urban-gpu6-on: crash gpu5, bring-up estagios (23/12/2026)
- Log zemb (gpu5 23e36245): sink dead=1 submits=1 tris=2
  wait 100ms watchdog, refuse_dead=415, p50 75 clock baixo
  1020/307. Victor: jogo FECHOU. Causa alem do sink: fault GPU
  no 1o submit envenenou o device -- fila do present morreu
  3,68s (staging fence timeout), fallback framebuffer falhou,
  presents pararam, log acaba 15,8s.
- Auditoria vs card: 1o submit era clear fullscreen abe=false;
  FS unico dual-source out1 com blend desligado e sem blend
  state (card: FS single/dual separados, dual so com blend+
  Src1); gl_FragDepth incondicional com depth off (VS ja emite
  z01); ZF32 Usage2DEngine anexado sem uso (card depth so
  UsageRender); barriers sem L2/Shader/Descriptors/Zcull;
  desc_mem nao zerado.
- Correcoes: FS single novo (sem out1/FragDepth) p/ sem blend
  ou dst Zero/One, dual so abe+Src1/InvSrc1; FragDepth fora
  dos dois; depth so anexa se use_z/zwrite; barriers Full com
  5 invalidates; desc zerado; vtx buffer min 256B.
- Bring-up no init antes de tier: 1 fence vazio, 2 clear+
  readback magenta verificado, 3 draw quad single-FS+readback
  verde verificado; falha = init false tiers OFF CPU, estagio
  em GS-GPU-SINK bringup=. GPU T2/T3 ON padrao mantido.
- Prova: sink Switch compila+linka; test_gpu_sink_plan rc0;
  build manual sink+threaded ar+relink build/switch (ninja
  switch-rel era arvore incompleta 9997 alvos, parado),
  elf2nro --nacp, strings bringup no ELF.
- Build urban-gpu6-on.nro sha256 1267ba01 (90480696 B,
  entrega-jogo/, NAO entregue). Log esperado: bringup=3,
  submits>0 dead=0; se bringup<3, erro nomeia estagio.

## urban-gpu7-segura: log 8tkg gpu6, present morto (23/12/2026)
- Log 8tkg (gpu6 1267ba01): bringup1 fence vazio passou,
  bringup2 clear+readback fence timeout 0,59s, tiers OFF; depois
  present staging fence timeout 3,44s, framebuffer fallback
  FAILED (swapchain dono do nwindow), presents skipped,
  present_n=0 ate 13,7s -- tela preta, jogo CPU segue, sem
  GS-GPU-SINK final. Victor: "Quebrou alguma coisa ai".
- Causa: primeiro trabalho grafico real na fila PROPRIA (2a
  DkQueue Graphics|Compute no device do present) faultou e
  envenenou o device inteiro -- fila propria nao isola fault.
- Correcao: fila COMPARTILHADA do present sob queueSubmitMutex
  (padrao provado do card), slot de comando+fence proprios por
  estagio de bring-up, timeout bring-up 1s (watchdog batch
  100ms). GPU ON so provada: default OFF, opt-in gs_gpu_on ate
  bringup=3 + submits>0 em log do Switch.
- Prova host rc0: test_gpu_sink_plan, test_gpu_classifier,
  test_gif golden. Build sink -O2 + threaded -O3, ar 74,
  relink libdeko3d (nao debug), elf2nro --nacp, strings ELF.
- Auditoria: bringup2 tambem alinhado ao padrao provado
  (state completo bound antes do clear, copy dst na base do
  staging). Suspeitos restantes se bringup2 faultar na fila
  compartilhada: clear/copy em si -- bissectar 2a clear-only,
  2b copy-only; registrar cbDebug no device do present.
- Build urban-gpu7-segura.nro sha256 dd3099be (90685496 B,
  entrega-jogo/, NAO entregue).

## urban-gpu8-on: GPU ON padrao + barra especial (23/12/2026)
- Log p57f gpu7 segura: present 50/75 normal, GPU OFF. Victor
  quer GPU ligada e salto: T2/T3 ON por padrao sem arquivo
  (gs_gpu_off desliga, T1 opt-in), fila compartilhada do present
  + mutex (c0e72bd), bringup 3 estagios, watchdog 100ms, HUD
  software. Gate: bringup=3 + submits>0, p50<=40 p95<=55 mesmo
  clock; tela preta/watchdog = rollback.
- Barra especial lisa (eden-hud9 255 uniforme) = mesmo pal_raw
  tri iip generico do HP branco, corrigido 91f703d. Prova nova
  test_special_bar_segmented: quad T8 segmentado CT24/Z16
  generico == CT32/Z24 direto pixel a pixel, gradiente iip.
  Se ainda lisa no Switch, trace pixel especial antes de mexer
  na formula de modulacao (saturacao vc>128 e GS correto).

- 23/12/2026 gpu8-on TRAVOU Switch de novo (fila compartilhada+mutex+bringup3+watchdog insuficientes). GPU OFF DEFINITIVO: t1/t2/t3=false no recomp, nenhum arquivo liga, so volta apos bringup isolado provado sem risco present. Build urban-segura2.nro 94be74af 90681400B gpu7 base+barra segmentada CPU, test_gif rc0 golden D1195719, strings OFF DEFINITIVO sem default ON. NAO entregue.
- 23/12/2026 prova isolada GPU (Victor: "pq nao testa assim primeiro? sem ela eu ja sei que roda"): run_isolated_gpu_bringup no sink -- target proprio 64x64, fila present+mutex+flush, fence timeout 500ms/estagio (1 fence vazio, 2 clear magenta+readback, 3 draw quad verde+readback), log GS-GPU-BRINGUP por estagio, NAO toca VRAM/present, NAO instala sink, tiers OFF, jogo segue CPU igual segura2. Fiado no boot do recomp (MakeDefault). Build teste urban-bringup-teste.nro 8e4fbe5f 90689592B, sink compila+linka Switch, test_gif rc0. NAO entregue. Gate: log stage=3/3 + present normal = GPU desenha isolado; stage<3 nomeia culpado sem tier ligado.
- 23/12/2026 prova bringup v2 (log lqsr stage2 64x64 travou):
  RT proprio 640x448 como card/sink, stage2a clear-only padrao
  present (bind+scissor+clear, sem viewport/raster/color/depth
  extras), stage2b copy-only padrao card (barrier+copy), stage3
  draw 640x448; staging 2MB, verts/uniform apos readback.
  Sink -O2 Switch (sync ur_novo recomp), ar 74 objs, relink
  manual build/switch/bin libdeko3d (nao debug), elf2nro --nacp,
  strings stage2a/stage2b/640x448 no ELF, test_gif host rc0.
  Build entrega-jogo/urban-bringup2-teste.nro sha256 7d97707e
  (90689592 B, HOMEBREW). NAO entregue. Gate: log stage2a ok +
  stage2b ok + stage3 ok = GPU desenha isolado; falha nomeia
  clear vs copy vs draw sem tier ligado, jogo segue CPU.
- 23/12/2026 gate GPU automatico (Victor): bringup isolado v2
  (RT 640x448, stage2a clear-only/2b copy-only/stage3 draw) roda
  no boot do recomp (MakeDefault); stage=3/3 -> T2/T3 sink liga
  sozinho nesta build (fila present+mutex+flush, watchdog 100ms,
  batch pequeno CPU, seed-skip full-cover, recusa=replay CPU);
  stage<3/sem present/init falhou -> tiers OFF, jogo CPU. Arquivo
  gs_gpu_off forca CPU e PULA o bringup (escape nao trava no
  teste). Sink init bringup alinhado 640x448 (rect/copy/scissor/
  viewport/quad/transform; era 64x64) e sincronizado ur_novo
  recomp (diff vazio). Build: threaded -O3 + sink -O2 Switch sem
  stale, ar 74 objs, relink manual build/switch/bin libdeko3d
  (nao debug), elf2nro --nacp, strings gate/stage2a no ELF,
  test_gif host rc0. Restart da VM no meio do link apagou
  /opt/devkitpro e truncou o 1o ELF: devkitpro restaurado do
  backup local e relink refeito (ELF 177453288 B valido).
  Build entrega-jogo/urban-gpu-gate.nro sha256 16eb5abd
  (90693688 B, NRO0). NAO entregue. Gate no Switch: log
  stage=3/3 + sink ON + submits>0 dead=0 + present normal =
  GPU ligada; falha nomeia estagio e jogo segue CPU;
  gs_gpu_off = CPU forcado sem bringup.
- 23/12/2026 log z721 gate: stage2a clear OK, stage2b copy-only
  timeout 500ms na fila do present; copy pendurado envenenou os
  presents seguintes (staging fence timeout, fallback FAILED,
  tela preta/comandos travados) mesmo com tiers OFF. Correcao:
  bringup E sink em device+queue PROPRIOS (own_device; fault
  morre no device do sink, present intacto), DkCopyBuf tight
  rowLength/imageHeight=0 (padrao present provado) em seed/
  readback/tex/bringup. Gate inalterado: tier so apos stage3/3,
  falha = CPU com present vivo. Build threaded -O3 + sink -O2,
  ar 74, relink libdeko3d, elf2nro --nacp, strings device
  proprio/stage2b no ELF, test_gif rc0. Build
  entrega-jogo/urban-gpu-gate2.nro sha256 6de7d184 (90726456 B).
  NAO entregue. Gate Switch: stage=3/3 + sink ON submits>0
  dead=0 = GPU desenhando; stage<3 = CPU e present NORMAL
  (sem tela preta) prova isolamento.

## urban-gpu-rt2: clamp region + seed/merge nas bboxes (23/12/2026)
- Log 02rt (rt): present 50/100/150, GPU2% CPU98%, submits=1155
  tris=23028 tex_kb=0, seed/readback 2,58GB, hits=0,
  mat=inval=epoch_seed~1155, refuse_small=146068,
  refuse_tier=1179493, merge_us=65,6s seed_us=14,3s.
  Diagnostico provado: classifier garante blend identidade,
  T3 so T4/T8 tfx<=1, T2 so CT32 => TierGate/BlendReal~0;
  SpriteAlign<=prims T2 (diverted-div_tier3=13896) => >=98%
  do refuse_tier era ClampMode REGION_REPEAT (wms/wmt>1).
  Aceito era ~20 tris bbox uniao fullscreen: seed+merge
  640x448 cor+depth por batch, e recusa seguinte materializava
  +invalidava o epoch (hits=0).
- Correcoes (23d4382+448bbbc): mode2 REGION_CLAMP e mode3
  REGION_REPEAT no plano+shader (MIN/MAX bits 4/14/24/34,
  gpu_wrap_axis == WrapAxis CPU, teste exaustivo; regiao fora
  da textura recusa ClampMode), contadores refuse separados
  batches/prims no log, seed/dirty/readback/merge/hit so nas
  bboxes dos tris (listas de retangulos), worth sobre area
  util, zwrite exige seed depth nos subrects (merge sem seed
  devolvia lixo no Z nao coberto), cache decode textura LRU8,
  wrap fora da chave de textura. HUD software, watchdog,
  fallback replay, golden intactos.
- Prova: test_gif+test_gpu_classifier+test_gpu_sink_plan rc0,
  golden_crc D1195719, sink Switch compila+linka, sync ur_novo
  diff vazio, threaded -O3 + sink -O2, ar 74, relink manual
  libdeko3d (nao debug), elf2nro --nacp, strings refuse_clamp
  no ELF. Build entrega-jogo/urban-gpu-rt2.nro sha256 0d1f0aeb
  (90714168 B). NAO entregue, aguardando revisao IA.
- Gate log esperado: refuse_clamp~0, refuse_tier despenca,
  batches/tris sobem (T3 texturizado, tex_kb>0), hits>0,
  mat<<batches (def_batches/mat alto), seed_kb/readback_kb
  por tris muito menores, merge_us/submit despenca; dead=0.

## urban-gpu-rt3: teto textura 1024 (23/12/2026)
- Log z1hu (rt2): present 50/75/100, refuse_clamp=0 (clamp
  region pegou), mas refuse_tex=416464, tex_kb=0, seed/readback
  1,87GB, submits=837 tris=16668 (so sprite const), hits=0,
  mat=inval=837, merge_us=41,9s. Diverted T3=571351 prims,
  fallback_replay 416761 batches/571690 prims: batch ~1 tri
  (clamp_reg muda por prim, state_key quebra).
- Causa provada: tex0_2 do combate = T4 tw=9 th=10 = atlas
  512x1024; teto do sink era 512x512 => TexTooBig em tudo.
  TW/TH GS <=10, teto 1024x1024 cobre toda textura GS.
- Correcao (99a4b03): kGpuTexMax 1024x1024 (staging tex
  4MB/slot, tex_image 1024x1024), contadores
  refuse_textoobig/refuse_texpsm batches/prims separados,
  cache decode LRU com teto de bytes (2M px) alem de 8
  entradas, teste validate 512x1024 T4 e 1024x1024 aceitos.
  Risco declarado: decode 512k texels + upload 2MB por troca
  de textura/barreira que limpa cache (tex_dec/tex_up no log
  decidem); merge/readback por materializacao segue custo
  (present le VRAM), RT->present direto e o degrau seguinte.
- Prova: test_gpu_sink_plan rc0 (novo), golden D1195719
  (binario anterior; constante so afeta validate),
  classifier/test_gif nao rebuildados (maquina disputada,
  ASan compile morto), sync ur_novo diff vazio, threaded -O3
  + sink -O2 Switch (devkitpro do backup, VM restart apagou
  /opt), ar 74 sem duplicata, relink libdeko3d, elf2nro
  --nacp, strings refuse_textoobig no ELF, NRO0.
  Build entrega-jogo/urban-gpu-rt3.nro sha256 482ab69b
  (90746936 B). NAO entregue, aguardando revisao IA.
- Gate log esperado: refuse_textoobig=0, tex_kb>0,
  batches/tris sobem ordens de magnitude (T3 texturizado),
  hits>0, mat<<batches, tex_dec/tex_up baixos vs batches,
  seed/readback por tri despenca, dead=0, barra/HUD intactos,
  present mesmo clock vs 50/75/100.

## urban-gpu-rt4: const fora, alias, P0 FWD, Texture First (23/12/2026)
- Log bqtd (rt3): present 50/150/251 (rt2 50/75/100), retangulo
  preto direita + personagem translucido, fps caiu. present=300:
  diverted=5474 prims TODOS T2 sprite const (tiras 64x448 clear),
  div_tier=0/5474/0, submits=551 tris=10948 (~20/batch), strips=
  1094 (subrects colapsam p/ regiao: soma==area), seed 1,22GB +
  readback 1,23GB, merge_us=27,4s (~50ms/materialize), seed_us=
  4,7s, hits=0 mat=inval=551 epoch_seed=547, tex_kb=0, refuse_*=0,
  flush_xfer=472 flush_cpuprim=52, clock cpu1581/gpu460, tfeed41s.
- Causa fps provada: desvio roubava exatamente a familia que a
  CPU ja faz barata (const_fill por pagina em bandas; const_fill=
  0 no log porque desvio vem antes) e pagava seed+readback+merge
  fullscreen cor+depth pixel-a-pixel swizzle por batch. Merge
  ~87ns/px + seed ~16ns/px > raster CPU (tri ~52, sprite ~26
  ns/px): area grande nao salva ratio; epoch nunca sobrevive a
  barreira xfer/cpuprim (hits=0), residency nao amortiza.
- Causa artefato (construcao): tiras de clear fbp==zbp com
  zwrite (seed 2 retangulos fullscreen = cor+depth). Merge de
  depth depois do de cor nas mesmas paginas sobrescreve cor com
  Z: preto onde Z=0 e geometria seguinte rejeitada/translucida.
  CPU pipe/const_fill tratam alias por pagina/pixel; sink nao
  tinha guarda. Recusa FbZAlias contada (paginas da bbox do
  plano; layout real fbp0/zbp210 passa), replay CPU.
- Correcao (1bfd11d): sprite const nunca desvia (core nem
  captura, contador const_cpu; worth tier2 sem textura=false de
  defesa), worth_gpu so batch >=64 tris e >=8192px uteis (area
  sozinha fora; continuacao hit/dirty residente segue), alias
  acima. HUD software, fallback replay, watchdog intactos.
- P0 encaminhamento (GPT): survey OFF zerava family/eligible no
  log e nao provava classifier->batch->submit do texturizado.
  Contadores sempre ligados com tier ON (family/eligible/reject/
  submit por tier) + linha GS-FWD. Host: T3 eligible32=
  diverted32=submit_prims32, T2 texop5, const4 CPU. T3 zero no
  present=300 do bqtd era cena (tri_tme=11484, pre-combate;
  stats so present300) e rt2 ja tinha diverted T3=571351: nao
  era quebra de encaminhamento, era falta de contador.
- P1 Texture First (GPT): texturizado nunca executou no Switch
  (tex_kb=0 rt2/rt3). Gate stage4 upload textura+fence, depois
  bind+quad amostrado+readback verificado, no bringup isolado
  (retorno 3 so com textura; falha=2 tiers OFF) e no init do
  sink nos recursos reais. Nunca bind textura recusada/perdida
  (cache sumiu = kill contado, nao amostra tex_image velha);
  LRU pin textura pendente e ja subida (fence/epoch); troca de
  chave de epoch limpa cache de textura (merge pode ter escrito
  a regiao do decode inteiro, feedback amostrado nao cobre).
- Gemini timeline: readback/fence fora do caminho quente pelo
  corte de desvio (const+worth); materialize segue so em
  barreira real, epoch mantido em Materialize; telemetria
  wait_n/mat_us/epoch no GS-GPU-SINK, refuse_alias, const_cpu.
- Prova: test_gif rc0 golden D1195719, test_gpu_classifier rc0
  (equivalencia pixel CPU/modelo/replay/sem-sink, P0 acima),
  test_gpu_sink_plan rc0 (worth/const/alias novos), compilados
  -O1 host. Sync ur_novo diff vazio, threaded -O3 + sink -O2
  Switch (devkitpro backup), ar 74 sem duplicata dos trocados,
  relink manual libdeko3d (nao debug), elf2nro --nacp, NRO0,
  strings GS-FWD/const_cpu/refuse_alias/stage4a/stage4b/wait_n/
  mat_us no ELF.
- Build entrega-jogo/urban-gpu-rt4.nro sha256 6dad13e4
  (90722360 B). NAO entregue, aguardando revisao IA.
- Gate log esperado: stage4a/stage4b ok antes de tiers ON;
  GS-FWD fam_sprconst>0 const_cpu~=fam_sprconst div_tier T2 so
  texop, elig_tier3/div_tier3/submit_tier3 provam caminho T3 ou
  rej_* nomeia o bloqueio; refuse_alias conta clear alias;
  seed/readback/merge por present despencam vs bqtd, hits/mat
  e wait_n/mat_us mostram timeline; present mesmo clock volta
  p/ faixa CPU 50/75/100 ou melhor, sem retangulo preto.

## urban-gpu-rt5 salto: segmento + cobertura + residente + direct (23/12/2026)
- Log qhgu (rt4): present 50/75/150, elig_tier3=927279,
  div=701284, submit_tier3=444 prims=28987, replay=672297,
  flush_state=514235 (batch ~1,3 prim: clamp_reg do atlas e
  afins na state_key quebravam quase toda prim), refuse_small=
  515682, sink submits=255 tris=28798 tex_kb=1044480 (4MB x255,
  tex_hit=0: barreira/replay limpava cache+epoch), seed 22MB
  readback 23MB. rej_texfmt=603921 rej_feedback=530226
  rej_blendeq=333279; rej_state/fpsm/z ~389k = sprite tex HUD
  (software, intocado).
- 1 Cobertura: GpuSegState por prim (clamp/alpha/test/atest/z/
  scissor/tfx/tcc/fogcol/tex1) fora da state_key; sink agrupa
  runs de mesmo segmento em draws com uniform proprio (seed
  sequencial entre segmentos: seed posterior nao apaga draw
  anterior), replay/modelo restauram por prim. Blend real de
  tri dual-source (+-1 LSB, C=DstAlpha fora), texfmt tri todo
  formato texel_rgba (CT/T8H/T4H c/ CLUT snapshot), feedback
  de tri decide no sink (footprint x dirty/bbox; cruzou =
  refuse_feedback + materializa + replay). worth recalibrado
  (32 tris/8192px, 16/32768, 256 denso). Cache textura com
  hash de conteudo da fonte: sobrevive barreira/epoch, nunca
  hit velho (upload 4MB/submit morre se conteudo nao muda).
- 2 Readback zero: barreira CpuPrim/Xfer com paginas tocadas
  (FB/Z bbox + footprint amostrado; src/dst do xfer) disjuntas
  do epoch NAO materializa (barrier_skip); VSync nao
  materializa. Materialize so barreira real que toca o epoch,
  present fallback, troca de chave, flag off.
- 3 Present direto: RT->swapchain via presentImageView do
  recomp (callback), gate no sink (epoch=frame apresentado,
  draw GPU no epoch, seed da regiao nao coberta da VRAM,
  fence watchdog 100ms); HUD CPU no frame invalida epoch ->
  fallback materialize+scanout com HUD. Exige RT no device do
  present: default ON apos bringup stage3, arquivo
  gs_gpu_direct_present_off volta device proprio sem direct;
  gs_gpu_off desliga tudo. GS-DIRECT + direct/barrier_skip/
  refuse_feedback no GS-GPU-SINK.
- Prova host: test_gpu_classifier rc0 (segmento clamp/alpha/
  atest por prim submits=3, blend real, CT32, feedback
  disjunto: modelo==CPU==replay; tier stream idem),
  test_gpu_sink_plan rc0 (worth/hash/footprint), ASan/UBSan
  nos dois, test_gif golden D1195719 rc0. Sync ur_novo diff
  vazio; threaded -O3 + sink -O2 Switch, ar 74, relink manual
  libdeko3d, elf2nro --nacp, strings GS-DIRECT/direct_present/
  barrier_skip/refuse_feedback no ELF.
- Build entrega-jogo/urban-gpu-rt5.nro sha256 82fbde5a
  (90734648 B). NAO entregue, aguardando revisao IA.
- Gate log esperado: boot direct_present=1; GS-FWD elig/div/
  submit_tier3 sobem (maioria do combate), replay despenca,
  refuse_small ~0, tex_hit>0 tex_kb/submit despenca,
  barrier_skip>0 readback_kb/present ~0 no combate, direct=
  ok/fallback e GS-DIRECT provam present sem scanout (fallback
  nomeado quando HUD CPU no frame), HUD 100%, sem artefato,
  present mesmo clock melhor que 50/75/150.

## urban-gpu-rt6: feedback acumula, ordem copia, touch sem alloc (23/12/2026)
- Log 5dyj (rt5): present 33/150/251 mediana enganosa; Victor
  fps caiu + bug visual. GS-FWD present=1200: elig/div tier3=
  21682, submit_tier3=0, replay=21682, refuse_small=21490
  prims=21682 (batch de 1 prim), GS-DIRECT ausente, clock
  1581/460.
- Causa submit zero: gate flushava a CADA prim feedback
  (dec.feedback no flush) -> batch 1 prim -> worth_gpu recusa
  SmallBatch em tudo. Correcao: batch guarda feedback-ness,
  quebra so na mudanca (feedback acumula entre si, separado
  das limpas). Feedback com footprint cruzando bbox segue
  recusando no sink e replayando em batch (correto, barato);
  submit GPU vem das prims nao-feedback (rt4: 444 submits).
- Bug visual: tri desviado nao materializava copia pendente
  diferida (sprite ja fazia) -> copia flushava depois do tri
  = ordem invertida. flush_pending_copy antes do divert tri.
- Fps: cpu_prim_touch alocava vector por prim CPU; agora so
  calcula com batch pendente ou epoch dirty (resident_dirty).
- Prova host -O1: test_gpu_classifier rc0 (40 prims feedback
  = 1 batch replay, VRAM identica CPU/modelo/replay),
  test_gpu_sink_plan rc0, test_gif rc0, golden D1195719.
  Sync ur_novo, threaded -O3 + sink -O2, ar 74, relink
  libdeko3d, elf2nro --nacp, strings GS-FWD/GS-DIRECT no ELF.
- Build entrega-jogo/urban-gpu-rt6.nro sha256 98a3bcab
  (90767416 B). NAO entregue, aguardando revisao IA.
- Gate log: refuse_small despenca, replay em batches grandes,
  submit_tier3>0 no combate nao-feedback, sem bug visual,
  present mesmo clock melhor que rt5 na tela (p95, nao mediana).

## urban-gpu-rt7: sprite maioria GPU, crop textura, ordem replay (23/12/2026)
- Log 4hrq (rt6, present=1500, clock 1581/460): present
  33/75/251, Victor fps baixo + bug visual. Combate 1200->1500:
  fam_blend +94160, fam_sprtex +66976, fam_sprother +27687;
  div tier3 +74559, submit prims +50952, replay +23607,
  refuse_small +17716 batches (~1,3 prim), tex_dec +752
  tex_up +776 tex_hit +40 tex_kb +3,18GB (upload 4MB/submit),
  merge +413ms, submit_us +1011ms, GS-DIRECT ausente
  (display CT16S fbp140: gate psm CT32 nunca chama direct;
  direct=0/2). spr_px 1,05B, tspr ~10ms/present.
- Diagnostico sprite: sprite_fast=425880 = rej_state=rej_z
  exatos: zte=0/zmsk=1 com zpsm Z16 + scanmsk/dthe (CPU
  ignora) bloqueavam sprite sem depth; texfmt CT24/indexado,
  blend 0x44 e FRAME CT24/CT16S fora. rt7: T2 sprite qualquer
  formato texel_rgba + blend dual + tfx qualquer (shader ==
  apply_tfx) + FRAME CT32/CT24/CT16/CT16S seed/merge por PSM
  (CT24 preserva alfa, CT16 expand16/pack16 exato); Z so
  bloqueia com depth (zwrite/teste!=ALWAYS, so Z24); sprite
  CT24 alfa FF no decode (caminhos CPU) vs tri TEXA; UV
  escalado exato por pixel no shader (passo truncado +
  VSpanAcc fechado, int32, varying de pixel), fim do
  SpriteAlign 1:1. Sprite const segue CPU (const_fill).
- Feedback/small: footprint do crop amostrado (nao textura
  inteira) com stride/altura do dono; batch pequeno aceito
  com dirty residente (recusar custava materialize+replay+
  invalidar); worth recalibrado; seg cap 32->64; batch sprite
  teto 2048 prims (quad=2 tris estourava plano e replayava).
- Textura: crop decode/upload = uniao amostrada quantizada
  64 (shader subtrai offset), hash so paginas do crop, chave
  sem tfx/tcc/cbp, CLUT so entradas usadas (T4 16/T8 256),
  cache 24 entradas/4Mpx. tex_kb/submit tem que despencar.
- Bug visual/ordem: recusa do sink materializa SEMPRE antes
  do replay (touch disjunto pulava e merge sobrescrevia o
  replay); replay restaura frame_psm/fbmsk/fba reais (era
  CT32 forcado); load CLUT com cbp sobre dirty residente
  materializa antes (paleta velha); seed/merge via scratch
  cacheado (staging uncached ~87ns/px).
- Direct present: gate exige epoch CT32 = frame exibido;
  display CT16S/HUD segue materialize+scanout (seguro, sem
  frame sem HUD). GS-DIRECT so com display CT32.
- Prova host: test_gpu_classifier + test_gpu_sink_plan rc0
  (stream com sprite CT24 escalado blend tfx3 FRAME CT24,
  sprite T4 FRAME CT16S sem depth, tri tfx3: modelo==CPU==
  replay), test_gif rc0, golden_crc D1195719. Sink Switch
  compila+linka (build_deko3d_sink_switch, libdeko3d), shader
  regenerado uam. NRO rt7 pendente relink no recomp (revisao
  IA do pai antes de entregar; NAO entregue ao Victor).
- Gate log esperado: elig/div tier2 sobe (sprtex/sprother),
  rej_texfmt/state/fpsm/z despencam, refuse_small/replay
  despencam, tex_kb/submit << 4MB tex_hit sobe, submit_prims
  maioria, HUD 100% sem artefato, present mesmo clock melhor
  na tela (p95). Se bug visual: comparar refuse_feedback,
  direct fallback e HUD antes de culpar cobertura.
- NRO rt7 gerado (23/12/2026, relink no recomp): sync ur_novo
  diff vazio, threaded -O3 + sink -O2 Switch, ar 74, relink
  manual libdeko3d (nao debug), elf2nro --nacp, NRO0, strings
  GS-FWD/GS-DIRECT no ELF; test_gif+test_gpu_classifier+
  test_gpu_sink_plan rc0 host ASan/UBSan, golden D1195719.
  Build entrega-jogo/urban-gpu-rt7.nro sha256 02f98cf3
  (90738744 B). NAO entregue ao Victor.

## rt8 (24/12/2026) — 2 epochs, atlas, barreira fina, estados gratis

- Diagnostico: rt7 nao testada; log rt6 4hrq present 33/75/251
  clock 1581/460 fps baixo+bug. Auditoria rt8 achou latentes:
  B1 rect list colapsava p/ uniao >cap e merge da uniao podia
  escrever lixo RT nos gaps; B2 sprite desviava sem supported
  e zpsm invalido com zte ALWAYS desenhava prim CPU pulada;
  B3 touch impreciso (xfer dsay/page_h, cpu_prim y>>5 todo
  PSM, CLUT desalinhado cruza pagina); B6 scratch.assign
  zerava 4MB por flush/materialize, direct seed uncached.
- Cortes: B1 nunca colapsa (lista exata, merge adjacente area
  igual, readback exato em chunks rt8_rbchunks); B2
  supported_mask puro no gate sprite/const + zpsm valido se
  zte||!zmsk; B3 touch write/read com retangulo/PSM exatos
  (prim footprint amostrado, xfer ssax/dsay, CLUT cbp+2);
  B6 scratch resize sem zerar, direct seed via scratch,
  batch clear limpa espelhos.
- Estrutural: 2 epochs RT residentes (cena CT32 + copy/HUD
  CT16S alternam sem materializar; evict do outro slot,
  fallback 1 epoch se 2o RT nao aloca; rt8_ep2 hits/evicts).
  Atlas multi-textura 1024x1024 shelf (sem flush por troca,
  slot residente nao re-sobe rt8_atlas resets/skips; shader
  intacto via pad=crop-slot). Barreira/recusa fina: dirty que
  cruza leitura/escrita materializa KEEP, escrita subtrai do
  valid (rt8_bkeep/rt8_subpx) — HUD CPU nao mata epoch nem
  forca re-seed fullscreen. Feedback dirty-only materializa
  keep e aceita (rt8_fbmat); auto-feedback segue recusa.
  Xfer disjunto nao mata residencia; cruzando materializa
  keep+subtrai dst (sem copy GPU nesta pilha).
- Estados: FBA/DATE/AA1/FIX elegiveis (CPU ignora, bit
  contado; strict segue fora), FBMSK byte-mask via color
  write mask (parcial recusa), atest fail dual-pass por prim
  (FbOnly/RgbOnly/ZbOnly, funcao invertida, rt8_dual),
  Z16/Z16S exato se z_vmax<=0xFFFF (seed/merge read/write_px),
  C=DstAlpha com FRAME CT24 = FIX128 (dst alfa CPU 0x80).
  Recusados com motivo: PABE/COLCLAMP=0 (CPU pula a prim,
  desenhar mudaria imagem), C=DstAlpha CT32/CT16 e beta
  1+C/128 (sem fator fixed-function), Z32/ZTST NEVER.
  Sprite const residente so com epoch vivo/dirty (frio =
  const_fill CPU, sem repetir rt3), seed-skip quad opaco.
  Copia fullscreen de poucos sprites nao desvia (B5: linear/
  defer CPU ganha do decode+upload). Hash de textura memo
  por geracao de escrita (rt8_hash skip/full).
- Direct present2: epoch de qualquer slot == buffer exibido
  CT32/CT16/CT16S, seed do fora-do-valido da VRAM (HUD
  subtraido repoe no seed, nunca frame sem HUD); nunca epoch
  de outro buffer no lugar do DISPFB (rt8_dskip psm/epoch).
  WriteVram/Initialize/Reset invalidam epoch (keep deixava
  valid stale). B4: HUD CT16 blend +-1 LSB pre-pack16 contado
  (rt8_ct16blend); ping-pong epoch resolvido pelos 2 RTs.
  Split parcial de feedback e sprite params SSBO ficam fora:
  interface bool por batch duplicaria desenho no replay;
  SSBO exige redesign shader/atributo (risco > ganho agora).
- Prova host: test_gif rc0, golden_crc D1195719,
  test_gpu_classifier + test_gpu_sink_plan rc0 ASan/UBSan
  (modelo==CPU==replay incl. atest fail/fbmsk; rt8_pure
  fbmsk/atest-invert/subtract/atlas/subtract_write_pages).
  Sink Switch compila+linka libdeko3d. NAO entregue ao Victor.
- Gate log (mesmo clock/cena, tela manda): submit_prims
  maioria, refuse_feedback so auto-feedback, rt8_fbmat>0,
  barrier_skip+bkeep sobem, inval/keychg despencam,
  rt8_ep2 hits>>evicts, rt8_atlas resets~0, tex_kb/submit
  cai, rt8_hash skip>>full, mat/readback/merge caem,
  direct ok com psm do DISPFB ou dskip contado, HUD 100%,
  barra especial segmentada, sem artefato. Mediana nao prova.
- NRO rt8 gerado (24/12/2026, relink no recomp): sync ur_novo
  diff vazio, threaded/present -O3 + sink -O2 Switch, ar 74,
  relink manual libdeko3d (nao debug), elf2nro --nacp, NRO0,
  strings GS-FWD rt8/GS-GPU-SINK rt8_*/GS-DIRECT rt8 no ELF;
  test_gif+test_gpu_classifier+test_gpu_sink_plan rc0 host
  ASan/UBSan, golden D1195719. Build
  entrega-jogo/urban-gpu-rt8.nro sha256 90f754fc
  (90759224 B). NAO entregue ao Victor.

## rt9 (24/12/2026) — direct FRAME/CT24, feedback exato parcial, atlas LRU

- Diagnostico provado (log tf5o rt8, tela branca, GPU 48,5%
  768MHz, present 100/150/150): GS-DIRECT fbp=140 fbw=10
  psm=10 (CT16S) direct=784/2 — DISPFB 140 e ZBP depth alias,
  nunca exibivel; direct rt8 rodava antes da logica disp_is_z
  do scanout CPU (FRAME 0/210 CT24) e so aceitava CT32/16/16S,
  nunca a cena CT24. Maioria GPU ok (submit_prims tier3
  131.480, replay=85, refuse_feedback=0), mas mat=2473
  (fbmat=2431), readback 5,4GB, merge+rb ~64s, tex_kb 9,9GB,
  tex_up=42366>submits, atlas resets=294, hash memo 1/45829.
- Direct rt9: gpu_direct_choose puro — DISPFB 16-bit == ZBP
  ativo nunca apresenta; apresenta epoch do FRAME ctx
  (fbp/fbw/psm nao-zbp, CT24 aceito, seed strips CT24 da VRAM
  alfa 0x80) ou fallback scanout CPU. Contadores
  direct_frame/direct_skip_z/direct_skip_incomplete no
  GS-DIRECT rt9 (+disp_fbp/psm, cand) e rt9_* no GS-GPU-SINK.
  Flag gs_gpu_direct_present_off intacta. HUD nao tocado.
- Materialize: feedback/barreira comparavam INTERVALOS de
  paginas (gaps de stride inventados) — quase tudo cruzava.
  rt9 paginas EXATAS (gpu_rect_pages/footprint_page_list);
  feedback materializa SO dirty rects que cruzam o footprint
  (parcial, resto segue dirty/residente, rt9_fbpartial/
  fbexact_skip). Ordem/equivalencia: decode le footprint ja
  mergeado; auto-feedback segue recusa.
- Textura: atlas 2048x1024 (working set nao cabia em
  1024x1024) + evict LRU de slot nao-protegido em vez de
  reset total (rt9_atlas_evict; chave evictada some, nunca
  bind velho). Hash memo por pagina escrita (page_write_gen
  512) em vez de gen global que todo materialize derrubava;
  escrita desconhecida (barreira sem touch/legado) invalida
  tudo. CLUT segue na chave (so entradas usadas).
- Prova host: test_gif rc0, golden_crc D1195719,
  test_gpu_classifier rc0, test_gpu_sink_plan rc0 + ASan/UBSan
  (rt9_pure: disp_is_z nao apresenta 140, apresenta FRAME
  CT24 ou fallback; paginas exatas; atlas LRU). Sync ur_novo
  diff vazio, threaded -O3 + sink -O2 Switch (build/switch),
  ar 74, relink manual libdeko3d (nao debug), elf2nro --nacp,
  NRO0, strings GS-DIRECT rt9/rt9_* no ELF. Eden nao rodado
  (MemAvailable <4,5GB na sessao).
- Gate log (mesmo clock/cena, tela manda): direct_frame>0,
  GS-DIRECT fbp!=140 (FRAME 0/210 psm=1), submit_prims
  maioria, replay baixo, readback_kb e tex_kb por present
  despencando vs tf5o, rt9_fbexact_skip>0, rt8_hash skip>>full,
  atlas resets~0, HUD 100%, barra especial segmentada, zero
  artefato, present vs 100/150/150. Riscos p/ revisao: FRAME
  ctx pode ser o buffer em desenho (paridade com scanout CPU
  que apresentava o mesmo candidato; held so existia p/
  0/CT32), alfa CT24 0x80 no present, atlas/staging maior
  (tex 8MB, staging ~12MB/slot), evict de slot com draw em
  fila (ordem da mesma queue protege).
- NRO rt9 gerado (24/12/2026): entrega-jogo/urban-gpu-rt9.nro
  sha256 f3fc398e (90771512 B). NAO entregue ao Victor;
  revisao IA do pai antes.

## rt10 (24/12/2026) — crash combate kgtk, tetos cmdbuf/listas

- Log kgtk (rt9 no Switch): present 25/100/150, tela melhor
  que rt8 mas muitos bugs de imagem, crash ao entrar no
  combate. Ponto cego: ultimo GS-GPU-SINK/GS-FWD em
  present=300 (diag %300); crash no primeiro trabalho de
  combate sem contador. Present300: submit 96,8% GPU,
  direct CT24=0 (skip_incomplete=107, direct nunca pegou no
  combate), fbpartial=368/fbexact_skip=0, atlas evict=388 de
  tex_up=397 (thrash 98%), hash memo 1/1020, agregado
  52 segs/submit (cap 64), readback 712MB, mat_us 5,25s.
- Hipoteses ranqueadas (2 auditorias read-only + codigo):
  H1 overflow cmdbuf 64KB sem guarda (flush strips/tex/segs,
  materialize chunk so por area, direct seed sem teto);
  H2 listas dirty/valid sem teto (gpu_rects_add ignora cap)
  -> O(n^2) com bboxes 3D do combate; H3 direct CT24
  estreando no combate; H4 evict atlas de slot em voo +
  slot encolhido no evict; pending copy escrevia VRAM sem
  barreira do sink (valid/memo stale, merge sobrescreve).
- Correcoes rt10 (pilha completa, sem mudar semantica):
  cmd slot 64KB->256KB; segs/submit 64->32; chunk
  materialize por area E contagem (128 rects,
  gpu_rect_chunk_end puro); seed strips coalesce exato +
  teto 1024 (fallback uniao(need)-uniao(valid), gap e VRAM
  autoridade); direct seed coalesce + teto 128 idem;
  subrects>32 colapsa p/ regiao forcando seed cor/depth
  (merge de regiao sem seed mergeava gap com lixo RT);
  listas dirty/valid >256: materializa keep + clear_valid
  (re-seed da VRAM) antes do feedback; atlas evict nao
  encolhe slot (upload usa dims do crop do TexEntry) e
  protege chaves dos ultimos flushes (recent_texes);
  flush_pending_copy faz barreira fina touch2 (write=dst,
  read=src) antes de executar; diag GS-* a cada 30 presents
  (era 300); telemetria rt10_maxsegs/maxstrips/maxtex/
  maxchunk/maxdirty/maxvalid/listmat/evictprot.
  Backend Read/Write/Reset ja tinha barreira (conferido).
  HUD intocado, fallback CPU + watchdog intactos.
- Prova host: test_gpu_sink_plan rc0 (rt10_pure: chunk
  contagem 2000 rects, coalesce exato, atlas sem encolher,
  teto listas), test_gpu_classifier rc0, test_gif rc0
  golden D1195719. Sync ur_novo diff vazio, threaded -O3 +
  sink -O2, ar 74, relink libdeko3d nao-debug, elf2nro
  --nacp, NRO0, strings GS-DIRECT/GS-FWD rt10 no ELF.
  Eden nao rodado (memoria apertada na sessao).
- Gate log (mesmo clock/cena, tela manda): entrar combate
  sem crash, HUD 100%, barra segmentada, zero artefato,
  submit maioria, rt10_max* abaixo dos tetos (segs<=32,
  chunk<=128, listas<=256+listmat), direct exato ou
  fallback contado sem fbp=140, present vs 25/100/150.
  Riscos p/ revisao: materialize+clear_valid frequente pode
  custar seed; recent_texes pode forcar reset atlas;
  diag %30 aumenta log.
- NRO rt10 gerado (24/12/2026): entrega-jogo/urban-gpu-rt10.nro
  sha256 f935f181 (90775608 B). NAO entregue ao Victor;
  revisao IA do pai antes.
- Adendo rt10 (2a auditoria): barreira Full ANTES das copies
  de seed/atlas/direct (copy 2D x draw anterior), paginas
  exatas normalizadas &511 (wrap VRAM 512), alloc atlas
  transacional, direct prefere epoch ativo e seed alfa FF.
  NRO rt10 final sha256 56872bf3 (90775608 B), substitui o
  f935f181 acima. NAO entregue; revisao IA antes.
- rt10b (bloqueio GPT): fallback >128 regioes NAO colapsa
  p/ uniao (gap valid/dirty semeado com VRAM velha ou gap
  sem seed no direct). gpu_rect_minus_list exato sempre;
  seed direct e copies do flush em chunks por contagem
  (128) E bytes estimados de cmd (gpu_cmd_estimate_bytes,
  budget 192KB < slot 256KB; copy 256B, draw 1KB, overhead
  8KB). Flush fragmentado: copies em pre-submits chunkados
  + fence, principal so draws, sync apos main (staging).
  Telemetria rt10b_dchunks/prechunks/maxcmd. Teste
  fragmentado checkerboard >128 valid: cobertura exata
  pixel a pixel sem tocar valid, chunks dentro do budget.
  Prova: test_gpu_sink_plan rc0 + ASan/UBSan, classifier
  rc0, test_gif rc0 golden D1195719, sink Switch linka,
  sync ur_novo diff vazio, threaded -O3 + sink -O2, ar 74,
  relink libdeko3d nao-debug, elf2nro --nacp, strings
  rt10b_* no ELF. NRO rt10b sha256 3dff3d4f (90775608 B)
  substitui rt10 em entrega-jogo/urban-gpu-rt10.nro.
  NAO entregue; revisao IA do pai antes. Gate log:
  rt10b_maxcmd<=196608, chunk<=128, sem crash combate,
  HUD 100%, zero artefato/gap, present vs 25/100/150.
- rt11 (24/12/2026, log 77lx rt10b present 33/150/250, crash
  combate liberado, muito bug visual, ordem Joao: tudo numa
  build revisado 100% commitada): seed com ztest (merge nao
  devolve lixo RT), spill tbp0%32 + wrap 511 paginas exatas,
  PABE/COLCLAMP por segmento, scissor uniao, textura antes
  do ClampMode, crop margem 1 texel, T8/T4 tbw impar fora,
  atlas split free-slot + recent 3 flushes, sonda blend dual
  C>128 no bringup (recusa contada se falhar), direct nunca
  epoch alias 140 + telemetria attempt/none/prepare/cb/no_cb
  + fallback GS-DIRECT a cada 30, refuse_fine materializa
  footprint+bbox antes do replay. Auditoria separada achou 3
  bloqueadores e foram corrigidos (rt11b): direct so epoch
  fresco (ativo ou dirty novo; HUD so no 140 = fallback),
  cronologia A-B-A (materializa anterior na troca se dirty
  cruza; dirty_seq=ultima escrita; barreira fina ordenada),
  refuse_fine propaga falha (Dead, sem replay sobre VRAM
  velha), materialize_all para na 1a falha, Z merge clamp
  (round 2^24 & mascara virava 0). GPU%: rt11_gpu_busy_us_est
  latencia submit->fence (teto ocupacao; % = busy/wall entre
  2 amostras do log). Cutscene fatia0+PIX na arvore recomp
  (sem commit la): ver relatorio do agente; TUs ps2_ipu.c +
  ps2_ipu_native compiladas nesta build.
- Prova rt11: test_gpu_sink_plan rc0 (rt11_pure), classifier
  rc0, test_gif rc0 golden D1195719 (-O1 host; ASan nao rodou
  nesta sessao), sink Switch compila+linka, sync ur_novo,
  threaded -O3 + sink/ipu -O2, ar 74, relink libdeko3d
  nao-debug, elf2nro --nacp, NRO0, strings GS-DIRECT rt11 +
  rt11_gpu_busy no NRO. Eden nao rodado.
- NRO rt11: entrega-jogo/urban-gpu-rt11.nro sha256 fbb2c412 (relink com TUs cutscene ps2_runtime/ps2_memory/ps2_ipu_glue; MOVIE-END no NRO)
  (90775608 B). NAO entregue; revisao IA do pai antes (GPT
  libera/bloqueia, Claude 14:10, Gemini sem repo). Gate log
  mesmo clock/cena: direct_frame>0 sem fbp140, HUD 100%,
  barra segmentada, zero artefato, submit maioria, replay/
  readback/tex caindo vs 77lx, rt11_dual_c128 ok=1,
  present vs 33/150/250, tela manda. Filme: served nao morre
  no PIX, census IPU no log.
- rt11 revisao GPT (24/12/2026): bloqueada por cutscene sem
  commit, sem ASan, sem Eden. Resposta: snapshot da cutscene
  commitado em recomp-cutscene/ipu/ (ps2_ipu.c Apache-2.0 +
  native_mpeg2 MIT + licencas + README; census ps2_runtime/
  ps2_memory descrito, fora do snapshot). ASan+UBSan -O1 host:
  test_gpu_classifier rc0, test_gpu_sink_plan rc0 (rt11_pure),
  test_gif rc0 golden D1195719 (2 UBSan pre-existentes no teste,
  left shift negativo linhas 1470/1471), test_ipu_native_dup e
  resync rc0. Eden NAO rodado: MemAvailable ~0,8-1,3GB na VM
  (Eden precisa ~5GB), sem ffmpeg; prova visual segue pendente.
  NRO regenerado do ELF rt11 (elf2nro --nacp): sha256
  fbb2c412078595c778cb23ea39dae152b71ffe505a459d7e775617ebead0fab7
  (90767416 B, NRO0, strings GS-DIRECT rt11 + MOVIE-END),
  identico ao commitado em 520b57d. NAO entregue; revisao IA
  do pai decide libera/bloqueia.

## rt12 (24/12/2026) — direct psmflex, cobertura GPU, filme honesto

Log tpv6: present 33/100/250 ms, direct só 117/1230, TODOS os
fails rt11_direct_nokey=1113 (empty/zepoch=0). Causa: choice
FRAME 0/CT32 (psm0) vs epoch da cena 0/CT24 (psm1) — a chave
fbp+fbw+psm exata nunca casava. Correção rt12: busca do epoch
em 2 passadas (psm exato primeiro, depois família CT32<->CT24,
mesmo endereçamento ct32_word e mesmo RT RGBA8; CT16/CT16S
NÃO são família, swizzle difere), seed lendo VRAM com o
frame_psm do EPOCH, telemetria rt12_direct_psmflex /
rt12_direct_nofbw (fbw divergente segue recusando: stride
diferente = layout diferente). Nunca alias fbp=140/depth,
frescor rt11b mantido. Epoch residente CT32<->CT24 NÃO
compartilhado: semântica de alfa (seed 0x80, merge preserva
byte) difere — flex só no direct, onde alfa é forçado FF.

Cobertura: (a) texfmt T8/T4 com tbw ímpar/<2 liberado com
prova host (footprint = superconjunto das páginas lidas,
decode = texel_rgba; split rt12_texfmt_unknown/odd_tbw);
(b) feedback snapshot exato: textura == próprio frame
(tbp0=fbp*32, tbw=fbw, psm família) e crop disjunto do
retângulo escrito e sem hit no Z => aceita
(rt12_feedback_snapshot), cruzamento real segue recusando;
(c) worth_gpu frio mais permissivo (região>=8192+8tris,
>=4096+16, >=16384+4) pra epoch nascer e direct engatar;
(d) blend real C>128 segue recusando contado — sonda provou
clamp de out1.a em [0,1], alternativa exata (cópia do destino
+ shader) não implementada por risco. Fence: rt11_gpu_busy
estourava (1,4e16) somando fence_ts de slot sem submit;
agora ts válido por slot + cap pelo timeout +
rt12_fence_ts_invalid.

Filme: worker IPU tenta core3+prioridade 0x2A no Switch
(rc no census), TEMP-DIAG só com PS2_IPU_TEMP_DIAG=1, scan de
start code byte-wise com skip provado equivalente, census
honesto shown_frames=csc_mb/1120 e drop real, MOVIE-END 1x
por geração, CSC byte-aligned fast path, FNV opt-in
(PS2_IPU_FNV=1), PIX tol exige ndiff<=128 além de diff<=1.

Provas host -O1 rc0: test_gpu_sink_plan (rt12_pure),
test_gpu_classifier, test_gif (golden D1195719),
test_ipu_native_dup, test_ipu_native_resync; ASan/UBSan
sink_plan + resync rc0. Sem Eden (memória). Build Switch:
threaded/present -O3, sink/ipu/native/decoder -O2, ar 74
objetos, relink libdeko3d (não-debug), elf2nro --nacp.
NRO entrega-jogo/urban-gpu-rt12.nro sha256
84abf594423fb21aef817183e15cdab67342660e4537ccf2fad40ed334b3d192
(90759224 B, NRO0, strings GS-DIRECT/GS-FWD rt12/MOVIE-END).
NAO entregue; revisão IA do pai decide.

Gate do próximo log (mesmo clock/cena, tela manda):
direct_frame maioria, nokey~0, psmflex>0, HUD 100%, zero
artefato, submit maioria real, replay/readback caindo,
gpu_busy são, present vs 33/100/250, filme served% subindo
com shown_frames/drop honestos e worker core3 rc ok.

## rt12b (24/12/2026) — bloqueio revisão rt12: direct epoch fresco

Revisão bloqueou a rt12 (fedfd11): em direct_present_prepare2
a busca em 2 passadas (psm exato primeiro, família CT32/CT24
depois) fazia epoch exato stale/velho no mesmo fbp vencer o
epoch flex (CT24) mais novo — pixel velho silencioso, sem
fallback (o frescor rt11b só rodava DEPOIS da escolha, e
exato velho mas dirty passava nele). Correção: escolha única
pura gpu_direct_epoch_pick (gpu_sink_plan.hpp) entre todos os
candidatos fbp+fbw (exato ou família CT32/CT24; CT16/CT16S só
exato, nunca flex; alias Z 16-bit fbp==zbp nunca, e não
bloqueia o outro slot; fbw divergente conta nofbw e não casa)
pelo mais fresco: seq da última escrita maior vence, empate
ativo depois exato. Frescor rt11b virou filtro ANTES da
escolha (não-ativo sem dirty novo = stale fora; sem dirty e
sem valid = vazio fora; ambos stale = fallback scanout CPU).
Detalhe: o sink passa last_draw_seq_ novo (não dirty_seq_
cru, que zera no materialize — epoch ativo materializado,
conteúdo mais novo já mergeado com valid mantido, perderia
pra dirty velho do outro epoch; entre dirty os dois seqs
ordenam igual). Seed segue lendo VRAM com frame_psm do epoch
ESCOLHIDO. Telemetria rt12b_direct_fresh conta quando a
escolha difere da busca exato-primeiro antiga; nokey agora só
sem candidato fbp+fbw+compat (stale conta empty, alias conta
zepoch/skip_z).

Prova host pura test_rt12b_pure: exato stale vs flex novo,
exato velho dirty vs flex novo, flex stale/velho vs exato
novo (choice CT32 e CT24), ambos stale = fallback, ativo
materializado vence dirty velho, CT16 fora do flex, alias
140/Z bloqueado sem bloquear o outro, fbw divergente,
empate de seq, epochs_=1. Host -O1 rc0: test_gpu_sink_plan
(rt12b_pure), test_gpu_classifier, test_gif golden D1195719;
ASan+UBSan sink_plan rc0. Sem Eden (memória, como rt12).
Build Switch mesmo caminho rt12: sync ur_novo diff vazio,
threaded -O3 + sink -O2, ar 74 objetos, relink libdeko3d
(não-debug), elf2nro --nacp. NRO entrega-jogo/urban-gpu-rt12.nro
NOVO sha256
e493e29e8368c4a7b97cccab007edf2739c9eb5f24b1fd2afba04e3225599bbf
(90759224 B, NRO0, strings GS-DIRECT/rt12b_direct_fresh/
MOVIE-END; substitui o 84abf594 da rt12 bloqueada).
NÃO entregue; revisão IA do pai decide libera/bloqueia.

Gate do próximo log (mesmo clock/cena, tela manda): igual ao
da rt12 + rt12b_direct_fresh>0 prova que o conserto engatou
sem pixel velho (HUD 100%, zero artefato), direct_frame
maioria, nokey~0, psmflex>0, present vs 33/100/250.

## rt12c (24/12/2026) — auditorias: refuse+touch, premul, census, classe blend, direct outro epoch

NAO entregue; revisao IA do pai decide libera/bloqueia.

1. [ALTA] refuse_fine descartava touch_hint/touch_write/
touch_read sem usar: recusa comum nao materializava dirty
que cruza a leitura do prim CPU/xfer seguinte, escrita nao
subtraia valid nem registrava memo, merge sobrescrevia o
prim. Correcao: capturar touch antes de limpar e fundir via
helper puro gpu_refuse_touch_plan (gpu_sink_plan.hpp):
materializacao parcial = footprint u bbox u touch_read u
touch_write (paginas &511, teto 512), subtract_valid_all(
bbox_wr u touch_write) (registra memo por pagina dentro).
Telemetria rt12c_refuse_touch/paginas. Teste: dirty so no
touch_read entra; touch_write entra no subtract; wrap; teto.
2. Premul clamp: out0.rgb=Src*(base+k*C/128)/255 em RT UNORM
clampa fora de [0,1] antes do blend; nocivo so com termo dst
de sinal oposto (premul<0/beta>0 ou premul>1/beta<0), resto
o clamp final absorve. gs_alpha_premul_unsafe (alpha.hpp)
recusa contado no classificador (kRejBlendEq, survey
premul_px/prims/alpha_reg) e no plano (recusa PremulClamp,
rt12c_premul/alpha_reg). Dominio C>128 com fator dual segue
da sonda estagio5 (ja provou clamp de out1.a: dual C>128
recusado contado, alpha 0x44 incluso). Modelo host com clamp
out0/out1 exaustivo A/B/C/D x FIX x As x Src x Dst contra
gs_alpha_blend_eq: suportado fora do dominio dual = +-1 LSB
sempre; conjunto explicito (sup=361 premul_ref=54 dual=94 na
grade do teste). Sonda estagio5 ganhou probe2 (clamp out0>1:
dst255 src200 As255 -> 145 sem clamp, 255 com) e pixels
logados rt12c_probe_px=probe1/probe2.
3. Census filme: ps2_ipu_native_pictures devolvia
g_dec_pictures (reset zera) e delta u64 cur-base underflowava
(drop astronomico). Agora devolve g_cum_pics cumulativo
monotonico + delta clampado em st_format. Snapshot
recomp-cutscene sincronizado com a arvore recomp.
4. state_key por classe blend (0 sem/identidade, 1 dual
C>128, 2 outro real): recusa dual nao arrasta batch inteiro.
Contador rt12c_dual_refused_prims/colateral (colateral ~0
prova isolamento; stream sintetico alternando identidade/
dual fragmentou submits 4->18 no teste -- sink agrega pend
entre batches, gate confere flush_state/refuse_small).
5. Direct com dirty do outro epoch cruzando o frame exibido:
predicado puro gpu_direct_other_dirty_crosses (paginas
exatas cor/Z); se cruza, materializa os dois em ordem
cronologica antes do seed e forca re-seed do frame da VRAM,
falha = fallback scanout. rt12c_direct_other_mat conta.

Mantidos: HUD intocado, golden D1195719, fallback/watchdog,
nunca alias140, blend C>128 recusado (sonda), NVDEC fora.
Host -O1 rc0: test_gpu_sink_plan (rt12c_pure), test_gpu_
classifier, test_gif golden, test_ipu_native_dup/resync,
sintaxe ps2_ipu.c; ASan+UBSan sink_plan rc0. Sem Eden
(memoria). Build Switch: sync ur_novo diff vazio, threaded
-O3 + sink/ipu/native -O2, ar 74 objetos, relink libdeko3d,
elf2nro --nacp. NRO entrega-jogo/urban-gpu-rt12.nro NOVO
sha256 e5f6c3a9d83827f8e4be538b9c844e1be1eea2eb8eb24b4d539d57937284277b
(90796088 B, NRO0, strings rt12c_/MOVIE-END/GS-DIRECT;
substitui e493e29e da rt12b).

Gate do proximo log (mesmo clock/cena, tela manda): igual ao
da rt12b + rt12c_probe_px logado (esperado clamp: probe1
~127, probe2 255, dual segue recusado), rt12c_dual_
colateral~0, refuse_premul/survey premul so equacao nociva,
rt12c_refuse_touch>0 sem artefato, rt12c_direct_other_mat
sem frame velho, census drop sao (sem underflow), HUD 100%,
zero artefato, direct maioria, present vs 33/100/250.

## rt13 (24/12/2026) — log tbb2 piorou: touch linear com gaps

NAO entregue; revisao IA do pai decide libera/bloqueia.
Log rt12 tbb2 present 33/250/250 vs rt11 tpv6 33/100/250,
mesmo com clock MAIOR (1785/768 vs 1581/460). Diagnostico:
1. Touch do rt12c entrava como intervalo LINEAR de paginas
(rect_pages first..last cell) incluindo gaps de stride
(fbw=10, bbox estreito ~5x paginas reais): refuse_mat
1642 vs 77, fbpartial 1309 vs 7, subpx 248M vs 25M,
readback 1.115GB vs 0.881, merge 6.70s vs 5.72. Mesmo erro
de gap que a rt9 tirou do materialize. Correcao:
rect_page_ranges exato por linha de pagina (cpu_prim_touch +
xfer) e wr exato coalescido no refuse_fine.
2. state_key por classe blend separava 0/2 sem ganho
(colateral ja 0): batches 11257->22876, segs dobrou.
Correcao: so classe 1 (dual C>128) separa; 0/2 dividem
batch (alpha por segmento no sink).
3. Direct 322/1200 e diluicao: presents 1-796 pre-GPU sem
epoch (submits=0, nokey=796); gameplay 322/404=79.7%
direct. psmflex=0 porque epoch cena era exato CT32.
Telemetria rt13_nokey=noepoch/wrongkey/wrongpsm.
Mantidos: HUD, golden D1195719, fallback/watchdog, dual
C>128 recusado (probe 0xff7f7f7f/0xffffffff, 612876 prims
replay = maior recusa restante, multipass proximo degrau),
tex thrash (tex_up 16550, evict 2268) sem mudanca nesta
pilha. Host -O1 rc0 test_gpu_sink_plan (rt13_pure),
test_gpu_classifier, test_gif; ASan+UBSan sink_plan rc0.
Sem Eden (memoria). Revisao independente read-only LIBERA.
Build Switch: sync ur_novo diff vazio, threaded -O3 +
sink -O2 (devkitpro do backup, /opt sumiu), ar 74, relink
libdeko3d nao-debug, elf2nro --nacp. NRO
entrega-jogo/urban-gpu-rt13.nro sha256
952ab2b35634b1fef897cb71c51bf6687b5577f909881655fa3f83685cb95373
(90767416 B, strings rt13_nokey no ELF).
Gate proximo log (mesmo clock/cena, tela manda): p95 voltar
<=100, refuse_mat/fbpartial/subpx despencando, batches
caindo, direct gameplay >=80%, rt13_nokey noepoch so
pre-GPU, HUD 100%, barra segmentada, zero artefato.

## rt13 bloqueio GPT (24/12/2026) — rect_page_ranges sem teste

GPT bloqueou teste controlado da rt13: a correcao central
(rect_page_ranges exato por linha de pagina) nao tinha teste
proprio, so rt13_pure do nokey class. Resposta: teste novo
test_rt13_rect_page_ranges em tests/test_gpu_sink_plan.cpp com
oraculo independente pixel a pixel (uniao dos ranges ==
conjunto exato de paginas tocadas, sem gap de stride e sem
pagina faltando): caso tbb2 (bbox 64px fbw=10: exato 14
paginas vs linear 131, gap pagina 5 fora), fullscreen
contiguo [0,140), append FB+Z, spill base%32!=0, geometrias
CT32/CT24/CT16/CT16S/T8/T4/Z32/Z16/Z16S, clip negativo,
degenerado 1px, subconjunto do rect_pages linear e varredura
deterministica 400 casos vs oraculo. ASan+UBSan -O1
-fno-sanitize-recover=all: test_gpu_sink_plan rc0
(rt13_rect_page_ranges OK) e test_gpu_classifier rc0.
Sem mudanca de codigo de producao, NRO rt13 952ab2b3 segue o
mesmo, NAO entregue; revisao IA do pai decide libera/bloqueia.

## rt14 (24/12/2026) — log ssnl: GPU 5% CPU 95%, direct ok

NAO entregue; revisao IA do pai decide libera/bloqueia.
Log rt13 ssnl present 33/250/251, CPU 1581 GPU 460 MEM 1600,
foto Horizon CPU 95% GPU 5%. Direct 535/1380 acumulado e
dilicao pre-GPU (nokey 845/0/0); gameplay direct ~78%.
Gargalo e vai-e-volta CPU<->GPU ~10,4MB/present: tex upload
5,89MB/p (38,2 up/p, 35,7 dec/p, dec/up=0,95), readback
3,26MB/p, seed 1,29MB/p; mat 20,8/p (flush_mat ~11,8 +
refuse_mat ~7,4), submit_us 27,9ms/p, wait 7,1ms/p.
Diagnostico em 3 auditorias read-only:
1. Atlas resetava como caminho normal (resets=689, 37,6
uploads e 5,94MB por reset): protecao recent 3 flushes
protegia 43 chaves > working set 38/p, alloc_evict so
reusava 1 slot que coubesse, fragmentos nunca coalesciam,
cache decode teto 24 entradas. Correcao: protege SO pend
(copies/draws mesma fila em ordem, present nunca amostra
tex_image), coalesce_free de free adjacentes, evict
best-fit teto 2x, cache decode 128 entradas mantendo
4M px, telemetria rt14_atlas_coal/fail=prot/nofit.
2. CLUT disparava materialize_all ~12/p comparando cbp com
faixa inteira FB/Z (160 paginas), mesmo batch vazio.
Correcao: overlap exato cbp+2 x bbox batch (rect_page_ranges
FB+Z) ou resident_overlaps; touch de leitura; barreira
parcial materializa so dirty que cruza o touch (CpuPrim/
Xfer/Materialize com touch; Materialize sem touch segue
full). Telemetria rt14_clut_mat=flush/skip,
rt14_barrier_partial/pages.
3. Dual C>128 conhecido-recusado (sonda clamp) pagava
plano+refuse_fine 189 batches/p; refuse_small 583/p segue
correto (aceitar explodiria textura). Correcao: sonda=0
nao desvia dual (CPU direto, rt14_dual_cpu), wait_fence
pula redundante (22/60 waits/p, rt14_fence_skip),
subtract_write_pages uma passada exata. Nao habilitar
dual, nao baixar worth_gpu, nao subir agg/anel.
Revisao independente BLOQUEOU a primeira versao: parcial
cross-epoch A-B-A (epoch velho mantem rect stale que
mergeia depois por cima do merge novo). Correcao:
materialize_partial_ordered com guard
gpu_partial_cross_guard nos 3 sites parciais (barreira,
refuse_fine, feedback): novo parcial + dirty cruzado ->
velho FULL antes, contador rt14_cross_full.
Host -O1 rc0 sink_plan (rt14_pure: atlas pend/coalesce/
best-fit/oraculo 2000 ops sem sobreposicao, paginas wrap,
fence, subtract vs oraculo pixel, cross guard),
classifier (rt14_dual_clut: sonda 0 CPU pixel igual,
CLUT skip/flush exato), gif golden D1195719;
ASan+UBSan sink_plan/classifier rc0. Sem Eden (memoria).
Build Switch: sync ur_novo diff vazio, threaded -O3 +
sink -O2 (devkitpro restaurado do backup 2x, VM restart
apagou /opt e matou 1 build), ar 74, relink libdeko3d
nao-debug, elf2nro --nacp, NRO0, strings rt14 no ELF.
NRO entrega-jogo/urban-gpu-rt14.nro sha256
21bff0923dc45d09dd086d8d2b2ce48c514481d2e43829418b53c89d0807d74b
(90767416 B).
Gate proximo log (mesmo clock/cena, tela manda): combate
sem crash, HUD 100%, barra segmentada, zero artefato,
direct gameplay alto, resets/present <<1,
skips/(skips+up) >>10%, tex_dec/tex_up e MB tex/p caindo,
mat/readback/flush caindo, refuse_blendreal e
dual_refused ~0 sem replay total subir, rt14_cross_full
medido, present p95/p99 vs 33/250/251.

## rt15 (24/12/2026) — log dn1d: p95 250->150, reset segue

NAO entregue; revisao IA do pai decide libera/bloqueia.
Log rt14 dn1d present 33/150/250, CPU 1581 GPU 460 MEM 1600,
direct 198/1710 acumulado (1380 pre-GPU); gameplay ~330
presents, direct 60%. rt14 corrigiu decode (tex_dec 1,2/p),
agregacao (submits 3,6/p) e mat (7,9/p), mas nao o reset do
atlas: resets=306 = fail_prot160+fail_nofit146, ~0,93/p, cada
reset re-sobe ~37 texturas (tex_up 34,9/p, tex 5,45MB/p,
skips 15,9%). mat_us 16,3ms/p (merge 80%), seed 1,14MB/p,
subpx ~110% do frame/p, inval 0,64/p, direct noepoch.
Diagnostico em 3 auditorias read-only:
1. Atlas: alloc_evict so reusava 1 slot >= crop; fragmento em
L nao coalesce; na falha sink flushava o pend e resetava
incondicional sem retry. Correcao: alloc_evict_multi (libera
vitima LRU nao-protegida, coalesce, retry; budget 4 vitimas
com pend vivo p/ nao evictar todos os nao-protegidos no
fail_prot), flush+retry sem protecao antes do reset (reset
so crop>atlas), telemetria rt15_multi/retry/texcopy/barrier.
2. Epoch limpo morria: prim CPU sem batch/dirty nao setava
touch e barrier(CpuPrim) invalidava os 2 epochs (direct
noepoch, epoch_seed 0,59/p). Correcao: resident_valid
append-only (ABI) com valid nao-vazio; core calcula touch
tambem com epoch valido, barreira parcial so subtrai wr.
3. Touch FB+Z incondicional em write subtraia valid cor+depth
(ciclo seed->mat->subtract). Correcao: touch exato por plano
(Z write so sem zmsk, Z read so zte+ztst!=ALWAYS, FB write
so sem fbmsk total, FB read blend/pabe/fbmsk/atest-fail).
4. Merge/seed: branch PSM fora do loop (CT32 direto, CT24
preserva byte alto, CT16 pack/expand), z24 quantize double
sem lround (oraculo vs lround; float +0.5 some acima 2^23).
Revisao independente LIBEROU (multi/flush-retry seguro mesma
fila, protegido intacto, touch sem omissao, seed/merge bit a
bit, ABI append-only); ressalvas aplicadas: budget vitimas,
resident_valid so valid nao-vazio. Host -O1 rc0 sink_plan
(rt15_pure multi-oraculo 2000 ops + z24), classifier, gif
golden D1195719; ASan+UBSan sink_plan rc0. Sem Eden.
Build Switch: sync ur_novo diff vazio, threaded -O3 + sink
-O2 (devkitpro do backup), ar 74, relink libdeko3d
nao-debug, elf2nro --nacp, HOMEBREW, strings rt15 no ELF.
NRO entrega-jogo/urban-gpu-rt15.nro sha256
67c7db5b70651d14b86f5ab39b009227f8d39fa91b0233c6986d87c4c8d44485
(90771512 B).
Gate proximo log (mesmo clock/cena, tela manda): resets ~0,
tex_up/p e tex MB/p caindo vs 34,9/5,45, mat/subpx caindo,
direct gameplay subindo vs 60%, inval/epoch_seed caindo,
present vs 33/150/250 sem regressao p50, HUD 100%, barra
segmentada, zero artefato. rt14_atlas_fail agora conta
tentativa resgatada pelo multi, nao reset.

## rt16 (24/12/2026) — log 57kd: rt15 cumpriu, trocou reset por thrash

Gameplay presents 840->1200 (~151ms/present, clock
1581/460/1600), direct gameplay 78% (731 inclui 450 idle;
p50 25 e idle, gameplay p50 33, p95 250, fila GS 7-8/8).
rt15: resets 306->0, inval 192->1, epoch 351->3, direct
60->78%. Mas WS ciclico ~1,85Mpx/p = atlas 2048x1024 inteiro
re-subido/present: tex_up 41,8/p, tex 7,24MB/p, evict~upload,
multi 32,6 vitimas/p (max 67), retry 2,46/p, split 31,4/p.
LRU em loop ciclico maior que o atlas e a pior politica.
Sink ~49ms/p: submit 32,7 + mat 16,2 (merge 12,1, seed 6,2,
texcopy 2,1); mat 12,1/p barreira fina; subpx 639k/p=2,23x
frame (subtract por celula de pagina 64x32); seed 1,33MB/p,
readback 2,20MB/p. BUG classify: classify_calls so contava
em survey.note() (survey ON) => OFF pagava 2 steady_clock/
prim e classify_us x64. Sprite feedback ~338 prims/p no
combate recusava batch inteiro sem ser plano-consciente.

Pilha rt16 (NAO entregue): atlas 2048x2048 (+8MiB imagem;
staging tex mantido no teto rt15 8MiB/slot com chunk de
upload no add_plan + guard kill, crop max 4MiB cabe sozinho;
falha alloc atlas = init false contado, CPU intacto);
telemetria ocupacao atlas (slots/px vivos, livres, maior
free); fix classify sampling (contador sempre, note() nao
conta); subtract valid por retangulo exato bbox n scissor
por plano (GpuWriteRect FB/Z, familia CT32/CT24 casa, Z24
nao casa CT24; sem casamento = celula antiga; particao por
fonte no refuse_fine p/ escrita alheia na mesma pagina nao
ficar stale; ABI append-only set_barrier_touch3); merge/
seed CT32/CT24/Z24 por pares/bloco 8x8 (col32 par =
palavras consecutivas; CT24/Z24 preservam byte alto, CT16
intacto; direct alfa FF por pares); feedback plano-
consciente (hit FB so recusa se escreve cor, hit Z so se
escreve Z; escrita derivada dos segmentos c/ fbmsk e
dual-pass atest FbOnly/ZbOnly/RgbOnly, NEVER/ALWAYS;
snapshot decode apos materializar footprint e antes do
draw == CPU se fonte nao muda no batch; telemetria do
ultimo recusado fbp/tbp0/psm/bbox/crop); submit fatiado
strips/verts/encode; gsl 4096->6144 (cauda rt16 nao
trunca).

Provas: host -O1 test_gpu_sink_plan rc0 (oraculos novos:
ciclico 56 chaves velho up/r=56 novo=0, subtract exato
pixel vs celula/CT16/wrap/alias, pares bit a bit vs
ct32_word, feedback planos/decisao), test_gpu_classifier
rc0 (classify_calls=130 survey OFF e ON), test_gif rc0
golden D1195719; ASan+UBSan sink_plan+classifier rc0.
Revisao do diff relendo: bloqueadores achados/corrigidos =
particao subtract por fonte, pend_texes tex-only clear,
snapshot com z_hit sem escrita Z, gsl truncando cauda,
gsl sem ';' (build Switch pegou). Build Switch: devkitpro
restaurado do backup, sync ur_novo diff vazio, threaded
-O3 + sink -O2, ar 74, relink libdeko3d nao-debug (1o
link pegou libdeko3dd do dir Debug, refeito), elf2nro
--nacp, NRO0/HOMEBREW, strings rt16 no ELF. Eden nao
rodado (MemAvailable <1GB). NRO
entrega-jogo/urban-gpu-rt16.nro sha256 52f249f3
(90791992 B), NAO entregue.

Gate proximo log (mesmo clock/cena): tex_up/p<10,
evict/retry ~0, subpx/mat/submit caindo, direct gameplay
>=78%, HUD 100%, zero artefato, tela manda.

## rt16b (24/12/2026) — bloqueador revisao rt16: subtract exato ignorava alias wrap &511

Revisao achou: xfer dsay=1664 fbw=10 CT32 rect {0,1664,64,1696}
casa base/fbw/psm do epoch, mas pagina fisica 52*10=520&511=8
= celula epoch x512-576 y0-32; subtract exato subtraia so o
rect (total=0) e o valid seguia cobrindo a celula = stale.
Correcao minima em gpu_draw.hpp: rect casado so e exato dentro
do ciclo canonico sem alias do plano
(gpu_write_rect_exact_for_plane = matches + x1<=fbw*64 e toda
pagina row*fbw+col<512, teste por pagina; base wrap segue
exato porque (base+p)&511 e bijecao p/ p<512; T8/T4 nunca
exato). Fora do ciclo cai no nao-casado: celula inteira &511
nos dois planos. Extra simetrico: paginas de rect exato ainda
subtraem celula valid nao-canonica (col>=fbw ou pagina>=512)
que aliasa a mesma pagina fisica. Vale cpu-prim/refuse/xfer:
todos funilam em subtract_write_exact via subtract_valid_all.
Nota: teto y1<=ph*(512/gcd(fbw,512)) NAO bastava (fbw10 daria
8192 e o caso dsay1664 passaria exato); o teste por pagina
row*fbw+col<512 e o ciclo sem alias de verdade.

Teste host novo em test_rt16_pure: caso dsay1664/fbw10
(exact=0, total=2048, celula 512,0 fora, vizinhas intactas,
depth intacto e variante zbp=8 perdendo celula Z, rect Z fora
do ciclo), fronteiras do ciclo (pagina 510 exato, 512 nao,
x>fbw*64 nao, straddle nao), valid nao-canonico aliasado por
rect exato, varredura wrap fbw{1,3,10,16,32} x base{0,210,510}
x dsay{0,416,1600,1632,1664,2048} x dsax{0,fbw*64-64,fbw*64}
com oraculo por celula. Provas: host -O1 test_gpu_sink_plan
rc0, test_gpu_classifier rc0, test_gif rc0 golden D1195719;
ASan+UBSan sink_plan rc0. Build Switch mesmo padrao rt16:
sync ur_novo diff vazio, threaded -O3 + sink -O2, ar 74,
relink libdeko3d nao-debug, elf2nro --nacp, HOMEBREW/NRO0,
strings rt16 no ELF. Eden nao rodado (MemAvailable ~0,4-1GB
< 4,5GB). NRO entrega-jogo/urban-gpu-rt16.nro sha256
62352322710a0dbaa9871bb414024e40d7bfd67f8437e16990d30bc15a7d37ad
(90791992 B), substitui o 52f249f3, NAO entregue ao Joao.

## rt17 (24/12/2026) — log rhv4: medir/hipotese/delta/validar (visao GPT)

Log rhv4 rt16b present 33/250/251 direct 166, clock
1581/460/1600. Janela comparavel 180 presents desde inicio
direct: 143,1ms/present vs rt15 149,7 (-4,4%), direct ~78%,
submit_prims/p igual (cena mesma). rt16 cumpriu textura
(tex_up 44,9->22,0/p, mat 17,5->12,1ms/p) mas replay
348->507/p, refuse_small 7->185 prims/p, refuse_mat
198->1037 prims/p: ganho trocou de bolso. Sink contabiliza
~1/3 do frame; ~90ms/p do GS worker invisiveis
(plan/add_plan/barrier/refuse/direct sem timer).
Atlas rhv4: vivo 51%, free 13%, NAO REPRESENTADO 35%
(vaos de shelf), snapshots free=0 evictando vivo;
evict~tex_up, decode acerta 95,6% -- residencia, nao decode.

Hipotese verificavel: fragmentacao shelf + fatia invisivel
sao o teto; delta minimo sem tocar shader/HUD/fallback:
1. Atlas guillotine/free-rect best-fit, split sempre
   representado, invariante live+free==total.
2. Timers inclusivos por batch plan/add/refuse/barrier/
   direct (aninhados, dupla contagem declarada) +
   histograma refuse_small + censo imagens/variantes
   (imagem+params) p/ decidir cache-imagem vs paleta-shader
   e threshold small com dado.
Revisao independente BLOQUEOU 1a versao: sentinel best-fit
(score negativo de exact-fit anulava best-fit); corrigido
INT64_MAX + teste exact-fit + censo com break/params_key.
Host -O1 sink_plan/classifier/gif rc0 golden D1195719;
ASan+UBSan sink_plan rc0. Eden nao rodado.
Gate proximo log (mesmo clock/cena, janela 180 desde
direct, tela manda): tex_up/p<10, evict/multi/retry ~0,
unrepresented=0, rt17_us somando a fatia invisivel,
ms/present caindo >=15 sem replay subir, direct>=78%,
HUD 100%, barra segmentada, zero artefato.

Build rt17 (24/12/2026, aprovacao Joao "aprovo sempre"):
devkitpro restaurado do backup p/ /opt, sync ur_novo diff
vazio (3 arquivos rt17), threaded -O3 + sink -O2, ar 74,
relink libdeko3d nao-debug, elf2nro --nacp, HOMEBREW/NRO0,
strings rt17_us/rt17_img no ELF. Host fresco -O1
sink_plan/classifier/gif rc0, ASan+UBSan sink_plan rc0.
Revisao independente read-only LIBERA (oraculo 3x4000 ops
ASan: zero overlap, protegido nunca evictado, invariante
live+free; format_stats 176=176; ressalvas: censo polui
add_us, hist conta tris, check protegido do teste vazio).
NRO entrega-jogo/urban-gpu-rt17.nro sha256
44469e196fcd6f7e23a3f7882e86ea3cdc3f41bc3d7bcfa7a6815901dc01a7ba
(90791992 B), NAO entregue ao Joao. Eden nao rodado.

rt18 (24/12/2026, log rt17 q7yw present 33/250/251,
direct229, clock1581/460/1600): janela GPU 270 presents
135,0ms/p, direct74,4% (rt16b 143,2/77,8% -- gate >=15ms e
direct>=78% NAO cumpridos; tex_up9,2/p<10 e unrepresented0
cumpridos). Timers inclusivos: barrier56, add41, strips19
ms/p; barrier_skip548/p, valid max668. Joao: textura
piscando bugada. Causa atlas: multi-evict destrutivo
queimava 4,03 vitimas/retry (evict9,3/p retry1,7/p com
51% livre fragmentado) + retry sem protecao destruia WS.
Pilha rt18: minus/subtract sem alocacao p/ disjunto,
coalesce O(n log n) faixas, subtract skip por prefixo de
paginas + coalesce valid>96, seed base+grown, barrier
bitmap512+retorno cedo+guard lazy, hit amostra1/64, memo
reverso/substitui/reusa foot, censo unordered_set,
subrects saida cedo>32, atlas coalesce ordenacao + vitima
adjacente rank0 + multi transacional rollback + retry
protege prev_texes. Telemetria rt18=fast_skip/hit_sample/
hash_words/adj_victim (hits nao comparavel rt17).
Host sink_plan/classifier/gif rc0, ASan+UBSan rc0, oraculo
rt18 minus/coalesce pixel + atlas rank>0 preserva vitimas.
Revisao independente LIBERA teste controlado (oraculos
proprios ASan; ressalva alloc_evict single sem adjacencia).
Build: devkitpro backup, sync ur_novo, threaded-O3
sink-O2, ar, relink libdeko3d, elf2nro HOMEBREW/NRO0,
strings rt18=. NRO entrega-jogo/urban-gpu-rt18.nro sha256
0e8b9b8f0029f396f49766cc783e55ae26bebb398c99d0ad684bca59366dd46c
(90808376 B), NAO entregue. Eden nao rodado.
Gate proximo log mesmo clock/cena, tela manda: flicker
zero, evict/p<2 retry/p<0,2 tex_up/p<3, barrier/add/strips
caindo vs 56/41/19, ms/p caindo, direct>=78%, HUD100%,
barra segmentada, zero artefato. Se flicker persistir com
evict~0: hipotese direct x scanout valid stale, A/B direct
off.

rt18b (24/12/2026, bloqueio GPT rt18): rollback do atlas
transacional era incompleto -- snapshot depois do alloc_evict
inicial deixava fail_*/coalesces/multi_max/shelf fora, e o
teste de rollback so tinha vitimas protegidas (zero eviction
real). Correcao: snapshot ANTES da primeira eviction cobrindo
slots/clock/evictions/splits/coalesces/fail_protected/
fail_no_fit/multi_victims/multi_max/adj_victims/shelf_x/y/h
(multi_calls fora de proposito: a chamada aconteceu);
rollback restaura tudo, sucesso intacto. Teste novo vitima
NAO protegida: pedido 2048x512 protege 33/44, loop evicta
11/22, falha, rollback ressuscita as duas e zera contadores;
revisor provou que o teste FALHA no header antigo
(fail_protected/multi_max vazando). Revisao independente
LIBERA. Host sink_plan/classifier/gif rc0 golden D1195719,
ASan+UBSan sink_plan rc0. Build: sync ur_novo (1 arquivo),
threaded-O3 sink-O2, ar 74, relink libdeko3d nao-debug,
elf2nro --nacp HOMEBREW/NRO0, strings rt18=. NRO
entrega-jogo/urban-gpu-rt18.nro sha256
c063955da6df51619170040214aaa375d3f10168191eb7c66a838cb2d8a6839a
(90595384 B), NAO entregue. Eden nao rodado. Telemetria:
fail_*/evictions/multi_* nao contam tentativa multi falha
(so multi_calls); queda vs rt18 esperada, nao regressao.
Gate proximo log igual rt18 (flicker zero, evict/p<2,
retry/p<0,2, tex_up/p<3, barrier/add/strips caindo,
direct>=78%, HUD100%, zero artefato, tela manda).

rt19 (24/12/2026, Joao ainda ve textura piscando pos-rt18b;
tres furos auditados, pilha unica, HUD/fallback/watchdog
intocados, NVDEC fora):
1. DIRECT x HELD STALE (hipotese principal): Present direct
sucesso retornava cedo sem invalidar held/cache do scanout
CPU; fallback exibia held velho (ate held_age>6, cinza sem
teto) ou cache hit (!dirty_ pos-direct) pre-direct --
alternancia direct atual x held/cache velho = piscando.
Gate puro GpuPresentStaleGate: direct sucesso invalida
held+cache contado (rt19_inv no GS-DIRECT); guards
anti-cinza/preto do CPU puro intactos (held pos-direct
vazio nao vira frame vazio no anti-cinza).
2. ATLAS FRAME-SET: prev_texes sobrescrito a cada flush e
1a alocacao protegia so pend (alloc single matava quente
A/B). prev = uniao acumulada FIFO teto128 (re-uso move p/
fim), 1a chamada protege pend u prev, find_peek sem bump
nos loops chunk/flush, mesma protecao no LRU de decode,
contador rt19_retry_unprotected (gate ~0).
3. VALID STALE CROSS-EPOCH (mecanismo achado): draw GPU no
ativo nao subtraia valid do outro nem materializava dirty
dele cruzando o dst (so CPU/xfer subtrai os dois; A-B-A so
dirty x dirty com os dois sujos). Outro limpo-valido sobre
paginas escritas = valid stale, seed pula reposicao; outro
dirty cruzando dst = seed/blend le VRAM velha e merge dele
reverte gap. Gate conservador contado em add_plan pos-
selecao de epoch: dirty cruzado materializa outro antes
(rt19_cross_mat), valid cruzado subtrai paginas do dst do
valid do outro (rt19_cross_valid_sub/px); telemetria
rt19=retry_unprot/prev_texes/cross_mat/cross_sub/cross_px.
Provas host: test_rt19_pure (trace direct->fallback sem
held/cache; atlas A/B single-fit sem prev mata quente, com
pend u prev mata frio; FIFO/find_peek; tabela cross +
subtract valid fullscreen), sink_plan/classifier/gif rc0
golden D1195719, ASan+UBSan sink_plan rc0. Revisao
read-only do diff na mesma sessao (spawn indisponivel na
profundidade): LIBERA com ressalvas -- protecao 128 pode
forcar flush-retry (contador prova), gate cross pode
materializar outro em alternancia cena/HUD (contador
prova custo), cinza pos-direct renova held com o cinza
atual (verdade da VRAM materializada, nao stale).
Build: devkitpro restaurado backup, sync ur_novo 4
arquivos diff vazio, threaded -O3 + sink -O2, ar 74,
relink libdeko3d nao-debug, elf2nro --nacp HOMEBREW/NRO0,
strings rt19=/rt19_inv no ELF. NRO
entrega-jogo/urban-gpu-rt19.nro sha256
330ab0250cbd394aaa495a05ced7630cee794682a0b59d0cad616735c9975e59
(90812472 B), NAO entregue ao Joao. Eden nao rodado.
Gate proximo log (mesmo clock/cena, tela manda): flicker
zero, direct>=78%, evict/p<2, retry desprotegido ~0,
tex_up/p<3, HUD 100%, barra segmentada, zero artefato.

rt20 (24/12/2026, log 03b0 present33/250/250 direct537/1110
gameplay=48%, video: camadas somem independentes -- cenario
sem HUD 55%, completo 31%, so personagens 9%, so chao 6%;
personagens sempre, overlay sempre): rt19 removeu mascara
sem reduzir fallback. Causas: (1) filtro frescor rt11b
bloqueava epoch fbp0 nao-ativo materializado com valid
(empty/stale +556) = metade fallback scanout meio-desenho;
(2) direct apagava held (341 inv) e fallback sem guard
renovava held/cache com frame incompleto; (3) prev128
saturado, retry_unprot 2875/2878=99,9%. Correcao pilha:
pick aceita nao-ativo com valid (seed repoe gaps VRAM,
seq ordena, vazio fora); held pos-direct vira guard stale
(nao apaga, nunca frame normal/cache) + guard
content_collapsed (nz amostrado cai >50% vs held, teto
12) nao renova; cap prev 128->32; auditoria: colapso
run_subs forca seed cor/depth (gaps valid sem seed =
lixo RT), barrier final direct sempre (valid fullscreen
sem barrier pos-draw). Provas: sink_plan -O1 rc0 +
ASan/UBSan rc0 (pick solo nao-ativo, gate guard); make
host ASan completo travou VM, nao rodado classifier/gif
frescos. Build: restart VM apagou devkitpro/ninja,
restaurado backup; cmake regen invalidou 9921 objs --
compile manual sink/threaded, gcc-ar 74, vu1 relink
manual, elf2nro --nacp HOMEBREW. NRO
entrega-jogo/urban-gpu-rt20.nro sha256
2226466e16014f05f5c981e6eba3fc22ab3b6eb70dfd06b97626a04d474e4bb3
(73171000 B, menor que rt19 por relink/LTO -- conferir
boot), NAO entregue. Eden nao rodado. Gate proximo log:
direct>=78% (esperado ~100), cenario+HUD estaveis,
retry_unprot caindo, evict/tex_up caindo, HUD100%,
zero artefato, tela manda. Risco: epoch nao-ativo valid
stale se touch CPU falhar; barrier final custo/present.

rt20c (24/12/2026, bloqueio GPT rt20b: commit/doc ambiguo +
content_collapsed guard): esclarecendo a linhagem -- rt20
cea0921 NRO 195687b1, rt20b e6b2a88 (guard stale expira,
idade avanca direct/fallback teto12) NRO 2226466e, ambos NAO
entregues; a entrada rt20 acima mistura os dois. Correcao
rt20c: content_collapsed vira funcao pura
gpu_held_content_collapsed exigindo held_ok (antes inline sem
held_ok) e black_uniform tambem exige held_ok (era o unico
guard sem); teste novo test_rt20c_pure prova expiracao em
cena nova legitima esparsa (nz 1000->100: guard segura idade
0..12, expira no 13 e renova held_age>6), fronteiras 50% e
held invalido nunca segura. Revisao independente LIBERA.
Provas: sink_plan -O1 rc0 + ASan/UBSan rc0, classifier/gif
rc0. Build: sync ur_novo 2 arquivos diff vazio, compile
manual threaded+sink -O2 (compile_commands), gcc-ar 74,
relink manual libdeko3d nao-debug, elf2nro --nacp HOMEBREW.
NRO entrega-jogo/urban-gpu-rt20.nro sha256
9ac5d9253b46eb3eb7b2c8e1c6d6fac46f0036e3b97b60ec9c0c5ee600109b90
(73171000 B), NAO entregue. Eden nao rodado. Gate proximo
log: direct>=78%, cenario+HUD estaveis sem flicker, cena
nova nao presa no held, HUD100%, zero artefato, tela manda.

rt20d (24/12/2026, crash boot log 0jes 16 linhas para apos
gs worker): NAO era codigo rt20 -- NRO 9ac5d925 (73,1MB)
foi relinkado no build dir ERRADO build/switch-gsnull
(Release PS2X_GS_NULL_DEFAULT, binario v13 sem sink GPU:
strings GS-GPU=0, sem bringup/deko init) em vez de
build/switch (v30.1). cmake regen + relink manual trocou
a arvore. Correcao rt20d: mesmo codigo 2fc6c01, sync
ur_novo diff vazio, threaded -O3 + sink -O2 em
build/switch, ar 74, relink libdeko3d nao-debug,
elf2nro --nacp. NRO entrega-jogo/urban-gpu-rt20.nro
sha256 f71159b860c587583699a51e1194e7a880a5e8a754b2b0992d5bc86bda76d036
(90812472 B), NAO entregue. Host sink_plan -O1 rc0
(rt20c_pure OK). Revisao independente LIBERA com gate
reforcado, conferido: v30.1 presente, v13 ausente,
GS-GPU strings=20, literal exclusivo rt20 "deko3d sink
fence timeout (direct barrier" presente, .o mais novo
que fonte, tamanho familia rt 90,5-90,8MB, sha != 9ac5d925.
REGRA nova: todo NRO manual passa gate strings/tamanho
antes de entregar; relink so em build/switch, nunca
switch-gsnull. Gate proximo log: boot v30.1 + bringup +
sink ON + test frame, depois direct>=78%, cenario+HUD
estaveis sem flicker, HUD100%, zero artefato, tela manda.

rt21 (24/12/2026, Joao: rt20d pisca persiste, sem log novo;
auditoria direct/fallback, pilha minima segura, HUD/
fallback/watchdog intocados, NAO entregue): 5 furos --
(1) direct sem gate de fase/completude bypassava guards;
(2) fallback DISPFB140/CT16S parcial (zbp!=140, max>200)
sem guard e cacheado, direct mostrava FRAME e fallback a
copia; (3) held expirava no teto12 e o incompleto seguinte
virava held/cache envenenando o guard; (4) sem histerese/
contador de troca de fonte; (5) epoch nao-ativo valid-only
semeava gaps da VRAM meio-desenho e promovia seed a valid
permanente (camada tardia nunca repoe). Correcao: paridade
fallback FRAME p/ disp16 (candidato CT32/CT24 cnz>1000,
disp vazio mantem regra antiga), guard generalizado p/
qualquer fonte do fallback + sticky pos-direct disp16 ate
teto12, suspeito (cinza/preto/colapso/vazio) NUNCA adota
held/cache nem apos expirar (cena nova aparece, nao
envenena), histerese direct fase-desenho apos fallback
(1 present confirmacao; sustentado entra no 2o e fica,
fase completa/boot imediato, prepare-fail recomeca),
seed nao-ativo valid-only sem promocao a valid e epoch
oco (gap>=7/8) p/ fallback com guards (pos-merge cross
promove), contadores rt21=switches/to_direct/to_non/
gated/parity/suspect/guard no GS-DIRECT e rt21=seed_
nopromote/gap_px/seed_fallback no GS-GPU-SINK. Provas:
test_rt21_pure (paridade, suspeito x idades, histerese,
trace alternancia, seed fronteiras), sink_plan -O1 rc0,
ASan+UBSan rc0, classifier/gif rc0, golden D1195719.
Revisao independente via filho indisponivel (profundidade
2/2, sem spawn): revisao adversarial na mesma sessao,
ressalvas no relatorio. Build: devkitpro restaurado
backup, sync ur_novo 4 arquivos diff vazio, threaded -O3
+ sink -O2 em build/switch (NUNCA switch-gsnull), ar 74,
relink libdeko3d nao-debug, elf2nro --nacp HOMEBREW/NRO0,
gate strings v30.1=2 GS-GPU=20 rt21==3 v13=0. NRO
entrega-jogo/urban-gpu-rt21.nro sha256
403dcba6ec3f1a060bd8d49b9ea0e211849b4ab4b5744fd397121dde809d0b14
(90816568 B), NAO entregue ao Joao. Eden nao rodado.
Gate proximo log (mesmo clock/cena, tela manda): boot
v30.1+sink ON, flicker zero, direct>=78% (gated pequeno
vs presents), rt21 switches/to_non caindo, parity/guard
contando onde antes piscava, seed_gap_px sem explodir
ms/present, HUD100%, zero artefato. Riscos: paridade pode
mostrar FRAME stale onde copia140 era legitima (direct ja
fazia isso; contador prova), sticky congela ate 12
presents se direct morrer, seed nopromote re-semeia gap
a cada direct (custo no gap_px), suspeito legitimo
(cena escura/esparsa) nunca cacheia (recomputa scanout).

rt21b (24/12/2026, auditorias restantes sobre befb846, NAO
entregue): atlas prev cap32<WS38 -> cap64 + protecao por
area (protect_trimmed: pend sempre, prev mais-novo-primeiro
ate budget 3/4 do atlas, corte contado) + retry any-rank
budget4 ainda protegido antes do desprotegido (transacional,
rollback total; contadores rt21b prot_trim/anyrank/anyrank_ok,
gate retry_unprotected segue ~0). Epoch: materialize (full e
parcial) subtrai valid do OUTRO epoch nas paginas mergeadas,
menos o dirty dele (valid n dirty = conteudo RT mais novo;
subtrair ali faria seed copiar VRAM sobre dirty nao-mergeado);
seed so dispensa com cobertura exata do RUN (full-cover do
plano cortado por seg-state semeia; sprite cobre o bbox;
colapsado nunca dispensa); batch sem segmento (runs fora do
scissor) nao suja seq/dirty nem conta aceito e tira a textura
do pend sem uso. Contadores rt21b=prot_trim/anyrank/
anyrank_ok/mat_sub/mat_sub_px/empty_batch/seed_run no
GS-GPU-SINK. HUD/fallback/watchdog intocados. Provas:
test_rt21b_pure (cap64 WS38, area/trim, any-rank x rank0
rollback, mat-sub paginas, seed-run tabela, batch vazio),
sink_plan -O1 rc0, ASan+UBSan rc0, classifier/gif rc0,
golden D1195719. Build: sync ur_novo 3 arquivos diff vazio,
threaded -O3 + sink -O2 em build/switch (NUNCA
switch-gsnull), ar 74, relink libdeko3d nao-debug, elf2nro
--nacp, gate strings v30.1=2 GS-GPU=20 rt21=3 rt21b=1 v13=0.
NRO entrega-jogo/urban-gpu-rt21b.nro sha256
30a387972a3d50561c18e8f88f3c86d7929534fc25ae09a0382ec24a8c246ec5
(90816568 B), NAO entregue ao Joao. Eden nao rodado.
Gate proximo log: boot v30.1+sink ON, flicker zero,
direct>=78%, rt21b anyrank_ok>0 com retry_unprot~0,
prot_trim sem explodir, mat_sub contando, HUD100%, zero
artefato, tela manda. Riscos: cap64+area pode proteger
textura velha grande e cortar quente pequena (trim conta);
any-rank evicta ate 4 frios isolados (rollback se falhar);
mat-sub forca re-seed do outro (custo seed_kb); seed-run
semeia gaps de run parcial (custo pequeno, correcao).

rt21c (25/12/2026, isolamento atlas GPT sobre d96f516, log
02ba pisca persiste direct10,4% anyrank_ok1/164
retry_unprot163, NAO entregue): cap64+protect_trimmed area+
any-rank da rt21b REVERTIDOS -- volta politica pre-rt21b
(cap32, uniao pend+prev, retry prev budget4 rank0, depois
desprotegido). Epoch mat-sub/seed-run/batch-vazio da rt21b
FICAM (variavel isolada = politica do atlas). Instrumentacao
rt21c=alloc_fail/retry_fail/reupload/reupload_kb/
tracker_resets/prev_max no GS-GPU-SINK; reupload = mesma
chave (content-hash) subindo sem invalidacao = churn
evict/reset (tracker bounded 8192, clear na invalidacao);
direct accept/refuse, evict, upload, seed_run/seed_kb ja no
log. prot_trim/anyrank/anyrank_ok tem que ler ZERO e
prev_max<=32 e retry_fail==retry_unprotected (prova do
isolamento). HUD/fallback/watchdog intocados. Provas:
test_rt21b_pure atualizado (cap32 FIFO/uniao/rank0 rollback/
mat-sub/seed-run/batch-vazio) + test_rt21c_pure (tracker
churn/clear/teto), sink_plan ASan+UBSan rc0, classifier/gif
-O1 rc0, golden D1195719. Revisao separada LIBERA (reversao
fiel a befb846, epoch intacto, ABI: stats +48B antes de
ready/dead/bringup -- threaded+sink recompilados juntos).
Build: devkitpro restaurado backup (restart VM), sync
ur_novo 3 arquivos diff vazio, threaded -O3 + sink -O2 em
build/switch (NUNCA switch-gsnull), ar 74, relink libdeko3d
nao-debug (DEVKITPRO exportado), elf2nro --nacp, gate
strings v30.1=2 GS-GPU=20 rt21b=1 rt21c=1 v13=0. NRO
entrega-jogo/urban-gpu-rt21c.nro sha256
502a77edf057154f7fbf0176e1bfd8f81643b45c88813bf9533d1e32809f18c7
(90816568 B), NAO entregue ao Joao. Eden nao rodado.
Gate proximo log (mesmo clock/cena, tela manda): boot
v30.1+sink ON, flicker zero, direct>=78%, rt21b
prot_trim/anyrank/anyrank_ok=0, prev_max<=32,
alloc_fail/retry_fail/reupload caindo vs 02ba, mat_sub
contando, HUD100%, zero artefato. Se pisca persistir com
atlas pre-rt21b, causa nao e a politica nova -- olhar
reupload/alloc_fail p/ decidir proxima variavel, sem
empilhar otimizacao as cegas.

rt22 (25/12/2026, log yx0g rt21c pisca persiste, NAO
entregue): leitura do log inteiro -- pre-gameplay direct 0
(noepoch 744 ate p840, menus/filme sem epoch GPU); fase
estavel p840-930 direct 102/102 mesmo com churn maximo do
atlas (alloc_fail142 reupload575 evict592); alternancia
comeca pos-p930: empty epoch 73 + histerese gated 155 +
switches 119 (to_direct/to_non 55/55), direct gameplay
~214/360. Atlas: live 222 slots 4,08Mpx/4,19M, maior livre
49kpx, alloc_fail475 retry_fail440 (92,6% do retry
protegido falha) unprot440, reupload1637/1048880KB
(~640KB/upload, ~6 grandes/present), tex_up2342 tex_dec754,
mat_sub=0 cross=0 (epoch2 quase nao usado, ep2hit41).
Diagnostico: churn nao muda pixel (upload antes do uso,
fila ordenada) -- custa pacing (present 33/150/250,
vsync 13-20/s, clocks 1581/460/1600); pisca = alternancia
direct x fallback/held amplificada por epoch vazio
(valid esvaziado por subtract/clear apos materializar:
VRAM autoridade, mas pick bloqueava empty) + gate da
histerese a cada reentrada. Correcao: (1) epoch vazio
RECUPERAVEL (desenhou + materializou keep; limpa em
begin_epoch/invalidate/kill) aceito no pick com seed
integral da VRAM e promocao, contado empty_rec/seed_full;
epoch novo/stale segue fora. (2) Atlas 4096x2048 tentado
com fallback 2048x2048 contado (nunca init morto pelo
grande; staging tex segue 8MiB chunkado). (3) LOG COMPLETO
ordem do Joao: GS-PRESENT rt22 + GS-LOGFULL rt22 a cada 30
presents (delta janela + cumulativo + estado + ultimos
erros): pacing hist/avg/max, direct/fallback/gated/
switches/held/cache/parity/suspect/guard, disp/frame/zbp,
gpu_proxy_pct (fence-busy/janela; % real inacessivel via
deko3d/libnx, declarado), busy/wait/submit/seed/rb/merge/
texcopy ms, draws/segs/tris/verts/batches, seed/rb/tex KB,
atlas dims/occ%/live/free slots/px/maior livre/frag%/
alloc ok-fail/retry/unprot/evict+px/resets/hit-miss/
reupload+KB/WS estimado/prev/pend_max/protect avg-max/
ultima vitima chave:tam@idade/top3 quentes, epoch e0/e1
fbp/psm/zbp/dirtyb/validr/dirtyr/rec, mat/inval/keychg/
ep2hit, refuse_win por motivo count/prims, errors anel
(codigo:count@seq; 1000+refusal, 8001 z, 8002 empty,
8003 nokey, 9001 kill, 9002 atlas grande), ready/dead/
bringup/last_err. Heartbeat recomp +mem_mb usado/total,
temp_c SoC/PCB + Result, audio ready/sub_frames/
dropped_nostream/play_calls (Switch sem audren: samples
descartados contados, nao inventados). Boot/bringup, EE/
IOP/GIF/VU/filas/clocks, INPUT, filme (movie-census) e
watchdog ja estavam no log e ficam. HUD/fallback/watchdog
intocados. Provas: test_rt22_pure (empty-recuperavel x
stale, seed gate, atlas4096 ocupacao/vitima/rollback,
top hot, janela/erros), sink_plan -O1 rc0 + ASan/UBSan
rc0, classifier/gif rc0, golden D1195719. Revisao
adversarial na mesma sessao (sem spawn, profundidade):
ressalvas -- seed integral pode mostrar FRAME meio-desenho
(mesmo risco do fallback paridade; histerese segue gateando
reentrada), atlas grande +16MiB pode falhar e cair no
2048 contado, contadores audio lidos sem lock no heartbeat
(benigno, telemetria), janela de log emitida no inicio do
present multiplo de 30 (stats ate o present anterior).
Build: devkitpro restaurado backup, sync ur_novo 5
arquivos diff vazio, threaded -O3 sink -O2 runtime/audio/
iop -Og em build/switch (NUNCA switch-gsnull), ar 74,
relink libdeko3d nao-debug, elf2nro --nacp, gate strings
v30.1=2 GS-GPU=20 rt21=3 rt21b=1 rt21c=1 rt22=1
GS-LOGFULL=1 GS-PRESENT=1 gpu_proxy=1 temp_c=1 audio=1
v13=0. NRO entrega-jogo/urban-gpu-rt22.nro sha256
d37387dd240a1f12f94441eb888a55600cc8235e737549671a5256fe25653740
(90837048 B), NAO entregue ao Joao (pai revisa GPT antes).
Gate proximo log (mesmo clock/cena, tela manda): flicker
zero, direct>=78% no gameplay, empty_rec>0 com
prepare_fail/gated/switches caindo, atlas 4096x2048
big_ok=1 occ<90% alloc_fail/reupload caindo, pacing hist
sem cauda 250, HUD100%, zero artefato. Como ler: se
switches cair e pisca ficar, causa e conteudo (seed/valid/
replay) nao fonte; se alloc_fail seguir alto no 4096, WS
>32MiB ou fragmentacao (frag%/maior livre decidem); se
empty_rec=0 e empty seguir, recoverable nao armou
(materialize keep nao passou) -- errors/refuse_win nomeiam.

rt23 (25/12/2026, log rasp rt22 pisca persiste, NAO
entregue): leitura do log inteiro -- direct 30/30 switches0
gated0 desde ~p810 (fonte estavel, atlas alloc_fail0
reupload0), mas empty_rec +15/janela com seed_full
+16800KB/janela (=15x1120KB frame integral 640x448: metade
dos presents semeia VRAM inteira), feedback refuse
16/janela x560 prims (rt16_fbref fbp140/CT16S amostando
tbp0/CT24 crop704x512 fullscreen: copia p/ DISPFB recusada,
replay CPU), frame/zbp alternando 0/210 x 140/140 nas
janelas, cand direct alternando 0 x 2. Diagnostico: a
alternancia e de FASE, nao de fonte -- present em fase de
desenho (guest desenhando no FRAME alvo, DISPFB=copia)
mostrava RT vivo parcial, present em fase de copia mostrava
frame completo semeado da VRAM; histerese rt21 so gateava
reentrada apos fallback (prev=direct liberava parcial
sempre). Correcao pilha: held GPU do frame completo
(GpuHeldFrameGate puro: snapshot na fase completa, held na
fase de desenho, mesma chave fbp/psm/w/h, idade<=3 presents,
fallback invalida, fora disso Live contado stale) + sink
imagem held 1024x512 (alloc falho = Live rt22 contado, init
nunca morre), snapshot RT->staging->held 1 cmdbuf/fence com
watchdog, Held sem flush/seed/materialize do parcial,
virtual prepare3 append-only fim da vtable, contadores
GS-PRESENT rt23 rt23=draw/complete/held/snap/stale +
GS-LOGFULL rt23 rt23_held=snap/held/copy_ms/alloc +
GS-GPU-SINK rt23=. HUD/fallback/watchdog intocados, nada
GPL. Provas: test_rt23_pure (trace C/D nunca parcial,
idade/chave/fallback), sink_plan -O1 rc0 + ASan/UBSan rc0,
classifier rc0, golden D1195719. Revisao adversarial na
mesma sessao (sem spawn, profundidade): snapshot toda fase
completa custa copia+fence (copy_ms no log decide otimizacao
futura), fase completa mal-detectada snapshotaria parcial
(contadores draw/complete provam a fase no proximo log),
held velho teto 3 presents, callback/held mesma fila
ordenada, archive duplicado 148 membros pegou relink velho
rt22 no gate strings (rm+ar fresco 74 resolveu; gate
strings salvou a entrega errada de novo). Build: devkitpro
restaurado backup, sync ur_novo 5 arquivos diff vazio,
threaded -O3 + sink -O2 em build/switch (NUNCA
switch-gsnull), ar fresco 74, relink libdeko3d nao-debug
(DEVKITPRO exportado), elf2nro --nacp, gate strings
v30.1=2 GS-GPU=20 GS-PRESENT rt23=1 GS-LOGFULL rt23=1
rt23_held=2 v13=0 HOMEBREW/NRO0. NRO
entrega-jogo/urban-gpu-rt23.nro sha256
72a1ef39c7614cea3c9f6612a58bdae276d6a10384dbc5b8ee30ec0ae40e94b4
(90841144 B), NAO entregue ao Joao (pai revisa GPT antes).
Gate proximo log (mesmo clock/cena, tela manda): flicker
zero, direct>=78% gameplay, rt23 draw~held~15/janela
snap~complete stale~0, rt23_held alloc=1 copy_ms pequeno
vs pacing, empty_rec pode seguir (conteudo completo),
HUD100%, zero artefato. Como ler: se draw=0 e pisca ficar,
fase nao e a causa (conteudo seed/valid de outro tipo); se
held=draw e pisca ficar, snapshot e parcial ou copia errada;
se stale alto, held nao arma (fallback/idade/chave nomeiam).

rt23b (25/12/2026, dois bloqueios GPT na rt23, NAO
entregue): (1) fbw fora da chave do held -- gate e sink
aceitavam held de outro fbw com mesmo fbp/psm/w/h; chave
completa fbp/fbw/psm/w/h no GpuHeldFrameGate e no sink
(held_fbp/fbw/psm). (2) snapshot valido sem copia -- backend
armava note_snapshot apos SnapshotLive mesmo com sink
pulando a copia (alloc falho), gate apontando p/ held velho/
inexistente; prepare4 append-only fim da vtable reporta
snapshot_valid, backend so arma com true, skip invalida gate
+ contador snapinv no GS-PRESENT rt23b, sink skip limpa
held_valid. Provas: test_rt23b_pure (fbw diferente Live,
snapshot pulado nao arma), sink_plan/classifier/gif rc0,
golden D1195719. Build build/switch threaded -O3 + sink
-O2, ar fresco 74, libdeko3d nao-debug, elf2nro --nacp,
gate strings v30.1=2 GS-GPU=20 GS-PRESENT rt23b=1
GS-LOGFULL rt23b=1 snapinv=1 v13=0. NRO
entrega-jogo/urban-gpu-rt23b.nro sha256
7277da860bb4eb49b37b22ad81ffbaedaa90ae4c4c965405c0eca6b91e6a7bfb
(90841144 B), NAO entregue ao Joao (pai revisa GPT antes).
Gate proximo log: flicker zero, direct>=78% gameplay,
rt23 draw~held snap~complete stale~0 snapinv=0, HUD100%.

rt23c (25/12/2026, log xqhc rt23b fechou sozinho no boot,
NAO entregue): log 388 linhas para apos GS-PRESENT rt23b
present30, sem GS-LOGFULL, direct0/snap0 -- held/snapshot
nem executaram. Causa: format_window ganhou na rt23 o
trecho rt23_held=%llu/%llu/%llu/%llu sem os 4 argumentos;
snprintf deslocou refuse_buf/err_buf p/ numeros e ready
(inteiro) p/ refuse_win=%s, crash na 1a janela (present30),
logo apos GS-PRESENT e antes de GS-LOGFULL. Mesmo padrao
em format_stats: 4 args rt23 inseridos no meio deslocavam
os valores rt22 (sem crash, telemetria errada). Correcao:
args snapshots/presents/copy_ms/alloc_ok antes de
refuse_buf no format_window, remocao dos 4 args do meio
do format_stats, labels GS-PRESENT/GS-LOGFULL rt23c.
Provas: sink -O2 e threaded -O3 com -Wformat
-Werror=format -Wno-format-truncation rc0 (truncacao
preexistente do banner threaded fora do gate), sink_plan/
classifier/gif ASan/UBSan rc0, golden D1195719, ar
fresco 74, relink build/switch
libdeko3d nao-debug, elf2nro --nacp, gate strings
v30.1=2 GS-GPU=20 GS-PRESENT rt23c=1 GS-LOGFULL rt23c=1
rt23b=0 snapinv=1 v13=0. NRO
entrega-jogo/urban-gpu-rt23c.nro sha256
1bc84394ab875314d21cf69277f332f1906bfb58ae35ad43c8ad23520ff9d13f
(90837048 B), NAO entregue ao Joao (pai revisa antes).
Gate proximo log: passar present30 com GS-LOGFULL rt23c,
boot ate combate, flicker zero, direct>=78% gameplay,
rt23 draw~held snap~complete stale~0 snapinv=0, HUD100%.

rt24 (25/12/2026, log sepu rt23c travou em combate + HUD
dano esquisito, NAO entregue): log inteiro -- boot v30.1,
clocks 1785/768/1600, direct 30/30 desde ~p900, ultima
janela p1170 65,44s draw6/complete24/held6/snap24/stale0/
snapinv0 pacing avg95 max128 cauda250, GS-LOGFULL gpu_proxy
78 atlas4096 occ95 alloc_fail0 reupload0 refuse feedback
27/14000 errors 1021:1255, heartbeat para 67,57 vsync1778
gsQueue7/9552 gs_q27=7/8, INPUT present_n congela 1716
latencia 628->730ms, EE ate 82,13 frame_last1782 spin95%.
Travamento, nao crash: fence sink tem watchdog 100ms e
mataria contado -- espera eterna so em chamada sem timeout
(acquire swapchain sem API, publish/drain CV, mutex) ou
loop CPU do worker; rt22 rasp tem assinatura parecida no
fim (present1290, heartbeat para 73,8, EE spin) = nao e
so do held. Correcao pilha: (1) present direct espera fence
do ULTIMO present com teto 250ms (sem early seq-2) e so
adquire com gate puro gpu_present_acquire_decision; estourou
= fila morta nomeada + fallback framebuffer, nunca acquire
em fila travada (staging idem 250ms). (2) Publish/Drain CV
com wait_for 1s + GS-WATCHDOG rt24 nomeando pending/
completed/worker_stage(Op)/chunk/exec_age (chunk nunca
descartado). (3) wait_fence decisao pura + rt24_fence_
timeouts, snap/held wait ms/max contados. (4) HUD dano:
held refresca strips CPU (frame-valid do epoch, HUD
small/refuse na VRAM pos-snapshot) semeando VRAM->held com
gate puro <=1/4 frame e <=64 strips; strip grande
(feedback/cena) pula contado hud_skipped/seen, cena held
intacta, valid nao promovido, HUD vida/especial intocados.
Contadores rt24= no GS-LOGFULL/GS-GPU-SINK + rt24_held_age
sum/max no GS-PRESENT rt24. Arquivos recomp fora do
snapshot: ps2_switch_present.cpp, gs_threaded_backend.cpp/.h
(declarado, sem commit la). Provas: test_rt24_pure (fence
nunca completa, HUD strip x cena, acquire, idade, fbw),
sink_plan/classifier/gif rc0 golden D1195719, ASan+UBSan
sink_plan rc0, 5 TUs Switch -Wformat -Werror=format rc0
(threaded -O3, sink -O2, present/frontend/main -Og; ABI
header threaded: frontend+main recompilados), sync ur_novo
4 arquivos diff vazio, ar fresco 74 build/switch (NUNCA
gsnull), relink libdeko3d nao-debug, elf2nro --nacp, gate
strings v30.1=2 GS-GPU=20 GS-PRESENT rt24=1 GS-LOGFULL
rt24=1 GS-WATCHDOG rt24=2 rt24=fenceto=2 v13=0 HOMEBREW/
NRO0. NRO entrega-jogo/urban-gpu-rt24.nro sha256
0dd3841926ca14cec77f3209e03a1e4c67e5233fb5a2d9621d291d3482a43187
(90841144 B), NAO entregue ao Joao (pai revisa GPT antes).
Eden nao rodado (nao prova GPU/direct/held). Ressalvas:
acquire residual sem timeout se compositor nao liberar
imagem com fence done (watchdog nomeia stage); HUD GPU no
pend nao refresca -- hud_px=0 com HUD ainda esquisito nomeia
essa variavel; publish watchdog nomeia mas nao descarta
chunk. Gate proximo log (mesmo clock/cena, tela manda):
sem travar minutos em combate, pisca zero/quase, HUD dano
correto + vida 100% + especial segmentada, direct janela
>=78%, stale/snapinv~0, fenceto nomeado se ocorrer, pacing
sem cauda 250 recorrente, hud refresh>0 se HUD CPU. Como
ler: GS-WATCHDOG stage=8(Present) exec_age crescendo =
worker preso no present/acquire; stage outro = op nomeado;
fenceto>0 = GPU/fila morreu e fallback assumiu; hud
skip alto/seen grande = strip de cena, refresh nao e o
caminho do HUD.

rt24b (25/12/2026, quatro bloqueios GPT na rt24, NAO
entregue): (1) Acquire com recuperacao: dkSwapchainAcquire
em thread dedicada sem queueSubmitMutex, chamador espera
250ms (kGpuAcquireTimeoutMs, decisao pura gpu_acquire_
result); estourou = fila morta + fallback framebuffer,
thread vazada, slot tardio descartado, fence do acquire
com mesmo teto; fence de present curto virou soft (pico
>250ms pula present contado, so ~3s consecutivos mata --
auditoria: cauda 250 legitima nao pode matar de vez);
sub-stage present_stage 0/1/2/3 p/ watchdog. (2) Watchdog
com recuperacao: publish/drain sem progresso do worker
por 5s (gpu_watchdog_decision) declaram stream GS morto,
descartam pendentes contados (dropped chunks/bytes),
completam publicado, limpam present pendente, noteQueue
Dead; chunks novos descartados no publish, worker que
destravar descarta sem executar; log fora do mutex,
stage limpo ao concluir chunk. Trade-off nomeado: EE
segue, tela congela no ultimo frame/fallback -- stream
com gap nunca volta a desenhar. (3) Reprodutivel: fontes
recomp versionadas em recomp/ (present/threaded/header,
GPL-3 segregado), tools/sync_recomp.sh copia repo->recomp
(ur_novo+recomp) e falha se divergir (--check), recomp/
MANIFEST.sha256 36 arquivos. (4) HUD GPU: valid novo
desde o snapshot (flush do pend antes do diff, valid so
promove no flush) copia RT->held com mesmo gate <=1/4
frame/64 rects, contadores rt24b hudgpu/skip/seen;
strips CPU subtraem area autoridade-GPU (dirty+pend
subrects) p/ nunca semear VRAM velha sobre HUD GPU.
Provas: test_rt24b_pure (acquire tardio/watchdog/HUD GPU
diff), sink_plan/classifier/gif ASan+UBSan rc0 (gif 2
avisos UBSan preexistentes), golden D1195719, sync+check
OK, 5 TUs Switch -Wformat -Werror=format rc0 (threaded
-O3 sink -O2 present/frontend/main -Og), ar fresco 74
build/switch (NUNCA gsnull), relink libdeko3d nao-debug,
elf2nro --nacp, gate strings v30.1=2 GS-GPU=20 GS-PRESENT
rt24b=1 GS-LOGFULL rt24b=1 GS-WATCHDOG rt24b=5 rt24b=
hudgpu=2 acquire_timeout=1 stream_dead=1 v13=0. NRO
entrega-jogo/urban-gpu-rt24b.nro sha256
d711b1a221ac3b1399580943b7c3c01ef2fc309d103cd9d01ead36410effcf47
(90853432 B), NAO entregue ao Joao (pai revisa GPT antes).
Eden nao rodado (nao prova GPU/direct/held). Ressalvas:
destrutor threaded ainda join no worker (shutdown com
stream morto pode travar; publish/drain recuperam);
held pristine/ghost de strip encolhendo segue aberto;
epoch held pelo ultimo que casa a chave (sem pick de
frescor). Gate proximo log (mesmo clock/cena, tela
manda): sem travar minutos em combate, pisca zero/quase,
HUD dano correto (hudgpu refresh>0 se HUD GPU) + vida
100% + especial segmentada, direct janela >=78%,
stale/snapinv~0, pacing sem cauda 250 recorrente; se
travar, GS-WATCHDOG rt24b nomeia stage/present_stage e
stream_dead/acquire_timeout dizem a recuperacao.

rt24c (25/12/2026, crash de boot rt24b log urban__40, NAO
entregue): log inteiro -- boot v30.1, bringup 3/3, sink ON,
gs worker started, terceiro "present diag flags" 0,4923s e
"[BOOT] ERROR runtime initialization failed" 0,5424s, SEM
"test frame presented"/"runtime initialized" (rt23c boa:
diag3 0,4813 -> test frame 0,4858 -> runtime 0,4936).
Provado: processo vivo imprimiu o erro = initialize()
retornou false; present::initialize ja retornara true
(diag3 e early-return idempotente) e syncCore so retorna
false com rdram/gsVram nulos (inalterado) -- logo excecao
capturada pelo try/catch do PS2Runtime::initialize, cuja
mensagem ia so p/ std::cerr, invisivel no urban.log. Janela
de ~50ms: presentTestFrame->presentDeko3d->
acquireImageTimeout (NOVO rt24b: thread dedicada de acquire
+ cv.wait_for 250ms) ou syncCore->m_gs.init->RunOnWorker/
Drain (NOVO rt24/rt24b: watchdog cv.wait_for 1s). rt24
nunca rodou no hardware: suspeitos sao da pilha rt24+rt24b.
Hipotese (nao provada, excecao original nao vista): thread
de acquire era a UNICA thread worker sem
initWorkerThreadTls (GS/VU-GIF/IOP/card/input todas tem;
TPIDR_EL0=0 no libnx, thread_local = data abort -- mas
abort na thread mataria o processo sem a linha de erro,
entao TLS sozinho nao explica; candidatos que explicam:
std::thread ctor/cv.wait_for/steady_clock lancando
system_error, ou bad_alloc, na thread principal).
Correcao pilha: (1) thread de acquire inicializa TLS como
as outras + confere TPIDR_EL0!=0 (aligned_alloc null =
failed/abandoned, log acquire_tls_failed, sai sem tocar
deko3d); catch-all no worker (excecao escapando = terminate
sem log) marca failed e acorda o chamador. (2) Nenhuma
excecao de present derruba boot/EE: acquireImageTimeout,
presentDeko3d, presentImageView, present e
presentTestFrame capturam std::exception/... , logam
GS-WATCHDOG rt24c present_exception where/what/count no
urban.log (nunca so cerr), fila morta nomeada (decisao pura
gpu_fault_recovery), fallback framebuffer, retornam
false/-1; test frame falho loga test_frame_failed e tenta
fallback, boot segue p/ syncCore. started so apos ctor ok;
abandoned no catch (sem retry em loop, sem estado parcial,
detach de joinable protegido). (3) Watchdog
PublishLocked/Drain: wait_for lancando nao propaga --
log publish/drain_wait_exception fora do mutex + stream
morto declarado com descarte contado (mesma recuperacao
rt24b, sem enfraquecer o watchdog). Labels GS-PRESENT/
GS-LOGFULL/GS-WATCHDOG/rt24c=hudgpu. HUD vida/especial,
fallback/watchdog/held intactos. Provas: test_rt24c_pure
(fault recovery) + sink_plan ASan+UBSan rc0, classifier/gif
ASan+UBSan rc0, golden D1195719, sync+check OK, manifest
36 regenerado, 5 TUs Switch -Wformat -Werror=format rc0
(threaded -O3 sink -O2 present/frontend/main -Og; TMPDIR em
disco: /tmp tmpfs 512M estoura no -O3 do threaded), ar
fresco 74 build/switch (NUNCA gsnull), relink libdeko3d
nao-debug (DEVKITPRO=/opt/devkitpro), elf2nro --nacp, gate
strings v30.1=2 GS-GPU=20 GS-PRESENT rt24c=1 GS-LOGFULL
rt24c=1 GS-WATCHDOG rt24c=12 rt24c=hudgpu=2
acquire_timeout=1 stream_dead=1 present_exception=2
acquire_tls_failed=1 test_frame_failed=1 rt24b labels=0
v13=0 HOMEBREWNRO0=1 (idem rt24b). NRO
entrega-jogo/urban-gpu-rt24c.nro sha256
6711a9630f8632401e56de61af3220169c1e823c9c2b4debac191438689c487c
(90857528 B), NAO entregue ao Joao (pai revisa GPT antes).
Eden nao rodado (nao prova GPU/direct/acquire). Ressalvas:
causa exata nao provada -- se era outra excecao fora de
present/watchdog (ex. syncCore), rt24c ainda pode falhar
no boot, mas present/watchdog nao sao mais o caminho e o
erro nomeado diz onde; destrutor threaded join no worker
segue aberto (shutdown com stream morto). Gate proximo
log: passar do diag3, "test frame presented", "runtime
initialized", chegar ao combate sem fechar, pisca
zero/quase, HUD dano correto + vida 100% + especial
segmentada, direct janela >=78%, stale/snapinv~0, pacing
sem cauda 250 recorrente; se falhar, present_exception/
acquire_tls_failed/test_frame_failed nomeiam onde.

rt25 (25/12/2026, log urban__41 7oua "tudo preto", NAO
entregue): log inteiro -- boot v30.1, bringup 3/3, sink ON,
gs worker started, e no test frame (0,5446s)
"GS-WATCHDOG rt24c present_exception where=acquire timeout
rt24c staging what=Function not implemented count=1", fila
morta, "framebufferCreate FAILED", "presents skipped"; jogo
rodou 76s ate present=1160 com imagem na VRAM (nz_rgb=
204729) e nada na tela. Causa PROVADA na toolchain: a
excecao era std::thread::detach() da thread de acquire --
libnx newlib.o registra __syscall_thread_create/exit/join/
self mas NAO __syscall_thread_detach; pthread_detach do
libsysbase retorna ENOSYS (88) com o ponteiro nulo e o
libstdc++ lanca system_error. Corroboracao: GS worker
std::thread sem detach subia normal; publish wait_for
exercitado no proprio 7oua (publish_wait_ms=6470/232, sem
excecao) = wait_for/system_clock inocentes; poll thread de
input v18.3 ja tinha morrido de detach e virou pthread sem
detach. Segundo defeito: fallback framebuffer nunca
apresentava porque a swapchain deko3d e dona do NWindow
(framebufferCreate falha enquanto ela existe). Correcao:
(1) thread de acquire via pthread_create stack 1MB, handle
guardado, NUNCA detach/join; rc!=0 loga
acquire_thread_create_failed rc, fila morta, fallback;
acquire_thread_started nomeia o nascimento. (2) inAcquire
atomico em volta do dkSwapchainAcquireImage (reset nos
catch do worker). (3) tryFramebufferFallback: decisao pura
gpu_fallback_recovery -- framebufferCreate falhou + fila
morta + acquire fora = dkSwapchainDestroy (imagens/memblock
vazados) + retry (fallback_swapchain_destroyed); thread
dentro do acquire = fallback_blocked_acquire_inflight, sem
destruir em uso e sem marcar tried p/ sempre (retry quando
o acquire tardio voltar); framebufferCreate loga result;
fallback_presented loga o 1o frame via framebuffer.
Serializacao: present/presentImageView/testFrame sob
g_presentMutex, destroy nao corre com o chamador do
acquire; worker abandonado ve abandoned antes de adquirir.
Labels rt25 (GS-PRESENT/GS-LOGFULL/GS-WATCHDOG/rt25=hudgpu),
held/HUD/watchdog intactos, wait_for mantido (provado no
7oua). Provas: test_rt25_pure + sink_plan ASan+UBSan rc0,
golden D1195719 (classifier/gif nao incluem o header
alterado, nao aplicaveis a este delta), sync+check OK,
manifest 36 regenerado, 3 TUs Switch -Wformat
-Werror=format rc0 (threaded -O3 sink -O2 present -Og;
-Wno-error=format-truncation: truncacao preexistente no
overlay/sink ON, erro de formato de verdade segue fatal),
ar fresco 74 build/switch (NUNCA gsnull), relink libdeko3d
nao-debug (DEVKITPRO do backup devkita64; /opt/devkitpro
sumiu no restart), elf2nro --nacp, gate strings v30.1=2
GS-GPU=20 GS-PRESENT rt25=1 GS-LOGFULL rt25=1 GS-WATCHDOG
rt25=17 rt25=hudgpu=2 acquire_thread_started=1
fallback_swapchain_destroyed=1 fallback_presented=1
present_exception=2 acquire_timeout=1 stream_dead=1
rt24c labels=0 v13=0 HOMEBREWNRO0=1. NRO
entrega-jogo/urban-gpu-rt25.nro sha256
8b30c27596bab038318a96d676a307bc2825979d055cd05e83f2919074be4ca5
(90853432 B), NAO entregue ao Joao (pai revisa GPT antes).
Eden nao rodado (nao prova GPU/direct/acquire). Ressalvas:
destroy da swapchain com trabalho pendente na fila morta
(imagens vazadas) e caminho de recuperacao, nao provado em
hardware; destrutor threaded join no worker segue aberto;
travamento de combate/HUD dano da rt23c nao atacado aqui
(esta build so destrava boot/imagem). Gate proximo log:
acquire_thread_started, "test frame presented", "runtime
initialized", imagem na tela, combate minutos sem travar,
pisca zero/quase, HUD dano correto + vida 100% + especial
segmentada, direct janela >=78%, stale/snapinv~0, pacing
sem cauda 250 recorrente; se fila morrer, fallback_
swapchain_destroyed/fallback_presented provam imagem de
volta e present_exception nomeia a causa.

## rt26 (25/12/2026, log h5cb crash combate/HUD/cenario + plano prevencao)
Joao testou rt25: "Crash, bug na hud e cenario bugando em
algumas partes, crash ja no combate" (log urban__42 h5cb,
5394 linhas, present 1140, 69,86s, clocks CPU1581/GPU460).
Boot rt25 OK (acquire pthread, test frame, runtime init).
Provado no log: atlas ping-pong -- dois 576x576 expulsos e
re-subidos ~1x/present; janelas 1080-1140 alloc_fail=
retry_fail=unprot 43-46/30p, evict 61-85, reupload 60-66,
tex_kb 74-81MB, victim=576x576@age0, occ 87-91% frag
83-90% largest_free<331776 (fragmentacao, nao area).
Mecanismo: prev FIFO 32/flush expira dentro do frame
(~76 texturizadas/present), budget4 rank0 falha, retry sem
protecao expulsa o outro quente por adjacencia. Variantes
sem teto: live 113->441 p/ 239 params. HUD GPU cega por
construcao: snapshot valid fullscreen, redraw dentro do
valid nao gera diff (hudgpu=0); strip CPU frame-valid
recopiava gap sem escrita (hud78 seen7,0Mpx) sobre held =
HUD/cenario em partes. Crash SEM nome (sem excecao/fence/
stream/watchdog): nao declarar OOM/GPU fault.
Correcao rt26: (1) nunca retry sem protecao -- assemble
pos-flush com custo, quente/grande nunca vence fria e so
quente contem (rollback); (2) pin textura grande recente
teto contagem12/area2Mpx em toda tentativa; (3) contencao
reset defrag 1x/cooldown1024 submits, dentro recusa
TexTooBig replay CPU contada + cache de recusa; (4) teto
4 variantes/params eviction dirigida; (5) HUD redraw desde
snapshot (valid novo U redraw, epoch/seq gravados, gate
<=1/8), strip CPU so escrita nova na intersecao, overflow
descarta lote e ressuscita; (6) bounds copy slot/dims/atlas/
seed kill contado; (7) race acquire fechada (inAcquire sob
mutex, fallback decide/abandona sob mesmo mutex, timeout
notify). Plano pedido pelo Joao em docs/PLANO-PREVENCAO-
RT26.md + tools/check_rt26_log.py (gate objetivo do proximo
log: unprot0 victimhot0 resetdefrag<=1 reupload<=10
tex_kb<=16384 bounds0 epochmis0 direct>=24/30 stale/
snapinv0 pacing sem cauda 250). Revisao adversarial separada
BLOQUEOU 1a pilha (strip CPU morria apos overflow) --
corrigido + gate epochmis/reset limpa pin/variante.
Provas: test_rt26_pure (trace 576x576 fragmentado, rollback,
pin, contencao, variante, HUD fullscreen+redraw, bounds) +
sink_plan ASan/UBSan rc0, golden D1195719, classifier rc0
(gif UBSan preexistente left-shift, rc0), sync+check OK,
manifest 36 regenerado, 3 TUs Switch -Wformat -Werror=format
rc0 (threaded -O3 sink -O2 present -Og, truncacao historica
declarada), ar fresco 74 build/switch (NUNCA gsnull),
relink libdeko3d nao-debug, elf2nro --nacp, strings
v30.1=2 GS-GPU=20 GS-PRESENT rt26=1 GS-LOGFULL rt26=1
GS-WATCHDOG rt26=17 rt26=hudgpu=2 victimhot=2 v13=0
rt25=0 HOMEBREWNRO0=1. NRO entrega-jogo/urban-gpu-rt26.nro
sha256 976e4b050fe1d16374a7202aef92e77300feab4331e0db569ffb41adfad2c2bc
(90873912 B), NAO entregue ao Joao (pai revisa GPT antes).
Eden nao rodado (nao prova GPU/direct/held). Ressalvas:
causa do crash segue sem nome -- contencao/bounds/race
fecham caminhos plausiveis sem mascarar; WS grande acima
do pin cai em reset/recusa contados; redraw cena parcial
<=1/8 copia sobre held (tela decide). Gate hardware: combate
minutos sem crash, pisca zero/quase, HUD dano/vida/especial
corretos, cenario sem partes, hudgpu refresh>0 se HUD GPU,
check_rt26_log.py OK, mesmo clock/cena p/ ms.

## rt27 (25/12/2026, log w1g6 direct30/30 mas HUD/cenario/crash)
Joao testou rt26: boot ok sem crash nomeado, direct_win
30/30, anti-thrash funcionou (unprot0 victimhot0 reupload0,
atlas 54-61%), mas HUD meio piscando, cenario preto que
volta, pacing avg 83-88ms present 33/150/250, hudgpu
refresh0 skip119 seen3,55Mpx, seed ~50MB+rb 65-71MB/janela
30 clocks 1581/460, e crash silencioso no combate: present
para 1140/66,96s, heartbeat para 67,82s, EE gira 94% ate
73,32s sem excecao/watchdog/stream/bounds/epochmis. Tela
manda: flicker/preto NAO zerou apesar de stale0.
Provado no log: held/snap ~15/15 por janela (alternancia
de fase), hudredraw 16-17/janela com refresh0 (redraw
coleta cena inteira, gate <=1/8+<=32 reprovava o lote todo
e/ou overflow cap128; HUD novo nunca chegava ao held),
seed_full ~13/janela (snapshot semeado de VRAM), mat
449/janela rb 71MB merge 252ms (parcial lia dirty rect
inteiro por cruzar pagina tocada), feedback recusado
1266/408800 cum. Hipoteses (nao provadas): snapshot preto/
parcial alternando com live = cenario preto; stall sem
nome = worker preso sem EE publicar (watchdog rt24b so
avaliava em publish/drain).
Correcao rt27: (1) HUD refresh so rect pequeno <=1/16 do
frame (coleta e filtro; cena contada hudscene fora do
lote), teto total <=1/8 intacto, skip com motivo nomeado
ovf/px/rect/scene; (2) snapshot 2 fases RT->staging->
amostra nz->held, preto colapsado com held bom rejeitado
contado snapblack sem renovar idade (prepare5 estado
0/1/2); (3) readback parcial clipado as celulas de pagina
tocadas, resto segue dirty (particao exata), contador
matclip_savedkb_win/matpartial_win; (4) watchdog
independente em thread propria (pthread via std::thread
sem detach): pendente>0 sem progresso = stall_warn 1s com
stage/present_stage/chunk/exec_age no log flush por linha,
teto 5s = stall_dead + appendCrashLine + stream morto
mesma recuperacao rt24b; sem pendente nunca declara.
Causa do crash segue NAO declarada. Revisao adversarial
auto documentada: cap rect 1/32->1/16 (barra vida larga),
amostra snapshot stride64 (staging uncached), rejeicao nao
renova idade, clip nao toca valid/ordem, watchdog nao
enfraquece fallback. Provas: test_rt27_pure + sink_plan
ASan/UBSan rc0, golden D1195719, sync+check OK, manifest
regenerado, 3 TUs Switch -Wformat -Werror=format rc0
(threaded -O3 sink -O2 present -Og; formato pegou args a
mais na 1a tentativa, corrigido), ar fresco 74
build/switch (NUNCA gsnull), relink libdeko3d nao-debug,
elf2nro --nacp, strings v30.1=2 GS-GPU=20 GS-PRESENT
rt27=1 GS-LOGFULL rt27=1 GS-WATCHDOG rt27=18 rt27=hudgpu=2
hudrefresh_win=1 snapblack_win=2 matclip_savedkb_win=1
v13=0 rt26 labels=0 HOMEBREWNRO0=1. NRO
entrega-jogo/urban-gpu-rt27.nro sha256
452a37124d2a6f01882e71f1195a76098fbd3c9a722cbb1b38be589514356591
(90878008 B), NAO entregue ao Joao (pai revisa GPT antes).
Eden nao rodado (nao prova GPU/direct/held). Ressalvas:
HUD com bbox >1/16 segue fora (hudscene denuncia); fade
preto legitimo pode rejeitar snapshot ate teto idade 3;
clip reduz rb so se touch << bbox (matclip prova); stall
nomeia onde parou, nao a causa. Gate hardware
tools/check_rt27_log.py: direct>=24/30 stale/snapinv0,
hudrefresh_win>0 com hudredraw>0, matclip_savedkb_win>0,
pacing sem cauda, sem stall_dead/stream_dead; tela: HUD
vida100%/especial segmentada sem meio piscar, cenario sem
preto, combate minutos sem crash -- se travar, stall_warn/
dead nomeia o stage (silencio sem stall = outro caminho).

## rt27b (25/12/2026, bloqueios GPT rt27: stall fila vazia + try_to_lock mudo)
GPT BLOQUEOU rt27 p/ teste controlado: (a) stall so
declarava com pending_chunks>0 -- EE travado antes de
publicar (fila vazia) invisivel, assinatura plausivel do
crash silencioso w1g6 (EE 94% spin, present/heartbeat
param, zero excecao); (b) try_to_lock em m_queueMutex
falhando pulava o ciclo sem registrar contencao -- mutex
preso = watchdog mudo e, pior, declare adquirindo o mutex
bloquearia em silencio. Provado: furos no codigo rt27.
Hipotese segue: causa do crash w1g6 nao declarada.
Correcao rt27b (decisao pura gpu_stall_decision em
gpu_sink_plan.hpp, 3 stalls separados no log/gate):
(1) heartbeat independente: producer_seq atomico no
Enqueue de trabalho GS (Present e Sync de apresentacao
fora -- latch tem present_seq proprio, present stale nao
mascara EE girando); producer_stall_dead so com produtor
E present congelados >=5s e watchdog armado (produtor+
present+publish reais, linha heartbeat_armed prova
cobertura; boot nao declara). Present vivo + produtor
parado = espera legitima (loading/menu/filme): warn
tardio 10s, nunca dead. Gap de tick >2s (suspend/clock
jump) reseta baselines. (2) queue_lock_stall: try_to_lock
falhando continuo conta episodio/total/max, warn 1s,
dead 5s nomeado; episodio >=250ms loga
queue_lock_contention ao acabar (rate-limit 5s +
suppressed contado). Dead sem adquirir o mutex:
DeclareStreamDeadNoLock marca morto por atomico, acorda
cvs antes do log, fila intocada em quarentena.
(3) worker_stall separado: pendente sem progresso OU
Execute unico aberto >= teto (fila vazia nao esconde
chunk preso); sem mutex, worker nao declara por dado
velho (have_queue=0 na linha). (4) quarentena/epoch:
morte sobe epoch, pendentes+spare movidos p/ m_quarantine
(nunca reusados/liberados antes do destrutor), worker
pos-morte quarentena em vez de spare, publish recheca
morto sob o lock e spare so com stream vivo+mesma epoch
(gpu_chunk_reuse_ok). Correcoes rt27 intactas (HUD rect
pequeno+skip nomeado, snapshot anti-preto, clip parcial);
labels GS-PRESENT/GS-LOGFULL/GS-WATCHDOG/rt27b=hudgpu.
Auto-revisao adversarial documentada: Sync(Presentation)
enfileirando mascarava producer_seq (excluido); declare
NoLock acorda cvs antes de noteQueueDead/log; quarentena
limitada (pendente<=limit, spare<=64); producer_dead nao
cura EE girando -- nomeia + fallback, causa segue aberta;
pre-arm/boot sem cobertura producer (heartbeat_armed
denuncia). Provas: test_rt27b_pure (ocioso legitimo,
worker pendente/Execute, producer w1g6, espera legitima
nunca dead, boot nao armado, queue_lock, suspend reset,
ja morto, quarentena) + sink_plan ASan/UBSan rc0, golden
D1195719, check_rt27b_log.py falha no w1g6 (sem labels
rt27b/heartbeat_armed) e em sintetico relabelado
(pacing/stale reais), sync+check OK, manifest 36
regenerado sha256sum -c OK, 5 TUs Switch -Wformat
-Werror=format rc0 (threaded -O3 sink -O2 present/
frontend/main -Og; truncacao historica declarada
-Wno-error=format-truncation), ar fresco 74 build/switch
(NUNCA gsnull), relink libdeko3d nao-debug, elf2nro
--nacp, strings v30.1=2 GS-GPU=20 GS-PRESENT rt27b=1
GS-LOGFULL rt27b=1 GS-WATCHDOG rt27b=21 rt27b=hudgpu=2
worker_stall=1 producer_stall=1 queue_lock_stall=2
queue_lock_contention=1 heartbeat_armed=1
quarantined=2 hudrefresh_win=1 snapblack_win=2
matclip_savedkb_win=1 v13=0 rt27 antigo fronteira=0
HOMEBREW=1 NRO0=1. NRO entrega-jogo/urban-gpu-rt27b.nro
sha256 652bfe92087b485991604f6104000a5acb20964f772d9dc37c755b1dea1c2963
(90882104 B), NAO entregue ao Joao (pai revisa GPT antes).
Eden nao rodado (nao prova GPU/direct/stall). Ressalvas:
EE girando com latch vivo so avisa (nunca dead -- matar
stream em loading/filme legitimo seria pior); stall
nomeia onde parou, nao a causa; destrutor join com worker
preso segue aberto. Gate hardware
tools/check_rt27b_log.py: heartbeat_armed presente,
nenhum worker/producer/queue_lock_stall_dead nem
stream_dead, direct>=24/30 stale/snapinv0,
hudrefresh_win>0 com hudredraw>0, matclip_savedkb_win>0,
pacing sem cauda; warns contados/reportados; tela: HUD
vida100%/especial segmentada sem meio piscar, cenario
sem preto, combate minutos sem crash -- se travar, o
stall nomeado diz qual dos tres (silencio sem stall =
outro caminho).

## rt28 (25/12/2026, log 390v rt27b + tela do Joao)
Tela rt27b: HUD piscando e cenario preto que volta, "mesma
coisa", e crash no combate sem stall/excecao/[crash] com
heartbeat_armed presente. Log 390v: hudrefresh_win=0 toda
janela, hudskip_ovf cumulativo 161, epochmis=2 cumulativo,
stale1-13, pacing89-117ms, snapblack_win=0, gsQueue8/8 no
fim. Provado: (1) coleta HUD cap128 sem coalescer enchia
de subrect de cena e overflow limpava o lote inteiro;
(2) epochmis era cumulativo (2 eventos na transicao, nao
por janela) e seq regredido = epoch reciclado mesma chave;
(3) stale = held expirando teto3 em rajada desenho>completa;
(4) clip economizou rb/ktri ~20% e merge_ms, mas mat/janela
3,1x e seed_kb/ktri +11% (custo fixo parcial + resto volta);
pacing pior nas janelas finais correlaciona atlas94-95%/
tris maior, regressao do clip nao provada; (5) morte
instantanea: sem fsync em log nenhum (fflush so), watchdog/
worker fora do Execute sem catch-all, excecao generica sem
tipo, quarentena sem teto, detach auditado = 0 restante.
Hipotese segue: causa do crash e do preto nao declaradas.
Correcao rt28: acumulador HUD priorizado cap128 (barra
larga/fina > pequeno > resto, despejo contado, nunca limpa
tudo) + fatia refresh <=32/<=1/8 (primeiro ate 1/4 se
coalescido) + adiado re-adicionado (parte velha = pisca);
snapshot preto parcial por celula 4x4 (snapblack_partial_win
+ snapcell_min_pct denunciam o preto que nz global nao via);
epochmis por motivo seq/key/inv por janela + tracking limpo
(conta 1x); held teto3->6 com stale_win exp/nosnap/key
(idade contada, sem renovar sem snapshot); clip worth
(economia>=metade e >=16Kpx, senao merge full contado
matclip/matfull/clippx/totalpx); morte instantanea: fsync
Error/Warn + appendCrashLine fsync + stage.txt 1s do
watchdog com stage_write_max_ms (log.cpp/h versionados em
recomp/src/urban), catch-all entrada worker/watchdog,
excecao Execute nomeada bad_alloc/length/other com
declaracao apos 8 repetidas, quarentena teto64 despejo
contado. Anti-thrash/held/watchdog/fallback intactos.
Auto-revisao adversarial: fatia coalescida>1/8 voltaria a
refresh0 (corrigido primeiro ate1/4+teste); adiado de
valid-diff pode persistir contado ate despejo; celula preta
legitima segura held no maximo ate teto6; clip full escreve
alem do tocado igual rt26 (ordem guard intacta); fsync
stage pode atrasar tick do watchdog (max medido no stage);
quarentena despeja buffer pos-morte (risco UAF residual
declarado vs OOM, cap so atinge pos-morte). Provas:
test_rt28_pure (overflow HUD no meio da cena, fatia,
adiado retido, epochmis, stale, clip, morte, celula) +
sink_plan ASan/UBSan rc0, golden D1195719, gate
tools/check_rt28_log.py falha no 390v (sem labels rt28/
heartbeat/stage), sync+check OK, manifest 38 sha256sum -c
OK, 4 TUs Switch -Wformat -Werror=format rc0 (sink/
threaded/present/log; truncacao historica declarada), ar
fresco 74 build/switch (NUNCA gsnull; ninja cheio evitado
p/ nao rebuildar gerados por log.h), relink libdeko3d
nao-debug, elf2nro --nacp, strings v30.1=2 v13=0
GS-PRESENT rt28=1 GS-LOGFULL rt28=1 GS-WATCHDOG rt28=24
rt28=hudgpu=2 heartbeat_armed=1 hudrefresh_win=1
huddrop/hudslice/epochmis/matclip/matfull/
snapblack_partial/stale_win/GS-STAGE/worker_exception=1
rt27b=0 HOMEBREWNRO0=1. NRO entrega-jogo/urban-gpu-rt28.nro
sha256 26ff03b579fcb5fe764de489ddb8409acca5d42519ea200493b3aa3ed1e03f85
(90718264 B), NAO entregue ao Joao (pai revisa GPT antes).
Eden nao rodado (nao prova GPU/direct/held). Nenhuma
correcao visual declarada sem veredito do Joao. Gate
hardware tools/check_rt28_log.py + stage.txt: heartbeat,
sem stall_dead/stream_dead/excecao, direct>=24/30,
hudrefresh_win>0 com hudredraw>0, epochmis_win seq<=1
key/inv0, stale0, pacing sem cauda, truncado sem nome
exige GS-STAGE; tela: HUD sem piscar, cenario sem preto,
combate minutos sem crash -- se crashar, stage.txt diz
onde estava e stall/excecao nomeia o tipo.

## rt28b (25/12/2026, bloqueio GPT rt28)
Defeito provado por leitura (nao hipotese): em
direct_present_prepare5 o caminho skip_reason != None
executava held_redraw.clear() sem recolocar hud_deferred
(sucesso recolocava nas linhas seguintes) -- refresh
recusado descartava a atualizacao HUD adiada e a parte
velha ficava no held (pisca residual). Auditoria dos
outros clears: epoch mismatch descartava silencioso,
snapshot aceito consumia sem contador, held_clear_tracking
(kill/account_lost) descartava sem nome; flush/fence/
snapshot-preto/fallback nao limpavam, mas sem prova nem
contador. Correcao rt28b: gpu_hud_accum_settle() puro e o
unico ponto de clear do acumulador; so consome apos
aplicacao confirmada (refresh fence OK ou snapshot
aceito), skip/falha/fallback retem tudo e recolocam o
adiado explicitamente (fatia vazia com adiado tambem),
descarte legitimo epochmis/sink-morto devolve contagem p/
contador nomeado. Contadores janela hudretain_win/
hudfailretain_win/hudrestore_win/huddiscard_epochmis_win/
hudsnapconsume_win/hudkilldiscard_win/hudpend + rt28b=
cumulativo no format_stats. Watchdog stall, quarentena
epoch, anti-thrash, held anti-preto/celula, clip readback,
fallback e HUD vida/especial intactos; nada GPL novo.
Provas: test_rt28b_pure (skip PxGate forcado com adiados
provando pendencia vida+especial, skip repetido sem
duplicar, aplicado consome+recoloca, falha snapshot/
fallback sem perda, snapshot consome, epochmis/sink-morto
descarte nomeado) + test_gpu_sink_plan ASan/UBSan rc0,
golden CRC D1195719, gate tools/check_rt28b_log.py OK em
sintetico bom e FALHA em defer sem retain/restore e sem
labels, sync_recomp+check OK, manifest 38 sha256sum -c
OK, 3 TUs Switch -Wformat -Werror=format rc0 (threaded
-O3 sink -O2 present -Og; truncacao historica declarada),
ar fresco 74 objs build/switch (NUNCA gsnull), relink
libdeko3d nao-debug, elf2nro --nacp, strings v30.1=2
v13=0 GS-GPU=20 GS-PRESENT rt28b=1 GS-LOGFULL rt28b=1
GS-WATCHDOG rt28b=24 GS-STAGE rt28b=1 rt28b=hudgpu=2
heartbeat_armed=1 hudretain/failretain/restore/discard/
snapconsume/killdiscard=1 hudpend=2 rt28 antigo fronteira=0
HOMEBREW=1. NRO entrega-jogo/urban-gpu-rt28b.nro sha256
291338793e4cdd22dc0c0c41311677fcfa10ea953789b154ada71a556f479418
(90935352 B), NAO entregue ao Joao (pai revisa GPT antes).
Eden nao rodado (nao prova GPU/direct/held). Ressalvas:
skip repetido reconta retidos por present (hudpend e a
pendencia real, teto cap128 com despejo priorizado
contado); sink morto descarta pendente nomeado
(hudkilldiscard_win>0 falha no gate); causa do crash/
preto do 390v segue nao declarada. Gate hardware
tools/check_rt28b_log.py + stage.txt: heartbeat, sem
stall_dead/stream_dead/excecao, direct>=24/30,
hudrefresh_win>0 com hudredraw>0, huddefer_win>0 exige
retain/failretain/restore>0, hudkilldiscard_win=0,
epochmis_win seq<=1 key/inv0, stale0, pacing sem cauda;
tela: HUD vida100%/especial segmentada sem piscar,
cenario sem preto, combate minutos sem crash.

## rt29 (25/12/2026, log dg6p rt28b degradacao tardia)
Log inteiro (6577 linhas, present2100/184,9s, stage
worker12/present3/pending8): heartbeat armado, zero
stall/stream_dead/excecao, 3 queue_lock_contention 250ms,
hudrefresh17-24, epochmis0, snapblack0; gate rt28b falhou.
Provado: (1) tex_dec explode P1860+ p/ 1100-1500/janela
(tex_up 42-156, tex_hit 1500->650-800) -- add_plan
decodificava ANTES do atlas; residente subido nao precisa
pixel (flush so le cache p/ nao-subido) e o miss do cache
cap128 inundado de variantes pagava decode + expulsava WS
do cache; gsw99%/gsQueue8/8/publish_wait crescente =
worker saturado, present estica, fase desenho domina
(draw26/complete4), held expira teto6 (stale exp9).
(2) victimhot 60-94 so P2010+ (tex_kb37-43MB, reupload
106-121, frag89-95%, largest_free90112<320x320) com
resetdefrag=refusethrash=0: contencao rt26 nunca disparava
porque alloc_evict (1o passo do multi) e o multi rank0
expulsavam quente/grande sem o veto do assemble; pin
131072px nao cobria o 320x320 (102400px) expulso @age105.
(3) huddrop 11k/janela, hudpend=128 sempre, defer/restore
2,8-3,6k: coleta cap128 sem coalescer, despejo sem nome
por classe (vida/especial nao provaveis). Hipotese: qual
efeito/cena inunda variantes P1860+ e se decode e a causa
unica do pacing -- gate texdec/decskip + tela decidem;
veredito da tela rt28b segue pendente, nenhuma correcao
visual declarada. Correcao rt29: decode sob demanda
(gpu_tex_decode_needed, atlas primeiro, recusa nao
decodifica, decskip_win nomeado); veto quente/grande em
alloc_evict+multi (hotblocked_win, falha limpa p/
assemble/contencao reset-cooldown/recusa, nunca ping-pong;
pin alinhado 65536px cap12/area intactos); HUD coalesce
na coleta (contido/sobreposto/adjacente uniao sem
desperdicio teto1/16, segmentos da especial fundem na
faixa), classe0 nunca despejada/expulsa (drop0 contado p/
gate), despejo por classe huddrop0/1/2+hudcoal; streak de
desenho nomeado drawstreak_max (teto held6 intacto).
Watchdog/quarentena/anti-thrash/held anti-preto/fallback/
HUD vida100%/especial intactos; nada GPL novo.
Auto-revisao adversarial: residente subido sem pixel no
cache -- evict+realloc posterior decodifica no add (slot
ausente), barreira reseta atlas+cache juntos, pend
protegido em alloc/variant/cache; veto pode converter
thrash em reset (1/cooldown1024 submits) ou recusa CPU
(refusethrash gate<=10 nomeia, reset repetido <5 janelas
falha no gate, reupload/tex_kb so estouram na janela do
reset); variant evict_key segue podendo tirar variante
velha quente nao-pinada (17-28/janela, nao e o driver);
merge HUD copia gap da uniao do frame vivo (limitado:
uniao<=soma ou faixa de barra gap<=32); classe0 x128
nao-fundivel despeja contado e gate falha nomeado; streak
e so telemetria, stale so cai se complete voltar.
Provas: test_rt29_pure (decode flood1300=0, veto 320x320
quente + alternativa fria, pin320, HUD coalesce/classe0
sob inundacao4000) + suite sink_plan ASan/UBSan rc0
(mecanica antiga de eviction agora com vitima fria
age>192, expectativas HUD por cobertura), golden
D1195719, gate tools/check_rt29_log.py FALHA no dg6p (sem
labels rt29) e OK em sintetico bom, sync_recomp+check OK,
manifest 38 sha256sum -c OK, 3 TUs Switch -Wformat
-Werror=format rc0 (threaded/present/sink; truncacao
historica declarada; devkitPro restaurado do backup
devkita64 apos restart), ar fresco 74 build/switch (NUNCA
gsnull), relink libdeko3d nao-debug, elf2nro --nacp,
strings v30.1=2 v13=0 GS-GPU=20 GS-PRESENT rt29=1
GS-LOGFULL rt29=1 GS-WATCHDOG rt29=24 GS-STAGE rt29=1
rt29=hudgpu=2 heartbeat_armed=1 texdec/decskip/hotblocked/
hudcoal/huddrop0/drawstreak=1 rt28b labels=0 HOMEBREW=1.
NRO entrega-jogo/urban-gpu-rt29.nro sha256
7dec46ecb72d7c74e73c6dbba32717c9ae13d4d874676978ed345a43ef65d2f0
(90722360 B), NAO entregue ao Joao (pai revisa GPT antes).
Eden nao rodado (nao prova GPU/direct/held). Gate hardware
tools/check_rt29_log.py + stage.txt mesmo clock/cena:
heartbeat, sem stall_dead/stream_dead/excecao,
direct>=24/30, texdec_win<=300 com decskip_win>0,
victimhot=0 (hotblocked/resetdefrag nomeiam contencao,
reset nao repete <5 janelas), huddrop0_win=0,
huddrop_win<=2500, hudrefresh_win>0, stale0,
drawstreak_max<=6, pacing avg<=50 max<=250; tela: HUD
vida100%/especial segmentada sem piscar, cenario sem
preto, combate minutos sem crash -- tela manda.

## rt30 (25/12/2026, integra P1+P2 sobre rt29; NAO entregue)
Retomada com aprovacao explicita de Joao (permanente
build/git neste projeto, "Aprovo sempre" 24/12, ordem de
acabar tudo 25/12). Conteudo: labels rt30 (40 literais,
4 arquivos: threaded/present/gs_novo_backend/deko3d_sink)
sobre o codigo ja commitado P1 (watchdog com
initWorkerThreadTls, unica thread worker fora do
invariante rt24c; hipotese isolada, causa do crash NAO
comprovada) + P2 (paginas escritas bitset512 == vetor+
sort por oraculo, host 7,1->2,4us/chamada; gargalo
seed/rb/merge 20-25ms/present worker 8/8 quantificado e
NAO resolvido; ganho Switch NAO declarado; 30fps
bloqueado). Gate tools/check_rt30_log.py (rt29 + morte
instantanea sem stage = falha). Flags declaradas sem
assumir: runtime do ninja SEM -fno-exceptions (excecoes
ligadas por default; base -g -Og -DDEBUG do
compile_commands, receita threaded -O3 sink -O2 present
-Og); -fno-exceptions existe SO no script isolado
tools/build_deko3d_sink_switch.sh, nao na TU do jogo.
devkitPro presente em /opt/devkitpro (sem restaurar).
Provas: check_thread_tls rc0 (worker/watchdog/acquire),
test_gpu_sink_plan ASan/UBSan rc0, golden D1195719 rc0,
gate rt30 OK em sintetico bom e FALHA no sintetico rt29
(sem labels rt30/heartbeat/stage), sync_recomp + --check
OK, manifest 38/38 sha256sum -c OK, 3 TUs Switch
-Wformat -Werror=format rc0 (threaded -O3 present -Og
sink -O2; truncacao historica declarada
-Wno-error=format-truncation, 2 warnings), ar fresco
74 objetos build/switch (NUNCA gsnull), relink
libdeko3d nao-debug (libdeko3d.a, nao libdeko3dd.a),
elf2nro --nacp, strings ELF v30.1=2 v13=0 GS-GPU=20
GS-PRESENT rt30=1 GS-LOGFULL rt30=1 GS-WATCHDOG rt30=24
GS-STAGE rt30=1 rt30=hudgpu=2 heartbeat_armed=1
texdec/decskip/hotblocked/hudcoal/huddrop0/drawstreak
presentes GS-PRESENT rt29=0 HOMEBREW=1 NRO0=1 (header
NRO). ELF bin/urban-gpu-rt30.elf sha256
2843261a89a65b7d4341c2d65624bc273f9645f2afb628a7f4018c970468698a
(180669552 B). NRO entrega-jogo/urban-gpu-rt30.nro
sha256
8f4614261c80834d8af72f931b974d3ff9a51826ac668ec913c50ac433997899
(90939448 B), NAO entregue ao Joao (pai revisa antes).
Eden nao rodado (nao prova GPU/direct/held). Ressalvas:
causa crash NAO comprovada, desempenho NAO resolvido,
30fps bloqueado, nao declarar estavel/ganho Switch;
tela do Joao mesmo clock/cena + gate rt30 decidem.

## rt31 (25/12/2026, pisca-pisca; NAO entregue)
Joao: "Vamos focar em resolver primeiro o pisca pisca";
missao2 loading PAUSADA (instrumentacao preservada em
build/tmp-rt31-missao2-pausada/, nao commitada). Auditoria
log z5ml rt30: stale todo nosnap (11/118 janelas >=900,
max 13/30, agrupado transicoes 990-1020/1650-1680/
3450-3480), snapblack 23 em 6 janelas, prepare_fail 35 nas
pesadas (817 cum, maioria boot), epochmis inv8 cum/2
janelas, huddrop max 1213/janela. Causa provavel (codigo+
log, NAO comprovada sem tela): 1 present nao-direct
(fallback/gated/prepare_fail) invalidava held_gate_
(gs_novo_backend) e os seguintes em fase de desenho
mostravam RT parcial Live (stale nosnap) ate o proximo
snapshot completo = areas piscando. Menor alteracao (UMA):
graca de 1 present nao-direct no GpuHeldFrameGate
(note_nondirect; 2o consecutivo invalida, chave+idade<=6
seguem, fallback preservado), contadores rt31=grace/
graceinv no GS-PRESENT, labels rt31 4 arquivos, gate
check_rt31_log flicker (pesada: nosnap>2 ou snapblack>2
falha). Provas: test_gpu_sink_plan ASan/UBSan rc0
(rt31_pure trace z5ml), gate sintetico bom rc0/pisca rc1/
log Joao rt30 rc1, golden D1195719, sync+manifest 38/38,
5 TUs Switch -Wformat rc0 (threaded -O3 sink -O2 present
-Og runtime/Audio base; runtime/Audio recompilados p/
purgar objetos da instrumentacao missao2 pausada), archive
74 objetos do build dir (extrair archive corrompe membros
de basename duplicado Deci2/FileIO/RPC/System -- nao
repetir), relink libdeko3d nao-debug, elf2nro --nacp,
strings v30.1=2 v13=0 GS-GPU=20 GS-PRESENT rt31=1
GS-LOGFULL rt31=1 GS-WATCHDOG rt31=24 GS-STAGE rt31=1
rt31=grace=1 heartbeat=1 rt30=0 rt31-load=0 HOMEBREW=1.
ELF bin/urban-gpu-rt31.elf sha256
7cc14b9b23aa66d252b226a807c3147341c42c94d22770aa8e6e86c44a85da88
(180666232 B). NRO entrega-jogo/urban-gpu-rt31.nro sha256
e7b00bfaedda353d290af4f24ff10f0b9cf3a6faa994035e6e792bf6d8f0ea42
(90935352 B), NAO entregue (pai revisa GPT antes). Eden
nao rodado. Ressalvas: pisca NAO declarado resolvido sem
tela do Joao mesmo clock/cena + gate rt31; risco da graca
= held da cena anterior por ate idade 6 presents apos 1
fallback isolado; desempenho/30fps seguem bloqueados.

## rt32 (25/12/2026, pisca snapblack; branch equipe-pisca-rt32, NAO entregue)
Joao na rt31: areas piscando continuam. Log 0en4: gate rt31
FAIL 3 janelas pesadas (930 nosnap8, 960 nosnap5, 1410
snapblack5), grace/graceinv 5/5 (rajada pf+gated 4 e 7 fura
a graca de 1), snapblack 1@930/1@1350/1@1380/5@1410 com
stale exp 2@1380/9@1410, huddrop 1260/1081/555 so classe1/2
(classe0=0 sempre, zero de 960+), stale exp30 de 1440+
complete=0 cena parada/quit (outra equipe). Causa
COMPROVADA codigo+log: rejeicao anti-preto protegia o held
mas o present snapblack exibia o RT vivo preto/parcial
(deko3d_sink devolvia rt_color) e o snapshot nao renovado
expirava o held p/ stale exp/Live parcial. UNICA mudanca:
present snapblack mostra held mesma chave ate 6 seguidos
desde o ultimo snapshot aceito (gpu_snapblack_show_held;
idade nao renova, fade aparece apos teto, chave divergente
= Live contado rt32snap=held/live + rt32snap_win no
GS-LOGFULL), labels rt32, gate check_rt32_log (pesada
complete>0: nosnap>2 ou snaplive>2 falha; congelada
complete=0 contada nomeada fora do flicker). HUD intocado,
VRAM unica, fallback preservado, sem GPL. Detalhe/timeline/
matriz em docs/PISCA-RT32.md. Provas: test_gpu_sink_plan
ASan/UBSan rc0 (rt32_pure novo, rt31_pure preservado),
golden D1195719, gate sintetico bom rc0/pisca rc1/
congelado rc0/log 0en4 rc1, sync+manifest 38/38, 3 TUs
Switch -Wformat -Werror=format rc0 (threaded -O3 sink -O2
present -Og; devkitpro restaurado do backup apos restart
da VM), archive fresco 74 objetos do build dir na ordem do
build.ninja (sem extrair basename duplicado), relink
libdeko3d nao-debug so build/switch, elf2nro --nacp,
strings v30.1=2 GS-GPU=20 GS-PRESENT rt32=1 GS-LOGFULL
rt32=1 GS-WATCHDOG rt32=24 GS-STAGE rt32=1 rt32=grace=1
rt32snap=held=1 rt32snap_win=held=1 heartbeat=1 rt31=0
rt32-load=0 HOMEBREW=1. ELF bin/urban-gpu-rt32.elf sha256
28f70bbc4dfca523aaa6dc7e7ff14324b02c4b4c51fbbf846f3adad9cbfe9d95
(180673880 B). NRO entrega-jogo/urban-gpu-rt32.nro sha256
dd0be130ede61bcc77437cd32a7576c353c7822a654c7197f4556f76521a7526
(90943544 B), NAO entregue (pai revisa GPT antes). Eden nao
rodado. Ressalvas: pisca NAO declarado resolvido sem tela
do Joao mesmo clock/cena + gate rt32; rajada nao-direct
930/960 nao atacada (proximo experimento declarado se a
tela seguir piscando na transicao); risco = held anterior
por ate 6 snapblack seguidos em fade legitimo;
desempenho/30fps seguem bloqueados.

## rt65 (26/12/2026, tudo combinada; NAO entregue)
Joao rt64: HUD Brad retrato/barra/nome ok, icone corpo
verde solido, V16; quit titulo faixa preta centro V46
travado. Log l8ad gate FAILED stream_dead blocked0
cpu_ok0 pacing med117/max160 (rt63 med25) exact445
copy_kb10035 seed/rb86k hang13 Quit0 ABA0 gs6a0 gif65s
vsync45.9 wake64 vsint64 CD191. rt65 id=rt65-tudo-
combinada: FPS apresentado direct+software 500ms L3+R3
(cherry-pick c392845), amplo dual sem copia (HUD/pacing)
exact so nao-amplo, quit culpado7 CD stream wake contado
sem escrever ABA, held180/grace3 Live parcial bloqueado,
missao2 mantida, decoder shadow opt-in kill-switch cap
4MiB diff1/64 SERVE proibido native OFF padrao. Gate
check_rt65_log rejeita l8ad passa sintetico, host OK
exact2016 amplo197 exact_needed307 golden D1195719,
8TUs -Wformat archive74 relink libdeko3d elf2nro --nacp
strings rt65=5 rt64=0. NRO entrega-jogo/urban-gpu-rt65.nro
sha256 bb7088c395ffc1f534cf4fd6de9562a32bda820dc1371b3e3db7e7951f991960
90959928 B. NAO entregue, correcao NAO declarada, pai/GPT.

## rt66 (26/12/2026, tudo combinada; NAO entregue)
Joao rt65 log t0zs gate OK pacing med23/max111, contador
presented 45-47 menu mas tela combate 10-15: presented
contava held repetido. rt66 id=rt66-tudo-combinada:
overlay FPS UNICO (snapshot normal completo conteudo
mudado direct / scanout fresco software, commit apos
sucesso; held/recaptura/preto/live/cache nunca), log
presented+unique+repeat; quit linha 5s IMR/SIGLBLID/IO/
same_pc + latches ultimo SIGNAL/FINISH, ack CSR e GIF
(so leitura, sem ABA/fabricar); pisca/HUD/missao2/decoder
shadow como rt65. Gate check_rt66 rejeita t0zs real passa
sintetico, host OK unique truth table exact2016 amplo197
golden D1195719, 8TUs -Wformat archive74 relink
libdeko3d elf2nro --nacp strings rt66=5 rt65=0 (link
exigiu overload compat card legado newFrame=false).
NRO entrega-jogo/urban-gpu-rt66.nro sha256
c55974ccfbda05a186f542e6fb374dd85097c6a5e21d62c852f9db1a8321b47e
90964024 B. NAO entregue, correcao NAO declarada, pai/GPT.

## rt67 (26/12/2026, tudo combinada; NAO entregue)
Joao rt66 log iv95 gate OK pacing med72/max136 unique
combate4-9 seed97988 rb80639 copy8001 exact414, quit
hang ABA0 GIF congelado SIGNAL ackado wake9 sem efeito,
pisca residual. rt67 id=rt67-tudo-combinada: quadro novo
A barrier leitura/escrita write-only exato subtract
dirty sem readback (tri bbox nunca), B clip leitura
exato A-B-A intacta, C seed so dst/gap opaco full-cover
sem seed truth64, D snapshot CopyImage provado
RGBA8/dims/flags iguais snapblack amostrado mesmo gate;
quit1-6 trace ring/EOP/handler/ack0-4/IMR/vsint
desmascarado/CD stream/CHCR/wake so com fonte, sem
ABA/fabricar; pisca1-8 held180 grace3 Live parcial
bloqueado black fbw HUD inteiro amplo dual exact
nao-amplo + contadores snap_inc/source_switch/
hud_divergent/nz%/refpx. Host OK exact2016 amplo197
golden D1195719, gate check_rt67 rejeita iv95 passa
sintetico. Build Switch PENDENTE: /opt/devkitpro ausente
e arvore de build sinalizada nao executada sem
aprovacao; NRO rt67 nao gerado. NAO entregue, correcao
quit/pisca NAO declarada, pai/GPT. Rollback rt60 visual
rt63 desempenho rt66 f26369e.

## rt68 (26/12/2026, tudo combinada; NAO entregue)
Joao rt67 log urban__24__0_z40v gate falhou producao:
unique combate2-6 med4 pior rt66 4-9, pacing avg99-127ms,
GS worker95-101%, rt17 barrier_us54,76s maior custo.
Gargalo provado: wo med698/janela wo_px=0 em TODAS
(cum>=900) wo_fb med120 flush incondicional fragmentando
submit (med291/janela segs/submit5,85); clip exato
med206+clip_fb264 matpartial med1166 sem clip-worth rt28
e telemetria coalescendo dirty 2x. rt68
id=rt68-tudo-combinada: wo sem overlap dirty/pend/alias
nao flusha (wo_skip/wo_flush, truth16 host, subtract_valid
intacto), clip exato pelo clip-worth (clip_full), subtract
sem hit sem coalesce/rebuild valid, barrier move vetores.
Gate check_rt68 rejeita log rt67 real passa sintetico,
exige wo_skip>0 unique mediano combate>=7. Host
test_gpu_sink_plan OK exact2016 amplo197 golden D1195719
(full host OOM -j paralelo + outro agente; alvo unico -j1
OK). Build 8TUs -Wformat archive74 relink libdeko3d
elf2nro strings rt68=5 rt67=0. NRO
entrega-jogo/urban-gpu-rt68.nro sha256
c294e68a393fec4d099aba5ea5839addfdfd03d18eb91286ae88f368dc044251
90988600 B. NAO entregue, correcao NAO declarada sem
tela/log mesmo clock/cena, pai/GPT. Rollback rt66 f26369e
unique4-9, rt63 desempenho, rt60 visual.

## rt68 quit/pisca (27/12/2026, branch rt68-quit-pisca; NAO entregue)
Joao rt67 log z40v: gate rt67 falhou so blocked/cpu_ok=0
(mecanismo nao exercitado, live=0), pacing med108/max128,
unique combate4-6, held max23 renew15 source_switch30
hud_divergent23, quit nao exercitado (sem hang rt32-load,
GIF ate 158s, IMR0x7c00, CD stream_init0). rt68 sem
relabel p/ nao conflitar quadro novo: quit1-6 IMR mascara
CSR bits8-12 (rt67 testava bit baixo no vsint/fonte e
reassert ignorava IMR), watchdog por idade do GIF (DMA
nao mascara), CD wake por estado com skip contado, sem
ABA/fabricar; pisca1-8 preservado + rt68pisca2_win e gate
check_rt68 (rejeita z40v real, passa sintetico; blocked/
cpu_ok=0 com live=0 nao falha). Host test_gpu_sink_plan
OK exact2016 amplo197 golden D1195719 (build_host -j OOM,
alvo unico -j1 OK), 3 TUs recomp syntax -Wformat OK com
toolchain do backup. Producao conferida sync --check OK
e nao tocada; relabel/build/NRO da integracao. Correcao
quit/pisca NAO declarada sem tela do Joao.

## rt68 FINAL integracao (27/12/2026, branch rt68-tudo-combinada; NAO entregue)
Merge quadro novo cb5966c (NRO c294e68a, snapshot
884d766) + quit/pisca ad57dbf (worktree
urban-rt68-quit-pisca-wt), base comum rt67 6613f42.
Overlap resolvido: manifest regenerado (44 entradas,
sha256sum -c OK), CD ps2xCdQuitWakeState com
g_rt68CdWake, ps2_memory reassert mascarado IMR
bits8-12 + rt68sig estendido reassert_masked_skip,
ps2_runtime watchdog idade GIF + CD estado skip +
vsint bit11 + rt68quit3(gif/dma idade, cd skip; nome
novo p/ nao colidir rt68quit2 EOP), gpu_sink_plan
pending_unmasked/reassert/watchdog_gif_due (nome novo,
colidia quadro)/cd_wake_state/pisca_window_ok,
gs_novo_backend rt68pisca2_win (nome novo, colidia
rt68pisca_win snap_inc do quadro) buffer2560, test
IMR bits8-12. id=rt68-tudo-combinada mantido.
Sync producao OK (5 arquivos divergiam, sync+check).
Host test_gpu_sink_plan OK exact2016 amplo197 golden
D1195719. Gate check_rt68 rejeita log rt67 real z40v,
passa sintetico transformado (unique med8 wo_skip500
pisca2; hang sintetico quit3/sig passa, sem quit3
falha) -- prova gate, nao correcao. Build Switch
8TUs -Wformat archive74 relink libdeko3d elf2nro
strings id rt68=5 rt67=0 pisca2/quit3/masked=1.
NRO entrega-jogo/urban-gpu-rt68.nro sha256
0462e3b50153d71ce57165acedc9ea9c7d217ee438577cbd1479e48ca655c8c7
90988600 B. NAO entregue ao Joao, correcao quadro/
quit/pisca NAO declarada sem tela/log/gravacao mesmo
clock/cena. Rollback rt67 6613f42, rt66 f26369e,
rt63 desempenho, rt60 visual.
