# Passo 2 — Sink deko3d (tarefa B, 23/12/2026)

Estado: sink implementado e compilando/linkando p/ Switch, plano
provado em host. **Não fiado no recomp, não rodou no Switch, não
é draw real ainda.** Classificador e filme intocados. Flag
`gs_gpu_opaque_tri` segue default OFF; sem sink instalado o core
conta `no_sink` (ON_NO_SINK no GS-SURVEY), nunca silencioso.

## O que existe

- `src/gs/gpu_sink_plan.hpp` — plano puro host: vértice estendido
  (x/y pixel GS, cor, Z, UV texel, fog), textura a subir
  (decode CLUT/TEXA assado via `texel_rgba`, mesmo fetch do
  core), blend GS→dual-source, fog, sprite→quad, validação com
  recusa nomeada, anel de fence de 3 frames.
- `src/platform/deko3d_sink.{hpp,cpp}` — sink Switch (deko3d
  zlib): RT cor RGBA8 1024×512 + depth ZF32, textura 512×512,
  staging/cmd por slot do anel (3; ~5,3 MiB/slot, ~16 MiB +
  RT/textura ~5 MiB; falha de alocação = `init()` false e CPU
  segue), shaders embutidos
  (`src/platform/shaders/gs_sink_{vsh,fsh}.glsl`, uam;
  regenerar com `tools/gen_deko3d_sink_shaders.sh`).
- `src/integration/gs_novo_backend.hpp` — `set_gpu_draw_sink()`
  + `vram()` p/ o recomp instalar o sink.
- Prova: `tests/test_gpu_sink_plan.cpp` (host) e
  `tools/build_deko3d_sink_switch.sh` (TU + link ELF contra
  libdeko3d/libnx; não é o NRO do jogo).

## Como desenha (VRAM única autoridade)

`submit` (batch tier1) e `submit_plan` (texturizado/blend/fog/
sprite) fazem, num único submit na fila do present:

1. Valida o plano; recusa = motivo contado + `false` → core faz
   replay CPU bit-idêntico. Nada é aproximado em silêncio.
2. Espera o fence de seq−3 antes de reescrever o slot do anel
   (quarentena de 3 frames; timeout 2 s → sink morre, recusa
   `dead` dali em diante, slot nunca reusado).
3. Semeia a região bbox∩scissor∩FB da VRAM p/ staging (desizzle
   CPU): cor CT32 + Z24 como float z/2²⁴ (exato: inteiro <2²⁴);
   textura decodificada da VRAM (CLUT/TEXA assados, sem cache
   entre submits — sem epoch de VRAM não há invalidação
   provável; cache é degrau seguinte).
4. Copy staging→RT/textura, barrier, draw (viewport = região,
   scissor = região, sem cull), barrier, copy RT→staging
   (cor sempre; depth só se zwrite). Submit sob o mutex da fila
   compartilhada que o chamador passar; fence sinalizado no
   slot; espera do fence fora do mutex, com timeout.
5. Merge do readback na VRAM (região inteira: pixel não coberto
   volta com o seed idêntico; Z24 preserva byte alto via
   `write_px`). Só então devolve `true`.

Materialização é **síncrona** (contrato atual do core: `submit`
na barreira, CPU lê VRAM logo depois). Isso serializa CPU/GPU
por batch e pode sair mais lento que CPU em batch curto
(ping-pong previsto na revisão GPT/Gemini) — telemetria separada
`GS-GPU-SINK` (submit_us/wait_us/wait_max_us/seed_kb/
readback_kb/tex_kb/recusas) mostra o custo no log, não esconde.
Assíncrono de verdade exige barreira nova no core (submit aceita
e materializa só em CpuPrim/Xfer/Materialize, retendo o batch
p/ replay se falhar) — próximo degrau depois do gate A, não
fingido aqui.

## Cobertura e recusas (contadas)

Desenha: tri opaco tier1 (caminho do classificador atual);
plano estendido com textura nearest (TFX inteiro igual ao
`apply_tfx` do core), blend GS dual-source, fog lerp e sprite
quad — **mas classificador não desvia essas famílias ainda**
(não foi tocado nesta tarefa): texturizado/blend/fog/sprite só
chegam quando ele ganhar as famílias atrás de `gs_gpu_*`.

Recusa com motivo: Z32 com uso de Z (float não guarda exato;
só Z24), zfunc NEVER, atest, fbmsk, blend C=DstAlpha (Ad não
existe no shader), PABE, COLCLAMP=0 (wrap), beta=1+C/128
(A=Dst,B≠Dst,D=Dst, sem fator fixed-function), textura
>512×512 ou PSM inválido/indexada sem CLUT, bbox >1024×512,
sink não pronto/morto.

## Exatidão honesta (o que o gate A tem que medir)

- Blend dual-source: álgebra provada em host contra
  `gs_alpha_blend_eq` em todas as combinações suportadas a
  **±1 LSB/canal** (float/UNORM vs `((A−B)*C>>7)` inteiro),
  alfa exato. Não é bit-idêntico.
- Cor/UV/Z interpolados em float afim vs inteiro CPU: ±1 em
  cor/TFX, Z interpolado pode diferir do `interp_u32` CPU.
- Cobertura subpixel/top-left do Tegra vs raster CPU: não
  provada. Vértice 12.4 é exato em float; a regra de borda não.
- Fog: lerp F/255 é a forma padrão, **não provada contra o
  GS**, e o core hoje desenha prim FGE **sem** fog. Ligar fog
  muda a imagem vs CPU atual: gate próprio + decisão, nunca
  junto do gate A opaco.
- Textura: nearest igual ao core; filtro linear (TEX1) fora.
  Wrap repeat/clamp manual; CLAMP region/border não
  representado (chamador recusa antes de montar o plano).
- Seed/readback roundtrip RGBA8 e ZF32/Z24: exato por
  construção (byte a byte / float de inteiro <2²⁴), a confirmar
  no gate A (pixel não coberto tem que voltar idêntico).

## Fiação no recomp (FEITA 23/12 tarde, urban-gpu2 00df92f6; recomp árvore suja sem commit lá, fonte commitada aqui)

1. Sync headers `gs/gpu_sink_plan.hpp`, `platform/deko3d_sink.*`,
   `platform/deko3d_sink_shaders.hpp`, backend atualizado p/
   `include/ur_novo/` + TU `deko3d_sink.cpp` no build (link
   `-ldeko3d` já existe pelo present).
2. Present expõe `device()`, `queue()`, `queueSubmitMutex()`
   (já existem acessores internos) p/ quem constrói o backend.
3. Flag arquivo `gs_gpu_opaque_tri` (default OFF, padrão
   `artifactFlagFile`): presente → constrói sink com
   `backend.vram()`, `init()`; só se init ok,
   `backend.set_gpu_draw_sink(&sink, true)` e log
   `gs_gpu_opaque_tri ON sink=deko3d`; init falhou → log com
   `last_error()`, flag segue OFF no core (CPU), nunca ON sem
   sink disfarçado. Ausente → log OFF (survey já mostra).
4. Log `GS-GPU-SINK` (`format_stats`) junto do GS-SURVEY a cada
   300 presents.
5. Build única, sem stale (headers mudaram), HUD intocado.

## Gate A (Switch, antes de expandir família)

Mesma cena/clock, duas sessões: flag OFF (CPU) vs ON (sink).

- **A pixel:** CRC da VRAM (ou do frame scanout) idêntico ou
  diff contado por pixel/canal com teto declarado antes
  (±1 LSB blend/cor só vale p/ família blend; tier1 opaco tem
  que ser idêntico ou a divergência é cobertura/Z — investigar,
  não aceitar no escuro). Contadores: diverted/submit/fallback
  fecham (submit+replay = diverted), recusas nomeadas,
  `wait_us`/`seed_kb`/`readback_kb` por present.
- **B golden:** D1195719 intacto (host, já roda).
- **C tela:** HUD 100% (não pode mudar: CT24/Z16 nunca desvia),
  especial e combate na tela do Victor.
- **D missão 2** carrega e luta.
- Ganho só se lê no log dele (present p50/p95, mesmo clock);
  sink síncrono pode perder p/ CPU em batch curto — se perder,
  próximo passo é materialização assíncrona nas barreiras ou
  batch maior, não expandir família.

Ordem depois do gate A opaco: (1) assíncrono/batching se o
custo for ping-pong; (2) classificador texturizado opaco
(`gs_gpu_tex_tri`) usando o plano já pronto + epoch de textura;
(3) blend (`gs_gpu_blend_tri`) com teto ±1 declarado; (4)
sprite (regra atual: software até o fim — só com decisão do
Victor); fog por último, com prova contra GS.
