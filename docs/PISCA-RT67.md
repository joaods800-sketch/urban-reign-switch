# PISCA rt67 — tudo combinada (id=rt67-tudo-combinada)

Base: log do João `urban__23__0_iv95.log` (rt66): gate OK,
pacing mediana 72 ms, max 136 ms, unique combate 4–9,
seed max 97988 KB, readback 80639 KB, copy 8001 KB,
exact 414; quit hang ABA=0, GIF congelado, último SIGNAL
ackado, wake 9 sem efeito; pisca residual.

**Correção de quit NÃO declarada. Correção de pisca NÃO
declarada.** Só a tela/log/gravação do João na mesma
sessão, mesmo clock/cena, declara. Quadro novo A–D é
implementação provada por construção/teste host; quit1-6
é trace/instrumentação; pisca1-8 é preservação +
contadores.

## Quadro novo (provado, implementado)

- **A — separar leitura/escrita na barrier.** Materializa
  só leitura; escrita write-only de cobertura exata
  (xfer dir0, sprite/const-fill retangular; clear entra
  pela mesma classe retangular const-fill) subtrai
  `dirty ∩ rect` de cor/depth sem readback, com flush do
  agregado (submit) antes da escrita CPU. Bbox de
  triângulo nunca é cobertura exata (kind TriangleBbox
  rejeitado na função pura). Rect que não casa com plano
  cor/depth e cruza dirty cai no fallback ordenado
  (contado `wo_fb`).
- **B — clip exato de leitura.** Materialize clipa pelo
  rect de leitura exato (dst/textura alinhada), não pela
  célula de página; resto continua dirty residente.
  Ordem A-B-A cross-epoch intacta (guard existente).
  Leitura não-completa (textura desalinhada) cai no clip
  de página (contado `clip_fb`).
- **C — seed só quando precisa.** Seed só dst lido
  (ABE/PABE/fbmsk/atest-keep/z não-ALWAYS) ou gap merge;
  opaco full-cover exato sem seed, dirty = cobertura
  exata (`seed_skip`). Truth table completa (64 combos)
  no host test.
- **D — snapshot CopyImage GPU→GPU.** Provado: RT e held
  são RGBA8_Unorm, mesmas dims máximas e mesmas flags
  (UsageRender|Usage2DEngine); caminho exact-blend já
  usa `dkCmdBufCopyImage` RT→feedback. Snapblack
  amostrado mantém os mesmos pontos/gate (linhas
  amostradas RT→staging, aceita antes de sobrescrever o
  held); aceito copia RT→held direto (`snap_ci`,
  `snap_sample_kb`, `snap_nz_pct`). Sem prova de formato
  igual, fallback antigo staging→held.

Contadores: `rt67quad_win=wo/wo_px/wo_fb/clip/clip_fb/
clip_saved_px/seed_skip/seed_dst/seed_gap/snap_ci/
snap_sample_kb/snap_nz_pct/refpx0..4` no GS-LOGFULL.

Riscos A–D: cobertura exata de sprite depende de aresta
alinhada a pixel (expansão de fill 1/16 px não cruza
centro do pixel vizinho); frequência do fallback alias
desconhecida até log; linhas amostradas do snapshot são
~56 cópias pequenas no cmdbuf (orçamento a conferir no
log/tela); ganho real de ms só no Switch do João.

## Quit 1–6 (trace, sem correção declarada)

1. Trace ring dos últimos 32 eventos de transição
   (submit/SIGNAL/FINISH/ack/ABA set-clear/handler/IMR/
   vsint/wake/CD/CHCR) com pc/gs6a/sem/wake quando
   conhecidos; hang-diag imprime `rt67ring(total=...
   last16: seq:k/a/pc/g6a/sem/wk)`.
2. Latch da tag de continuação GIF: EOP/FLG/NLOOP e
   submits desde o último EOP (`rt67quit2`).
3. Handler entry/exit contados no ring; gs6a amostrado
   no runtime na transição ABA (não é leitura dentro do
   handler — declarado).
4. Ack CSR bits 0–4 latchado/traceado; release da fila
   SIGNAL/FINISH só bits 0–1 como antes; IMR writes
   latchados (valor/contagem/idade).
5. VSINT só desmascarado (CSR bit3 e IMR bit3 limpo);
   mascarado conta `vsint_masked_skip`.
6. Estado do stream CD no diag (init/active/paused/
   produced/consumed/lbn/end) + latch CHCR GIF; wake do
   watchdog só com fonte existente (CSR pendente
   desmascarado, fila, stall, release, CD), senão
   `wake_no_source_skip`. Sem escrever ABA, sem fabricar
   SIGNAL/FINISH/vsync.

Leitura no próximo hang: se o ring mostrar último evento
ack sem submit novo e EOP=1, o guest parou de submeter
(causa acima do GS); se cont>0 sem EOP, continuação GIF
pendurada; handler_in>handler_out = handler preso;
imr_writes recente com vsint mascarado = máscara nova.

## Pisca 1–8 (preservado + contadores)

1. held 180 / grace 3 mantidos (gate exige max_age=180).
2. Live parcial bloqueado mantido (live=0 no gate).
3. Black guard só por `fbw` mantido.
4. HUD inteiro, amplo dual sem cópia, exact só não-amplo
   mantidos; barra de vida do HUD intocada.
5. Motivo snapshot incompleto contado por janela:
   blocked/black/invalid/prepare (`rt67pisca_win`).
6. Troca de fonte do present contada por janela
   (`source_switch`).
7. HUD/conteúdo divergente held×snapshot contado por
   janela (`hud_divergent`) — proxy por sequência de
   conteúdo, não comparação de pixel (declarado).
8. Snapblack `snap_nz_pct` + refusal por classe de px
   (`refpx0..4`) no `rt67quad_win`.

Preservado: missão 2 watchdog/CD, decoder shadow
serve=0 opt-in kill-switch cap 4 MiB native OFF,
contador unique só quadro novo completo
(presented+unique+repeat).

## Provas

- Host: `test_gpu_sink_plan` OK (write-only truth,
  subtract/clip, seed-need 64 combos, CopyImage ok,
  refusal class, ring, vsint/wake; exact combos=2016,
  amplo_dual=197). Golden CRC esperado D1195719.
- Gate `tools/check_rt67_log.py`: rejeita iv95 real
  (rt66/sem contadores novos/sem ring), passa sintético
  transformado do iv95 (prova o gate, não a correção).
  Exige contadores novos, live=0, max_age=180, unsafe=0,
  exact/amplo>0, copy>0, unique, hang ring se hang.
- Build Switch/artefato: ver relatório da entrega; se o
  toolchain não estiver disponível por caminho aprovado,
  declarado como pendente, nunca afirmado.

## Rollback

- rt60: referência visual (pisca menor, missão 2
  carregando).
- rt63: referência de desempenho (GPU residente parcial,
  pacing mediano relatado 25 ms, fluidez sentida).
- rt66: base f26369e, NRO sha256
  c55974ccfbda05a186f542e6fb374dd85097c6a5e21d62c852f9db1a8321b47e,
  90964024 bytes.
