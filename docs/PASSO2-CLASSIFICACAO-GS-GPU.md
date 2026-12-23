# Passo 2 — Classificação GS→GPU (desenho, 23/12/2026)

Estado: DESENHO. Nada aqui está implementado além do passo 1
(present deko3d com anel de upload atrás de `gs_deko_present`).
Nenhum código GPL linkado/copiado: crystal-engine (GPL) é só
referência de classificação marcada; deko3d é zlib; eternal-ring
(MIT) e vcs_nx/celosia-nx são referência de arquitetura; Highway
não agora. Entrada de qualquer peça exige licença MIT/zlib/BSD +
prova de equivalência.

## Invariantes (não negociáveis)

1. **VRAM única autoridade.** A GPU nunca é dona de pixel que a CPU
   não possa reler idêntico. Todo trabalho GPU ou escreve de volta
   na VRAM (readback provado) ou é descartável/recomputável a
   partir da VRAM.
2. **HUD intocado.** Classe que toca HUD (FRAME CT24/Z16, genérico
   IIP pal_raw) é a última a migrar, e só com equivalência pixel a
   pixel no caminho exato do HUD. Victor aprovou HUD 100%.
3. **Flag por classe, default off.** Cada classe entra atrás de
   flag própria (`gs_gpu_<classe>`), fallback CPU atual sempre
   disponível sem rebuild.
4. **Quarentena de 3 frames.** Buffer/textura reusado pela GPU só
   depois do fence de 3 submits atrás (lição GT4; passo 1 já faz
   isso no present). Nenhuma espera sem timeout.
5. **Equivalência antes de ganho.** Classe só liga com CRC de VRAM
   idêntico CPU vs GPU em stream host representativo + golden
   D1195719 intacto. Ganho medido no log do Switch, não em bench
   host (lição 4pr0: clock/cena comem bench).

## Onde o tempo está (log 4pr0, combate)

tfeed 88% do wall; ttri ~46ms/latch (cov ~0,62Mpx, shaded
0,49M, blend 0,24M, ~8k tri setup serial), tspr ~23ms (try
1,09M, written 0,73M, const_fill 0,24M), timg 2,5ms (xfer
0,65Mpx), present/blit 2,2ms. Fila 8/8: GS worker CPU é o gargalo.

## Classes

| Classe | Volume/present | Destino | Motivo / risco |
|---|---|---|---|
| Present scanout→tela | 640×448 | GPU (passo 1, feito) | Só transporte; frame idêntico provado host |
| Sprite const_fill (tiras 64×448 sem TME) | 243k px | GPU candidata 1 | Fill constante alinhado a página; sem leitura de textura; equivalência trivial (memset) |
| Sprite cópia fullscreen 1:1 (linear/defer) | ~577k px dst | GPU candidata 2 | Cópia provada disjunta; risco = ordem vs prim seguinte (fence entre classes) |
| Xfer IMAGE (upload textura) | 648k px, 2,5ms | CPU fica | Já bandado e barato; GPU exigiria staging de todo upload |
| Tri IIP pal_raw + blend (combate) | shaded 494k, blend 240k | GPU candidata 3 (a grande) | Exige textura/CLUT espelhados + z + blend GS exato (equação, colclamp, pabe); maior ganho, maior risco |
| Tri flat indexado paleta modulada | parte do shaded | Junto da 3 | Paleta modulada é cache CPU; GPU precisa da paleta por cor |
| Sprite texturizado geral (atest/blend/z) | resto spr_try | Depois da 3 | Mesma máquina da 3 com retângulo em vez de tri |
| HUD / FRAME CT24 / Z16 / genérico | pequeno | CPU fica (último) | HUD 100% aprovado; volume não paga risco |
| Feedback render-to-texture (fonte cruza FB/Z) | desconhecido | CPU fica | Ordem leitura/escrita intra-frame; GPU exigiria barrier por prim |
| Atest fail != Keep, fbmsk parcial | pequeno | CPU fica | Semântica de falha/máscara é onde GPU diverge em silêncio |

## Ordem de degraus proposta

1. Present anel (feito, flag `gs_deko_present`, default off).
2. const_fill GPU atrás de flag: prova = VRAM idêntica com fill
   on/off em stream de tiras reais; mede tspr no log.
3. Cópia fullscreen GPU com fence de classe: prova = defer/drop
   contadores iguais + VRAM idêntica.
4. Tri IIP GPU: espelho de textura/CLUT com invalidação por
   xfer/write (epoch), z e blend exatos; prova por classe de
   estado (tfx/atest/blend/zfunc) antes de ligar no combate.
   HUD fora do escopo desta classe (fbp/psm do HUD recusam).
5. Sprite geral GPU reusando a máquina do degrau 4.

Cada degrau: build única, log do Victor decide o próximo. Sem
degrau novo enquanto o anterior não mostrar ganho no log dele
(clock da sessão anotado: comparar só sessões com mesmo clock).

## Revisão GPT + Gemini (23/12/2026, conferida antes de aplicar)

- **Passo 1 não promete fps.** Present/blit é ~2,2ms de um frame de
  ~50-75ms de raster; ganho do anel é pequeno/nulo em fps. É
  fundação (upload sem espera do último fence, quarentena provada),
  não corte de frame time. Quem prometer fps do passo 1 está errado.
- **Fallback explícito, nunca silencioso.** Flag ausente, alocação
  do anel falhando ou fila morta: log diz qual caminho está ativo
  (`gs_deko_present ON/OFF/fallback`) em toda sessão.
- **Risco ping-pong CPU/GPU no passo 2.** Classe GPU que obriga
  readback/barrier por prim (feedback, atest, fbmsk) pode sair mais
  lenta que CPU: por isso essas classes ficam CPU e cada degrau
  mede submit/wait separados antes de expandir.
- **Marcos (GPT):** 0 baseline separado (log com clock anotado,
  mesma cena) → 1 present deko3d sem segunda autoridade (feito,
  flag) → 2 survey de pacotes VIF/VU1: medir custo de classificar
  batches grandes puros antes de desenhar qualquer draw GPU →
  3 primeiro draw de família opaca simples em A/B por flag →
  4 mesh cache + ring fence (quarentena de buffer não basta:
  geometria cacheada precisa de invalidação por epoch + fence) →
  5 expansão gradual; HUD e sprites seguem software até o fim.
- **Gates A-D por degrau:** A pixel idêntico (CRC VRAM CPU vs GPU),
  B golden D1195719, C HUD/especial/combate na tela do Victor,
  D missão 2 carrega. Degrau que falha gate não expande.
- **Telemetria separada sempre:** classify / submit / present /
  wait em contadores próprios no log (nunca um tempo só), p/ o
  ping-pong aparecer no dado e não na sensação.

## Marcos 2+3 implementados em host (23/12/2026, Victor "vamos nessa gpu")

- **Marco 2 survey** (`src/gs/gpu_classifier.hpp`, puro, sem GPL):
  toda prim classificada em familia de custo (op_tri_flat/iip,
  op_tri_texidx/texct, blend_tri, atest_tri, spr_const/spr_tex_op/
  spr_other, pt_line, other) com prims + bbox_px clipado no
  scissor (proxy comparavel ao tri_bbox), elegivel tier1 (+subtotal
  sem Z), recusa de tri em px por motivo (tme/abe/atest/fbmsk/fba/
  date/aa1/fge/fix/fpsm/z/feedback/clut/state) e runs consecutivos
  de mesmo estado nas familias batchaveis (runs/max/ge8/ge32/px_ge8:
  batch puro grande vs ping-pong). Log `GS-SURVEY`/`GS-SURVEY-REJ`
  a cada 300 presents no backend, flag sempre explicita
  (`gs_gpu_survey=ON/OFF gs_gpu_opaque_tri=OFF/ON_NO_SINK/ON`),
  classify_us amostrado. Survey ligado por padrao p/ coletar o
  ranking no log do Victor; desligavel (custo zero com flag GPU off).
  Limite: core ve GIF/prim GS; origem VIF/VU1 (programa/DMA) nao e
  visivel aqui -- run de mesmo estado e o proxy de pureza de batch.
- **Marco 3 primeiro draw opaco** (tier1): tri sem TME, ABE0, sem
  atest/fbmsk/FBA/DATE/AA1/FGE/FIX/scanmsk/dither, FRAME CT32
  (CT24/Z16 HUD fora), Z livre ou Z24/Z32 com ZTST
  ALWAYS/GEQUAL/GREATER. Sprite nunca elegivel. Atras de flag
  `gs_gpu_opaque_tri` **default OFF**; batch de tris consecutivos
  de mesmo estado (`src/gs/gpu_draw.hpp`, vertice float exato de
  12.4 + replay cru), flush/barreira antes de prim CPU, xfer,
  CLUT que le a regiao, present/scanout/leitura de VRAM. Sink
  recusa ou ausente = replay CPU bit-identico contado
  (fallback_replay/no_sink/flag_off), nunca silencioso. VRAM unica
  autoridade: contrato do sink e materializar de volta na VRAM
  (readback) ou recusar.
- **Prova host pixel a pixel** (`tests/test_gpu_classifier.cpp` +
  sink-modelo `src/gs/gpu_model.hpp` seed/desenha fora/merge so
  pixel sujo): stream misto (58 tris elegiveis flat/iip subpixel
  com Z + blend/atest/fbmsk/sprite intercalados + troca de
  scissor/sem-Z) identico palavra a palavra VRAM em 4 modos:
  CPU flag OFF, modelo (3 submits), sink recusando (replay),
  flag ON sem sink. Classifier unitario: cada campo recusando com
  bit certo, familias, chave (flat/iip e tipo nao quebram batch).
  Limite honesto: modelo usa o mesmo fill_triangle do software --
  prova classificacao/conversao/batch/ordem/seed/merge, NAO o
  rasterizador Tegra (cobertura subpixel, rounding Z interpolado).
- **Falta p/ draw real no Switch**: (1) sync headers p/ recomp +
  build unica (nao feita aqui, sem NRO); (2) sink deko3d (zlib)
  atras da flag: upload FB/Z da regiao ou render target espelho
  com epoch, draw, readback p/ VRAM com fence/quarentena 3 frames
  e timeout, telemetria submit/wait separada; (3) fiacao da flag
  no recomp (arquivo de flags -> set_gpu_opaque_tri_enabled +
  sink); (4) gate A no Switch: CRC VRAM A/B flag on/off mesma cena
  + gates B golden/C HUD-especial/D missao2; (5) ranking do
  GS-SURVEY no log decide se tier1 tem volume ou se o proximo
  degrau e op_tri_texidx (espelho tex/CLUT + UV exato + filtro
  TEX1, hoje recusado com motivo contado).

## Redesenho por tiers (log mkhy c92ca133, present=3000)

O survey do marco 2 respondeu e matou o tier1 como familia alvo:
`elig=0`, `blendtri=8.623.645 prims/2.055.774.857 bbox_px`,
recusas tme 1,935B / abe 2,056B / fge 1,462B / feedback 308M /
atest 1,8M bbox_px; `sprconst=36.904/1,259B`,
`sprtexop=710.132/1,026B`, `sprother=402.333/535M`. A familia
real do combate e tri texturizado IIP+TME+FGE+ABE com
`ALPHA=0xa` (equacao identidade A=B=Zero, D=Src: blend que nao
mistura) e atest desligado; o HUD e sprite indexado T4HH com
blend real `0x44` em FRAME CT32 -- proteger HUD so por CT24/Z16
nao bastava.

Tiers por risco, cada um atras de flag propria **default OFF**:

- **T1 `gs_gpu_opaque_tri`**: tri sem TME/ABE/FGE/atest (marco 3,
  volume zero no log, mantido provado).
- **T2 `gs_gpu_sprite`**: sprite const sem TME ou texop so fonte
  CT32; ABE ausente ou identidade; atest off ou fail=Keep; FRAME
  CT32, fbmsk=0, sem DATE/FBA/AA1/FIX/scanmsk/dither; Z24/Z32;
  sem feedback amostrado. Sprite indexado/CT24/CT16 ou blend real
  fica software -- e onde o HUD mora.
- **T3 `gs_gpu_texblend_tri`**: tri TME indexado T4/T8 (CLUT CSM1
  carregada, tfx MODULATE/DECAL) ou sem TME, com ABE identidade,
  FGE e atest Keep permitidos; mesmo cerco de FRAME/Z/feedback do
  T2. Blend real, HIGHLIGHT, fonte CT/T8H/T4H/CT16, atest
  fail!=Keep, fbmsk e feedback sao o tier 4 futuro: recusados com
  bit contado, nunca desenhados.

Contratos que a prova host impoe:

- **Fog/filtro**: a CPU atual ignora fog e TEX1 (nearest, sem
  mip). Sink/modelo tambem nao aplica fog e forca nearest p/ ser
  pixel-identico a CPU; fog por vertice, FOGCOL e TEX1 viajam no
  snapshot/batch e sao medidos no survey. Ligar fog/filtro muda a
  imagem e exige gate proprio.
- **Elegivel e subconjunto do que a CPU desenha**: AA1, ABE
  invalido/PABE/COLCLAMP=0, sprite clipado >1280px (u_table CPU)
  e fonte CT24 (alfa ambiguo entre caminhos CPU) recusam. Strict
  golden bloqueia toda diversao (protege D1195719).
- **Feedback amostrado**: overlap calculado pela regiao UV dos
  vertices + wrap CLAMP (4 modos) x paginas FB/Z, nao pela textura
  inteira; survey mede os dois (`feedback_whole_only` = quanto a
  estimativa antiga superestimava).
- **Batch com estado completo** (`gpu_draw.hpp`): tier, prim,
  FRAME/Z/TEST/ALPHA, atest, FGE/FOGCOL, TEX0/CLAMP/TEX1/TEXA e
  snapshot CLUT de 512 entradas; vertices com UV 16.16 e fog.
  Sink que so sabe um tier **recusa** batch de outro tier (replay
  CPU contado) em vez de desenhar ignorando textura/blend/atest.
  Nomes `GpuTriBatch`/`tris`/`submit` mantidos p/ o sink deko3d
  (tarefa B) compilar sem mudanca -- mas a conversao dele precisa
  de gate por `st.tier` antes de qualquer flag ligar.
- **Replay CPU bit-identico** de batch recusado/ausente: restaura
  o estado capturado e redesenha pelo mesmo caminho CPU
  (`draw_textured_tri`/`draw_sprite_inner`), com geracao de CLUT
  avancada p/ nao envenenar o cache de paleta modulada.
- **Survey novo**: familias antigas + elegivel por tier (T0
  software incluso), recusas que bloqueiam T1-T3 (ptline/type/
  texfmt/blendeq/atestfail/fbmsk/fba/date/aa1/fix/fpsm/z/
  feedback/clut/state/tfx, tri+sprite) e subfamilias em
  `GS-SURVEY-SUB1/SUB2`: equacao blend A/B/C/D e
  identidade/real/ruim, tfx/tcc, formato textura/CLUT, ztest/
  zmsk/ztst/zpsm, atest func/fail, feedback amostrado x inteiro,
  FGE/fog, filtro TEX1, clamp, fst/iip, frame psm. Runs contam
  prims elegiveis T1-T3 consecutivas de mesmo estado. E esse log
  que decide a expansao tier 4 (blend real e o volume: sink
  deko3d ja desenha blend GS a +-1 LSB, nao pixel-identico --
  gate A precisa decidir se +-1 LSB e aceitavel ou se blend real
  exige shader inteiro exato).

Prova host (`tests/test_gpu_classifier.cpp`): stream da familia
real (T3 T4 IIP blend-id+fog por vertice, T4 flat DECAL
region-clamp atest Keep, T8 region-repeat, T2 sprite const/
texop CT32 normal/espelhado/ampliado/reduzido, tira const
64x448, HUD T4HH blend real software, blend real/fbmsk/
atest-fail/feedback CPU intercalados, upload textura+CLUT entre
batches) identico palavra a palavra na VRAM em 5 modos: flags
OFF, T2+T3+modelo, sink recusando 1o submit (replay T3), flags
ON sem sink, so T2 ON; strict nao desvia. Modelo host
(`gpu_model.hpp`) replica a formula inteira da CPU (gradientes
truncados, cobertura top-left, wrap completo, paleta snapshot,
`apply_tfx` compartilhado via `tfx.hpp`, passo U truncado do
sprite) -- prova formula/batch/ordem/seed/merge, NAO o
rasterizador Tegra nem fps. Sem build NRO, filme e sink deko3d
intocados nesta tarefa; flags nao fiadas no recomp.
