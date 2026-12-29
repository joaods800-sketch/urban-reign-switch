// src/platform/deko3d_sink.hpp
// Tarefa B (23/12/2026): sink deko3d (zlib) de verdade p/ o draw
// GPU atras das flags gs_gpu_* (default OFF no core). Switch-only:
// inclui <deko3d.h> do devkitPro; host prova o plano
// (gs/gpu_sink_plan.hpp + tests/test_gpu_sink_plan.cpp), nao isto.
//
// Contrato (invariantes docs/PASSO2-SINK-DEKO3D.md):
// - VRAM unica autoridade, RT residente (23/12/2026, ordem GPT:
//   readback diferido + batch agregado + epoch, sem retirar CPU
//   nesta fatia): submit_reason agrega batches no RT chaveado
//   (fbp/fbw/zbp/zpsm, GpuResidentState), seed cor/depth SO em
//   epoch novo ou faixa de expansao, readback+merge SO na
//   barreira real (CpuPrim/Xfer/Materialize/FlagOff via
//   barrier(), mesmo sem batch pendente) ou troca de chave.
//   Diagnostico que motivou: 2,2 GB de seed+readback na SESSAO
//   inteira / 986 submits (~2,2 MB/submit, regiao ~fullscreen
//   cor+depth ida e volta a cada batch), nao por frame.
//   submit() legado (core sem barrier) segue sincrono e invalida
//   o epoch ao retornar: sem aviso de escrita CPU, RT retido
//   seria segunda autoridade. false = nada aceito e o core faz
//   replay CPU (fallback explicito contado por motivo, nunca
//   silencioso); batch aceito perdido em fence timeout conta
//   lost_* e mata o sink (watchdog), sem replay possivel.
// - Fila PROPRIA (log xull, urban-gpu3): o sink cria a sua
//   DkQueue no device do present e submete nela. Fence que nao
//   sinaliza mata SO o sink (replay CPU contado); a fila do
//   present nunca e declarada morta pelo sink -- no xull o
//   on_dead marcou a fila compartilhada morta, o fallback
//   framebuffer falhou (swapchain dono do nwindow) e os presents
//   pararam com o jogo rodando em CPU: tela congelada. A queue
//   passada no ctor so e usada se Config.own_queue=false
//   (submit sob o mutex do chamador nesse caso). Espera de fence
//   fora de mutex, timeout curto (watchdog 250ms).
// - Anel de fence de 3 slots: staging/cmd por slot, slot SO e
//   reescrito apos esperar o fence de seq-3 (vale p/ submit
//   agregado e p/ readback de materializacao). Draw agregado nao
//   espera o proprio fence (GPU ordena na fila); quem espera e a
//   materializacao (readback) e a reciclagem de slot, sempre com
//   watchdog. Custo separado na telemetria: seed_us/readback_us/
//   merge_us/wait_us, batches por materializacao.
// - HUD/sprites: sprite so entra via plano explicito
//   (gpu_sprite_quad); classificador atual nunca desvia sprite
//   nem FRAME CT24/Z16 (HUD intocado).
#pragma once
#include <cstdint>
#include <memory>
#include <functional>
#include <mutex>
#include "deko3d.h"
#include "gs/gpu_draw.hpp"
#include "gs/gpu_sink_plan.hpp"
#include "gs/vram.hpp"

namespace ur::platform {

struct Deko3dSinkStats {
  uint64_t submits = 0, submit_tris = 0, empty_scissor = 0;
  uint64_t seed_bytes = 0, readback_bytes = 0, tex_upload_bytes = 0;
  uint64_t seed_skipped = 0;  // full-cover sem blend/atest
  uint64_t submit_us = 0, wait_us = 0, wait_max_us = 0, wait_n = 0;
  // RT residente / readback diferido (diagnostico separado):
  uint64_t batches_accepted = 0;   // batches core agregados
  uint64_t agg_flushes = 0, agg_segments = 0;  // submits GPU reais
  uint64_t epoch_seeds = 0;        // seed em epoch novo
  uint64_t seed_strips = 0;        // faixas de expansao semeadas
  uint64_t resident_hits = 0;      // batch sem seed (epoch valido)
  uint64_t materializes = 0;       // readbacks diferidos executados
  uint64_t deferred_batches = 0;   // batches cobertos por readback
  uint64_t invalidations = 0, key_changes = 0;
  uint64_t lost_batches = 0, lost_tris = 0;  // aceito e perdido
  uint64_t seed_us = 0, readback_us = 0, merge_us = 0;
  uint64_t materialize_max_us = 0, materialize_us = 0;  // timeline
  uint64_t refusals[gs::kGpuSinkRefusals] = {};       // batches
  uint64_t refusal_prims[gs::kGpuSinkRefusals] = {};  // prims
  uint64_t tex_decodes = 0, tex_uploads = 0;
  uint64_t barrier_skips = 0;    // barreira disjunta: sem readback
  uint64_t direct_presents = 0;  // RT->swapchain sem materializar
  uint64_t direct_fallbacks = 0; // gate recusou: scanout CPU
  // rt8: 2 epochs, atlas, feedback-aceita, barreira fina, hash.
  uint64_t epoch2_hits = 0, epoch_evictions = 0;
  uint64_t feedback_materialized = 0;  // dirty-only: mat+aceita
  uint64_t barrier_keeps = 0;          // mat keep+subtract valid
  uint64_t valid_subtract_px = 0;
  uint64_t atlas_resets = 0, atlas_upload_skips = 0;
  uint64_t tex_hash_skips = 0, tex_hash_full = 0;
  uint64_t dual_pass_segs = 0, ct16_blend_segs = 0;
  uint64_t direct_skip_psm = 0, direct_skip_epoch = 0;
  uint64_t readback_chunks = 0;
  // rt9: direct FRAME/CT24, feedback parcial exato, atlas LRU.
  uint64_t direct_ct24 = 0;         // direct present CT24
  uint64_t direct_skip_z = 0;       // alvo 16-bit == ZBP epoch
  uint64_t direct_skip_incomplete = 0;  // sem epoch/valido
  uint64_t feedback_partial = 0;    // mat so rects do footprint
  uint64_t feedback_exact_skip = 0; // intervalo cruzava, pagina nao
  uint64_t atlas_evictions = 0;     // slot LRU reusado sem reset
  // rt10: tetos/maximos do crash kgtk (cmdbuf/listas/atlas).
  uint64_t max_segs_submit = 0, max_strips_submit = 0;
  uint64_t max_tex_copies_submit = 0, max_rects_chunk = 0;
  uint64_t max_dirty_rects = 0, max_valid_rects = 0;
  uint64_t rect_list_materializes = 0;  // lista > teto: mat full
  uint64_t evict_protected_recent = 0;  // evict barrado em-voo
  // rt10b: fallback fragmentado exato em chunks (GPT).
  uint64_t direct_seed_chunks = 0, seed_pre_chunks = 0;
  uint64_t max_cmd_bytes_est = 0;  // <= kGpuCmdBudgetBytes
  // rt11: seed ztest, refuse footprint, cronologia, atlas split,
  // blend dual C>128 (sonda), direct alias, exposicao GPU%.
  uint64_t rt11_seed_ztest = 0;      // segs forcados a semear cor
  uint64_t rt11_refuse_mat = 0;      // refuse_fine mat parcial
  uint64_t rt11_refuse_foot = 0;     // paginas footprint no refuse
  uint64_t rt11_mat_order_swap = 0;  // materialize fora ordem slot
  uint64_t rt11_atlas_split = 0, rt11_recent_prot = 0;
  uint64_t rt11_dual_c128_segs = 0, rt11_dual_refused = 0;
  // rt47: blend real recusado (batch/segs) vs desenhado GPU.
  uint64_t rt47_blend_refused = 0, rt47_blend_refused_segs = 0;
  uint64_t rt47_blend_drawn_segs = 0;  // rt63: so blend NAO-seguro desenhado (tem que ficar 0)
  uint64_t rt63_blend_gpu_segs = 0;  // rt63 33ms subset seguro GPU
  // rt68 residente completo: blend exato feedback (0x44
  // incluso), copia GPU da regiao, alloc da imagem feedback.
  uint64_t rt68_exact_segs = 0, rt68_exact_copy_kb = 0;
  // rt71: copies exact coalescidas (planner feedback valido),
  // segs exact sem copia, alias pagina cheia subtraido sem
  // mat, snapshot feedback fino por subrects.
  uint64_t rt71_exact_copies = 0, rt71_exact_skip = 0;
  uint64_t rt71_alias_page_sub = 0, rt71_alias_page_px = 0;
  uint64_t rt71_snap_subrect = 0;
  uint64_t rt72_foot_exact_saved = 0;  // feedback aceito pelo footprint exato
  uint64_t rt68_amplo_segs = 0;  // rt68 amplo dual sem copia
  uint64_t rt68_exact_alloc_ok = 0;
  // rt68 A-D + pisca: write-only sem readback, clip leitura
  // exato, seed skip exato, snapshot CopyImage amostrado,
  // snapblack nz%, recusa px por classe.
  uint64_t rt68_wo_barriers = 0, rt68_wo_sub_px = 0;
  uint64_t rt68_wo_fallback = 0, rt68_clip_exact = 0;
  // rt68 producao: wo disjunta sem flush (agregado segue),
  // wo com overlap que flushou, clip exato rebaixado p/
  // merge full pelo clip-worth rt28.
  uint64_t rt68_wo_skip_noflush = 0, rt68_wo_flush = 0;
  uint64_t rt68_clip_full_worth = 0;
  uint64_t rt68_clip_page_fallback = 0, rt68_clip_saved_px = 0;
  uint64_t rt68_seed_skip_exact = 0, rt68_seed_dst = 0;
  uint64_t rt68_seed_gap = 0, rt68_snap_copyimage = 0;
  uint64_t rt68_snap_sample_kb = 0, rt68_snap_nz_pct = 0;
  uint64_t rt68_refusal_px_class[5] = {};
  // rt47b: batches blend recusados replayados CPU (core
  // reporta via note_rt47b_blend_replay).
  uint64_t rt47b_replay_ok = 0, rt47b_replay_fail = 0;
  // rt48: BlendReal cruzando dirty residente -> flush ordenado
  // completo antes do replay CPU; kept = sem cruzamento (parcial).
  uint64_t rt48_order_cross = 0, rt48_order_flush = 0;
  uint64_t rt48_order_kept = 0;
  // rt49: segs zwrite sem ztest com ZTST residual corrigidos
  // p/ ALWAYS; test/write = segs com teste real / escrita Z.
  uint64_t rt49_z_fixed = 0, rt49_z_test = 0, rt49_z_write = 0;
  // rt52: segs GEQUAL real e segs com depth bias aplicado
  uint64_t rt52_z_gequal = 0, rt52_z_bias = 0;
  // rt53 combinada causas 2-8 (ver gpu_sink_plan.hpp)
  uint64_t rt53_fill_tris = 0, rt53_atest_seen = 0;
  uint64_t rt53_atest_refused = 0, rt53_atlas_rehash = 0;
  uint64_t rt53_seed_full = 0, rt53_refresh_merged = 0;
  uint64_t rt53_refresh_deferred = 0, rt53_interp_verts = 0;
  uint64_t rt57_mat_coalesce_saved_px = 0;  // rt57 ms
  uint64_t rt57_mat_coalesce_calls = 0;
  uint64_t rt53_order_cross = 0, rt53_order_flush = 0;
  uint64_t rt53_order_kept = 0;
  int rt11_blend_c128_ok = -1;  // -1 sem sonda 0 falhou 1 ok
  uint64_t rt11_direct_zepoch = 0;   // epoch alias recusado
  uint64_t rt11_direct_nokey = 0, rt11_direct_empty = 0;
  uint64_t rt11_wrap_ranges = 0;     // ranges partidos no wrap
  // rt11b GPU%: latencia submit->fence (teto da ocupacao GPU;
  // inclui fila ociosa entre submit e espera). % = busy/wall
  // da sessao, calculado por quem le o log (2 amostras).
  uint64_t rt11_gpu_busy_us_est = 0, rt11_gpu_fence_n = 0;
  // rt12: direct psmflex/nofbw, fence ts invalido, feedback
  // snapshot disjunto aceito.
  uint64_t rt12_direct_psmflex = 0, rt12_direct_nofbw = 0;
  uint64_t rt12_fence_ts_invalid = 0, rt12_feedback_snapshot = 0;
  // rt12b: direct escolheu o epoch fresco por cima do exato
  // stale/velho que a busca exato-primeiro apresentaria.
  uint64_t rt12b_direct_fresh = 0;
  // rt12c: refuse+touch fundido, premul recusado (+alpha_reg),
  // dual recusado vs colateral, pixel da sonda estagio5 (1=clamp
  // out1.a, 2=clamp out0>1), direct outro-epoch materializado.
  uint64_t rt12c_refuse_touch = 0, rt12c_refuse_touch_pages = 0;
  uint64_t rt12c_premul_refused = 0, rt12c_premul_alpha_reg = 0;
  uint64_t rt12c_dual_refused_prims = 0;
  uint64_t rt12c_dual_collateral_prims = 0;
  uint32_t rt12c_blend_probe_px = 0xDEADBEEFu;
  uint32_t rt12c_blend_probe2_px = 0xDEADBEEFu;
  uint64_t rt12c_direct_other_mat = 0;
  uint64_t rt13_nokey_noepoch = 0, rt13_nokey_wrongkey = 0,
           rt13_nokey_wrongpsm = 0;
  // rt14 (log ssnl): atlas so protege pend (recent fora),
  // coalesce/falha do alloc_evict, barreira parcial com touch,
  // fence ja esperado pulado.
  uint64_t rt14_atlas_coalesce = 0;
  uint64_t rt14_atlas_fail_prot = 0, rt14_atlas_fail_nofit = 0;
  uint64_t rt14_barrier_partial = 0, rt14_barrier_pages = 0;
  uint64_t rt14_cross_full = 0;
  uint64_t rt14_fence_skip = 0;
  // rt15 (log dn1d): multi-eviction + flush-retry do atlas,
  // copia de textura/encode dentro do submit_us, barreira
  // parcial por razao (cpuprim/xfer/materialize-clut).
  uint64_t rt15_multi_victims = 0, rt15_multi_max = 0;
  uint64_t rt15_flush_retry = 0, rt15_tex_copy_us = 0;
  uint64_t rt15_barrier_reason[3] = {};
  // rt16 (log 57kd): atlas 2048x2048 c/ staging tex chunkado,
  // subtract exato por plano, feedback plano-consciente,
  // submit fatiado (strips/verts/encode; seed/texcopy ja tem).
  uint64_t rt16_tex_chunk_flush = 0;   // flush p/ caber staging
  uint64_t rt16_sub_exact_px = 0, rt16_sub_page_px = 0;
  uint64_t rt16_fb_plane_skip = 0;     // hit plano nao escrito
  uint64_t rt16_submit_strips_us = 0, rt16_submit_verts_us = 0;
  uint64_t rt16_submit_encode_us = 0;
  // Ultimo batch recusado por feedback (diagnostico proxima):
  uint64_t rt16_fb_refuse_fbp = 0, rt16_fb_refuse_tbp0 = 0;
  uint64_t rt16_fb_refuse_psm = 0;  // frame_psm | tex_psm<<8
  int64_t rt16_fb_refuse_bbox[4] = {};
  int64_t rt16_fb_refuse_crop[4] = {};
  // rt17 (log rhv4 + visao GPT medir/hipotese/delta/validar):
  // timers inclusivos por batch das fatias antes invisiveis
  // (~90ms/present fora do sink contabilizado). Aninhados:
  // add inclui flush/mat aninhados; refuse inclui mat; NAO
  // somar com submit_us/mat_us (dupla contagem declarada).
  uint64_t rt17_plan_us = 0, rt17_add_us = 0;
  uint64_t rt17_refuse_us = 0, rt17_barrier_us = 0;
  uint64_t rt17_direct_us = 0;
  uint64_t rt17_plan_n = 0, rt17_add_n = 0;
  // Histograma refuse_small por prims do batch (1,2-3,4-7,8+):
  // decide threshold com dado, nao chute (rhv4 185 prims/p).
  uint64_t rt17_small_hist[4] = {};
  // Censo p/ proximo delta: imagens distintas e variantes
  // (imagem+CLUT) vistas na sessao -- decide cache-por-imagem
  // vs paleta-no-shader sem chute.
  uint64_t rt17_img_distinct = 0, rt17_img_clut_distinct = 0;
  // rt18 (log q7yw): algebra de rects/barrier sem alocacao
  // redundante, memo sem duplicata, atlas vitima adjacente.
  // hit_sample_n: resident_hits virou amostra 1/64 (telemetria
  // pura fora do caminho quente); hash_words = palavras do
  // content-hash (footprint*2048) p/ atribuir o add restante.
  uint64_t rt18_barrier_fast_skip = 0, rt18_hit_sample_n = 0;
  uint64_t rt18_hash_words = 0, rt18_atlas_adj_victim = 0;
  // rt19 anti-flicker: retry atlas SEM protecao (ultimo
  // recurso; gate ~0), tamanho do frame-set protegido
  // (prev acumulado), gate cross-epoch (materializou outro /
  // subtraiu valid cruzado / px subtraidos).
  uint64_t rt19_retry_unprotected = 0, rt19_prev_texes = 0;
  uint64_t rt19_cross_mat = 0, rt19_cross_valid_sub = 0;
  uint64_t rt19_cross_sub_px = 0;
  // rt21: seed direct epoch nao-ativo valid-only sem promocao
  // a valid (gap px acumulado) e fallback de epoch oco.
  uint64_t rt21_seed_nopromote = 0, rt21_seed_gap_px = 0;
  uint64_t rt21_seed_fallback = 0;
  // rt21b: protecao atlas cortada por area, retry any-rank
  // (tentativas/ok) antes do desprotegido, materialize
  // subtraindo valid do outro epoch (n/px), batch vazio sem
  // dirty, seed forcado por run sem cobertura exata.
  uint64_t rt21b_prot_trim = 0, rt21b_retry_anyrank = 0;
  uint64_t rt21b_retry_anyrank_ok = 0, rt21b_mat_sub = 0;
  uint64_t rt21b_mat_sub_px = 0, rt21b_empty_batch = 0;
  uint64_t rt21b_seed_run = 0;
  // rt21c isolamento atlas (GPT): politica pre-rt21b de volta
  // (cap32/uniao/rank0); prot_trim/anyrank acima tem que ler
  // ZERO no log (prova do isolamento). Contadores novos:
  // alloc_fail = 1a alloc protegida falhou (foi p/ flush+
  // retry); retry_fail = retry protegido falhou (caiu no
  // desprotegido); reupload/reupload_kb = mesma chave subindo
  // sem invalidacao no meio (churn); tracker_resets = teto
  // do tracker estourou (subconta); prev_max = maior prev
  // (gate <=32). Direct accept/refuse = direct=/fallback e
  // skip_incomplete ja no log; evict = rt9_atlas_evict;
  // upload = tex_up; seed_run/seed_kb ja no log.
  uint64_t rt21c_alloc_fail = 0, rt21c_retry_fail = 0;
  uint64_t rt21c_reupload = 0, rt21c_reupload_kb = 0;
  uint64_t rt21c_tracker_resets = 0, rt21c_prev_max = 0;
  // rt22 (log yx0g + ordem do Joao: log completo): epoch
  // vazio recuperavel (direct seed integral da VRAM), atlas
  // 4096x2048 tentado c/ fallback, protecao aplicada no alloc
  // que falhou, hit/miss de textura, erros por codigo (anel).
  uint64_t rt22_empty_recovered = 0, rt22_seed_full_kb = 0;
  uint64_t rt22_atlas_big_ok = 0, rt22_atlas_big_fail = 0;
  uint64_t rt22_atlas_w = 0, rt22_atlas_h = 0;
  uint64_t rt22_protect_sum = 0, rt22_protect_max = 0;
  uint64_t rt22_protect_calls = 0;
  uint64_t rt22_pend_max = 0, rt22_tex_hit = 0, rt22_tex_miss = 0;
  uint64_t rt22_alloc_ok = 0, rt22_evict_px = 0;
  // rt23: held GPU do frame completo (snapshot na fase de
  // copia, apresentado na fase de desenho no lugar do RT
  // parcial). alloc_ok=0 = held indisponivel, Live antigo.
  uint64_t rt23_held_snapshots = 0, rt23_held_presents = 0;
  uint64_t rt23_held_copy_us = 0, rt23_held_alloc_ok = 0;
  uint64_t rt23_snap_skipped = 0;
  // rt24: travamento sepu + HUD dano no held. fence_timeouts
  // nomeia watchdog; snap/held wait ms/max; hud refresh =
  // strips CPU (HUD) semeadas VRAM->held no present held,
  // skipped = strip grande demais (cena, nao HUD).
  uint64_t rt24_fence_timeouts = 0;
  uint64_t rt24_snap_wait_us = 0, rt24_snap_wait_max_us = 0;
  uint64_t rt24_held_wait_us = 0, rt24_held_wait_max_us = 0;
  uint64_t rt24_hud_refresh = 0, rt24_hud_strips = 0;
  uint64_t rt24_hud_px = 0, rt24_hud_skipped = 0;
  uint64_t rt24_hud_strip_px_seen = 0;
  // rt24b: HUD desenhado na GPU (pend/valid novo desde o
  // snapshot) refrescado RT->held; skipped = valid novo
  // grande demais (cena parcial, nao HUD).
  uint64_t rt24b_hud_gpu_refresh = 0, rt24b_hud_gpu_rects = 0;
  uint64_t rt24b_hud_gpu_px = 0, rt24b_hud_gpu_skipped = 0;
  uint64_t rt24b_hud_gpu_px_seen = 0;
  // rt26 (log h5cb crash combate/HUD/cenario + plano de
  // prevencao pedido pelo Joao): assemble com custo, pin de
  // textura grande, contencao reset-cooldown/recusa CPU,
  // variante velha evictada, HUD redraw desde snapshot,
  // strip CPU so com escrita nova, bounds de copy contados.
  // Gates do proximo log: unprot=0, victim_hot=0, reupload e
  // tex_kb sem explosao, hudgpu seen/refresh>0 com HUD dano,
  // strip_skip_no_write>0 se gap sem escrita (sem recopy).
  uint64_t rt26_assemble_calls = 0, rt26_assemble_ok = 0;
  uint64_t rt26_assemble_victims = 0, rt26_hot_pinned = 0;
  uint64_t rt26_victim_hot = 0, rt26_victim_age_min = 0;
  uint64_t rt26_reset_defrag = 0, rt26_refuse_thrash = 0;
  uint64_t rt26_variant_evict = 0, rt26_variant_tracker_resets = 0;
  uint64_t rt26_hud_redraw_seen = 0, rt26_hud_redraw_skip = 0;
  uint64_t rt26_hud_cpu_skip_no_write = 0;
  uint64_t rt26_bounds_kill = 0, rt26_held_epoch_mismatch = 0;
  // rt27 (log w1g6 direct30/30 stale0 mas HUD meio piscando,
  // cenario preto volta, hudgpu0/skip119, pacing 83-88ms,
  // crash silencioso 73,3s): refresh HUD so rect pequeno
  // (cena contada fora do lote), skip com motivo nomeado,
  // snapshot preto rejeitado por amostra nz do staging,
  // readback parcial clipado as paginas tocadas (rb/merge).
  // Gates: hudgpu refresh>0 e skip motivos somam o skip;
  // snap_black_reject nomeia preto; mat_clip_saved_kb>0 e
  // rb_kb/janela cai vs rt26 mesmo clock/cena.
  uint64_t rt27_hud_scene_px = 0, rt27_hud_scene_rects = 0;
  uint64_t rt27_hud_skip_overflow = 0, rt27_hud_skip_px = 0;
  uint64_t rt27_hud_skip_rects = 0, rt27_hud_skip_scene = 0;
  uint64_t rt27_snap_black_reject = 0, rt27_snap_nz_last = 0;
  uint64_t rt27_snap_sampled_last = 0;
  uint64_t rt27_mat_clip_saved_px = 0, rt27_mat_clip_rects = 0;
  uint64_t rt27_mat_partial_calls = 0;
  // rt28 (log 390v hudrefresh0/ovf161, epochmis2 cumulativo,
  // stale1-13, mat3,1x, crash sem stall): acumulador HUD
  // priorizado + fatia, epochmis por motivo, clip worth.
  uint64_t rt28_hud_dropped = 0, rt28_hud_evicted = 0;
  uint64_t rt28_hud_slice = 0, rt28_hud_deferred = 0;
  uint64_t rt28_epochmis_seq = 0, rt28_epochmis_key = 0;
  uint64_t rt28_epochmis_invalid = 0;
  uint64_t rt28_mat_clip = 0, rt28_mat_full = 0;
  uint64_t rt28_mat_clip_px = 0, rt28_mat_total_px = 0;
  uint64_t rt28_snap_partial_reject = 0;
  // rt32: present snapblack mostrou held (nao o RT preto)
  // ou Live (chave divergente/teto de 6 seguidos).
  uint64_t rt32_snapblack_held = 0, rt32_snapblack_live = 0;
  uint64_t rt36_snap_held_view = 0, rt36_snap_live_view = 0;
  uint64_t rt37_mat_before_direct = 0, rt37_mat_fail = 0;
  uint64_t rt28_snap_cell_min_pct = 100;
  // rt28b (bloqueio GPT rt28): skip do refresh descartava
  // hud_deferred no clear. Acumulador so consumido apos
  // aplicacao confirmada; skip/falha/fallback retem contado,
  // descarte legitimo (epochmis/sink morto) nomeado.
  uint64_t rt28b_hud_retained_skip = 0;
  uint64_t rt28b_hud_retained_fail = 0;
  uint64_t rt28b_hud_restored = 0;
  uint64_t rt28b_hud_consumed_refresh = 0;
  uint64_t rt28b_hud_consumed_snapshot = 0;
  uint64_t rt28b_hud_discard_epochmis = 0;
  uint64_t rt28b_hud_discard_kill = 0;
  // rt29 (log dg6p rt28b, degradacao tardia): decode so
  // sob demanda (residente subido nao decodifica), veto
  // de vitima quente no alloc/multi (contencao rt26 volta
  // a disparar), HUD coalescido na coleta com despejo por
  // classe (classe0 vida/especial nunca cai sem nome).
  uint64_t rt29_dec_skip_resident = 0;
  uint64_t rt29_hot_blocked = 0;
  uint64_t rt29_hud_drop_class[3] = {};
  uint64_t rt29_hud_coalesced = 0;
  // rt69 Frente A autoridade unica: HUD refresh sobre held
  // bloqueado (por ausencia), full materialize teto por motivo
  // (cpuprim/xfer/materialize/flagoff sem touch), held repeat.
  uint64_t rt69_hud_refresh_blocked = 0;
  uint64_t rt69_full_mat_ceiling[4] = {};
  uint64_t rt69_held_presents = 0;
  // rt70 hazard da barreira (log fl7e matpartial med1086/
  // janela): mats por leitura que cruza dirty (hazard real)
  // x escrita sem leitura (alvo zero) x escrita exata que
  // subtraiu sem readback, por razao cpuprim/xfer/materialize;
  // kind do touch que materializou (enum GpuRt68WriteKind).
  uint64_t rt70_read_mat[3] = {};
  uint64_t rt70_writeonly_mat[3] = {};
  uint64_t rt70_write_exact_sub[3] = {};
  uint64_t rt70_mat_kind[7] = {};
  // rt73 frente A (log 6qiw): matpartial por chamador/motivo
  // (soma == rt27_mat_partial_calls, gate confere), feedback
  // por classe de hit + desfecho do decode (residente = mat
  // sem consumidor provado), exact-disjoint pulado, motivo
  // do prepare_fail + bootstrap seed VRAM da troca de chave.
  uint64_t rt73_matpartial_cause[gs::kRt73MatPartialCauses] = {};
  uint64_t rt73_cross_full_cause[gs::kRt73MatPartialCauses] = {};
  uint64_t rt73_fb_mat_hit[3] = {};  // NoHit/Snapshot/PlaneSkip
  uint64_t rt73_fb_exact_disjoint_skip = 0;
  uint64_t rt73_fb_mat_resident_skip = 0;  // mat + decode pulado
  uint64_t rt73_fb_mat_decode = 0;         // mat + decode/cache
  uint64_t rt73_prepfail_reason[gs::kRt73PrepareFails] = {};
  uint64_t rt73_boot_seed = 0;       // bootstrap epoch semeado
  uint64_t rt73_boot_seed_kb = 0;
  uint64_t rt73_boot_matall = 0;     // dirty mergeado antes
  // rt74 frente A (log 1qd2): contencao atlas/exact/feedback.
  uint64_t rt74_tier3_ok = 0, rt74_tier3_fail = 0;
  uint64_t rt74_hot_evict = 0;       // vitima quente tier final
  uint64_t rt74_refuse_cache_hit = 0;
  uint64_t rt74_variant_evict = 0;   // variante velha sem pin
  uint64_t rt74_fb_zskip = 0;        // feedback dois planos
  uint64_t rt74_barrier_read_skip = 0;
  uint64_t rt74_fb_trim = 0;         // planner valid trim
  // rt75 frente A (log 4csu): sprite dual CPU, varevict
  // protegido por draw pendente, shelf materializada.
  uint64_t rt75_sprite_exact_refused = 0;  // defesa sink
  uint64_t rt75_varev_blocked_pend = 0;
  uint64_t rt75_shelf_mat_px = 0, rt75_shelf_mat_calls = 0;
  // rt76 SO telemetria (log dwyc): coerencia fina separada
  // de barreira GPU. barrier_skips antigo = skip_disjoint+
  // skip_writeonly+skip_read_disjoint (conferir no log).
  uint64_t rt76_barrier_calls = 0, rt76_barrier_touch = 0;
  uint64_t rt76_barrier_no_touch = 0, rt76_barrier_not_real = 0;
  uint64_t rt76_skip_disjoint = 0, rt76_skip_writeonly = 0;
  uint64_t rt76_skip_read_disjoint = 0;
  uint64_t rt76_mat_partial_calls = 0, rt76_mat_full_calls = 0;
  uint64_t rt76_mat_partial_pages = 0;
  uint64_t rt76_mat_full_reason[4] = {};  // cpu/xfer/mat/outro
  // Readback dividido (folhas; readback_us antigo inclusivo
  // = encode+submit+fence_wait+copy+residuo, sem merge).
  uint64_t rt76_rb_encode_us = 0, rt76_rb_submit_us = 0;
  uint64_t rt76_rb_fence_wait_us = 0, rt76_rb_copy_us = 0;
  uint64_t rt76_rb_chunks = 0, rt76_merge_calls = 0;
  uint64_t rt76_merge_max_us = 0, rt76_rb_max_us = 0;
  uint64_t rt76_fence_wait_n = 0, rt76_fence_wait_max_us = 0;
  int rt73_last_prepfail = 0;        // Rt73PrepareFail
  uint32_t rt73_last_prepfail_fbp = 0, rt73_last_prepfail_psm = 0;
  bool ready = false, dead = false;
  int bringup = 0;  // 1 fence 2 clear 3 draw+textura (upload/fence/bind/quad)
};

class Deko3dSink final : public gs::GpuDrawSink {
 public:
  struct Config {
    // Flags do device criado pelo present (defaults deko3d).
    bool origin_upper_left = true;
    // Watchdog pos-travamento: fence tem 100ms p/ sinalizar;
    // estourou = sink morto contado, replay CPU, present intacto.
    // (Era 2s no xull, depois 250ms; draw sadio e <16ms.)
    int64_t fence_timeout_ns = 100000000ll;
    // true: cria DkQueue propria no device (isolamento do
    // present); falha de criacao = init false, tiers OFF, CPU.
    // false: usa a queue do ctor sob submit_mutex (legado).
    bool own_queue = false;  // log 8tkg: fila propria faultou no clear
    // true: device+queue PROPRIOS (log z721: copy pendurado na
    // fila do present envenenou presents atras dele, tela preta
    // com tiers OFF). Fault aqui morre neste device; present
    // intacto. Ctor device/queue/mutex ignorados.
    bool own_device = false;
    // Fence timeout/queue error: so notificacao p/ log. NUNCA
    // declarar a fila do present morta a partir daqui.
    std::function<void(const char*)> on_dead;
  };

  // vram: autoridade unica (merge escreve nela). queue: fila do
  // present (so usada com own_queue=false). submit_mutex: mutex
  // de submit da fila compartilhada, ou nullptr com fila propria.
  Deko3dSink(DkDevice device, DkQueue queue, gs::Vram& vram,
             std::mutex* submit_mutex = nullptr,
             Config config = Config{true, 100000000ll, false, false, {}});
  ~Deko3dSink() override;
  Deko3dSink(const Deko3dSink&) = delete;
  Deko3dSink& operator=(const Deko3dSink&) = delete;

  // Aloca RT/textura/staging/shaders. false = sink nao pronto:
  // submit recusa NotReady contado e o core segue CPU. Chamar
  // uma vez, fora do caminho quente.
  bool init();
  const char* last_error() const;
  bool ready() const;
  const Deko3dSinkStats& stats() const;
  // Linha de log GS-GPU-SINK (telemetria separada submit/wait).
  int format_stats(char* buf, int size) const override;
  // rt22: janela agregada legivel (delta vs chamada anterior
  // + cumulativo + estado + ultimos erros). Chamado a cada 30
  // presents pelo backend; muta so o snapshot da janela.
  int format_window(char* buf, int size,
                    uint64_t presents_total) override;

  // GpuDrawSink legado: sincrono, materializa e invalida epoch.
  bool submit(const gs::GpuTriBatch& batch) override;
  // RT residente: agrega; barreira real materializa (e invalida
  // salvo Materialize). Core TEM que chamar barrier() mesmo com
  // batch pendente vazio p/ isto ser seguro (integracao gs_core).
  bool submit_reason(const gs::GpuTriBatch& batch,
                     gs::GpuFlushReason reason) override;
  void note_rt47b_blend_replay(bool ok) override;
  int last_prepare_fail_reason() const override;
  bool barrier(gs::GpuFlushReason reason) override;
  void set_barrier_touch(
      const std::vector<std::pair<uint32_t, uint32_t>>& ranges) override;
  void set_barrier_touch2(
      const std::vector<std::pair<uint32_t, uint32_t>>& write_ranges,
      const std::vector<std::pair<uint32_t, uint32_t>>& read_ranges)
      override;
  void set_barrier_touch3(
      const std::vector<std::pair<uint32_t, uint32_t>>& write_ranges,
      const std::vector<std::pair<uint32_t, uint32_t>>& read_ranges,
      const std::vector<gs::GpuWriteRect>& write_rects) override;
  void set_barrier_touch4(
      const std::vector<std::pair<uint32_t, uint32_t>>& write_ranges,
      const std::vector<std::pair<uint32_t, uint32_t>>& read_ranges,
      const std::vector<gs::GpuWriteRect>& write_rects,
      const std::vector<gs::GpuWriteRect>& read_rects,
      gs::GpuRt68WriteKind kind, bool write_exact,
      bool read_rects_complete) override;
  bool direct_present_prepare2(uint32_t fbp, uint32_t fbw,
                               uint32_t psm, int w, int h,
                               void* view_out) override;
  bool direct_present_prepare3(uint32_t fbp, uint32_t fbw,
                               uint32_t psm, int w, int h,
                               void* view_out,
                               gs::GpuDirectPresentMode mode)
      override;
  bool direct_present_prepare4(uint32_t fbp, uint32_t fbw,
                               uint32_t psm, int w, int h,
                               void* view_out,
                               gs::GpuDirectPresentMode mode,
                               bool* snapshot_valid_out) override;
  bool direct_present_prepare5(uint32_t fbp, uint32_t fbw,
                               uint32_t psm, int w, int h,
                               void* view_out,
                               gs::GpuDirectPresentMode mode,
                               int* snap_state_out) override;
  bool resident_dirty() const override;
  bool resident_valid() const override;
  bool resident_overlaps(uint32_t lo, uint32_t hi) const override;
  int dual_c128_ok() const override;
  int blend_exact_ok() const override;
  bool direct_present_prepare(uint32_t fbp, uint32_t fbw, int w, int h,
                              void* view_out) override;
  // Plano estendido legado sincrono (texturizado/blend/fog/
  // sprite). clut = cache do core ja carregado (obrigatorio p/
  // textura indexada).
  bool submit_plan(const gs::GpuDrawPlan& plan,
                   const gs::Clut* clut = nullptr);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Prova isolada (Victor 23/12/2026: "pq nao testa assim
// primeiro?"): draw minimo em target proprio 64x64 na fila do
// present sob mutex, flush+fence timeout por estagio
// (1 fence vazio, 2 clear+readback, 3 draw+readback verificado).
// NAO toca VRAM, NAO instala sink, NAO liga tier: jogo segue
// CPU/present normal depois. Log por estagio via callback
// (se travar, o ultimo estagio logado nomeia o culpado).
// Retorna estagios provados (0..3); log final em buf.
int run_isolated_gpu_bringup(DkDevice device, DkQueue queue,
                             std::mutex* submit_mutex,
                             const std::function<void(const char*)>& log,
                             char* buf, int buf_size);

}  // namespace ur::platform
