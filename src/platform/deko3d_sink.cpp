// src/platform/deko3d_sink.cpp -- ver deko3d_sink.hpp.
#include "platform/deko3d_sink.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <unordered_set>
#include "gs/psm_sink.hpp"
#include "gs/rt_authority.hpp"
#include "gs/telemetria_rt76.hpp"
#include "gs/swizzle.hpp"
#include "platform/deko3d_sink_shaders.hpp"

namespace ur::platform {
namespace {

using namespace ur::gs;
using Clock = std::chrono::steady_clock;

struct Rt17Timer {
  uint64_t* dst; Clock::time_point t0;
  explicit Rt17Timer(uint64_t* d) : dst(d), t0(Clock::now()) {}
  ~Rt17Timer() {
    *dst += uint64_t(std::chrono::duration_cast<
                     std::chrono::microseconds>(Clock::now() - t0)
                         .count());
  }
};
// rt76: barreiras GPU reais emitidas (dkCmdBufBarrier) e
// submits da fila do sink, contados na chamada. Inclui o
// bringup isolado (mesma TU); present conta a parte dele.
std::atomic<uint64_t> g_rt76_dk_full{0}, g_rt76_dk_frag{0};
std::atomic<uint64_t> g_rt76_dk_submit{0};
void rt76_dk_barrier(DkCmdBuf cb, DkBarrier type,
                     uint32_t flags) {
  if (type == DkBarrier_Fragments)
    g_rt76_dk_frag.fetch_add(1, std::memory_order_relaxed);
  else
    g_rt76_dk_full.fetch_add(1, std::memory_order_relaxed);
  dkCmdBufBarrier(cb, type, flags);
}
void rt76_dk_submit(DkQueue q, DkCmdList list) {
  g_rt76_dk_submit.fetch_add(1, std::memory_order_relaxed);
  dkQueueSubmitCommands(q, list);
}
uint64_t us_since(Clock::time_point t0) {
  return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                      Clock::now() - t0)
                      .count());
}
constexpr uint32_t align_up(uint32_t v, uint32_t a) {
  return (v + a - 1) & ~(a - 1);
}

// Layout do staging por slot (CpuUncached|GpuCached). Seed e
// readback compartilham o buffer: comandos na fila sao ordenados
// (copy in -> draw -> copy out), reuso intra-submit e seguro.
constexpr uint32_t kVertexBytes =
    uint32_t(kGpuPlanMaxTris) * 3 * 28;  // stride 28 (ver Vertex)
// Agregado: ate kAggMaxSegs draws num submit, uniform por draw
// em stride 256 (alinhamento UBO Tegra).
constexpr uint32_t kAggMaxSegs = 32;  // rt10 (era 64)
constexpr uint32_t kUniformBytes = kAggMaxSegs * 256;
constexpr uint32_t kRegionBytes = kGpuRtMaxW * kGpuRtMaxH * 4;
// rt16: atlas 2048x2048 (16MiB imagem), mas staging tex fica
// no teto rt15 (2048x1024x4=8MiB/slot): upload do pend e
// chunkado com flush no add_plan (crop max 4MiB cabe sozinho).
// Sem isso staging cresceria +8MiB x3 slots = +24MiB a toa:
// soma de uploads de um pend raramente passa de poucos crops.
constexpr uint32_t kTexBytes = 2048u * 1024u * 4;
constexpr uint32_t kOffVertex = 0;
constexpr uint32_t kOffUniform = align_up(kOffVertex + kVertexBytes, 256);
constexpr uint32_t kOffColor = align_up(kOffUniform + kUniformBytes, 256);
constexpr uint32_t kOffDepth = align_up(kOffColor + kRegionBytes, 256);
constexpr uint32_t kOffTex = align_up(kOffDepth + kRegionBytes, 256);
constexpr uint32_t kStagingBytes = align_up(kOffTex + kTexBytes, 0x1000);
// rt10: 64KB sem guarda era o suspeito n.1 do crash kgtk
// (flush a 52 segs/submit + strips/tex copies sem teto de
// contagem; combate fragmenta dirty/valid e a contagem de
// comandos explode). Slot 256KB + tetos de contagem em
// materialize/direct/flush (chunk por rects, segs 32).
constexpr uint32_t kCmdSlotBytes = 256 * 1024;
constexpr size_t kChunkMaxRects = 128;
constexpr size_t kRectListMax = 256;  // dirty/valid por epoch

struct Vertex {
  float x, y;
  uint32_t rgba;
  float z01, u, v, fog;
};
static_assert(sizeof(Vertex) == 28, "stride do vertice do sink");

struct Params {
  float transform[4];
  float tex[4];
  uint32_t state[4];
  float pad[4];        // atest, clamp_v, crop_x, crop_y
  int32_t spr_u[4];    // acc, step, lo, hi (sprite exato rt7)
  int32_t spr_v0[4];   // v0, q0, r0, q
  int32_t spr_v1[4];   // r, fh, lo, hi
  int32_t spr_org[4];  // x0, y0, exact, 0
};
static_assert(sizeof(Params) == 128, "uniform std140 do sink");

bool make_image(DkDevice device, DkImageFormat format, uint32_t w,
                uint32_t h, uint32_t flags, DkMemBlock& mem,
                DkImage& image) {
  DkImageLayoutMaker maker;
  dkImageLayoutMakerDefaults(&maker, device);
  maker.flags = flags;
  maker.format = format;
  maker.dimensions[0] = w;
  maker.dimensions[1] = h;
  DkImageLayout layout;
  dkImageLayoutInitialize(&layout, &maker);
  const uint32_t size = align_up(uint32_t(dkImageLayoutGetSize(&layout)),
                                 dkImageLayoutGetAlignment(&layout));
  DkMemBlockMaker mem_maker;
  dkMemBlockMakerDefaults(&mem_maker, device,
                          align_up(size, DK_MEMBLOCK_ALIGNMENT));
  mem_maker.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
  mem = dkMemBlockCreate(&mem_maker);
  if (!mem) return false;
  dkImageInitialize(&image, &layout, mem, 0);
  return true;
}

DkMemBlock make_mem(DkDevice device, uint32_t size, uint32_t flags) {
  DkMemBlockMaker maker;
  dkMemBlockMakerDefaults(&maker, device,
                          align_up(size, DK_MEMBLOCK_ALIGNMENT));
  maker.flags = flags;
  return dkMemBlockCreate(&maker);
}

}  // namespace

struct Deko3dSink::Impl {
  DkDevice device;
  DkQueue queue;
  Vram& vram;
  std::mutex* submit_mutex;
  Config config;
  Deko3dSinkStats stats;
  const char* error = "not initialized";
  uint64_t seq = 0;

  // rt8: 2 epochs residentes (cena CT32 + copy/HUD CT16S
  // alternam sem materializar a cada troca de chave).
  DkMemBlock rt_color_mem[2] = {}, rt_depth_mem[2] = {};
  // rt23: held GPU (frame completo) + validade/dims do snapshot.
  DkMemBlock held_mem = nullptr;
  DkImage held_image{};
  bool held_valid = false;
  bool rt68_snap_copyimage_ok = false;  // rt68 D provado init
  uint32_t held_fbp = 0, held_fbw = 0, held_psm = 0;  // rt23b
  int held_w = 0, held_h = 0;
  // rt24b: valid do epoch no instante do snapshot; valid
  // novo depois dele (HUD GPU no pend) refresca o held.
  std::vector<GpuRect> held_snap_valid_rects;
  // rt26: identidade do snapshot (epoch + seq) e redraw /
  // escrita CPU DESDE o snapshot. Sem isto o refresh GPU era
  // cego (valid fullscreen) e o strip CPU recopiava gap sem
  // escrita nova sobre o held (HUD/cenario em partes).
  int held_epoch_i = -1;
  uint64_t held_snap_draw_seq = 0;
  GpuHudRedrawAccum held_redraw;  // rt28b priorizado cap128
  bool held_redraw_overflow = false;  // legado: nunca mata lote
  std::vector<GpuRect> held_cpu_dirty_rects;
  bool held_cpu_dirty_overflow = false;
  uint64_t cpu_subtract_seq = 0;
  uint64_t held_cpu_seq_refreshed = 0;
  // rt27: amostra nz do ultimo snapshot aceito (anti-preto).
  uint64_t held_snap_nz = 0, held_snap_sampled = 0;
  // rt28b preto parcial: nz por celula 4x4 do ultimo
  // snapshot aceito (tela preta com snapblack_win=0).
  uint64_t held_snap_cell_nz[16] = {};
  uint64_t held_snap_cell_sampled[16] = {};
  // rt32: snapblack seguidos mostrando held desde o ultimo
  // snapshot aceito (teto kGpuSnapblackHeldMaxStreak).
  int snapblack_held_streak = 0;
  // rt28b: unico clear via settle nomeado (SinkDead);
  // devolve rects descartados p/ contador do chamador.
  uint64_t held_clear_tracking() {
    held_epoch_i = -1;
    held_snap_draw_seq = 0;
    const uint64_t discarded = gpu_hud_accum_settle(
        held_redraw, GpuHudRefreshOutcome::SinkDead, {})
        .discarded;
    held_redraw_overflow = false;
    held_cpu_dirty_rects.clear();
    held_cpu_dirty_overflow = false;
    held_snap_valid_rects.clear();
    snapblack_held_streak = 0;
    return discarded;
  }
  DkMemBlock tex_mem = nullptr, desc_mem = nullptr;
  // rt68 feedback blend exato: copia GPU da regiao do RT.
  DkMemBlock feedback_mem = nullptr;
  DkImage feedback_image{};
  bool feedback_ok = false;
  DkMemBlock code_mem = nullptr, cmd_mem = nullptr;
  DkMemBlock staging[3] = {};
  DkImage rt_color_[2]{}, rt_depth_[2]{}, tex_image{};
  int epochs_ = 1;   // 2 se o 2o RT alocou
  int active_ = 0;   // slot do agregado pendente
  DkShader vsh{}, fsh{}, fsh_single{};
  DkCmdBuf cmdbuf = nullptr;
  DkFence fences[3]{};
  bool fence_used[3] = {};
  Clock::time_point fence_ts[3]{};  // rt11b GPU% estimativa
  bool fence_ts_valid[3] = {};  // rt12: so slot sinalizado conta
  bool own_queue_created = false;  // queue e nossa: destruir no fim
  bool own_device_created = false;

  // --- RT residente + batch agregado + readback diferido ---
  // pend_*: batches aceitos ainda nao submetidos a GPU (um so
  // submit agregado no flush: caps de tris/segmentos, troca de
  // textura, barreira real ou troca de chave). rt: epoch/regioes
  // (gpu_draw.hpp). dirty_*: aceito e ainda nao materializado
  // (pend + ja submetido); e o que se perde se o fence morrer.
  struct Seg {
    Params params{};
    uint32_t vtx_first = 0, vtx_count = 0;
    GpuRect region{};                 // scissor do draw
    std::vector<GpuRect> subrects;    // bboxes tris: seed/dirty
    std::vector<GpuRect> cover;  // rt71 bboxes tris n scissor:
                                 // dst lido pelo exact/feedback
    bool abe = false, use_z = false, zwrite = false, dual = false;
    bool blend_exact = false;  // rt68 feedback shader
    uint32_t color_mask = 0xFu;  // FBMSK byte-mask / dual-pass
    uint64_t tex_key = 0;
    bool seed_color = true, seed_depth = false;
    bool depth_ensured = false;  // RT depth == VRAM nos subrects
    GpuBlendState blend{};
    uint32_t zfunc = 1;
    bool depth_bias = false;  // rt52 GEQUAL real
  };
  GpuResidentState rt_[2];
  std::vector<Vertex> pend_verts;
  std::vector<Seg> pend_segs;
  uint64_t pend_tris = 0;
  uint64_t dirty_batches_[2] = {}, dirty_tris_[2] = {};
  uint64_t dirty_batches_total() const {
    return dirty_batches_[0] + dirty_batches_[1];
  }
  // Textura do agregado (uma por submit; troca forca flush) e
  // cache de decode/upload entre flushes. Cache invalida em
  // barreira CpuPrim/Xfer/FlagOff e no caminho legado: conteudo
  // da VRAM pode ter mudado sem o sink ver. Feedback FB->tex e
  // recusado pelo classifier, entao decode com RT dirty e seguro.
  // Atlas multi-textura do agregado (rt8): pend_texes = chaves
  // usadas pelo pend; slot residente no atlas nao re-sobe.
  GpuTexAtlas atlas;
  std::vector<uint64_t> pend_texes;
  // rt19 furo 2: frame-set acumulado (uniao dos flushes
  // recentes, teto FIFO 128) -- rt18 sobrescrevia a cada
  // flush e so o ultimo agregado ficava protegido; textura
  // quente do frame A/B caia no alloc single e re-subia no
  // present seguinte (piscando). 1a alocacao protege
  // pend u prev; retry idem; sem protecao so ultimo recurso
  // contado (rt19_retry_unprotected).
  std::vector<uint64_t> prev_texes;
  // rt26: pin de textura grande recente + teto de variantes
  // + cooldown do reset defrag (contencao anti-thrash).
  GpuTexHotSet hot_texes;
  GpuTexVariantTracker variant_tracker;
  uint64_t atlas_last_reset_seq = 0;
  bool atlas_reset_seen = false;
  GpuAtlasRefuseCache atlas_refuse_cache;  // rt74 anel 64
  // rt21c: churn do atlas (reupload sem invalidacao).
  GpuTexUploadTracker tex_upload_tracker;
  // rt14: protecao de evict = SO pend_texes. A protecao dos 3
  // flushes recentes (rt11) protegia o working set inteiro
  // (43 chaves > 38 uploads/present no ssnl): alloc_evict
  // falhava e o reset destruia inclusive os protegidos
  // (resets=689). Nao e necessaria p/ correcao: copies e draws
  // vao na MESMA fila em ordem (o proprio reset ja sobrescrevia
  // o atlas no submit seguinte sem esperar fence), e o present
  // nunca amostra tex_image. So o pend precisa: coordenadas do
  // slot ja gravadas nos Params e draw ainda nao submetido.
  // Se um dia outra fila amostrar tex_image, rever isto.
  // rt11 cronologia: seq da ultima escrita dirty por epoch
  // (zera no materialize: ordem de merge). last_draw_seq_ e a
  // mesma seq SEM zerar no materialize: frescor do direct
  // rt12b (epoch materializado segue sendo o conteudo novo).
  uint64_t dirty_seq_[2] = {};
  uint64_t last_draw_seq_[2] = {};
  // rt22: epoch materializou keep apos desenhar (VRAM
  // autoridade); valid esvaziado depois = recuperavel.
  bool empty_recoverable_[2] = {};
  GpuErrorRing error_ring;  // rt22 ultimos erros (codigo)
  // rt22 snapshot da janela de log (format_window).
  struct WinSnap {
    uint64_t presents = 0, wall_us = 0;
    uint64_t submits = 0, tris = 0, batches = 0, segs = 0;
    uint64_t seed_kb = 0, rb_kb = 0, tex_kb = 0;
    uint64_t direct = 0, direct_fb = 0, mat = 0;
    uint64_t tex_up = 0, reupload = 0, reupload_kb = 0;
    uint64_t evict = 0, alloc_fail = 0, retry_fail = 0;
    uint64_t unprot = 0, resets = 0, tex_hit = 0, tex_miss = 0;
    uint64_t wait_us = 0, busy_us = 0, submit_us = 0;
    uint64_t rt26_assemble = 0, rt26_assemble_ok = 0;
    uint64_t rt26_reset = 0, rt26_refuse = 0;
    uint64_t rt26_variant = 0, rt26_victim_hot = 0;
    uint64_t rt26_hud_seen = 0, rt26_hud_skip = 0;
    uint64_t rt26_cpu_skip = 0;
    uint64_t rt27_hud_refresh = 0, rt27_snap_black = 0;
    uint64_t rt27_clip_saved_px = 0, rt27_mat_partial = 0;
    uint64_t rt28_hud_dropped = 0, rt28_hud_slice = 0;
    uint64_t rt28_hud_deferred = 0, rt28_epochmis_seq = 0;
    uint64_t rt28_epochmis_key = 0, rt28_epochmis_inv = 0;
    uint64_t rt28_mat_clip = 0, rt28_mat_full = 0;
    uint64_t rt28_snap_partial = 0;
    uint64_t rt28b_retain_skip = 0, rt28b_retain_fail = 0;
    uint64_t rt28b_restored = 0, rt28b_discard_epochmis = 0;
    uint64_t rt28b_consume_snap = 0, rt28b_discard_kill = 0;
    uint64_t rt29_dec_skip = 0, rt29_hot_blocked = 0;
    uint64_t rt29_tex_dec = 0, rt29_hud_coalesced = 0;
    uint64_t rt29_hud_drop0 = 0, rt29_hud_drop1 = 0;
    uint64_t rt29_hud_drop2 = 0;
    uint64_t rt32_snap_held = 0, rt32_snap_live = 0;
    uint64_t rt47b_refused = 0, rt47b_segs = 0;
    uint64_t rt47b_replay_ok = 0, rt47b_replay_fail = 0;
    uint64_t rt47b_drawn = 0;
    uint64_t rt63_blend_gpu = 0;
    uint64_t rt68_exact = 0, rt68_copy_kb = 0;
    uint64_t rt71_copies = 0, rt71_skip = 0, rt71_alias = 0;
    uint64_t rt71_snap = 0;
    uint64_t rt72_foot = 0;
    uint64_t rt73_cause[gs::kRt73MatPartialCauses] = {};
    uint64_t rt73_fb_hit[3] = {};
    uint64_t rt73_fb_skip = 0, rt73_fb_res = 0, rt73_fb_dec = 0;
    uint64_t rt73_prep[gs::kRt73PrepareFails] = {};
    uint64_t rt73_boot = 0, rt73_boot_kb = 0;
    uint64_t rt74_tier3_ok = 0, rt74_tier3_fail = 0;
    uint64_t rt74_hot = 0, rt74_cache = 0, rt74_var = 0;
    uint64_t rt74_zskip = 0, rt74_readskip = 0, rt74_trim = 0;
    uint64_t rt75_spr_ref = 0, rt75_varev_blk = 0;
    uint64_t rt75_shelf_px = 0, rt75_shelf_calls = 0;
    uint64_t rt76_barrier_calls = 0, rt76_touch = 0;
    uint64_t rt76_no_touch = 0, rt76_not_real = 0;
    uint64_t rt76_skip_d = 0, rt76_skip_wo = 0;
    uint64_t rt76_skip_rd = 0, rt76_mat_p = 0;
    uint64_t rt76_mat_f = 0, rt76_dk_full = 0;
    uint64_t rt76_dk_frag = 0, rt76_dk_submit = 0;
    uint64_t rt68_wo = 0, rt68_wo_px = 0, rt68_wo_fb = 0;
    uint64_t rt68_wo_skip = 0, rt68_wo_flush = 0;
    uint64_t rt68_clip_full = 0;
    uint64_t rt68_clip = 0, rt68_clip_fb = 0, rt68_clip_px = 0;
    uint64_t rt68_seed_skip = 0, rt68_seed_dst = 0;
    uint64_t rt68_seed_gap = 0, rt68_snap_ci = 0;
    uint64_t rt68_snap_kb = 0;
    uint64_t rt68_ref_class[5] = {};
    uint64_t rt48_cross = 0, rt48_flush = 0, rt48_kept = 0;
    uint64_t rt49_fixed = 0, rt49_test = 0, rt49_write = 0;
    uint64_t rt52_gequal = 0, rt52_bias = 0;
    uint64_t rt53_fill = 0, rt53_atest_seen = 0;
    uint64_t rt53_atest_refused = 0, rt53_atlas = 0;
    uint64_t rt53_seed = 0, rt53_ref_merged = 0;
    uint64_t rt53_ref_deferred = 0, rt53_interp = 0;
    uint64_t rt53_ord_cross = 0, rt53_ord_flush = 0;
    uint64_t rt53_ord_kept = 0;
    uint64_t rt57_coal_saved = 0, rt57_coal_calls = 0;
    uint64_t seed_us = 0, rb_us = 0, merge_us = 0;
    uint64_t tex_copy_us = 0;
    uint64_t refusals[gs::kGpuSinkRefusals] = {};
    uint64_t refusal_prims[gs::kGpuSinkRefusals] = {};
    bool valid = false;
  } win_snap;
  uint64_t win_start_us = 0;  // steady_clock epoch us
  uint64_t draw_seq_ = 0;
  bool pend_has_tex(uint64_t k) const {
    for (uint64_t x : pend_texes) if (x == k) return true;
    return false;
  }
  // Cache LRU de decode (8): texturas alternadas A/B/A nao
  // redecodificam a cada troca de segmento (decode CPU de
  // 128x128 indexado custa mais que o upload). Invalida inteiro
  // em barreira que escreve VRAM (CpuPrim/Xfer/FlagOff/recusa).
  struct TexEntry {
    uint64_t key = 0;
    std::vector<uint32_t> pixels;
    int w = 0, h = 0;  // dims do crop (upload), nao do slot
    uint64_t last_use = 0;
  };
  std::vector<TexEntry> tex_cache;
  std::unordered_set<uint64_t> rt17_img_keys, rt17_img_clut_keys;
  size_t tex_cache_px = 0;  // soma pixels (teto de bytes rt14)
  uint64_t tex_clock = 0;
  uint64_t tex_cache_hits = 0;
  // Memo da chave de textura (rt9): rt8 invalidava por geracao
  // global -- todo materialize/subtract bumpava a gen e o memo
  // nunca acertava (log tf5o rt8_hash=1/45829). Agora cada memo
  // guarda o footprint exato e so cai se uma escrita registrada
  // (merge/subtract) cruzar essas paginas depois dele.
  uint64_t vram_write_gen = 1;
  struct TexKeyMemo {
    uint64_t params = 0, full = 0, gen = 0;
    std::vector<uint32_t> pages;  // footprint exato ordenado
  };
  std::vector<TexKeyMemo> tex_key_memo;
  // Gen da ultima escrita por pagina VRAM (512 paginas de
  // 8KiB; alias modulo = falso invalido, nunca hit velho).
  uint64_t page_write_gen[512] = {};
  void note_write_ranges(
      const std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
    if (ranges.empty()) return;
    ++vram_write_gen;
    for (const auto& r : ranges) {
      if (r.second <= r.first) continue;
      const uint32_t n = std::min<uint32_t>(r.second - r.first, 512u);
      for (uint32_t i = 0; i < n; ++i)
        page_write_gen[(r.first + i) & 511u] = vram_write_gen;
    }
  }
  void note_write_pages(const std::vector<uint32_t>& pages) {
    if (pages.empty()) return;
    ++vram_write_gen;
    for (uint32_t pg : pages)
      page_write_gen[pg & 511u] = vram_write_gen;
  }
  bool memo_still_valid(const TexKeyMemo& m) const {
    if (m.gen == vram_write_gen) return true;
    for (uint32_t pg : m.pages)
      if (page_write_gen[pg & 511u] > m.gen) return false;
    return true;
  }
  void tex_cache_clear() {
    tex_upload_tracker.clear();  // rt21c: conteudo novo != churn
    hot_texes.clear();           // rt26
    variant_tracker.clear();     // rt26
    prev_texes.clear();  // rt19: atlas reseta junto
    stats.rt19_prev_texes = 0;
    tex_cache.clear();
    tex_cache_px = 0;
    atlas.reset();
    tex_key_memo.clear();
    ++vram_write_gen;
    for (uint64_t& g : page_write_gen) g = vram_write_gen;
  }
  TexEntry* tex_find(uint64_t key) {
    for (TexEntry& e : tex_cache)
      if (e.key == key) return &e;
    return nullptr;
  }

  std::vector<uint32_t> scratch;  // seed/merge fora do staging uncached
  std::vector<std::pair<uint32_t, uint32_t>> touch_write, touch_read;
  std::vector<GpuWriteRect> touch_write_rects;  // rt16 exato
  std::vector<GpuWriteRect> touch_read_rects;   // rt68 B
  gs::GpuRt68WriteKind touch_kind =
      gs::GpuRt68WriteKind::Unknown;            // rt68 A
  bool touch_write_exact = false, touch_read_complete = true;
  bool touch_hint_set = false;
  bool flush_aggregate();          // submit GPU do pend (sem fence wait)
  bool materialize(bool keep_epoch);  // slot ativo
  // only_pages != nullptr: materializa SO dirty rects que
  // cruzam essas paginas (feedback parcial rt9); resto segue
  // dirty/residente. nullptr = tudo (barreira real).
  bool materialize_slot(
      int slot, bool keep_epoch,
      const std::vector<uint32_t>* only_pages = nullptr,
      const std::vector<GpuWriteRect>* read_rects = nullptr,
      bool read_complete = false,
      gs::Rt73MatPartialCause cause73 =
          gs::Rt73MatPartialCause::BarrierTouch);
  bool materialize_all(bool keep_epoch);
  // write_ranges = todas as paginas escritas (memo); rects =
  // escritas exatas; page_ranges (se dado) = paginas de
  // escritas sem rect ja particionadas por fonte. Sem ele,
  // deriva write_ranges menos paginas dos rects (touch de
  // fonte unica do core: cpu prim FB/Z ou um dst de xfer).
  void subtract_valid_all(
      const std::vector<std::pair<uint32_t, uint32_t>>& write_ranges,
      const std::vector<GpuWriteRect>& write_rects = {},
      const std::vector<std::pair<uint32_t, uint32_t>>*
          page_ranges = nullptr);
  bool epoch_dirty_overlaps(
      int slot,
      const std::vector<std::pair<uint32_t, uint32_t>>& ranges) const;
  std::vector<uint32_t> epoch_dirty_pages(int slot) const;
  // Parcial ordenado com guard cross-epoch (ver
  // gpu_partial_cross_guard): velho full antes do parcial do
  // novo quando dirty cruza. mats_out = epochs materializados.
  bool materialize_partial_ordered(
      const std::vector<uint32_t>& pages, int* mats_out,
      const std::vector<GpuWriteRect>* read_rects = nullptr,
      bool read_complete = false,
      gs::Rt73MatPartialCause cause73 =
          gs::Rt73MatPartialCause::BarrierTouch);
  void account_lost();             // fence morreu: dirty vira lost_*
  void kill(const char* why);      // dead + lost + invalida + on_dead
  GpuSinkRefusal add_plan(const GpuDrawPlan& plan, const Clut* clut);

  Impl(DkDevice d, DkQueue q, Vram& v, std::mutex* m, Config c)
      : device(d), queue(q), vram(v), submit_mutex(m), config(c) {}

  bool refuse(GpuSinkRefusal r, uint64_t prims = 0) {
    error_ring.note(1000u + uint32_t(r));  // rt22 motivo
    ++stats.refusals[int(r)];
    stats.refusal_prims[int(r)] += prims;
    return false;
  }

  bool wait_fence(uint32_t slot, int64_t timeout_ns = -1) {
    if (!fence_used[slot]) return true;
    // rt14: ja esperado desde o ultimo signal (ver
    // gpu_fence_already_waited): dkFenceWait redundante fora.
    if (gpu_fence_already_waited(fence_used[slot],
                                 fence_ts_valid[slot])) {
      ++stats.rt14_fence_skip;
      return true;
    }
    if (timeout_ns < 0) timeout_ns = config.fence_timeout_ns;
    const auto t0 = Clock::now();
    const DkResult r = dkFenceWait(&fences[slot], timeout_ns);
    const uint64_t us = us_since(t0);
    stats.wait_us += us;
    ++stats.wait_n;
    ++stats.rt76_fence_wait_n;
    stats.rt76_fence_wait_max_us =
        std::max(stats.rt76_fence_wait_max_us, us);
    if (r == DkResult_Success) {
      // rt12: ts so de slot sinalizado, delta capado no timeout
      // (log tpv6 estourou 1,4e16 com slot sem submit).
      if (!fence_ts_valid[slot]) ++stats.rt12_fence_ts_invalid;
      stats.rt11_gpu_busy_us_est += gpu_fence_busy_us(
          us_since(fence_ts[slot]), fence_ts_valid[slot],
          timeout_ns);
      ++stats.rt11_gpu_fence_n;
      fence_ts_valid[slot] = false;
    }
    stats.wait_max_us = std::max(stats.wait_max_us, us);
    const GpuFenceWaitDecision fdec = gpu_fence_wait_decision(
        r == DkResult_Success, us, timeout_ns);
    if (fdec != GpuFenceWaitDecision::Ok)
      ++stats.rt24_fence_timeouts;  // rt24 nomeia o watchdog
    if (fdec == GpuFenceWaitDecision::SlowKill) {
      // Watchdog pos-travamento (23/12/2026): fence que demora
      // > timeout desliga o sink (replay CPU) em vez de repetir o
      // stall no GS worker a cada batch.
      stats.dead = true;
      error = "fence slow watchdog";
      if (config.on_dead) config.on_dead("deko3d sink fence slow watchdog");
      return false;
    }
    if (r != DkResult_Success) {
      // GPU pode ainda escrever staging/RT: sink morre, slot nunca
      // reusado, nada materializado (core faz replay CPU).
      stats.dead = true;
      error = "fence timeout";
      if (config.on_dead) config.on_dead("deko3d sink fence timeout");
      return false;
    }
    return true;
  }
};

void Deko3dSink::Impl::account_lost() {
  stats.lost_batches += dirty_batches_[0] + dirty_batches_[1];
  stats.lost_tris += dirty_tris_[0] + dirty_tris_[1];
  dirty_batches_[0] = dirty_batches_[1] = 0;
  dirty_tris_[0] = dirty_tris_[1] = 0;
  dirty_seq_[0] = dirty_seq_[1] = 0;
  last_draw_seq_[0] = last_draw_seq_[1] = 0;
  pend_verts.clear();
  pend_segs.clear();
  pend_tris = 0;
  pend_texes.clear();
  tex_cache_clear();
  empty_recoverable_[0] = empty_recoverable_[1] = false;
  held_valid = false;  // rt23: sink morto nao apresenta held
  // rt26 sem snapshot reusavel; rt28b descarte nomeado.
  stats.rt28b_hud_discard_kill += held_clear_tracking();
  error_ring.note(9001);  // lost/kill
  rt_[0].invalidate();
  rt_[1].invalidate();
  ++stats.invalidations;
}

void Deko3dSink::Impl::kill(const char* why) {
  if (!stats.dead) {
    stats.dead = true;
    error = why;
    if (config.on_dead) config.on_dead(why);
  }
  account_lost();
}

Deko3dSink::Deko3dSink(DkDevice device, DkQueue queue, gs::Vram& vram,
                       std::mutex* submit_mutex, Config config)
    : impl_(new Impl(device, queue, vram, submit_mutex, config)) {}

Deko3dSink::~Deko3dSink() {
  Impl& im = *impl_;
  if (!im.stats.ready) return;
  if (im.stats.dead) return;  // vaza de proposito: GPU pode usar
  // Readback diferido pendente materializa antes de destruir:
  // VRAM e a autoridade, RT nao pode levar pixel embora.
  if (im.dirty_batches_total() > 0) (void)im.materialize_all(false);
  if (im.stats.dead) return;
  for (int i = 0; i < 3; ++i) im.wait_fence(uint32_t(i));
  if (im.stats.dead) return;
  if (im.own_queue_created && im.queue) dkQueueDestroy(im.queue);
  if (im.own_device_created && im.device) dkDeviceDestroy(im.device);
  if (im.cmdbuf) dkCmdBufDestroy(im.cmdbuf);
  for (auto m : im.staging) if (m) dkMemBlockDestroy(m);
  if (im.cmd_mem) dkMemBlockDestroy(im.cmd_mem);
  if (im.code_mem) dkMemBlockDestroy(im.code_mem);
  if (im.desc_mem) dkMemBlockDestroy(im.desc_mem);
  if (im.tex_mem) dkMemBlockDestroy(im.tex_mem);
  for (int i = 0; i < 2; ++i) {
    if (im.rt_depth_mem[i]) dkMemBlockDestroy(im.rt_depth_mem[i]);
    if (im.rt_color_mem[i]) dkMemBlockDestroy(im.rt_color_mem[i]);
  }
  if (im.held_mem) dkMemBlockDestroy(im.held_mem);  // rt23
}

bool Deko3dSink::init() {
  Impl& im = *impl_;
  if (im.stats.ready) return true;
  if (im.config.own_device && !im.own_device_created) {
    // Log z721: stage2b copy-only timeout na fila do present;
    // copy pendurado ficou na frente dos presents -> staging
    // fence timeout, fallback FAILED, tela preta tiers OFF.
    // Device proprio isola qualquer fault do sink/bringup.
    DkDeviceMaker dm; dkDeviceMakerDefaults(&dm);
    im.device = dkDeviceCreate(&dm);
    if (!im.device) { im.error = "own device create failed"; return false; }
    DkQueueMaker qm; dkQueueMakerDefaults(&qm, im.device);
    qm.flags = DkQueueFlags_Graphics | DkQueueFlags_Compute;
    qm.commandMemorySize = 1024u * 1024u;
    im.queue = dkQueueCreate(&qm);
    if (!im.queue) { im.error = "own device queue failed"; return false; }
    im.own_device_created = true;
    im.own_queue_created = true;
    im.submit_mutex = nullptr;
  }
  if (!im.device) { im.error = "no device"; return false; }
  if (im.config.own_queue && !im.own_queue_created) {
    // Fila propria no device do present (padrao card/present:
    // Graphics|Compute, 1MB de command memory). Isola o sink:
    // fence morto aqui nao envenena o present (log xull). Falha
    // = init false e CPU segue; nunca cair p/ fila compartilhada.
    DkQueueMaker queue_maker;
    dkQueueMakerDefaults(&queue_maker, im.device);
    queue_maker.flags = DkQueueFlags_Graphics | DkQueueFlags_Compute;
    queue_maker.commandMemorySize = 1024u * 1024u;
    im.queue = dkQueueCreate(&queue_maker);
    if (!im.queue) { im.error = "own queue create failed"; return false; }
    im.own_queue_created = true;
  }
  if (!im.queue) { im.error = "no queue"; return false; }
  const uint32_t rt_flags =
      DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine;
  if (!make_image(im.device, DkImageFormat_RGBA8_Unorm, kGpuRtMaxW,
                  kGpuRtMaxH, rt_flags, im.rt_color_mem[0],
                  im.rt_color_[0]) ||
      !make_image(im.device, DkImageFormat_ZF32, kGpuRtMaxW, kGpuRtMaxH,
                  rt_flags, im.rt_depth_mem[0], im.rt_depth_[0])) {
    im.error = "rt alloc failed (CPU fallback)";
    return false;
  }
  // rt22: atlas 4096x2048 tentado (WS ciclico > 2048x2048 no
  // log yx0g); falha cai p/ 2048x2048 contado, nunca init
  // morto so pelo atlas grande. Falha nos dois = init false
  // contado e core segue CPU (fallback intacto).
  if (make_image(im.device, DkImageFormat_RGBA8_Unorm,
                 kGpuAtlasBigW, kGpuAtlasBigH,
                 DkImageFlags_Usage2DEngine, im.tex_mem,
                 im.tex_image)) {
    im.atlas.set_dims(kGpuAtlasBigW, kGpuAtlasBigH);
    im.atlas.shelf_mode = true;  // rt34 shelf pre-rt17
    im.stats.rt22_atlas_big_ok = 1;
    im.stats.rt22_atlas_w = kGpuAtlasBigW;
    im.stats.rt22_atlas_h = kGpuAtlasBigH;
  } else {
    im.stats.rt22_atlas_big_fail = 1;
    im.error_ring.note(9002);  // atlas grande falhou
    if (!make_image(im.device, DkImageFormat_RGBA8_Unorm,
                    kGpuAtlasW, kGpuAtlasH,
                    DkImageFlags_Usage2DEngine, im.tex_mem,
                    im.tex_image)) {
      im.error = "atlas alloc failed (CPU fallback)";
      return false;
    }
    im.atlas.set_dims(kGpuAtlasW, kGpuAtlasH);
    im.atlas.shelf_mode = true;  // rt34 shelf pre-rt17
    im.stats.rt22_atlas_w = kGpuAtlasW;
    im.stats.rt22_atlas_h = kGpuAtlasH;
  }
  // 2o epoch opcional: sem memoria p/ ele, segue 1 epoch (rt7).
  if (make_image(im.device, DkImageFormat_RGBA8_Unorm, kGpuRtMaxW,
                 kGpuRtMaxH, rt_flags, im.rt_color_mem[1],
                 im.rt_color_[1]) &&
      make_image(im.device, DkImageFormat_ZF32, kGpuRtMaxW, kGpuRtMaxH,
                 rt_flags, im.rt_depth_mem[1], im.rt_depth_[1]))
    im.epochs_ = 2;
  // rt23: held do frame completo (1024x512 RGBA8, ~2MiB).
  // Falha NAO mata o init: snapshot vira Live contado e Held
  // recusa p/ fallback (comportamento rt22, nunca tela morta).
  if (make_image(im.device, DkImageFormat_RGBA8_Unorm, kGpuRtMaxW,
                 kGpuRtMaxH, rt_flags, im.held_mem, im.held_image))
    im.stats.rt23_held_alloc_ok = 1;
  // rt68 D: RT cor e held mesma alocacao (RGBA8_Unorm,
  // kGpuRtMaxW/H, rt_flags) -> CopyImage GPU->GPU provado
  // (mesmo caminho RT->feedback). Sem alloc, sem CopyImage.
  im.rt68_snap_copyimage_ok = gs::gpu_rt68_snapshot_copyimage_ok(
      uint32_t(DkImageFormat_RGBA8_Unorm),
      uint32_t(DkImageFormat_RGBA8_Unorm), kGpuRtMaxW, kGpuRtMaxH,
      kGpuRtMaxW, kGpuRtMaxH, rt_flags, rt_flags,
      im.stats.rt23_held_alloc_ok != 0);
  // rt68 feedback blend exato (1024x512 RGBA8): falha nao
  // mata init; blend exato recusa contado p/ replay CPU.
  if (make_image(im.device, DkImageFormat_RGBA8_Unorm, kGpuRtMaxW,
                 kGpuRtMaxH, rt_flags, im.feedback_mem,
                 im.feedback_image)) {
    im.feedback_ok = true;
    im.stats.rt68_exact_alloc_ok = 1;
  }
  // Descritores: 1 imagem (textura) + 1 sampler nearest/clamp
  // (wrap repeat/clamp e manual no shader via texelFetch).
  im.desc_mem = make_mem(im.device, 0x1000,
                         DkMemBlockFlags_CpuUncached |
                             DkMemBlockFlags_GpuCached);
  im.code_mem = make_mem(im.device, 64 * 1024,
                         DkMemBlockFlags_CpuUncached |
                             DkMemBlockFlags_GpuCached |
                             DkMemBlockFlags_Code);
  im.cmd_mem = make_mem(im.device, 3 * kCmdSlotBytes,
                        DkMemBlockFlags_CpuUncached |
                            DkMemBlockFlags_GpuCached);
  for (int i = 0; i < 3; ++i)
    im.staging[i] = make_mem(im.device, kStagingBytes,
                             DkMemBlockFlags_CpuUncached |
                                 DkMemBlockFlags_GpuCached);
  if (!im.desc_mem || !im.code_mem || !im.cmd_mem || !im.staging[0] ||
      !im.staging[1] || !im.staging[2]) {
    im.error = "staging alloc failed";
    return false;
  }
  uint8_t* desc = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(im.desc_mem));
  std::memset(desc, 0, 0x1000);  // card zera descritores
  DkImageView tex_view;
  dkImageViewDefaults(&tex_view, &im.tex_image);
  dkImageDescriptorInitialize(
      reinterpret_cast<DkImageDescriptor*>(desc), &tex_view, false, false);
  // rt68: descritor 1 = feedback (uDst); sem alloc, aponta
  // p/ atlas (shader exato nunca roda: add_plan recusa).
  DkImageView fb_view;
  dkImageViewDefaults(&fb_view,
                      im.feedback_ok ? &im.feedback_image
                                     : &im.tex_image);
  dkImageDescriptorInitialize(
      reinterpret_cast<DkImageDescriptor*>(
          desc + sizeof(DkImageDescriptor)),
      &fb_view, false, false);
  DkSampler sampler;
  dkSamplerDefaults(&sampler);
  sampler.minFilter = DkFilter_Nearest;
  sampler.magFilter = DkFilter_Nearest;
  sampler.wrapMode[0] = DkWrapMode_ClampToEdge;
  sampler.wrapMode[1] = DkWrapMode_ClampToEdge;
  sampler.wrapMode[2] = DkWrapMode_ClampToEdge;
  dkSamplerDescriptorInitialize(
      reinterpret_cast<DkSamplerDescriptor*>(desc + 0x100), &sampler);
  // Shaders embutidos (uam): copia p/ code mem alinhado 0x100.
  uint8_t* code = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(im.code_mem));
  using namespace deko3d_sink_shaders;
  std::memcpy(code, k_gs_sink_vsh, k_gs_sink_vsh_size);
  const uint32_t fsh_off = align_up(k_gs_sink_vsh_size, DK_SHADER_CODE_ALIGNMENT);
  std::memcpy(code + fsh_off, k_gs_sink_fsh, k_gs_sink_fsh_size);
  const uint32_t fsh1_off =
      align_up(fsh_off + k_gs_sink_fsh_size, DK_SHADER_CODE_ALIGNMENT);
  std::memcpy(code + fsh1_off, k_gs_sink_fsh_single,
              k_gs_sink_fsh_single_size);
  DkShaderMaker shader_maker;
  dkShaderMakerDefaults(&shader_maker, im.code_mem, 0);
  dkShaderInitialize(&im.vsh, &shader_maker);
  dkShaderMakerDefaults(&shader_maker, im.code_mem, fsh_off);
  dkShaderInitialize(&im.fsh, &shader_maker);
  dkShaderMakerDefaults(&shader_maker, im.code_mem, fsh1_off);
  dkShaderInitialize(&im.fsh_single, &shader_maker);
  if (!dkShaderIsValid(&im.vsh) || !dkShaderIsValid(&im.fsh) ||
      !dkShaderIsValid(&im.fsh_single)) {
    im.error = "shader invalid";
    return false;
  }
  DkCmdBufMaker cmd_maker;
  dkCmdBufMakerDefaults(&cmd_maker, im.device);
  im.cmdbuf = dkCmdBufCreate(&cmd_maker);
  if (!im.cmdbuf) { im.error = "cmdbuf create failed"; return false; }

  // Bring-up em estagios (log zemb gpu5: 1o submit morreu e o
  // fault envenenou a fila do present, jogo fechou). Prova antes
  // de qualquer tier: 1 fence vazio, 2 clear+readback, 3 draw
  // single-FS+readback verificado. Falha = init false, tiers OFF,
  // CPU segue; estagio fica em stats.bringup p/ o log nomear.
  {
    // Log 8tkg (gpu6): bringup2 clear deu fence timeout na fila
    // PROPRIA (2a fila Graphics|Compute no device do present) e o
    // fault envenenou o device: present staging fence timeout,
    // fallback framebuffer FAILED, presents skipped, tela preta.
    // Correcao: fila COMPARTILHADA do present sob submit_mutex
    // (padrao provado do card), slot de comando e fence proprios
    // por estagio (nada de reuso imediato cmd_mem/fence), timeout
    // de bring-up 1s (boot, clock baixo) -- watchdog de batch
    // segue 100ms. GPU so liga por padrao apos bringup=3 provado
    // no Switch (default OFF, opt-in gs_gpu_on no recomp).
    auto stage_submit = [&](DkCmdList list, uint32_t slot) {
      {
        std::unique_lock<std::mutex> lock;
        if (!im.own_queue_created && im.submit_mutex)
          lock = std::unique_lock<std::mutex>(*im.submit_mutex);
        rt76_dk_submit(im.queue, list);
        dkQueueSignalFence(im.queue, &im.fences[slot], true);
        im.fence_used[slot] = true;
        im.fence_ts[slot] = Clock::now();
        im.fence_ts_valid[slot] = true;
        dkQueueFlush(im.queue);
      }
      return im.wait_fence(slot, 1000000000ll) &&
             !dkQueueIsInErrorState(im.queue);
    };
    uint8_t* staging =
        static_cast<uint8_t*>(dkMemBlockGetCpuAddr(im.staging[0]));
    const DkGpuAddr staging_gpu = dkMemBlockGetGpuAddr(im.staging[0]);
    DkImageView color_view;
    dkImageViewDefaults(&color_view, &im.rt_color_[0]);
    const DkImageRect rect{0, 0, 0, 640, 448, 1};
    // Copy dst na BASE do staging (padrao provado present/card;
    // auditoria 8tkg: offset 256-aligned fora da base e desvio).
    const DkCopyBuf buf{staging_gpu, 0, 0};  // tight: padrao present
    uint32_t* px = reinterpret_cast<uint32_t*>(staging);
    // Estagio 1: fence vazio.
    dkCmdBufClear(im.cmdbuf);
    dkCmdBufAddMemory(im.cmdbuf, im.cmd_mem, 0, kCmdSlotBytes);
    if (!stage_submit(dkCmdBufFinishList(im.cmdbuf), 0)) {
      im.error = "bringup1 fence"; return false;
    }
    im.stats.bringup = 1;
    // Estagio 2: clear magenta + readback.
    px[0] = 0;
    dkCmdBufClear(im.cmdbuf);
    dkCmdBufAddMemory(im.cmdbuf, im.cmd_mem, kCmdSlotBytes, kCmdSlotBytes);
    dkCmdBufBindRenderTarget(im.cmdbuf, &color_view, nullptr);
    const DkScissor sc{0, 0, 640, 448};
    const DkViewport vp0{0, 0, 640, 448, 0, 1};
    dkCmdBufSetViewports(im.cmdbuf, 0, &vp0, 1);
    dkCmdBufSetScissors(im.cmdbuf, 0, &sc, 1);
    // State completo bound antes do clear (card nunca da clear
    // sem state; auditoria 8tkg suspeito 2).
    DkRasterizerState raster0; dkRasterizerStateDefaults(&raster0);
    raster0.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(im.cmdbuf, &raster0);
    DkColorState cs0; dkColorStateDefaults(&cs0);
    dkCmdBufBindColorState(im.cmdbuf, &cs0);
    DkColorWriteState cw0; dkColorWriteStateDefaults(&cw0);
    dkCmdBufBindColorWriteState(im.cmdbuf, &cw0);
    DkDepthStencilState ds0; dkDepthStencilStateDefaults(&ds0);
    ds0.depthTestEnable = false; ds0.depthWriteEnable = false;
    dkCmdBufBindDepthStencilState(im.cmdbuf, &ds0);
    dkCmdBufClearColorFloat(im.cmdbuf, 0, DkColorMask_RGBA, 1, 0, 1, 1);
    rt76_dk_barrier(im.cmdbuf, DkBarrier_Full,
                    DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader |
                        DkInvalidateFlags_Image |
                        DkInvalidateFlags_Descriptors |
                        DkInvalidateFlags_Zcull);
    dkCmdBufCopyImageToBuffer(im.cmdbuf, &color_view, &rect, &buf, 0);
    if (!stage_submit(dkCmdBufFinishList(im.cmdbuf), 1) ||
        px[0] != 0xFFFF00FFu) {
      im.error = "bringup2 clear"; return false;
    }
    im.stats.bringup = 2;
    // Estagio 3: draw quad verde single-FS + readback.
    Vertex* verts = reinterpret_cast<Vertex*>(staging + kOffVertex);
    const Vertex quad[6] = {
        {0, 0, 0xFF00FF00u, 0, 0, 0, 0}, {640, 0, 0xFF00FF00u, 0, 0, 0, 0},
        {0, 448, 0xFF00FF00u, 0, 0, 0, 0}, {640, 0, 0xFF00FF00u, 0, 0, 0, 0},
        {640, 448, 0xFF00FF00u, 0, 0, 0, 0}, {0, 448, 0xFF00FF00u, 0, 0, 0, 0}};
    std::memcpy(verts, quad, sizeof(quad));
    Params params{};
    params.transform[0] = 2.0f / 640; params.transform[1] = -2.0f / 448;
    params.transform[2] = -1; params.transform[3] = 1;
    params.tex[0] = 1; params.tex[1] = 1;
    params.state[2] = 2 | (1u << 8);  // base=1 k=0
    std::memcpy(staging + kOffUniform, &params, sizeof(params));
    px[0] = 0;
    dkCmdBufClear(im.cmdbuf);
    dkCmdBufAddMemory(im.cmdbuf, im.cmd_mem, 2 * kCmdSlotBytes,
                      kCmdSlotBytes);
    rt76_dk_barrier(im.cmdbuf, DkBarrier_Full,
                    DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader |
                        DkInvalidateFlags_Image |
                        DkInvalidateFlags_Descriptors |
                        DkInvalidateFlags_Zcull);
    dkCmdBufBindRenderTarget(im.cmdbuf, &color_view, nullptr);
    const DkViewport vp{0, 0, 640, 448, 0, 1};
    dkCmdBufSetViewports(im.cmdbuf, 0, &vp, 1);
    dkCmdBufSetScissors(im.cmdbuf, 0, &sc, 1);
    DkRasterizerState raster; dkRasterizerStateDefaults(&raster);
    raster.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(im.cmdbuf, &raster);
    DkColorState cs; dkColorStateDefaults(&cs);
    dkCmdBufBindColorState(im.cmdbuf, &cs);
    DkColorWriteState cw; dkColorWriteStateDefaults(&cw);
    dkCmdBufBindColorWriteState(im.cmdbuf, &cw);
    DkDepthStencilState ds; dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = false; ds.depthWriteEnable = false;
    dkCmdBufBindDepthStencilState(im.cmdbuf, &ds);
    const DkShader* shaders[] = {&im.vsh, &im.fsh_single};
    dkCmdBufBindShaders(im.cmdbuf, DkStageFlag_GraphicsMask, shaders, 2);
    const DkBufExtents uniform{staging_gpu + kOffUniform, 256};
    dkCmdBufBindUniformBuffers(im.cmdbuf, DkStage_Vertex, 0, &uniform, 1);
    dkCmdBufBindUniformBuffers(im.cmdbuf, DkStage_Fragment, 0, &uniform, 1);
    const DkGpuAddr desc_gpu = dkMemBlockGetGpuAddr(im.desc_mem);
    dkCmdBufBindImageDescriptorSet(im.cmdbuf, desc_gpu, 2);
    dkCmdBufBindSamplerDescriptorSet(im.cmdbuf, desc_gpu + 0x100, 1);
    dkCmdBufBindTexture(im.cmdbuf, DkStage_Fragment, 0,
                        dkMakeTextureHandle(0, 0));
    dkCmdBufBindTexture(im.cmdbuf, DkStage_Fragment, 1, dkMakeTextureHandle(1, 0));
    const DkVtxAttribState attribs[3] = {
        {0, 0, 0, DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
        {0, 0, 8, DkVtxAttribSize_1x32, DkVtxAttribType_Uint, 0},
        {0, 0, 12, DkVtxAttribSize_4x32, DkVtxAttribType_Float, 0}};
    dkCmdBufBindVtxAttribState(im.cmdbuf, attribs, 3);
    const DkVtxBufferState vtx_state{sizeof(Vertex), 0};
    dkCmdBufBindVtxBufferState(im.cmdbuf, &vtx_state, 1);
    dkCmdBufBindVtxBuffer(im.cmdbuf, 0, staging_gpu + kOffVertex, 256);
    dkCmdBufDraw(im.cmdbuf, DkPrimitive_Triangles, 6, 1, 0, 0);
    rt76_dk_barrier(im.cmdbuf, DkBarrier_Full,
                    DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader |
                        DkInvalidateFlags_Image |
                        DkInvalidateFlags_Descriptors |
                        DkInvalidateFlags_Zcull);
    dkCmdBufCopyImageToBuffer(im.cmdbuf, &color_view, &rect, &buf, 0);
    if (!stage_submit(dkCmdBufFinishList(im.cmdbuf), 2) ||
        px[0] != 0xFF00FF00u) {
      im.error = "bringup3 draw"; return false;
    }
    // Estagio 4 (Texture First, GPT RT4): upload de textura +
    // fence + bind + quad amostrado verificado, nos recursos
    // REAIS do sink (tex_image/descritor/shader single). O
    // caminho texturizado nunca executou no Switch (tex_kb=0
    // em rt2/rt3: recusas antes do upload); sem esta prova o
    // 1o T3 seria o teste. Falha = init false, tiers OFF, CPU.
    {
      uint32_t* tex_px =
          reinterpret_cast<uint32_t*>(staging + kOffTex);
      for (int i = 0; i < 64 * 64; ++i) tex_px[i] = 0xFF00FFFFu;
      DkImageView tex_view;
      dkImageViewDefaults(&tex_view, &im.tex_image);
      const DkImageRect tex_rect{0, 0, 0, 64, 64, 1};
      const DkCopyBuf tex_buf{staging_gpu + kOffTex, 0, 0};
      dkCmdBufClear(im.cmdbuf);
      dkCmdBufAddMemory(im.cmdbuf, im.cmd_mem, 0, kCmdSlotBytes);
      rt76_dk_barrier(im.cmdbuf, DkBarrier_Full,
                      DkInvalidateFlags_L2Cache |
                          DkInvalidateFlags_Shader |
                          DkInvalidateFlags_Image |
                          DkInvalidateFlags_Descriptors |
                          DkInvalidateFlags_Zcull);
      dkCmdBufCopyBufferToImage(im.cmdbuf, &tex_buf, &tex_view,
                                &tex_rect, 0);
      if (!stage_submit(dkCmdBufFinishList(im.cmdbuf), 0)) {
        im.error = "bringup4 tex upload fence"; return false;
      }
      // Quad amostrado: DECAL+tcc, UV 0..64, cor vertice branca.
      const Vertex tquad[6] = {
          {0, 0, 0xFFFFFFFFu, 0, 0, 0, 0},
          {640, 0, 0xFFFFFFFFu, 0, 64, 0, 0},
          {0, 448, 0xFFFFFFFFu, 0, 0, 64, 0},
          {640, 0, 0xFFFFFFFFu, 0, 64, 0, 0},
          {640, 448, 0xFFFFFFFFu, 0, 64, 64, 0},
          {0, 448, 0xFFFFFFFFu, 0, 0, 64, 0}};
      std::memcpy(verts, tquad, sizeof(tquad));
      Params tparams{};
      tparams.transform[0] = 2.0f / 640;
      tparams.transform[1] = -2.0f / 448;
      tparams.transform[2] = -1; tparams.transform[3] = 1;
      tparams.tex[0] = 64; tparams.tex[1] = 64;
      tparams.state[0] = 1u | (1u << 8) | (1u << 16);  // DECAL tcc tex
      tparams.state[2] = 2 | (1u << 8);
      std::memcpy(staging + kOffUniform, &tparams, sizeof(tparams));
      px[0] = 0;
      dkCmdBufClear(im.cmdbuf);
      dkCmdBufAddMemory(im.cmdbuf, im.cmd_mem, kCmdSlotBytes,
                        kCmdSlotBytes);
      rt76_dk_barrier(im.cmdbuf, DkBarrier_Full,
                      DkInvalidateFlags_L2Cache |
                          DkInvalidateFlags_Shader |
                          DkInvalidateFlags_Image |
                          DkInvalidateFlags_Descriptors |
                          DkInvalidateFlags_Zcull);
      dkCmdBufBindRenderTarget(im.cmdbuf, &color_view, nullptr);
      dkCmdBufSetViewports(im.cmdbuf, 0, &vp, 1);
      dkCmdBufSetScissors(im.cmdbuf, 0, &sc, 1);
      dkCmdBufBindRasterizerState(im.cmdbuf, &raster);
      dkCmdBufBindColorState(im.cmdbuf, &cs);
      dkCmdBufBindColorWriteState(im.cmdbuf, &cw);
      dkCmdBufBindDepthStencilState(im.cmdbuf, &ds);
      dkCmdBufBindShaders(im.cmdbuf, DkStageFlag_GraphicsMask,
                          shaders, 2);
      dkCmdBufBindUniformBuffers(im.cmdbuf, DkStage_Vertex, 0,
                                 &uniform, 1);
      dkCmdBufBindUniformBuffers(im.cmdbuf, DkStage_Fragment, 0,
                                 &uniform, 1);
      dkCmdBufBindImageDescriptorSet(im.cmdbuf, desc_gpu, 2);
      dkCmdBufBindSamplerDescriptorSet(im.cmdbuf, desc_gpu + 0x100, 1);
      dkCmdBufBindTexture(im.cmdbuf, DkStage_Fragment, 0,
                          dkMakeTextureHandle(0, 0));
      dkCmdBufBindTexture(im.cmdbuf, DkStage_Fragment, 1, dkMakeTextureHandle(1, 0));
      dkCmdBufBindVtxAttribState(im.cmdbuf, attribs, 3);
      dkCmdBufBindVtxBufferState(im.cmdbuf, &vtx_state, 1);
      dkCmdBufBindVtxBuffer(im.cmdbuf, 0, staging_gpu + kOffVertex,
                            256);
      dkCmdBufDraw(im.cmdbuf, DkPrimitive_Triangles, 6, 1, 0, 0);
      rt76_dk_barrier(im.cmdbuf, DkBarrier_Full,
                      DkInvalidateFlags_L2Cache |
                          DkInvalidateFlags_Shader |
                          DkInvalidateFlags_Image |
                          DkInvalidateFlags_Descriptors |
                          DkInvalidateFlags_Zcull);
      dkCmdBufCopyImageToBuffer(im.cmdbuf, &color_view, &rect, &buf, 0);
      if (!stage_submit(dkCmdBufFinishList(im.cmdbuf), 1) ||
          px[0] != 0xFF00FFFFu) {
        im.error = "bringup4 tex bind quad"; return false;
      }
    }
    // Estagio 5 rt11 (NAO-fatal): sonda blend dual C>128.
    // Alpha 0x44 = (Src-Dst)*As/128+Dst e a maioria do combate;
    // As=255 da fator Src1Alpha=255/128~1.99. Se o Tegra clampa
    // o fator em 1, pixel sai errado em silencio. Sonda: dst
    // cinza 128, src cinza 64 alfa 255 -> CPU ((64-128)*255>>7)
    // +128 = 0; fator clampado -> ~127. Pixel ~0 prova; senao
    // rt11_blend_c128_ok=0 e add_plan recusa dual C>128 p/
    // replay CPU contado (sem recusar massa sem prova).
    // rt12c: sonda 2 prova tambem o clamp de out0.rgb>1:
    // dst 255, src 200 alfa 255 -> CPU ((200-255)*255>>7)+255
    // = 145; out0 clampado em 255 (e out1.a em 1) -> 255.
    // Pixels lidos logados em rt12c_probe_px (stats).
    {
      auto run_probe = [&](uint32_t src_rgba, float clear_v,
                           uint32_t slot) -> bool {
      const Vertex bquad[6] = {
          {0, 0, src_rgba, 0, 0, 0, 0},
          {640, 0, src_rgba, 0, 0, 0, 0},
          {0, 448, src_rgba, 0, 0, 0, 0},
          {640, 0, src_rgba, 0, 0, 0, 0},
          {640, 448, src_rgba, 0, 0, 0, 0},
          {0, 448, src_rgba, 0, 0, 0, 0}};
      std::memcpy(verts, bquad, sizeof(bquad));
      Params bparams{};
      bparams.transform[0] = 2.0f / 640;
      bparams.transform[1] = -2.0f / 448;
      bparams.transform[2] = -1; bparams.transform[3] = 1;
      bparams.tex[0] = 1; bparams.tex[1] = 1;
      // base=0 k=+1 c_is_src_alpha (0x44: Src*C/128, dst 1-C/128)
      bparams.state[2] = 1u | (2u << 8) | (1u << 16);
      std::memcpy(staging + kOffUniform, &bparams, sizeof(bparams));
      px[0] = 0xDEADBEEFu;
      dkCmdBufClear(im.cmdbuf);
      dkCmdBufAddMemory(im.cmdbuf, im.cmd_mem, 2 * kCmdSlotBytes,
                        kCmdSlotBytes);
      rt76_dk_barrier(im.cmdbuf, DkBarrier_Full,
                      DkInvalidateFlags_L2Cache |
                          DkInvalidateFlags_Shader |
                          DkInvalidateFlags_Image |
                          DkInvalidateFlags_Descriptors |
                          DkInvalidateFlags_Zcull);
      dkCmdBufBindRenderTarget(im.cmdbuf, &color_view, nullptr);
      dkCmdBufSetViewports(im.cmdbuf, 0, &vp, 1);
      dkCmdBufSetScissors(im.cmdbuf, 0, &sc, 1);
      dkCmdBufBindRasterizerState(im.cmdbuf, &raster);
      DkColorState bcs; dkColorStateDefaults(&bcs);
      dkColorStateSetBlendEnable(&bcs, 0, true);
      dkCmdBufBindColorState(im.cmdbuf, &bcs);
      DkBlendState bblend; dkBlendStateDefaults(&bblend);
      dkBlendStateSetOps(&bblend, DkBlendOp_Add, DkBlendOp_Add);
      dkBlendStateSetFactors(&bblend, DkBlendFactor_One,
                             DkBlendFactor_InvSrc1Alpha,
                             DkBlendFactor_One, DkBlendFactor_Zero);
      dkCmdBufBindBlendState(im.cmdbuf, 0, &bblend);
      dkCmdBufBindColorWriteState(im.cmdbuf, &cw);
      dkCmdBufBindDepthStencilState(im.cmdbuf, &ds);
      const DkShader* bshaders[] = {&im.vsh, &im.fsh};
      dkCmdBufBindShaders(im.cmdbuf, DkStageFlag_GraphicsMask,
                          bshaders, 2);
      dkCmdBufBindUniformBuffers(im.cmdbuf, DkStage_Vertex, 0,
                                 &uniform, 1);
      dkCmdBufBindUniformBuffers(im.cmdbuf, DkStage_Fragment, 0,
                                 &uniform, 1);
      dkCmdBufBindImageDescriptorSet(im.cmdbuf, desc_gpu, 2);
      dkCmdBufBindSamplerDescriptorSet(im.cmdbuf, desc_gpu + 0x100, 1);
      dkCmdBufBindTexture(im.cmdbuf, DkStage_Fragment, 0,
                          dkMakeTextureHandle(0, 0));
      dkCmdBufBindTexture(im.cmdbuf, DkStage_Fragment, 1, dkMakeTextureHandle(1, 0));
      dkCmdBufBindVtxAttribState(im.cmdbuf, attribs, 3);
      dkCmdBufBindVtxBufferState(im.cmdbuf, &vtx_state, 1);
      dkCmdBufBindVtxBuffer(im.cmdbuf, 0, staging_gpu + kOffVertex,
                            256);
      dkCmdBufClearColorFloat(im.cmdbuf, 0, DkColorMask_RGBA,
                              clear_v, clear_v, clear_v, clear_v);
      dkCmdBufDraw(im.cmdbuf, DkPrimitive_Triangles, 6, 1, 0, 0);
      rt76_dk_barrier(im.cmdbuf, DkBarrier_Full,
                      DkInvalidateFlags_L2Cache |
                          DkInvalidateFlags_Shader |
                          DkInvalidateFlags_Image |
                          DkInvalidateFlags_Descriptors |
                          DkInvalidateFlags_Zcull);
      dkCmdBufCopyImageToBuffer(im.cmdbuf, &color_view, &rect, &buf,
                                0);
      return stage_submit(dkCmdBufFinishList(im.cmdbuf), slot);
      };
      if (!run_probe(0xFF404040u, 128.0f / 255.0f, 2)) {
        im.error = "bringup5 blend sonda fence";
        return false;  // fence morto = watchdog normal
      }
      im.stats.rt12c_blend_probe_px = px[0];
      const int pr = int(px[0] & 0xFFu);
      const int pg = int((px[0] >> 8) & 0xFFu);
      const int pb = int((px[0] >> 16) & 0xFFu);
      const bool probe1_ok = pr <= 2 && pg <= 2 && pb <= 2;
      if (!run_probe(0xFFC8C8C8u, 1.0f, 0)) {
        im.error = "bringup5 blend sonda2 fence";
        return false;
      }
      im.stats.rt12c_blend_probe2_px = px[0];
      const int q = int(px[0] & 0xFFu);
      const bool probe2_ok = q >= 143 && q <= 147;
      im.stats.rt11_blend_c128_ok =
          (probe1_ok && probe2_ok) ? 1 : 0;
    }
    im.stats.bringup = 3;
  }
  im.stats.ready = true;
  im.error = "ok";
  return true;
}

const char* Deko3dSink::last_error() const { return impl_->error; }
bool Deko3dSink::ready() const { return impl_->stats.ready; }
const Deko3dSinkStats& Deko3dSink::stats() const { return impl_->stats; }

int Deko3dSink::format_stats(char* buf, int size) const {
  const Deko3dSinkStats& s = impl_->stats;
  const auto atlas_occ = impl_->atlas.occupancy();
  return std::snprintf(
      buf, size_t(size),
      "GS-GPU-SINK ready=%d dead=%d ownq=%d bringup=%d submits=%llu tris=%llu "
      "seed_kb=%llu seed_skip=%llu readback_kb=%llu tex_kb=%llu submit_us=%llu "
      "wait_us=%llu wait_max_us=%llu refuse_small=%llu refuse_z32=%llu refuse_blend=%llu "
      "refuse_tex=%llu refuse_textoobig=%llu/%llu refuse_texpsm=%llu/%llu "
      "refuse_dead=%llu refuse_notready=%llu refuse_tier=%llu "
      "refuse_tiergate=%llu/%llu refuse_clamp=%llu/%llu "
      "refuse_spritealign=%llu/%llu refuse_blendreal=%llu/%llu "
      "refuse_small_prims=%llu refuse_alias=%llu/%llu "
      "batches=%llu agg=%llu segs=%llu epoch_seed=%llu strips=%llu hits=%llu "
      "mat=%llu def_batches=%llu inval=%llu keychg=%llu lost=%llu/%llu "
      "seed_us=%llu rb_us=%llu merge_us=%llu mat_max_us=%llu tex_hit=%llu "
      "tex_dec=%llu tex_up=%llu wait_n=%llu mat_us=%llu epoch=%llu "
      "barrier_skip=%llu direct=%llu/%llu refuse_feedback=%llu/%llu "
      "rt8_ep2=%llu/%llu rt8_fbmat=%llu rt8_bkeep=%llu rt8_subpx=%llu "
      "rt8_atlas=%llu/%llu rt8_hash=%llu/%llu rt8_dual=%llu "
      "rt8_ct16blend=%llu rt8_dskip=%llu/%llu rt8_rbchunks=%llu "
      "rt9_direct_ct24=%llu rt9_direct_skip_z=%llu "
      "rt9_direct_skip_incomplete=%llu rt9_fbpartial=%llu "
      "rt9_fbexact_skip=%llu rt9_atlas_evict=%llu "
      "rt10_maxsegs=%llu rt10_maxstrips=%llu rt10_maxtex=%llu "
      "rt10_maxchunk=%llu rt10_maxdirty=%llu rt10_maxvalid=%llu "
      "rt10_listmat=%llu rt10_evictprot=%llu "
      "rt10b_dchunks=%llu rt10b_prechunks=%llu rt10b_maxcmd=%llu "
      "rt11_seed_z=%llu rt11_refuse_mat=%llu/%llu rt11_matorder=%llu "
      "rt11_atlas_split=%llu rt11_recent_prot=%llu rt11_dual_c128=%llu/%llu/%d "
      "rt11_direct_zepoch=%llu rt11_direct_nokey=%llu/%llu rt11_wrap=%llu rt11_gpu_busy_us_est=%llu/%llu "
      "rt12_direct_psmflex=%llu rt12_direct_nofbw=%llu rt12_fence_ts_invalid=%llu rt12_feedback_snapshot=%llu "
      "rt12b_direct_fresh=%llu "
      "rt12c_refuse_touch=%llu/%llu rt12c_premul=%llu/0x%llx "
      "rt12c_dual_refused_prims=%llu/%llu rt12c_probe_px=0x%x/0x%x "
      "rt12c_direct_other_mat=%llu refuse_premul=%llu/%llu "
      "rt13_nokey=%llu/%llu/%llu "
      "rt14_atlas_coal=%llu rt14_atlas_fail=%llu/%llu "
      "rt14_barrier_partial=%llu/%llu rt14_fence_skip=%llu "
      "rt14_cross_full=%llu "
      "rt15_multi=%llu/%llu rt15_retry=%llu rt15_texcopy_us=%llu "
      "rt15_barrier=%llu/%llu/%llu "
      "rt16_atlas=%llu/%llu/%llu/%llu rt16_chunk=%llu "
      "rt16_sub=%llu/%llu rt16_fbskip=%llu "
      "rt16_submit_us=%llu/%llu/%llu "
      "rt16_fbref=%llu/%llu/0x%llx/%lld,%lld,%lld,%lld/%lld,%lld,%lld,%lld "
      "rt17_us=%llu/%llu/%llu/%llu/%llu rt17_n=%llu/%llu "
      "rt17_small=%llu/%llu/%llu/%llu rt17_img=%llu/%llu "
      "rt18=%llu/%llu/%llu/%llu "
      "rt19=%llu/%llu/%llu/%llu/%llu rt21=%llu/%llu/%llu "
      "rt21b=%llu/%llu/%llu/%llu/%llu/%llu/%llu "
      "rt21c=%llu/%llu/%llu/%llu/%llu/%llu "
      "rt22=%llu/%llu/%llu/%llu/%llux%llu/%llu/%llu/%llu/%llu "
      "rt23=%llu/%llu/%llu/%llu/%llu "
      "rt24=fenceto%llu/snapwait%llu/%llu/heldwait%llu/%llu/hud%llu/%llu/%llu/skip%llu/seen%llu "
      "rt32=hudgpu%llu/%llu/%llu/skip%llu/seen%llu "
      "asm%llu/%llu/%llu hotpin%llu victimhot%llu/%llu "
      "resetdefrag%llu refusethrash%llu variantevict%llu/%llu "
      "hudredraw%llu/%llu cpuskip%llu bounds%llu epochmis%llu "
      "hudskip_ovf%llu/px%llu/rect%llu/scene%llu "
      "hudscene%llu/%llupx snapblack%llu snapnz%llu/%llu "
      "matclip_savedkb%llu matpartial%llu "
      "rt32hud=drop%llu/evict%llu/slice%llu/defer%llu "
      "epochmis_seq%llu/key%llu/inv%llu "
      "matclip%llu/matfull%llu/clippx%llu/totalpx%llu "
      "rt32=retain_skip%llu/retain_fail%llu/restore%llu/"
      "consume_ref%llu/consume_snap%llu/discard_epochmis%llu/"
      "discard_kill%llu/hudpend%llu "
      "rt32x=decskip%llu/hotblocked%llu/hudcoal%llu/"
      "huddrop0%llu/huddrop1%llu/huddrop2%llu "
      "rt44snap=held%llu/live%llu rt44view=held%llu/live%llu "
      "rt44mat=%llu/fail%llu "
      "rt70haz=read%llu,%llu,%llu/writeonly%llu,%llu,%llu/"
      "wexact%llu,%llu,%llu/kind%llu,%llu,%llu,%llu,%llu,%llu,%llu "
      "rt73mat=fb%llu/refuse%llu/barrier%llu/woalias%llu/"
      "crossfb%llu/crossrefuse%llu/crossbarrier%llu/crosswo%llu "
      "rt73fb=nohit%llu/snap%llu/plane%llu/exactskip%llu/"
      "residentskip%llu/decode%llu "
      "rt73prep=notready%llu/psm%llu/heldkey%llu/dims%llu/"
      "flushdead%llu/noepoch%llu/wrongkey%llu/wrongpsm%llu/"
      "nofbw%llu/zalias%llu/staleempty%llu/seedfb%llu/fencedead%llu "
      "rt73boot=seed%llu/kb%llu/matall%llu lastfail=%d/%u/%u",
      s.ready ? 1 : 0, s.dead ? 1 : 0,
      impl_->own_queue_created ? 1 : 0, s.bringup,
      (unsigned long long)s.submits, (unsigned long long)s.submit_tris,
      (unsigned long long)(s.seed_bytes / 1024),
      (unsigned long long)s.seed_skipped,
      (unsigned long long)(s.readback_bytes / 1024),
      (unsigned long long)(s.tex_upload_bytes / 1024),
      (unsigned long long)s.submit_us, (unsigned long long)s.wait_us,
      (unsigned long long)s.wait_max_us,
      (unsigned long long)s.refusals[int(GpuSinkRefusal::SmallBatch)],
      (unsigned long long)s.refusals[int(GpuSinkRefusal::Z32)],
      (unsigned long long)(s.refusals[int(GpuSinkRefusal::BlendEquation)] +
                           s.refusals[int(GpuSinkRefusal::BlendPabe)] +
                           s.refusals[int(GpuSinkRefusal::BlendWrap)]),
      (unsigned long long)(s.refusals[int(GpuSinkRefusal::TexTooBig)] +
                           s.refusals[int(GpuSinkRefusal::TexPsm)]),
      (unsigned long long)s.refusals[int(GpuSinkRefusal::TexTooBig)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::TexTooBig)],
      (unsigned long long)s.refusals[int(GpuSinkRefusal::TexPsm)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::TexPsm)],
      (unsigned long long)s.refusals[int(GpuSinkRefusal::Dead)],
      (unsigned long long)s.refusals[int(GpuSinkRefusal::NotReady)],
      (unsigned long long)(s.refusals[int(GpuSinkRefusal::TierGate)] +
                           s.refusals[int(GpuSinkRefusal::ClampMode)] +
                           s.refusals[int(GpuSinkRefusal::SpriteAlign)] +
                           s.refusals[int(GpuSinkRefusal::BlendReal)]),
      (unsigned long long)s.refusals[int(GpuSinkRefusal::TierGate)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::TierGate)],
      (unsigned long long)s.refusals[int(GpuSinkRefusal::ClampMode)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::ClampMode)],
      (unsigned long long)s.refusals[int(GpuSinkRefusal::SpriteAlign)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::SpriteAlign)],
      (unsigned long long)s.refusals[int(GpuSinkRefusal::BlendReal)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::BlendReal)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::SmallBatch)],
      (unsigned long long)s.refusals[int(GpuSinkRefusal::FbZAlias)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::FbZAlias)],
      (unsigned long long)s.batches_accepted,
      (unsigned long long)s.agg_flushes,
      (unsigned long long)s.agg_segments,
      (unsigned long long)s.epoch_seeds,
      (unsigned long long)s.seed_strips,
      (unsigned long long)s.resident_hits,
      (unsigned long long)s.materializes,
      (unsigned long long)s.deferred_batches,
      (unsigned long long)s.invalidations,
      (unsigned long long)s.key_changes,
      (unsigned long long)s.lost_batches,
      (unsigned long long)s.lost_tris,
      (unsigned long long)s.seed_us,
      (unsigned long long)s.readback_us,
      (unsigned long long)s.merge_us,
      (unsigned long long)s.materialize_max_us,
      (unsigned long long)impl_->tex_cache_hits,
      (unsigned long long)s.tex_decodes,
      (unsigned long long)s.tex_uploads,
      (unsigned long long)s.wait_n,
      (unsigned long long)s.materialize_us,
      (unsigned long long)impl_->rt_[impl_->active_].epoch,
      (unsigned long long)s.barrier_skips,
      (unsigned long long)s.direct_presents,
      (unsigned long long)s.direct_fallbacks,
      (unsigned long long)s.refusals[int(GpuSinkRefusal::Feedback)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::Feedback)],
      (unsigned long long)s.epoch2_hits,
      (unsigned long long)s.epoch_evictions,
      (unsigned long long)s.feedback_materialized,
      (unsigned long long)s.barrier_keeps,
      (unsigned long long)s.valid_subtract_px,
      (unsigned long long)s.atlas_resets,
      (unsigned long long)s.atlas_upload_skips,
      (unsigned long long)s.tex_hash_skips,
      (unsigned long long)s.tex_hash_full,
      (unsigned long long)s.dual_pass_segs,
      (unsigned long long)s.ct16_blend_segs,
      (unsigned long long)s.direct_skip_psm,
      (unsigned long long)s.direct_skip_epoch,
      (unsigned long long)s.readback_chunks,
      (unsigned long long)s.direct_ct24,
      (unsigned long long)s.direct_skip_z,
      (unsigned long long)s.direct_skip_incomplete,
      (unsigned long long)s.feedback_partial,
      (unsigned long long)s.feedback_exact_skip,
      (unsigned long long)s.atlas_evictions,
      (unsigned long long)s.max_segs_submit,
      (unsigned long long)s.max_strips_submit,
      (unsigned long long)s.max_tex_copies_submit,
      (unsigned long long)s.max_rects_chunk,
      (unsigned long long)s.max_dirty_rects,
      (unsigned long long)s.max_valid_rects,
      (unsigned long long)s.rect_list_materializes,
      (unsigned long long)s.evict_protected_recent,
      (unsigned long long)s.direct_seed_chunks,
      (unsigned long long)s.seed_pre_chunks,
      (unsigned long long)s.max_cmd_bytes_est,
      (unsigned long long)s.rt11_seed_ztest,
      (unsigned long long)s.rt11_refuse_mat,
      (unsigned long long)s.rt11_refuse_foot,
      (unsigned long long)s.rt11_mat_order_swap,
      (unsigned long long)s.rt11_atlas_split,
      (unsigned long long)s.rt11_recent_prot,
      (unsigned long long)s.rt11_dual_c128_segs,
      (unsigned long long)s.rt11_dual_refused,
      s.rt11_blend_c128_ok,
      (unsigned long long)s.rt11_direct_zepoch,
      (unsigned long long)s.rt11_direct_nokey,
      (unsigned long long)s.rt11_direct_empty,
      (unsigned long long)s.rt11_wrap_ranges,
      (unsigned long long)s.rt11_gpu_busy_us_est,
      (unsigned long long)s.rt11_gpu_fence_n,
      (unsigned long long)s.rt12_direct_psmflex,
      (unsigned long long)s.rt12_direct_nofbw,
      (unsigned long long)s.rt12_fence_ts_invalid,
      (unsigned long long)s.rt12_feedback_snapshot,
      (unsigned long long)s.rt12b_direct_fresh,
      (unsigned long long)s.rt12c_refuse_touch,
      (unsigned long long)s.rt12c_refuse_touch_pages,
      (unsigned long long)s.rt12c_premul_refused,
      (unsigned long long)s.rt12c_premul_alpha_reg,
      (unsigned long long)s.rt12c_dual_refused_prims,
      (unsigned long long)s.rt12c_dual_collateral_prims,
      s.rt12c_blend_probe_px, s.rt12c_blend_probe2_px,
      (unsigned long long)s.rt12c_direct_other_mat,
      (unsigned long long)s.refusals[int(GpuSinkRefusal::PremulClamp)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::PremulClamp)],
      (unsigned long long)s.rt13_nokey_noepoch,
      (unsigned long long)s.rt13_nokey_wrongkey,
      (unsigned long long)s.rt13_nokey_wrongpsm,
      (unsigned long long)s.rt14_atlas_coalesce,
      (unsigned long long)s.rt14_atlas_fail_prot,
      (unsigned long long)s.rt14_atlas_fail_nofit,
      (unsigned long long)s.rt14_barrier_partial,
      (unsigned long long)s.rt14_barrier_pages,
      (unsigned long long)s.rt14_fence_skip,
      (unsigned long long)s.rt14_cross_full,
      (unsigned long long)s.rt15_multi_victims,
      (unsigned long long)s.rt15_multi_max,
      (unsigned long long)s.rt15_flush_retry,
      (unsigned long long)s.rt15_tex_copy_us,
      (unsigned long long)s.rt15_barrier_reason[0],
      (unsigned long long)s.rt15_barrier_reason[1],
      (unsigned long long)s.rt15_barrier_reason[2],
      (unsigned long long)atlas_occ.live_slots,
      (unsigned long long)atlas_occ.live_px,
      (unsigned long long)atlas_occ.free_px,
      (unsigned long long)atlas_occ.largest_free_px,
      (unsigned long long)s.rt16_tex_chunk_flush,
      (unsigned long long)s.rt16_sub_exact_px,
      (unsigned long long)s.rt16_sub_page_px,
      (unsigned long long)s.rt16_fb_plane_skip,
      (unsigned long long)s.rt16_submit_strips_us,
      (unsigned long long)s.rt16_submit_verts_us,
      (unsigned long long)s.rt16_submit_encode_us,
      (unsigned long long)s.rt16_fb_refuse_fbp,
      (unsigned long long)s.rt16_fb_refuse_tbp0,
      (unsigned long long)s.rt16_fb_refuse_psm,
      (long long)s.rt16_fb_refuse_bbox[0],
      (long long)s.rt16_fb_refuse_bbox[1],
      (long long)s.rt16_fb_refuse_bbox[2],
      (long long)s.rt16_fb_refuse_bbox[3],
      (long long)s.rt16_fb_refuse_crop[0],
      (long long)s.rt16_fb_refuse_crop[1],
      (long long)s.rt16_fb_refuse_crop[2],
      (long long)s.rt16_fb_refuse_crop[3],
      (unsigned long long)s.rt17_plan_us,
      (unsigned long long)s.rt17_add_us,
      (unsigned long long)s.rt17_refuse_us,
      (unsigned long long)s.rt17_barrier_us,
      (unsigned long long)s.rt17_direct_us,
      (unsigned long long)s.rt17_plan_n,
      (unsigned long long)s.rt17_add_n,
      (unsigned long long)s.rt17_small_hist[0],
      (unsigned long long)s.rt17_small_hist[1],
      (unsigned long long)s.rt17_small_hist[2],
      (unsigned long long)s.rt17_small_hist[3],
      (unsigned long long)s.rt17_img_distinct,
      (unsigned long long)s.rt17_img_clut_distinct,
      (unsigned long long)s.rt18_barrier_fast_skip,
      (unsigned long long)s.rt18_hit_sample_n,
      (unsigned long long)s.rt18_hash_words,
      (unsigned long long)s.rt18_atlas_adj_victim,
      (unsigned long long)s.rt19_retry_unprotected,
      (unsigned long long)s.rt19_prev_texes,
      (unsigned long long)s.rt19_cross_mat,
      (unsigned long long)s.rt19_cross_valid_sub,
      (unsigned long long)s.rt19_cross_sub_px,
      (unsigned long long)s.rt21_seed_nopromote,
      (unsigned long long)s.rt21_seed_gap_px,
      (unsigned long long)s.rt21_seed_fallback,
      (unsigned long long)s.rt21b_prot_trim,
      (unsigned long long)s.rt21b_retry_anyrank,
      (unsigned long long)s.rt21b_retry_anyrank_ok,
      (unsigned long long)s.rt21b_mat_sub,
      (unsigned long long)s.rt21b_mat_sub_px,
      (unsigned long long)s.rt21b_empty_batch,
      (unsigned long long)s.rt21b_seed_run,
      (unsigned long long)s.rt21c_alloc_fail,
      (unsigned long long)s.rt21c_retry_fail,
      (unsigned long long)s.rt21c_reupload,
      (unsigned long long)s.rt21c_reupload_kb,
      (unsigned long long)s.rt21c_tracker_resets,
      (unsigned long long)s.rt21c_prev_max,
      (unsigned long long)s.rt22_empty_recovered,
      (unsigned long long)s.rt22_seed_full_kb,
      (unsigned long long)s.rt22_atlas_big_ok,
      (unsigned long long)s.rt22_atlas_big_fail,
      (unsigned long long)s.rt22_atlas_w,
      (unsigned long long)s.rt22_atlas_h,
      (unsigned long long)s.rt22_tex_hit,
      (unsigned long long)s.rt22_tex_miss,
      (unsigned long long)s.rt22_alloc_ok,
      (unsigned long long)s.rt22_evict_px,
      (unsigned long long)s.rt23_held_snapshots,
      (unsigned long long)s.rt23_held_presents,
      (unsigned long long)s.rt23_held_copy_us,
      (unsigned long long)s.rt23_held_alloc_ok,
      (unsigned long long)s.rt23_snap_skipped,
      (unsigned long long)s.rt24_fence_timeouts,
      (unsigned long long)(s.rt24_snap_wait_us / 1000),
      (unsigned long long)(s.rt24_snap_wait_max_us / 1000),
      (unsigned long long)(s.rt24_held_wait_us / 1000),
      (unsigned long long)(s.rt24_held_wait_max_us / 1000),
      (unsigned long long)s.rt24_hud_refresh,
      (unsigned long long)s.rt24_hud_strips,
      (unsigned long long)s.rt24_hud_px,
      (unsigned long long)s.rt24_hud_skipped,
      (unsigned long long)s.rt24_hud_strip_px_seen,
      (unsigned long long)s.rt24b_hud_gpu_refresh,
      (unsigned long long)s.rt24b_hud_gpu_rects,
      (unsigned long long)s.rt24b_hud_gpu_px,
      (unsigned long long)s.rt24b_hud_gpu_skipped,
      (unsigned long long)s.rt24b_hud_gpu_px_seen,
      (unsigned long long)s.rt26_assemble_calls,
      (unsigned long long)s.rt26_assemble_ok,
      (unsigned long long)s.rt26_assemble_victims,
      (unsigned long long)s.rt26_hot_pinned,
      (unsigned long long)s.rt26_victim_hot,
      (unsigned long long)s.rt26_victim_age_min,
      (unsigned long long)s.rt26_reset_defrag,
      (unsigned long long)s.rt26_refuse_thrash,
      (unsigned long long)s.rt26_variant_evict,
      (unsigned long long)s.rt26_variant_tracker_resets,
      (unsigned long long)s.rt26_hud_redraw_seen,
      (unsigned long long)s.rt26_hud_redraw_skip,
      (unsigned long long)s.rt26_hud_cpu_skip_no_write,
      (unsigned long long)s.rt26_bounds_kill,
      (unsigned long long)s.rt26_held_epoch_mismatch,
      (unsigned long long)s.rt27_hud_skip_overflow,
      (unsigned long long)s.rt27_hud_skip_px,
      (unsigned long long)s.rt27_hud_skip_rects,
      (unsigned long long)s.rt27_hud_skip_scene,
      (unsigned long long)s.rt27_hud_scene_rects,
      (unsigned long long)s.rt27_hud_scene_px,
      (unsigned long long)s.rt27_snap_black_reject,
      (unsigned long long)s.rt27_snap_nz_last,
      (unsigned long long)s.rt27_snap_sampled_last,
      (unsigned long long)(s.rt27_mat_clip_saved_px * 4 / 1024),
      (unsigned long long)s.rt27_mat_partial_calls,
      (unsigned long long)s.rt28_hud_dropped,
      (unsigned long long)s.rt28_hud_evicted,
      (unsigned long long)s.rt28_hud_slice,
      (unsigned long long)s.rt28_hud_deferred,
      (unsigned long long)s.rt28_epochmis_seq,
      (unsigned long long)s.rt28_epochmis_key,
      (unsigned long long)s.rt28_epochmis_invalid,
      (unsigned long long)s.rt28_mat_clip,
      (unsigned long long)s.rt28_mat_full,
      (unsigned long long)s.rt28_mat_clip_px,
      (unsigned long long)s.rt28_mat_total_px,
      (unsigned long long)s.rt28b_hud_retained_skip,
      (unsigned long long)s.rt28b_hud_retained_fail,
      (unsigned long long)s.rt28b_hud_restored,
      (unsigned long long)s.rt28b_hud_consumed_refresh,
      (unsigned long long)s.rt28b_hud_consumed_snapshot,
      (unsigned long long)s.rt28b_hud_discard_epochmis,
      (unsigned long long)s.rt28b_hud_discard_kill,
      (unsigned long long)impl_->held_redraw.rects.size(),
      (unsigned long long)s.rt29_dec_skip_resident,
      (unsigned long long)s.rt29_hot_blocked,
      (unsigned long long)s.rt29_hud_coalesced,
      (unsigned long long)s.rt29_hud_drop_class[0],
      (unsigned long long)s.rt29_hud_drop_class[1],
      (unsigned long long)s.rt29_hud_drop_class[2],
      (unsigned long long)s.rt32_snapblack_held,
      (unsigned long long)s.rt32_snapblack_live,
      (unsigned long long)s.rt36_snap_held_view,
      (unsigned long long)s.rt36_snap_live_view,
      (unsigned long long)s.rt37_mat_before_direct,
      (unsigned long long)s.rt37_mat_fail,
      (unsigned long long)s.rt70_read_mat[0],
      (unsigned long long)s.rt70_read_mat[1],
      (unsigned long long)s.rt70_read_mat[2],
      (unsigned long long)s.rt70_writeonly_mat[0],
      (unsigned long long)s.rt70_writeonly_mat[1],
      (unsigned long long)s.rt70_writeonly_mat[2],
      (unsigned long long)s.rt70_write_exact_sub[0],
      (unsigned long long)s.rt70_write_exact_sub[1],
      (unsigned long long)s.rt70_write_exact_sub[2],
      (unsigned long long)s.rt70_mat_kind[0],
      (unsigned long long)s.rt70_mat_kind[1],
      (unsigned long long)s.rt70_mat_kind[2],
      (unsigned long long)s.rt70_mat_kind[3],
      (unsigned long long)s.rt70_mat_kind[4],
      (unsigned long long)s.rt70_mat_kind[5],
      (unsigned long long)s.rt70_mat_kind[6],
      (unsigned long long)s.rt73_matpartial_cause[0],
      (unsigned long long)s.rt73_matpartial_cause[1],
      (unsigned long long)s.rt73_matpartial_cause[2],
      (unsigned long long)s.rt73_matpartial_cause[3],
      (unsigned long long)s.rt73_cross_full_cause[0],
      (unsigned long long)s.rt73_cross_full_cause[1],
      (unsigned long long)s.rt73_cross_full_cause[2],
      (unsigned long long)s.rt73_cross_full_cause[3],
      (unsigned long long)s.rt73_fb_mat_hit[0],
      (unsigned long long)s.rt73_fb_mat_hit[1],
      (unsigned long long)s.rt73_fb_mat_hit[2],
      (unsigned long long)s.rt73_fb_exact_disjoint_skip,
      (unsigned long long)s.rt73_fb_mat_resident_skip,
      (unsigned long long)s.rt73_fb_mat_decode,
      (unsigned long long)s.rt73_prepfail_reason[1],
      (unsigned long long)s.rt73_prepfail_reason[2],
      (unsigned long long)s.rt73_prepfail_reason[3],
      (unsigned long long)s.rt73_prepfail_reason[4],
      (unsigned long long)s.rt73_prepfail_reason[5],
      (unsigned long long)s.rt73_prepfail_reason[6],
      (unsigned long long)s.rt73_prepfail_reason[7],
      (unsigned long long)s.rt73_prepfail_reason[8],
      (unsigned long long)s.rt73_prepfail_reason[9],
      (unsigned long long)s.rt73_prepfail_reason[10],
      (unsigned long long)s.rt73_prepfail_reason[11],
      (unsigned long long)s.rt73_prepfail_reason[12],
      (unsigned long long)s.rt73_prepfail_reason[13],
      (unsigned long long)s.rt73_boot_seed,
      (unsigned long long)s.rt73_boot_seed_kb,
      (unsigned long long)s.rt73_boot_matall,
      s.rt73_last_prepfail, s.rt73_last_prepfail_fbp,
      s.rt73_last_prepfail_psm);
}


// rt22 log completo (ordem do Joao: mostrar TUDO, agregado
// por janela de 30 presents, sem spam por frame): delta da
// janela + cumulativo + estado + ultimos erros, numa linha
// legivel por secoes. % GPU real nao e acessivel via
// deko3d/libnx: gpu_proxy_pct = fence-busy estimado/janela
// de parede (teto honesto, nao inventado).
int Deko3dSink::format_window(char* buf, int size,
                              uint64_t presents_total) {
  Impl& im = *impl_;
  const Deko3dSinkStats& s = im.stats;
  const uint64_t now_us = uint64_t(
      std::chrono::duration_cast<std::chrono::microseconds>(
          Clock::now().time_since_epoch()).count());
  Impl::WinSnap cur;
  cur.presents = presents_total;
  cur.wall_us = now_us;
  cur.submits = s.submits; cur.tris = s.submit_tris;
  cur.batches = s.batches_accepted; cur.segs = s.agg_segments;
  cur.seed_kb = s.seed_bytes / 1024;
  cur.rb_kb = s.readback_bytes / 1024;
  cur.tex_kb = s.tex_upload_bytes / 1024;
  cur.direct = s.direct_presents; cur.direct_fb = s.direct_fallbacks;
  cur.mat = s.materializes;
  cur.tex_up = s.tex_uploads;
  cur.reupload = s.rt21c_reupload;
  cur.reupload_kb = s.rt21c_reupload_kb;
  cur.evict = s.atlas_evictions;
  cur.alloc_fail = s.rt21c_alloc_fail;
  cur.retry_fail = s.rt21c_retry_fail;
  cur.unprot = s.rt19_retry_unprotected;
  cur.resets = s.atlas_resets;
  cur.tex_hit = s.rt22_tex_hit; cur.tex_miss = s.rt22_tex_miss;
  cur.wait_us = s.wait_us; cur.busy_us = s.rt11_gpu_busy_us_est;
  cur.submit_us = s.submit_us; cur.seed_us = s.seed_us;
  cur.rb_us = s.readback_us; cur.merge_us = s.merge_us;
  cur.tex_copy_us = s.rt15_tex_copy_us;
  cur.rt26_assemble = s.rt26_assemble_calls;
  cur.rt26_assemble_ok = s.rt26_assemble_ok;
  cur.rt26_reset = s.rt26_reset_defrag;
  cur.rt26_refuse = s.rt26_refuse_thrash;
  cur.rt26_variant = s.rt26_variant_evict;
  cur.rt26_victim_hot = s.rt26_victim_hot;
  cur.rt26_hud_seen = s.rt26_hud_redraw_seen;
  cur.rt26_hud_skip = s.rt26_hud_redraw_skip;
  cur.rt26_cpu_skip = s.rt26_hud_cpu_skip_no_write;
  cur.rt27_hud_refresh = s.rt24b_hud_gpu_refresh;
  cur.rt27_snap_black = s.rt27_snap_black_reject;
  cur.rt27_clip_saved_px = s.rt27_mat_clip_saved_px;
  cur.rt27_mat_partial = s.rt27_mat_partial_calls;
  cur.rt28_hud_dropped = s.rt28_hud_dropped;
  cur.rt28_hud_slice = s.rt28_hud_slice;
  cur.rt28_hud_deferred = s.rt28_hud_deferred;
  cur.rt28_epochmis_seq = s.rt28_epochmis_seq;
  cur.rt28_epochmis_key = s.rt28_epochmis_key;
  cur.rt28_epochmis_inv = s.rt28_epochmis_invalid;
  cur.rt28_mat_clip = s.rt28_mat_clip;
  cur.rt28_mat_full = s.rt28_mat_full;
  cur.rt28_snap_partial = s.rt28_snap_partial_reject;
  cur.rt28b_retain_skip = s.rt28b_hud_retained_skip;
  cur.rt28b_retain_fail = s.rt28b_hud_retained_fail;
  cur.rt28b_restored = s.rt28b_hud_restored;
  cur.rt28b_discard_epochmis = s.rt28b_hud_discard_epochmis;
  cur.rt28b_consume_snap = s.rt28b_hud_consumed_snapshot;
  cur.rt28b_discard_kill = s.rt28b_hud_discard_kill;
  cur.rt29_dec_skip = s.rt29_dec_skip_resident;
  cur.rt29_hot_blocked = s.rt29_hot_blocked;
  cur.rt29_tex_dec = s.tex_decodes;
  cur.rt29_hud_coalesced = s.rt29_hud_coalesced;
  cur.rt29_hud_drop0 = s.rt29_hud_drop_class[0];
  cur.rt29_hud_drop1 = s.rt29_hud_drop_class[1];
  cur.rt29_hud_drop2 = s.rt29_hud_drop_class[2];
  cur.rt47b_refused = s.rt47_blend_refused;
  cur.rt47b_segs = s.rt47_blend_refused_segs;
  cur.rt47b_replay_ok = s.rt47b_replay_ok;
  cur.rt47b_replay_fail = s.rt47b_replay_fail;
  cur.rt47b_drawn = s.rt47_blend_drawn_segs;
  cur.rt63_blend_gpu = s.rt63_blend_gpu_segs;
  cur.rt68_exact = s.rt68_exact_segs;
  cur.rt68_copy_kb = s.rt68_exact_copy_kb;
  cur.rt71_copies = s.rt71_exact_copies;
  cur.rt71_skip = s.rt71_exact_skip;
  cur.rt71_alias = s.rt71_alias_page_sub;
  cur.rt71_snap = s.rt71_snap_subrect;
  cur.rt72_foot = s.rt72_foot_exact_saved;
  for (int i = 0; i < gs::kRt73MatPartialCauses; ++i)
    cur.rt73_cause[i] = s.rt73_matpartial_cause[i];
  for (int i = 0; i < 3; ++i) cur.rt73_fb_hit[i] = s.rt73_fb_mat_hit[i];
  cur.rt73_fb_skip = s.rt73_fb_exact_disjoint_skip;
  cur.rt73_fb_res = s.rt73_fb_mat_resident_skip;
  cur.rt73_fb_dec = s.rt73_fb_mat_decode;
  for (int i = 0; i < gs::kRt73PrepareFails; ++i)
    cur.rt73_prep[i] = s.rt73_prepfail_reason[i];
  cur.rt73_boot = s.rt73_boot_seed;
  cur.rt73_boot_kb = s.rt73_boot_seed_kb;
  cur.rt68_wo = s.rt68_wo_barriers;
  cur.rt68_wo_px = s.rt68_wo_sub_px;
  cur.rt68_wo_fb = s.rt68_wo_fallback;
  cur.rt68_wo_skip = s.rt68_wo_skip_noflush;
  cur.rt68_wo_flush = s.rt68_wo_flush;
  cur.rt68_clip_full = s.rt68_clip_full_worth;
  cur.rt68_clip = s.rt68_clip_exact;
  cur.rt68_clip_fb = s.rt68_clip_page_fallback;
  cur.rt68_clip_px = s.rt68_clip_saved_px;
  cur.rt68_seed_skip = s.rt68_seed_skip_exact;
  cur.rt68_seed_dst = s.rt68_seed_dst;
  cur.rt68_seed_gap = s.rt68_seed_gap;
  cur.rt68_snap_ci = s.rt68_snap_copyimage;
  cur.rt68_snap_kb = s.rt68_snap_sample_kb;
  for (int i = 0; i < 5; ++i)
    cur.rt68_ref_class[i] = s.rt68_refusal_px_class[i];
  cur.rt48_cross = s.rt48_order_cross;
  cur.rt48_flush = s.rt48_order_flush;
  cur.rt48_kept = s.rt48_order_kept;
  cur.rt49_fixed = s.rt49_z_fixed;
  cur.rt49_test = s.rt49_z_test;
  cur.rt49_write = s.rt49_z_write;
  cur.rt52_gequal = s.rt52_z_gequal;
  cur.rt52_bias = s.rt52_z_bias;
  cur.rt53_fill = s.rt53_fill_tris;
  cur.rt53_atest_seen = s.rt53_atest_seen;
  cur.rt53_atest_refused = s.rt53_atest_refused;
  cur.rt53_atlas = s.rt53_atlas_rehash;
  cur.rt53_seed = s.rt53_seed_full;
  cur.rt53_ref_merged = s.rt53_refresh_merged;
  cur.rt53_ref_deferred = s.rt53_refresh_deferred;
  cur.rt53_interp = s.rt53_interp_verts;
  cur.rt53_ord_cross = s.rt53_order_cross;
  cur.rt53_ord_flush = s.rt53_order_flush;
  cur.rt53_ord_kept = s.rt53_order_kept;
  cur.rt57_coal_saved = s.rt57_mat_coalesce_saved_px;
  cur.rt57_coal_calls = s.rt57_mat_coalesce_calls;
  cur.rt74_tier3_ok = s.rt74_tier3_ok;
  cur.rt74_tier3_fail = s.rt74_tier3_fail;
  cur.rt74_hot = s.rt74_hot_evict;
  cur.rt74_cache = s.rt74_refuse_cache_hit;
  cur.rt74_var = s.rt74_variant_evict;
  cur.rt74_zskip = s.rt74_fb_zskip;
  cur.rt74_readskip = s.rt74_barrier_read_skip;
  cur.rt74_trim = s.rt74_fb_trim;
  cur.rt75_spr_ref = s.rt75_sprite_exact_refused;
  cur.rt75_varev_blk = s.rt75_varev_blocked_pend;
  cur.rt75_shelf_px = s.rt75_shelf_mat_px;
  cur.rt75_shelf_calls = s.rt75_shelf_mat_calls;
  cur.rt76_barrier_calls = s.rt76_barrier_calls;
  cur.rt76_touch = s.rt76_barrier_touch;
  cur.rt76_no_touch = s.rt76_barrier_no_touch;
  cur.rt76_not_real = s.rt76_barrier_not_real;
  cur.rt76_skip_d = s.rt76_skip_disjoint;
  cur.rt76_skip_wo = s.rt76_skip_writeonly;
  cur.rt76_skip_rd = s.rt76_skip_read_disjoint;
  cur.rt76_mat_p = s.rt76_mat_partial_calls;
  cur.rt76_mat_f = s.rt76_mat_full_calls;
  cur.rt76_dk_full = g_rt76_dk_full.load(
      std::memory_order_relaxed);
  cur.rt76_dk_frag = g_rt76_dk_frag.load(
      std::memory_order_relaxed);
  cur.rt76_dk_submit = g_rt76_dk_submit.load(
      std::memory_order_relaxed);
  cur.rt32_snap_held = s.rt32_snapblack_held;
  cur.rt32_snap_live = s.rt32_snapblack_live;
  for (int i = 0; i < gs::kGpuSinkRefusals; ++i) {
    cur.refusals[i] = s.refusals[i];
    cur.refusal_prims[i] = s.refusal_prims[i];
  }
  const Impl::WinSnap& pr = im.win_snap;
  auto d = [&](uint64_t c, uint64_t o) {
    return pr.valid && c >= o ? c - o : c;
  };
  const uint64_t wall_ms = pr.valid && now_us > pr.wall_us
      ? (now_us - pr.wall_us) / 1000 : 0;
  const uint64_t busy_d = d(cur.busy_us, pr.busy_us);
  // rt76: sem gpu_proxy_pct (idade de fence nao e % GPU).
  const auto occ = im.atlas.occupancy();
  const uint64_t atlas_px = uint64_t(im.atlas.w_) *
                            uint64_t(im.atlas.h_);
  const uint64_t reup_px_win =
      d(cur.reupload_kb, pr.reupload_kb) * 256u;
  GpuTexUploadTracker::Hot hot[3];
  const int nhot = im.tex_upload_tracker.top_hot(hot, 3);
  static const char* kRefuseNames[gs::kGpuSinkRefusals] = {
      "none","empty","toomany","bboxbig","bboxout","z32",
      "zfunc","atest","fbmsk","blendeq","pabe","blendwrap",
      "textoobig","texpsm","dead","notready","tiergate",
      "clamp","spritealign","blendreal","small","feedback",
      "fbzalias","premul"};
  char refuse_buf[1024] = "";
  size_t roff = 0;
  for (int i = 1; i < gs::kGpuSinkRefusals; ++i) {
    const uint64_t dc = d(cur.refusals[i], pr.refusals[i]);
    if (!dc) continue;
    const int w = std::snprintf(
        refuse_buf + roff, sizeof(refuse_buf) - roff,
        "%s%s:%llu/%llu", roff ? "," : "", kRefuseNames[i],
        (unsigned long long)dc,
        (unsigned long long)d(cur.refusal_prims[i],
                              pr.refusal_prims[i]));
    if (w <= 0) break;
    roff += size_t(w);
    if (roff >= sizeof(refuse_buf) - 64) break;
  }
  if (!roff) std::snprintf(refuse_buf, sizeof(refuse_buf), "-");
  char err_buf[512] = "";
  size_t eoff = 0;
  for (int i = 0; i < im.error_ring.n; ++i) {
    const auto& e = im.error_ring.entries[i];
    const int w = std::snprintf(
        err_buf + eoff, sizeof(err_buf) - eoff, "%s%u:%llu@%llu",
        eoff ? "," : "", e.code,
        (unsigned long long)e.count,
        (unsigned long long)e.last_seq);
    if (w <= 0) break;
    eoff += size_t(w);
    if (eoff >= sizeof(err_buf) - 64) break;
  }
  if (!eoff) std::snprintf(err_buf, sizeof(err_buf), "-");
  // rt76 atlas: maior retangulo nao representado (bounded:
  // so calcula com <=512 slots; -1 = nao calculado).
  int64_t rt76_largest_unrep = -1;
  if (im.atlas.slots.size() <= 512) {
    std::vector<GpuRect> have;
    have.reserve(im.atlas.slots.size());
    for (const auto& sl : im.atlas.slots)
      have.push_back(GpuRect{sl.x, sl.y, sl.x + sl.w,
                             sl.y + sl.h});
    rt76_largest_unrep = 0;
    for (const GpuRect& c : gpu_rect_minus_list(
             GpuRect{0, 0, im.atlas.w_, im.atlas.h_}, have))
      rt76_largest_unrep =
          std::max<int64_t>(rt76_largest_unrep, c.area());
  }
  const char* rt76_shelf_motivo =
      occ.unrepresented_px == 0 ? "representado"
      : s.rt75_shelf_mat_calls > 0 ? "materializou_e_sobrou"
                                   : "shelf_nao_lotou_altura";
  const int n = std::snprintf(
      buf, size_t(size),
      "GS-LOGFULL rt76 id=rt76-telemetria win presents=%llu/%llu wall_ms=%llu "
      "wall_valid=%d wall_start_us=%llu wall_end_us=%llu "
      "gpu_fence_age_est_ms=%llu wait_ms_subset=%llu/%llu "
      "submit_ms=%llu seed_ms=%llu rb_ms=%llu merge_ms=%llu "
      "texcopy_ms=%llu draws submits=%llu segs=%llu tris=%llu "
      "verts=%llu batches=%llu direct=%llu/%llu cum=%llu/%llu "
      "seed_kb=%llu rb_kb=%llu tex_kb=%llu "
      "atlas %llux%llu occ_pct=%llu live=%llu free_slots=%llu "
      "live_px=%llu free_px=%llu largest_free=%llu frag_pct=%llu "
      "alloc_ok=%llu alloc_fail=%llu retry_fail=%llu unprot=%llu "
      "evict=%llu evict_px=%llu resets=%llu hit=%llu miss=%llu "
      "tex_up=%llu reupload=%llu/%llukb ws_px=%llu prev=%llu "
      "pend_max=%llu protect_avg=%llu protect_max=%llu "
      "victim=%llx:%dx%d@age%llu hot=%llx:%u/%llukb,"
      "%llx:%u/%llukb,%llx:%u/%llukb "
      "epoch active=%d n=%d e0=%u/%u/%u dirtyb=%llu validr=%llu "
      "dirtyr=%llu rec=%d e1=%u/%u/%u dirtyb=%llu validr=%llu "
      "dirtyr=%llu rec=%d mat=%llu/%llu inval=%llu keychg=%llu "
      "ep2hit=%llu empty_rec=%llu seed_full_kb=%llu "
      "rt23_held=%llu/%llu/%llu/%llu "
      "refuse_win=%s errors=%s state ready=%d dead=%d "
      "bringup=%d last_err=%s "
      "rt24=fenceto%llu/snapwait%llu/%llu/heldwait%llu/%llu/hud%llu/%llu/%llu/skip%llu/seen%llu "
      "rt32=hudgpu%llu/%llu/%llu/skip%llu/seen%llu "
      "asm%llu/%llu hotpin%llu victimhot%llu resetdefrag%llu "
      "refusethrash%llu variantevict%llu hudredraw%llu/%llu "
      "cpuskip%llu bounds%llu epochmis%llu "
      "hudrefresh_win%llu hudskip_ovf%llu/px%llu/rect%llu/scene%llu "
      "snapblack_win%llu matclip_savedkb_win%llu matpartial_win%llu "
      "huddrop_win%llu hudslice_win%llu huddefer_win%llu "
      "epochmis_win%llu/%llu/%llu matclip_win%llu matfull_win%llu "
      "snapblack_partial_win%llu snapcell_min_pct%llu "
      "hudretain_win%llu hudfailretain_win%llu "
      "hudrestore_win%llu huddiscard_epochmis_win%llu "
      "hudsnapconsume_win%llu hudkilldiscard_win%llu "
      "hudpend%llu texdec_win%llu decskip_win%llu "
      "hotblocked_win%llu hudcoal_win%llu "
      "huddrop0_win%llu huddrop1_win%llu huddrop2_win%llu "
      "rt68snap_win=held%llu/live%llu rt68view=held%llu/live%llu "
      "rt68_blend=refused%llu/refused_segs%llu/drawn%llu "
      "rt68_blend_win=refused%llu/segs%llu/replay_ok%llu/replay_fail%llu/drawn%llu "
      "rt68order_win=cross%llu/flush%llu/kept%llu "
      "rt68z_win=fixed%llu/test%llu/write%llu "
      "rt68_bias_win=gequal%llu/bias%llu "
      "rt53all_win=fill%llu/atest%llu/%llu/atlas%llu/seed%llu/refresh%llu/%llu/interp%llu/order%llu/%llu/%llu "
      "rt68_all_win=coal_saved_px%llu/coal_calls%llu "
      "rt68_blendgpu_win=gpu_segs%llu/exact_segs%llu/amplo_segs%llu/unsafe_drawn%llu/seed_kb%llu/rb_kb%llu/copy_kb%llu "
      "rt68res_win=depth%llu/fill%llu/uv%llu/order%llu/%llu/heldageBounded180/crop4 "
      "rt68quad_win=wo%llu/wo_px%llu/wo_fb%llu/wo_skip%llu/wo_flush%llu/clip%llu/clip_fb%llu/clip_full%llu/clip_saved_px%llu/seed_skip%llu/seed_dst%llu/seed_gap%llu/snap_ci%llu/snap_sample_kb%llu/snap_nz_pct%llu/refpx%llu,%llu,%llu,%llu,%llu "
      "rt68mat=%llu/fail%llu "
      "rt70auth=hudblocked%llu/held%llu/fullmat%llu,%llu,%llu,%llu/hudrefresh%llu/hudgpu%llu "
      "rt71_win=copies%llu/skip%llu/aliaspage%llu/snapsub%llu "
      "rt72_win=footexact%llu "
      "rt73_win=matfb%llu/matrefuse%llu/matbarrier%llu/matwo%llu/"
      "fbnohit%llu/fbsnap%llu/fbplane%llu/exactskip%llu/"
      "residentskip%llu/decode%llu/prepfail%llu/noepoch%llu/"
      "wrongkey%llu/staleempty%llu/bootseed%llu/bootkb%llu "
      "rt74_win=tier3ok%llu/tier3fail%llu/hotevict%llu/"
      "refcache%llu/varevict%llu/fbzskip%llu/readskip%llu/"
      "fbtrim%llu "
      "rt75_win=sprite_exact_refused%llu/varev_blocked_pend%llu/"
      "shelf_mat_px%llu/shelf_mat_calls%llu/unrep_px%llu/"
      "crash_watch_seq%llu/crash_watch_submits%llu "
      "rt76=barrier_calls%llu/touch%llu/no_touch%llu/"
      "not_real%llu/skip_disjoint%llu/skip_writeonly%llu/"
      "skip_read_disjoint%llu/mat_partial%llu/mat_full%llu/"
      "mat_partial_pages%llu/mat_full_reason%llu,%llu,%llu,%llu/"
      "dk_barrier_full_cum%llu/dk_barrier_fragments_cum%llu/"
      "dk_submit_cum%llu/dk_barrier_full_win%llu/"
      "dk_barrier_fragments_win%llu/dk_submit_win%llu/"
      "mat_count%llu/mat_total_us%llu/mat_avg_us%llu/"
      "mat_max_us%llu/merge_calls%llu/merge_total_us%llu/"
      "merge_avg_us%llu/merge_max_us%llu/"
      "rb_total_us_incl%llu/rb_encode_us%llu/rb_submit_us%llu/"
      "rb_fence_wait_us%llu/rb_copy_us%llu/rb_chunks%llu/"
      "rb_max_us%llu/fence_wait_us_subset%llu/"
      "fence_wait_n%llu/fence_wait_max_us%llu/"
      "gpu_fence_age_est_us_cum%llu/submit_us_incl%llu/"
      "seed_us_subset%llu/texcopy_us_subset%llu/"
      "atlas_live_px%llu/atlas_free_rep_px%llu/"
      "atlas_unrep_px%llu/atlas_total_px%llu/atlas_sum_ok%llu/"
      "atlas_largest_free_rep_px%llu/"
      "atlas_largest_unrep_px%lld/shelf_x%d/shelf_y%d/"
      "shelf_h%d/shelf_mat_calls%llu/shelf_mat_px%llu/"
      "shelf_nao_mat_motivo%s",
      (unsigned long long)d(cur.presents, pr.presents),
      (unsigned long long)presents_total,
      (unsigned long long)wall_ms,
      pr.valid ? 1 : 0,
      (unsigned long long)(pr.valid ? pr.wall_us : 0),
      (unsigned long long)now_us,
      (unsigned long long)(busy_d / 1000),
      (unsigned long long)(d(cur.wait_us, pr.wait_us) / 1000),
      (unsigned long long)(s.wait_max_us / 1000),
      (unsigned long long)(d(cur.submit_us, pr.submit_us) / 1000),
      (unsigned long long)(d(cur.seed_us, pr.seed_us) / 1000),
      (unsigned long long)(d(cur.rb_us, pr.rb_us) / 1000),
      (unsigned long long)(d(cur.merge_us, pr.merge_us) / 1000),
      (unsigned long long)(d(cur.tex_copy_us, pr.tex_copy_us) / 1000),
      (unsigned long long)d(cur.submits, pr.submits),
      (unsigned long long)d(cur.segs, pr.segs),
      (unsigned long long)d(cur.tris, pr.tris),
      (unsigned long long)(d(cur.tris, pr.tris) * 3u),
      (unsigned long long)d(cur.batches, pr.batches),
      (unsigned long long)d(cur.direct, pr.direct),
      (unsigned long long)d(cur.direct_fb, pr.direct_fb),
      (unsigned long long)s.direct_presents,
      (unsigned long long)s.direct_fallbacks,
      (unsigned long long)d(cur.seed_kb, pr.seed_kb),
      (unsigned long long)d(cur.rb_kb, pr.rb_kb),
      (unsigned long long)d(cur.tex_kb, pr.tex_kb),
      (unsigned long long)im.atlas.w_,
      (unsigned long long)im.atlas.h_,
      (unsigned long long)gpu_pct_of(occ.live_px, atlas_px),
      (unsigned long long)occ.live_slots,
      (unsigned long long)occ.free_slots,
      (unsigned long long)occ.live_px,
      (unsigned long long)occ.free_px,
      (unsigned long long)occ.largest_free_px,
      (unsigned long long)gpu_atlas_frag_pct(
          occ.free_px, occ.largest_free_px),
      (unsigned long long)im.atlas.alloc_ok,
      (unsigned long long)d(cur.alloc_fail, pr.alloc_fail),
      (unsigned long long)d(cur.retry_fail, pr.retry_fail),
      (unsigned long long)d(cur.unprot, pr.unprot),
      (unsigned long long)d(cur.evict, pr.evict),
      (unsigned long long)im.atlas.evict_px,
      (unsigned long long)d(cur.resets, pr.resets),
      (unsigned long long)d(cur.tex_hit, pr.tex_hit),
      (unsigned long long)d(cur.tex_miss, pr.tex_miss),
      (unsigned long long)d(cur.tex_up, pr.tex_up),
      (unsigned long long)d(cur.reupload, pr.reupload),
      (unsigned long long)d(cur.reupload_kb, pr.reupload_kb),
      (unsigned long long)gpu_working_set_px(occ.live_px,
                                             reup_px_win),
      (unsigned long long)im.prev_texes.size(),
      (unsigned long long)s.rt22_pend_max,
      (unsigned long long)(s.rt22_protect_calls
          ? s.rt22_protect_sum / s.rt22_protect_calls : 0),
      (unsigned long long)s.rt22_protect_max,
      (unsigned long long)(im.atlas.last_victim_key & 0xFFFFFFu),
      im.atlas.last_victim_w, im.atlas.last_victim_h,
      (unsigned long long)im.atlas.last_victim_age,
      (unsigned long long)(nhot > 0 ? hot[0].key & 0xFFFFFFu : 0),
      nhot > 0 ? hot[0].count : 0u,
      (unsigned long long)(nhot > 0 ? hot[0].px / 256u : 0),
      (unsigned long long)(nhot > 1 ? hot[1].key & 0xFFFFFFu : 0),
      nhot > 1 ? hot[1].count : 0u,
      (unsigned long long)(nhot > 1 ? hot[1].px / 256u : 0),
      (unsigned long long)(nhot > 2 ? hot[2].key & 0xFFFFFFu : 0),
      nhot > 2 ? hot[2].count : 0u,
      (unsigned long long)(nhot > 2 ? hot[2].px / 256u : 0),
      im.active_, im.epochs_,
      im.rt_[0].fbp, im.rt_[0].frame_psm, im.rt_[0].zbp,
      (unsigned long long)im.dirty_batches_[0],
      (unsigned long long)im.rt_[0].color_valid_rects.size(),
      (unsigned long long)im.rt_[0].dirty_rects.size(),
      im.empty_recoverable_[0] ? 1 : 0,
      im.rt_[1].fbp, im.rt_[1].frame_psm, im.rt_[1].zbp,
      (unsigned long long)im.dirty_batches_[1],
      (unsigned long long)im.rt_[1].color_valid_rects.size(),
      (unsigned long long)im.rt_[1].dirty_rects.size(),
      im.empty_recoverable_[1] ? 1 : 0,
      (unsigned long long)d(cur.mat, pr.mat),
      (unsigned long long)s.materializes,
      (unsigned long long)s.invalidations,
      (unsigned long long)s.key_changes,
      (unsigned long long)s.epoch2_hits,
      (unsigned long long)s.rt22_empty_recovered,
      (unsigned long long)s.rt22_seed_full_kb,
      (unsigned long long)s.rt23_held_snapshots,
      (unsigned long long)s.rt23_held_presents,
      (unsigned long long)(s.rt23_held_copy_us / 1000),
      (unsigned long long)s.rt23_held_alloc_ok,
      refuse_buf, err_buf, s.ready ? 1 : 0, s.dead ? 1 : 0,
      s.bringup, im.error ? im.error : "-",
      (unsigned long long)s.rt24_fence_timeouts,
      (unsigned long long)(s.rt24_snap_wait_us / 1000),
      (unsigned long long)(s.rt24_snap_wait_max_us / 1000),
      (unsigned long long)(s.rt24_held_wait_us / 1000),
      (unsigned long long)(s.rt24_held_wait_max_us / 1000),
      (unsigned long long)s.rt24_hud_refresh,
      (unsigned long long)s.rt24_hud_strips,
      (unsigned long long)s.rt24_hud_px,
      (unsigned long long)s.rt24_hud_skipped,
      (unsigned long long)s.rt24_hud_strip_px_seen,
      (unsigned long long)s.rt24b_hud_gpu_refresh,
      (unsigned long long)s.rt24b_hud_gpu_rects,
      (unsigned long long)s.rt24b_hud_gpu_px,
      (unsigned long long)s.rt24b_hud_gpu_skipped,
      (unsigned long long)s.rt24b_hud_gpu_px_seen,
      (unsigned long long)d(cur.rt26_assemble, pr.rt26_assemble),
      (unsigned long long)d(cur.rt26_assemble_ok,
                             pr.rt26_assemble_ok),
      (unsigned long long)s.rt26_hot_pinned,
      (unsigned long long)d(cur.rt26_victim_hot,
                             pr.rt26_victim_hot),
      (unsigned long long)d(cur.rt26_reset, pr.rt26_reset),
      (unsigned long long)d(cur.rt26_refuse, pr.rt26_refuse),
      (unsigned long long)d(cur.rt26_variant, pr.rt26_variant),
      (unsigned long long)d(cur.rt26_hud_seen, pr.rt26_hud_seen),
      (unsigned long long)d(cur.rt26_hud_skip, pr.rt26_hud_skip),
      (unsigned long long)d(cur.rt26_cpu_skip, pr.rt26_cpu_skip),
      (unsigned long long)s.rt26_bounds_kill,
      (unsigned long long)s.rt26_held_epoch_mismatch,
      (unsigned long long)d(cur.rt27_hud_refresh,
                             pr.rt27_hud_refresh),
      (unsigned long long)s.rt27_hud_skip_overflow,
      (unsigned long long)s.rt27_hud_skip_px,
      (unsigned long long)s.rt27_hud_skip_rects,
      (unsigned long long)s.rt27_hud_skip_scene,
      (unsigned long long)d(cur.rt27_snap_black,
                             pr.rt27_snap_black),
      (unsigned long long)(d(cur.rt27_clip_saved_px,
                              pr.rt27_clip_saved_px) * 4 / 1024),
      (unsigned long long)d(cur.rt27_mat_partial,
                             pr.rt27_mat_partial),
      (unsigned long long)d(cur.rt28_hud_dropped,
                            pr.rt28_hud_dropped),
      (unsigned long long)d(cur.rt28_hud_slice,
                            pr.rt28_hud_slice),
      (unsigned long long)d(cur.rt28_hud_deferred,
                            pr.rt28_hud_deferred),
      (unsigned long long)d(cur.rt28_epochmis_seq,
                            pr.rt28_epochmis_seq),
      (unsigned long long)d(cur.rt28_epochmis_key,
                            pr.rt28_epochmis_key),
      (unsigned long long)d(cur.rt28_epochmis_inv,
                            pr.rt28_epochmis_inv),
      (unsigned long long)d(cur.rt28_mat_clip,
                            pr.rt28_mat_clip),
      (unsigned long long)d(cur.rt28_mat_full,
                            pr.rt28_mat_full),
      (unsigned long long)d(cur.rt28_snap_partial,
                            pr.rt28_snap_partial),
      (unsigned long long)s.rt28_snap_cell_min_pct,
      (unsigned long long)d(cur.rt28b_retain_skip,
                            pr.rt28b_retain_skip),
      (unsigned long long)d(cur.rt28b_retain_fail,
                            pr.rt28b_retain_fail),
      (unsigned long long)d(cur.rt28b_restored,
                            pr.rt28b_restored),
      (unsigned long long)d(cur.rt28b_discard_epochmis,
                            pr.rt28b_discard_epochmis),
      (unsigned long long)d(cur.rt28b_consume_snap,
                            pr.rt28b_consume_snap),
      (unsigned long long)d(cur.rt28b_discard_kill,
                            pr.rt28b_discard_kill),
      (unsigned long long)im.held_redraw.rects.size(),
      (unsigned long long)d(cur.rt29_tex_dec, pr.rt29_tex_dec),
      (unsigned long long)d(cur.rt29_dec_skip, pr.rt29_dec_skip),
      (unsigned long long)d(cur.rt29_hot_blocked,
                            pr.rt29_hot_blocked),
      (unsigned long long)d(cur.rt29_hud_coalesced,
                            pr.rt29_hud_coalesced),
      (unsigned long long)d(cur.rt29_hud_drop0, pr.rt29_hud_drop0),
      (unsigned long long)d(cur.rt29_hud_drop1, pr.rt29_hud_drop1),
      (unsigned long long)d(cur.rt29_hud_drop2, pr.rt29_hud_drop2),
      (unsigned long long)d(cur.rt32_snap_held, pr.rt32_snap_held),
      (unsigned long long)d(cur.rt32_snap_live, pr.rt32_snap_live),
      (unsigned long long)s.rt36_snap_held_view,
      (unsigned long long)s.rt36_snap_live_view,
      (unsigned long long)s.rt47_blend_refused,
      (unsigned long long)s.rt47_blend_refused_segs,
      (unsigned long long)s.rt47_blend_drawn_segs,
      (unsigned long long)d(cur.rt47b_refused, pr.rt47b_refused),
      (unsigned long long)d(cur.rt47b_segs, pr.rt47b_segs),
      (unsigned long long)d(cur.rt47b_replay_ok,
                            pr.rt47b_replay_ok),
      (unsigned long long)d(cur.rt47b_replay_fail,
                            pr.rt47b_replay_fail),
      (unsigned long long)d(cur.rt47b_drawn, pr.rt47b_drawn),
      (unsigned long long)d(cur.rt48_cross, pr.rt48_cross),
      (unsigned long long)d(cur.rt48_flush, pr.rt48_flush),
      (unsigned long long)d(cur.rt48_kept, pr.rt48_kept),
      (unsigned long long)d(cur.rt49_fixed, pr.rt49_fixed),
      (unsigned long long)d(cur.rt49_test, pr.rt49_test),
      (unsigned long long)d(cur.rt49_write, pr.rt49_write),
      (unsigned long long)d(cur.rt52_gequal, pr.rt52_gequal),
      (unsigned long long)d(cur.rt52_bias, pr.rt52_bias),
      (unsigned long long)d(cur.rt53_fill, pr.rt53_fill),
      (unsigned long long)d(cur.rt53_atest_seen, pr.rt53_atest_seen),
      (unsigned long long)d(cur.rt53_atest_refused, pr.rt53_atest_refused),
      (unsigned long long)d(cur.rt53_atlas, pr.rt53_atlas),
      (unsigned long long)d(cur.rt53_seed, pr.rt53_seed),
      (unsigned long long)d(cur.rt53_ref_merged, pr.rt53_ref_merged),
      (unsigned long long)d(cur.rt53_ref_deferred, pr.rt53_ref_deferred),
      (unsigned long long)d(cur.rt53_interp, pr.rt53_interp),
      (unsigned long long)d(cur.rt53_ord_cross, pr.rt53_ord_cross),
      (unsigned long long)d(cur.rt53_ord_flush, pr.rt53_ord_flush),
      (unsigned long long)d(cur.rt53_ord_kept, pr.rt53_ord_kept),
      (unsigned long long)d(cur.rt57_coal_saved, pr.rt57_coal_saved),
      (unsigned long long)d(cur.rt57_coal_calls, pr.rt57_coal_calls),
      (unsigned long long)(d(cur.rt63_blend_gpu, pr.rt63_blend_gpu) +
                           d(cur.rt68_exact, pr.rt68_exact)),
      (unsigned long long)d(cur.rt68_exact, pr.rt68_exact),
      (unsigned long long)d(cur.rt63_blend_gpu, pr.rt63_blend_gpu),
      (unsigned long long)d(cur.rt47b_drawn, pr.rt47b_drawn),
      (unsigned long long)d(cur.seed_kb, pr.seed_kb),
      (unsigned long long)d(cur.rb_kb, pr.rb_kb),
      (unsigned long long)d(cur.rt68_copy_kb, pr.rt68_copy_kb),
      (unsigned long long)d(cur.rt52_bias, pr.rt52_bias),
      (unsigned long long)d(cur.rt53_fill, pr.rt53_fill),
      (unsigned long long)d(cur.rt53_interp, pr.rt53_interp),
      (unsigned long long)d(cur.rt53_ord_flush, pr.rt53_ord_flush),
      (unsigned long long)d(cur.rt53_ord_cross, pr.rt53_ord_cross),
      (unsigned long long)d(cur.rt68_wo, pr.rt68_wo),
      (unsigned long long)d(cur.rt68_wo_px, pr.rt68_wo_px),
      (unsigned long long)d(cur.rt68_wo_fb, pr.rt68_wo_fb),
      (unsigned long long)d(cur.rt68_wo_skip, pr.rt68_wo_skip),
      (unsigned long long)d(cur.rt68_wo_flush, pr.rt68_wo_flush),
      (unsigned long long)d(cur.rt68_clip, pr.rt68_clip),
      (unsigned long long)d(cur.rt68_clip_fb, pr.rt68_clip_fb),
      (unsigned long long)d(cur.rt68_clip_full, pr.rt68_clip_full),
      (unsigned long long)d(cur.rt68_clip_px, pr.rt68_clip_px),
      (unsigned long long)d(cur.rt68_seed_skip, pr.rt68_seed_skip),
      (unsigned long long)d(cur.rt68_seed_dst, pr.rt68_seed_dst),
      (unsigned long long)d(cur.rt68_seed_gap, pr.rt68_seed_gap),
      (unsigned long long)d(cur.rt68_snap_ci, pr.rt68_snap_ci),
      (unsigned long long)d(cur.rt68_snap_kb, pr.rt68_snap_kb),
      (unsigned long long)s.rt68_snap_nz_pct,
      (unsigned long long)d(cur.rt68_ref_class[0], pr.rt68_ref_class[0]),
      (unsigned long long)d(cur.rt68_ref_class[1], pr.rt68_ref_class[1]),
      (unsigned long long)d(cur.rt68_ref_class[2], pr.rt68_ref_class[2]),
      (unsigned long long)d(cur.rt68_ref_class[3], pr.rt68_ref_class[3]),
      (unsigned long long)d(cur.rt68_ref_class[4], pr.rt68_ref_class[4]),
      (unsigned long long)s.rt37_mat_before_direct,
      (unsigned long long)s.rt37_mat_fail,
      (unsigned long long)s.rt69_hud_refresh_blocked,
      (unsigned long long)s.rt69_held_presents,
      (unsigned long long)s.rt69_full_mat_ceiling[0],
      (unsigned long long)s.rt69_full_mat_ceiling[1],
      (unsigned long long)s.rt69_full_mat_ceiling[2],
      (unsigned long long)s.rt69_full_mat_ceiling[3],
      (unsigned long long)s.rt24_hud_refresh,
      (unsigned long long)s.rt24b_hud_gpu_refresh,
      (unsigned long long)d(cur.rt71_copies, pr.rt71_copies),
      (unsigned long long)d(cur.rt71_skip, pr.rt71_skip),
      (unsigned long long)d(cur.rt71_alias, pr.rt71_alias),
      (unsigned long long)d(cur.rt71_snap, pr.rt71_snap),
      (unsigned long long)d(cur.rt72_foot, pr.rt72_foot),
      (unsigned long long)d(cur.rt73_cause[0], pr.rt73_cause[0]),
      (unsigned long long)d(cur.rt73_cause[1], pr.rt73_cause[1]),
      (unsigned long long)d(cur.rt73_cause[2], pr.rt73_cause[2]),
      (unsigned long long)d(cur.rt73_cause[3], pr.rt73_cause[3]),
      (unsigned long long)d(cur.rt73_fb_hit[0], pr.rt73_fb_hit[0]),
      (unsigned long long)d(cur.rt73_fb_hit[1], pr.rt73_fb_hit[1]),
      (unsigned long long)d(cur.rt73_fb_hit[2], pr.rt73_fb_hit[2]),
      (unsigned long long)d(cur.rt73_fb_skip, pr.rt73_fb_skip),
      (unsigned long long)d(cur.rt73_fb_res, pr.rt73_fb_res),
      (unsigned long long)d(cur.rt73_fb_dec, pr.rt73_fb_dec),
      (unsigned long long)(d(cur.direct_fb, pr.direct_fb)),
      (unsigned long long)d(cur.rt73_prep[6], pr.rt73_prep[6]),
      (unsigned long long)d(cur.rt73_prep[7], pr.rt73_prep[7]),
      (unsigned long long)d(cur.rt73_prep[11], pr.rt73_prep[11]),
      (unsigned long long)d(cur.rt73_boot, pr.rt73_boot),
      (unsigned long long)d(cur.rt73_boot_kb, pr.rt73_boot_kb),
      (unsigned long long)d(cur.rt74_tier3_ok, pr.rt74_tier3_ok),
      (unsigned long long)d(cur.rt74_tier3_fail,
                            pr.rt74_tier3_fail),
      (unsigned long long)d(cur.rt74_hot, pr.rt74_hot),
      (unsigned long long)d(cur.rt74_cache, pr.rt74_cache),
      (unsigned long long)d(cur.rt74_var, pr.rt74_var),
      (unsigned long long)d(cur.rt74_zskip, pr.rt74_zskip),
      (unsigned long long)d(cur.rt74_readskip, pr.rt74_readskip),
      (unsigned long long)d(cur.rt74_trim, pr.rt74_trim),
      (unsigned long long)d(cur.rt75_spr_ref, pr.rt75_spr_ref),
      (unsigned long long)d(cur.rt75_varev_blk,
                            pr.rt75_varev_blk),
      (unsigned long long)d(cur.rt75_shelf_px, pr.rt75_shelf_px),
      (unsigned long long)d(cur.rt75_shelf_calls,
                            pr.rt75_shelf_calls),
      (unsigned long long)occ.unrepresented_px,
      (unsigned long long)im.seq,
      (unsigned long long)s.submits,
      (unsigned long long)d(cur.rt76_barrier_calls,
                            pr.rt76_barrier_calls),
      (unsigned long long)d(cur.rt76_touch, pr.rt76_touch),
      (unsigned long long)d(cur.rt76_no_touch,
                            pr.rt76_no_touch),
      (unsigned long long)d(cur.rt76_not_real,
                            pr.rt76_not_real),
      (unsigned long long)d(cur.rt76_skip_d, pr.rt76_skip_d),
      (unsigned long long)d(cur.rt76_skip_wo,
                            pr.rt76_skip_wo),
      (unsigned long long)d(cur.rt76_skip_rd,
                            pr.rt76_skip_rd),
      (unsigned long long)d(cur.rt76_mat_p, pr.rt76_mat_p),
      (unsigned long long)d(cur.rt76_mat_f, pr.rt76_mat_f),
      (unsigned long long)s.rt76_mat_partial_pages,
      (unsigned long long)s.rt76_mat_full_reason[0],
      (unsigned long long)s.rt76_mat_full_reason[1],
      (unsigned long long)s.rt76_mat_full_reason[2],
      (unsigned long long)s.rt76_mat_full_reason[3],
      (unsigned long long)cur.rt76_dk_full,
      (unsigned long long)cur.rt76_dk_frag,
      (unsigned long long)cur.rt76_dk_submit,
      (unsigned long long)d(cur.rt76_dk_full,
                            pr.rt76_dk_full),
      (unsigned long long)d(cur.rt76_dk_frag,
                            pr.rt76_dk_frag),
      (unsigned long long)d(cur.rt76_dk_submit,
                            pr.rt76_dk_submit),
      (unsigned long long)s.materializes,
      (unsigned long long)s.materialize_us,
      (unsigned long long)(s.materializes
          ? s.materialize_us / s.materializes : 0),
      (unsigned long long)s.materialize_max_us,
      (unsigned long long)s.rt76_merge_calls,
      (unsigned long long)s.merge_us,
      (unsigned long long)(s.rt76_merge_calls
          ? s.merge_us / s.rt76_merge_calls : 0),
      (unsigned long long)s.rt76_merge_max_us,
      (unsigned long long)s.readback_us,
      (unsigned long long)s.rt76_rb_encode_us,
      (unsigned long long)s.rt76_rb_submit_us,
      (unsigned long long)s.rt76_rb_fence_wait_us,
      (unsigned long long)s.rt76_rb_copy_us,
      (unsigned long long)s.rt76_rb_chunks,
      (unsigned long long)s.rt76_rb_max_us,
      (unsigned long long)s.wait_us,
      (unsigned long long)s.rt76_fence_wait_n,
      (unsigned long long)s.rt76_fence_wait_max_us,
      (unsigned long long)s.rt11_gpu_busy_us_est,
      (unsigned long long)s.submit_us,
      (unsigned long long)s.seed_us,
      (unsigned long long)s.rt15_tex_copy_us,
      (unsigned long long)occ.live_px,
      (unsigned long long)occ.free_px,
      (unsigned long long)occ.unrepresented_px,
      (unsigned long long)atlas_px,
      (unsigned long long)(rt76::atlas_sum_closed(
          occ.live_px, occ.free_px, occ.unrepresented_px,
          atlas_px) ? 1 : 0),
      (unsigned long long)occ.largest_free_px,
      (long long)rt76_largest_unrep,
      im.atlas.shelf_x, im.atlas.shelf_y, im.atlas.shelf_h,
      (unsigned long long)s.rt75_shelf_mat_calls,
      (unsigned long long)s.rt75_shelf_mat_px,
      rt76_shelf_motivo);
  cur.valid = true;
  im.win_snap = cur;
  return n;
}

// Chave da textura p/ agregado/cache: campos que mudam o texel
// decodificado + hash da CLUT quando indexada. Conteudo da VRAM
// sob a mesma chave so muda via barreira CpuPrim/Xfer (que
// invalida o cache) ou caminho legado (idem).
static uint64_t tex_key_of(const GpuDrawPlan& plan, const Clut* clut,
                           const uint32_t* vram_words,
                           bool with_content = true) {
  const auto& t = plan.texture;
  uint64_t h = 1469598103934665603ull;
  auto mix = [&h](uint64_t v) {
    h ^= v;
    h *= 1099511628211ull;
  };
  mix(t.tex0.tbp0); mix(t.tex0.tbw); mix(t.tex0.psm);
  mix(t.tex0.tw); mix(t.tex0.th);
  // tfx/tcc/clamp sao por segmento (shader); cbp nao muda o
  // texel com snapshot CLUT: fora da chave (falso miss rt6).
  mix(t.tex0.cpsm); mix(t.tex0.csa);
  mix(uint32_t(t.crop_x)); mix(uint32_t(t.crop_y));
  mix(uint32_t(t.upload_w())); mix(uint32_t(t.upload_h()));
  mix(t.texa.ta0); mix(t.texa.ta1); mix(t.texa.aem ? 1 : 0);
  mix(t.alpha_ff ? 1 : 0);
  if (clut) {
    // So entradas usadas: T4/T4H 16 do CSA, T8/T8H 256.
    // Hash das 512 invalidava por paleta vizinha (log 4hrq
    // tex_dec=754 p/ 776 submits).
    const uint32_t psm = t.tex0.psm;
    if (psm == sw::PSMT4 || psm == sw::PSMT4HL || psm == sw::PSMT4HH) {
      const uint32_t csa_eff =
          (t.tex0.cpsm == 0) ? (t.tex0.csa & 15u) : (t.tex0.csa & 31u);
      for (uint32_t i = 0; i < 16; ++i)
        mix(clut->e[(csa_eff * 16u + i) & 511u]);
    } else {
      for (int i = 0; i < 256; ++i) mix(clut->e[i]);
    }
  }
  // Conteudo da fonte: cache sobrevive a barreira/replay/epoch
  // (log qhgu tex_hit=0, upload 4MB/submit); conteudo mudou =
  // chave mudou = re-decode. Nunca hit velho.
  if (with_content) mix(gpu_tex_content_hash(vram_words, t));
  return h;
}

// Aceita o plano no agregado do RT residente. None = aceito
// (materializa na barreira real); outro = recusa contada pelo
// chamador e replay CPU deste batch (dirty anterior ja foi
// materializado se a recusa exigiu troca de chave/flush).
GpuSinkRefusal Deko3dSink::Impl::add_plan(const GpuDrawPlan& plan,
                                          const Clut* clut) {
  if (!stats.ready) return GpuSinkRefusal::NotReady;
  if (stats.dead) return GpuSinkRefusal::Dead;
  const GpuSinkRefusal valid = gpu_plan_validate(plan);
  if (valid != GpuSinkRefusal::None) return valid;
  // rt68 residente completo (ordem Joao): blend real valido
  // DESENHA exato no RT via feedback GPU (0x44/premul/Ad/
  // PABE/COLCLAMP inclusos, sem materialize/replay/reseed);
  // recusa so equacao invalida ou feedback sem alloc.
  // exact_segs>0 prova desenho; unsafe=0.
  {
    uint64_t real_segs = 0;
    for (const GpuSegState& g : plan.tri_segs)
      if (gpu_rt68_blend_refuse(g.abe, g.alpha_reg) ||
          (!feedback_ok &&
           gpu_rt68_blend_exact_needed(g.abe, g.alpha_reg)))
        ++real_segs;
    if (real_segs > 0) {
      ++stats.rt47_blend_refused;
      stats.rt47_blend_refused_segs += real_segs;
      return GpuSinkRefusal::BlendReal;
    }
  }
  // rt75 defesa: sprite dual C>128 nunca entra no exact
  // feedback (snapshot pre-seg embaralha menu/HUD/Capcom);
  // o gate do core ja manda CPU, aqui recusa contada p/
  // replay CPU se algum caminho desviar. Tri segue exact.
  if (plan.sprite_quads && stats.rt11_blend_c128_ok == 0) {
    uint64_t spr_dual = 0;
    for (const GpuSegState& g : plan.tri_segs)
      if (gs_alpha_blend_class(g.abe, g.alpha_reg,
                               plan.frame_psm) == 1)
        ++spr_dual;
    if (spr_dual > 0) {
      ++stats.rt75_sprite_exact_refused;
      return GpuSinkRefusal::BlendReal;
    }
  }
  // rt53 causa3 atest x early-Z: batch com atest recusa
  // contado, replay CPU bit-exato (discard GPU fora).
  {
    uint64_t atest_segs = 0;
    for (const GpuSegState& g : plan.tri_segs)
      if (gpu_rt53_atest_refuse(g.atest)) ++atest_segs;
    if (atest_segs > 0) {
      stats.rt53_atest_seen += atest_segs;
      stats.rt53_atest_refused += atest_segs;
      return GpuSinkRefusal::Atest;
    }
  }
  // rt11 blend dual C>128: so recusa (replay contado) se a sonda
  // de bringup provou que o Tegra clampa Src1Alpha; sem sonda/
  // sonda ok, alpha 0x44 (maioria) segue na GPU.
  {
    // rt12c: com state_key por classe de blend o batch dual
    // vem isolado; colateral = prims nao-dual arrastadas se
    // algum caminho ainda misturar (contador prova o isolamento).
    uint64_t dual_prims = 0;
    for (const GpuSegState& g : plan.tri_segs) {
      if (!g.abe) continue;
      if (gpu_blend_c_over_128(gpu_blend_state(g.alpha_reg)))
        ++dual_prims;
    }
    if (dual_prims > 0) {
      // rt68: dual C>128 nao recusa mais (feedback exato);
      // contador segue p/ telemetria do dominio 0x44.
      if (false) {
        ++stats.rt11_dual_refused;
        stats.rt12c_dual_refused_prims += dual_prims;
        const uint64_t total = plan.tri_segs.empty()
            ? plan.tris.size() : plan.tri_segs.size();
        if (total > dual_prims)
          stats.rt12c_dual_collateral_prims += total - dual_prims;
        return GpuSinkRefusal::BlendReal;
      }
      stats.rt11_dual_c128_segs += dual_prims;
    }
  }
  const bool indexed = plan.texture.present &&
      (plan.texture.tex0.psm == sw::PSMT8 ||
       plan.texture.tex0.psm == sw::PSMT8H ||
       plan.texture.tex0.psm == sw::PSMT4 ||
       plan.texture.tex0.psm == sw::PSMT4HL ||
       plan.texture.tex0.psm == sw::PSMT4HH);
  if (indexed && !clut) return GpuSinkRefusal::TexPsm;

  const int fb_w = int(std::max<uint32_t>(1, plan.fbw)) * 64;
  const int rx0 = std::max({plan.bx0, plan.scissor.x0, 0});
  const int ry0 = std::max({plan.by0, plan.scissor.y0, 0});
  const int rx1 = std::min({plan.bx1, plan.scissor.x1, fb_w});
  const int ry1 = std::min(plan.by1, plan.scissor.y1);
  if (rx1 <= rx0 || ry1 <= ry0) {
    ++stats.empty_scissor;
    return GpuSinkRefusal::BboxOutsideFb;  // nada a desenhar
  }
  // RT em coords do FB (pixel GS = pixel RT): FB maior que o RT
  // alocado recusa contado, nunca desenha clipado errado.
  if (fb_w > kGpuRtMaxW || ry1 > kGpuRtMaxH)
    return GpuSinkRefusal::BboxTooBig;
  const GpuRect region{rx0, ry0, rx1, ry1};
  bool seed_color =
      gpu_plan_seed_color_needed(plan, rx0, ry0, rx1, ry1);
  // zwrite exige seed de depth nos subrects: merge devolve a
  // bbox inteira e pixel nao coberto pelo tri tem que voltar
  // com o Z da VRAM, nao com lixo do RT (ALWAYS+escrita sem
  // seed corrompia Z fora da cobertura). Full-cover dispensa.
  const bool full_cover =
      gpu_plan_full_cover_quad(plan, rx0, ry0, rx1, ry1);
  bool seed_depth =
      gpu_plan_seed_depth_needed(plan, rx0, ry0, rx1, ry1) ||
      (plan.zwrite && !full_cover && !plan.sprite_quads);
  if (!seed_color) ++stats.seed_skipped;
  // Sub-retangulos = bboxes dos tris n regiao. Seed/merge/hit
  // so neles (log 02rt: uniao fullscreen p/ ~20 tris). Muitos
  // tris ou soma >= regiao: um retangulo so (mesmo custo).
  std::vector<GpuRect> subrects;
  if (plan.tris.size() > 256) {
    subrects.push_back(region);
  } else {
    for (const auto& tri : plan.tris) {
      float mnx = tri[0].x, mxx = tri[0].x;
      float mny = tri[0].y, mxy = tri[0].y;
      for (int i = 1; i < 3; ++i) {
        mnx = std::min(mnx, tri[i].x); mxx = std::max(mxx, tri[i].x);
        mny = std::min(mny, tri[i].y); mxy = std::max(mxy, tri[i].y);
      }
      const GpuRect r{std::max(rx0, int(std::floor(mnx))),
                      std::max(ry0, int(std::floor(mny))),
                      std::min(rx1, int(std::ceil(mxx))),
                      std::min(ry1, int(std::ceil(mxy)))};
      gpu_rects_add(subrects, r, 64);
      // rt18: >32 colapsa p/ regiao de qualquer forma; sair
      // cedo evita O(tris x subrects) a toa (cap era decorativo).
      if (subrects.size() > 32) break;
    }
    if (subrects.empty() || subrects.size() > 32 ||
        gpu_rects_area(subrects) >= region.area()) {
      // rt10: colapso p/ regiao forca seed cor/depth: merge da
      // regiao inteira so e seguro com gap semeado da VRAM
      // (antes: tris>256 sem blend mergeava gap com lixo RT).
      subrects.clear();
      subrects.push_back(region);
      seed_color = true;
      if (plan.zwrite) seed_depth = true;
    }
  }
  if (plan.tris.size() > 256) {
    seed_color = true;
    if (plan.zwrite) seed_depth = true;
  }
  const int64_t useful_px =
      std::min(region.area(), gpu_rects_area(subrects));

  // rt10: teto das listas dirty/valid. Sem teto, combate
  // fragmenta bboxes 3D e add_plan/seed_strips/feedback viram
  // O(n^2) com milhares de rects (hang/crash kgtk). Acima do
  // teto: materializa tudo (keep) e limpa valid -- proximo
  // seed repoe da VRAM autoridade. Semantica identica.
  for (int slot = 0; slot < epochs_; ++slot) {
    stats.max_dirty_rects = std::max<uint64_t>(
        stats.max_dirty_rects,
        std::max(rt_[slot].dirty_rects.size(),
                 rt_[slot].dirty_z_rects.size()));
    stats.max_valid_rects = std::max<uint64_t>(
        stats.max_valid_rects,
        std::max(rt_[slot].color_valid_rects.size(),
                 rt_[slot].depth_valid_rects.size()));
  }
  bool lists_big = false;
  for (int slot = 0; slot < epochs_; ++slot)
    lists_big = lists_big || rt_[slot].max_rect_list() > kRectListMax;
  if (lists_big) {
    if (!materialize_all(true)) return GpuSinkRefusal::Dead;
    for (int slot = 0; slot < epochs_; ++slot)
      rt_[slot].clear_valid();
    ++stats.rect_list_materializes;
  }

  // Feedback (rt9): footprint EXATO (paginas) x dirty exato.
  // rt8 comparava intervalos de paginas e materializava quase
  // sempre (tf5o fbmat=2431/2473). Auto-feedback (footprint x
  // bbox do proprio batch) recusa; footprint x dirty anterior
  // materializa SO os dirty rects que cruzam o footprint
  // (parcial, epoch segue residente) e aceita -- decode le a
  // VRAM ja mergeada nessas paginas, sem replay CPU.
  std::vector<uint32_t> tex_foot;  // rt18: reuso no memo abaixo
  int rt73_fb_mats_pending = 0;  // rt73 mat feedback p/ decode
  if (plan.texture.present) {
    std::vector<uint32_t>& foot = tex_foot;
    gpu_tex_footprint_page_list(plan.texture, foot);
    auto rects_hit = [&](const std::vector<GpuRect>& rects,
                         uint32_t base, uint32_t fbw, uint32_t psm) {
      for (const GpuRect& r : rects)
        if (gpu_rect_hits_pages(r, base, fbw, psm, foot))
          return true;
      return false;
    };
    gs::Rt73FbHit rt73_hit = gs::Rt73FbHit::NoHit;
    {
      // rt16 plano-consciente (prova em gpu_sink_plan.hpp):
      // hit FB so recusa se escreve cor, hit Z so se escreve Z
      // (fbmsk/atest dual-pass considerados nos segmentos);
      // snapshot decode apos materializar footprint e antes do
      // draw == leitura CPU se a fonte nao muda no batch.
      const bool fb_hit =
          rects_hit(subrects, plan.fbp, plan.fbw, plan.frame_psm);
      const bool z_hit =
          rects_hit(subrects, plan.zbp, plan.fbw, plan.zpsm);
      // rt72: conta batch que o footprint do crop quantizado
      // recusaria e o amostrado exato aceita (boot 704x512).
      if (!fb_hit && !z_hit &&
          plan.texture.sample_x1 > plan.texture.sample_x0) {
        GpuTextureUpload crop_only = plan.texture;
        crop_only.sample_x1 = crop_only.sample_x0;
        std::vector<uint32_t> crop_foot;
        gpu_tex_footprint_page_list(crop_only, crop_foot);
        auto crop_hit = [&](uint32_t base, uint32_t psm) {
          for (const GpuRect& r : subrects)
            if (gpu_rect_hits_pages(r, base, plan.fbw, psm,
                                    crop_foot))
              return true;
          return false;
        };
        if (crop_hit(plan.fbp, plan.frame_psm) ||
            crop_hit(plan.zbp, plan.zpsm))
          ++stats.rt72_foot_exact_saved;
      }
      if (fb_hit || z_hit) {
        const bool snap_bbox = gpu_feedback_snapshot_disjoint(
            plan.texture.tex0.tbp0, plan.texture.tex0.tbw,
            plan.texture.tex0.psm, plan.texture.crop_x,
            plan.texture.crop_y, plan.texture.upload_w(),
            plan.texture.upload_h(), plan.fbp, plan.fbw,
            plan.frame_psm, rx0, ry0, rx1, ry1);
        // rt71: crop disjunto dos subrects (gap da bbox nao
        // recusa snapshot exato; refuse_feedback rt70
        // 2265 batches/732480 prims p/ replay CPU).
        const bool snap = snap_bbox ||
            gpu_rt71_snapshot_disjoint_subrects(
                plan.texture.tex0.tbp0, plan.texture.tex0.tbw,
                plan.texture.tex0.psm, plan.texture.crop_x,
                plan.texture.crop_y, plan.texture.upload_w(),
                plan.texture.upload_h(), plan.fbp, plan.fbw,
                plan.frame_psm, subrects);
        if (snap && !snap_bbox) ++stats.rt71_snap_subrect;
        const GpuFeedbackDecision dec = gpu_feedback_plane_decision(
            fb_hit, z_hit, gpu_plan_write_planes(plan), snap);
        if (dec.refuse) {
          stats.rt16_fb_refuse_fbp = plan.fbp;
          stats.rt16_fb_refuse_tbp0 = plan.texture.tex0.tbp0;
          stats.rt16_fb_refuse_psm =
              plan.frame_psm | (uint32_t(plan.texture.tex0.psm) << 8);
          stats.rt16_fb_refuse_bbox[0] = rx0;
          stats.rt16_fb_refuse_bbox[1] = ry0;
          stats.rt16_fb_refuse_bbox[2] = rx1;
          stats.rt16_fb_refuse_bbox[3] = ry1;
          stats.rt16_fb_refuse_crop[0] = plan.texture.crop_x;
          stats.rt16_fb_refuse_crop[1] = plan.texture.crop_y;
          stats.rt16_fb_refuse_crop[2] = plan.texture.upload_w();
          stats.rt16_fb_refuse_crop[3] = plan.texture.upload_h();
          return GpuSinkRefusal::Feedback;
        }
        if (dec.plane_skip) {
          ++stats.rt16_fb_plane_skip;
          rt73_hit = gs::Rt73FbHit::PlaneSkip;
        } else {
          ++stats.rt12_feedback_snapshot;
          rt73_hit = gs::Rt73FbHit::Snapshot;
        }
      }
    }
    uint32_t flo, fhi;
    gpu_tex_footprint_pages(plan.texture, flo, fhi);
    // rt73 exact-disjoint: footprint em paginas x dirty nao
    // prova texel sujo (6qiw: fbmat sem hit dst, decode
    // residente pulado depois). Textura == plano do epoch e
    // amostrado exato disjunto de todo dirty (incl. pend do
    // ativo) = nenhum texel amostrado sujo: pula o parcial.
    // Depth dirty cruzando footprint nunca prova (xor Z).
    bool rt73_exact_skip = false;
    if (plan.texture.sample_x1 > plan.texture.sample_x0 &&
        plan.texture.sample_y1 > plan.texture.sample_y0) {
      const GpuRect sampled{plan.texture.sample_x0,
                            plan.texture.sample_y0,
                            plan.texture.sample_x1,
                            plan.texture.sample_y1};
      bool any_overlap = false, all_proven = true;
      for (int slot = 0; slot < epochs_ && all_proven; ++slot) {
        const GpuResidentState& ert = rt_[slot];
        if (!ert.key_valid) continue;
        std::vector<GpuRect> dirty_all = ert.dirty_rects;
        if (slot == active_)
          for (const Seg& sg : pend_segs)
            dirty_all.insert(dirty_all.end(),
                             sg.subrects.begin(),
                             sg.subrects.end());
        bool color_ov = false, z_ov = false;
        for (const GpuRect& r : dirty_all)
          color_ov = color_ov || gpu_rect_hits_pages(
              r, ert.fbp, ert.fbw, ert.frame_psm, foot);
        for (const GpuRect& r : ert.dirty_z_rects)
          z_ov = z_ov || gpu_rect_hits_pages(
              r, ert.zbp, ert.fbw, ert.zpsm, foot);
        if (!color_ov && !z_ov) continue;
        any_overlap = true;
        // rt74 dois planos: cada plano que cruza o footprint
        // precisa da sua prova disjunta na geometria dele
        // (cor via fbp, depth via zbp/familia Z). Plano que
        // nao cruza nao bloqueia; plano sem prova materializa.
        const bool color_ok = !color_ov ||
            gs::rt74_fb_plane_disjoint(
                plan.texture.tex0.psm, plan.texture.tex0.tbp0,
                plan.texture.tex0.tbw, sampled, ert.fbp,
                ert.fbw, ert.frame_psm, dirty_all.data(),
                dirty_all.size());
        const bool z_ok = !z_ov ||
            gs::rt74_fb_plane_disjoint(
                plan.texture.tex0.psm, plan.texture.tex0.tbp0,
                plan.texture.tex0.tbw, sampled, ert.zbp,
                ert.fbw, ert.zpsm, ert.dirty_z_rects.data(),
                ert.dirty_z_rects.size());
        if (z_ov && z_ok && color_ok)
          ++stats.rt74_fb_zskip;
        if (!color_ok || !z_ok) all_proven = false;
      }
      rt73_exact_skip = any_overlap && all_proven;
    }
    // rt14: parcial ordenado + guard cross-epoch (antes: ordem
    // de slot, parcial sem guard -- mesma classe A-B-A).
    int fb_mats = 0;
    const uint64_t rt73_partial0 = stats.rt27_mat_partial_calls;
    if (rt73_exact_skip) {
      ++stats.rt73_fb_exact_disjoint_skip;
    } else if (!materialize_partial_ordered(
                   foot, &fb_mats, nullptr, false,
                   gs::Rt73MatPartialCause::FeedbackTex)) {
      return GpuSinkRefusal::Dead;
    }
    stats.feedback_materialized += uint64_t(fb_mats);
    rt73_fb_mats_pending = int(stats.rt27_mat_partial_calls -
                               rt73_partial0);
    if (rt73_fb_mats_pending > 0)
      stats.rt73_fb_mat_hit[int(rt73_hit)] +=
          uint64_t(rt73_fb_mats_pending);
    for (int slot = 0; slot < epochs_; ++slot) {
      if (!rt_[slot].key_valid) continue;
      if (fb_mats == 0 && !rt_[slot].dirty.empty()) {
        // Telemetria: o intervalo rt8 teria materializado?
        const GpuRect d = rt_[slot].dirty;
        const int ph = gpu_page_h(rt_[slot].frame_psm);
        const uint32_t lo = rt_[slot].fbp +
            uint32_t(std::max(0, d.y0) / ph) *
                std::max<uint32_t>(1, rt_[slot].fbw) +
            uint32_t(std::max(0, d.x0) >> 6);
        const uint32_t hi = rt_[slot].fbp +
            uint32_t((std::max(1, d.y1) - 1) / ph) *
                std::max<uint32_t>(1, rt_[slot].fbw) +
            uint32_t((std::max(1, d.x1) - 1) >> 6) + 1;
        if (flo < hi && lo < fhi) ++stats.feedback_exact_skip;
      }
    }
  }
  // Epoch alvo (rt8, 2 RTs): ativo casa, outro casa (troca sem
  // materializar), ou slot livre/evict do outro (preserva o
  // ativo p/ alternancia cena<->HUD). Pend flush antes de
  // trocar (submit so, sem readback).
  auto key_match = [&](int slot) {
    return rt_[slot].key_matches(plan.fbp, plan.fbw, plan.zbp,
                                 plan.zpsm, plan.frame_psm);
  };
  const bool key_ok = key_match(active_);
  const int other = epochs_ > 1 ? 1 - active_ : active_;
  const bool other_ok = epochs_ > 1 && key_match(other);
  if (!key_ok && !other_ok && dirty_batches_total() == 0 &&
      !gpu_plan_worth_gpu(plan, useful_px)) {
    const size_t nn = plan.tris.size();
    ++stats.rt17_small_hist[nn <= 1 ? 0 : nn <= 3 ? 1 : nn <= 7 ? 2 : 3];
    return GpuSinkRefusal::SmallBatch;
  }
  if (!key_ok) {
    ++stats.key_changes;
    if (!pend_segs.empty() && !flush_aggregate())
      return GpuSinkRefusal::Dead;
    if (other_ok) {
      // rt11b A-B-A: os dois epochs dirty com paginas cruzadas
      // -> materializa o anterior ANTES das escritas novas no
      // outro, senao merge posterior sobrescreve fora de ordem.
      if (dirty_batches_[active_] > 0 &&
          dirty_batches_[other] > 0) {
        std::vector<uint32_t> pa, pb;
        for (const GpuRect& r : rt_[active_].dirty_rects)
          gpu_rect_pages(r, rt_[active_].fbp, rt_[active_].fbw,
                         rt_[active_].frame_psm, pa);
        for (const GpuRect& r : rt_[active_].dirty_z_rects)
          gpu_rect_pages(r, rt_[active_].zbp, rt_[active_].fbw,
                         rt_[active_].zpsm, pa);
        for (const GpuRect& r : rt_[other].dirty_rects)
          gpu_rect_pages(r, rt_[other].fbp, rt_[other].fbw,
                         rt_[other].frame_psm, pb);
        for (const GpuRect& r : rt_[other].dirty_z_rects)
          gpu_rect_pages(r, rt_[other].zbp, rt_[other].fbw,
                         rt_[other].zpsm, pb);
        std::sort(pa.begin(), pa.end());
        std::sort(pb.begin(), pb.end());
        bool cross = false;
        for (uint32_t pg : pa)
          if (std::binary_search(pb.begin(), pb.end(), pg)) {
            cross = true; break;
          }
        if (cross) {
          if (!materialize_slot(active_, true))
            return GpuSinkRefusal::Dead;
          ++stats.rt11_mat_order_swap;
        }
      }
      active_ = other;
      ++stats.epoch2_hits;
    } else {
      int target = active_;
      if (epochs_ > 1 && rt_[active_].key_valid) target = other;
      if (rt_[target].key_valid) {
        ++stats.epoch_evictions;
        if (!materialize_slot(target, true))
          return GpuSinkRefusal::Dead;
      }
      active_ = target;
      last_draw_seq_[active_] = 0;  // epoch novo, sem escrita
      empty_recoverable_[active_] = false;  // rt22
      rt_[active_].begin_epoch(plan.fbp, plan.fbw, plan.zbp,
                               plan.zpsm, plan.frame_psm);
    }
  }
  // rt19 furo 3 VALID STALE CROSS-EPOCH (gate conservador
  // contado; mecanismo em gpu_sink_plan.hpp): dst do plano
  // (paginas FB+Z dos subrects) x dirty/valid do OUTRO epoch.
  // Dirty cruzado: materializa o outro ANTES deste draw
  // (seed/blend nao le VRAM velha, merge dele nao reverte
  // gap). Valid cruzado: subtrai as paginas do dst do valid
  // do outro (seed seguinte repoe da VRAM; resto residente
  // sobrevive). Pend do ativo nao submetido nao entra: foi
  // gated no add dele; materializar o outro nao flush o pend.
  if (epochs_ > 1) {
    const int other_i = 1 - active_;
    GpuResidentState& ort = rt_[other_i];
    if (ort.key_valid &&
        (!ort.dirty_rects.empty() || !ort.dirty_z_rects.empty() ||
         !ort.color_valid_rects.empty() ||
         !ort.depth_valid_rects.empty())) {
      std::vector<uint32_t> dst_pages;
      for (const GpuRect& r : subrects) {
        gpu_rect_pages(r, plan.fbp, plan.fbw, plan.frame_psm,
                       dst_pages);
        gpu_rect_pages(r, plan.zbp, plan.fbw, plan.zpsm,
                       dst_pages);
      }
      std::sort(dst_pages.begin(), dst_pages.end());
      dst_pages.erase(
          std::unique(dst_pages.begin(), dst_pages.end()),
          dst_pages.end());
      auto crosses = [&](const std::vector<GpuRect>& rects,
                         uint32_t base, uint32_t psm) {
        for (const GpuRect& r : rects)
          if (gpu_rect_hits_pages(r, base, ort.fbw, psm,
                                  dst_pages))
            return true;
        return false;
      };
      const bool dirty_cross =
          crosses(ort.dirty_rects, ort.fbp, ort.frame_psm) ||
          crosses(ort.dirty_z_rects, ort.zbp, ort.zpsm);
      const bool valid_cross =
          crosses(ort.color_valid_rects, ort.fbp,
                  ort.frame_psm) ||
          crosses(ort.depth_valid_rects, ort.zbp, ort.zpsm);
      const GpuCrossEpochAction act =
          gpu_cross_epoch_action(dirty_cross, valid_cross);
      if (act == GpuCrossEpochAction::MaterializeThenSubtract) {
        if (!materialize_slot(other_i, true))
          return GpuSinkRefusal::Dead;
        ++stats.rt19_cross_mat;
      }
      if (act != GpuCrossEpochAction::None) {
        std::vector<std::pair<uint32_t, uint32_t>> ranges;
        for (uint32_t pg : dst_pages) {
          if (!ranges.empty() && ranges.back().second == pg)
            ++ranges.back().second;
          else
            ranges.push_back({pg, pg + 1u});
        }
        const int64_t sub_px = ort.subtract_write_pages(ranges);
        if (sub_px > 0) {
          ++stats.rt19_cross_valid_sub;
          stats.rt19_cross_sub_px += uint64_t(sub_px);
        }
      }
    }
  }
  // Hit residente: telemetria pura (nao decide seed/flush).
  // rt18: amostra 1/64 e sem copiar eff_color/eff_depth nem
  // gpu_rects_add do pend por batch (q7yw add 41ms/p).
  bool hit = false;
  if ((seed_color || seed_depth) &&
      (stats.batches_accepted & 63u) == 0) {
    ++stats.rt18_hit_sample_n;
    hit = true;
    auto covered = [&](const std::vector<GpuRect>& valid,
                       bool depth) {
      for (const GpuRect& r : subrects) {
        std::vector<GpuRect> rest = gpu_rect_minus_list(r, valid);
        for (const Seg& sg : pend_segs) {
          if (rest.empty()) break;
          if (depth && !sg.depth_ensured) continue;
          for (const GpuRect& pr : sg.subrects) {
            std::vector<GpuRect> next;
            for (const GpuRect& x : rest) {
              if (!gpu_rects_overlap(x, pr)) {
                next.push_back(x); continue;
              }
              const GpuRectStrips st = gpu_rect_minus(x, pr);
              for (int i = 0; i < st.n; ++i) next.push_back(st.r[i]);
            }
            rest.swap(next);
            if (rest.empty()) break;
          }
        }
        if (!rest.empty()) return false;
      }
      return true;
    };
    if (seed_color &&
        !covered(rt_[active_].color_valid_rects, false))
      hit = false;
    if (seed_depth &&
        !covered(rt_[active_].depth_valid_rects, true))
      hit = false;
  }

  // Caps do agregado: tris/segmentos (textura nao flush mais:
  // atlas multi-textura). Flush nao espera fence nem materializa.
  uint64_t tkey = 0;
  uint64_t params_key = 0;  // rt17 censo (escopo)
  int tex_slot_x = 0, tex_slot_y = 0;
  if (plan.texture.present) {
    params_key = tex_key_of(plan, clut, vram.data(), false);
    bool memo_hit = false;
    ++stats.rt53_atlas_rehash;  // rt53 causa4: hash inteiro sempre
    // rt18: mais novo primeiro; miss substitui a entrada do
    // mesmo params (antes acumulava duplicatas invalidadas e
    // cada chamada varria todas x paginas do footprint).
    for (auto it = tex_key_memo.rbegin();
         it != tex_key_memo.rend(); ++it)
      if (false && it->params == params_key &&
          memo_still_valid(*it)) {  // rt53 memo desligado
        tkey = it->full; memo_hit = true; break;
      }
    if (memo_hit) {
      ++stats.tex_hash_skips;
    } else {
      ++stats.tex_hash_full;
      stats.rt18_hash_words += uint64_t(tex_foot.size()) * 2048u;
      uint64_t h = params_key;
      h ^= gpu_tex_content_hash(vram.data(), plan.texture) +
           0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
      tkey = h;
      TexKeyMemo memo;
      memo.params = params_key; memo.full = tkey;
      memo.gen = vram_write_gen;
      memo.pages = tex_foot;  // ja calculado p/ feedback
      bool replaced = false;
      for (TexKeyMemo& m : tex_key_memo)
        if (m.params == params_key) {
          m = memo; replaced = true; break;
        }
      if (!replaced) {
        tex_key_memo.push_back(std::move(memo));
        if (tex_key_memo.size() > 128)
          tex_key_memo.erase(tex_key_memo.begin(),
                             tex_key_memo.begin() + 64);
      }
    }
  }
  if (plan.texture.present) {
    const auto& tx = plan.texture;
    uint64_t ik = 1469598103934665603ull;
    auto mix17 = [&ik](uint64_t v) {
      ik ^= v; ik *= 1099511628211ull;
    };
    mix17(tx.tex0.tbp0); mix17(tx.tex0.tbw); mix17(tx.tex0.psm);
    mix17(tx.tex0.tw); mix17(tx.tex0.th);
    if (rt17_img_keys.size() < 4096) {
      rt17_img_keys.insert(ik);
      stats.rt17_img_distinct = rt17_img_keys.size();
    }
    // Variante = imagem+params (crop/CLUT, sem conteudo):
    // params_key ja e tex_key_of(with_content=false).
    const uint64_t ck = ik ^ (params_key + 0x9E3779B97F4A7C15ull);
    if (rt17_img_clut_keys.size() < 8192) {
      rt17_img_clut_keys.insert(ck);
      stats.rt17_img_clut_distinct = rt17_img_clut_keys.size();
    }
  }
  if (!pend_segs.empty() &&
      (pend_segs.size() >= kAggMaxSegs ||
       pend_tris + plan.tris.size() > kGpuPlanMaxTris)) {
    if (!flush_aggregate()) return GpuSinkRefusal::Dead;
  }

  // Textura: atlas primeiro, decode sob demanda com cache
  // (rt29; mesma chave = mesmo texel ate a proxima barreira
  // que invalida). Upload no flush le o cache.
  int tex_w = 1, tex_h = 1;
  if (plan.texture.present) {
    tex_w = plan.texture.width();
    tex_h = plan.texture.height();
    // rt26: teto de variantes por params antes de alocar
    // (live 441 p/ 239 params no log h5cb). Eviction dirigida
    // respeita pend/prev/hot; ponteiro de slot ainda nao existe.
    {
      const std::vector<uint64_t> stale_variants =
          variant_tracker.note(params_key, tkey);
      stats.rt26_variant_tracker_resets = variant_tracker.resets;
      if (!stale_variants.empty()) {
        // rt74: variante velha (superseded por conteudo novo
        // do mesmo params) nao merece pin hot/prev -- era o
        // que segurava duplicata no atlas lotado do menu.
        // So pend (bind nao submetido) + chave nova protegem.
        std::vector<uint64_t> prot = pend_texes;
        prot.push_back(tkey);
        // rt75: variante referenciada por draw pendente
        // (seg nao submetido, tex_key gravado) nunca sai,
        // mesmo se pend_texes divergir do lote.
        for (const Seg& sg : pend_segs)
          if (sg.tex_key != 0) prot.push_back(sg.tex_key);
        for (uint64_t old_key : stale_variants) {
          bool pend_ref = false;
          for (uint64_t k : prot) pend_ref = pend_ref || k == old_key;
          if (pend_ref && old_key != tkey &&
              atlas.find_peek(old_key))
            ++stats.rt75_varev_blocked_pend;
          if (atlas.evict_key(old_key, prot)) {
            ++stats.rt26_variant_evict;
            ++stats.rt74_variant_evict;
          }
        }
        stats.atlas_evictions = atlas.evictions;
      }
    }
    // Slot no atlas: residente nao re-sobe; sem espaco, flush
    // do pend + reset do atlas (contado) e aloca de novo.
    GpuTexAtlas::Slot* slot = atlas.find(tkey);
    if (slot) ++stats.rt22_tex_hit;  // rt22 hit/miss atlas
    else ++stats.rt22_tex_miss;
    stats.rt22_pend_max = std::max<uint64_t>(
        stats.rt22_pend_max, pend_texes.size());
    if (!slot && atlas_refuse_cache.refused_recently(tkey, seq)) {
      // rt26/rt74: recusa recente da mesma chave (anel de 64,
      // nao so a ultima) nao refaz multi+assemble por draw.
      ++stats.rt26_refuse_thrash;
      ++stats.rt74_refuse_cache_hit;
      return GpuSinkRefusal::TexTooBig;
    }
    if (!slot) {
      // rt26 (log h5cb): NUNCA retry sem protecao. Sequencia:
      // 1) pend+prev+hot budget4 rank0; 2) flush + assemble
      // com custo protegendo prev+hot (vitima quente/grande
      // nao vence fria); 3) contencao: reset defrag 1x por
      // cooldown ou recusa TexTooBig p/ replay CPU contado.
      stats.rt11_recent_prot = std::max<uint64_t>(
          stats.rt11_recent_prot, pend_texes.size());
      const std::vector<uint64_t> hot_keys = hot_texes.keys();
      {
        std::vector<uint64_t> prot =
            gpu_tex_protect_union(pend_texes, prev_texes);
        prot = gpu_tex_protect_union(prot, hot_keys);
        ++stats.rt22_protect_calls;
        stats.rt22_protect_sum += prot.size();
        stats.rt22_protect_max = std::max<uint64_t>(
            stats.rt22_protect_max, prot.size());
        slot = atlas.alloc_evict_multi(
            tkey, plan.texture.upload_w(),
            plan.texture.upload_h(), prot, 4);
      }
      if (!slot) {
        ++stats.rt21c_alloc_fail;
        if (!pend_segs.empty() && !flush_aggregate())
          return GpuSinkRefusal::Dead;
        ++stats.rt15_flush_retry;
        const std::vector<uint64_t> prot =
            gpu_tex_protect_union(prev_texes, hot_keys);
        slot = atlas.alloc_evict_assemble(
            tkey, plan.texture.upload_w(),
            plan.texture.upload_h(), prot, 128);
        if (!slot) ++stats.rt21c_retry_fail;
        if (!slot) {
          // rt74 tier final pos-flush: prev/hot sao heuristica
          // (comentario rt14: so pend e correcao, mesma fila
          // em ordem). Proteger prev32+hot12 com live20-26
          // (menu 1qd2) travava TODA alocacao -> textoobig
          // 33751 -> replay CPU em bloco. Tier final protege
          // so pend+tkey e libera o veto quente (custo do
          // assemble segue preferindo fria/barata); recusa so
          // se nem assim couber (textura > atlas/pend cheio).
          const uint64_t hlr0 = atlas.hot_last_resort;
          std::vector<uint64_t> prot3 = pend_texes;
          prot3.push_back(tkey);
          slot = atlas.alloc_evict_assemble(
              tkey, plan.texture.upload_w(),
              plan.texture.upload_h(), prot3, 128, true);
          if (slot) {
            ++stats.rt74_tier3_ok;
            stats.rt74_hot_evict += atlas.hot_last_resort - hlr0;
          } else {
            ++stats.rt74_tier3_fail;
          }
        }
      }
      stats.atlas_evictions = atlas.evictions;
      stats.rt22_alloc_ok = atlas.alloc_ok;
      stats.rt22_evict_px = atlas.evict_px;
      stats.rt11_atlas_split = atlas.splits;
      stats.rt14_atlas_coalesce = atlas.coalesces;
      stats.rt14_atlas_fail_prot = atlas.fail_protected;
      stats.rt14_atlas_fail_nofit = atlas.fail_no_fit;
      stats.rt15_multi_victims = atlas.multi_victims;
      stats.rt18_atlas_adj_victim = atlas.adj_victims;
      stats.rt15_multi_max = atlas.multi_max;
      stats.rt26_assemble_calls = atlas.assemble_calls;
      stats.rt26_assemble_ok = atlas.assemble_ok;
      stats.rt26_assemble_victims = atlas.assemble_victims;
      stats.rt26_victim_hot = atlas.victim_hot_large;
      stats.rt26_victim_age_min =
          atlas.victim_age_min == ~0ull ? 0
                                        : atlas.victim_age_min;
      if (!slot) {
        const uint64_t since_reset = atlas_reset_seen
            ? (seq >= atlas_last_reset_seq
                   ? seq - atlas_last_reset_seq : 0)
            : kGpuAtlasResetCooldownSubmits;
        const GpuAtlasContainment contain =
            gpu_atlas_containment(false, since_reset);
        if (contain == GpuAtlasContainment::RefuseCpu) {
          ++stats.rt26_refuse_thrash;
          atlas_refuse_cache.note_refused(tkey, seq);
          error_ring.note(2601);  // rt26 contencao atlas
          return GpuSinkRefusal::TexTooBig;
        }
        atlas.reset();
        hot_texes.clear();       // rt26 pins nao-residentes fora
        variant_tracker.clear();  // rt26 idem variantes
        atlas_refuse_cache.clear();  // rt74 atlas novo, tenta
        ++stats.atlas_resets;
        ++stats.rt26_reset_defrag;
        atlas_reset_seen = true;
        atlas_last_reset_seq = seq;
        error_ring.note(2602);  // rt26 reset defrag
        slot = atlas.alloc(tkey, plan.texture.upload_w(),
                           plan.texture.upload_h());
        if (!slot) return GpuSinkRefusal::TexTooBig;
      }
    } else if (slot->uploaded) {
      ++stats.atlas_upload_skips;
    }
    // rt26 pin: textura grande usada agora fica protegida
    // alem do FIFO prev de 32 (576x576 do log h5cb).
    hot_texes.note(tkey,
                   int64_t(plan.texture.upload_w()) *
                       int64_t(plan.texture.upload_h()));
    stats.rt26_hot_pinned = hot_texes.items.size();
    stats.rt29_hot_blocked = atlas.hot_blocked;
    stats.rt75_shelf_mat_px = atlas.shelf_materialized_px;
    stats.rt75_shelf_mat_calls = atlas.shelf_materialize_calls;
    // rt29 decode sob demanda: residente subido nao precisa
    // de pixel (flush so le cache p/ slot nao-subido); o
    // decode incondicional pre-atlas custava 1100-1500
    // decodes/janela tardia no dg6p (tex_up 42-156) e
    // inundava o cache cap128 expulsando o WS. Recusa do
    // atlas tambem nao decodifica mais (slot ja resolvido).
    if (!gpu_tex_decode_needed(true, slot->uploaded)) {
      ++stats.rt29_dec_skip_resident;
      // rt73: matpartial de feedback sem consumidor (atlas
      // residente subido): custo provado, alvo do exact-skip.
      if (rt73_fb_mats_pending > 0)
        stats.rt73_fb_mat_resident_skip +=
            uint64_t(rt73_fb_mats_pending);
    } else {
      if (rt73_fb_mats_pending > 0)
        stats.rt73_fb_mat_decode +=
            uint64_t(rt73_fb_mats_pending);
    if (TexEntry* e = tex_find(tkey)) {
      ++tex_cache_hits;
      e->last_use = ++tex_clock;
    } else {
      static const Clut kEmptyClut{};
      ++stats.tex_decodes;
      TexEntry ne;
      ne.key = tkey;
      ne.w = plan.texture.upload_w();
      ne.h = plan.texture.upload_h();
      ne.pixels = gpu_decode_texture(vram, plan.texture,
                                     clut ? *clut : kEmptyClut);
      ne.last_use = ++tex_clock;
      tex_cache_px += ne.pixels.size();
      tex_cache.push_back(std::move(ne));
      // rt14: teto de entradas 24 -> 128. Working set do ssnl
      // era ~38 uploads/present com tex_dec/tex_up=0,95: o teto
      // de contagem forcava re-decode de quase tudo. Teto de
      // bytes (4M px = 16MB) nao muda, RAM maxima igual.
      // LRU nunca evicta textura do agregado pendente (flush
      // precisa dos pixels p/ upload); residente ja subida no
      // atlas pode sair do cache (bind usa o slot; se o slot
      // evictar depois, re-decodifica sob demanda).
      while (tex_cache.size() > 1 &&
             (tex_cache.size() > 128 ||
              tex_cache_px > 4u * 1024 * 1024)) {
        size_t lru = tex_cache.size();
        for (size_t i = 0; i < tex_cache.size(); ++i) {
          const uint64_t k = tex_cache[i].key;
          if (k == tkey) continue;
          if (pend_has_tex(k)) continue;
          // rt19: mesma protecao frame-set no LRU de decode.
          if (gpu_tex_protect_contains(prev_texes, k)) continue;
          if (hot_texes.contains(k)) continue;  // rt26 pin
          if (lru == tex_cache.size() ||
              tex_cache[i].last_use < tex_cache[lru].last_use)
            lru = i;
        }
        if (lru == tex_cache.size()) break;  // so pins restam
        tex_cache_px -= tex_cache[lru].pixels.size();
        tex_cache.erase(tex_cache.begin() + int(lru));
      }
    }
    }
    tex_slot_x = slot->x;
    tex_slot_y = slot->y;
    // rt16 chunk de upload: staging tex tem teto rt15 (8MiB);
    // se os uploads pendentes + este crop estouram, flush do
    // pend (sobe e marca uploaded) antes de agregar este.
    // Crop maximo 4MiB sempre cabe sozinho no staging.
    if (pend_segs.empty()) pend_texes.clear();  // sem seg, sem bind
    if (!slot->uploaded && !pend_segs.empty()) {
      uint64_t pend_up_px = 0;
      for (uint64_t k : pend_texes) {
        GpuTexAtlas::Slot* sl = atlas.find_peek(k);  // rt19
        if (sl && !sl->uploaded)
          pend_up_px += uint64_t(sl->w) * uint64_t(sl->h);
      }
      const uint64_t this_px =
          uint64_t(plan.texture.upload_w()) *
          uint64_t(plan.texture.upload_h());
      if ((pend_up_px + this_px) * 4u > kTexBytes) {
        if (!flush_aggregate()) return GpuSinkRefusal::Dead;
        ++stats.rt16_tex_chunk_flush;
        slot = atlas.find_peek(tkey);  // rt19: sem bump
        if (!slot) return GpuSinkRefusal::Dead;  // bind perdido
        tex_slot_x = slot->x;
        tex_slot_y = slot->y;
      }
    }
    if (!pend_has_tex(tkey)) pend_texes.push_back(tkey);
  }

  // Runs de mesmo segmento viram draws com uniform proprio
  // (clamp/alpha/atest/z/scissor/tfx por prim, log qhgu: batch
  // nao quebra mais nesses campos). Plano legado sem tri_segs =
  // segmento unico sintetizado dos campos do plano.
  auto plan_seg = [&](size_t i) {
    if (i < plan.tri_segs.size()) return plan.tri_segs[i];
    GpuSegState g;
    const auto& t = plan.texture;
    g.clamp_reg = uint64_t(t.wrap_u) | (uint64_t(t.wrap_v) << 2) |
                  (uint64_t(t.clamp_min_u) << 4) |
                  (uint64_t(t.clamp_max_u) << 14) |
                  (uint64_t(t.clamp_min_v) << 24) |
                  (uint64_t(t.clamp_max_v) << 34);
    g.alpha_reg = plan.alpha_reg; g.fogcol = plan.fogcol;
    g.scissor = plan.scissor; g.abe = plan.abe;
    g.atest = plan.atest_keep; g.atest_func = plan.atest_func;
    g.atest_ref = plan.atest_ref;
    g.test_reg = (g.atest ? 1u : 0u) |
                 (uint64_t(plan.atest_fail & 3u) << 12);
    g.ztest = plan.ztest; g.zwrite = plan.zwrite;
    g.zfunc = plan.zfunc;
    g.tex_tfx = t.tex0.tfx; g.tex_tcc = t.tex0.tcc;
    return g;
  };
  size_t segs_added = 0;  // rt21b: batch vazio nao suja dirty
  for (size_t i0 = 0; i0 < plan.tris.size();) {
    const GpuSegState g = plan_seg(i0);
    const uint32_t afail =
        g.atest ? uint32_t((g.test_reg >> 12) & 3u) : 0u;
    // Atest fail != Keep: dual-pass POR PRIM (ordem preservada
    // entre prims que se sobrepoem); resto agrupa run igual.
    const size_t prim_tris = plan.sprite_quads ? 2u : 1u;
    size_t i1 = i0 + 1;
    if (afail != 0) {
      i1 = std::min(plan.tris.size(), i0 + prim_tris);
    } else {
      while (i1 < plan.tris.size() && plan_seg(i1) == g) ++i1;
    }
    const int passes = (afail != 0 && !(afail == 2 && !g.zwrite))
                           ? 2 : 1;
    if (!pend_segs.empty() &&
        (pend_segs.size() + size_t(passes) > kAggMaxSegs ||
         pend_tris + (i1 - i0) > kGpuPlanMaxTris)) {
      if (!flush_aggregate()) return GpuSinkRefusal::Dead;
      if (plan.texture.present && !pend_has_tex(tkey))
        pend_texes.push_back(tkey);
    }
    // Regiao/subrects do run: bbox dos tris do run n scissor do
    // segmento n FB (seed/merge so onde este draw toca).
    int32_t ubx0 = rx1, uby0 = ry1, ubx1 = rx0, uby1 = ry0;
    std::vector<GpuRect> run_subs;
    for (size_t i = i0; i < i1; ++i) {
      float mnx = plan.tris[i][0].x, mxx = mnx;
      float mny = plan.tris[i][0].y, mxy = mny;
      for (int k = 1; k < 3; ++k) {
        mnx = std::min(mnx, plan.tris[i][k].x);
        mxx = std::max(mxx, plan.tris[i][k].x);
        mny = std::min(mny, plan.tris[i][k].y);
        mxy = std::max(mxy, plan.tris[i][k].y);
      }
      const GpuRect r{std::max({rx0, g.scissor.x0, int(std::floor(mnx))}),
                      std::max({ry0, g.scissor.y0, int(std::floor(mny))}),
                      std::min({rx1, g.scissor.x1, int(std::ceil(mxx))}),
                      std::min({ry1, g.scissor.y1, int(std::ceil(mxy))})};
      if (!r.empty()) {
        gpu_rects_add(run_subs, r, 64);
        ubx0 = std::min(ubx0, r.x0); uby0 = std::min(uby0, r.y0);
        ubx1 = std::max(ubx1, r.x1); uby1 = std::max(uby1, r.y1);
      }
    }
    if (run_subs.empty()) { i0 = i1; continue; }  // fora do scissor
    const GpuRect run_region{ubx0, uby0, ubx1, uby1};
    // rt20 auditoria: colapso p/ regiao envolvente marca gaps
    // nao desenhados como valid/dirty; sem seed o direct/
    // materialize devolve lixo do RT nos gaps (cenario some
    // entre sprites). Colapsou = seed cor (+depth se usa Z).
    bool run_collapsed = false;
    if (gpu_rects_area(run_subs) >= run_region.area() &&
        run_subs.size() > 1) {
      run_subs.clear();
      run_subs.push_back(run_region);
      run_collapsed = true;
    }
    // Blend identidade desenha Src (gate provou); blend real so
    // chega pelo plano legado. Atest Keep = discard no shader.
    const bool blend_identity =
        g.abe && (g.alpha_reg & 3u) == ((g.alpha_reg >> 2) & 3u) &&
        ((g.alpha_reg >> 6) & 3u) == 0u;
    const bool draw_abe = g.abe && !blend_identity;
    if (draw_abe && (plan.frame_psm == sw::PSMCT16 ||
                     plan.frame_psm == sw::PSMCT16S))
      ++stats.ct16_blend_segs;  // B4: +-1 LSB pre-pack16
    const uint32_t vtx_first = uint32_t(pend_verts.size());
    for (size_t i = i0; i < i1; ++i) {
      const auto& tri = plan.tris[i];
      const float cx = (tri[0].x + tri[1].x + tri[2].x) / 3.0f;
      const float cy = (tri[0].y + tri[1].y + tri[2].y) / 3.0f;
      ++stats.rt53_fill_tris;  // rt54 toda prim
      for (const auto& v : tri) {
        float vx = v.x, vy = v.y;
        {  // rt54 fill toda prim
          const float dx = v.x - cx, dy = v.y - cy;
          const float len = std::sqrt(dx * dx + dy * dy);
          if (len > 0.0f) {
            vx += dx / len * gpu_rt53_fill_expand_px;
            vy += dy / len * gpu_rt53_fill_expand_px;
          }
        }
        float vu = v.u, vv = v.v;
        if (plan.texture.present && !plan.sprite_quads) {
          vu += gpu_rt53_uv_epsilon;  // rt53 causa7 interp
          vv += gpu_rt53_uv_epsilon;
          ++stats.rt53_interp_verts;
        }
        pend_verts.push_back(Vertex{vx, vy, v.rgba,
                                    float(gpu_z_saturate(v.z)) /
                                        16777216.0f,
                                    vu, vv, float(v.fog) / 255.0f});
      }
    }
    const uint32_t vtx_count =
        uint32_t(pend_verts.size()) - vtx_first;
    for (int pass = 0; pass < passes; ++pass) {
    if (passes == 2) ++stats.dual_pass_segs;
    Seg seg;
    seg.region = run_region;
    seg.subrects = run_subs;
    seg.cover = run_subs;  // rt71 cover exact (pre-margem)
    // rt68: blend real valido = seg exato feedback (blend
    // fixed desligado, shader calcula); amplo dual segue
    // contado como gpu_segs p/ comparacao rt63.
    // rt68: amplo dual (rt63) sem copia; exact so nao-amplo.
    seg.blend_exact = draw_abe &&
        gpu_rt68_blend_exact_needed(g.abe, g.alpha_reg) &&
        feedback_ok;
    seg.abe = draw_abe && !seg.blend_exact;
    if (seg.blend_exact) {
      ++stats.rt68_exact_segs;
    } else if (draw_abe &&
               gpu_rt68_blend_amplo_dual(g.abe, g.alpha_reg)) {
      ++stats.rt63_blend_gpu_segs;  // amplo dual desenhado
      ++stats.rt68_amplo_segs;
    } else if (draw_abe)
      ++stats.rt47_blend_drawn_segs;  // nao-exato desenhado: 0
    seg.tex_key = tkey;
    seg.color_mask = gpu_fbmsk_color_mask(plan.fbmsk);
    seg.use_z = g.zwrite || (g.ztest && g.zfunc != 1u);
    seg.zwrite = g.zwrite;
    if (pass == 1) {  // fail pixels (dual-pass rt8)
      if (afail == 1) seg.zwrite = false;             // FbOnly
      else if (afail == 3) {                          // RgbOnly
        seg.zwrite = false; seg.color_mask &= 0x7u;
      } else if (afail == 2) seg.color_mask = 0;      // ZbOnly
    }
    seg.zfunc = gs::gpu_rt49_z_effective_func(g.ztest, g.zfunc);
    seg.depth_bias = gs::gpu_rt54_depth_bias(g.ztest, g.zfunc);
    if (pass == 0) {
      if (gs::gpu_rt49_z_fixed(g.ztest, g.zwrite, g.zfunc))
        ++stats.rt49_z_fixed;
      if (g.ztest && g.zfunc != 1u) ++stats.rt49_z_test;
      if (g.zwrite) ++stats.rt49_z_write;
      if (g.ztest && g.zfunc == 2u) ++stats.rt52_z_gequal;
      if (gs::gpu_rt54_depth_bias(g.ztest, g.zfunc))
        ++stats.rt52_z_bias;  // rt54 GEQUAL+GREATER
    }
    // rt11: ztest!=ALWAYS rejeita pixel: cor tem que semear
    // mesmo sprite/full-cover, senao merge devolve lixo do RT.
    const bool seed_z = g.ztest && g.zfunc != 1u;
    if (seed_z && !draw_abe && !g.atest && plan.fbmsk == 0 &&
        (full_cover || plan.sprite_quads))
      ++stats.rt11_seed_ztest;
    // rt21b: dispensa de seed so com cobertura exata do RUN
    // (full-cover do plano cortado por seg-state tem gap no
    // bbox; merge sem seed devolveria lixo do RT no gap).
    const bool run_exact = gpu_run_seed_exempt(
        full_cover, plan.sprite_quads,
        i0 == 0 && i1 == plan.tris.size(), run_collapsed);
    if ((full_cover || plan.sprite_quads) && !run_exact &&
        pass == 0)
      ++stats.rt21b_seed_run;
    // rt68 C: seed so dst lido (blend exato/amplo, z rejeita,
    // atest, fbmsk parcial) ou gap de merge (dirty maior que
    // cobertura: triangulo/colapso/margem). Opaco full-cover
    // exato (sprite/full-cover, run_exact, mascara cheia, sem
    // rejeicao): sem seed, dirty = cobertura exata (run_subs,
    // sem margem rt54 -- margem nao escrita mergearia lixo).
    {
      const bool dst_read67 = draw_abe || g.atest ||
          plan.fbmsk != 0 || plan.pabe ||
          (g.ztest && g.zfunc != 1u);
      const bool exact_opaque67 = run_exact && !dst_read67 &&
          seg.color_mask == 0xFu && pass == 0;
      const bool seed_need67 = gs::gpu_rt68_seed_need(
          dst_read67, !exact_opaque67,
          g.ztest && g.zfunc != 1u, g.atest,
          plan.fbmsk != 0, exact_opaque67);
      if (!seed_need67) {
        seg.subrects = run_subs;
        seg.seed_color = false;
        seg.seed_depth = false;
        ++stats.rt68_seed_skip_exact;
      } else {
        // rt53 causa5: bbox inteiro semeado/mesclado, sem gap
        // de subrect marcado valido.
        seg.subrects = {gs::gpu_rt54_expand_rect(
            run_region, fb_w, kGpuRtMaxH)};  // rt54 margem
        seg.seed_color = true;
        seg.seed_depth = seg.use_z || g.zwrite;
        if (dst_read67) ++stats.rt68_seed_dst;
        else ++stats.rt68_seed_gap;
      }
    }
    if (pass == 0) ++stats.rt53_seed_full;
    seg.depth_ensured =
        seg.seed_depth || (g.zwrite && run_exact);
    seg.blend = seg.abe ? gpu_blend_state(g.alpha_reg)
                        : GpuBlendState{};
    seg.dual = seg.abe &&
        (seg.blend.dst_factor == GpuBlendFactor::Src1Alpha ||
         seg.blend.dst_factor == GpuBlendFactor::InvSrc1Alpha);
    seg.vtx_first = vtx_first;
    seg.vtx_count = vtx_count;
    GpuTextureUpload clamp_tmp;
    gpu_clamp_decode(g.clamp_reg, clamp_tmp);
    Params params{};
    const float sx = 2.0f / float(fb_w);
    const float sy = 2.0f / float(kGpuRtMaxH);
    params.transform[0] = sx;
    params.transform[1] = config.origin_upper_left ? -sy : sy;
    params.transform[2] = -1.0f;
    params.transform[3] = config.origin_upper_left ? 1.0f : -1.0f;
    params.tex[0] = float(tex_w);
    params.tex[1] = float(tex_h);
    params.tex[2] = float(clamp_tmp.wrap_u);
    params.tex[3] = float(clamp_tmp.wrap_v);
    params.state[0] = uint32_t(g.tex_tfx & 3u) |
                      (g.tex_tcc ? 1u << 8 : 0u) |
                      (plan.texture.present ? 1u << 16 : 0u) |
                      (plan.fog_enable ? 1u << 24 : 0u);
    params.state[1] = g.fogcol;
    const int base = seg.abe ? seg.blend.src_coef_base : 1;
    const int kk = seg.abe ? seg.blend.src_coef_k : 0;
    params.state[2] = uint32_t(base + 1) | (uint32_t(kk + 1) << 8) |
                      (seg.blend.c_is_src_alpha ? 1u << 16 : 0u) |
                      (uint32_t(seg.blend.fix) << 24);
    params.state[3] = clamp_tmp.clamp_min_u |
                      (clamp_tmp.clamp_max_u << 10);
    params.pad[1] = float(clamp_tmp.clamp_min_v |
                          (clamp_tmp.clamp_max_v << 10));
    params.pad[0] = g.atest
        ? float(((pass == 1 ? gpu_atest_invert(g.atest_func)
                            : (g.atest_func & 7u))) |
                ((g.atest_ref & 0xFFu) << 8) | (1u << 16))
        : 0.0f;
    params.pad[2] = float(plan.texture.crop_x - tex_slot_x);
    params.pad[3] = float(plan.texture.crop_y - tex_slot_y);
    params.spr_u[0] = g.spr_u_acc; params.spr_u[1] = g.spr_u_step;
    params.spr_u[2] = g.spr_u_lo; params.spr_u[3] = g.spr_u_hi;
    params.spr_v0[0] = g.spr_v0; params.spr_v0[1] = g.spr_v_q0;
    params.spr_v0[2] = g.spr_v_r0; params.spr_v0[3] = g.spr_v_q;
    params.spr_v1[0] = g.spr_v_r; params.spr_v1[1] = g.spr_v_fh;
    params.spr_v1[2] = g.spr_v_lo; params.spr_v1[3] = g.spr_v_hi;
    params.spr_org[0] = g.spr_x0; params.spr_org[1] = g.spr_y0;
    params.spr_org[2] = g.spr_exact ? 1 : 0;
    params.spr_org[3] = seg.blend_exact
        ? int32_t(gpu_rt68_blend_pack(g.alpha_reg, g.pabe,
                                      g.colclamp))
        : 0;  // rt68 pack feedback
    seg.params = params;
    pend_segs.push_back(std::move(seg));
    ++segs_added;
    }  // pass
    pend_tris += i1 - i0;
    i0 = i1;
  }
  // rt21b: nenhum segmento entrou (runs fora do scissor):
  // nao suja seq/dirty nem conta aceito; textura do plano sai
  // do pend se nenhum segmento pendente a usa (sem upload a
  // toa nem prev fantasma no flush).
  if (!gpu_batch_marks_dirty(segs_added)) {
    ++stats.rt21b_empty_batch;
    if (tkey != 0) {
      bool used = false;
      for (const Seg& sg : pend_segs)
        used = used || sg.tex_key == tkey;
      if (!used)
        pend_texes.erase(
            std::remove(pend_texes.begin(), pend_texes.end(),
                        tkey),
            pend_texes.end());
    }
    return GpuSinkRefusal::None;
  }
  dirty_seq_[active_] = ++draw_seq_;  // rt11b: ultima escrita
  last_draw_seq_[active_] = draw_seq_;  // rt12b: nao zera no mat
  ++dirty_batches_[active_];
  dirty_tris_[active_] += plan.tris.size();
  ++stats.batches_accepted;
  if (hit) ++stats.resident_hits;
  return GpuSinkRefusal::None;
}

// Um submit GPU p/ todo o agregado: seed das faixas que faltam
// no epoch + upload de textura (cache) + N draws. NAO espera o
// fence proprio (fila ordena; materializacao/reciclagem de slot
// esperam com watchdog). false = sink morto, dirty vira lost_*.
bool Deko3dSink::Impl::flush_aggregate() {
  if (pend_segs.empty()) return !stats.dead;
  if (stats.dead) { account_lost(); return false; }
  const GpuFenceRingStep step = gpu_fence_ring_step(seq);
  const uint32_t slot = step.slot;
  // Fence ANTES de reciclar slot (staging/cmd): nunca reescrever
  // memoria que a GPU ainda pode ler.
  if (step.wait_fence && !wait_fence(slot)) {
    kill("deko3d sink fence timeout (slot recycle)");
    return false;
  }
  if (dkQueueIsInErrorState(queue)) {
    kill("deko3d sink queue error");
    return false;
  }
  const auto t_submit = Clock::now();
  uint8_t* staging =
      static_cast<uint8_t*>(dkMemBlockGetCpuAddr(this->staging[slot]));
  const DkGpuAddr staging_gpu = dkMemBlockGetGpuAddr(this->staging[slot]);
  // Seed: so subrects fora do valido do epoch (lista, nao uniao:
  // epoch novo semeia as bboxes dos tris, nao fullscreen).
  // Copies vem antes de todos os draws do submit, entao seed de
  // segmento posterior sobre area de draw anterior e refeito
  // pelo draw na ordem -- blend le o resultado certo.
  // Seed sequencial por segmento: copies vem antes de todos os
  // draws, entao o seed de um segmento posterior NAO pode cobrir
  // subrect de draw anterior do mesmo agregado (apagaria o draw
  // fora da cobertura do posterior -- artefato com batch
  // segmentado, log qhgu). Valido efetivo cresce com cada seg.
  auto seed_strips = [&](const std::vector<Seg>& segs, bool color,
                        const std::vector<GpuRect>& valid0) {
    std::vector<GpuRect> strips;
    std::vector<GpuRect> valid = valid0;
    if (valid.size() > 96) valid = gpu_rects_coalesce(valid);
    // rt18: valid efetivo = base + grown (subrects dos segs
    // anteriores), sem gpu_rects_add O(n^2) por subrect;
    // minus_list pula have disjunto sem alocar. Mesmo conjunto
    // exato e mesma ordem sequencial de seed.
    std::vector<GpuRect> grown;
    GpuRect need{};
    for (const Seg& sg : segs) {
      if (color ? sg.seed_color : sg.seed_depth)
        for (const GpuRect& r : sg.subrects) {
          need = need.united(r);
          std::vector<GpuRect> rest =
              gpu_rect_minus_list(r, valid);
          if (!grown.empty() && !rest.empty()) {
            std::vector<GpuRect> next;
            for (const GpuRect& st : rest)
              for (const GpuRect& d :
                   gpu_rect_minus_list(st, grown))
                next.push_back(d);
            rest.swap(next);
          }
          // Strips disjuntas: soma <= area do RT (staging).
          for (const GpuRect& st : rest)
            for (const GpuRect& d : gpu_rect_minus_list(st, strips))
              strips.push_back(d);
          if (strips.size() > 256)
            strips = gpu_rects_coalesce(strips);
        }
      // rt71: seg sem escrita de cor (ZbOnly/fbmsk cheio) nao
      // torna o RT valido p/ seed do seg seguinte -- exact
      // lia dst lixo onde so houve escrita de depth (bloco).
      for (const GpuRect& r : sg.subrects)
        if ((color && sg.color_mask != 0) ||
            (!color && sg.depth_ensured))
          grown.push_back(r);
      if (grown.size() > 128) {
        valid.insert(valid.end(), grown.begin(), grown.end());
        valid = gpu_rects_coalesce(valid);
        grown.clear();
      }
    }
    // rt10b: coalesce EXATO, sem fallback uniao (bloqueio
    // GPT: uniao(need)-uniao(valid) semeia gaps validos/dirty
    // com VRAM velha e/ou deixa gap sem seed). Fragmentado
    // emite copies em chunks pre-submit por contagem+bytes.
    (void)need;
    return gpu_rects_coalesce(std::move(strips));
  };
  const auto t_strips = Clock::now();
  const std::vector<GpuRect> strips_color =
      seed_strips(pend_segs, true, rt_[active_].color_valid_rects);
  const std::vector<GpuRect> strips_depth =
      seed_strips(pend_segs, false, rt_[active_].depth_valid_rects);
  stats.rt16_submit_strips_us += us_since(t_strips);
  const bool epoch_seed =
      rt_[active_].color_valid_rects.empty() && !strips_color.empty();
  const uint32_t fbw = std::max<uint32_t>(1, rt_[active_].fbw);
  const auto t_seed = Clock::now();
  uint32_t color_off = 0, depth_off = 0;
  std::vector<uint32_t> color_strip_off, depth_strip_off;
  const uint32_t* vram_words = vram.data();
  // Seed monta em scratch cacheado e copia sequencial p/ o
  // staging uncached (escrita espalhada la custava ~87ns/px).
  if (scratch.size() < size_t(kRegionBytes) / 4 * 2)
    scratch.resize(size_t(kRegionBytes) / 4 * 2);  // B6: sem zerar
  uint32_t* seed_color = scratch.data();
  float* seed_depth =
      reinterpret_cast<float*>(scratch.data() + kRegionBytes / 4);
  // rt26 bounds: strip fora do RT/staging = kill contado,
  // nunca copy/seed fora (crash sem nome vira fallback).
  {
    int64_t cpx = 0, dpx = 0;
    bool bounds_ok = true;
    for (const GpuRect& r : strips_color) {
      bounds_ok = bounds_ok && gpu_copy_rect_ok(
          r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0,
          kGpuRtMaxW, kGpuRtMaxH);
      cpx += r.area();
    }
    for (const GpuRect& r : strips_depth) {
      bounds_ok = bounds_ok && gpu_copy_rect_ok(
          r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0,
          kGpuRtMaxW, kGpuRtMaxH);
      dpx += r.area();
    }
    if (!bounds_ok || cpx > kRegionBytes / 4 ||
        dpx > kRegionBytes / 4) {
      ++stats.rt26_bounds_kill;
      error_ring.note(2603);
      kill("deko3d sink rt26 seed bounds");
      return false;
    }
  }
  // rt15 PSM fora do loop; rt16 CT32/CT24 por pares/bloco 8x8
  // (oraculo host bit a bit), CT16 pack/expand intacto.
  for (const GpuRect& r : strips_color) {
    color_strip_off.push_back(color_off);
    const uint32_t fpsm = rt_[active_].frame_psm;
    if (fpsm == sw::PSMCT32) {
      gpu_seed_ct32_rect(vram_words, rt_[active_].fbp * 32u, fbw, r,
                         seed_color + color_off);
      color_off += uint32_t(r.area());
    } else if (fpsm == sw::PSMCT24) {
      gpu_seed_ct24_rect(vram_words, rt_[active_].fbp * 32u, fbw, r,
                         seed_color + color_off);
      color_off += uint32_t(r.area());
    } else if (fpsm == sw::PSMCT16 || fpsm == sw::PSMCT16S) {
      const bool s = fpsm == sw::PSMCT16S;
      for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x)
          seed_color[color_off++] = expand16(
              sw::rd16(vram_words,
                       sw::ct16_half(rt_[active_].fbp * 32u, fbw,
                                     uint32_t(x), uint32_t(y), s)),
              Texa{});
    } else {
      for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x)
          seed_color[color_off++] = sw::read_px(
              vram_words, fpsm, rt_[active_].fbp * 32u, fbw,
              uint32_t(x), uint32_t(y));
    }
  }
  for (const GpuRect& r : strips_depth) {
    depth_strip_off.push_back(depth_off);
    if (rt_[active_].zpsm == sw::PSMZ24) {
      gpu_seed_z24_rect(vram_words, rt_[active_].zbp * 32u, fbw, r,
                        seed_depth + depth_off);
      depth_off += uint32_t(r.area());
    } else {
      for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x)
          seed_depth[depth_off++] =
              float(sw::read_px(vram_words, rt_[active_].zpsm,
                                rt_[active_].zbp * 32u, fbw,
                                uint32_t(x), uint32_t(y)) &
                    0xFFFFFFu) /
              16777216.0f;
    }
  }
  std::memcpy(staging + kOffColor, seed_color, color_off * 4);
  std::memcpy(staging + kOffDepth, seed_depth, depth_off * 4);
  stats.seed_us += us_since(t_seed);
  stats.seed_bytes += uint64_t(color_off + depth_off) * 4;
  stats.seed_strips += strips_color.size() + strips_depth.size();
  if (epoch_seed) ++stats.epoch_seeds;
  // Vertices + uniforms do agregado no staging do slot.
  {
    const auto t_verts = Clock::now();
    std::memcpy(staging + kOffVertex, pend_verts.data(),
                pend_verts.size() * sizeof(Vertex));
    for (size_t i = 0; i < pend_segs.size(); ++i)
      std::memcpy(staging + kOffUniform + i * 256,
                  &pend_segs[i].params, sizeof(Params));
    stats.rt16_submit_verts_us += us_since(t_verts);
  }
  // Uploads do atlas: so slots novos do pend (residente nao
  // re-sobe). Soma <= area do atlas = staging tex (4MB).
  struct TexUp { GpuTexAtlas::Slot* slot; uint32_t off; int w, h; };
  std::vector<TexUp> tex_ups;
  uint32_t tex_off = 0;
  for (uint64_t k : pend_texes) {
    GpuTexAtlas::Slot* sl = atlas.find_peek(k);  // rt19
    if (!sl) {  // bind de textura perdida: mata contado
      kill("deko3d sink atlas slot lost (bind recusado)");
      return false;
    }
    if (sl->uploaded) continue;
    TexEntry* e = tex_find(k);
    if (!e) {
      kill("deko3d sink tex cache lost (bind recusado)");
      return false;
    }
    if ((uint64_t(tex_off) + e->pixels.size()) * 4u > kTexBytes) {
      kill("deko3d sink tex staging overflow (chunk rt16)");
      return false;
    }
    // rt26 bounds do upload: slot/dims/atlas conferidos.
    if (sl->w != e->w || sl->h != e->h ||
        e->pixels.size() != size_t(e->w) * size_t(e->h) ||
        !gpu_copy_rect_ok(sl->x, sl->y, e->w, e->h,
                          atlas.w_, atlas.h_)) {
      ++stats.rt26_bounds_kill;
      error_ring.note(2604);
      kill("deko3d sink rt26 atlas upload bounds");
      return false;
    }
    const auto t_texcopy = Clock::now();
    std::memcpy(staging + kOffTex + tex_off * 4, e->pixels.data(),
                e->pixels.size() * sizeof(uint32_t));
    stats.rt15_tex_copy_us += us_since(t_texcopy);
    stats.tex_upload_bytes += e->pixels.size() * sizeof(uint32_t);
    ++stats.tex_uploads;
    // rt21c: reupload da mesma chave sem invalidacao = churn.
    if (tex_upload_tracker.note_upload(k, e->pixels.size())) {
      ++stats.rt21c_reupload;
      stats.rt21c_reupload_kb +=
          e->pixels.size() * sizeof(uint32_t) / 1024;
    }
    stats.rt21c_tracker_resets = tex_upload_tracker.resets;
    tex_ups.push_back(TexUp{sl, tex_off, e->w, e->h});
    tex_off += uint32_t(e->pixels.size());
  }

  DkImageView color_view, depth_view, tex_view;
  dkImageViewDefaults(&color_view, &rt_color_[active_]);
  dkImageViewDefaults(&depth_view, &rt_depth_[active_]);
  dkImageViewDefaults(&tex_view, &tex_image);
  // rt10b: copies unificadas (seed cor/depth + atlas) com
  // orcamento de bytes do cmdbuf. Se copies+draws estouram
  // kGpuCmdBudgetBytes, copies saem em pre-submits chunkados
  // (contagem+bytes, fence wait entre chunks: reuso seguro do
  // cmd slot; staging fica no slot original) e o submit
  // principal leva so draws. Nunca fallback uniao/gap.
  const auto t_encode = Clock::now();
  struct CopyCmd { DkImageView* view; DkImageRect rect;
                   DkGpuAddr buf; };
  std::vector<CopyCmd> copies;
  auto add_copies = [&](const std::vector<GpuRect>& strips,
                        const std::vector<uint32_t>& offs,
                        uint32_t base_off, DkImageView* view) {
    for (size_t i = 0; i < strips.size(); ++i) {
      const GpuRect r = strips[i];
      copies.push_back(CopyCmd{view,
          DkImageRect{uint32_t(r.x0), uint32_t(r.y0), 0,
                      uint32_t(r.x1 - r.x0),
                      uint32_t(r.y1 - r.y0), 1},
          staging_gpu + base_off + offs[i] * 4});
    }
  };
  add_copies(strips_color, color_strip_off, kOffColor, &color_view);
  add_copies(strips_depth, depth_strip_off, kOffDepth, &depth_view);
  for (const TexUp& up : tex_ups)
    copies.push_back(CopyCmd{&tex_view,
        DkImageRect{uint32_t(up.slot->x), uint32_t(up.slot->y), 0,
                    uint32_t(up.w), uint32_t(up.h), 1},
        staging_gpu + kOffTex + up.off * 4});
  auto barrier_full = [](DkCmdBuf cb) {
    rt76_dk_barrier(cb, DkBarrier_Full,
                    DkInvalidateFlags_L2Cache |
                        DkInvalidateFlags_Shader |
                        DkInvalidateFlags_Image |
                        DkInvalidateFlags_Descriptors |
                        DkInvalidateFlags_Zcull);
  };
  auto emit_copies = [&](DkCmdBuf cb, size_t b, size_t e) {
    for (size_t i = b; i < e; ++i) {
      const DkCopyBuf buf{copies[i].buf, 0, 0};
      dkCmdBufCopyBufferToImage(cb, &buf, copies[i].view,
                                &copies[i].rect, 0);
    }
  };
  const uint32_t est_total = gpu_cmd_estimate_bytes(
      copies.size(), pend_segs.size());
  size_t copies_in_main = copies.size();
  bool sync_after_main = false;
  if (est_total > kGpuCmdBudgetBytes) {
    size_t b = 0;
    while (b < copies.size()) {
      const size_t e = gpu_cmd_rect_chunk_end(
          copies.size(), b, kChunkMaxRects, kGpuCmdBudgetBytes);
      const uint32_t cslot = uint32_t(seq % 3);
      if (seq >= 3 && !wait_fence(cslot)) {
        kill("deko3d sink fence timeout (seed pre-chunk)");
        return false;
      }
      DkCmdBuf pcb = cmdbuf;
      dkCmdBufClear(pcb);
      dkCmdBufAddMemory(pcb, cmd_mem, cslot * kCmdSlotBytes,
                        kCmdSlotBytes);
      barrier_full(pcb);  // antes das copies (auditoria rt10)
      emit_copies(pcb, b, e);
      barrier_full(pcb);
      const DkCmdList plist = dkCmdBufFinishList(pcb);
      {
        std::unique_lock<std::mutex> lock;
        if (!own_queue_created && submit_mutex)
          lock = std::unique_lock<std::mutex>(*submit_mutex);
        rt76_dk_submit(queue, plist);
        dkQueueSignalFence(queue, &fences[cslot], true);
        fence_used[cslot] = true;
        fence_ts[cslot] = Clock::now();
        fence_ts_valid[cslot] = true;
        dkQueueFlush(queue);
      }
      ++seq;
      ++stats.seed_pre_chunks;
      stats.max_rects_chunk = std::max<uint64_t>(
          stats.max_rects_chunk, e - b);
      stats.max_cmd_bytes_est = std::max<uint64_t>(
          stats.max_cmd_bytes_est,
          gpu_cmd_estimate_bytes(e - b, 0));
      if (!wait_fence(cslot)) {
        kill("deko3d sink fence timeout (seed pre-chunk done)");
        return false;
      }
      b = e;
    }
    copies_in_main = 0;
    // seq avancou nos pre-chunks: staging[slot] nao e mais o
    // slot do fence principal; espera o draw terminar p/ nao
    // reciclar staging ainda lido (caminho raro fragmentado).
    sync_after_main = true;
  }
  const uint32_t main_slot = uint32_t(seq % 3);
  if (seq >= 3 && main_slot != slot && !wait_fence(main_slot)) {
    kill("deko3d sink fence timeout (main slot)");
    return false;
  }
  stats.max_cmd_bytes_est = std::max<uint64_t>(
      stats.max_cmd_bytes_est,
      gpu_cmd_estimate_bytes(copies_in_main, pend_segs.size()));
  DkCmdBuf cb = cmdbuf;
  dkCmdBufClear(cb);
  dkCmdBufAddMemory(cb, cmd_mem, main_slot * kCmdSlotBytes,
                    kCmdSlotBytes);
  barrier_full(cb);
  emit_copies(cb, 0, copies_in_main);
  barrier_full(cb);
  bool any_depth = false;
  for (const Seg& s : pend_segs) any_depth |= s.use_z || s.zwrite;
  // Depth so anexa se algum draw usa (suspeito do hang gpu5).
  dkCmdBufBindRenderTarget(cb, &color_view,
                           any_depth ? &depth_view : nullptr);
  const DkViewport viewport{0, 0, float(fbw * 64), float(kGpuRtMaxH),
                            0, 1};
  dkCmdBufSetViewports(cb, 0, &viewport, 1);
  DkRasterizerState raster;
  dkRasterizerStateDefaults(&raster);
  raster.cullMode = DkFace_None;
  dkCmdBufBindRasterizerState(cb, &raster);
  bool raster_bias_on = false;  // rt52 estado corrente no cmdbuf
  const DkGpuAddr desc_gpu = dkMemBlockGetGpuAddr(desc_mem);
  dkCmdBufBindImageDescriptorSet(cb, desc_gpu, 2);
  dkCmdBufBindSamplerDescriptorSet(cb, desc_gpu + 0x100, 1);
  dkCmdBufBindTexture(cb, DkStage_Fragment, 0, dkMakeTextureHandle(0, 0));
  dkCmdBufBindTexture(cb, DkStage_Fragment, 1, dkMakeTextureHandle(1, 0));
  const DkVtxAttribState attribs[3] = {
      {0, 0, 0, DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
      {0, 0, 8, DkVtxAttribSize_1x32, DkVtxAttribType_Uint, 0},
      {0, 0, 12, DkVtxAttribSize_4x32, DkVtxAttribType_Float, 0},
  };
  dkCmdBufBindVtxAttribState(cb, attribs, 3);
  const DkVtxBufferState vtx_state{sizeof(Vertex), 0};
  dkCmdBufBindVtxBufferState(cb, &vtx_state, 1);
  DkImageView feedback_view;
  dkImageViewDefaults(&feedback_view, &feedback_image);
  // rt71: planner de feedback valido neste submit (seed copies
  // ja foram p/ o cmdbuf antes; valid comeca vazio = recopia
  // so o cover que falta, nunca bbox inteira por seg).
  gs::GpuRt71FeedbackPlanner rt71_fb;
  for (size_t i = 0; i < pend_segs.size(); ++i) {
    const Seg& s = pend_segs[i];
    if (s.blend_exact) {
      const std::vector<GpuRect> need =
          rt71_fb.copies_for(s.cover);
      if (need.empty()) ++stats.rt71_exact_skip;
      stats.rt71_exact_copies += need.size();
      if (!need.empty()) {
      // rt68/rt71: copia GPU cover-valid do RT p/ feedback na
      // ordem do cmdbuf, barrier dos dois lados; sem CPU.
      barrier_full(cb);
      for (const GpuRect& r : need) {
        const DkImageRect fr{uint32_t(r.x0), uint32_t(r.y0), 0,
                             uint32_t(r.x1 - r.x0),
                             uint32_t(r.y1 - r.y0), 1};
        dkCmdBufCopyImage(cb, &color_view, &fr, &feedback_view,
                          &fr, 0);
        stats.rt68_exact_copy_kb +=
            uint64_t(r.area()) * 4 / 1024;
      }
      barrier_full(cb);
      // Render target segue ligado; rebind explicito pos-copy.
      dkCmdBufBindRenderTarget(cb, &color_view,
                               any_depth ? &depth_view : nullptr);
      dkCmdBufSetViewports(cb, 0, &viewport, 1);
      dkCmdBufBindImageDescriptorSet(cb, desc_gpu, 2);
      dkCmdBufBindSamplerDescriptorSet(cb, desc_gpu + 0x100, 1);
      dkCmdBufBindTexture(cb, DkStage_Fragment, 0,
                          dkMakeTextureHandle(0, 0));
      dkCmdBufBindTexture(cb, DkStage_Fragment, 1,
                          dkMakeTextureHandle(1, 0));
      }  // rt71 need nao-vazio
    }
    const DkScissor scissor{uint32_t(s.region.x0),
                            uint32_t(s.region.y0),
                            uint32_t(s.region.x1 - s.region.x0),
                            uint32_t(s.region.y1 - s.region.y0)};
    dkCmdBufSetScissors(cb, 0, &scissor, 1);
    DkColorWriteState write_state;
    dkColorWriteStateDefaults(&write_state);
    dkColorWriteStateSetMask(&write_state, 0, s.color_mask);
    dkCmdBufBindColorWriteState(cb, &write_state);
    DkColorState color_state;
    dkColorStateDefaults(&color_state);
    dkColorStateSetBlendEnable(&color_state, 0, s.abe);
    dkCmdBufBindColorState(cb, &color_state);
    if (s.abe) {
      DkBlendState blend_state;
      dkBlendStateDefaults(&blend_state);
      dkBlendStateSetOps(&blend_state, DkBlendOp(s.blend.op),
                         DkBlendOp_Add);
      dkBlendStateSetFactors(&blend_state, DkBlendFactor_One,
                             DkBlendFactor(s.blend.dst_factor),
                             DkBlendFactor_One, DkBlendFactor_Zero);
      dkCmdBufBindBlendState(cb, 0, &blend_state);
    }
    DkDepthStencilState depth_state;
    dkDepthStencilStateDefaults(&depth_state);
    depth_state.depthTestEnable = s.use_z;
    depth_state.depthWriteEnable = s.zwrite;
    depth_state.depthCompareOp = s.zfunc == 2 ? DkCompareOp_Gequal
                                 : s.zfunc == 3 ? DkCompareOp_Greater
                                                : DkCompareOp_Always;
    depth_state.stencilTestEnable = false;
    dkCmdBufBindDepthStencilState(cb, &depth_state);
    if (s.depth_bias != raster_bias_on) {
      raster.depthBiasEnableMask =
          s.depth_bias ? DkPolygonFlag_All : 0;
      dkCmdBufBindRasterizerState(cb, &raster);
      if (s.depth_bias)
        dkCmdBufSetDepthBias(cb, gs::gpu_rt54_bias_constant,
                             0.0f, gs::gpu_rt54_bias_slope);
      raster_bias_on = s.depth_bias;
    }
    const DkShader* shaders[] = {&vsh, s.dual ? &fsh : &fsh_single};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, shaders, 2);
    const DkBufExtents uniform{staging_gpu + kOffUniform +
                                   uint32_t(i) * 256,
                               256};
    dkCmdBufBindUniformBuffers(cb, DkStage_Vertex, 0, &uniform, 1);
    dkCmdBufBindUniformBuffers(cb, DkStage_Fragment, 0, &uniform, 1);
    dkCmdBufBindVtxBuffer(
        cb, 0, staging_gpu + kOffVertex + s.vtx_first * sizeof(Vertex),
        std::max<uint32_t>(256, s.vtx_count * sizeof(Vertex)));
    dkCmdBufDraw(cb, DkPrimitive_Triangles, s.vtx_count, 1, 0, 0);
    if (s.color_mask != 0) rt71_fb.note_color_write(s.cover);
  }
  stats.rt74_fb_trim += rt71_fb.trimmed;  // rt74 sem clear total
  const DkCmdList list = dkCmdBufFinishList(cb);
  {
    std::unique_lock<std::mutex> lock;
    if (!own_queue_created && submit_mutex)
      lock = std::unique_lock<std::mutex>(*submit_mutex);
    rt76_dk_submit(queue, list);
    dkQueueSignalFence(queue, &fences[main_slot], true);
    fence_used[main_slot] = true;
    fence_ts[main_slot] = Clock::now();
    fence_ts_valid[main_slot] = true;
    dkQueueFlush(queue);  // kickoff: licacao do log xull
  }
  ++seq;
  // Encode = copies+estado+draws no cmdbuf (+pre-chunks raros,
  // cuja espera ja conta em wait_us: fatia e teto, nao soma).
  stats.rt16_submit_encode_us += us_since(t_encode);
  if (sync_after_main && !wait_fence(main_slot)) {
    kill("deko3d sink fence timeout (fragmented main)");
    return false;
  }
  ++stats.submits;
  ++stats.agg_flushes;
  stats.max_segs_submit =
      std::max<uint64_t>(stats.max_segs_submit, pend_segs.size());
  stats.max_strips_submit = std::max<uint64_t>(
      stats.max_strips_submit,
      strips_color.size() + strips_depth.size());
  stats.max_tex_copies_submit = std::max<uint64_t>(
      stats.max_tex_copies_submit, tex_ups.size());
  stats.agg_segments += pend_segs.size();
  stats.submit_tris += pend_tris;
  stats.submit_us += us_since(t_submit);
  for (const TexUp& up : tex_ups) up.slot->uploaded = true;
  // Epoch: regioes desenhadas ficam validas e sujas ate a
  // barreira real materializar (readback diferido).
  for (const Seg& s : pend_segs)
    rt_[active_].note_draw_rects(s.subrects.data(), s.subrects.size(),
                       s.depth_ensured, s.zwrite,
                       s.color_mask != 0);  // rt71 mask0 nao valida cor
  // rt26: redraw de cor desde o snapshot held (HUD dentro de
  // area ja valid era invisivel ao diff de valid). So epoch
  // do snapshot; overflow invalida o refresh, nao o held.
  // rt27: so rect pequeno (HUD) entra na lista -- subrect de
  // cena estourava o cap 128/present e o overflow matava o
  // refresh inteiro (hudgpu0/skip119 w1g6). Cena contada.
  if (held_valid && held_epoch_i == active_ &&
      rt_[active_].fbp == held_fbp &&
      rt_[active_].fbw == held_fbw &&
      rt_[active_].frame_psm == held_psm) {
    const int64_t rect_cap = int64_t(held_w) * held_h /
                             kGpuHeldHudRectMaxFracDen;
    for (const Seg& s : pend_segs) {
      if (s.color_mask == 0) continue;
      for (const GpuRect& r : s.subrects) {
        if (r.empty()) continue;
        if (rect_cap <= 0 || r.area() > rect_cap) {
          stats.rt27_hud_scene_px += uint64_t(r.area());
          ++stats.rt27_hud_scene_rects;
          continue;
        }
        // rt28b: acumulador priorizado cap128; overflow
        // despeja o pior contado, nunca limpa o lote
        // (390v hudrefresh0/ovf161).
        const uint64_t drop0 = held_redraw.dropped_rects;
        const uint64_t evict0 = held_redraw.evicted_rects;
        held_redraw.add(r);
        stats.rt28_hud_dropped +=
            held_redraw.dropped_rects - drop0;
        stats.rt28_hud_evicted +=
            held_redraw.evicted_rects - evict0;
        // rt29: espelho cumulativo do acumulador (despejo
        // por classe + coalescidos; settle tambem soma aqui
        // na proxima coleta, cumulativo exato).
        for (int ci = 0; ci < 3; ++ci)
          stats.rt29_hud_drop_class[ci] =
              held_redraw.dropped_class[ci];
        stats.rt29_hud_coalesced = held_redraw.coalesced_rects;
      }
    }
  }
  pend_verts.clear();
  pend_segs.clear();
  pend_tris = 0;
  gpu_tex_protect_accumulate(prev_texes, pend_texes);
  stats.rt19_prev_texes = prev_texes.size();
  stats.rt21c_prev_max =
      std::max<uint64_t>(stats.rt21c_prev_max, prev_texes.size());
  pend_texes.clear();
  return true;
}

// Materializa um epoch: readback EXATO dos dirty_rects em
// chunks que cabem no staging (B1: nunca uniao -- gap da uniao
// escreveria lixo do RT sobre a VRAM), merge na VRAM unica.
// keep mantem epoch valido/limpo; senao invalida.
bool Deko3dSink::Impl::materialize_slot(
    int slot_i, bool keep_epoch,
    const std::vector<uint32_t>* only_pages,
    const std::vector<GpuWriteRect>* read_rects,
    bool read_complete, gs::Rt73MatPartialCause cause73) {
  if (slot_i == active_ && !flush_aggregate()) return false;
  GpuResidentState& rt = rt_[slot_i];
  if (!rt.has_dirty()) {
    if (!keep_epoch && rt.key_valid) {
      rt.invalidate();
      ++stats.invalidations;
      empty_recoverable_[slot_i] = false;  // rt22
    } else if (keep_epoch && rt.key_valid &&
               last_draw_seq_[slot_i] > 0) {
      empty_recoverable_[slot_i] = true;  // rt22 VRAM autoridade
    }
    dirty_batches_[slot_i] = dirty_tris_[slot_i] = 0;
    dirty_seq_[slot_i] = 0;
    return !stats.dead;
  }
  const auto t_mat = Clock::now();
  const uint64_t merge_us0 = stats.merge_us;  // rt63 rb excl merge
  // rt9 parcial: so rects que cruzam only_pages mergeiam; o
  // resto continua dirty (RT segue autoridade daquela area ate
  // a barreira real). Lista exata (B1: nunca uniao/gap).
  std::vector<GpuRect> rects_c, rects_z, keep_c, keep_z;
  if (!only_pages) {
    // rt57 ms: coalesce EXATO tambem no full (parcial ja
    // fazia); rect sobreposto/adjacente nao paga rb+merge
    // duplicado. saved_px contado p/ gate.
    auto coal = [this](std::vector<GpuRect> in) {
      int64_t before = 0;
      for (const GpuRect& r : in) before += r.area();
      std::vector<GpuRect> out = gpu_rects_coalesce(in);
      int64_t after = 0;
      for (const GpuRect& r : out) after += r.area();
      stats.rt57_mat_coalesce_saved_px +=
          gpu_rt57_coalesce_saved_px(uint64_t(before),
                                     uint64_t(after));
      ++stats.rt57_mat_coalesce_calls;
      return out;
    };
    rects_c = coal(rt.dirty_rects);
    rects_z = coal(rt.dirty_z_rects);
  } else {
    // rt27b clip: so celulas de pagina tocadas mergeiam agora
    // (rb/merge eram o maior custo: 71MB/252ms por janela);
    // resto do dirty segue residente p/ a barreira real.
    // Particao exata clip+resto=rect (sem gap, sem overlap).
    ++stats.rt27_mat_partial_calls;
    ++stats.rt73_matpartial_cause[int(cause73)];  // rt73 soma fecha
    // rt68 B: clip pelo rect de leitura EXATO (nao celula de
    // pagina) quando todo rect casa cor ou depth deste epoch
    // no ciclo sem alias; resto segue dirty residente.
    bool rt68_exact_clip = false;
    if (read_rects && read_complete && !read_rects->empty()) {
      std::vector<GpuRect> read_c, read_z;
      bool all_match = true;
      for (const GpuWriteRect& wr : *read_rects) {
        if (gpu_write_rect_exact_for_plane(
                wr, rt.fbp, rt.fbw, rt.frame_psm))
          read_c.push_back(wr.rect);
        else if (gpu_write_rect_exact_for_plane(
                     wr, rt.zbp, rt.fbw, rt.zpsm))
          read_z.push_back(wr.rect);
        else
          all_match = false;
      }
      if (all_match) {
        rt68_exact_clip = true;
        rects_c = gpu_rt68_clip_dirty_to_read(
            rt.dirty_rects, read_c, &keep_c);
        rects_z = gpu_rt68_clip_dirty_to_read(
            rt.dirty_z_rects, read_z, &keep_z);
        ++stats.rt68_clip_exact;
        // rt68: area por soma (sem coalesce de telemetria,
        // mesmo criterio do clip de pagina) + clip-worth
        // rt28 tambem no exato: economia pequena nao paga
        // custo fixo nem deixa keep p/ proximo parcial
        // (log rt67 matpartial med1166/janela); merge full
        // limpa o dirty de uma vez, contado clip_full.
        int64_t total_px = 0, clip_px = 0;
        for (const GpuRect& r : rt.dirty_rects)
          total_px += r.area();
        for (const GpuRect& r : rt.dirty_z_rects)
          total_px += r.area();
        for (const GpuRect& r : rects_c) clip_px += r.area();
        for (const GpuRect& r : rects_z) clip_px += r.area();
        if ((!keep_c.empty() || !keep_z.empty()) &&
            !gpu_mat_clip_worth(clip_px, total_px)) {
          ++stats.rt68_clip_full_worth;
          rects_c = gpu_rects_coalesce(rt.dirty_rects);
          rects_z = gpu_rects_coalesce(rt.dirty_z_rects);
          keep_c.clear();
          keep_z.clear();
        } else if (total_px > clip_px) {
          stats.rt68_clip_saved_px +=
              uint64_t(total_px - clip_px);
        }
      } else {
        ++stats.rt68_clip_page_fallback;
      }
    }
    if (!rt68_exact_clip) {
    bool page_hit[512] = {};
    for (uint32_t pg : *only_pages) page_hit[pg & 511u] = true;
    auto clip_list = [&](const std::vector<GpuRect>& in,
                         uint32_t base, uint32_t psm,
                         std::vector<GpuRect>& out,
                         std::vector<GpuRect>& keep) {
      for (const GpuRect& r : in) {
        std::vector<GpuRect> clip = gpu_rect_clip_to_pages(
            r, base, rt.fbw, psm, page_hit);
        if (clip.empty()) { keep.push_back(r); continue; }
        int64_t clip_px = 0;
        for (const GpuRect& c : clip) clip_px += c.area();
        if (clip_px >= r.area()) { out.push_back(r); continue; }
        stats.rt27_mat_clip_saved_px +=
            uint64_t(r.area() - clip_px);
        stats.rt27_mat_clip_rects += clip.size();
        out.insert(out.end(), clip.begin(), clip.end());
        std::vector<GpuRect> rest =
            gpu_rect_minus_list(r, clip);
        keep.insert(keep.end(), rest.begin(), rest.end());
      }
    };
    const uint64_t saved0 = stats.rt27_mat_clip_saved_px;
    clip_list(rt.dirty_rects, rt.fbp, rt.frame_psm, rects_c,
              keep_c);
    clip_list(rt.dirty_z_rects, rt.zbp, rt.zpsm, rects_z,
              keep_z);
    rects_c = gpu_rects_coalesce(rects_c);
    rects_z = gpu_rects_coalesce(rects_z);
    keep_c = gpu_rects_coalesce(keep_c);
    keep_z = gpu_rects_coalesce(keep_z);
    // rt28b clip worth: economia pequena paga custo fixo e
    // o resto volta no proximo parcial (mat 3,1x no 390v);
    // merge full limpa o dirty de uma vez, contado.
    if (!keep_c.empty() || !keep_z.empty()) {
      int64_t clip_px = 0, total_px = 0;
      for (const GpuRect& r : rects_c) clip_px += r.area();
      for (const GpuRect& r : rects_z) clip_px += r.area();
      for (const GpuRect& r : rt.dirty_rects)
        total_px += r.area();
      for (const GpuRect& r : rt.dirty_z_rects)
        total_px += r.area();
      stats.rt28_mat_clip_px += uint64_t(clip_px);
      stats.rt28_mat_total_px += uint64_t(total_px);
      if (gpu_mat_clip_worth(clip_px, total_px)) {
        ++stats.rt28_mat_clip;
      } else {
        ++stats.rt28_mat_full;
        stats.rt27_mat_clip_saved_px = saved0;
        rects_c = rt.dirty_rects;
        rects_z = rt.dirty_z_rects;
        keep_c.clear();
        keep_z.clear();
      }
    }
    }  // rt68 clip pagina (fallback)
  }
  const bool partial = !keep_c.empty() || !keep_z.empty();
  if (rects_c.empty() && rects_z.empty()) return !stats.dead;
  const uint32_t fbw = std::max<uint32_t>(1, rt.fbw);
  if (scratch.size() < size_t(kRegionBytes) / 4 * 2)
    scratch.resize(size_t(kRegionBytes) / 4 * 2);
  size_t ic = 0, iz = 0;
  while (ic < rects_c.size() || iz < rects_z.size()) {
    ++stats.readback_chunks;
    const GpuFenceRingStep step = gpu_fence_ring_step(seq);
    const uint32_t slot = step.slot;
    if (step.wait_fence && !wait_fence(slot)) {
      kill("deko3d sink fence timeout (readback slot)");
      return false;
    }
    if (dkQueueIsInErrorState(queue)) {
      kill("deko3d sink queue error (materialize)");
      return false;
    }
    uint8_t* staging =
        static_cast<uint8_t*>(dkMemBlockGetCpuAddr(this->staging[slot]));
    const DkGpuAddr staging_gpu =
        dkMemBlockGetGpuAddr(this->staging[slot]);
    const auto t_rb_encode = Clock::now();  // rt76 folha
    ++stats.rt76_rb_chunks;
    DkCmdBuf cb = cmdbuf;
    dkCmdBufClear(cb);
    dkCmdBufAddMemory(cb, cmd_mem, slot * kCmdSlotBytes,
                      kCmdSlotBytes);
    rt76_dk_barrier(cb, DkBarrier_Full,
                    DkInvalidateFlags_L2Cache |
                        DkInvalidateFlags_Shader |
                        DkInvalidateFlags_Image |
                        DkInvalidateFlags_Descriptors |
                        DkInvalidateFlags_Zcull);
    DkImageView color_view, depth_view;
    dkImageViewDefaults(&color_view, &rt_color_[slot_i]);
    dkImageViewDefaults(&depth_view, &rt_depth_[slot_i]);
    const uint32_t cap_px = kRegionBytes / 4;
    std::vector<uint32_t> offs_c, offs_z;
    uint32_t run_c = 0, run_z = 0;
    const size_t ic0 = ic, iz0 = iz;
    while (ic < rects_c.size() &&
           (ic - ic0) + (iz - iz0) < kChunkMaxRects &&
           (run_c == 0 ||
            run_c + uint32_t(rects_c[ic].area()) <= cap_px)) {
      const GpuRect& r = rects_c[ic++];
      offs_c.push_back(run_c);
      run_c += uint32_t(r.area());
      const DkImageRect rect{uint32_t(r.x0), uint32_t(r.y0), 0,
                             uint32_t(r.x1 - r.x0),
                             uint32_t(r.y1 - r.y0), 1};
      const DkCopyBuf buf{staging_gpu + kOffColor +
                              offs_c.back() * 4, 0, 0};
      dkCmdBufCopyImageToBuffer(cb, &color_view, &rect, &buf, 0);
    }
    while (iz < rects_z.size() &&
           (ic - ic0) + (iz - iz0) < kChunkMaxRects &&
           (run_z == 0 ||
            run_z + uint32_t(rects_z[iz].area()) <= cap_px)) {
      const GpuRect& r = rects_z[iz++];
      offs_z.push_back(run_z);
      run_z += uint32_t(r.area());
      const DkImageRect rect{uint32_t(r.x0), uint32_t(r.y0), 0,
                             uint32_t(r.x1 - r.x0),
                             uint32_t(r.y1 - r.y0), 1};
      const DkCopyBuf buf{staging_gpu + kOffDepth +
                              offs_z.back() * 4, 0, 0};
      dkCmdBufCopyImageToBuffer(cb, &depth_view, &rect, &buf, 0);
    }
    stats.max_rects_chunk = std::max<uint64_t>(
        stats.max_rects_chunk, (ic - ic0) + (iz - iz0));
    const DkCmdList list = dkCmdBufFinishList(cb);
    stats.rt76_rb_encode_us += us_since(t_rb_encode);
    const auto t_rb_submit = Clock::now();  // rt76 folha
    {
      std::unique_lock<std::mutex> lock;
      if (!own_queue_created && submit_mutex)
        lock = std::unique_lock<std::mutex>(*submit_mutex);
      rt76_dk_submit(queue, list);
      dkQueueSignalFence(queue, &fences[slot], true);
      fence_used[slot] = true;
      fence_ts[slot] = Clock::now();
      fence_ts_valid[slot] = true;
      dkQueueFlush(queue);
    }
    stats.rt76_rb_submit_us += us_since(t_rb_submit);
    ++seq;
    const auto t_rb_fence = Clock::now();  // rt76 folha
    if (!wait_fence(slot)) {
      stats.rt76_rb_fence_wait_us += us_since(t_rb_fence);
      kill("deko3d sink fence timeout (materialize)");
      return false;
    }
    stats.rt76_rb_fence_wait_us += us_since(t_rb_fence);
    stats.readback_bytes += uint64_t(run_c + run_z) * 4;
    const auto t_merge = Clock::now();
    const auto t_rb_copy = Clock::now();  // rt76 folha
    std::memcpy(scratch.data(), staging + kOffColor, run_c * 4);
    std::memcpy(scratch.data() + kRegionBytes / 4,
                staging + kOffDepth, run_z * 4);
    stats.rt76_rb_copy_us += us_since(t_rb_copy);
    const uint32_t* out_color = scratch.data();
    const float* out_depth = reinterpret_cast<const float*>(
        scratch.data() + kRegionBytes / 4);
    uint32_t* vram_words = vram.data();
    // rt15 PSM fora do loop; rt16 CT32/CT24/Z24 por pares/
    // bloco (CT24/Z24 preservam byte alto, oraculo host);
    // CT16 pack16 e resto generico intactos.
    for (size_t i = ic0; i < ic; ++i) {
      const GpuRect& r = rects_c[i];
      const uint32_t* src = out_color + offs_c[i - ic0];
      const int w = r.x1 - r.x0;
      if (rt.frame_psm == sw::PSMCT32) {
        gpu_merge_ct32_rect(src, vram_words, rt.fbp * 32u, fbw, r);
      } else if (rt.frame_psm == sw::PSMCT24) {
        gpu_merge_ct24_rect(src, vram_words, rt.fbp * 32u, fbw, r);
      } else if (rt.frame_psm == sw::PSMCT16 ||
                 rt.frame_psm == sw::PSMCT16S) {
        const bool s = rt.frame_psm == sw::PSMCT16S;
        for (int y = r.y0; y < r.y1; ++y)
          for (int x = r.x0; x < r.x1; ++x)
            sw::wr16(vram_words,
                     sw::ct16_half(rt.fbp * 32u, fbw, uint32_t(x),
                                   uint32_t(y), s),
                     pack16(src[size_t(y - r.y0) * w + (x - r.x0)]));
      } else {
        for (int y = r.y0; y < r.y1; ++y)
          for (int x = r.x0; x < r.x1; ++x)
            sw::write_px(vram_words, rt.frame_psm, rt.fbp * 32u,
                         fbw, uint32_t(x), uint32_t(y),
                         src[size_t(y - r.y0) * w + (x - r.x0)]);
      }
    }
    for (size_t i = iz0; i < iz; ++i) {
      const GpuRect& r = rects_z[i];
      const float* src = out_depth + offs_z[i - iz0];
      const int w = r.x1 - r.x0;
      if (rt.zpsm == sw::PSMZ24) {
        gpu_merge_z24_rect(src, vram_words, rt.zbp * 32u, fbw, r);
      } else {
        for (int y = r.y0; y < r.y1; ++y)
          for (int x = r.x0; x < r.x1; ++x) {
            const uint32_t z = gpu_z24_quantize(
                src[size_t(y - r.y0) * w + (x - r.x0)]);
            sw::write_px(vram_words, rt.zpsm, rt.zbp * 32u, fbw,
                         uint32_t(x), uint32_t(y), z);
          }
      }
    }
    const uint64_t merge_chunk_us = us_since(t_merge);
    stats.merge_us += merge_chunk_us;
    ++stats.rt76_merge_calls;
    stats.rt76_merge_max_us =
        std::max(stats.rt76_merge_max_us, merge_chunk_us);
  }
  // rt63 ms: rb exclui merge (antes conta dupla no log).
  const uint64_t rb_this_us = gpu_rt63_rb_excl_merge_us(
      us_since(t_mat), stats.merge_us - merge_us0);
  stats.readback_us += rb_this_us;
  stats.rt76_rb_max_us =
      std::max(stats.rt76_rb_max_us, rb_this_us);
  ++stats.materializes;
  if (partial) ++stats.feedback_partial;
  stats.materialize_us += us_since(t_mat);
  stats.materialize_max_us =
      std::max(stats.materialize_max_us, us_since(t_mat));
  // Escrita do merge registrada por pagina (memo rt9 so cai
  // p/ textura cujo footprint cruza o que foi mergeado).
  {
    // P2: bitset de 512 paginas, mesma lista ordenada unica do
    // vetor+sort+unique, sem duplicatas nem sort por merge.
    GpuPageBitset written_bits;
    for (const GpuRect& r : rects_c)
      written_bits.add_rect(r, rt.fbp, rt.fbw, rt.frame_psm);
    for (const GpuRect& r : rects_z)
      written_bits.add_rect(r, rt.zbp, rt.fbw, rt.zpsm);
    const std::vector<uint32_t> written = written_bits.to_sorted();
    note_write_pages(written);
    // rt21b: merge escreveu VRAM -- valid do OUTRO epoch sobre
    // essas paginas vira stale (seed seguinte pularia a
    // reposicao e pixel pre-merge voltaria). Subtrai so o
    // valid; dirty do outro e ordem de merge nao mudam.
    // Vale tambem no parcial (merge parcial escreve igual).
    if (epochs_ > 1) {
      GpuResidentState& ort = rt_[1 - slot_i];
      if (gpu_materialize_subtract_other(epochs_, ort.key_valid,
                                         written.size())) {
        // Valid n dirty do outro e o conteudo mais novo: fora
        // do subtract (ver gpu_materialize_subtract_pages).
        const std::vector<uint32_t> sub_pages =
            gpu_materialize_subtract_pages(
                written, epoch_dirty_pages(1 - slot_i));
        std::vector<std::pair<uint32_t, uint32_t>> ranges;
        for (uint32_t pg : sub_pages) {
          if (!ranges.empty() && ranges.back().second == pg)
            ++ranges.back().second;
          else
            ranges.push_back({pg, pg + 1u});
        }
        const int64_t sub_px = ort.subtract_write_pages(ranges);
        if (sub_px > 0) {
          ++stats.rt21b_mat_sub;
          stats.rt21b_mat_sub_px += uint64_t(sub_px);
        }
      }
    }
  }
  if (partial) {
    // Dirty restante segue residente; unioes de telemetria
    // recalculadas da lista exata restante.
    rt.dirty_rects = keep_c;
    rt.dirty_z_rects = keep_z;
    rt.dirty = gpu_rects_union(keep_c);
    rt.dirty_z = gpu_rects_union(keep_z);
    return true;
  }
  stats.deferred_batches += dirty_batches_[slot_i];
  dirty_batches_[slot_i] = dirty_tris_[slot_i] = 0;
  dirty_seq_[slot_i] = 0;
  rt.after_materialize(keep_epoch);
  if (!keep_epoch) {
    ++stats.invalidations;
    empty_recoverable_[slot_i] = false;  // rt22
  } else if (rt.key_valid && last_draw_seq_[slot_i] > 0) {
    empty_recoverable_[slot_i] = true;  // rt22 merge provado
  }
  return true;
}

bool Deko3dSink::Impl::materialize(bool keep_epoch) {
  return materialize_slot(active_, keep_epoch);
}

bool Deko3dSink::Impl::materialize_all(bool keep_epoch) {
  // rt11: dirty mais antigo mergeia primeiro (cronologia); o
  // merge do epoch novo sobrescreve onde cruzam.
  int first, second;
  gpu_materialize_order(dirty_seq_[0],
                        epochs_ > 1 ? dirty_seq_[1] : 0, epochs_,
                        first, second);
  if (first != 0) ++stats.rt11_mat_order_swap;
  // rt11b: falha no primeiro nao tenta o segundo (merge fora
  // de ordem sobre VRAM velha); kill ja invalidou os dois.
  if (!materialize_slot(first, keep_epoch)) return false;
  if (epochs_ > 1) return materialize_slot(second, keep_epoch);
  return true;
}

// Paginas de `ranges` nao cobertas por nenhum rect (particao
// por fonte do subtract exato rt16).
static std::vector<std::pair<uint32_t, uint32_t>>
page_ranges_minus_rects(
    const std::vector<std::pair<uint32_t, uint32_t>>& ranges,
    const std::vector<GpuWriteRect>& rects) {
  bool covered[512] = {};
  std::vector<uint32_t> pages;
  for (const GpuWriteRect& wr : rects) {
    pages.clear();
    gpu_write_rect_pages(wr, pages);
    for (uint32_t pg : pages) covered[pg & 511u] = true;
  }
  std::vector<std::pair<uint32_t, uint32_t>> out;
  for (const auto& rg : gpu_split_page_ranges(ranges))
    for (uint32_t pg = rg.first; pg < rg.second; ++pg)
      if (!covered[pg & 511u]) out.push_back({pg, pg + 1u});
  return out;
}

void Deko3dSink::Impl::subtract_valid_all(
    const std::vector<std::pair<uint32_t, uint32_t>>& write_ranges,
    const std::vector<GpuWriteRect>& write_rects,
    const std::vector<std::pair<uint32_t, uint32_t>>* page_ranges) {
  // rt11: subtract e wrap-aware (&511); conta wrap.
  // rt16: rect exato por plano onde casa, celula onde nao casa.
  for (const auto& rg : write_ranges)
    if (rg.second > 512u) ++stats.rt11_wrap_ranges;
  const std::vector<std::pair<uint32_t, uint32_t>> derived =
      page_ranges ? std::vector<std::pair<uint32_t, uint32_t>>{}
                  : page_ranges_minus_rects(write_ranges,
                                            write_rects);
  const auto& cell_ranges = page_ranges ? *page_ranges : derived;
  for (int i = 0; i < epochs_; ++i) {
    int64_t exact_px = 0;
    const int64_t total = rt_[i].subtract_write_exact(
        cell_ranges, write_rects.data(), write_rects.size(),
        &exact_px);
    stats.valid_subtract_px += uint64_t(total);
    stats.rt16_sub_exact_px += uint64_t(exact_px);
    stats.rt16_sub_page_px += uint64_t(total - exact_px);
  }
  // rt26: escrita CPU desde o snapshot held, com rects.
  // Strip refresh so entra se isto mudou e so na intersecao
  // (gap de contabilidade sem escrita nao recopia VRAM velha).
  if (!write_ranges.empty() || !write_rects.empty()) {
    ++cpu_subtract_seq;
    if (held_valid && held_epoch_i >= 0) {
      auto note_rect = [&](const GpuRect& r) {
        if (r.empty() || held_cpu_dirty_overflow) return;
        if (held_cpu_dirty_rects.size() >= 128) {
          held_cpu_dirty_overflow = true;
          held_cpu_dirty_rects.clear();
          return;
        }
        held_cpu_dirty_rects.push_back(r);
      };
      for (const GpuWriteRect& wr : write_rects)
        if (gpu_write_rect_matches_plane(wr, held_fbp, held_fbw,
                                         held_psm))
          note_rect(wr.rect);
      const int ph = gpu_page_h(held_psm);
      const uint32_t fw = std::max<uint32_t>(1, held_fbw);
      for (const auto& rg :
           gpu_split_page_ranges(cell_ranges)) {
        for (uint32_t pg = rg.first; pg < rg.second; ++pg) {
          if (pg < held_fbp) continue;
          const uint32_t rel = pg - held_fbp;
          const int x = int((rel % fw) * 64u);
          const int y = int((rel / fw) * uint32_t(ph));
          if (x >= held_w || y >= held_h) continue;
          note_rect(GpuRect{x, y,
                            std::min(held_w, x + 64),
                            std::min(held_h, y + ph)});
        }
      }
      if (!held_cpu_dirty_overflow &&
          held_cpu_dirty_rects.size() > 64)
        held_cpu_dirty_rects =
            gpu_rects_coalesce(held_cpu_dirty_rects);
    }
  }
  note_write_ranges(write_ranges);  // memo rt9: so quem cruza
}

// Dirty (incl. pend do ativo) cruza alguma pagina dos ranges?
bool Deko3dSink::Impl::epoch_dirty_overlaps(
    int slot,
    const std::vector<std::pair<uint32_t, uint32_t>>& ranges_in) const {
  // rt11: ranges cruzando 511 partidos (pagina fisica &511).
  const std::vector<std::pair<uint32_t, uint32_t>> ranges =
      gpu_split_page_ranges(ranges_in);
  // rt18: bitmap das paginas tocadas; hit vira O(paginas),
  // nao O(paginas x ranges) com duplicatas (q7yw barrier
  // 548 chamadas/present, maioria skip).
  bool page_hit[512] = {};
  for (const auto& rg : ranges)
    for (uint32_t pg = rg.first; pg < rg.second && pg < 512u; ++pg)
      page_hit[pg] = true;
  const GpuResidentState& rt = rt_[slot];
  if (!rt.key_valid) return false;
  // rt9: paginas EXATAS do dirty x intervalos tocados (o
  // intervalo [lo,hi) do rect inventava gaps de stride e
  // materializava a toa; ranges do core seguem intervalos).
  auto hit = [&](const std::vector<GpuRect>& rects, uint32_t base,
                 uint32_t psm) {
    // Pre-filtro barato por intervalo da uniao; exato so se cruza.
    const GpuRect u = gpu_rects_union(rects);
    if (u.empty()) return false;
    const int ph = gpu_page_h(psm);
    const uint32_t w = std::max<uint32_t>(1, rt.fbw);
    const uint32_t lo = base +
        uint32_t(std::max(0, u.y0) / ph) * w +
        uint32_t(std::max(0, u.x0) >> 6);
    const uint32_t hi = base +
        uint32_t((std::max(1, u.y1) - 1) / ph) * w +
        uint32_t((std::max(1, u.x1) - 1) >> 6) + 1;
    bool interval_hit = hi > 512u;  // wrap: sem pre-filtro
    for (uint32_t pg = lo; pg < hi && pg < 512u && !interval_hit;
         ++pg)
      interval_hit = page_hit[pg];
    if (!interval_hit) return false;
    std::vector<uint32_t> pages;
    for (const GpuRect& r : rects)
      gpu_rect_pages(r, base, rt.fbw, psm, pages);
    for (uint32_t pg : pages)
      if (pg < 512u && page_hit[pg]) return true;
    return false;
  };
  if (hit(rt.dirty_rects, rt.fbp, rt.frame_psm) ||
      hit(rt.dirty_z_rects, rt.zbp, rt.zpsm))
    return true;
  if (slot == active_)
    for (const Seg& sg : pend_segs)
      if (hit(sg.subrects, rt.fbp, rt.frame_psm) ||
          hit(sg.subrects, rt.zbp, rt.zpsm))
        return true;
  return false;
}

std::vector<uint32_t> Deko3dSink::Impl::epoch_dirty_pages(
    int slot) const {
  std::vector<uint32_t> pages;
  const GpuResidentState& rt = rt_[slot];
  if (!rt.key_valid) return pages;
  for (const GpuRect& r : rt.dirty_rects)
    gpu_rect_pages(r, rt.fbp, rt.fbw, rt.frame_psm, pages);
  for (const GpuRect& r : rt.dirty_z_rects)
    gpu_rect_pages(r, rt.zbp, rt.fbw, rt.zpsm, pages);
  if (slot == active_)
    for (const Seg& sg : pend_segs) {
      for (const GpuRect& r : sg.subrects) {
        gpu_rect_pages(r, rt.fbp, rt.fbw, rt.frame_psm, pages);
        gpu_rect_pages(r, rt.zbp, rt.fbw, rt.zpsm, pages);
      }
    }
  std::sort(pages.begin(), pages.end());
  pages.erase(std::unique(pages.begin(), pages.end()),
              pages.end());
  return pages;
}

bool Deko3dSink::Impl::materialize_partial_ordered(
    const std::vector<uint32_t>& pages, int* mats_out,
    const std::vector<GpuWriteRect>* read_rects,
    bool read_complete, gs::Rt73MatPartialCause cause73) {
  if (mats_out) *mats_out = 0;
  std::vector<std::pair<uint32_t, uint32_t>> ranges;
  ranges.reserve(pages.size());
  for (uint32_t pg : pages) ranges.push_back({pg, pg + 1u});
  int first, second;
  gpu_materialize_order(dirty_seq_[0],
                        epochs_ > 1 ? dirty_seq_[1] : 0, epochs_,
                        first, second);
  const int order[2] = {first, second};
  bool overlaps[2] = {false, false};
  for (int n = 0; n < epochs_; ++n)
    overlaps[n] = epoch_dirty_overlaps(order[n], ranges);
  if (!overlaps[0] && !overlaps[1]) {
    ++stats.rt18_barrier_fast_skip;
    return !stats.dead;
  }
  // Guard A-B-A: novo parcial + dirty cruzado -> velho FULL
  // antes (senao rect velho restante sobrescreve o merge
  // novo no materialize posterior). Vale p/ barreira fina,
  // refuse_fine e feedback parcial. rt18: so monta as paginas
  // dos dois epochs se o novo cruza (guard retorna false sem
  // isso; antes avaliava os dois sorts sempre).
  const bool cross =
      epochs_ > 1 && overlaps[1] &&
      gpu_partial_cross_guard(epoch_dirty_pages(order[0]),
                              epoch_dirty_pages(order[1]),
                              overlaps[1]);
  for (int n = 0; n < epochs_; ++n) {
    const int i = order[n];
    if (n == 0 && cross) {
      if (!materialize_slot(i, true)) return false;
      ++stats.rt14_cross_full;
      ++stats.rt73_cross_full_cause[int(cause73)];
      if (mats_out) ++*mats_out;
    } else if (overlaps[n]) {
      if (!materialize_slot(i, true, &pages, read_rects,
                            read_complete, cause73))
        return false;
      if (mats_out) ++*mats_out;
    }
  }
  return !stats.dead;
}

bool Deko3dSink::submit(const gs::GpuTriBatch& batch) {
  return submit_reason(batch, gs::GpuFlushReason::FlagOff);
}

int Deko3dSink::last_prepare_fail_reason() const {
  return impl_->stats.rt73_last_prepfail;
}
void Deko3dSink::note_rt47b_blend_replay(bool ok) {
  if (ok) ++impl_->stats.rt47b_replay_ok;
  else ++impl_->stats.rt47b_replay_fail;
}

bool Deko3dSink::submit_reason(const gs::GpuTriBatch& batch,
                               gs::GpuFlushReason reason) {
  Impl& im = *impl_;
  const bool real = gs::gpu_flush_is_real_barrier(reason);
  // Recusa fina (rt8): replay CPU escreve o bbox do batch.
  // Materializa (keep) so epoch cujo dirty cruza essas paginas,
  // subtrai as paginas escritas do valid dos dois: epoch segue
  // vivo, merge posterior nao sobrescreve o replay.
  gs::GpuDrawPlan plan;
  auto refuse_fine_inner = [&](gs::GpuSinkRefusal r) {
    // rt12c [ALTA]: capturar o touch ANTES de limpar e fundir
    // (gpu_refuse_touch_plan): dirty que cruza leitura/escrita
    // do prim CPU/xfer seguinte materializa parcial, escrita
    // subtrai valid e registra no memo -- antes o touch era
    // descartado e o merge sobrescrevia o prim CPU.
    const bool touch_set = im.touch_hint_set;
    const auto touch_wr = im.touch_write;
    const auto touch_rd = im.touch_read;
    const auto touch_rects = im.touch_write_rects;
    im.touch_hint_set = false;
    im.touch_write.clear();
    im.touch_read.clear();
    im.touch_write_rects.clear();
    im.touch_read_rects.clear();
    im.touch_write_exact = false;
    // rt68 pisca8: px do bbox recusado por classe.
    ++im.stats.rt68_refusal_px_class[
        gs::gpu_rt68_refusal_px_class(
            int64_t(std::max(0, batch.bx1 - batch.bx0)) *
            std::max(0, batch.by1 - batch.by0))];
    if (r == gs::GpuSinkRefusal::PremulClamp) {
      ++im.stats.rt12c_premul_refused;
      im.stats.rt12c_premul_alpha_reg = plan.alpha_reg;
    }
    // rt13: wr EXATO (paginas do bbox FB+Z coalescidas), nao
    // intervalo linear com gaps de stride -- subtract linear
    // matava valid de pagina nao escrita (subpx 248M no tbb2)
    // e forcava re-seed/readback a toa.
    std::vector<std::pair<uint32_t, uint32_t>> wr;
    {
      std::vector<uint32_t> pg;
      const GpuRect bb{std::max(0, batch.bx0), std::max(0, batch.by0),
                       std::max(1, batch.bx1), std::max(1, batch.by1)};
      gpu_rect_pages(bb, batch.fbp, batch.fbw, batch.st.frame_psm, pg);
      gpu_rect_pages(bb, batch.zbp, batch.fbw, batch.st.zpsm, pg);
      std::sort(pg.begin(), pg.end());
      pg.erase(std::unique(pg.begin(), pg.end()), pg.end());
      for (uint32_t p : pg) {
        if (!wr.empty() && wr.back().second == p) ++wr.back().second;
        else wr.push_back({p, p + 1u});
      }
    }
    // rt11: replay CPU LE a textura e ESCREVE o bbox. Dirty que
    // cruza footprint u bbox materializa (parcial, ordem
    // cronologica) ANTES do replay -- senao le texel velho da
    // VRAM e o merge posterior sobrescreve o replay. Vale p/
    // ClampMode (plano ja tem textura/crop), auto-feedback e
    // qualquer recusa com textura; sem plano, footprint da
    // textura inteira do batch (conservador).
    std::vector<uint32_t> foot;
    if (plan.texture.present) {
      gpu_tex_footprint_page_list(plan.texture, foot);
    } else if (batch.st.tme) {
      GpuTextureUpload t;
      t.present = true;
      t.tex0.tbp0 = uint16_t(batch.st.tex_tbp0);
      t.tex0.tbw = uint16_t(std::max<uint32_t>(1, batch.st.tex_tbw));
      t.tex0.psm = uint8_t(batch.st.tex_psm);
      t.tex0.tw = uint8_t(batch.st.tex_tw);
      t.tex0.th = uint8_t(batch.st.tex_th);
      gpu_tex_footprint_page_list(t, foot);
    }
    // Paginas do bbox (FB+Z, exatas &511) entram no conjunto.
    {
      const GpuRect bb{std::max(0, batch.bx0), std::max(0, batch.by0),
                       std::max(1, batch.bx1), std::max(1, batch.by1)};
      gpu_rect_pages(bb, batch.fbp, batch.fbw,
                     batch.st.frame_psm, foot);
      gpu_rect_pages(bb, batch.zbp, batch.fbw, batch.st.zpsm, foot);
      std::sort(foot.begin(), foot.end());
      foot.erase(std::unique(foot.begin(), foot.end()), foot.end());
    }
    im.stats.rt11_refuse_foot += foot.size();
    const gs::GpuRefuseTouchPlan tp = gs::gpu_refuse_touch_plan(
        foot, wr, touch_set, touch_rd, touch_wr);
    if (tp.had_touch) {
      ++im.stats.rt12c_refuse_touch;
      im.stats.rt12c_refuse_touch_pages += tp.mat_pages.size();
    }
    // rt48: BlendReal cruzando dirty residente (pend incluso,
    // paginas bbox/footprint/touch) = flush ordenado COMPLETO
    // antes do replay CPU (materialize_all keep: epoch velho
    // mergeia antes do novo, nada de keep rect p/ depois do
    // replay). Sem cruzamento/outra recusa: parcial rt14 igual.
    // rt11b: falha de materialize NAO replaya sobre VRAM
    // velha em silencio: sink morto, lost contado, Dead.
    int refuse_mats = 0;
    bool rt48_cross = false;
    if (true) {  // rt53 causa8: toda recusa, nao so BlendReal
      std::vector<std::pair<uint32_t, uint32_t>> ranges;
      ranges.reserve(tp.mat_pages.size());
      for (uint32_t pg : tp.mat_pages)
        ranges.push_back({pg, pg + 1u});
      for (int i = 0; i < im.epochs_; ++i)
        rt48_cross = rt48_cross ||
                     im.epoch_dirty_overlaps(i, ranges);
    }
    if (rt48_cross) {  // rt54: ordem total revertida (ms)
      ++im.stats.rt53_order_cross;
      if (r == gs::GpuSinkRefusal::BlendReal)
        ++im.stats.rt48_order_cross;
      if (!im.materialize_all(true))
        return im.refuse(gs::GpuSinkRefusal::Dead, batch.prims());
      ++im.stats.rt53_order_flush;
      if (r == gs::GpuSinkRefusal::BlendReal)
        ++im.stats.rt48_order_flush;
      refuse_mats = 1;
    } else {
      ++im.stats.rt53_order_kept;
      if (r == gs::GpuSinkRefusal::BlendReal)
        ++im.stats.rt48_order_kept;
      if (!im.materialize_partial_ordered(
              tp.mat_pages, &refuse_mats, nullptr, false,
              gs::Rt73MatPartialCause::RefuseFine))
        return im.refuse(gs::GpuSinkRefusal::Dead, batch.prims());
    }
    im.stats.rt11_refuse_mat += uint64_t(refuse_mats);
    im.stats.barrier_keeps += uint64_t(refuse_mats);
    // bbox_wr u touch_write: subtract + memo (note_write_ranges
    // dentro de subtract_valid_all). rt16: rects exatos do
    // replay (bbox clipado, FB so se escreve cor, Z so se
    // zwrite) + rects do touch; resto segue por pagina.
    std::vector<GpuWriteRect> batch_rects;
    {
      const GpuRect bb{std::max(0, batch.bx0), std::max(0, batch.by0),
                       std::max(1, batch.bx1), std::max(1, batch.by1)};
      if (batch.st.fbmsk != 0xFFFFFFFFu)
        batch_rects.push_back(GpuWriteRect{batch.fbp, batch.fbw,
                                           batch.st.frame_psm, bb});
      if (batch.zwrite)
        batch_rects.push_back(GpuWriteRect{batch.zbp, batch.fbw,
                                           batch.st.zpsm, bb});
    }
    // Particao por fonte: pagina sem rect de uma fonte nao some
    // por cruzar pagina de rect da outra (escrita alheia na
    // mesma pagina subtrai celula, nunca fica stale).
    std::vector<std::pair<uint32_t, uint32_t>> cell_ranges =
        page_ranges_minus_rects(wr, batch_rects);
    {
      const auto touch_cell =
          page_ranges_minus_rects(touch_wr, touch_rects);
      cell_ranges.insert(cell_ranges.end(), touch_cell.begin(),
                         touch_cell.end());
    }
    std::vector<GpuWriteRect> sub_rects = touch_rects;
    sub_rects.insert(sub_rects.end(), batch_rects.begin(),
                     batch_rects.end());
    im.subtract_valid_all(tp.subtract_ranges, sub_rects,
                          &cell_ranges);
    return im.refuse(r, batch.prims());
  };
  auto refuse_fine = [&](gs::GpuSinkRefusal r) {
    const auto t17 = Clock::now();
    const bool ok17 = refuse_fine_inner(r);
    im.stats.rt17_refuse_us += us_since(t17);
    return ok17;
  };
  const auto t17_plan = Clock::now();
  const gs::GpuSinkRefusal gate =
      gs::gpu_plan_from_batch_gated(batch, plan);
  im.stats.rt17_plan_us += us_since(t17_plan);
  ++im.stats.rt17_plan_n;
  if (gate == gs::GpuSinkRefusal::BboxOutsideFb ||
      gate == gs::GpuSinkRefusal::Empty) {
    // Nada deste batch, mas barreira real ainda materializa o
    // diferido antes de CPU/xfer/present tocar a VRAM.
    return real ? barrier(reason) : true;
  }
  if (gate != gs::GpuSinkRefusal::None) return refuse_fine(gate);
  gs::Clut snapshot;
  const gs::Clut* clut = nullptr;
  if (plan.clut_present) {
    for (int i = 0; i < 512; ++i) snapshot.e[i] = plan.clut[i];
    clut = &snapshot;
  }
  const auto t17_add = Clock::now();
  const gs::GpuSinkRefusal r = im.add_plan(plan, clut);
  im.stats.rt17_add_us += us_since(t17_add);
  ++im.stats.rt17_add_n;
  if (r == gs::GpuSinkRefusal::BboxOutsideFb)
    return real ? barrier(reason) : true;
  if (r != gs::GpuSinkRefusal::None) return refuse_fine(r);
  if (!real) return true;  // agregado: seed/readback diferidos
  if (barrier(reason)) return true;
  // Materializacao morreu: core replaya ESTE batch (false);
  // lost_* fica so com os diferidos anteriores.
  if (im.stats.lost_batches > 0) --im.stats.lost_batches;
  im.stats.lost_tris -=
      std::min<uint64_t>(im.stats.lost_tris, plan.tris.size());
  return im.refuse(gs::GpuSinkRefusal::Dead, batch.prims());
}

void Deko3dSink::set_barrier_touch(
    const std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
  // Legado: tudo leitura+escrita (conservador).
  impl_->touch_write = ranges;
  impl_->touch_read = ranges;
  impl_->touch_write_rects.clear();
  impl_->touch_read_rects.clear();
  impl_->touch_kind = gs::GpuRt68WriteKind::Unknown;
  impl_->touch_write_exact = false;
  impl_->touch_read_complete = false;
  impl_->touch_hint_set = true;
}

void Deko3dSink::set_barrier_touch2(
    const std::vector<std::pair<uint32_t, uint32_t>>& write_ranges,
    const std::vector<std::pair<uint32_t, uint32_t>>& read_ranges) {
  impl_->touch_write = write_ranges;
  impl_->touch_read = read_ranges;
  impl_->touch_write_rects.clear();
  impl_->touch_read_rects.clear();
  impl_->touch_kind = gs::GpuRt68WriteKind::Unknown;
  impl_->touch_write_exact = false;
  impl_->touch_read_complete = false;
  impl_->touch_hint_set = true;
}

void Deko3dSink::set_barrier_touch3(
    const std::vector<std::pair<uint32_t, uint32_t>>& write_ranges,
    const std::vector<std::pair<uint32_t, uint32_t>>& read_ranges,
    const std::vector<gs::GpuWriteRect>& write_rects) {
  impl_->touch_write = write_ranges;
  impl_->touch_read = read_ranges;
  impl_->touch_write_rects = write_rects;
  impl_->touch_read_rects.clear();
  impl_->touch_kind = gs::GpuRt68WriteKind::Unknown;
  impl_->touch_write_exact = false;
  impl_->touch_read_complete = false;
  impl_->touch_hint_set = true;
}

void Deko3dSink::set_barrier_touch4(
    const std::vector<std::pair<uint32_t, uint32_t>>& write_ranges,
    const std::vector<std::pair<uint32_t, uint32_t>>& read_ranges,
    const std::vector<gs::GpuWriteRect>& write_rects,
    const std::vector<gs::GpuWriteRect>& read_rects,
    gs::GpuRt68WriteKind kind, bool write_exact,
    bool read_rects_complete) {
  impl_->touch_write = write_ranges;
  impl_->touch_read = read_ranges;
  impl_->touch_write_rects = write_rects;
  impl_->touch_read_rects = read_rects;
  impl_->touch_kind = kind;
  impl_->touch_write_exact = write_exact;
  impl_->touch_read_complete = read_rects_complete;
  impl_->touch_hint_set = true;
}

bool Deko3dSink::resident_dirty() const {
  return impl_ && (impl_->dirty_batches_total() > 0 ||
                   !impl_->pend_segs.empty());
}

bool Deko3dSink::resident_valid() const {
  if (!impl_) return false;
  for (int i = 0; i < impl_->epochs_; ++i) {
    const GpuResidentState& rt = impl_->rt_[i];
    // Valid vazio: direct semearia tudo mesmo; nao pagar touch
    // por prim CPU (licao rt5) p/ preservar epoch oco.
    if (rt.key_valid && (!rt.color_valid_rects.empty() ||
                         !rt.depth_valid_rects.empty()))
      return true;
  }
  return false;
}

bool Deko3dSink::resident_overlaps(uint32_t lo, uint32_t hi) const {
  const Impl& im = *impl_;
  const std::vector<std::pair<uint32_t, uint32_t>> rg{{lo, hi}};
  for (int i = 0; i < im.epochs_; ++i)
    if (im.epoch_dirty_overlaps(i, rg)) return true;
  return false;
}

int Deko3dSink::dual_c128_ok() const {
  return impl_->stats.rt11_blend_c128_ok;
}

int Deko3dSink::blend_exact_ok() const {
  return impl_->feedback_ok ? 1 : 0;
}

bool Deko3dSink::barrier(gs::GpuFlushReason reason) {
  Impl& im = *impl_;
  Rt17Timer t17_barrier(&im.stats.rt17_barrier_us);
  ++im.stats.rt76_barrier_calls;
  if (!im.stats.ready) return true;
  if (!gs::gpu_flush_is_real_barrier(reason)) {
    ++im.stats.rt76_barrier_not_real;
    return !im.stats.dead;  // StateChange/BatchFull: agrega segue
  }
  if (im.touch_hint_set &&
      (reason == gs::GpuFlushReason::CpuPrim ||
       reason == gs::GpuFlushReason::Xfer ||
       reason == gs::GpuFlushReason::Materialize)) {
    ++im.stats.rt76_barrier_touch;
    // rt68: move (barrier_skip598k no log rt67 pagava copia
    // de 4 vetores por barreira; touch e consumido aqui).
    const auto wr = std::move(im.touch_write);
    const auto rd = std::move(im.touch_read);
    const auto wr_rects = std::move(im.touch_write_rects);
    const auto rd_rects = std::move(im.touch_read_rects);
    const auto kind68 = im.touch_kind;
    const bool wo68 = im.touch_write_exact &&
        gs::gpu_rt68_writeonly_exact(kind68, false,
                                     !wr_rects.empty(), true);
    const bool rd_complete68 = im.touch_read_complete;
    im.touch_hint_set = false;
    im.touch_write.clear();
    im.touch_read.clear();
    im.touch_write_rects.clear();
    im.touch_read_rects.clear();
    im.touch_write_exact = false;
    // Barreira fina (rt8) + parcial (rt14): epoch cujo dirty
    // cruza leitura/escrita materializa KEEP so os dirty
    // rects que cruzam as paginas do touch (mesmo argumento
    // do refuse_fine: rect disjunto nao conflita com o CPU e
    // o merge posterior dele escreve paginas disjuntas da
    // escrita CPU); disjunto nao materializa. Vale tambem p/
    // Materialize com touch (CLUT rt14: le so o cbp).
    // Materialize sem touch (present/Flush/ReadVram) segue
    // full abaixo. Escrita subtrai do valid dos dois epochs.
    bool any_mat = false;
    // rt68 A: leitura materializa (clip B); escrita write-only
    // exata NAO materializa -- flush agregado (submit antes da
    // escrita CPU) + subtract dirty∩rect cor/depth sem
    // readback. Bbox triangulo nunca entra (kind prova).
    std::vector<std::pair<uint32_t, uint32_t>> all =
        wo68 ? std::vector<std::pair<uint32_t, uint32_t>>{} : wr;
    all.insert(all.end(), rd.begin(), rd.end());
    const std::vector<uint32_t> pages =
        gpu_page_ranges_to_pages(all);
    // Guard cross-epoch A-B-A dentro do helper (revisao rt14).
    int barrier_mats = 0;
    // rt74: leitura exata disjunta do dirty (rect, nao pagina)
    // nao materializa -- falso positivo de pagina era parte
    // do matbarrier89/janela do 1qd2. So quando nao ha escrita
    // nao-exata no mesmo touch (all == rd) e todo epoch com
    // dirty prova; pend do ativo entra como dirty. Sem prova
    // em qualquer epoch = caminho antigo intacto.
    bool rt74_read_skip = false;
    if (!wo68 && wr.empty() && !rd_rects.empty() &&
        rd_complete68) {
      rt74_read_skip = true;
      for (int i = 0; i < im.epochs_ && rt74_read_skip; ++i) {
        const GpuResidentState& rt = im.rt_[i];
        if (!rt.key_valid) continue;
        std::vector<GpuRect> dc = rt.dirty_rects;
        if (i == im.active_)
          for (const auto& sg : im.pend_segs)
            dc.insert(dc.end(), sg.subrects.begin(),
                      sg.subrects.end());
        if (!gs::rt74_read_disjoint_dirty(
                rd_rects.data(), rd_rects.size(), true,
                rt.fbp, rt.zbp, rt.fbw, rt.frame_psm, rt.zpsm,
                dc.data(), dc.size(), rt.dirty_z_rects.data(),
                rt.dirty_z_rects.size()))
          rt74_read_skip = false;
      }
      if (rt74_read_skip) ++im.stats.rt74_barrier_read_skip;
    }
    if (!rt74_read_skip &&
        !im.materialize_partial_ordered(
            pages, &barrier_mats,
            rd_rects.empty() ? nullptr : &rd_rects,
            rd_complete68,
            gs::Rt73MatPartialCause::BarrierTouch))
      return false;
    if (wo68) {
      ++im.stats.rt68_wo_barriers;
      // rt68 producao: pre-check de overlap ANTES do flush.
      // Log rt67 wo_px=0 em toda janela: flush incondicional
      // fragmentava submit sem subtrair nada. Disjunto de
      // dirty/pend/alias nao flusha; agregado segue e
      // subtract_valid_all (abaixo, intacto) subtrai valid
      // p/ seed repor da VRAM ja escrita pelo CPU.
      bool dirty_match = false, alias_dirty = false;
      bool pend_match = false, pend_alias = false;
      for (const GpuWriteRect& wrect : wr_rects) {
        for (int i = 0; i < im.epochs_ && !dirty_match; ++i) {
          const GpuResidentState& rt = im.rt_[i];
          if (!rt.key_valid) continue;
          if (gpu_write_rect_exact_for_plane(
                  wrect, rt.fbp, rt.fbw, rt.frame_psm))
            for (const GpuRect& d : rt.dirty_rects)
              if (gpu_rects_overlap(d, wrect.rect))
                dirty_match = true;
          if (gpu_write_rect_exact_for_plane(
                  wrect, rt.zbp, rt.fbw, rt.zpsm))
            for (const GpuRect& d : rt.dirty_z_rects)
              if (gpu_rects_overlap(d, wrect.rect))
                dirty_match = true;
        }
        for (int i = 0; i < im.epochs_ && !alias_dirty; ++i) {
          const GpuResidentState& rt = im.rt_[i];
          if (!rt.key_valid) continue;
          if (gpu_write_rect_exact_for_plane(
                  wrect, rt.fbp, rt.fbw, rt.frame_psm) ||
              gpu_write_rect_exact_for_plane(
                  wrect, rt.zbp, rt.fbw, rt.zpsm))
            continue;
          std::vector<uint32_t> wp;
          gpu_write_rect_pages(wrect, wp);
          std::vector<std::pair<uint32_t, uint32_t>> wrg;
          for (uint32_t pg : wp) wrg.push_back({pg, pg + 1u});
          if (im.epoch_dirty_overlaps(i, wrg))
            alias_dirty = true;
        }
        if (!im.pend_segs.empty()) {
          const GpuResidentState& art = im.rt_[im.active_];
          const bool match_c = art.key_valid &&
              gpu_write_rect_exact_for_plane(
                  wrect, art.fbp, art.fbw, art.frame_psm);
          const bool match_z = art.key_valid &&
              gpu_write_rect_exact_for_plane(
                  wrect, art.zbp, art.fbw, art.zpsm);
          if (match_c || match_z) {
            for (const auto& seg : im.pend_segs) {
              if ((match_c && seg.color_mask != 0) ||
                  (match_z && seg.zwrite))
                for (const GpuRect& d : seg.subrects)
                  if (gpu_rects_overlap(d, wrect.rect))
                    pend_match = true;
            }
          } else if (art.key_valid) {
            // Alias: paginas da escrita x paginas da
            // cobertura pend (cor/z) do epoch ativo.
            bool wpages[512] = {};
            std::vector<uint32_t> wp;
            gpu_write_rect_pages(wrect, wp);
            for (uint32_t pg : wp) wpages[pg & 511u] = true;
            for (const auto& seg : im.pend_segs) {
              for (const GpuRect& d : seg.subrects) {
                std::vector<uint32_t> pp;
                if (seg.color_mask != 0)
                  gpu_write_rect_pages(
                      GpuWriteRect{art.fbp, art.fbw,
                                   art.frame_psm, d}, pp);
                if (seg.zwrite)
                  gpu_write_rect_pages(
                      GpuWriteRect{art.zbp, art.fbw,
                                   art.zpsm, d}, pp);
                for (uint32_t pg : pp)
                  if (wpages[pg & 511u]) pend_alias = true;
              }
            }
          } else {
            pend_alias = true;  // sem epoch: conservador
          }
        }
      }
      if (!gs::gpu_rt68_wo_needs_flush(dirty_match, alias_dirty,
                                       pend_match, pend_alias)) {
        ++im.stats.rt68_wo_skip_noflush;
      } else {
      ++im.stats.rt68_wo_flush;
      if (!im.flush_aggregate()) return false;
      for (int i = 0; i < im.epochs_; ++i) {
        GpuResidentState& rt = im.rt_[i];
        if (!rt.key_valid) continue;
        bool alias_fallback = false;
        for (const GpuWriteRect& wrect : wr_rects) {
          const bool match_c =
              gpu_write_rect_exact_for_plane(
                  wrect, rt.fbp, rt.fbw, rt.frame_psm);
          const bool match_z =
              gpu_write_rect_exact_for_plane(
                  wrect, rt.zbp, rt.fbw, rt.zpsm);
          if (!match_c && !match_z) {
            // Rect nao casa plano: se paginas cruzam dirty,
            // alias possivel -> materializa (fallback contado,
            // antes da escrita CPU, ordem intacta).
            std::vector<uint32_t> wp;
            gpu_write_rect_pages(wrect, wp);
            std::vector<std::pair<uint32_t, uint32_t>> wrg;
            for (uint32_t pg : wp) wrg.push_back({pg, pg + 1u});
            if (im.epoch_dirty_overlaps(i, wrg))
              alias_fallback = true;
            continue;
          }
          if (match_c)
            im.stats.rt68_wo_sub_px += uint64_t(
                gs::gpu_rt68_subtract_dirty_rect(
                    rt.dirty_rects, wrect.rect));
          if (match_z)
            im.stats.rt68_wo_sub_px += uint64_t(
                gs::gpu_rt68_subtract_dirty_rect(
                    rt.dirty_z_rects, wrect.rect));
        }
        // rt71: pagina fisica totalmente sobrescrita pela
        // escrita exata (palavra cheia) mata o dirty sob ela
        // nos dois planos do epoch: subtrai a celula, sem
        // materializar valor que a escrita apaga. Resto das
        // paginas alias segue fallback materialize (ordem).
        std::vector<uint32_t> full_pages;
        for (const GpuWriteRect& wrect : wr_rects)
          for (uint32_t pg :
               gs::gpu_rt71_write_full_pages(wrect))
            full_pages.push_back(pg);
        std::sort(full_pages.begin(), full_pages.end());
        full_pages.erase(std::unique(full_pages.begin(),
                                     full_pages.end()),
                         full_pages.end());
        if (!full_pages.empty()) {
          for (uint32_t pg : full_pages) {
            const GpuRect cell_c = gs::gpu_rt71_epoch_page_cell(
                pg, rt.fbp, rt.fbw, rt.frame_psm);
            const GpuRect cell_z = gs::gpu_rt71_epoch_page_cell(
                pg, rt.zbp, rt.fbw, rt.zpsm);
            int64_t sub_px = 0;
            if (!cell_c.empty())
              sub_px += gs::gpu_rt68_subtract_dirty_rect(
                  rt.dirty_rects, cell_c);
            if (!cell_z.empty())
              sub_px += gs::gpu_rt68_subtract_dirty_rect(
                  rt.dirty_z_rects, cell_z);
            if (sub_px > 0) {
              ++im.stats.rt71_alias_page_sub;
              im.stats.rt71_alias_page_px += uint64_t(sub_px);
            }
          }
        }
        rt.dirty = gpu_rects_union(rt.dirty_rects);
        rt.dirty_z = gpu_rects_union(rt.dirty_z_rects);
        if (alias_fallback) {
          std::vector<uint32_t> wpages =
              gpu_page_ranges_to_pages(wr);
          if (!full_pages.empty()) {
            bool full[512] = {};
            for (uint32_t pg : full_pages) full[pg & 511u] = true;
            wpages.erase(std::remove_if(
                             wpages.begin(), wpages.end(),
                             [&](uint32_t pg) {
                               return full[pg & 511u];
                             }),
                         wpages.end());
          }
          // So materializa se ainda ha dirty cruzando o resto.
          bool rest_dirty = false;
          if (!wpages.empty()) {
            std::vector<std::pair<uint32_t, uint32_t>> wrg;
            for (uint32_t pg : wpages)
              wrg.push_back({pg, pg + 1u});
            rest_dirty = im.epoch_dirty_overlaps(i, wrg);
          }
          if (rest_dirty) {
            ++im.stats.rt68_wo_fallback;
            int fm = 0;
            if (!im.materialize_partial_ordered(
                    wpages, &fm, nullptr, false,
                    gs::Rt73MatPartialCause::BarrierWoAlias))
              return false;
            barrier_mats += fm;
          }
        }
      }
      }  // rt68 wo com overlap: flush+subtract/fallback
    }
    any_mat = barrier_mats > 0;
    {  // rt70: nomeia o hazard que pagou matpartial.
      const int ri = reason == gs::GpuFlushReason::CpuPrim ? 0
          : reason == gs::GpuFlushReason::Xfer ? 1 : 2;
      if (wo68) ++im.stats.rt70_write_exact_sub[ri];
      if (barrier_mats > 0) {
        bool rd_ov = false;
        for (int i = 0; i < im.epochs_; ++i)
          rd_ov = rd_ov || im.epoch_dirty_overlaps(i, rd);
        // Pend agregado flushado dentro do mat nao aparece no
        // dirty pre-barreira: rd nao-vazio = leitura nomeada.
        const gs::Rt70Hazard hz = gs::rt70_hazard_decide(
            rd_ov || !rd.empty(), true, wo68);
        if (hz == gs::Rt70Hazard::ReadOverlap)
          im.stats.rt70_read_mat[ri] += uint64_t(barrier_mats);
        else
          im.stats.rt70_writeonly_mat[ri] +=
              uint64_t(barrier_mats);
        const int ki = int(kind68);
        if (ki >= 0 && ki < 7)
          im.stats.rt70_mat_kind[ki] += uint64_t(barrier_mats);
      }
    }
    im.stats.barrier_keeps += uint64_t(barrier_mats);
    im.stats.rt14_barrier_partial += uint64_t(barrier_mats);
    im.stats.rt15_barrier_reason[
        reason == gs::GpuFlushReason::CpuPrim ? 0
        : reason == gs::GpuFlushReason::Xfer ? 1 : 2] +=
        uint64_t(barrier_mats);
    im.stats.rt14_barrier_pages +=
        pages.size() * uint64_t(barrier_mats);
    im.subtract_valid_all(wr, wr_rects);
    if (!any_mat) {
      ++im.stats.barrier_skips;
      // rt76: motivo do skip nomeado (soma == barrier_skips
      // do caminho touch; wo/read-disjoint tem prioridade).
      if (wo68) ++im.stats.rt76_skip_writeonly;
      else if (rt74_read_skip)
        ++im.stats.rt76_skip_read_disjoint;
      else ++im.stats.rt76_skip_disjoint;
    } else {
      ++im.stats.rt76_mat_partial_calls;
      im.stats.rt76_mat_partial_pages +=
          pages.size() * uint64_t(barrier_mats);
    }
    return !im.stats.dead;
  }
  ++im.stats.rt76_barrier_no_touch;
  ++im.stats.rt76_mat_full_calls;
  ++im.stats.rt76_mat_full_reason[
      reason == gs::GpuFlushReason::CpuPrim ? 0
      : reason == gs::GpuFlushReason::Xfer ? 1
      : reason == gs::GpuFlushReason::Materialize ? 2 : 3];
  im.touch_hint_set = false;
  im.touch_write.clear();
  im.touch_read.clear();
  im.touch_write_rects.clear();
  im.touch_read_rects.clear();
  im.touch_write_exact = false;
  const bool keep = !gs::gpu_barrier_invalidates(reason);
  // rt69 teto: sem touch, acesso CPU desconhecido/Materialize
  // explicito materializa full -- contado por motivo, gate
  // exige frequencia/bytes caindo, nunca silencioso.
  if (gs::rt69_barrier_decide(false, true) ==
      gs::Rt69Barrier::FullCeiling)
    ++im.stats.rt69_full_mat_ceiling[
        reason == gs::GpuFlushReason::CpuPrim ? 0
        : reason == gs::GpuFlushReason::Xfer ? 1
        : reason == gs::GpuFlushReason::Materialize ? 2 : 3];
  const bool ok = im.materialize_all(keep);
  // Sem hint de touch, escrita CPU/xfer/flagoff e desconhecida:
  // memo de textura cai inteiro (Materialize so le, mantem).
  if (reason != gs::GpuFlushReason::Materialize)
    im.note_write_ranges({{0u, 512u}});
  return ok;
}

bool Deko3dSink::direct_present_prepare(uint32_t fbp, uint32_t fbw,
                                        int w, int h, void* view_out) {
  return direct_present_prepare2(fbp, fbw, sw::PSMCT32, w, h,
                                 view_out);
}

// Direct present (rt9): epoch (qualquer slot) e EXATAMENTE o
// alvo escolhido pelo backend (gpu_direct_choose): DISPFB
// normal, ou FRAME ctx quando DISPFB e ZBP alias 16-bit
// (depth nunca apresenta -- log tf5o tela branca fbp=140).
// CT32/CT24/CT16/CT16S. Area fora do valido semeia da VRAM
// vigente (HUD CPU pos-epoch subtraiu valid na barreira fina:
// seed repoe o HUD, nunca frame sem HUD). Sem epoch/valido:
// fallback scanout CPU (imagem correta sempre).
bool Deko3dSink::direct_present_prepare2(uint32_t fbp, uint32_t fbw,
                                         uint32_t psm, int w, int h,
                                         void* view_out) {
  return direct_present_prepare3(fbp, fbw, psm, w, h, view_out,
                                 gs::GpuDirectPresentMode::Live);
}

bool Deko3dSink::direct_present_prepare3(
    uint32_t fbp, uint32_t fbw, uint32_t psm, int w, int h,
    void* view_out, gs::GpuDirectPresentMode mode) {
  return direct_present_prepare4(fbp, fbw, psm, w, h, view_out,
                                 mode, nullptr);
}

bool Deko3dSink::direct_present_prepare4(
    uint32_t fbp, uint32_t fbw, uint32_t psm, int w, int h,
    void* view_out, gs::GpuDirectPresentMode mode,
    bool* snapshot_valid_out) {
  int snap_state = 0;
  const bool ok = direct_present_prepare5(
      fbp, fbw, psm, w, h, view_out, mode, &snap_state);
  if (snapshot_valid_out) *snapshot_valid_out = snap_state == 1;
  return ok;
}

bool Deko3dSink::direct_present_prepare5(
    uint32_t fbp, uint32_t fbw, uint32_t psm, int w, int h,
    void* view_out, gs::GpuDirectPresentMode mode,
    int* snap_state_out) {
  if (snap_state_out) *snap_state_out = 0;
  Impl& im = *impl_;
  Rt17Timer t17_direct(&im.stats.rt17_direct_us);
  // rt73: todo prepare_fail nomeado por motivo (6qiw cand=-1
  // DISPFB troca chave sem motivo no log rt72).
  auto fail = [&](gs::Rt73PrepareFail reason) {
    ++im.stats.direct_fallbacks;
    ++im.stats.rt73_prepfail_reason[int(reason)];
    im.stats.rt73_last_prepfail = int(reason);
    im.stats.rt73_last_prepfail_fbp = fbp;
    im.stats.rt73_last_prepfail_psm = psm;
    return false;
  };
  if (!im.stats.ready || im.stats.dead || !view_out)
    return fail(gs::Rt73PrepareFail::NotReadyDead);
  if (im.own_device_created) return fail(gs::Rt73PrepareFail::NotReadyDead);
  if (!gpu_direct_psm_ok(psm)) {
    ++im.stats.direct_skip_psm;
    return fail(gs::Rt73PrepareFail::PsmNotOk);
  }
  // rt23 Held: ultimo frame completo, sem tocar epoch vivo
  // (sem flush/seed/materialize do parcial). Barrier+fence
  // igual ao direct vivo p/ callback amostrar sem cache velho.
  if (mode == gs::GpuDirectPresentMode::Held) {
    if (!im.held_valid || im.held_fbp != fbp ||
        im.held_fbw != fbw || im.held_psm != psm ||
        im.held_w != w || im.held_h != h ||
        w <= 0 || h <= 0 || w > kGpuRtMaxW || h > kGpuRtMaxH)
      return fail(gs::Rt73PrepareFail::HeldKey);
    // rt69: HUD refresh sobre held ELIMINADO (autoridade
    // unica, HUD mesmo frame da cena no snapshot completo).
    // Blocos rt24b/rt24 abaixo ficam mortos por gate puro;
    // acumuladores sao liquidados no proximo snapshot.
    if (!gs::rt69_hud_refresh_onto_held_allowed())
      ++im.stats.rt69_hud_refresh_blocked;
    ++im.stats.rt69_held_presents;
    // rt24b HUD GPU sobre held: valid NOVO desde o snapshot
    // (draws GPU aceitos depois, HUD de dano no pend) copia
    // RT->held so nessa area, com o mesmo gate de tamanho das
    // strips CPU. Flush do pend do epoch antes (pend ainda
    // nao esta no RT); crescimento grande = cena parcial,
    // pula contado. Sem promover valid, cena held intacta
    // fora dos rects novos.
    if (gs::rt69_hud_refresh_onto_held_allowed()) {
      // rt26: epoch do snapshot, nunca o ultimo com mesma
      // chave (held sem epoch/seq era hipotese de corrupcao).
      int epoch_i = im.held_epoch_i;
      {
        // rt28b: motivo nomeado; seq regredido = epoch
        // reciclado mesma chave (benigno provado, refresh
        // pulado). Tracking limpo: conta 1x, nao por present.
        const bool in_range =
            epoch_i >= 0 && epoch_i < im.epochs_;
        const GpuHeldEpochMismatch mis =
            gpu_held_epoch_mismatch_reason(
                in_range,
                in_range && im.rt_[epoch_i].key_valid,
                in_range && im.rt_[epoch_i].fbp == fbp &&
                    im.rt_[epoch_i].fbw == fbw &&
                    im.rt_[epoch_i].frame_psm == psm,
                in_range && im.last_draw_seq_[epoch_i] >=
                                im.held_snap_draw_seq);
        if (mis != GpuHeldEpochMismatch::None) {
          ++im.stats.rt26_held_epoch_mismatch;
          if (mis == GpuHeldEpochMismatch::SeqRegressed)
            ++im.stats.rt28_epochmis_seq;
          else if (mis == GpuHeldEpochMismatch::KeyMismatch)
            ++im.stats.rt28_epochmis_key;
          else
            ++im.stats.rt28_epochmis_invalid;
          im.held_epoch_i = -1;
          // rt28b: descarte legitimo nomeado (epoch
          // reciclado/errado: rect velho nao copia de epoch
          // errado), nunca clear silencioso.
          im.stats.rt28b_hud_discard_epochmis +=
              gpu_hud_accum_settle(
                  im.held_redraw,
                  GpuHudRefreshOutcome::EpochMismatch, {})
                  .discarded;
          epoch_i = -1;
        }
      }
      if (epoch_i >= 0 && !im.held_snap_valid_rects.empty()) {
        // Valid so e promovido no flush: HUD ainda no pend
        // precisa flush antes do diff (auditoria rt24b).
        if (epoch_i == im.active_ && !im.pend_segs.empty() &&
            !im.flush_aggregate()) {
          // rt28b: falha retem (contado) antes do kill; o
          // kill descarta nomeado (discard_kill), sem perda
          // silenciosa do adiado.
          im.stats.rt28b_hud_retained_fail +=
              gpu_hud_accum_settle(
                  im.held_redraw,
                  GpuHudRefreshOutcome::Failed, {})
                  .retained;
          im.kill("deko3d sink flush timeout (held hud gpu)");
          return fail(gs::Rt73PrepareFail::FenceDead);
        }
        // rt26: valid novo UNION redraw desde snapshot.
        // So valid novo era cego com snapshot fullscreen
        // (hudgpu=0 no log h5cb, HUD dano bugada).
        std::vector<GpuRect> fresh_all = gpu_held_fresh_rects(
            im.rt_[epoch_i].color_valid_rects,
            im.held_snap_valid_rects, im.held_redraw.rects,
            GpuRect{0, 0, w, h});
        // rt27: redraw coleta a cena inteira; rect grande nao
        // envenena o lote (hudgpu0/skip119 no w1g6 = HUD novo
        // nunca chegava ao held, alternancia live/held meio
        // piscando). So rect pequeno (HUD) refresca, teto
        // total <=1/8 segue; cena contada nomeada fora.
        const int64_t frame_px = int64_t(w) * int64_t(h);
        const GpuHeldHudFresh hf =
            gpu_held_hud_fresh_filter(fresh_all, frame_px);
        // rt28b fatia priorizada <=32 rects/<=1/8: lote
        // estourado refresca HUD e adia resto contado
        // (390v hudrefresh0 com skip ovf/px/rect).
        uint64_t rt53_merged = 0;
        const std::vector<GpuRect> rt53_fresh =
            gpu_rt53_coalesce_rects(hf.rects, &rt53_merged);
        im.stats.rt53_refresh_merged += rt53_merged;
        const GpuHudRefreshSlice slice =
            gpu_rt44_hud_refresh_full(rt53_fresh, frame_px);
        im.stats.rt53_refresh_deferred += slice.deferred_rects;
        const std::vector<GpuRect> hud_deferred =
            slice.deferred;  // rt28b: nao perder no clear
        const std::vector<GpuRect>& fresh = slice.rects;
        const int64_t fresh_px = slice.px;
        if (slice.deferred_rects > 0) {
          ++im.stats.rt28_hud_slice;
          im.stats.rt28_hud_deferred +=
              slice.deferred_rects;
        }
        im.stats.rt27_hud_scene_px += uint64_t(hf.scene_px);
        im.stats.rt27_hud_scene_rects += hf.scene_rects;
        im.stats.rt24b_hud_gpu_px_seen +=
            uint64_t(fresh_px + hf.scene_px);
        if (fresh_px + hf.scene_px > 0)
          ++im.stats.rt26_hud_redraw_seen;
        const GpuHudSkipReason skip_reason = gpu_hud_skip_reason(
            false, fresh_px, hf.scene_px,
            frame_px, fresh.size());
        if (skip_reason != GpuHudSkipReason::None) {
          ++im.stats.rt24b_hud_gpu_skipped;
          ++im.stats.rt26_hud_redraw_skip;
          switch (skip_reason) {
            case GpuHudSkipReason::Overflow:
              ++im.stats.rt27_hud_skip_overflow; break;
            case GpuHudSkipReason::PxGate:
              ++im.stats.rt27_hud_skip_px; break;
            case GpuHudSkipReason::RectGate:
              ++im.stats.rt27_hud_skip_rects; break;
            case GpuHudSkipReason::SceneOnly:
              ++im.stats.rt27_hud_skip_scene; break;
            case GpuHudSkipReason::None: break;
          }
          im.held_redraw_overflow = false;
          // rt28b CORRECAO do bloqueio GPT rt28b: skip NAO
          // limpa o acumulador nem descarta hud_deferred.
          // Tudo segue pendente p/ o proximo held/snapshot;
          // adiado recolocado explicitamente e contado.
          const GpuHudAccumSettle st = gpu_hud_accum_settle(
              im.held_redraw, GpuHudRefreshOutcome::Skipped,
              hud_deferred);
          im.stats.rt28b_hud_retained_skip += st.retained;
          im.stats.rt28b_hud_restored += st.restored;
        }
        else if (fresh_px > 0) {
          // RT->staging->held por rect (sem CopyImageToImage
          // no caminho provado; fila ordena, 1 fence/wait).
          const uint32_t slot = uint32_t(im.seq % 3);
          if (im.seq >= 3 && !im.wait_fence(slot)) {
            im.stats.rt28b_hud_retained_fail +=
                gpu_hud_accum_settle(
                    im.held_redraw,
                    GpuHudRefreshOutcome::Failed, hud_deferred)
                    .retained;
            im.kill("deko3d sink fence timeout (held hud gpu slot)");
            return fail(gs::Rt73PrepareFail::FenceDead);
          }
          const DkGpuAddr staging_gpu =
              dkMemBlockGetGpuAddr(im.staging[slot]);
          DkImageView rt_view, held_view;
          dkImageViewDefaults(&rt_view,
                              &im.rt_color_[epoch_i]);
          dkImageViewDefaults(&held_view, &im.held_image);
          DkCmdBuf cb = im.cmdbuf;
          dkCmdBufClear(cb);
          dkCmdBufAddMemory(cb, im.cmd_mem,
                            slot * kCmdSlotBytes,
                            kCmdSlotBytes);
          auto barrier24b = [](DkCmdBuf c) {
            rt76_dk_barrier(c, DkBarrier_Full,
                            DkInvalidateFlags_L2Cache |
                                DkInvalidateFlags_Shader |
                                DkInvalidateFlags_Image |
                                DkInvalidateFlags_Descriptors |
                                DkInvalidateFlags_Zcull);
          };
          barrier24b(cb);
          uint32_t off = 0;
          std::vector<uint32_t> offs;
          for (const GpuRect& r : fresh) {
            offs.push_back(off);
            const DkImageRect rect{uint32_t(r.x0),
                                   uint32_t(r.y0), 0,
                                   uint32_t(r.x1 - r.x0),
                                   uint32_t(r.y1 - r.y0), 1};
            const DkCopyBuf buf{staging_gpu + kOffColor +
                                    off * 4,
                                0, 0};
            dkCmdBufCopyImageToBuffer(cb, &rt_view, &rect,
                                      &buf, 0);
            off += uint32_t(r.area());
          }
          barrier24b(cb);
          for (size_t i = 0; i < fresh.size(); ++i) {
            const GpuRect r = fresh[i];
            const DkImageRect rect{uint32_t(r.x0),
                                   uint32_t(r.y0), 0,
                                   uint32_t(r.x1 - r.x0),
                                   uint32_t(r.y1 - r.y0), 1};
            const DkCopyBuf buf{staging_gpu + kOffColor +
                                    offs[i] * 4,
                                0, 0};
            dkCmdBufCopyBufferToImage(cb, &buf, &held_view,
                                      &rect, 0);
          }
          barrier24b(cb);
          const DkCmdList list = dkCmdBufFinishList(cb);
          {
            std::unique_lock<std::mutex> lock;
            if (!im.own_queue_created && im.submit_mutex)
              lock = std::unique_lock<std::mutex>(
                  *im.submit_mutex);
            rt76_dk_submit(im.queue, list);
            dkQueueSignalFence(im.queue, &im.fences[slot],
                               true);
            im.fence_used[slot] = true;
            im.fence_ts[slot] = Clock::now();
            im.fence_ts_valid[slot] = true;
            dkQueueFlush(im.queue);
          }
          ++im.seq;
          const auto t_hw = Clock::now();
          if (!im.wait_fence(slot)) {
            // Copia submetida sem confirmacao: NAO consome.
            im.stats.rt28b_hud_retained_fail +=
                gpu_hud_accum_settle(
                    im.held_redraw,
                    GpuHudRefreshOutcome::Failed, hud_deferred)
                    .retained;
            im.kill("deko3d sink fence timeout (held hud gpu)");
            return fail(gs::Rt73PrepareFail::FenceDead);
          }
          const uint64_t hw_us = us_since(t_hw);
          im.stats.rt24_held_wait_us += hw_us;
          im.stats.rt24_held_wait_max_us = std::max(
              im.stats.rt24_held_wait_max_us, hw_us);
          ++im.stats.rt24b_hud_gpu_refresh;
          im.stats.rt24b_hud_gpu_rects += fresh.size();
          im.stats.rt24b_hud_gpu_px += uint64_t(fresh_px);
          // Area refrescada vira base do proximo held (sem
          // re-copiar o mesmo HUD a cada present).
          im.held_snap_valid_rects =
              im.rt_[epoch_i].color_valid_rects;
          // rt28b: so consome apos fence confirmada acima;
          // adiado volta ao acumulador (HUD velho parcial
          // no held = pisca que o Joao ve).
          const GpuHudAccumSettle st = gpu_hud_accum_settle(
              im.held_redraw, GpuHudRefreshOutcome::Applied,
              hud_deferred);
          im.stats.rt28b_hud_consumed_refresh += st.consumed;
          im.stats.rt28b_hud_restored += st.restored;
        } else if (!hud_deferred.empty()) {
          // rt28b: fatia vazia com adiado (rect >1/4 etc):
          // pendencia explicita, nunca some no present.
          const GpuHudAccumSettle st = gpu_hud_accum_settle(
              im.held_redraw, GpuHudRefreshOutcome::Skipped,
              hud_deferred);
          im.stats.rt28b_hud_retained_skip += st.retained;
          im.stats.rt28b_hud_restored += st.restored;
        }
      }
    }
    // rt24 HUD vivo sobre held: strips = frame - valid do
    // epoch da chave (area que a CPU escreveu depois do
    // snapshot: HUD small/refuse replayado na VRAM, valid
    // subtraido na barreira). Semeia SO essas strips da VRAM
    // p/ a imagem held (cena held intacta, sem flush do pend
    // parcial, sem promover valid do RT). Strip grande =
    // subtract da cena/feedback: pula contado (gate puro),
    // nunca semeia VRAM velha sobre a cena completa.
    if (gs::rt69_hud_refresh_onto_held_allowed()) {
      int epoch_i = im.held_epoch_i;  // rt26 snapshot epoch
      if (epoch_i < 0 || epoch_i >= im.epochs_ ||
          !im.rt_[epoch_i].key_valid ||
          im.rt_[epoch_i].fbp != fbp ||
          im.rt_[epoch_i].fbw != fbw ||
          im.rt_[epoch_i].frame_psm != psm)
        epoch_i = -1;
      if (epoch_i >= 0) {
        GpuResidentState& rt24 = im.rt_[epoch_i];
        // rt24b anti-corrupcao: area autoridade-GPU (dirty do
        // epoch + subrects do pend) nunca semeia da VRAM --
        // HUD GPU nao materializado seria apagado por pixel
        // velho (auditoria rt24b H1).
        std::vector<GpuRect> gpu_area = rt24.dirty_rects;
        if (epoch_i == im.active_)
          for (const auto& sg : im.pend_segs)
            gpu_area.insert(gpu_area.end(), sg.subrects.begin(),
                            sg.subrects.end());
        std::vector<GpuRect> strips0 = gpu_rect_minus_list(
            GpuRect{0, 0, w, h}, rt24.color_valid_rects);
        std::vector<GpuRect> strips;
        for (const GpuRect& r : strips0) {
          std::vector<GpuRect> d =
              gpu_rect_minus_list(r, gpu_area);
          strips.insert(strips.end(), d.begin(), d.end());
        }
        strips = gpu_rects_coalesce(strips);
        // rt26: so intersecao com escrita CPU desde snapshot.
        // Gap sem escrita nao recopia (seen 7,0Mpx no h5cb).
        const bool cpu_new_write =
            im.cpu_subtract_seq != im.held_cpu_seq_refreshed &&
            !im.held_cpu_dirty_rects.empty() &&
            !im.held_cpu_dirty_overflow;
        if (!cpu_new_write) {
          if (!strips.empty())
            ++im.stats.rt26_hud_cpu_skip_no_write;
          strips.clear();
          // rt26 revisao: overflow descarta o lote contado e
          // ressuscita o proximo (senao strip CPU morre ate
          // o proximo snapshot).
          if (im.held_cpu_dirty_overflow ||
              im.cpu_subtract_seq !=
                  im.held_cpu_seq_refreshed) {
            im.held_cpu_dirty_rects.clear();
            im.held_cpu_dirty_overflow = false;
            im.held_cpu_seq_refreshed = im.cpu_subtract_seq;
          }
        } else {
          std::vector<GpuRect> inter;
          for (const GpuRect& r : strips)
            for (const GpuRect& d : im.held_cpu_dirty_rects) {
              const GpuRect c{std::max(r.x0, d.x0),
                              std::max(r.y0, d.y0),
                              std::min(r.x1, d.x1),
                              std::min(r.y1, d.y1)};
              if (!c.empty()) inter.push_back(c);
            }
          strips = gpu_rects_coalesce(inter);
        }
        int64_t strip_px = 0;
        for (const GpuRect& r : strips) strip_px += r.area();
        im.stats.rt24_hud_strip_px_seen += uint64_t(strip_px);
        if (strip_px > 0 &&
            !gpu_held_hud_refresh_ok_rt26(strip_px,
                                          int64_t(w) * int64_t(h),
                                          strips.size())) {
          ++im.stats.rt24_hud_skipped;
          im.held_cpu_dirty_rects.clear();
          im.held_cpu_dirty_overflow = false;
          im.held_cpu_seq_refreshed = im.cpu_subtract_seq;
        }
        else if (strip_px > 0) {
          if (im.scratch.size() < size_t(kRegionBytes) / 4)
            im.scratch.resize(size_t(kRegionBytes) / 4);
          uint32_t* seed = im.scratch.data();
          const uint32_t fbw2 = std::max<uint32_t>(1, rt24.fbw);
          const uint32_t* vram_words = im.vram.data();
          std::vector<uint32_t> offs;
          uint32_t off = 0;
          for (const GpuRect& r : strips) {
            offs.push_back(off);
            if (rt24.frame_psm == sw::PSMCT32 ||
                rt24.frame_psm == sw::PSMCT24) {
              gpu_seed_ct32_alpha_ff_rect(
                  vram_words, rt24.fbp * 32u, fbw2, r,
                  seed + off);
              off += uint32_t(r.area());
            } else {
              for (int y = r.y0; y < r.y1; ++y)
                for (int x = r.x0; x < r.x1; ++x) {
                  const uint32_t raw = sw::read_px(
                      vram_words, rt24.frame_psm,
                      rt24.fbp * 32u, fbw2, uint32_t(x),
                      uint32_t(y));
                  seed[off++] = ((rt24.frame_psm ==
                                          sw::PSMCT16 ||
                                      rt24.frame_psm ==
                                          sw::PSMCT16S)
                                     ? expand16(raw, Texa{})
                                     : raw) |
                                0xFF000000u;
                }
            }
          }
          const uint32_t hslot = uint32_t(im.seq % 3);
          if (im.seq >= 3 && !im.wait_fence(hslot)) {
            im.kill("deko3d sink fence timeout (held hud slot)");
            return fail(gs::Rt73PrepareFail::FenceDead);
          }
          uint8_t* staging = static_cast<uint8_t*>(
              dkMemBlockGetCpuAddr(im.staging[hslot]));
          const DkGpuAddr staging_gpu =
              dkMemBlockGetGpuAddr(im.staging[hslot]);
          std::memcpy(staging + kOffColor, seed, off * 4);
          DkImageView held_view;
          dkImageViewDefaults(&held_view, &im.held_image);
          DkCmdBuf hcb = im.cmdbuf;
          dkCmdBufClear(hcb);
          dkCmdBufAddMemory(hcb, im.cmd_mem,
                            hslot * kCmdSlotBytes,
                            kCmdSlotBytes);
          auto barrier24 = [](DkCmdBuf c) {
            rt76_dk_barrier(c, DkBarrier_Full,
                            DkInvalidateFlags_L2Cache |
                                DkInvalidateFlags_Shader |
                                DkInvalidateFlags_Image |
                                DkInvalidateFlags_Descriptors |
                                DkInvalidateFlags_Zcull);
          };
          barrier24(hcb);
          for (size_t i = 0; i < strips.size(); ++i) {
            const GpuRect r = strips[i];
            const DkImageRect rect{uint32_t(r.x0),
                                   uint32_t(r.y0), 0,
                                   uint32_t(r.x1 - r.x0),
                                   uint32_t(r.y1 - r.y0), 1};
            const DkCopyBuf buf{staging_gpu + kOffColor +
                                    offs[i] * 4,
                                0, 0};
            dkCmdBufCopyBufferToImage(hcb, &buf, &held_view,
                                      &rect, 0);
          }
          barrier24(hcb);
          const DkCmdList hlist = dkCmdBufFinishList(hcb);
          {
            std::unique_lock<std::mutex> lock;
            if (!im.own_queue_created && im.submit_mutex)
              lock = std::unique_lock<std::mutex>(
                  *im.submit_mutex);
            rt76_dk_submit(im.queue, hlist);
            dkQueueSignalFence(im.queue, &im.fences[hslot],
                               true);
            im.fence_used[hslot] = true;
            im.fence_ts[hslot] = Clock::now();
            im.fence_ts_valid[hslot] = true;
            dkQueueFlush(im.queue);
          }
          ++im.seq;
          const auto t_hw = Clock::now();
          if (!im.wait_fence(hslot)) {
            im.kill("deko3d sink fence timeout (held hud)");
            return fail(gs::Rt73PrepareFail::FenceDead);
          }
          const uint64_t hw_us = us_since(t_hw);
          im.stats.rt24_held_wait_us += hw_us;
          im.stats.rt24_held_wait_max_us = std::max(
              im.stats.rt24_held_wait_max_us, hw_us);
          ++im.stats.rt24_hud_refresh;
          im.stats.rt24_hud_strips += strips.size();
          im.stats.rt24_hud_px += uint64_t(strip_px);
          im.held_cpu_dirty_rects.clear();  // rt26 consumido
          im.held_cpu_dirty_overflow = false;
          im.held_cpu_seq_refreshed = im.cpu_subtract_seq;
        }
      }
    }
    const uint32_t slot = uint32_t(im.seq % 3);
    if (im.seq >= 3 && !im.wait_fence(slot)) {
      im.kill("deko3d sink fence timeout (held barrier)");
      return fail(gs::Rt73PrepareFail::FenceDead);
    }
    DkCmdBuf cb = im.cmdbuf;
    dkCmdBufClear(cb);
    dkCmdBufAddMemory(cb, im.cmd_mem, slot * kCmdSlotBytes,
                      kCmdSlotBytes);
    rt76_dk_barrier(cb, DkBarrier_Full,
                    DkInvalidateFlags_L2Cache |
                        DkInvalidateFlags_Shader |
                        DkInvalidateFlags_Image |
                        DkInvalidateFlags_Descriptors |
                        DkInvalidateFlags_Zcull);
    const DkCmdList list = dkCmdBufFinishList(cb);
    {
      std::unique_lock<std::mutex> lock;
      if (!im.own_queue_created && im.submit_mutex)
        lock = std::unique_lock<std::mutex>(*im.submit_mutex);
      rt76_dk_submit(im.queue, list);
      dkQueueSignalFence(im.queue, &im.fences[slot], true);
      im.fence_used[slot] = true;
      im.fence_ts[slot] = Clock::now();
      im.fence_ts_valid[slot] = true;
      dkQueueFlush(im.queue);
    }
    ++im.seq;
    {
      const auto t_hw = Clock::now();
      if (!im.wait_fence(slot)) {
        im.kill("deko3d sink fence timeout (held barrier wait)");
        return fail(gs::Rt73PrepareFail::FenceDead);
      }
      const uint64_t hw_us = us_since(t_hw);
      im.stats.rt24_held_wait_us += hw_us;
      im.stats.rt24_held_wait_max_us =
          std::max(im.stats.rt24_held_wait_max_us, hw_us);
    }
    DkImageView view;
    dkImageViewDefaults(&view, &im.held_image);
    *static_cast<DkImageView*>(view_out) = view;
    ++im.stats.direct_presents;
    ++im.stats.rt23_held_presents;
    return true;
  }
  // ZBP ativo e autoridade do backend (gpu_direct_choose):
  // zbp gravado no epoch e stale e bloquearia HUD CT16S legit.
  if (w <= 0 || h <= 0 || w > kGpuRtMaxW || h > kGpuRtMaxH)
    return fail(gs::Rt73PrepareFail::Dims);
  if (!im.flush_aggregate()) return fail(gs::Rt73PrepareFail::FlushDead);
  // rt37: materialize completo antes do direct nao-Held
  // (desenho/materialize sob suspeita, ver gpu_sink_plan).
  // Falha = fallback nomeado, nunca direct divergente.
  if (gpu_rt37_materialize_before_direct(mode)) {
    if (!im.materialize_all(true)) {
      ++im.stats.rt37_mat_fail;
      return fail(gs::Rt73PrepareFail::FlushDead);
    }
    ++im.stats.rt37_mat_before_direct;
  }
  // rt12b (bloqueio revisao rt12): escolha UNICA entre exato
  // e flex (familia CT32/CT24) pelo epoch mais fresco
  // (gpu_direct_epoch_pick, prova host). A busca antiga em 2
  // passadas (exato primeiro) apresentava exato stale/velho
  // no mesmo fbp por cima do flex novo: pixel velho
  // silencioso. Frescor rt11b e alias Z filtram ANTES;
  // fbw divergente nunca casa (conta nofbw). Seed abaixo le
  // VRAM com frame_psm do epoch ESCOLHIDO (rt12).
  GpuDirectEpochCand cands[2];
  for (int i = 0; i < im.epochs_; ++i) {
    GpuDirectEpochCand& c = cands[i];
    c.key_valid = im.rt_[i].key_valid;
    c.fbp = im.rt_[i].fbp;
    c.fbw = im.rt_[i].fbw;
    c.frame_psm = im.rt_[i].frame_psm;
    c.zbp = im.rt_[i].zbp;
    c.active = i == im.active_;
    c.dirty_batches = im.dirty_batches_[i];
    c.dirty_seq = im.last_draw_seq_[i];
    c.color_valid_empty = im.rt_[i].color_valid_rects.empty();
    c.recoverable_empty = im.empty_recoverable_[i] &&
        im.last_draw_seq_[i] > 0;  // rt22
  }
  const GpuDirectEpochPick pick =
      gpu_direct_epoch_pick(fbp, fbw, psm, cands, im.epochs_);
  im.stats.rt12_direct_nofbw += uint64_t(pick.nofbw);
  int slot_i = pick.slot;
  bool psmflex = pick.psmflex;
  bool bootstrap73 = false;
  if (slot_i < 0) {
    // rt11: epoch 16-bit fbp==zbp e depth/copia alias, nunca
    // apresenta (log 77lx fbp=140 era lixo/stale). Contadores
    // de skip so no caminho de falha (bootstrap rt73 abaixo
    // recupera sem contar skip).
    im.error_ring.note(pick.z_blocked ? 8001u
                       : pick.stale_blocked ? 8002u : 8003u);
    if (pick.stale_blocked) ++im.stats.rt11_direct_empty;
    int nk73 = -1;
    if (!pick.key_found) {
      ++im.stats.rt11_direct_nokey;
      nk73 = gpu_direct_nokey_class(fbp, psm, cands, im.epochs_);
      if (nk73 == 0) ++im.stats.rt13_nokey_noepoch;
      else if (nk73 == 1) ++im.stats.rt13_nokey_wrongkey;
      else ++im.stats.rt13_nokey_wrongpsm;
    }
    // rt73 motivo nomeado da troca de chave (6qiw: noepoch12+
    // wrongkey5, wrongpsm0, disp 0/210 CT24 zbp210).
    const gs::Rt73PrepareFail reason73 =
        pick.z_blocked ? gs::Rt73PrepareFail::ZAlias
        : pick.nofbw > 0 ? gs::Rt73PrepareFail::NoFbw
        : pick.stale_blocked ? gs::Rt73PrepareFail::StaleEmpty
        : nk73 == 0 ? gs::Rt73PrepareFail::NoEpoch
        : nk73 == 2 ? gs::Rt73PrepareFail::WrongPsm
                    : gs::Rt73PrepareFail::WrongKey;
    // rt73 bootstrap: sem epoch p/ a chave nova, a VRAM e a
    // autoridade exata (xfer/CPU escreveu o frame; dirty GPU
    // materializado antes). Semeia epoch novo integral da
    // VRAM = mesma imagem do scanout CPU, direct+snapshot,
    // sem Live parcial. So SnapshotLive; alias/psm/fbw fora.
    if (!gs::rt73_bootstrap_seed_ok(
            reason73,
            mode == gs::GpuDirectPresentMode::SnapshotLive,
            gpu_direct_psm_ok(psm),
            w > 0 && h > 0 && w <= kGpuRtMaxW &&
                h <= kGpuRtMaxH)) {
      if (pick.z_blocked) {
        ++im.stats.rt11_direct_zepoch;
        ++im.stats.direct_skip_z;
      } else {
        ++im.stats.direct_skip_epoch;
      }
      ++im.stats.direct_skip_incomplete;
      return fail(reason73);
    }
    if (im.dirty_batches_total() > 0) {
      ++im.stats.rt73_boot_matall;
      if (!im.materialize_all(true))
        return fail(gs::Rt73PrepareFail::FlushDead);
    }
    // Alvo: epoch mesma chave esvaziado > slot invalido >
    // nao-ativo (preserva o epoch do desenho corrente).
    int target = -1;
    for (int i = 0; i < im.epochs_ && target < 0; ++i)
      if (im.rt_[i].key_valid && im.rt_[i].fbp == fbp &&
          im.rt_[i].fbw == fbw &&
          gpu_direct_psm_compat(psm, im.rt_[i].frame_psm))
        target = i;
    for (int i = 0; i < im.epochs_ && target < 0; ++i)
      if (!im.rt_[i].key_valid) target = i;
    if (target < 0)
      target = im.epochs_ > 1 ? 1 - im.active_ : im.active_;
    // zbp/zpsm: dica do epoch existente (cena zbp210 no
    // 6qiw); errada so custa re-begin no 1o draw (depth nao
    // e semeado aqui, cor vem da VRAM no psm do disp).
    uint32_t zbp_hint = fbp, zpsm_hint = sw::PSMZ32;
    for (int i = 0; i < im.epochs_; ++i)
      if (im.rt_[i].key_valid) {
        zbp_hint = im.rt_[i].zbp;
        zpsm_hint = im.rt_[i].zpsm;
        break;
      }
    if (im.rt_[target].key_valid &&
        !(im.rt_[target].fbp == fbp &&
          im.rt_[target].fbw == fbw &&
          gpu_direct_psm_compat(psm,
                                im.rt_[target].frame_psm)))
      ++im.stats.epoch_evictions;
    im.rt_[target].begin_epoch(fbp, fbw, zbp_hint, zpsm_hint,
                               psm);
    im.dirty_batches_[target] = 0;
    im.dirty_tris_[target] = 0;
    im.dirty_seq_[target] = 0;
    im.last_draw_seq_[target] = 0;
    im.empty_recoverable_[target] = true;
    slot_i = target;
    psmflex = false;
    bootstrap73 = true;
    ++im.stats.rt73_boot_seed;
    im.stats.rt73_boot_seed_kb +=
        uint64_t(w) * uint64_t(h) * 4u / 1024u;
  }
  if (pick.overrode_exact_first) ++im.stats.rt12b_direct_fresh;
  // rt12c: dirty do OUTRO epoch cruzando o frame exibido --
  // seed leria VRAM velha e o merge do outro sobrescreveria
  // fora de ordem. Materializa os dois em ordem cronologica
  // ANTES do seed e forca re-seed do frame inteiro da VRAM
  // (autoridade ja com os dois merges); falha = fallback
  // scanout, nunca frame velho silencioso.
  bool other_materialized = false;  // rt21: seed pos-merge
  if (im.epochs_ > 1) {
    const int other = 1 - slot_i;
    const GpuResidentState& ort = im.rt_[other];
    if (ort.key_valid && im.dirty_batches_[other] > 0 &&
        gpu_direct_other_dirty_crosses(
            ort.dirty_rects, ort.dirty_z_rects, ort.fbp, ort.zbp,
            ort.fbw, ort.frame_psm, ort.zpsm, fbp, fbw, psm, w,
            h)) {
      if (!im.materialize_all(true)) return fail(gs::Rt73PrepareFail::FlushDead);
      other_materialized = true;
      ++im.stats.rt12c_direct_other_mat;
      im.rt_[slot_i].color_valid_rects.clear();
      im.rt_[slot_i].color_valid = GpuRect{};
      im.rt_[slot_i].color_valid_approx = false;
    }
  }
  GpuResidentState& rt = im.rt_[slot_i];
  {
    std::vector<GpuRect> strips = gpu_rects_coalesce(
        gpu_rect_minus_list(GpuRect{0, 0, w, h},
                            rt.color_valid_rects));
    // rt21 furo 5: epoch nao-ativo valid-only semeando gaps
    // da VRAM no meio do desenho promovia o seed a valid
    // permanente e a camada que chegava depois nunca repoe.
    // Sem promocao (re-semeia o gap a cada direct); epoch oco
    // (gap >=7/8) cai p/ fallback CPU com guards. Pos-merge
    // cross-epoch a VRAM ja e autoridade completa: promove.
    int64_t gap_px = 0;
    for (const GpuRect& r : strips) gap_px += r.area();
    const GpuDirectSeedGate seed_gate =
        (other_materialized || bootstrap73)
        ? GpuDirectSeedGate::AllowPromote
        : gpu_direct_seed_gate(slot_i == im.active_,
                               im.dirty_batches_[slot_i], gap_px,
                               int64_t(w) * int64_t(h),
                               pick.empty_recovered);  // rt22
    if (pick.empty_recovered &&
        seed_gate != GpuDirectSeedGate::Fallback) {
      ++im.stats.rt22_empty_recovered;
      im.stats.rt22_seed_full_kb +=
          uint64_t(gap_px) * 4u / 1024u;
    }
    if (seed_gate == GpuDirectSeedGate::Fallback) {
      ++im.stats.rt21_seed_fallback;
      ++im.stats.direct_skip_incomplete;
      return fail(gs::Rt73PrepareFail::SeedFallback);
    }
    const bool promote_seed =
        seed_gate == GpuDirectSeedGate::AllowPromote;
    if (!promote_seed) {
      ++im.stats.rt21_seed_nopromote;
      im.stats.rt21_seed_gap_px += uint64_t(gap_px);
    }
    // rt10b (bloqueio GPT): >128 strips NAO vira
    // frame-uniao(valid) -- gap dentro da uniao ficava com
    // pixel velho do RT. Seed EXATO em chunks por
    // contagem+bytes de cmd, um submit/fence por chunk.
    if (!strips.empty()) {
      if (im.scratch.size() < size_t(kRegionBytes) / 4)
        im.scratch.resize(size_t(kRegionBytes) / 4);
      uint32_t* seed = im.scratch.data();
      const uint32_t fbw2 = std::max<uint32_t>(1, rt.fbw);
      const uint32_t* vram_words = im.vram.data();
      std::vector<uint32_t> offs;
      uint32_t off = 0;
      for (const GpuRect& r : strips) {
        offs.push_back(off);
        // rt12: seed le VRAM com frame_psm do EPOCH; rt16
        // CT32/CT24 por pares com alfa FF, CT16 expand intacto.
        if (rt.frame_psm == sw::PSMCT32 ||
            rt.frame_psm == sw::PSMCT24) {
          gpu_seed_ct32_alpha_ff_rect(vram_words, rt.fbp * 32u,
                                      fbw2, r, seed + off);
          off += uint32_t(r.area());
        } else {
          for (int y = r.y0; y < r.y1; ++y)
            for (int x = r.x0; x < r.x1; ++x) {
              const uint32_t raw = sw::read_px(
                  vram_words, rt.frame_psm, rt.fbp * 32u, fbw2,
                  uint32_t(x), uint32_t(y));
              seed[off++] = ((rt.frame_psm == sw::PSMCT16 ||
                              rt.frame_psm == sw::PSMCT16S)
                                 ? expand16(raw, Texa{})
                                 : raw) |
                            0xFF000000u;  // alfa FF (rt10)
            }
        }
      }
      im.stats.seed_bytes += uint64_t(off) * 4;
      DkImageView color_view;
      dkImageViewDefaults(&color_view, &im.rt_color_[slot_i]);
      size_t b = 0;
      while (b < strips.size()) {
        const size_t e = gpu_cmd_rect_chunk_end(
            strips.size(), b, kChunkMaxRects, kGpuCmdBudgetBytes);
        const uint32_t slot = uint32_t(im.seq % 3);
        if (im.seq >= 3 && !im.wait_fence(slot)) {
          im.kill("deko3d sink fence timeout (direct seed)");
          return fail(gs::Rt73PrepareFail::FenceDead);
        }
        const uint32_t chunk_off = offs[b];
        const uint32_t chunk_px =
            (e < strips.size() ? offs[e] : off) - chunk_off;
        uint8_t* staging = static_cast<uint8_t*>(
            dkMemBlockGetCpuAddr(im.staging[slot]));
        const DkGpuAddr staging_gpu =
            dkMemBlockGetGpuAddr(im.staging[slot]);
        std::memcpy(staging + kOffColor, seed + chunk_off,
                    chunk_px * 4);
        DkCmdBuf cb = im.cmdbuf;
        dkCmdBufClear(cb);
        dkCmdBufAddMemory(cb, im.cmd_mem, slot * kCmdSlotBytes,
                          kCmdSlotBytes);
        auto barrier_full = [](DkCmdBuf c) {
          rt76_dk_barrier(c, DkBarrier_Full,
                          DkInvalidateFlags_L2Cache |
                              DkInvalidateFlags_Shader |
                              DkInvalidateFlags_Image |
                              DkInvalidateFlags_Descriptors |
                              DkInvalidateFlags_Zcull);
        };
        barrier_full(cb);
        for (size_t i = b; i < e; ++i) {
          const GpuRect r = strips[i];
          const DkImageRect rect{uint32_t(r.x0), uint32_t(r.y0), 0,
                                 uint32_t(r.x1 - r.x0),
                                 uint32_t(r.y1 - r.y0), 1};
          const DkCopyBuf buf{staging_gpu + kOffColor +
                                  (offs[i] - chunk_off) * 4,
                              0, 0};
          dkCmdBufCopyBufferToImage(cb, &buf, &color_view, &rect, 0);
        }
        barrier_full(cb);
        const DkCmdList list = dkCmdBufFinishList(cb);
        {
          std::unique_lock<std::mutex> lock;
          if (!im.own_queue_created && im.submit_mutex)
            lock = std::unique_lock<std::mutex>(*im.submit_mutex);
          rt76_dk_submit(im.queue, list);
          dkQueueSignalFence(im.queue, &im.fences[slot], true);
          im.fence_used[slot] = true;
          im.fence_ts[slot] = Clock::now();
          im.fence_ts_valid[slot] = true;
          dkQueueFlush(im.queue);
        }
        ++im.seq;
        ++im.stats.direct_seed_chunks;
        im.stats.max_rects_chunk = std::max<uint64_t>(
            im.stats.max_rects_chunk, e - b);
        im.stats.max_cmd_bytes_est = std::max<uint64_t>(
            im.stats.max_cmd_bytes_est,
            gpu_cmd_estimate_bytes(e - b, 0));
        if (promote_seed)
          for (size_t i = b; i < e; ++i)
            gpu_rects_add(rt.color_valid_rects, strips[i]);
        b = e;
      }
    }
  }
  if (im.seq > 0 && !im.wait_fence(uint32_t((im.seq - 1) % 3))) {
    im.kill("deko3d sink fence timeout (direct present)");
    return fail(gs::Rt73PrepareFail::FenceDead);
  }
  // rt20 auditoria: valid fullscreen = strips vazias = nenhum
  // barrier apos os draws; fence prova termino, nao invalida
  // cache p/ callback amostrar o RT (cenario some/volta por
  // cache). Barrier final sempre, com fence/wait, antes de
  // devolver a view.
  {
    const uint32_t slot = uint32_t(im.seq % 3);
    if (im.seq >= 3 && !im.wait_fence(slot)) {
      im.kill("deko3d sink fence timeout (direct barrier)");
      return fail(gs::Rt73PrepareFail::FenceDead);
    }
    DkCmdBuf cb = im.cmdbuf;
    dkCmdBufClear(cb);
    dkCmdBufAddMemory(cb, im.cmd_mem, slot * kCmdSlotBytes,
                      kCmdSlotBytes);
    rt76_dk_barrier(cb, DkBarrier_Full,
                    DkInvalidateFlags_L2Cache |
                        DkInvalidateFlags_Shader |
                        DkInvalidateFlags_Image |
                        DkInvalidateFlags_Descriptors |
                        DkInvalidateFlags_Zcull);
    const DkCmdList list = dkCmdBufFinishList(cb);
    {
      std::unique_lock<std::mutex> lock;
      if (!im.own_queue_created && im.submit_mutex)
        lock = std::unique_lock<std::mutex>(*im.submit_mutex);
      rt76_dk_submit(im.queue, list);
      dkQueueSignalFence(im.queue, &im.fences[slot], true);
      im.fence_used[slot] = true;
      im.fence_ts[slot] = Clock::now();
      im.fence_ts_valid[slot] = true;
      dkQueueFlush(im.queue);
    }
    ++im.seq;
    if (!im.wait_fence(slot)) {
      im.kill("deko3d sink fence timeout (direct barrier wait)");
      return fail(gs::Rt73PrepareFail::FenceDead);
    }
  }
  // rt23 SnapshotLive: copia o frame completo RT->staging->
  // held num cmdbuf so (deko3d sem CopyImageToImage; fila
  // ordena as duas copias, 1 fence/wait com watchdog).
  bool rt36_snapshot_accepted = false;
  if (mode == gs::GpuDirectPresentMode::SnapshotLive) {
    if (!im.stats.rt23_held_alloc_ok) {
      im.held_valid = false;  // rt23b: skip nao deixa held velho
      im.held_snap_valid_rects.clear();
      ++im.stats.rt23_snap_skipped;
    } else {
      const auto t_snap = Clock::now();
      const uint32_t slot = uint32_t(im.seq % 3);
      if (im.seq >= 3 && !im.wait_fence(slot)) {
        im.kill("deko3d sink fence timeout (held snapshot slot)");
        return fail(gs::Rt73PrepareFail::FenceDead);
      }
      const DkGpuAddr staging_gpu =
          dkMemBlockGetGpuAddr(im.staging[slot]);
      DkImageView rt_view, held_view;
      dkImageViewDefaults(&rt_view, &im.rt_color_[slot_i]);
      dkImageViewDefaults(&held_view, &im.held_image);
      const DkImageRect rect{0, 0, 0, uint32_t(w), uint32_t(h), 1};
      const DkCopyBuf buf{staging_gpu + kOffColor, 0, 0};
      auto barrier_full = [](DkCmdBuf c2) {
        rt76_dk_barrier(c2, DkBarrier_Full,
                        DkInvalidateFlags_L2Cache |
                            DkInvalidateFlags_Shader |
                            DkInvalidateFlags_Image |
                            DkInvalidateFlags_Descriptors |
                            DkInvalidateFlags_Zcull);
      };
      // rt68 D duas fases: amostra (linhas y%8 RT->staging,
      // mesmos pontos nz/celula do rt27b/28b), fence, gate
      // snapblack, so entao CopyImage GPU->GPU RT->held.
      // Snapshot preto/parcial rejeitado ANTES de sobrescrever
      // o held bom; sem staging do frame inteiro.
      auto submit_snap = [&](bool to_held) {
        DkCmdBuf c2 = im.cmdbuf;
        dkCmdBufClear(c2);
        dkCmdBufAddMemory(c2, im.cmd_mem, slot * kCmdSlotBytes,
                          kCmdSlotBytes);
        barrier_full(c2);
        if (to_held) {
          if (im.rt68_snap_copyimage_ok) {
            dkCmdBufCopyImage(c2, &rt_view, &rect, &held_view,
                              &rect, 0);
            ++im.stats.rt68_snap_copyimage;
          } else {
            dkCmdBufCopyBufferToImage(c2, &buf, &held_view,
                                      &rect, 0);
          }
        } else if (im.rt68_snap_copyimage_ok) {
          uint32_t row = 0;
          for (int y = 0; y < h; y += 8, ++row) {
            const DkImageRect srect{0, uint32_t(y), 0,
                                    uint32_t(w), 1, 1};
            const DkCopyBuf sbuf{
                staging_gpu + kOffColor +
                    uint64_t(row) * uint32_t(w) * 4,
                0, 0};
            dkCmdBufCopyImageToBuffer(c2, &rt_view, &srect,
                                      &sbuf, 0);
          }
          im.stats.rt68_snap_sample_kb +=
              uint64_t(row) * uint32_t(w) * 4 / 1024;
        } else {
          dkCmdBufCopyImageToBuffer(c2, &rt_view, &rect, &buf, 0);
        }
        barrier_full(c2);
        const DkCmdList l2 = dkCmdBufFinishList(c2);
        std::unique_lock<std::mutex> lock;
        if (!im.own_queue_created && im.submit_mutex)
          lock = std::unique_lock<std::mutex>(*im.submit_mutex);
        rt76_dk_submit(im.queue, l2);
        dkQueueSignalFence(im.queue, &im.fences[slot], true);
        im.fence_used[slot] = true;
        im.fence_ts[slot] = Clock::now();
        im.fence_ts_valid[slot] = true;
        dkQueueFlush(im.queue);
        ++im.seq;
      };
      auto wait_snap = [&]() {
        const auto t_sw = Clock::now();
        if (!im.wait_fence(slot)) return false;
        const uint64_t sw_us = us_since(t_sw);
        im.stats.rt24_snap_wait_us += sw_us;
        im.stats.rt24_snap_wait_max_us =
            std::max(im.stats.rt24_snap_wait_max_us, sw_us);
        return true;
      };
      submit_snap(false);
      if (!wait_snap()) {
        im.kill("deko3d sink fence timeout (held snapshot)");
        return fail(gs::Rt73PrepareFail::FenceDead);
      }
      uint64_t snap_nz = 0, snap_sampled = 0;
      uint64_t cell_nz[16] = {}, cell_sampled[16] = {};
      {
        const uint32_t* px = reinterpret_cast<const uint32_t*>(
            static_cast<const uint8_t*>(
                dkMemBlockGetCpuAddr(im.staging[slot])) +
            kOffColor);
        // rt28b: amostra por celula 4x4 (preto parcial que
        // o nz global nao via; tela do Joao rt27b).
        for (int y = 0; y < h; y += 8)
          for (int x = 0; x < w; x += 8) {
            const int cell = (y * 4 / h) * 4 + (x * 4 / w);
            ++snap_sampled;
            ++cell_sampled[cell];
            const size_t row_off =
                im.rt68_snap_copyimage_ok
                    ? size_t(y / 8) * w
                    : size_t(y) * w;
            if (px[row_off + x] & 0x00FFFFFFu) {
              ++snap_nz;
              ++cell_nz[cell];
            }
          }
      }
      im.stats.rt27_snap_nz_last = snap_nz;
      im.stats.rt27_snap_sampled_last = snap_sampled;
      im.stats.rt68_snap_nz_pct =
          snap_sampled ? snap_nz * 100 / snap_sampled : 0;
      uint64_t cell_min_pct = 100;
      bool cell_black = false;
      for (int c = 0; c < 16; ++c) {
        if (cell_sampled[c])
          cell_min_pct = std::min(
              cell_min_pct,
              cell_nz[c] * 100 / cell_sampled[c]);
        if (im.held_valid &&
            gpu_snapshot_cell_black_reject(
                cell_nz[c], cell_sampled[c],
                im.held_snap_cell_nz[c],
                im.held_snap_cell_sampled[c]))
          cell_black = true;
      }
      im.stats.rt28_snap_cell_min_pct = cell_min_pct;
      const bool global_black = im.held_valid &&
          gpu_snapshot_black_reject(snap_nz, snap_sampled,
                                    im.held_snap_nz,
                                    im.held_snap_sampled);
      if (global_black || cell_black) {
        if (cell_black && !global_black)
          ++im.stats.rt28_snap_partial_reject;
        ++im.stats.rt27_snap_black_reject;
        // rt28b: snapshot recusado NAO consome o adiado;
        // held velho + pendencia seguem p/ o proximo ciclo.
        im.stats.rt28b_hud_retained_fail +=
            gpu_hud_accum_settle(
                im.held_redraw,
                GpuHudRefreshOutcome::Failed, {})
                .retained;
        im.stats.rt23_held_copy_us += us_since(t_snap);
        if (snap_state_out) *snap_state_out = 2;
        // rt32: held velho intacto E exibido neste present
        // (antes: RT vivo preto/parcial ia pra tela = flash;
        // log 0en4 snapblack5@1410). Mesma chave + teto de
        // 6 seguidos; fora disso Live contado. Idade do
        // held nao renova (backend segue gateando desenho).
        const bool show_held = gpu_snapblack_show_held(
            im.held_valid,
            im.held_fbp == fbp && im.held_fbw == fbw &&
                im.held_psm == psm && im.held_w == w &&
                im.held_h == h,
            im.snapblack_held_streak);
        DkImageView view;
        if (show_held) {
          ++im.snapblack_held_streak;
          ++im.stats.rt32_snapblack_held;
          dkImageViewDefaults(&view, &im.held_image);
        } else {
          ++im.stats.rt32_snapblack_live;
          dkImageViewDefaults(&view, &im.rt_color_[slot_i]);
        }
        *static_cast<DkImageView*>(view_out) = view;
        ++im.stats.direct_presents;
        if (psmflex) ++im.stats.rt12_direct_psmflex;
        if (rt.frame_psm == sw::PSMCT24) ++im.stats.direct_ct24;
        return true;
      }
      submit_snap(true);
      if (!wait_snap()) {
        im.kill("deko3d sink fence timeout (held snapshot held)");
        return fail(gs::Rt73PrepareFail::FenceDead);
      }
      im.held_snap_nz = snap_nz;
      im.held_snap_sampled = snap_sampled;
      for (int c = 0; c < 16; ++c) {
        im.held_snap_cell_nz[c] = cell_nz[c];
        im.held_snap_cell_sampled[c] = cell_sampled[c];
      }
      im.held_valid = true;
      im.snapblack_held_streak = 0;  // rt32: snapshot novo zera
      im.held_fbp = fbp; im.held_fbw = fbw; im.held_psm = psm;
      im.held_w = w;
      im.held_h = h;
      im.held_snap_valid_rects = rt.color_valid_rects;
      // rt26 identidade + tracking desde este snapshot.
      im.held_epoch_i = slot_i;
      im.held_snap_draw_seq = im.last_draw_seq_[slot_i];
      // rt28b: snapshot aceito (fence confirmada) consome
      // o acumulador nomeado -- frame novo ja tem o HUD.
      im.stats.rt28b_hud_consumed_snapshot +=
          gpu_hud_accum_settle(
              im.held_redraw,
              GpuHudRefreshOutcome::SnapshotApplied, {})
              .consumed;
      im.held_redraw_overflow = false;
      im.held_cpu_dirty_rects.clear();
      im.held_cpu_dirty_overflow = false;
      im.held_cpu_seq_refreshed = im.cpu_subtract_seq;
      if (snap_state_out) *snap_state_out = 1;
      rt36_snapshot_accepted = true;
      ++im.stats.rt23_held_snapshots;
      im.stats.rt23_held_copy_us += us_since(t_snap);
    }
  }
  // rt36: snapshot aceito exibe HELD copiado, nao RT vivo.
  const bool show_held36 = gs::gpu_snapshot_show_held(
      rt36_snapshot_accepted, im.held_valid,
      im.held_fbp == fbp && im.held_fbw == fbw &&
          im.held_psm == psm && im.held_w == w &&
          im.held_h == h);
  DkImageView view;
  if (show_held36) {
    ++im.stats.rt36_snap_held_view;
    dkImageViewDefaults(&view, &im.held_image);
  } else {
    if (mode == gs::GpuDirectPresentMode::SnapshotLive)
      ++im.stats.rt36_snap_live_view;
    dkImageViewDefaults(&view, &im.rt_color_[slot_i]);
  }
  *static_cast<DkImageView*>(view_out) = view;
  ++im.stats.direct_presents;
  if (psmflex) ++im.stats.rt12_direct_psmflex;
  if (rt.frame_psm == sw::PSMCT24) ++im.stats.direct_ct24;
  return true;
}

bool Deko3dSink::submit_plan(const gs::GpuDrawPlan& plan,
                             const gs::Clut* clut) {
  // Legado sincrono: aceita, materializa e invalida epoch/cache
  // (chamador sem barrier() pode escrever VRAM entre planos).
  Impl& im = *impl_;
  const gs::GpuSinkRefusal r = im.add_plan(plan, clut);
  if (r == gs::GpuSinkRefusal::BboxOutsideFb) return true;
  if (r != gs::GpuSinkRefusal::None) {
    if (im.dirty_batches_total() > 0) (void)im.materialize_all(false);
    return im.refuse(r, plan.tris.size());
  }
  const bool ok = im.materialize_all(false);
  im.note_write_ranges({{0u, 512u}});  // legado: escrita livre
  if (ok) return true;
  if (im.stats.lost_batches > 0) --im.stats.lost_batches;
  im.stats.lost_tris -=
      std::min<uint64_t>(im.stats.lost_tris, plan.tris.size());
  return im.refuse(gs::GpuSinkRefusal::Dead, plan.tris.size());
}

}  // namespace ur::platform

namespace ur::platform {
int run_isolated_gpu_bringup(DkDevice device, DkQueue queue,
                             std::mutex* submit_mutex,
                             const std::function<void(const char*)>& log,
                             char* buf, int buf_size) {
  auto say = [&](const char* s) { if (log) log(s); };
  auto finish = [&](int stage, const char* why, uint64_t wait_us) {
    std::snprintf(buf, size_t(buf_size),
                  "GS-GPU-BRINGUP isolado stage=%d/3 %s wait_us=%llu "
                  "queue_error=%d tiers=OFF jogo=CPU present=intacto",
                  stage, why, (unsigned long long)wait_us,
                  (queue && dkQueueIsInErrorState(queue)) ? 1 : 0);
    return stage;
  };
  (void)device; (void)queue; (void)submit_mutex;
  // Log z721: copy na fila do present pendurou e envenenou os
  // presents seguintes (tela preta, tiers OFF). Bringup roda em
  // device+queue PROPRIOS: fault morre aqui, present intacto.
  DkDeviceMaker dm; dkDeviceMakerDefaults(&dm);
  device = dkDeviceCreate(&dm);
  if (!device) return finish(0, "own device create falhou", 0);
  DkQueueMaker qm; dkQueueMakerDefaults(&qm, device);
  qm.flags = DkQueueFlags_Graphics | DkQueueFlags_Compute;
  qm.commandMemorySize = 1024u * 1024u;
  queue = dkQueueCreate(&qm);
  if (!queue) return finish(0, "own queue create falhou", 0);
  submit_mutex = nullptr;
  say("GS-GPU-BRINGUP isolado inicio (device proprio, target 640x448, sem VRAM/tiers)");

  // Recursos minimos proprios: RT 64x64, desc, code, cmd, staging.
  DkMemBlock rt_mem = nullptr, desc_mem = nullptr, code_mem = nullptr;
  DkMemBlock cmd_mem = nullptr, staging_mem = nullptr;
  DkImage rt{};
  const uint32_t rt_flags =
      DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine;
  if (!make_image(device, DkImageFormat_RGBA8_Unorm, 640, 448, rt_flags,
                  rt_mem, rt))
    return finish(0, "rt alloc falhou", 0);
  desc_mem = make_mem(device, 0x1000, DkMemBlockFlags_CpuUncached |
                                          DkMemBlockFlags_GpuCached);
  code_mem = make_mem(device, 64 * 1024,
                      DkMemBlockFlags_CpuUncached |
                          DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code);
  cmd_mem = make_mem(device, 3 * kCmdSlotBytes,
                     DkMemBlockFlags_CpuUncached |
                         DkMemBlockFlags_GpuCached);
  staging_mem = make_mem(device, 2 * 1024 * 1024,
                         DkMemBlockFlags_CpuUncached |
                             DkMemBlockFlags_GpuCached);
  if (!desc_mem || !code_mem || !cmd_mem || !staging_mem)
    return finish(0, "alloc falhou", 0);
  uint8_t* desc = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(desc_mem));
  std::memset(desc, 0, 0x1000);
  DkSampler sampler;
  dkSamplerDefaults(&sampler);
  sampler.minFilter = DkFilter_Nearest;
  sampler.magFilter = DkFilter_Nearest;
  sampler.wrapMode[0] = DkWrapMode_ClampToEdge;
  sampler.wrapMode[1] = DkWrapMode_ClampToEdge;
  sampler.wrapMode[2] = DkWrapMode_ClampToEdge;
  dkSamplerDescriptorInitialize(
      reinterpret_cast<DkSamplerDescriptor*>(desc + 0x100), &sampler);
  uint8_t* code = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(code_mem));
  using namespace deko3d_sink_shaders;
  std::memcpy(code, k_gs_sink_vsh, k_gs_sink_vsh_size);
  const uint32_t fsh_off =
      align_up(k_gs_sink_vsh_size, DK_SHADER_CODE_ALIGNMENT);
  std::memcpy(code + fsh_off, k_gs_sink_fsh_single,
              k_gs_sink_fsh_single_size);
  DkShader vsh{}, fsh{};
  DkShaderMaker sm;
  dkShaderMakerDefaults(&sm, code_mem, 0);
  dkShaderInitialize(&vsh, &sm);
  dkShaderMakerDefaults(&sm, code_mem, fsh_off);
  dkShaderInitialize(&fsh, &sm);
  if (!dkShaderIsValid(&vsh) || !dkShaderIsValid(&fsh))
    return finish(0, "shader invalido", 0);
  DkCmdBufMaker cm;
  dkCmdBufMakerDefaults(&cm, device);
  DkCmdBuf cmdbuf = dkCmdBufCreate(&cm);
  if (!cmdbuf) return finish(0, "cmdbuf falhou", 0);

  uint8_t* staging = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(staging_mem));
  const DkGpuAddr staging_gpu = dkMemBlockGetGpuAddr(staging_mem);
  uint32_t* px = reinterpret_cast<uint32_t*>(staging);
  DkImageView view;
  dkImageViewDefaults(&view, &rt);
  const DkImageRect rect{0, 0, 0, 640, 448, 1};
  const DkCopyBuf copy{staging_gpu, 0, 0};  // tight: padrao present
  DkFence fences[3]{};
  uint64_t total_wait_us = 0;
  auto submit_wait = [&](DkCmdList list, uint32_t slot) {
    {
      std::unique_lock<std::mutex> lock;
      if (submit_mutex) lock = std::unique_lock<std::mutex>(*submit_mutex);
      rt76_dk_submit(queue, list);
      dkQueueSignalFence(queue, &fences[slot], true);
      dkQueueFlush(queue);
    }
    const auto t0 = Clock::now();
    const DkResult r = dkFenceWait(&fences[slot], 500000000ll);
    total_wait_us += us_since(t0);
    return r == DkResult_Success && !dkQueueIsInErrorState(queue);
  };
  auto bind_state = [&]() {
    dkCmdBufBindRenderTarget(cmdbuf, &view, nullptr);
    const DkViewport vp{0, 0, 640, 448, 0, 1};
    const DkScissor sc{0, 0, 640, 448};
    dkCmdBufSetViewports(cmdbuf, 0, &vp, 1);
    dkCmdBufSetScissors(cmdbuf, 0, &sc, 1);
    DkRasterizerState raster; dkRasterizerStateDefaults(&raster);
    raster.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(cmdbuf, &raster);
    DkColorState cs; dkColorStateDefaults(&cs);
    dkCmdBufBindColorState(cmdbuf, &cs);
    DkColorWriteState cw; dkColorWriteStateDefaults(&cw);
    dkCmdBufBindColorWriteState(cmdbuf, &cw);
    DkDepthStencilState ds; dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = false; ds.depthWriteEnable = false;
    dkCmdBufBindDepthStencilState(cmdbuf, &ds);
  };
  auto barrier = [&]() {
    rt76_dk_barrier(cmdbuf, DkBarrier_Full,
                    DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader |
                        DkInvalidateFlags_Image |
                        DkInvalidateFlags_Descriptors |
                        DkInvalidateFlags_Zcull);
  };

  // Estagio 1: fence vazio.
  say("GS-GPU-BRINGUP stage1 fence vazio submit");
  dkCmdBufClear(cmdbuf);
  dkCmdBufAddMemory(cmdbuf, cmd_mem, 0, kCmdSlotBytes);
  if (!submit_wait(dkCmdBufFinishList(cmdbuf), 0))
    return finish(0, "stage1 fence timeout/erro (recursos vazados de proposito)",
                  total_wait_us);
  say("GS-GPU-BRINGUP stage1 ok");
  // Estagio 2a: clear magenta SO (padrao present provado: bind +
  // scissor + clear, sem viewport/raster/color/depth extras; RT
  // 640x448 como card/sink -- 64x64 travou no log lqsr stage2).
  say("GS-GPU-BRINGUP stage2a clear-only submit");
  dkCmdBufClear(cmdbuf);
  dkCmdBufAddMemory(cmdbuf, cmd_mem, kCmdSlotBytes, kCmdSlotBytes);
  dkCmdBufBindRenderTarget(cmdbuf, &view, nullptr);
  const DkScissor full{0, 0, 640, 448};
  dkCmdBufSetScissors(cmdbuf, 0, &full, 1);
  dkCmdBufClearColorFloat(cmdbuf, 0, DkColorMask_RGBA, 1, 0, 1, 1);
  if (!submit_wait(dkCmdBufFinishList(cmdbuf), 1))
    return finish(1, "stage2a clear-only falhou/timeout", total_wait_us);
  say("GS-GPU-BRINGUP stage2a ok clear");
  // Gate revisado (GPT reprovou gate2: device proprio NAO isola
  // hardware; copy layout revisar). Copias em degraus minimos,
  // cada um submit+fence+telemetria, present CPU intacto: falha
  // em qualquer degrau = tiers OFF, sem retry, recursos vazados.
  // 2B buffer->buffer 64KB.
  auto tele = [&](const char* stage, uint64_t bytes, uint64_t wait0) {
    char line[192];
    std::snprintf(line, sizeof(line),
                  "GS-GPU-BRINGUP %s ok bytes=%llu wait_us=%llu "
                  "queue_error=%d",
                  stage, (unsigned long long)bytes,
                  (unsigned long long)(total_wait_us - wait0),
                  dkQueueIsInErrorState(queue) ? 1 : 0);
    say(line);
  };
  uint32_t* src_px = reinterpret_cast<uint32_t*>(staging + 0x100000);
  uint32_t* dst_px = reinterpret_cast<uint32_t*>(staging + 0x110000);
  const DkImageRect small{0, 0, 0, 64, 64, 1};
  const DkCopyBuf small_src{staging_gpu + 0x100000, 0, 0};  // tight
  auto stage2b = [&]() {
    for (int i = 0; i < 16384; i++) src_px[i] = 0xA5000000u + uint32_t(i);
    dst_px[0] = dst_px[16383] = 0;
    dkCmdBufClear(cmdbuf);
    dkCmdBufAddMemory(cmdbuf, cmd_mem, kCmdSlotBytes, kCmdSlotBytes);
    barrier();
    dkCmdBufCopyBuffer(cmdbuf, staging_gpu + 0x100000,
                       staging_gpu + 0x110000, 65536);
    return submit_wait(dkCmdBufFinishList(cmdbuf), 1) &&
           dst_px[0] == 0xA5000000u && dst_px[16383] == 0xA5003FFFu;
  };
  auto stage2c = [&]() {  // buffer->imagem tight minimo 64x64
    for (int i = 0; i < 4096; i++) src_px[i] = 0xFF00FFFFu;
    dkCmdBufClear(cmdbuf);
    dkCmdBufAddMemory(cmdbuf, cmd_mem, kCmdSlotBytes, kCmdSlotBytes);
    barrier();
    dkCmdBufCopyBufferToImage(cmdbuf, &small_src, &view, &small, 0);
    return submit_wait(dkCmdBufFinishList(cmdbuf), 1);
  };
  auto stage2d = [&]() {  // imagem->buffer 64x64, verifica pixel
    px[0] = px[4095] = 0;
    dkCmdBufClear(cmdbuf);
    dkCmdBufAddMemory(cmdbuf, cmd_mem, kCmdSlotBytes, kCmdSlotBytes);
    barrier();
    dkCmdBufCopyImageToBuffer(cmdbuf, &view, &small, &copy, 0);
    return submit_wait(dkCmdBufFinishList(cmdbuf), 1) &&
           px[0] == 0xFF00FFFFu && px[4095] == 0xFF00FFFFu;
  };
  uint64_t w0 = total_wait_us;
  say("GS-GPU-BRINGUP stage2B buffer-buffer 64KB submit");
  if (!stage2b()) return finish(1, "stage2B buffer-buffer falhou/timeout/pixel", total_wait_us);
  tele("stage2B", 65536, w0);
  w0 = total_wait_us;
  say("GS-GPU-BRINGUP stage2C buffer-imagem tight 64x64 submit");
  if (!stage2c()) return finish(1, "stage2C buffer-imagem falhou/timeout", total_wait_us);
  tele("stage2C", 16384, w0);
  w0 = total_wait_us;
  say("GS-GPU-BRINGUP stage2D imagem-buffer 64x64 submit");
  if (!stage2d()) return finish(1, "stage2D imagem-buffer falhou/timeout/pixel", total_wait_us);
  tele("stage2D", 16384, w0);
  w0 = total_wait_us;
  say("GS-GPU-BRINGUP stage2E repeticao 8x 2B+2C+2D submit");
  for (int rep = 0; rep < 8; rep++) {
    if (!stage2b() || !stage2c() || !stage2d()) {
      char why[96];
      std::snprintf(why, sizeof(why), "stage2E rep=%d falhou/timeout/pixel", rep);
      return finish(1, why, total_wait_us);
    }
  }
  tele("stage2E reps=8", 8ull * (65536 + 16384 + 16384), w0);
  // Estagio 3: draw quad verde + readback.
  say("GS-GPU-BRINGUP stage3 draw submit");
  Vertex* verts = reinterpret_cast<Vertex*>(staging + 0x120000);
  const Vertex quad[6] = {
      {0, 0, 0xFF00FF00u, 0, 0, 0, 0}, {640, 0, 0xFF00FF00u, 0, 0, 0, 0},
      {0, 448, 0xFF00FF00u, 0, 0, 0, 0}, {640, 0, 0xFF00FF00u, 0, 0, 0, 0},
      {640, 448, 0xFF00FF00u, 0, 0, 0, 0}, {0, 448, 0xFF00FF00u, 0, 0, 0, 0}};
  std::memcpy(verts, quad, sizeof(quad));
  Params params{};
  params.transform[0] = 2.0f / 640; params.transform[1] = -2.0f / 448;
  params.transform[2] = -1; params.transform[3] = 1;
  params.tex[0] = 1; params.tex[1] = 1;
  params.state[2] = 2 | (1u << 8);
  std::memcpy(staging + 0x121000, &params, sizeof(params));
  px[0] = 0;
  dkCmdBufClear(cmdbuf);
  dkCmdBufAddMemory(cmdbuf, cmd_mem, 2 * kCmdSlotBytes, kCmdSlotBytes);
  barrier();
  bind_state();
  const DkShader* shaders[] = {&vsh, &fsh};
  dkCmdBufBindShaders(cmdbuf, DkStageFlag_GraphicsMask, shaders, 2);
  const DkBufExtents uniform{staging_gpu + 0x121000, kUniformBytes};
  dkCmdBufBindUniformBuffers(cmdbuf, DkStage_Vertex, 0, &uniform, 1);
  dkCmdBufBindUniformBuffers(cmdbuf, DkStage_Fragment, 0, &uniform, 1);
  const DkGpuAddr desc_gpu = dkMemBlockGetGpuAddr(desc_mem);
  dkCmdBufBindImageDescriptorSet(cmdbuf, desc_gpu, 2);
  dkCmdBufBindSamplerDescriptorSet(cmdbuf, desc_gpu + 0x100, 1);
  dkCmdBufBindTexture(cmdbuf, DkStage_Fragment, 0,
                      dkMakeTextureHandle(0, 0));
  dkCmdBufBindTexture(cmdbuf, DkStage_Fragment, 1, dkMakeTextureHandle(1, 0));
  const DkVtxAttribState attribs[3] = {
      {0, 0, 0, DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
      {0, 0, 8, DkVtxAttribSize_1x32, DkVtxAttribType_Uint, 0},
      {0, 0, 12, DkVtxAttribSize_4x32, DkVtxAttribType_Float, 0}};
  dkCmdBufBindVtxAttribState(cmdbuf, attribs, 3);
  const DkVtxBufferState vtx_state{sizeof(Vertex), 0};
  dkCmdBufBindVtxBufferState(cmdbuf, &vtx_state, 1);
  dkCmdBufBindVtxBuffer(cmdbuf, 0, staging_gpu + 0x120000, 256);
  dkCmdBufDraw(cmdbuf, DkPrimitive_Triangles, 6, 1, 0, 0);
  barrier();
  dkCmdBufCopyImageToBuffer(cmdbuf, &view, &rect, &copy, 0);
  if (!submit_wait(dkCmdBufFinishList(cmdbuf), 2) || px[0] != 0xFF00FF00u)
    return finish(2, "stage3 draw falhou/timeout", total_wait_us);
  say("GS-GPU-BRINGUP stage3 ok pixel=verde GPU DESENHA isolado");
  // Estagio 4 (Texture First, GPT RT4): upload textura 64x64 +
  // fence, depois bind + quad amostrado + readback verificado.
  // Texturizado nunca executou no Switch (tex_kb=0 rt2/rt3);
  // tiers so ligam (retorno 3) com este gate provado. Falha =
  // retorno 2, tiers OFF, CPU intacto, recursos vazados.
  say("GS-GPU-BRINGUP stage4a tex upload fence submit");
  {
    DkMemBlock tex_mem = nullptr;
    DkImage tex{};
    if (!make_image(device, DkImageFormat_RGBA8_Unorm, 64, 64,
                    DkImageFlags_Usage2DEngine, tex_mem, tex))
      return finish(2, "stage4 tex alloc falhou", total_wait_us);
    DkImageView tex_view;
    dkImageViewDefaults(&tex_view, &tex);
    dkImageDescriptorInitialize(
        reinterpret_cast<DkImageDescriptor*>(desc), &tex_view,
        false, false);
    dkImageDescriptorInitialize(
        reinterpret_cast<DkImageDescriptor*>(
            desc + sizeof(DkImageDescriptor)),
        &tex_view, false, false);  // rt68 uDst dummy bringup
    uint32_t* tex_px =
        reinterpret_cast<uint32_t*>(staging + 0x122000);
    for (int i = 0; i < 64 * 64; ++i) tex_px[i] = 0xFF00FFFFu;
    const DkImageRect tex_rect{0, 0, 0, 64, 64, 1};
    const DkCopyBuf tex_buf{staging_gpu + 0x122000, 0, 0};
    dkCmdBufClear(cmdbuf);
    dkCmdBufAddMemory(cmdbuf, cmd_mem, 0, kCmdSlotBytes);
    barrier();
    dkCmdBufCopyBufferToImage(cmdbuf, &tex_buf, &tex_view,
                              &tex_rect, 0);
    if (!submit_wait(dkCmdBufFinishList(cmdbuf), 0))
      return finish(2, "stage4a tex upload fence falhou/timeout",
                    total_wait_us);
    say("GS-GPU-BRINGUP stage4a ok tex upload fence");
    say("GS-GPU-BRINGUP stage4b tex bind quad submit");
    const Vertex tquad[6] = {
        {0, 0, 0xFFFFFFFFu, 0, 0, 0, 0},
        {640, 0, 0xFFFFFFFFu, 0, 64, 0, 0},
        {0, 448, 0xFFFFFFFFu, 0, 0, 64, 0},
        {640, 0, 0xFFFFFFFFu, 0, 64, 0, 0},
        {640, 448, 0xFFFFFFFFu, 0, 64, 64, 0},
        {0, 448, 0xFFFFFFFFu, 0, 0, 64, 0}};
    std::memcpy(verts, tquad, sizeof(tquad));
    Params tparams{};
    tparams.transform[0] = 2.0f / 640;
    tparams.transform[1] = -2.0f / 448;
    tparams.transform[2] = -1; tparams.transform[3] = 1;
    tparams.tex[0] = 64; tparams.tex[1] = 64;
    tparams.state[0] = 1u | (1u << 8) | (1u << 16);
    tparams.state[2] = 2 | (1u << 8);
    std::memcpy(staging + 0x121000, &tparams, sizeof(tparams));
    px[0] = 0;
    dkCmdBufClear(cmdbuf);
    dkCmdBufAddMemory(cmdbuf, cmd_mem, kCmdSlotBytes, kCmdSlotBytes);
    barrier();
    bind_state();
    dkCmdBufBindShaders(cmdbuf, DkStageFlag_GraphicsMask, shaders, 2);
    dkCmdBufBindUniformBuffers(cmdbuf, DkStage_Vertex, 0, &uniform, 1);
    dkCmdBufBindUniformBuffers(cmdbuf, DkStage_Fragment, 0, &uniform,
                               1);
    dkCmdBufBindImageDescriptorSet(cmdbuf, desc_gpu, 2);
    dkCmdBufBindSamplerDescriptorSet(cmdbuf, desc_gpu + 0x100, 1);
    dkCmdBufBindTexture(cmdbuf, DkStage_Fragment, 0,
                        dkMakeTextureHandle(0, 0));
    dkCmdBufBindTexture(cmdbuf, DkStage_Fragment, 1, dkMakeTextureHandle(1, 0));
    dkCmdBufBindVtxAttribState(cmdbuf, attribs, 3);
    dkCmdBufBindVtxBufferState(cmdbuf, &vtx_state, 1);
    dkCmdBufBindVtxBuffer(cmdbuf, 0, staging_gpu + 0x120000, 256);
    dkCmdBufDraw(cmdbuf, DkPrimitive_Triangles, 6, 1, 0, 0);
    barrier();
    dkCmdBufCopyImageToBuffer(cmdbuf, &view, &rect, &copy, 0);
    if (!submit_wait(dkCmdBufFinishList(cmdbuf), 1) ||
        px[0] != 0xFF00FFFFu)
      return finish(2, "stage4b tex bind quad falhou/timeout/pixel",
                    total_wait_us);
    say("GS-GPU-BRINGUP stage4b ok tex bind quad pixel=amarelo");
    dkMemBlockDestroy(tex_mem);
  }
  dkCmdBufDestroy(cmdbuf);
  dkQueueDestroy(queue);
  dkMemBlockDestroy(staging_mem);
  dkMemBlockDestroy(cmd_mem);
  dkMemBlockDestroy(code_mem);
  dkMemBlockDestroy(desc_mem);
  dkMemBlockDestroy(rt_mem);
  dkDeviceDestroy(device);
  return finish(3, "GPU desenha+textura isolado provado device proprio", total_wait_us);
}
}  // namespace ur::platform
