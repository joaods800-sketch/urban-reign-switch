# Contexto completo pro Claude maestro — retomar 23/12/2026 15:45

Regras: Claude maestro no código, depois GPT, depois Gemini; contexto completo sempre; commits são a memória; conferir resposta antes aplicar; HUD intocado (Victor: "ficou 100%", "nem precisa mexer"); só entregar pronto ≤33ms/frame, medir quando Victor pedir; tela/sensação dele manda; GPL não linkar sem decisão dele (NVDEC/crystal-engine só referência); licenças ok: deko3d zlib, eternal-ring MIT, Play! BSD.

## Marco
- a23a3f6e (log urban__3__0_3vng.log): missão 2 carregou, fluidez boa, present p50=33 p95=75 (mediana de janelas leves; combate tfeed 48–69ms).
- 8c581d97 (log urban__4__0_4pr0.log): Victor "Não vi ganho nenhum". present p50=50 p95=75, vsync ~14/s.
- Análise: sessão nova CPU 1581/GPU 460 vs anterior 1785/768 (−11% clock comeu bench host −12%); cena bbox +22%; ganho normalizado ~0–3%. Comparação exige mesmo clock/cena, julgar por vsync_rate+tfeed/latch.
- Tempo real combate: tfeed 88% wall (67,8ms/latch), ttri 46,0 (bbox 2,24Mpx p/ shaded 0,537M = 4,2× varredura, blend 50% shaded), tspr 22,9, timg 2,5, present/blit 2,2, fila GS 7–8/8, gsw 97%. Timers não aditivos (bandas).
- Filme: mismatch raiz = registro fantasma deslocando fila + outcome contado em retry starved. Correção 7fde9fb (outcome só commit, supressão dup mesma picture, census mm/dup/serr/lead). NVDEC GPL avaliado, não integrado.

## Commits recentes
7fde9fb filme fantasma; f48db7e candidato 8c581d97; 3f26ad3 blend SIMD; 134da01 modulate SIMD; 0d5885f pal64; 2a63216 marco missão2/33ms; 413b441 a23a3f6e; ce255a2/5ddda39/27778eb/403a364/33bac45 cinco cortes; 91f703d HUD azul.

## Plano degraus (Victor: "arruma ai pra ficar nos trinques")
1. Present deko3d zlib atrás flag gs_deko_present, upload ring 3 frames quarentena (lição GT4), fallback atual, frame idêntico provado, VRAM única autoridade.
2. Classificação GS→GPU desenhado (referências vcs_nx/celosia-nx deko3d; crystal-engine GPL só ideia; eternal-ring MIT híbrido).
Tile geométrico (screengine/GLimpSW desenho) é o corte raster com evidência (bbox 4,2×). Highway não agora.

## Pergunta ao maestro
Revisar plano degraus + tile geométrico: ordem, riscos (HUD/ordem GS/invalidação), prova host pixel a pixel, e o que corta ttri 46ms de verdade no Switch (não bench host).

## Achados GitHub (23/12, 2 agentes + desmontagem NRO)
- vcs_nx (GTA Vice City Stories PS2 recomp Switch, GPL-3.0 só ideia): renderer nativo pula VIF/VU1/GS modelos, mesh cache, GS fallback HUD/pós; submit metade (PC 36,7→12,1ms, gameplay 10,6→5,3).
- celosia-nx (SotC recomp+deko3d, GPL só ideia): presets 60/45/30, resolução dinâmica GPU>87% piso 60-80%, helpers 4º core.
- GT4-revisited (MIT, engine nativa não recomp, 60fps stock): SDL_GPU→deko3d próprio, upload liberado só 3 frames depois (fence), resolução dinâmica, dktest prova pixel.
- deko3d zlib linkável; eternal-ring MIT híbrido HW/SW fallback; Play! BSD referência GS copiável; NVDEC nvtegra filme HW mas GPL — decisão Victor, não linkado.
- Commits pós-pacote: ba73a61 passo1 anel upload present deko3d 3 frames flag gs_deko_present default off + doc passo2; 211760e tile geométrico SAT rejeita tri fora scissor (bench neutro, equivalência VRAM idêntica).

## GPT/Gemini plano GPU
Consultados 23/12 ~13:25 (GPT conversa 6b2beabd, Gemini 599d4d6b) — respostas chegam via handoff chat principal, conferir antes aplicar, divergência decide dado. Rodada anterior: GPT const_fill>tile geométrico>sprite, dedup adiar; Gemini dedup>tile/HZ. Dado decidiu: dedup_px=0 (GPT), tile/HZ risco HUD adiado, tile geométrico SAT entrou 211760e.

## Atualização pós-15:45 (23/12/2026) — log wwxf + passo2 + candidato urban-gpu
- Log wwxf (b9674fdf trinques, Victor testou): present p50=33/p95=75, iguais ao 3vng no mesmo clock 1785/768 (wall/tfeed/vsync casados). SAT+pilha SEM ganho real no combate: SAT rejeitou 9–13 tri/present = 0,1% do setup (neutro, como bench host dizia); pal_rebuilds −35% absorvido na cena/ttri. Gargalo segue GS worker serial (setup ~9k tri + loop px), não present.
- Filme wwxf: fantasma NÃO era dup (dup=0, outcome-no-commit fechou a conta); serr=52/lead=16/q=66407 = worker decodificando após OFF + fila sem dreno (~51MB acumulados); mm=HDR@10769 shift +1 do feed DMA (tap offline 213623 registros serr=0, decoder limpo). Correção 8bf33aa (recomp ps2_ipu_native, ps2_ipu.c nb 192→256): resync HDR dropa frontal deslocado + seq efetiva (eff=seq−drops, teto 64), força COMPARE, SERVE só após 2000 compares limpos, orçamento de mismatch re-ganho, feed/queue OFF de vez (worker para, fila limpa), note_bdec drena stale. Prova host test_ipu_native_resync OK + equivalência 213623. Próximo log decide: resync≥1 e served >~5,3k = filme nativo recuperado; serr parando após OFF confirma corte.
- Passo2 marcos2+3 host 204ad35: survey famílias GS-SURVEY/GS-SURVEY-REJ (prims/bbox_px por família, elegível tier1, recusa px por motivo, runs ge8/ge32, classify_us amostrado) + classifier puro tier1 opaco (tri sem TME, ABE0, sem atest/fbmsk/FBA/DATE, FRAME CT32, Z24/Z32 ou sem Z; sprite/HUD software) atrás de flag gs_gpu_opaque_tri default OFF, batch mesmo estado + barreiras de ordem, fallback replay/no_sink/flag_off contado nunca silencioso, VRAM única autoridade. Prova test_gpu_classifier pixel a pixel (CPU vs sink-modelo seed/merge vs replay vs sem-sink, VRAM idêntica, 58 tris/3 submits), test_gif golden D1195719. Modelo NÃO prova raster Tegra: gate A CRC A/B no Switch antes de expandir. FBA/SCANMSK/DTHE rastreados só pra recusar.
- Candidato urban-gpu (entrega-jogo/urban-gpu.nro, sha256 c92ca133c0ec26afaae52d27b82afc3dded6cd2e1d43924981cd8a67830f3f07, 90669112 B): filme resync 8bf33aa + passo2 204ad35 sobre trinques b9674fdf. Headers ur_novo sincronizados pro recomp (gs_core, integration/gs_novo_backend + novos gpu_classifier/gpu_draw/gpu_model; GsStats mudou de tamanho). TODAS TUs afetadas recompiladas sem stale (gs_threaded_backend -O3, ps2_switch_present, ps2_ipu.c, ps2_ipu_native, mpeg2_decoder; flags compile_commands + -I ur_novo), ar fresco 73 objs, relink manual comando build.ninja sem ninja (DEVKITPRO exportado), elf2nro --nacp header HOMEBREW. Strings GS-SURVEY/GS-SURVEY-REJ/gs_gpu_survey/gs_gpu_opaque_tri conferidas no ELF. Survey ON por default no core (gs_gpu_survey=ON no log); flag draw gs_gpu_opaque_tri OFF e SEM sink deko3d ainda — não é draw real, diverted/submit ficam 0, flag_off conta; próximo passo é sink deko3d + gate A. Testes host -O1 rc0: test_gif (golden D1195719), test_gpu_classifier, test_ipu_native_resync. HUD intocado. Builds anteriores intactas (urban b24a27fb, proximo a23a3f6e, p95 8c581d97, trinques b9674fdf). NÃO entregue ao Victor nesta frente.

## Atualizacao motosserra GPU (23/12 tarde, aprovacao Victor)
- Gate tier + fiacao flags/sink deko3d no recomp feitos; candidato
  urban-gpu2.nro sha256 00df92f6 (90710072 B), flags arquivo
  gs_gpu_opaque_tri/gs_gpu_sprite/gs_gpu_texblend_tri default OFF.
- Conversao provada host por tier (T3 indexado blend identidade
  atest Keep CLUT snapshot; T2 sprite const/texop 1:1; recusas
  contadas replay CPU). Filme refund 78a893d dentro da build.
- Pendente: gate A no Switch do Victor (flags uma a uma, mesmo
  clock), depois async/batching se ping-pong, blend real tier4.

## Atualizacao log u4kk + urban-gpu3 ordem de init (23/12 tarde/noite)
- Victor testou urban-gpu2-on (5cc01f5, 9bab518c): boot "gs_gpu
  flags ON (t1=0 t2=1 t3=1) sem present deko3d: tiers OFF, CPU
  segue". Sessao 734,7s, present p50/p95/p99 50/75/75ms, fila
  mediana 2/8 (cheia ~33% das janelas), clocks 1020/307 ->
  1581/460 (nao comparavel com 1785/768). Veredito Victor na
  tela: "Igual" combate/HUD/cutscene, sem ganho sentido.
- Causa: ordem de boot -- GS ctor/MakeDefault antes de
  PS2Runtime::initialize() chamar ps2_switch_present::
  initialize(); device/queue nulos, sink nunca instalado,
  submits=0. Nao e veredito sobre T2/T3 nem sobre o sink.
- Correcao: MakeDefault chama ps2_switch_present::initialize()
  (idempotente) antes de checar device/queue/gpuPresentReady;
  falha loga init/device/queue/ready separados. T2/T3 default
  ON, gs_gpu_off desliga, T1 opt-in, HUD software, VRAM unica,
  fallback replay contado, GS-GPU-SINK no diag (present <=3 e
  %300: submits/tris/recusas/submit_us/wait_us).
- Candidato urban-gpu3.nro sha256 c1f70d49 (90710072 B) em
  entrega-jogo/, NAO entregue. Testes host rc0 gif golden
  D1195719/classifier/sink_plan; TU threaded -O3 sem stale,
  ar 74, strings no ELF. Gate A: boot sink=deko3d ON
  sprite=1 texblend_tri=1, submits>0, HUD 100%, mesmo
  clock/cena; so entao julgar ganho/ping-pong seed-readback.

## URGENTE 23/12: urban-gpu3 travou o Switch do Victor
GPU T2/T3 default ON c1f70d49 travou o console (reiniciar).
Build segura: GPU OFF por padrão, opt-in gs_gpu_on, watchdog
fence >250ms desliga sink. Maestros: auditar sink deko3d
(draw/copy depth ZF32/descriptor/shader/fence síncrono no GS
worker) antes de qualquer GPU ON de novo.

## Atualizacao log xull + urban-gpu4 (23/12 noite) -- default ON BLOQUEADO
- Log xull gpu3 c1f70d49: sink ON, present2 tier2 fullscreen
  refuse_z32 (Z32 ALWAYS sem escrita), 1o submit real
  present300 tris=20 seed 640x448 fence timeout 2s dead=1;
  on_dead declarou fila do present morta, fallback fb falhou,
  presents pararam, jogo em CPU ate ~70s missao2. Victor
  reiniciou o Switch.
- Causa raiz provada: faltava dkQueueFlush no sink (licao card
  v16.4/§8.100: submit/signal so anexam, flush=true e cache).
  Espera sincrona no GS worker impedia o flush do present.
- gpu4 corrige: flush, fila propria do sink, on_dead so loga,
  watchdog 250ms, barreiras Full, Z32 depth irrelevante sem
  depth (gpu_plan_depth_needed). Testes host rc0 sink_plan/
  classifier/gif golden D1195719.
- BLOQUEIO: RT persistente async agregado por barreira com
  invalidacao provada host pixel/golden NAO feito (exige
  interface submit-async+materialize no core). Sem prova,
  GPU default ON nao sai (direcao agente3): gpu4 opt-in
  gs_gpu_on, gs_gpu_off desliga. NRO entrega-jogo/urban-gpu4.nro
  sha256 d8898abc9102bb659f14f3369ef6fc6106ab2c38af5f73a1851e508a7ceb713a
  (90710072 B), NAO entregue. Maestro: desenhar refatoracao
  RT persistente (core materialize em xfer/present/feedback/
  cpu-prim, modelo host com invalidacao, limiar batch pequeno)
  antes de qualquer default ON.
