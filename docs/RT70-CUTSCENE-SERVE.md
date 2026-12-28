# rt70 frente C — cutscene entra em serve (diagnóstico pushed=0)

Base: rt69 `ddc9616`. Log real: `urban__26__0_fl7e.log`
(MOVIE-DIRECT shadow=1 serve_flag=0 auto=1 serve=0 proven=0
streak=0 pushed=0 pres=0; native off, pics=0, decblocks=0,
dma fed=0Mb; guest 35+11 frames, CSC ~8,35 ms/frame).

## Causa raiz (3 travas em série, nenhuma era o gate de 90)

1. **Feed nunca chegava ao worker.** `native_dma_feed_new`
   (ps2_ipu.c) retornava cedo se `!ps2_ipu_native_enabled()` —
   o supply nativo de MB, OFF padrão desde rt54 (suspeito
   quit/missão2). O rt69 liberou o gate interno de
   `ps2_ipu_native_feed_bits` p/ shadow/ring, mas não o chamador.
   Evidência no log: quant chegou (qmat=I1/N1, qup=8/12), mas
   pics=0/decblocks=0/fed=0 — decoder sem um byte.
2. **Shadow sem consumidor travava o gate.** Present só consome
   o ring servindo; em shadow o ring enche (3 slots), o worker
   segurava o 4º frame em backpressure p/ sempre e o streak
   parava em ~3 — os 90 nunca fechavam mesmo com feed.
3. **Serr isolado latchava o filme inteiro.** O feed fantasma do
   DMA online gera serr esporádico conhecido; 1 evento matava o
   serve até o próximo filme.

## Correções

- `ps2_movie_direct_feed_wanted()` separa feed do decoder de
  supply de MB: alimenta se supply OU shadow do decoder OU ring
  do filme (e feed não morto). Supply de MB segue OFF padrão —
  BDEC/CSC do guest intactos (L2, fallback livre, legenda do
  guest preservada sempre que não serve; servindo, legenda
  queimada no vídeo vai junto — overlay GS segue a verificar na
  tela, risco declarado).
- Shadow: frame que o ring não aceita é observado pelo gate,
  descartado contado (`shadow_drop`) e o decoder acompanha o
  guest. Servindo: backpressure como antes.
- Serr: zera streak/proven (pausa serve, guest apresenta) e
  exige re-prova de 90 limpos; latch só com 3 seguidos ou 8
  eventos no filme.
- Records MB não enfileiram com supply OFF (ninguém consome;
  filme inteiro ≈164 MB sem teto) — contado `rec_skip`.
- Fila de entrada >4 MiB sem supply: feed morto até reset,
  fallback nomeado `queue_overflow`, guest nunca bloqueia.
- Census MOVIE-DIRECT ganha `feed= fed_kb= pics= rec_skip=
  shadow_drop= serr_ev= feed_dead= why=`. `why=serving` exige
  pres crescendo; `gate_streak` = shadow alimentado provando;
  `no_feed`/`no_frames`/razão do latch nomeiam o não-serve.

Sem flag manual (abre pronta, auto gated), kill-switch
`moviedirect.off`/`movienative.off` vence tudo, sem GPL/NVDEC,
golden D1195719 intacto. Pisca/HUD/missão2/quit/contador: nenhum
caminho tocado além do feed IPU e do gate do filme.

## Integração (pai)

`sync_recomp.sh` cobre `recomp/` + `src/`; `ps2_ipu.c` e
`ps2_ipu_compat.h` vivem em `recomp-cutscene/ipu/` e precisam
ser copiados p/ a árvore recomp
(`runtime/ps2xRuntime/src/lib/ipu/`) como nos rt anteriores —
sem isso o NRO volta a pushed=0.
