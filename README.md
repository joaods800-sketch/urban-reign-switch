# Urban Reign — Switch (recomp, projeto novo)

Recomp/port de Urban Reign (PS2) para Nintendo Switch, reiniciado do zero em
19/12/2026. Este repositório existe para revisão externa (humanos e IAs) do
código e do problema atual de GPU — commits locais são a memória do projeto.

> **Sem ISO, sem NRO, sem assets do jogo.** Nenhum arquivo da Namco entra
> aqui. Para rodar qualquer coisa é preciso a sua própria cópia do jogo.
> A árvore de recompilação que consome este backend GS não está neste repo;
> aqui está o backend GS novo (`src/`), os testes host (`tests/`), as
> ferramentas (`tools/`) e a documentação/decisões (`docs/`).

## Estado em 24/12/2026 (snapshot rt21b NAO entregue; rt20d pisca persiste)

- **rt21b (snapshot d96f516 local, NAO entregue)**:
  auditorias restantes -- atlas prev cap32<WS38 vira cap64
  com protecao por area (pend sempre, prev mais-novo ate
  3/4 do atlas) e retry any-rank budget4 protegido antes
  do desprotegido; epoch: materialize subtrai valid do
  outro (menos o dirty dele), seed so com cobertura exata
  do run, batch vazio nao suja seq/dirty. Contadores rt21b
  no log. Host/ASan rc0, golden D1195719. NRO sha256
  30a38797 (90.816.568 B) fora do repo, gate
  v30.1/GS-GPU/rt21b. HUD/fallback/watchdog intocados.

- **rt21 (snapshot befb846 local, NAO entregue)**: auditoria
  direct/fallback, 5 furos -- direct sem gate de fase,
  fallback DISPFB140 parcial sem guard/cacheado, held
  expirando e incompleto virando held/cache, sem histerese/
  contador de fonte, seed epoch nao-ativo promovendo valid
  meio-desenho. Correcao: paridade fallback FRAME disp16,
  guard p/ qualquer fonte + sticky pos-direct, suspeito
  nunca adota held/cache, histerese direct fase-desenho
  (1 present; sustentado nao cai), seed nao-ativo sem
  promocao/epoch oco p/ fallback, contadores rt21 no log.
  Host/ASan rc0, golden D1195719. NRO sha256 403dcba6
  (90.816.568 B) fora do repo, gate v30.1/GS-GPU/rt21.
  HUD/fallback/watchdog intocados.

- **rt20d (snapshot 372ff09 local, NAO entregue)**: crash
  boot da rt20c (log 0jes) nao era codigo -- NRO 9ac5d925
  (73,1MB, v13 sem sink GPU) foi relinkado no build dir
  errado switch-gsnull. Rebuild do mesmo codigo 2fc6c01 em
  build/switch: NRO sha256 f71159b8 (90.812.472 B) fora do
  repo, gate strings/tamanho conferido (v30.1, bringup,
  sink ON, literal rt20, v13 ausente). Regra: relink so em
  build/switch + gate antes de entregar.
- **rt20c (snapshot 2fc6c01 local, NAO entregue)**: correcao
  do bloqueio GPT da rt20b -- content_collapsed vira funcao
  pura exigindo held_ok, black_uniform tambem exige held_ok,
  teste de expiracao em cena nova legitima esparsa (guard
  segura idade 0..12, expira no 13 e renova). Linhagem:
  rt20 cea0921 NRO 195687b1, rt20b e6b2a88 NRO 2226466e,
  rt20c NRO sha256 9ac5d925 fora do repo.
- **rt20/rt20b (snapshots cea0921/e6b2a88, NAO entregues)**:
  direct aceita epoch nao-ativo com valid (seed repoe gaps
  VRAM), held pos-direct vira guard stale +
  content_collapsed, prev cap 128->32, colapso run_subs
  forca seed, barrier final direct sempre, guard stale
  expira teto12.

- **rt19 (snapshot d4c13a6 local, NAO entregue)**: Joao
  ainda ve textura piscando pos-rt18b; tres furos auditados
  corrigidos em pilha unica. (1) DIRECT x HELD STALE
  (hipotese principal): direct sucesso nao invalidava
  held/cache do scanout CPU e o fallback exibia frame
  pre-direct; gate puro invalida os dois contado
  (rt19_inv), guards anti-cinza/preto do CPU puro intactos.
  (2) ATLAS FRAME-SET: prev_texes sobrescrito a cada flush
  e 1a alocacao so protegia pend; prev vira uniao acumulada
  FIFO teto128, 1a chamada protege pend u prev, find_peek
  sem bump em chunk/flush, mesma protecao no LRU decode,
  contador retry desprotegido. (3) VALID STALE CROSS-EPOCH:
  draw GPU nao subtraia valid do outro epoch nem
  materializava dirty dele cruzando o dst; gate conservador
  contado materializa outro antes / subtrai valid cruzado
  (rt19=retry_unprot/prev/cross_mat/cross_sub/cross_px).
  Host sink_plan/classifier/gif rc0 golden D1195719,
  ASan+UBSan rc0, traces novos dos tres furos. NRO fora do
  repo sha256
  330ab0250cbd394aaa495a05ced7630cee794682a0b59d0cad616735c9975e59
  (90812472 B). Eden nao rodado. Gate: flicker zero,
  direct>=78%, evict/p<2, retry desprotegido ~0, tex_up/p<3,
  HUD 100%, barra segmentada, zero artefato, tela manda.

- **rt18b (snapshot 4bafbec local, NAO entregue)**:
  bloqueio GPT rt18: rollback atlas incompleto (snapshot
  depois da primeira eviction, fail_*/multi_max vazando) e
  teste so com vitimas protegidas. Correcao: snapshot antes
  da primeira eviction cobrindo todo estado mutavel do atlas
  (multi_calls fora de proposito), rollback completo, teste
  vitima nao protegida que falha no header antigo. Revisao
  independente LIBERA. Host/ASan rc0 golden D1195719. NRO
  fora do repo sha256
  c063955da6df51619170040214aaa375d3f10168191eb7c66a838cb2d8a6839a
  (90595384 B). Gate igual rt18.

- **rt18 (snapshot 9cd9af1 local, NAO entregue)**:
  log q7yw rt17 33/250/251 direct229 clock1581/460/1600;
  janela 270 presents 135,0ms/p direct74,4%, tex_up9,2/p,
  unrepresented0, mas barrier56/add41/strips19 ms/p e
  textura piscando (Joao). Causa atlas: multi-evict
  destrutivo 4,03 vitimas/retry, evict9,3/p retry1,7/p com
  51% livre fragmentado. Delta: algebra rects sem alocacao
  p/ disjunto, coalesce O(n log n), subtract skip prefixo
  paginas, seed base+grown, barrier bitmap+retorno cedo+
  guard lazy, hit amostra1/64, memo sem duplicata, atlas
  vitima adjacente rank0 + multi transacional rollback +
  retry protege present corrente, telemetria rt18.
  Host/ASan rc0, revisao independente LIBERA teste
  controlado. NRO fora do repo sha256
  0e8b9b8f0029f396f49766cc783e55ae26bebb398c99d0ad684bca59366dd46c
  (90808376 B). Gate: flicker zero, evict/p<2, retry/p<0,2,
  tex_up/p<3, barrier/add/strips caindo, direct>=78%,
  HUD100%, zero artefato, tela manda.

- **rt17 (este snapshot be7eb01 local, NAO entregue)**:
  log rhv4 rt16b 33/250/251 direct 166; janela 180 presents
  143,1ms/p vs rt15 149,7, direct ~78%, replay +46%,
  refuse_small 185 prims/p, atlas 35% nao representado
  (shelf), ~90ms/p invisiveis. Delta: atlas guillotine/
  free-rect best-fit invariante live+free==total, timers
  plan/add/refuse/barrier/direct, histograma small, censo
  imagens/variantes. Revisao bloqueou sentinel best-fit,
  corrigido+teste. Host/ASan rc0, golden D1195719.
  Gate: tex_up/p<10, unrepresented=0, ms/p -15 sem replay
  subir, HUD 100%, zero artefato, tela manda.
  NRO gerado (fora do repo) sha256
  44469e196fcd6f7e23a3f7882e86ea3cdc3f41bc3d7bcfa7a6815901dc01a7ba
  (90791992 B); revisao independente LIBERA; host fresco
  sink_plan/classifier/gif + ASan rc0. NAO entregue.
- **rt15 testada (log 57kd)**: gameplay ~151ms/present
  (1581/460/1600), direct gameplay 78%, resets 306->0,
  inval 192->1, epoch 351->3 — mas WS ciclico ~1,85Mpx/p
  re-subia o atlas 2048x1024 inteiro/present (tex_up
  41,8/p, tex 7,24MB/p, evict~upload, multi 32,6/p).
  Sink ~49ms/p (submit 32,7 + mat 16,2), subpx 2,23x frame.
- **rt16b (este snapshot 0049ced local, NAO entregue)**:
  correcao do bloqueador de revisao do rt16 — subtract exato
  ignorava alias fisico wrap &511 (xfer dsay=1664 fbw=10
  CT32 rect {0,1664,64,1696} = pagina 520&511=8 = celula
  epoch x512-576 y0-32, valid stale). Rect casado so e exato
  dentro do ciclo canonico sem alias (x1<=fbw*64 e toda
  pagina row*fbw+col<512); fora, celula inteira &511 nos
  dois planos (cpu-prim/refuse/xfer funilam no mesmo
  subtract). Teste host do caso + varredura wrap
  fbw/base/dsay/dsax; host -O1 sink_plan/classifier/gif
  golden D1195719 rc0, ASan+UBSan sink_plan rc0; sem Eden
  (memoria). NRO 62352322 (90791992 B) fora do repo
  publico, substitui o 52f249f3 do rt16.
- **rt16 (snapshot 2e85054 local, NAO entregue)**:
  atlas 2048x2048 (+8MiB imagem, staging tex no teto rt15
  com chunk de upload; falha alloc = CPU intacto) +
  telemetria ocupacao; fix classify sampling (contador
  sempre); subtract valid por retangulo exato por plano
  (particao por fonte, ABI append-only); merge/seed
  CT32/CT24/Z24 por pares/bloco 8x8; feedback plano-
  consciente (hit FB/Z so recusa se escreve o plano);
  submit fatiado strips/verts/encode. Host -O1 rc0
  sink_plan/classifier/gif golden D1195719, ASan+UBSan
  rc0; sem Eden (memoria). NRO 52f249f3 (90791992 B) fora
  do repo publico. Gate mesmo clock/cena: tex_up/p<10,
  evict/retry ~0, subpx/mat/submit caindo, direct
  gameplay >=78%, HUD 100%, zero artefato, tela manda.


- Jogo abre, luta, missão 2 do modo história carrega no Switch real.
- **rt14 testada (log dn1d): present 33/150/250 (p95 250->150),
  direct 198/1710 acumulado (1380 pre-GPU), gameplay direct
  60%.** Decode/agregacao/mat corrigidos (tex_dec 1,2/p,
  submits 3,6/p, mat 7,9/p), mas atlas resetou 306x
  (=fail_prot160+fail_nofit146, ~0,93/p) re-subindo ~37
  texturas/reset (tex_up 34,9/p, tex 5,45MB/p); mat_us
  16,3ms/p (merge 80%), subpx ~110% frame/p, inval 0,64/p.
- **rt15 (este snapshot 3c5d5c7 local, NAO entregue)**:
  alloc_evict_multi (vitima LRU nao-protegida + coalesce +
  retry, budget 4 com pend) + flush-retry sem protecao antes
  do reset; resident_valid append-only (epoch limpo sobrevive
  a prim CPU, direct noepoch); touch exato FB/Z por plano;
  merge/seed branch PSM fora do loop + z24 quantize sem
  lround; telemetria rt15_multi/retry/texcopy/barrier.
  Revisao independente LIBEROU; host -O1 rc0
  sink_plan/classifier/gif golden D1195719, ASan+UBSan
  sink_plan rc0; sem Eden (memoria). NRO 67c7db5b
  (90771512 B) fora do repo publico. Gate: resets ~0,
  tex_up/tex MB por present caindo, mat/subpx caindo,
  direct gameplay subindo, present vs 33/150/250, HUD 100%,
  zero artefato, tela manda.
- **rt13 testada (log ssnl): present 33/250/251, CPU 95% GPU 5%
  (1581/460/1600), direct 535/1380 acumulado = diluicao pre-GPU
  (nokey 845/0/0), gameplay direct ~78%.** Gargalo e vai-e-volta
  CPU<->GPU ~10,4MB/present: tex 5,89MB/p (38,2 up/p, dec/up
  0,95, atlas resets=689), readback 3,26MB/p, mat 20,8/p,
  submit_us 27,9ms/p, wait 7,1ms/p.
- **rt14 (este snapshot, NAO entregue)**: atlas protege so pend
  (recent protegia 43 chaves > working set), coalesce de free
  adjacentes, evict best-fit, cache decode 24->128 entradas
  (4M px igual); CLUT overlap exato cbp x bbox/dirty (antes
  faixa FB/Z inteira, materialize_all ~12/p) + barreira parcial
  com touch; dual C>128 sonda=0 nao desvia (CPU direto);
  wait_fence pula redundante; subtract uma passada. Revisao
  independente bloqueou a 1a versao (parcial cross-epoch A-B-A:
  rect velho stale sobrescreve merge novo) — corrigido com
  materialize_partial_ordered + gpu_partial_cross_guard nos 3
  sites parciais (barreira/refuse/feedback), rt14_cross_full.
  Host -O1 rc0 sink_plan/classifier/gif golden D1195719 +
  ASan+UBSan sink_plan/classifier rc0; sem Eden (memoria).
  NRO 21bff092 (90767416 B, NRO0) fora do repo publico.
  Gate: resets/present <<1, tex_dec/tex_up e MB tex/p caindo,
  mat/readback caindo, refuse_blendreal/dual_refused ~0 sem
  replay subir, HUD 100%, zero artefato, present vs 33/250/251,
  tela manda.
- **rt12 testada (log tbb2): present 33/250/250, pior que rt11
  33/100/250 mesmo com clock maior (1785/768 vs 1581/460).**
  Causa: touch do rt12c como intervalo linear de paginas com
  gaps de stride (refuse_mat 1642 vs 77, subpx 248M vs 25M) +
  state_key por classe blend fragmentando batches
  (11257->22876). Direct 322/1200 e diluicao pre-GPU
  (796 presents sem epoch); gameplay 322/404=79.7% direct.
- **rt13 (este snapshot, NAO entregue)**: touch exato por
  linha de pagina, wr exato no refuse_fine, so classe dual
  separa batch, telemetria rt13_nokey. NRO 952ab2b3
  (90767416 B). Host rc0 + ASan sink_plan, revisao
  independente LIBERA. GPT bloqueou teste controlado:
  rect_page_ranges sem teste proprio. Resposta neste
  snapshot (b4b13f8 local): test_rt13_rect_page_ranges vs
  oraculo pixel a pixel (uniao exata sem gap: bbox 64px
  fbw=10 = 14 paginas vs 131 linear; fullscreen, append,
  spill, geometrias PSM, clip, varredura 400 casos),
  ASan+UBSan sink_plan/classifier rc0, sem mudanca de
  producao. Aguardando re-revisao. Gate: p95<=100,
  refuse_mat/subpx/batches caindo, HUD 100%, zero
  artefato, tela manda.
- HUD de vida aprovado pelo dono ("100%"); barra de especial segmentada
  corrigida (causa: prims AA1 descartadas; `skip_aa1=0` no log).
- Fluidez ainda fora da meta: entrega só a ≤33 ms/frame provado em combate
  (p95, não só mediana; 1080p depois). A tela do dono manda sobre a mediana.
- **rt8 foi testada (log tf5o): tela branca** — direct present apresentou
  DISPFB=140/CT16S, que é o ZBP (depth alias, nunca exibível), e o FRAME
  real 0/210 CT24 nem era aceito no gate. Maioria GPU ok
  (submit_prims tier3 131.480, replay=85), mas mat=2473 (fbmat=2431),
  readback 5,4GB, tex_kb 9,9GB, atlas resets=294, hash memo 1/45829.
- **rt9 foi testada (log kgtk): crash ao entrar no combate**, tela melhor
  que rt8 mas muitos bugs de imagem, present 25/100/150 ms. Último diag em
  present=300 (ponto cego de 18,3s): submit 96,8% GPU, direct CT24=0
  (skip_incomplete=107), fbpartial=368/fbexact_skip=0, atlas evict=388 de
  tex_up=397, agregado 52 segs/submit, readback 712MB.
- **rt10b foi testada (log 77lx): crash do combate liberado, muito bug
  visual**, present 33/150/250, GPU 69% prims (2,95M tris), readback
  3,5MB/present, direct_frame=0, rej_feedback=848942.
- **rt11 (este snapshot, NÃO entregue; revisão IA antes)**: bug visual
  (seed ztest, spill tbp0%32, wrap 511, PABE/COLCLAMP por segmento,
  textura antes do ClampMode, crop margem, atlas split, sonda blend
  dual C>128), direct epoch fresco + telemetria completa, cronologia
  A-B-A, refuse_fine propaga falha (Dead), Z merge clamp, GPU%
  estimado (rt11_gpu_busy_us_est). Auditoria separada corrigiu 3
  bloqueadores antes do build. NRO fbb2c412 (90767416 B, regenerado do ELF rt11, NRO0, MOVIE-END). Cutscene commitada em recomp-cutscene/ipu/ (Apache-2.0 + MIT). ASan+UBSan -O1: classifier/sink_plan/test_gif rc0 golden D1195719 (2 UBSan pre-existentes no teste), ipu dup/resync rc0. Eden nao rodado: MemAvailable ~0,8-1,3GB (precisa ~5GB). Gate: direct_frame>0 sem
  fbp140, HUD 100%, zero artefato, present vs 33/150/250, tela manda.
- **rt10b (snapshot anterior)**: 
  correcao do bloqueio GPT na rt10 — fallback >128 regioes NAO colapsa
  p/ uniao (gap valid/dirty); minus_list exato sempre, seed direct e
  copies do flush em chunks por contagem (128) E bytes estimados de
  cmd (budget 192KB < slot 256KB), pre-submits fragmentados com fence,
  telemetria rt10b_dchunks/prechunks/maxcmd, teste checkerboard
  >128 valid com cobertura exata pixel a pixel. NRO 3dff3d4f.
- **rt10 (snapshot anterior, bloqueada pelo GPT)**:  tetos de
  segurança do crash — cmdbuf 64KB→256KB, segs/submit 64→32, chunk de
  materialize por área E contagem (128 rects), seed/direct strips com
  coalesce exato + teto, subrects>32 colapsa forçando seed, listas
  dirty/valid >256 materializam+limpam valid, atlas evict não encolhe
  slot e protege texturas em voo, cópia diferida com barreira fina
  touch2 antes de executar, diag a cada 30 presents, telemetria
  `rt10_max*`, barreira antes das copies, páginas wrap &511, alloc
  atlas transacional, direct epoch ativo + alfa FF. Gate: entrar combate sem crash, HUD 100%, barra
  segmentada, zero artefato, submit maioria, present vs 25/100/150.

### Linha do tempo GPU (logs reais no Switch)

| Build | Resultado |
|---|---|
| bringup isolado | fence OK → clear OK → copy pendurou e envenenou o present. Gate refeito em degraus 2B/2C/2D/2E |
| gate3 | GPU desenha: 986 submits, `dead=0`, seed+readback 2,2 GB na sessão; present 50/75/150 ms |
| rt / rt2 / rt3 | RT residente, clamp REGION_REPEAT e teto de textura 1024; rt3: artefato preto, fps caiu, present 50/150/251, `tex_kb=0` |
| rt4 | sprite const volta pra CPU, guarda de alias FB/Z (artefato), contadores GS-FWD, stage4 textura; present 50/75/150, T3 submit 444 prims 28.987 |
| rt5 | cobertura/blend dual/cache hash, readback zerado, present direto GPU; present 33/150/251 mas **fps caiu e bug visual na tela** — mediana enganou |
| rt6 | batch feedback acumulando, flush de cópia antes do tri; present 33/75/251, submit 1.046 prims 66.064, replay 40.445 — dono: fps baixo, bug visual, GPU ainda não trabalha direito |
| rt7 | sprite maioria GPU, crop de textura+cache, ordem replay/CLUT — **sem teste/log ainda** |
| rt8 | 2 epochs RT residentes, atlas multi-textura, barreira/recusa fina por retângulo, feedback materializa-e-aceita, direct present CT16S — **testada: tela branca (direct no depth 140), present 100/150/150** |
| rt9 | direct FRAME/CT24, feedback páginas exatas parcial, atlas LRU — **testada: crash no combate, bugs de imagem, present 25/100/150** |
| rt10 | tetos cmdbuf/contagem/listas, pending copy barreira, atlas sem encolher+em-voo, diag 30 — **sem teste, aguardando revisão** |

### O que a revisão precisa responder

1. O caminho classifier → sink encaminha a maioria das prims de combate
   (sprite + tri texturizado/blend) sem recusa silenciosa? Contadores
   GS-FWD provam family/eligible/divert/submit/replay por tier.
2. Ordem e coerência: recusa materializa antes do replay, CLUT não lê VRAM
   velha, epoch/barreira fina não sobrescreve replay CPU, HUD nunca some.
3. Readback/present direto: nenhuma leitura CPU consome pixel só na GPU.
4. Gate do próximo log (mesmo clock, mesma cena): submit_prims maioria,
   refuse_feedback só auto-feedback, tex_kb/submit e readback caindo,
   HUD 100%, zero artefato, p95 melhor na tela.

## Arquitetura / regras

1. **VRAM única é a autoridade de imagem.** Nada de duas cópias de VRAM;
   GPU desenha e devolve para a mesma VRAM (seed/draw/merge) até o RT
   residente provar equivalência.
2. **Blocos/artefatos primeiro, fps depois.** Zero artefato é o portão nº 1.
3. Metas: 30 fps estáveis (20 é marco), 1080p é a maior meta. Entrega só
   a ≤33 ms/frame provado no Switch em combate (p95, não só mediana).
4. Nenhuma sonda/diagnóstico automático ligado por padrão que possa travar
   o console; watchdog desliga o sink GPU e volta pra CPU.
5. Só MIT/zlib/BSD linkáveis no binário; GPL (PCSX2, vcs_nx, celosia-nx…)
   é só referência de desenho, nunca código copiado.
6. Golden de regressão: CRC `D1195719` (`tests/test_gif.cpp`).

## Estrutura

- `src/gs/` — core GS: VRAM, raster CPU, pixel pipe, classificador GPU
  (`gpu_classifier.hpp`), plano do sink (`gpu_sink_plan.hpp`)
- `src/platform/` — sink deko3d (`deko3d_sink.cpp`) + shaders
- `src/integration/` — backend que liga o core ao recomp
- `tests/` — testes host (equivalência pixel a pixel CPU × sink-modelo)
- `docs/` — lições (`LICOES.md`), classificação GS→GPU
  (`PASSO2-CLASSIFICACAO-GS-GPU.md`), sink (`PASSO2-SINK-DEKO3D.md`),
  referências e contexto

## Testes host

```sh
cmake -S . -B build-host && cmake --build build-host && ctest --test-dir build-host
```

Teste host prova lógica/equivalência; **não** prova raster Tegra nem ms.
Fluidez só se mede no Switch real, mesmo clock e mesma cena.

- **rt11 foi testada (log tpv6): present 33/100/250 ms, direct só
  117/1230** — todos os fails rt11_direct_nokey=1113: choice FRAME
  0/CT32 vs epoch da cena 0/CT24, chave fbp+fbw+psm exata nunca
  casava. Tier2 sprite submit 22 prims vs replay 659.860;
  rej_feedback=868.729, rej_texfmt=621.893, refuse_small_prims=
  585.040, blend C>128 recusado 281.486 (sonda: Tegra clampa
  out1.a em [0,1]), gpu_busy estourou (fence_ts sem submit).
  Filme: served 48,2%, ~43% pictures dropadas, census escondia.
- **rt12c (este snapshot, NÃO entregue; revisão IA antes)**:
  auditorias fechadas: (1) refuse_fine descartava o touch da
  barreira seguinte — agora funde via `gpu_refuse_touch_plan`
  (materializa footprint∪bbox∪touch_read∪touch_write, teto
  512 páginas; subtract bbox∪touch_write + memo); (2) premul
  clamp UNORM de out0 — equação nociva (premul fora de [0,1]
  com dst de sinal oposto) recusa contada no classificador e
  no plano (`PremulClamp`), modelo host com clamp out0/out1
  exaustivo A/B/C/D×FIX×As, sonda estágio5 com probe2 de
  clamp out0>1 e pixels logados (dual C>128 segue recusado:
  sonda provou clamp); (3) census do filme sem underflow
  (pics cumulativo `g_cum_pics` + delta clampado); (4)
  state_key por classe blend (sem/identidade, dual C>128,
  outro real) + contador dual vs colateral; (5) direct com
  dirty do outro epoch cruzando o frame materializa em ordem
  cronológica antes do seed ou fallback scanout (predicado
  puro testado). Host -O1 rc0 sink_plan/classifier/gif
  golden D1195719/ipu + ASan sink_plan rc0; sem Eden
  (memória). NRO e5f6c3a9 (90796088 B, NRO0) fora do repo
  público. Gate: igual rt12b + probe_px logado, colateral~0,
  premul só nocivo, refuse_touch/direct_other sem artefato,
  census drop são, HUD 100%, present vs 33/100/250.
- **rt12b (snapshot anterior, NÃO entregue)**: 
  correção do bloqueio da revisão da rt12 — a busca do epoch
  do direct em 2 passadas (psm exato primeiro, família
  CT32/CT24 depois) apresentava epoch exato stale/velho no
  mesmo fbp por cima do flex (CT24) mais novo (pixel velho
  silencioso). Agora escolha única pura
  `gpu_direct_epoch_pick` entre exato+flex (fbp+fbw, CT16 só
  exato, nunca alias 140/Z, fbw divergente recusa) pelo mais
  fresco (seq da última escrita; frescor rt11b como filtro
  antes: não-ativo sem dirty novo = stale fora; ambos stale
  = fallback scanout). Sink passa `last_draw_seq_` (não zera
  no materialize, senão epoch ativo materializado perderia
  pra dirty velho). Seed com frame_psm do epoch escolhido;
  telemetria `rt12b_direct_fresh`. Prova host pura
  `test_rt12b_pure` (exato stale/velho vs flex novo, flex
  stale/velho vs exato novo, ambos stale=fallback, ativo
  materializado, CT16 fora do flex, alias Z, nofbw, empate).
  Host -O1 rc0 (sink_plan, classifier, test_gif golden
  D1195719) + ASan/UBSan sink_plan rc0; sem Eden (memória).
  NRO e493e29e (90759224 B, NRO0) fora do repo público,
  substitui o 84abf594 da rt12 bloqueada. Gate: direct_frame
  maioria, nokey~0, psmflex>0, rt12b_direct_fresh>0 sem pixel
  velho, HUD 100%, zero artefato, present vs 33/100/250,
  served% filme subindo, drop real, tela manda.
- **rt12 (snapshot anterior, bloqueada na revisão)**: direct
  psmflex CT32<->CT24 (seed com psm do epoch, fbw divergente
  recusa, nunca alias 140/Z), texfmt T8/T4 tbw ímpar com prova,
  feedback snapshot disjunto exato, worth_gpu frio permissivo,
  fence são com cap, blend C>128 segue recusando contado.
  Filme: worker core3, scan byte-wise, census honesto
  shown_frames/drop, MOVIE-END 1x/geração, CSC byte-aligned,
  FNV opt-in, PIX ndiff<=128. NRO 84abf594 bloqueado pelo bug
  do epoch exato stale (corrigido na rt12b acima).
