# Travamento após o filme / logo NAMCO — causa e patch recomp (2026-12-20/21)

## Causa provada (Eden, log `eden-menu/urban.log` da rodada 23:59 UTC)

Com inputs Start/Cross pulando o filme, o census congela em
`BDEC:15778 CSC:38 wait-stream:13892`, `dma/gif` congelados, setter da
flag B congelado (`setter_calls=5525 set=487 clear=488`), main em
`0x1298a0` / stream CRI em `0x2f0214`, vsync subindo ~13/s.

A linha `hang-diag` (nova, a cada census de 30 s) no estado travado:

```
csr=0x6108 imr=0x7c00 siglblid=0x2 flags(AC8=0 AC9=0 AB9=127 ABA=0 ACA=1)
gsStruct(6a=0 74=0x0 7c=3 7e=1 7f=2) handlerBusy=0 sigQueue=0
stall(active=0 queue=0 bytes=0) intcEn=0xffffffff pendMaskedIntc=0x0
gsPending=0x0 pendingInv=0 sifDma(ok=1329 fail=0)
io(dctrl=0x1 dstat=0x317 gif[chcr=0x145 madr=0xf0000080 qwc=0x0 tadr=0xd708f0]
   vif1[chcr=0x70000045] fromIpu[chcr=0x5 qwc=0x42] pendGif=0 pendVif1=0)
```

Ou seja: **não** é handlerBusy, fila SIGNAL, stall GIF, IMR/INTC nem
`sceSifSetDma` (ok subindo, fail=0). É o canal GIF com **CHCR.STR
(bit 8) preso em 1** (`chcr=0x145`) e nenhuma transferência pendente
(`pendGif=0`). O guest espera STR limpar em `0x10A680`
(`lw CHCR; andi 0x100; bnez`) antes de chutar o próximo DMA
(`0x10A790`), então nunca submete, o handler GS `0x10BC38` nunca é
chamado de novo e a flag B (`0x35A27A`) nunca volta a 1.

Mecanismo no recomp (`ps2_memory.cpp`, escrita de CHCR com STR):
chain que termina em tag `end` com `qwc=0` (ou modo normal com
`qwc=0`) gera `chainBuf` vazio → nada entra em
`m_pendingGifTransfers` → `processPendingTransfers()` não tem
`hadGif` e nunca limpa o STR nem levanta D_STAT/causa DMAC.
Hardware completa DMA vazio na hora.

Sem pular o filme (rodada `eden-hang2`, inputs perdidos pelo restart
da VM) o filme roda inteiro (`BDEC:86158 CSC:240`, igual ao Switch
real) e o jogo avança para a tela seguinte (`dispfb1` muda,
dma/gif seguem) — o travamento é da transição com skip/frame vazio.

## Correção (recomp, não lógica GS novo)

Repo: `~/workspace/proactivity/urban-reign-switch/urban-reign-recomp`
(árvore suja pré-existente; patch registrado aqui, sem commit no recomp).

1. `runtime/ps2xRuntime/src/lib/ps2_memory.cpp` — após
   `processPendingTransfers()`, se a fila do canal (GIF/VIF1/VIF0)
   está vazia e STR continua setado, `completeDmacChannel()` na hora
   (limpa STR, D_STAT, enfileira causa 2/1/0). É o fix do travamento.
2. `src/main.cpp` — `gsHandlerExclusive`: guard RAII para
   `ps2xGsSetHandlerBusy(false)` (unwind do guest não deixa
   handlerBusy preso).
3. `runtime/ps2xRuntime/src/lib/gs/gs_frontend.cpp` —
   `ps2xGsReleaseStall` sem early-return por `t_stallReplaying`
   (global plain no Switch perdia release de outra thread sem setar
   `s_retry`); guard RAII nas flags de replay.
4. Diagnóstico `hang-diag` no census (30 s, barato): CSR/IMR/SIGLBLID,
   flags AC8/AC9/AB9/ABA/ACA, gsStruct, CRI, handlerBusy/fila SIGNAL/
   seriais, stall GIF, INTC/DMAC/latch/invocações, SIF DMA ok/fail +
   último descritor, IO DMAC/GIF/VIF1/IPU, snapshot de threads.
   Arquivos: `ps2_runtime.cpp`, `ps2_memory.cpp` (`ps2xGsHangDiag`,
   `ps2xHangDiagIo`), `gs_frontend.cpp` (`ps2xGsStallDiag`),
   `EeScheduler.{h,cpp}` (`hangDiag`), `Kernel/Stubs/SIF.cpp`.

## Build / testes / pacote

- Switch: compile de `ps2_memory.o` + relink manual (o ninja 1.12
  resetou o `.ninja_log`; não rebuildar 10k objetos) + `elf2nro` com
  NACP `build/switch/bin/urban.nacp`. NRO SHA256
  `8677416b5ecfccb4f169d2be7bebed3998e6ec055b8163c533c2a98b6226eff7`.
- Host novo: `tools/build_host.sh` → **17/17**, CRC `D1195719`.
- Pacote: `urban-reign-jogo-backend-novo.zip` (`urban.nro` +
  `force_gs_novo`), SHA256
  `e5cd18a4dc4827ba3d5fec0198718a2a772e9d81205e6be008b1b9e683158fa3`;
  `entrega-jogo/urban.nro` idem. SD do Eden atualizado
  (`~/user/sdmc/switch/urban-reign/urban.nro`, mesmo hash).

## Verificação Eden

Frames da rodada com o NRO anterior ao fix do DMA vazio (diagnóstico):
`eden-menu/frame-t151.png` / `frame-t183.png` (Sofdec/ADX),
`frame-t214.png` / `frame-t242.png` (preto travado).
A rodada de verificação com o fix depende de janela de memória da VM
(renders do vídeo 3D + restarts derrubaram o Eden várias vezes;
lavapipe some a cada restart e volta pelo replay de pacotes).
Critério: census passa do ponto travado, `dma/gif` e setter da flag B
seguem subindo, frame de menu/título.

## Rodada eden-menu2 2026-12-21 00:30 UTC (NRO 8677416b, sem tfx_fix)

- 450 s de parede, morta pelo guard MemAvailable<150 MB.
- Filme rodou inteiro sem skip (inputs falharam: libXtst ausente na VM):
  census final `BDEC:100788 CSC:278`, vsync até 17,3/s.
- Fix DMA vazio confirmado no hang-diag: `gif[chcr=0x45]` (STR limpo,
  antes `0x145`). Mesmo assim guest congela após o filme:
  `dma=279230 gif=8126` parados, setter flag B congelado (8692),
  `AB9=127`, present para em ~150, frame final = legenda do filme
  ("Nobody's innocent", quad do vídeo preto — tri flat, pré-tfx_fix).
- Frames: `eden-menu2/frame-t271.png` (Sofdec/ADX nítido),
  `frame-t422.png` (legenda). Log: `eden-menu2/urban.log`.
- Depois: xkey refeito com python-xlib (XTest, /tmp/pylibs),
  mudanças GS tfx/tri_tex testadas host 17/17 CRC D1195719 e
  buildadas no NRO `2362cbb4...` (compile 1 objeto + relink manual +
  elf2nro; pacote zip SHA256 `01d6ce96...`). Verificação Eden desse
  NRO pendente de aprovação (security check barrou executar o artefato).

## Rodada f7cb1f0 aprovada por Victor 2026-12-20 21:40 -03
- Inputs xkey python-xlib funcionam: edges=13 delivered=13.
- Filme avanca, legenda "Nobody's innocent" (frame-t420), quad video ainda preto.
- Congela pos-filme: dma=151882 gif=6099 parados, AB9=127, sigSerial=5497 finSerial=550, gif chcr=0x45 STR limpo, handlerBusy=0, stall=0. Log eden-menu2/urban-f7cb1f0.log.
- Eden OOM varias vezes (guard baixado p/ 50MB); rodada util 433s+.
- Proximo: FINISH/flag B - handler GS nao completa; investigar SIGNAL/FINISH e quad filme (CSC/IPU -> textura).

## Quad do filme preto — causa no PACKED UV (2026-12-20 noite, sem Eden)

Present90: quad CT32 amostrou 25.518.080 texels (=89x640x448) com
ct32_nz=0; xfers +101.969 entre present60/90 (=91 frames x 1120 tiles
16x16 CSC), big_xfer 256x192@15616 e pre-filme (logo/fonte), nao o filme.
Upload BITBLTBUF/TRXREG/IMAGE dos tiles estava certo (dbp11200 tbw10
CT32, tbp0 do ctx1 e a tira CT24 0->140, nao o quad).

Bug no `GsCore::packed`: descritor UV PACKED tem U bits 0..13 e V bits
32..45 do lo, mas o core decodificava como registrador UV A+D (V bits
16..29) — V sempre 0, quad amostava so a linha 0 da textura (barra
preta). Corrigido junto: ST PACKED le Q do hi e RGBAQ PACKED nao apaga
o Q, descritores TEX0/CLAMP PACKED nao sao mais ignorados, XYZF PACKED
Z bits 4..27 + ADC bit47, tag IMAGE nao cancela mais transferencia
incompleta (frame grande dividido em varias tags) e HWREG entrega
8 bytes/escrita (era qword com metade zerada). Diag novo: ct32_lt_*
no GS-PRIM e last_xfer dsax/dsay/dir no GS-TEX.

Teste host novo em tests/test_gif.cpp (tiles 1120 + quad PACKED UV com
linha 0 preta, IMAGE dividido, HWREG, TEX0/ST-Q PACKED): falhava antes
(ct32_nz=0), passa depois. Host 17/17, CRC D1195719. Headers
sincronizados p/ recomp `include/ur_novo/`. Sem Eden nesta rodada;
confirmar na proxima: ct32_nz>0 e ct32_lt_uv=0,0-640,448.

## Rodada f47ee07 Eden 2026-12-21 01:11 UTC — filme visivel, titulo e NAME ENTRY

Build Switch sem ninja full: compile dos 3 objetos afetados
(`gs_threaded_backend.o` com os headers `ur_novo/` sincronizados,
`ps2_memory.o` gifBusy/FINISH, `ps2_runtime.o` ACA 0x35A28A) +
`ar r`/`ranlib` em `libps2_runtime.a` + relink manual do ELF
(comando do `build.ninja`, `DEVKITPRO=/opt/devkitpro`) + `elf2nro`
com `bin/urban.nacp`. NRO SHA256
`f47ee07cf01efd9926905d08368ebb426093bd39fbea7e6e507bf65f0829b13c`,
pacote `urban-reign-jogo-backend-novo.zip` SHA256
`58e4006e7dc5623f53f868c4c84dc6e531050bd82c3b47aec16dd6d9e43a7682`
(`urban.nro` + `force_gs_novo`), SD do Eden com o mesmo hash.
Host 17/17, CRC D1195719.

Eden `eden-menu2/run.sh`, 566 s de parede (encerrada manualmente apos
o NAME ENTRY; guard de memoria nao disparou), inputs Return/x a cada
minuto: edges=17 delivered=17. Quad do filme amostrou de verdade:
present90 `ct32_samples=35266560 ct32_nz=26054015`,
`ct32_lt_uv=0,0-640,448 ct32_lt_tbp=11200`; present210
`ct32_nz=56511485`. `gifBusyGaveUp=0` em todos os 17 hang-diag
(nenhum give-up de 100 ms/5 s), ACA=0, sigSerial/finSerial subindo
(11154/1116 no ultimo census), heartbeat final dma=340879 gif=14394
vsync=1577 — sem o congelamento pos-filme (antes dma=151882
gif=6099 parados, AB9=127).

Frames: `eden-menu2/frame-t180.png`/`frame-t300.png` filme visivel
(cidade + legenda "Nobody's innocent"), `frame-t360.png` titulo
URBAN REIGN, `frame-t420.png`/`frame-t544.png` NAME ENTRY (perfil).
Titulo/NAME ENTRY ainda lavados de cinza com listras verticais
(alpha/blend ou fade a investigar) — travessia filme->menu destravou,
proximo bloqueio e visual dessa tela e avancar do NAME ENTRY.
Log: `eden-menu2/urban-f47ee07.log`.

## Verificação pós-fix (rodada eden-menu2, 2026-12-21 ~01:12-01:20 UTC)

NRO no SD SHA256 `f47ee07cf01efd9926905d08368ebb426093bd39fbea7e6e507bf65f0829b13c`
(fix DMA vazio + GS tfx/tri_tex `f7cb1f0`). Filme roda até
`BDEC:108651 CSC:284`, depois census segue com `dma +5087/+6192/+5658`
e `gif +732/+775/+719` por janela (menu vivo, não congelado).
Frames: `eden-menu2/frame-t420.png`, `frame-t453.png`,
`frame-t484.png`, `frame-t544.png` — tela **NAME ENTRY**
("Name your profile", teclado a-z/0-9), cinza/listras verticais
(artefato visual separado, não travamento).
Pacote atualizado com esse NRO: zip SHA256
`9769b85c9b478a16fb5d958f071ca19cd1b6fe4f415ad6e63416e24bbdd013a1`.
