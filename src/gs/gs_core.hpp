// src/gs/gs_core.hpp
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>
#include <chrono>
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif

#include "gs/alpha.hpp"
#include "gs/band_pool.hpp"
#include "gs/alpha_test.hpp"
#include "gs/clut.hpp"
#include "gs/depth.hpp"
#include "gs/gpu_classifier.hpp"
#include "gs/gpu_draw.hpp"
#include "gs/pixel_pipe.hpp"
#include "gs/rt_authority.hpp"
#include "gs/psm_sink.hpp"
#include "gs/raster.hpp"
#include "gs/sinks.hpp"
#include "gs/swizzle.hpp"
#include "gs/texture.hpp"
#include "gs/tfx.hpp"
#include "gs/vram.hpp"
#include "gs/xfer.hpp"
#include "gs/zplane.hpp"

namespace ur::gs {

inline constexpr uint8_t
    R_PRIM = 0x00, R_RGBAQ = 0x01, R_ST = 0x02, R_UV = 0x03,
    R_XYZF2 = 0x04, R_XYZ2 = 0x05,
    R_TEX0_1 = 0x06, R_TEX0_2 = 0x07, R_CLAMP_1 = 0x08, R_CLAMP_2 = 0x09, R_FOG = 0x0A,
    R_XYZF3 = 0x0C, R_XYZ3 = 0x0D, R_AD = 0x0E, R_NOP = 0x0F,
    R_TEX1_1 = 0x14, R_TEX1_2 = 0x15, R_TEX2_1 = 0x16, R_TEX2_2 = 0x17,
    R_XYOFFSET_1 = 0x18, R_XYOFFSET_2 = 0x19, R_PRMODECONT = 0x1A, R_PRMODE = 0x1B,
    R_TEXCLUT = 0x1C, R_SCANMSK = 0x22,
    R_MIPTBP1_1 = 0x34, R_MIPTBP1_2 = 0x35, R_MIPTBP2_1 = 0x36, R_MIPTBP2_2 = 0x37,
    R_TEXA = 0x3B, R_FOGCOL = 0x3D, R_TEXFLUSH = 0x3F,
    R_SCISSOR_1 = 0x40, R_SCISSOR_2 = 0x41, R_ALPHA_1 = 0x42, R_ALPHA_2 = 0x43,
    R_DIMX = 0x44, R_DTHE = 0x45, R_COLCLAMP = 0x46,
    R_TEST_1 = 0x47, R_TEST_2 = 0x48, R_PABE = 0x49, R_FBA_1 = 0x4A, R_FBA_2 = 0x4B,
    R_FRAME_1 = 0x4C, R_FRAME_2 = 0x4D, R_ZBUF_1 = 0x4E, R_ZBUF_2 = 0x4F,
    R_BITBLTBUF = 0x50, R_TRXPOS = 0x51, R_TRXREG = 0x52, R_TRXDIR = 0x53, R_HWREG = 0x54,
    R_SIGNAL = 0x60, R_FINISH = 0x61, R_LABEL = 0x62;

inline constexpr uint32_t
    U_TME = 1u << 0, U_ABE = 1u << 1, U_PSM = 1u << 2, U_FBMSK = 1u << 3,
    U_PRIM = 1u << 4, U_FGE = 1u << 5, U_AA1 = 1u << 6,
    U_XFER_PSM = 1u << 7, U_XFER_DIR = 1u << 8, U_XFER_ALIGN = 1u << 9,
    U_DEPTH = 1u << 10, U_TEST = 1u << 11;

// Bissecao pixel HUD branco (22/12 noite): barra BRAD azul
// (18,69,122) no eden-gemini4 virou branca 255 no eden-hud9, mesmo
// com clutforce=0. Trace anel limitado: toda prim que MUDA o pixel
// (150,28) do FB ativo (centro da barra) entra com antes/depois e
// estado completo; copia grande (>=8k px) entra no anel de sprites
// p/ sequencia da copia morta. Sem IO no core; backend loga a cada
// 300 presents (diag declarado) e limpa.
struct PixTrace {
  uint64_t seq=0; uint32_t prim=0, ctx=0, fbp=0, psm=0;
  uint32_t tbp0=0, texpsm=0, cbp=0, texflags=0;  // csa|cld<<8|tfx<<16|tcc<<24
  uint32_t vc0=0, vc1=0, alpha_reg=0, test_reg=0;
  int32_t x0=0,y0=0,x1=0,y1=0,u0=0,v0=0,u1=0,v1=0;
  uint32_t before=0, after=0;
};
struct BigSprTrace {
  uint64_t seq=0; uint32_t prim=0, ctx=0, fbp=0, psm=0;
  uint32_t tbp0=0, texpsm=0, vc1=0, alpha_reg=0, test_reg=0;
  int32_t x0=0,y0=0,x1=0,y1=0,u0=0,v0=0,u1=0,v1=0;
  // Estado que faltava p/ decidir corte (23/12 log p6ac: tiras
  // 64x448 prim=0x206 SEM TME -- tbp0/uv eram residuo, nao copia;
  // sem fbmsk/zmsk/zbp/scissor nao dava p/ provar o que a tira faz).
  uint32_t fbw=0, fbmsk=0, zbp=0, zpsm=0, zflags=0;  // zflags: zmsk|zte<<1
  uint32_t tbw=0, texdim=0, tfx_tcc=0;  // texdim tw|th<<16; tfx|tcc<<8
  uint64_t clamp=0;
  int32_t scx0=0,scy0=0,scx1=0,scy1=0;
};
inline constexpr int kHudPixX = 150, kHudPixY = 28;

struct GsStats {
  uint64_t qwords = 0;
  uint64_t prims = 0;
  uint64_t unsupported_prims = 0;
  uint64_t xfers = 0;
  uint64_t unsupported_xfers = 0;
  uint64_t stray_image_qwords = 0;
  uint32_t unsupported_mask = 0;
  uint64_t gif_tags = 0;
  uint64_t eop_tags = 0;
  uint64_t clut_loads = 0;
  mutable uint64_t tex_samples=0, texel_rgb_nz=0, tex_index_nz=0, tex_clut_miss=0;
  uint32_t last_xfer_dbp=0,last_xfer_dpsm=0,last_xfer_dbw=0,last_xfer_w=0,last_xfer_h=0;
  uint32_t last_xfer_dsax=0,last_xfer_dsay=0,last_xfer_dir=0;
  // Ultima prim texturizada CT32 (quad do filme), separada da lt_* geral
  // (que as tiras ctx1 sobrescrevem antes do Present).
  uint32_t ct32_lt_type=0,ct32_lt_ctx=0,ct32_lt_fbp=0,ct32_lt_tbp=0;
  int32_t ct32_lt_u0=0,ct32_lt_v0=0,ct32_lt_u1=0,ct32_lt_v1=0;
  uint64_t clut_unsupported = 0;
  uint64_t sprite_fast_paths = 0;
  // Diag filme 20/12/2026: prims por tipo(0..7) x TME, ultima prim texturizada,
  // ultimo xfer grande (upload do filme) e amostras CT32 (tex do filme).
  uint64_t prim_type_tme[8][2] = {};
  uint32_t lt_type=0, lt_ctx=0, lt_abe=0, lt_fbp=0, lt_psm=0, lt_texpsm=0, lt_tbp=0;
  uint32_t lt_tfx=0, lt_tcc=0, lt_vert=0, lt_alpha_reg=0, lt_test=0;
  uint64_t lt_clamp=0, clamp_wms[4]={}, clamp_wmt[4]={};
  int32_t lt_x0=0, lt_y0=0, lt_x1=0, lt_y1=0, lt_u0=0, lt_v0=0, lt_u1=0, lt_v1=0;
  uint32_t big_xfer_dbp=0, big_xfer_dpsm=0, big_xfer_dbw=0, big_xfer_w=0, big_xfer_h=0;
  uint32_t big_xfer_dsax=0, big_xfer_dsay=0; uint64_t big_xfers=0;
  mutable uint64_t ct32_samples=0, ct32_texel_nz=0;
  // Correcao Claude: prims puladas por bit U_* (indice = posicao do bit)
  // e ultimos PSMs vistos, p/ log GS-SCANOUT/GS-NZ dizer o que travou.
  uint64_t skipped_by_reason[12] = {};
  uint32_t last_frame_psm = 0;
  uint32_t last_z_psm = sw::PSMZ32;
  uint32_t last_tex_psm = 0;
  uint32_t last_skip_mask = 0;
  PipeCounters pipe{};
  uint64_t band_jobs = 0, band_px = 0;  // draws grandes em bandas
  uint64_t band_worker = 0, band_caller = 0;  // bandas por quem executou
  uint64_t direct_px = 0, generic_px = 0;    // bbox tri direto vs generico
  // rejeicao do direto ponderada por bbox: 0 sem paleta(iip/clut) 1 atest
  // 2 psm/zpsm/texpsm 3 zfunc 4 feedback/bbox pequeno p/ banda
  uint64_t direct_reject[5] = {};
  // 22/12 latencia/fps: tempo por categoria (us acumulados, relogio
  // monotonico) + pixels por caminho. Log Switch combate: writes
  // 4,46M/present, sprite_tme 4290/present, tri_tme 265/present --
  // sem isto nao da p/ saber se o gargalo e sprite, xfer ou tri.
  uint64_t t_image_us=0, t_tri_us=0, t_sprite_us=0, t_xloc_us=0, t_feed_us=0;
  uint64_t sprite_px=0, sprite_direct_px=0, sprite_band_jobs=0, xfer_px=0;
  uint64_t xfer_band_px=0; // upload IMAGE em bandas de linhas (fila 8/8)
  uint64_t fast_direct_px=0; // sprite fast fora blit/idx desviado p/ direto bandado
  uint64_t iip_const_tri=0; // tri iip cor constante tratado flat (hit rate)
  // Distribuicao do tri texturizado por bbox (fila 8/8): decide o
  // proximo corte (modulate NEON vs blend vs atest) com dado do log,
  // nao chute. iip ja pos iip_const (efetivo).
  uint64_t tri_px_iip=0, tri_px_palraw=0, tri_px_blendid=0;
  uint64_t tri_px_atest=0, tri_px_ct=0, tri_px_tfx[4]={};
  // Instrumentacao fina (maestros 23/12): funil tri/sprite p/ decidir
  // corte com dado. Acumulado por banda/tri, sem log nem branch/px novo
  // alem dos rejects que ja existiam. tri_bbox=direct+generic.
  uint64_t tri_setup=0, tri_setup_rej=0, tri_cov=0, tri_zt=0;
  uint64_t tri_zrej=0, tri_arej=0, tri_shaded=0, tri_written=0, tri_blend=0;
  uint64_t spr_try=0, spr_written=0;
  uint64_t pal_rebuilds=0; // meta <=33ms: rebuild 512 apply_tfx
  uint64_t dedup_skip_px=0; // sprite identico repetido sem trabalho entre
  uint64_t dead_copy_px=0; // copia fonte==destino UV==XY identidade (no-op provado)
  // Motivo de recusa da copia morta, px ponderado, so sprite>=8k px
  // (23/12 p6ac: dead_copy=0 e a premissa estava errada -- tiras
  // prim=0x206 nao tem TME). 0 sem TME 1 tbp0!=fbp*32 2 tbw!=fbw
  // 3 tex menor que cov 4 psm fonte/dst 5 fbmsk/zmsk 6 align xy/uv
  // 7 uv!=xy 8 blend/tfx/atest. Primeiro gate que recusa conta.
  uint64_t dead_rej[9]={};
  uint64_t const_fill_px=0; // sprite const alinhado a pagina, fill sequencial
  uint64_t defer_drop_px=0; // copia opaca grande diferida e sobrescrita antes de leitura (morta)
  uint64_t defer_flush_px=0; // copia diferida executada no flush (leitura/present/prim)
  uint64_t linear_copy_px=0; // copia sprite 1:1 alinhada = memcpy de paginas
  uint64_t rej0_ct=0, rej0_nocl=0; // diag: tri generico fonte CT vs indexado sem CLUT
  uint64_t spr_generic_px=0; // diag: sprite fora do direto/fast (pipe serial)
  uint64_t lin_rej[6]={}; // diag linear: 0 align 1 tbw 2 uvmap 3 overlap 4 gate 5 psm (px)
  uint64_t lin_gate[5]={}; // gate detalhado px: blend fbmsk atest z tfx (pode somar >1)
  uint64_t spr_big_dst[4]={}; // diag copia morta: sprite>=8k px por fbp 0/210/140/outro
  uint64_t spr_big_src[3]={}; // idem por tbp0/32: 350/0/outro
  uint64_t texclut_writes=0, texclut_last=0; // diag HUD: TEXCLUT ignorado?
  uint64_t clut_force_reloads=0, clut_force_changed=0; // diag HUD: tem que ficar 0 (sem force reload)
  PixTrace pix_trace[256]{}; uint64_t pix_trace_n=0;
  BigSprTrace big_trace[256]{}; uint64_t big_trace_n=0;
  // Tile geometrico (23/12, log 4pr0): tri rejeitado por SAT
  // triangulo x (bbox capado no scissor) antes de pipe/gradientes;
  uint64_t tri_sat_rej=0;
  // Passo2 (23/12): survey de familias/subfamilias GS->GPU
  // (GS-SURVEY*) + contadores dos tiers atras de flag por tier
  // (gs_gpu_opaque_tri T1 / gs_gpu_sprite T2 / gs_gpu_texblend_tri
  // T3, todas default OFF). Fallback sempre contado por tier:
  // flag_off/no_sink/replay/strict, nunca silencioso.
  GpuSurvey survey{};
  uint64_t gpu_diverted_tris=0, gpu_diverted_bbox_px=0;
  uint64_t gpu_submit_calls=0, gpu_submit_tris=0;
  uint64_t gpu_fallback_replays=0, gpu_fallback_tris=0;
  uint64_t gpu_flag_off_tris=0, gpu_no_sink_tris=0;
  uint64_t gpu_tier_diverted[kGpuTierCount]={};
  uint64_t gpu_tier_flag_off[kGpuTierCount]={};
  uint64_t gpu_tier_no_sink[kGpuTierCount]={};
  uint64_t gpu_tier_replay[kGpuTierCount]={};
  uint64_t gpu_strict_tris=0;  // elegivel em strict golden: nao desvia
  uint64_t gpu_const_sprite_cpu=0;  // sprite const: const_fill CPU (bqtd)
  // P0 encaminhamento (GPT RT4): contadores SEMPRE ligados quando
  // algum tier esta ON, independente do survey (survey OFF no
  // log bqtd zerava family/eligible e nao provava o caminho
  // classifier->batch->submit do texturizado). Custo: poucos
  // incrementos sobre o classify que ja roda p/ desviar.
  uint64_t gpu_family_prims[kGpuFamilyCount]={};
  uint64_t gpu_eligible_tier[kGpuTierCount]={};
  uint64_t gpu_reject_prims[kGpuRejectBits]={};
  uint64_t gpu_submit_tier[kGpuTierCount]={};       // batches aceitos
  uint64_t gpu_submit_tier_prims[kGpuTierCount]={};
  uint64_t gpu_flush[kGpuFlushReasons]={};
  // rt12 split rej_texfmt: desconhecido (recusa) x tbw impar
  // T8/T4 agora elegivel (prova footprint/decode).
  uint64_t gpu_texfmt_unknown=0, gpu_texfmt_odd_tbw=0;
  // rt14 (log ssnl): dual C>128 conhecido-recusado nao desvia
  // (prim CPU direto); CLUT so materializa com overlap exato
  // cbp x bbox/dirty (skip = TEX0 indexado sem flush).
  uint64_t gpu_dual_cpu_prims=0;
  uint64_t gpu_dual_exact_prims=0;  // rt70 dual C>128 desviado p/ exact
  uint64_t gpu_rt75_sprite_dual_cpu=0;  // rt75 sprite dual C>128 CPU (rt69)
  uint64_t gpu_clut_mat_flush=0, gpu_clut_mat_skip=0;
};


// Span sem divisao (meta <=33ms): v do sprite por linha era 1 div
// int64/linha (dv*fy/fh) em 4 caminhos. Acumulador quociente/resto
// EXATO: tv16(y)=v0+trunc(dv*fy/fh), fy avanca 16/linha. P=Q*fh+R
// (0<=R<fh, floor); trunc=Q+(Q<0&&R?1:0). 1 div na inicializacao
// (por banda/sprite), depois so somas -- bit-identico a formula.
// Divisao exata por denominador repetido (fila 8/8, tri): setup do
// tri texturizado fazia 14 div int64 pelo mesmo denom (u/v/z/cor x/y)
// x ~7k tri/present no combate; sdiv64 no A57 e a instrucao mais
// cara do setup. 1 reciproco double + estimativa + correcao inteira
// pelo resto = quociente truncado EXATO (property test vs /), com
// fallback p/ divisao comum fora da faixa provada ou correcao longa.
struct RecipDiv {
  int64_t d; uint64_t ad; double inv; bool ok;
  explicit RecipDiv(int64_t d_)
      : d(d_), ad(d_ < 0 ? -uint64_t(d_) : uint64_t(d_)),
        inv(ad ? 1.0 / double(ad) : 0.0), ok(ad > 0 && ad < (1ull << 53)) {}
  int64_t div(int64_t n) const {
    if (!ok || n >= (1ll << 62) || n <= -(1ll << 62)) return n / d;
    const uint64_t an = n < 0 ? -uint64_t(n) : uint64_t(n);
    uint64_t q = uint64_t(double(an) * inv);
    int64_t r = int64_t(an) - int64_t(q * ad);
    int guard = 0;
    while (r >= int64_t(ad)) { ++q; r -= int64_t(ad); if (++guard > 16) return n / d; }
    while (r < 0) { --q; r += int64_t(ad); if (++guard > 16) return n / d; }
    return ((n < 0) != (d < 0)) ? -int64_t(q) : int64_t(q);
  }
};
struct VSpanAcc {
  int64_t v0=0, Q=0, R=0, q=0, r=0, fh=1;
  void init(int64_t v_start, int64_t dv, int64_t fy0, int64_t fh_) {
    v0=v_start; fh=std::max<int64_t>(1,fh_);
    const int64_t P=dv*fy0;
    Q=P/fh; R=P-Q*fh; if (R<0){ R+=fh; --Q; }
    const int64_t dP=dv*16;
    q=dP/fh; r=dP-q*fh; if (r<0){ r+=fh; --q; }
  }
  int64_t cur() const { return v0+Q+((Q<0&&R!=0)?1:0); }
  void next() { R+=r; Q+=q; if (R>=fh){ R-=fh; ++Q; } }
};
// Limite de span do tri sem divisao/linha (meta <=33ms): eram 3 div
// int64/linha no span analitico. Bresenham exato por aresta: bound
// B(y) com passo racional q+r/d pre-decomposto 1x/banda; xs/xe
// bit-identicos a formula ceil_div/floor original.
struct EdgeBound {
  int mode=0;  // 0 nenhum(dw=0) 1 lo(dw>0) 2 hi(dw<0)
  int64_t B=0, q=0, r=0, frac=0, d=1, w=0, w_step=0, lim=0;
  void init(int64_t w0, int64_t dw, int64_t w_row_step, int64_t lim_) {
    w=w0; w_step=w_row_step; lim=lim_;
    if (dw>0) { mode=1; d=dw; const RecipDiv rd(d); const int64_t N=lim-w;
      B=rd.div(N>=0?N+d-1:N); frac=B*d-N;
      const int64_t dN=-w_row_step; q=rd.div(dN); r=dN-q*d; if(r<0){r+=d;--q;} }
    else if (dw<0) { mode=2; d=-dw; const RecipDiv rd(d); const int64_t M=w-lim;
      B=(M>=0?rd.div(M):-rd.div(-M+d-1)); frac=M-B*d;
      const int64_t dM=w_row_step; q=rd.div(dM); r=dM-q*d; if(r<0){r+=d;--q;} }
    else mode=0;
  }
  bool empty() const { return mode==0 && w<lim; }
  void next() {
    w+=w_step;
    if (mode==1) { B+=q; frac-=r; if (frac<0){ frac+=d; ++B; } }
    else if (mode==2) { B+=q; frac+=r; if (frac>=d){ frac-=d; ++B; } }
  }
};

class GsCore {
 public:
  explicit GsCore(Vram& v) : vram_(v) {
    xfer_host_.set_bands(&bands_);
    for (auto& row : pal_key_) for (auto& k : row) k = ~0ull;
  }

  void set_strict_golden_compat(bool enabled) { strict_golden_ = enabled; }
  bool strict_golden_compat() const { return strict_golden_; }
  // Diag 20/12/2026: hipotese Gemini — fast sprite escreve preto.
  void set_sprite_fast_enabled(bool enabled) { sprite_fast_enabled_ = enabled; }
  // rt72: pular copia p/ 140 so com direct provado no present
  // anterior. Sem epoch/direct (boot/video, log rt71
  // prepare_fail nokey + presented 140/10 nz_rgb=0) o scanout
  // CPU apresenta o proprio 140: pular deixava a tela preta.
  void set_copy140_skip_allowed(bool e) { copy140_skip_allowed_ = e; }
  bool copy140_skip_allowed() const { return copy140_skip_allowed_; }
  void set_sprite_direct_enabled(bool enabled) { sprite_direct_enabled_ = enabled; }
  void set_sprite_const_fill_enabled(bool enabled) { sprite_const_fill_enabled_ = enabled; }
  void set_tri_generic_span_enabled(bool enabled) { tri_generic_span_enabled_ = enabled; }
  void set_tri_sat_reject_enabled(bool enabled) { tri_sat_reject_enabled_ = enabled; }
  // Passo2 tiers GPU por risco (gpu_classifier.hpp). Todas as
  // flags default OFF; ligar sem sink = fallback CPU contado
  // (nunca silencioso). Desligar/trocar sink com batch pendente
  // materializa antes. T1 gs_gpu_opaque_tri, T2 gs_gpu_sprite,
  // T3 gs_gpu_texblend_tri.
  void set_gpu_tier_enabled(int tier, bool enabled) {
    if (tier < 1 || tier >= kGpuTierCount) return;
    if (!enabled) flush_gpu_batch(GpuFlushReason::FlagOff);
    gpu_tier_enabled_[tier] = enabled;
  }
  bool gpu_tier_enabled(int tier) const {
    return tier >= 1 && tier < kGpuTierCount && gpu_tier_enabled_[tier];
  }
  bool gpu_any_tier_enabled() const {
    return gpu_tier_enabled_[1] || gpu_tier_enabled_[2] ||
           gpu_tier_enabled_[3];
  }
  void set_gpu_opaque_tri_enabled(bool enabled) {
    set_gpu_tier_enabled(1, enabled);
  }
  bool gpu_opaque_tri_enabled() const { return gpu_tier_enabled_[1]; }
  void set_gpu_sprite_enabled(bool enabled) {
    set_gpu_tier_enabled(2, enabled);
  }
  bool gpu_sprite_enabled() const { return gpu_tier_enabled_[2]; }
  void set_gpu_texblend_tri_enabled(bool enabled) {
    set_gpu_tier_enabled(3, enabled);
  }
  bool gpu_texblend_tri_enabled() const { return gpu_tier_enabled_[3]; }
  void set_gpu_draw_sink(GpuDrawSink* sink) {
    flush_gpu_batch(GpuFlushReason::FlagOff);
    gpu_sink_ = sink;
  }
  bool gpu_sink_present() const { return gpu_sink_ != nullptr; }
  GpuDrawSink* gpu_sink() const { return gpu_sink_; }
  bool pending_copy_valid() const { return pending_valid_; }
  // Survey marco2 ligado por padrao (coleta p/ ranking); desligar
  // apos decidir familia. Com survey off e flag GPU off, classify
  // nem roda (custo zero); com flag on, classifica sem contar.
  void set_gpu_survey_enabled(bool e) { gpu_survey_enabled_ = e; }
  bool gpu_survey_enabled() const { return gpu_survey_enabled_; }
  void flush_gpu_batch(GpuFlushReason reason);  // barreira de ordem
  // Flush com paginas tocadas pela prim CPU/xfer seguinte:
  // sink residente pula materialize se disjunto do epoch.
  void flush_gpu_batch_touch(
      GpuFlushReason reason,
      const std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
    if (gpu_sink_) gpu_sink_->set_barrier_touch(ranges);
    flush_gpu_batch(reason);
  }
  void flush_gpu_batch_touch2(
      GpuFlushReason reason,
      const std::vector<std::pair<uint32_t, uint32_t>>& write_ranges,
      const std::vector<std::pair<uint32_t, uint32_t>>& read_ranges) {
    if (gpu_sink_)
      gpu_sink_->set_barrier_touch2(write_ranges, read_ranges);
    flush_gpu_batch(reason);
  }
  // rt16: touch com escritas exatas por plano (subtract valid
  // por retangulo no sink; ranges seguem p/ materialize/memo).
  void flush_gpu_batch_touch3(
      GpuFlushReason reason,
      const std::vector<std::pair<uint32_t, uint32_t>>& write_ranges,
      const std::vector<std::pair<uint32_t, uint32_t>>& read_ranges,
      const std::vector<GpuWriteRect>& write_rects) {
    if (gpu_sink_)
      gpu_sink_->set_barrier_touch3(write_ranges, read_ranges,
                                    write_rects);
    flush_gpu_batch(reason);
  }
  // rt68 A/B: touch com leitura exata + classe da escrita.
  void flush_gpu_batch_touch4(
      GpuFlushReason reason,
      const std::vector<std::pair<uint32_t, uint32_t>>& write_ranges,
      const std::vector<std::pair<uint32_t, uint32_t>>& read_ranges,
      const std::vector<GpuWriteRect>& write_rects,
      const std::vector<GpuWriteRect>& read_rects,
      GpuRt68WriteKind kind, bool write_exact,
      bool read_rects_complete) {
    if (gpu_sink_)
      gpu_sink_->set_barrier_touch4(
          write_ranges, read_ranges, write_rects, read_rects,
          kind, write_exact, read_rects_complete);
    flush_gpu_batch(reason);
  }
  // Paginas [lo,hi) de um retangulo (x,y,w,h) num buffer psm/bw
  // (base em paginas). Geometria por PSM (B3: y>>5 p/ todo PSM
  // errava CT16/Z16 e o dsay do xfer sumia do range).
  // rt11: base em BLOCOS de 64 palavras (fbp/zbp em paginas =
  // *32; tbp0/dbp/sbp ja sao blocos). Base%32!=0 comeca no meio
  // da pagina e vaza p/ a seguinte: intervalo pelo endereco de
  // palavra real (pode passar de 512; sink parte no wrap).
  static std::pair<uint32_t, uint32_t> rect_pages(
      uint32_t base_blocks, uint32_t bw, uint32_t psm, int32_t x,
      int32_t y, int32_t w, int32_t h) {
    uint32_t page_w = 64, page_h = 32, stride = std::max(1u, bw);
    if (psm == sw::PSMT8) { page_w = 128; page_h = 64; stride = std::max(1u, bw >> 1); }
    else if (psm == sw::PSMT4) { page_w = 128; page_h = 128; stride = std::max(1u, bw >> 1); }
    else if (psm == sw::PSMCT16 || psm == sw::PSMCT16S ||
             psm == sw::PSMZ16 || psm == sw::PSMZ16S) page_h = 64;
    const int32_t x0 = std::max(0, x), y0 = std::max(0, y);
    const int32_t x1 = std::max(x0 + 1, x + w);
    const int32_t y1 = std::max(y0 + 1, y + h);
    const uint32_t base_word = base_blocks * 64u;
    const uint32_t first_cell =
        uint32_t(y0) / page_h * stride + uint32_t(x0) / page_w;
    const uint32_t last_cell =
        uint32_t(y1 - 1) / page_h * stride +
        uint32_t(x1 - 1) / page_w;
    return {(base_word + first_cell * 2048u) / 2048u,
            (base_word + (last_cell + 1u) * 2048u + 2047u) / 2048u};
  }
  // rt13: ranges EXATOS por linha de pagina. rect_pages linear
  // incluia os gaps de stride (fbw=10, bbox estreito: intervalo
  // ~5x as paginas reais) -- touch do rt12c materializava/
  // subtraia pagina que o prim nem tocava (log tbb2:
  // refuse_mat 1642 vs 77, subpx 248M vs 25M, p95 250 vs 100
  // mesmo com clock maior). Mesmo erro de gap que a rt9 tirou
  // do materialize, reintroduzido pelo touch.
  static void rect_page_ranges(
      uint32_t base_blocks, uint32_t bw, uint32_t psm, int32_t x,
      int32_t y, int32_t w, int32_t h,
      std::vector<std::pair<uint32_t, uint32_t>>& out) {
    uint32_t page_w = 64, page_h = 32, stride = std::max(1u, bw);
    if (psm == sw::PSMT8) { page_w = 128; page_h = 64; stride = std::max(1u, bw >> 1); }
    else if (psm == sw::PSMT4) { page_w = 128; page_h = 128; stride = std::max(1u, bw >> 1); }
    else if (psm == sw::PSMCT16 || psm == sw::PSMCT16S ||
             psm == sw::PSMZ16 || psm == sw::PSMZ16S) page_h = 64;
    const int32_t x0 = std::max(0, x), y0 = std::max(0, y);
    const int32_t x1 = std::max(x0 + 1, x + w);
    const int32_t y1 = std::max(y0 + 1, y + h);
    const uint32_t base_word = base_blocks * 64u;
    const uint32_t cx0 = uint32_t(x0) / page_w;
    const uint32_t cx1 = uint32_t(x1 - 1) / page_w;
    for (uint32_t ry = uint32_t(y0) / page_h;
         ry <= uint32_t(y1 - 1) / page_h; ++ry) {
      const uint32_t c0 = ry * stride + cx0;
      const uint32_t c1 = ry * stride + cx1;
      out.push_back({(base_word + c0 * 2048u) / 2048u,
                     (base_word + (c1 + 1u) * 2048u + 2047u) / 2048u});
    }
  }
  // Prim CPU: touch so importa com batch pendente ou epoch dirty;
  // sem isso nao calcula nem aloca (rt5 alocava vector por prim
  // CPU no caminho quente -- fps caiu no log 5dyj).
  void flush_gpu_batch_cpu_prim(int nv) {
    if (gpu_sink_ &&
        (!gpu_batch_.empty() || gpu_sink_->resident_dirty() ||
         gpu_sink_->resident_valid())) {
      std::vector<std::pair<uint32_t, uint32_t>> wr, rd;
      std::vector<GpuWriteRect> rects, read_rects;
      GpuRt68WriteKind kind = GpuRt68WriteKind::Unknown;
      bool write_exact = false, read_complete = true;
      cpu_prim_touch(nv, wr, rd, rects, read_rects, kind,
                     write_exact, read_complete);
      gpu_sink_->set_barrier_touch4(wr, rd, rects, read_rects,
                                    kind, write_exact,
                                    read_complete);
    }
    flush_gpu_batch(GpuFlushReason::CpuPrim);
  }
  void cpu_prim_touch(
      int nv, std::vector<std::pair<uint32_t, uint32_t>>& write_out,
      std::vector<std::pair<uint32_t, uint32_t>>& read_out,
      std::vector<GpuWriteRect>& rects_out,
      std::vector<GpuWriteRect>& read_rects_out,
      GpuRt68WriteKind& kind_out, bool& write_exact_out,
      bool& read_complete_out) {
    kind_out = GpuRt68WriteKind::Unknown;
    write_exact_out = false;
    read_complete_out = true;
    const int c = ctx();
    int32_t bx0, by0, bx1, by1;
    prim_bbox_px(nv, &bx0, &by0, &bx1, &by1);
    const uint32_t fbw = std::max<uint32_t>(1, fbw_[c]);
    // rt15 touch exato por plano: FB+Z incondicional em write
    // subtraia valid de cor E depth a cada prim CPU (dn1d
    // subpx ~110% do frame/present, ciclo seed->mat->subtract).
    // Z so escreve sem zmsk; Z so le com zte e ztst!=ALWAYS;
    // FB so nao escreve com fbmsk total; FB le com blend/pabe/
    // fbmsk parcial/atest fail que preserva dst. Duvida mantem.
    const AlphaTestConfig at = decode_alpha_test(test_[c]);
    const bool abe = ((prim_ >> 6) & 1u) != 0;
    // rt16: bbox ja e bbox n scissor (prim_bbox_px clipa).
    const GpuRect bbox{bx0, by0, bx1, by1};
    if (fbmsk_[c] != 0xFFFFFFFFu) {
      rect_page_ranges(fbp_[c] * 32u, fbw, psm_[c], bx0, by0,
                       bx1 - bx0, by1 - by0, write_out);
      if (!bbox.empty())
        rects_out.push_back(GpuWriteRect{fbp_[c], fbw, psm_[c],
                                         bbox});
    }
    const bool dst_read_color = abe || pabe_ ||
        fbmsk_[c] != 0 ||
        (at.enabled && at.fail_action != AlphaFailAction::Keep);
    if (dst_read_color) {
      rect_page_ranges(fbp_[c] * 32u, fbw, psm_[c], bx0, by0,
                       bx1 - bx0, by1 - by0, read_out);
      if (!bbox.empty())
        read_rects_out.push_back(
            GpuWriteRect{fbp_[c], fbw, psm_[c], bbox});
    }
    if (!zmsk_[c]) {
      rect_page_ranges(zbp_[c] * 32u, fbw, zpsm_[c], bx0, by0,
                       bx1 - bx0, by1 - by0, write_out);
      if (!bbox.empty())
        rects_out.push_back(GpuWriteRect{zbp_[c], fbw, zpsm_[c],
                                         bbox});
    }
    const bool dst_read_depth = zte_[c] && ztst_[c] != 1u;
    if (dst_read_depth) {
      rect_page_ranges(zbp_[c] * 32u, fbw, zpsm_[c], bx0, by0,
                       bx1 - bx0, by1 - by0, read_out);
      if (!bbox.empty())
        read_rects_out.push_back(
            GpuWriteRect{zbp_[c], fbw, zpsm_[c], bbox});
    }
    // rt68 A: sprite (tipo6) retangular; sem TME = const-fill.
    // Exato so sem leitura/rejeicao do dst (blend/pabe/fbmsk/
    // atest/ztest) e com rect de escrita; triangulo nunca.
    {
      const uint32_t ptype = prim_ & 7u;
      const bool tme = ((prim_ >> 4) & 1u) != 0;
      if (ptype == 6u)
        kind_out = tme ? GpuRt68WriteKind::SpriteRect
                       : GpuRt68WriteKind::ConstFillRect;
      else if (ptype == 3u || ptype == 4u || ptype == 5u)
        kind_out = GpuRt68WriteKind::TriangleBbox;
      write_exact_out =
          ptype == 6u && nv == 2 && !dst_read_color &&
          !dst_read_depth && !at.enabled &&
          !rects_out.empty() && !bbox.empty();
    }
    if ((prim_ >> 4) & 1u) {  // footprint amostrado (leitura)
      int u_lo = vq_[0].u16 >> 16, u_hi = u_lo;
      int v_lo = vq_[0].v16 >> 16, v_hi = v_lo;
      for (int i = 1; i < nv; ++i) {
        u_lo = std::min(u_lo, vq_[i].u16 >> 16);
        u_hi = std::max(u_hi, vq_[i].u16 >> 16);
        v_lo = std::min(v_lo, vq_[i].v16 >> 16);
        v_hi = std::max(v_hi, vq_[i].v16 >> 16);
      }
      int su_lo, su_hi, sv_lo, sv_hi;
      sampled_interval(u_lo, u_hi + 1, int(clamp_[c] & 3u),
                       int((clamp_[c] >> 4) & 0x3FFu),
                       int((clamp_[c] >> 14) & 0x3FFu),
                       int(tex0_[c].width()), su_lo, su_hi);
      sampled_interval(v_lo, v_hi + 1, int((clamp_[c] >> 2) & 3u),
                       int((clamp_[c] >> 24) & 0x3FFu),
                       int((clamp_[c] >> 34) & 0x3FFu),
                       int(tex0_[c].height()), sv_lo, sv_hi);
      rect_page_ranges(
          tex0_[c].tbp0, std::max<uint16_t>(1, tex0_[c].tbw),
          tex0_[c].psm, su_lo, sv_lo, su_hi - su_lo, sv_hi - sv_lo,
          read_out);
      // rt68 B: rect de leitura exato so com tbp alinhado a
      // pagina; desalinhado = leitura incompleta (pagina).
      if ((tex0_[c].tbp0 & 31u) == 0 && su_hi > su_lo &&
          sv_hi > sv_lo)
        read_rects_out.push_back(GpuWriteRect{
            uint32_t(tex0_[c].tbp0 / 32u),
            std::max<uint16_t>(1, tex0_[c].tbw), tex0_[c].psm,
            GpuRect{su_lo, sv_lo, su_hi, sv_hi}});
      else
        read_complete_out = false;
    }
  }
  void set_pal_slots(int n) { pal_slots_ = n < 1 ? 1 : n > 64 ? 64 : n; }
  bool sprite_fast_enabled() const { return sprite_fast_enabled_; }

  static uint64_t now_us() {
    return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
  }
  void feed(const uint64_t* qw, size_t nqw) { feed_impl<false>(qw, nqw); }
  // RawGif direto (fila 8/8): bytes da fila GS sem copia p/ batch nem
  // realinhamento (payload da fila e desalinhado, header 5B). Loads
  // via memcpy (compilador emite load desalinhado no A57); IMAGE bulk
  // vai p/ push_span_bytes. Semantica identica a feed().
  void feed_bytes(const uint8_t* bytes, size_t nqw) {
    feed_impl<true>(bytes, nqw);
  }
 private:
  template<bool BYTES, typename Src>
  void feed_impl(const Src* src, size_t nqw) {
    const uint64_t t0 = now_us();
    // keep_hot so em BandPool::run (fila 8/8): feed/run_bands em
    // cascata pagavam steady_clock::now() redundante por job.
    size_t i = 0;
    while (i < nqw) {
      // Bulk IMAGE (22/12): ~380k qw/present no combate eram 1 chamada
      // + switch + stats por qword. Segmento inteiro vai p/ push_span;
      // semantica igual (tag IMAGE nao cancela transferencia, ver
      // comentario antigo: TRXREG vale ate entregar todos os pixels).
      if (in_pkt_ && flg_ >= 2) {
        size_t take = std::min<size_t>(loops_left_, nqw - i);
        const uint64_t ti = now_us();
        if (tx_active_ && !tx_discard_) {
          flush_pending_copy();  // upload pode escrever fonte/destino da copia diferida
          ++work_seq_;  // dados IMAGE escrevem VRAM (dedup)
          if constexpr (BYTES)
            xfer_host_.push_span_bytes(src + 16 * i, take);
          else
            xfer_host_.push_span(src + 2 * i, take);
          if (!xfer_host_.active()) tx_active_ = false;
          st_.xfer_band_px = xfer_host_.banded_px();
        } else if (!tx_discard_) {
          st_.stray_image_qwords += take;
        }
        st_.t_image_us += now_us() - ti;
        st_.qwords += take;
        loops_left_ -= uint32_t(take);
        if (loops_left_ == 0) in_pkt_ = false;
        i += take;
        continue;
      }
      ++st_.qwords;
      uint64_t lo, hi;
      if constexpr (BYTES) {
        std::memcpy(&lo, src + 16 * i, 8);
        std::memcpy(&hi, src + 16 * i + 8, 8);
      } else {
        lo = src[2 * i]; hi = src[2 * i + 1];
      }
      ++i;
      if (!in_pkt_) {
        parse_tag(lo, hi);
        continue;
      }
      switch (flg_) {
        case 0:
          packed(lo, hi);
          if (++reg_idx_ == nreg_) {
            reg_idx_ = 0;
            if (--loops_left_ == 0) in_pkt_ = false;
          }
          break;
        case 1:
          reglist_one(lo);
          if (in_pkt_ && regs_left_ > 0) reglist_one(hi);
          break;
        default:
          break;  // IMAGE tratado no bulk acima
      }
    }
    st_.t_feed_us += now_us() - t0;
  }
 public:
  const GsStats& stats() const { return st_; }
  void flush_pending_copy();  // Present/scanout: materializa copia diferida
  // Bandas p/ trabalho fora do feed (scanout do Present, fila 8/8):
  // mesmo pool, sem ack, chamadora claimo bandas. Nao chamar de
  // dentro de uma banda (anti-nesting degrada p/ serial).
  void run_bands(int nbands, BandPool::Fn fn, void* ctx) {
    bands_.run(nbands, fn, ctx);  // run() renova o prazo quente
  }
  void reset_stats() { flush_gpu_batch(GpuFlushReason::Materialize); flush_pending_copy(); st_ = GsStats{}; xfer_host_.reset_banded(); dedup_valid_ = false; ++work_seq_; }
  void invalidate_dedup() { dedup_valid_ = false; ++work_seq_; }
  void clear_traces() { st_.pix_trace_n = 0; st_.big_trace_n = 0; }
  const Clut& clut(int c = 0) const { return clut_[c & 1]; }
  const Texa& texa() const { return texa_; }
  // Correcao mecanica (rev B Gemini): backend usa estes acessores, nao existiam.
  uint32_t active_fbp(int c = 0) const { return fbp_[c & 1]; }
  uint32_t active_fbw(int c = 0) const { return std::max<uint32_t>(1u, fbw_[c & 1]); }
  uint32_t active_psm(int c = 0) const { return psm_[c & 1]; }
  uint32_t active_zpsm(int c = 0) const { return zpsm_[c & 1]; }
  uint32_t active_zbp(int c = 0) const { return zbp_[c & 1]; }
  bool active_zte(int c = 0) const { return zte_[c & 1]; }
  bool active_zmsk(int c = 0) const { return zmsk_[c & 1]; }
  uint64_t tex0_raw(int c = 0) const { return tex0_raw_[c & 1]; }
  const Tex0& tex0(int c=0) const { return tex0_[c&1]; }
  bool clut_loaded(int c=0) const { return clut_loaded_[c&1]; }
  uint32_t clut_nz(int c=0) const { uint32_t n=0; for(uint32_t e:clut_[c&1].e) if(e&0xFFFFFFu)++n; return n; }

 private:
  void parse_tag(uint64_t lo, uint64_t hi) {
    ++st_.gif_tags;
    if (((lo >> 15) & 1u) != 0) ++st_.eop_tags;
    const uint32_t nloop = static_cast<uint32_t>(lo & 0x7FFFu);
    const bool pre = ((lo >> 46) & 1u) != 0;
    const uint32_t prim = static_cast<uint32_t>((lo >> 47) & 0x7FFu);
    flg_ = static_cast<uint32_t>((lo >> 58) & 3u);
    nreg_ = static_cast<uint32_t>((lo >> 60) & 0xFu);
    if (nreg_ == 0) nreg_ = 16;
    desc_ = hi;
    reg_idx_ = 0;
    loops_left_ = nloop;
    regs_left_ = static_cast<uint64_t>(nloop) * nreg_;
    if (pre) write_reg(R_PRIM, prim);
    in_pkt_ = (nloop != 0);
  }

  uint32_t desc_at(uint32_t i) const {
    return static_cast<uint32_t>((desc_ >> (4 * i)) & 0xFu);
  }

  // CLUT (HUD branco 22/12, eden-hud3 clutforce=162516/16047):
  // no GS o buffer CLUT so carrega em escrita TEX0/TEX2 com CLD
  // permitindo (0/6/7 nunca; 4/5 so se cbp!=CBP0/CBP1). TEXFLUSH
  // invalida cache de textura, NAO recarrega CLUT; e draw nao
  // recarrega: force reload no draw/TEXFLUSH lia VRAM do cbp ja
  // reusada por outra textura e a barra do HUD virava branca.
  // Epoch so chaveia o cache de load (ckey): qualquer escrita em
  // VRAM (prim/xfer/TEXA) bumpa, entao reescrever TEX0 cld=1 apos
  // upload de paleta nova no mesmo cbp recarrega (letras NAME
  // ENTRY), sem lista de cbp conhecidos (16 slots evictavam).
  // Geracao de CONTEUDO chaveia a paleta modulada/dedup.
  void bump_clut_epoch() { ++clut_epoch_; }
  // Meta frame<100ms (Victor 22/12): paleta modulada 8 slots/ctx.
  // Single-slot rebuildava 512 apply_tfx a cada alternancia de cor
  // entre tri flat e sprite (milhares de prims/present no combate).
  uint32_t* get_pal(int c, Rgba8 vc) {
    // Acerto quente exato (fila 8/8): ~6,9k prim/present pedem
    // paleta; a sequencia com mesmo TEX0/cor so comparava depois de
    // 4 mult 64-bit de hash. Campos crus = todos os insumos da
    // chave abaixo (TEX2 troca cbp/psm sem tex0_raw, por isso os
    // campos atuais entram); acerto devolve o mesmo slot.
    const uint32_t fields = uint32_t(tex0_[c].cbp) |
        (uint32_t(tex0_[c].cpsm) << 14) | (uint32_t(tex0_[c].csa) << 18) |
        (uint32_t(tex0_[c].psm) << 23) | (uint32_t(tex0_[c].tfx) << 29) |
        (tex0_[c].tcc ? 1u << 31 : 0u);
    PalFast& pf = pal_fast_[c];
    if (pf.valid && pf.tex0_raw == tex0_raw_[c] && pf.fields == fields &&
        pf.gen == clut_content_gen_[c] && pf.vc == pack(vc))
      return pal_cache_[c][pf.slot];
    uint64_t key = tex0_raw_[c] + 0x9E3779B97F4A7C15ull;
    // TEX2 troca cbp/psm sem atualizar tex0_raw_: chave com estado atual
    key ^= (uint64_t(tex0_[c].cbp) | (uint64_t(tex0_[c].cpsm)<<14) |
            (uint64_t(tex0_[c].csa)<<18) | (uint64_t(tex0_[c].psm)<<23) |
            (uint64_t(tex0_[c].tfx)<<29) | (uint64_t(tex0_[c].tcc)<<31))
           * 0xBF58476D1CE4E5B9ull;
    key ^= clut_content_gen_[c] * 0xBF58476D1CE4E5B9ull;
    key ^= uint64_t(pack(vc)) * 0x94D049BB133111EBull;
    key ^= key >> 29; key *= 0xBF58476D1CE4E5B9ull; key ^= key >> 32;
    auto remember = [&](int slot) {
      pf = PalFast{tex0_raw_[c], clut_content_gen_[c], fields, pack(vc),
                   slot, true};
      return pal_cache_[c][slot];
    };
    // Slot quente primeiro (fila 8/8): sequencia de prims com a
    // mesma cor/paleta e o caso comum; loop so na troca. 64 slots
    // (p95 23/12, log 3vng pal_rebuilds 118-179/present c/ 8 slots
    // thrashando): rebuild = 512 apply_tfx; bench host sprite
    // 24 cores rotativas rebuild 700->24, -1,9ms, CRC identico;
    // 160 cores segue thrash sem custo extra da busca.
    if (pal_key_[c][pal_last_[c]] == key) return remember(pal_last_[c]);
    for (int i = 0; i < pal_slots_; ++i)
      if (pal_key_[c][i] == key) { pal_last_[c] = i; return remember(i); }
    ++st_.pal_rebuilds;
    const int slot = (pal_last_[c] + 1) % pal_slots_;
    pal_last_[c] = slot; pal_key_[c][slot] = key;
    uint32_t* pal = pal_cache_[c][slot];
    for (int i = 0; i < 512; ++i)
      pal[i] = apply_tfx(clut_[c].e[i], vc, tex0_[c].tfx, tex0_[c].tcc);
    return remember(slot);
  }
  void load_clut_for_context(int c) {
    const Tex0& t = tex0_[c];
    const bool is8bit = (t.psm == sw::PSMT8 || t.psm == sw::PSMT8H);
    const bool is4bit = (t.psm == sw::PSMT4 || t.psm == sw::PSMT4HL || t.psm == sw::PSMT4HH);
    if (!is8bit && !is4bit) { clut_loaded_[c] = true; return; }
    // CLD GS: 0/6/7 nao carrega (buffer e a autoridade); 1 carrega;
    // 2/3 carrega+copia CBP->CBP0/CBP1; 4/5 so carrega se
    // cbp!=CBP0/CBP1 (e copia). Sem excecao p/ TEXFLUSH/epoch.
    if (t.cld == 0 || t.cld >= 6) return;
    if ((t.cld == 4 && t.cbp == cbp_slot_[0]) ||
        (t.cld == 5 && t.cbp == cbp_slot_[1])) return;
    // Cache: TEX0 reescrito sem escrita VRAM entre nao recarrega
    // 256 entradas. cld entra na chave: hit com cld=1 pulava a
    // copia CBP->CBP0 do cld=2 seguinte (slot velho).
    const uint64_t ckey = uint64_t(t.cbp) | (uint64_t(t.cpsm) << 14) |
        (uint64_t(t.csa) << 20) | (uint64_t(t.psm) << 25) |
        (uint64_t(t.cld) << 31) |
        (clut_epoch_ * 0x9E3779B97F4A7C15ull);
    if (clut_loaded_[c] && clut_key_[c] == ckey) return;
    if (t.csm) {
      clut_[c].csm2 = true;
      clut_loaded_[c] = false;
      ++st_.clut_unsupported;
      st_.unsupported_mask |= U_TME;
      return;
    }
    clut_[c].csm2 = false;
    bool clut_changed = false;
    const bool ok = clut_load_csm1(clut_[c], vram_.data(), t.cbp, t.cpsm, t.csa, is8bit, texa_, &clut_changed);
    if (ok && clut_changed) ++clut_content_gen_[c];
    clut_loaded_[c] = ok;
    if (ok) {
      if (t.cld == 2 || t.cld == 4) cbp_slot_[0] = t.cbp;
      if (t.cld == 3 || t.cld == 5) cbp_slot_[1] = t.cbp;
      clut_key_[c] = ckey;
      ++st_.clut_loads;
    } else {
      ++st_.clut_unsupported;
      st_.unsupported_mask |= U_TME;
    }
  }

  void write_reg(uint8_t a, uint64_t v) {
    // CLUT load le VRAM: se o cbp cai no destino da copia diferida,
    // materializa antes (registrador comum NAO flush: a sequencia
    // copia->setup->copia que sobrescreve e o alvo do diferimento).
    if ((a == R_TEX0_1 || a == R_TEX0_2 ||
                                a == R_TEX2_1 || a == R_TEX2_2)) {
      // CLUT load le VRAM: so materializa batch se o cbp cruza FB/Z
      // do batch; TEX0 comum entre tris nao quebra o batching.
      const uint32_t psm_n = uint32_t((v >> 20) & 0x3F);
      const uint32_t cbp_n = uint32_t((v >> 37) & 0x3FFF) / 32u;
      const uint32_t cld_n = uint32_t((v >> 61) & 7);
      const bool indexed_n = psm_n == sw::PSMT8 || psm_n == sw::PSMT8H ||
          psm_n == sw::PSMT4 || psm_n == sw::PSMT4HL || psm_n == sw::PSMT4HH;
      // CLUT desalinhado cruza pagina (B3): 256 entradas CT32 a
      // partir de cbp blocos podem passar da pagina do cbp.
      const uint32_t cbp_hi = cbp_n + 2u;
      if (indexed_n && cld_n >= 1 && cld_n <= 5) {
        // rt14: overlap EXATO. A faixa inteira do FB/Z (160
        // paginas) disparava materialize_all ~12x/present no
        // ssnl mesmo com cbp longe do que o batch escreveu.
        // Batch pendente: paginas exatas do bbox FB+Z. Ja
        // submetido: resident_overlaps (dirty exato). Sem
        // overlap, a VRAM no cbp ja e a autoridade e o load
        // le a paleta certa sem flush.
        bool batch_hit = false;
        if (!gpu_batch_.empty()) {
          std::vector<std::pair<uint32_t, uint32_t>> ranges;
          const int32_t bw = gpu_batch_.bx1 - gpu_batch_.bx0;
          const int32_t bh = gpu_batch_.by1 - gpu_batch_.by0;
          rect_page_ranges(gpu_batch_.st.fbp * 32u,
                           std::max<uint32_t>(1, gpu_batch_.st.fbw),
                           gpu_batch_.st.frame_psm, gpu_batch_.bx0,
                           gpu_batch_.by0, bw, bh, ranges);
          rect_page_ranges(gpu_batch_.st.zbp * 32u,
                           std::max<uint32_t>(1, gpu_batch_.st.fbw),
                           gpu_batch_.st.zpsm, gpu_batch_.bx0,
                           gpu_batch_.by0, bw, bh, ranges);
          batch_hit =
              gpu_page_ranges_overlap(ranges, cbp_n, cbp_hi);
        }
        const bool resident_hit =
            gpu_sink_ && gpu_sink_->resident_dirty() &&
            gpu_sink_->resident_overlaps(cbp_n, cbp_hi);
        if (batch_hit || resident_hit) {
          ++st_.gpu_clut_mat_flush;
          // Touch de leitura: sink materializa SO os dirty
          // rects que cruzam o cbp (parcial), nao os 2 epochs
          // inteiros. Batch recusado cai no refuse_fine com o
          // mesmo touch fundido (rt12c).
          if (gpu_sink_)
            gpu_sink_->set_barrier_touch2(
                {}, {{cbp_n, cbp_hi}});
          flush_gpu_batch(GpuFlushReason::Materialize);
        } else {
          ++st_.gpu_clut_mat_skip;
        }
      }
    }
    if (pending_valid_ && (a == R_TEX0_1 || a == R_TEX0_2 ||
                           a == R_TEX2_1 || a == R_TEX2_2)) {
      const uint32_t psm_n = (a == R_TEX0_1 || a == R_TEX0_2)
          ? uint32_t((v >> 20) & 0x3F) : uint32_t((v >> 20) & 0x3F);
      const uint32_t cbp_n = uint32_t((v >> 37) & 0x3FFF);
      const uint32_t cld_n = uint32_t((v >> 61) & 7);
      const bool indexed_n = psm_n == sw::PSMT8 || psm_n == sw::PSMT8H ||
          psm_n == sw::PSMT4 || psm_n == sw::PSMT4HL || psm_n == sw::PSMT4HH;
      if (indexed_n && cld_n >= 1 && cld_n <= 5 &&
          cbp_n / 32u >= pend_fbp_ && cbp_n / 32u < pend_dst_end_)
        flush_pending_copy();
    }
    switch (a) {
      case R_PRIM:
        prim_ = static_cast<uint32_t>(v & 0x7FFu);
        vn_ = 0;
        break;
      case R_ST:
        st_s_ = static_cast<uint32_t>(v);
        st_t_ = static_cast<uint32_t>(v >> 32);
        break;
      case R_UV:
        uv_u_ = static_cast<uint16_t>(v & 0x3FFFu);
        uv_v_ = static_cast<uint16_t>((v >> 16) & 0x3FFFu);
        break;
      case R_FBA_1:
      case R_FBA_2:
        fba_[a - R_FBA_1] = (v & 1u) != 0;  // so p/ classifier recusar
        break;
      case R_SCANMSK:
        scanmsk_ = static_cast<uint32_t>(v & 3u);
        break;
      case R_DTHE:
        dthe_ = (v & 1u) != 0;
        break;
      case R_FOG:
        // So p/ survey/plano GPU: CPU desenha FGE sem fog hoje.
        fog_f_ = static_cast<uint8_t>(v & 0xFFu);
        break;
      case R_FOGCOL:
        fogcol_ = static_cast<uint32_t>(v & 0xFFFFFFu);
        break;
      case R_TEX1_1:
      case R_TEX1_2:
        // So p/ survey/plano GPU: CPU amostra nearest sem mip.
        tex1_[a - R_TEX1_1] = v;
        break;
      case R_TEX0_1:
      case R_TEX0_2: {
        const int c = a - R_TEX0_1;
        tex0_raw_[c] = v;
        tex0_[c] = Tex0::decode(v);
        st_.last_tex_psm = tex0_[c].psm;
        tex_valid_[c] = true;
        load_clut_for_context(c);
        break;
      }
      case R_CLAMP_1:
      case R_CLAMP_2:
        clamp_[a - R_CLAMP_1] = v;
        break;
      case R_TEX2_1:
      case R_TEX2_2: {
        // TEX2: so PSM/CBP/CPSM/CSM/CSA/CLD (troca de paleta sem
        // reescrever TEX0 inteiro). Antes ignorado: paleta velha.
        const int c = a - R_TEX2_1;
        tex0_[c].psm = (v >> 20) & 0x3F;
        tex0_[c].cbp = (v >> 37) & 0x3FFF;
        tex0_[c].cpsm = (v >> 51) & 15;
        tex0_[c].csm = (v >> 55) & 1;
        tex0_[c].csa = (v >> 56) & 31;
        tex0_[c].cld = (v >> 61) & 7;
        tex_valid_[c] = true;
        load_clut_for_context(c);
        break;
      }
      case R_TEXCLUT:
        ++st_.texclut_writes; st_.texclut_last = v;
        break;
      case R_TEXA:
        texa_ = Texa::decode(v);
        ++clut_epoch_;  // expand16/24 da CLUT CT16 e assado com TEXA
        break;
      case R_TEXFLUSH:
        // Invalida cache de textura do GS; nao recarrega CLUT
        // (buffer so muda em TEX0/TEX2 com CLD). clutforce no log
        // tem que ficar 0.
        break;
      case R_RGBAQ:
        col_ = Rgba8{static_cast<uint8_t>(v), static_cast<uint8_t>(v >> 8),
                     static_cast<uint8_t>(v >> 16), static_cast<uint8_t>(v >> 24)};
        col_q_ = static_cast<uint32_t>(v >> 32);
        break;
      case R_XYZ2:
      case R_XYZ3:
        vertex(static_cast<uint32_t>(v & 0xFFFFu),
               static_cast<uint32_t>((v >> 16) & 0xFFFFu),
               static_cast<uint32_t>(v >> 32), a == R_XYZ3);
        break;
      case R_XYZF2:
      case R_XYZF3:
        vertex(static_cast<uint32_t>(v & 0xFFFFu),
               static_cast<uint32_t>((v >> 16) & 0xFFFFu),
               static_cast<uint32_t>((v >> 32) & 0xFFFFFFu), a == R_XYZF3,
               static_cast<uint8_t>(v >> 56));  // F do XYZF (survey/plano)
        break;
      case R_FRAME_1:
      case R_FRAME_2: {
        const int c = a - R_FRAME_1;
        fbp_[c] = static_cast<uint32_t>(v & 0x1FFu);
        fbw_[c] = static_cast<uint32_t>((v >> 16) & 0x3Fu);
        psm_[c] = static_cast<uint32_t>((v >> 24) & 0x3Fu);
        st_.last_frame_psm = psm_[c];
        fbmsk_[c] = static_cast<uint32_t>(v >> 32);
        break;
      }
      case R_XYOFFSET_1:
      case R_XYOFFSET_2: {
        const int c = a - R_XYOFFSET_1;
        ofx_[c] = static_cast<int32_t>(v & 0xFFFFu);
        ofy_[c] = static_cast<int32_t>((v >> 32) & 0xFFFFu);
        break;
      }
      case R_SCISSOR_1:
      case R_SCISSOR_2: {
        const int c = a - R_SCISSOR_1;
        sx0_[c] = static_cast<int32_t>(v & 0x7FFu);
        sx1_[c] = static_cast<int32_t>((v >> 16) & 0x7FFu);
        sy0_[c] = static_cast<int32_t>((v >> 32) & 0x7FFu);
        sy1_[c] = static_cast<int32_t>((v >> 48) & 0x7FFu);
        break;
      }
      case R_ALPHA_1:
      case R_ALPHA_2:
        alpha_[a - R_ALPHA_1] = v;
        break;
      case R_PABE:
        pabe_ = (v & 1u) != 0;
        break;
      case R_COLCLAMP:
        colclamp_ = (v & 1u) != 0;
        break;
      case R_TEST_1:
      case R_TEST_2: {
        const int c = a - R_TEST_1;
        test_[c] = v;
        zte_[c] = ((v >> 16) & 1u) != 0;
        ztst_[c] = static_cast<uint8_t>((v >> 17) & 3u);
        break;
      }
      case R_ZBUF_1:
      case R_ZBUF_2: {
        const int c = a - R_ZBUF_1;
        zbp_[c] = static_cast<uint32_t>(v & 0x1FFu);
        // ZBUF.PSM = nibble baixo do PSM Z completo (ver zplane.hpp).
        zpsm_[c] = decode_zbuf_psm(static_cast<uint32_t>((v >> 24) & 0xFu));
        st_.last_z_psm = zpsm_[c];
        zmsk_[c] = ((v >> 32) & 1u) != 0;
        break;
      }
      case R_BITBLTBUF:
        bb_ = v;
        break;
      case R_TRXPOS:
        trxpos_ = v;
        break;
      case R_TRXREG:
        trxreg_ = v;
        break;
      case R_TRXDIR:
        xfer_begin(static_cast<uint32_t>(v & 3u));
        break;
      case R_HWREG:
        // HWREG e registrador de 64 bits: cada escrita entrega 8 bytes
        // de imagem. Empurrar um qword (hi=0) gravava metade zerada e
        // avancava o cursor o dobro.
        image_u64(v);
        break;
      default:
        break;
    }
  }

  // PACKED: cada descritor tem layout proprio de 128 bits, diferente do
  // registrador A+D/REGLIST de mesmo nome. UV PACKED: U bits 0..13 e V
  // bits 32..45 do lo (registrador UV: V bits 16..29) — decodificar como
  // registrador zerava o V de todo vertice PACKED e o quad do filme
  // amostava so a linha 0 da textura (barra preta, ct32_nz=0 no Eden).
  // ST PACKED: S/T no lo, Q no hi; RGBAQ PACKED nao tem Q (nao apagar o
  // Q do ST). TEX0/CLAMP PACKED: valor do registrador no lo.
  // XYZF PACKED: Z bits 4..27 do hi, F bits 36..43, ADC bit 47
  // (XYZF3 = ADC implicito). FOG PACKED (desc 10): F no lo.
  void packed(uint64_t lo, uint64_t hi) {
    const uint32_t d = desc_at(reg_idx_);
    switch (d) {
      case 0:
        write_reg(R_PRIM, lo & 0x7FFu);
        break;
      case 2:
        write_reg(R_ST, lo);
        col_q_ = static_cast<uint32_t>(hi);
        break;
      case 3:
        uv_u_ = static_cast<uint16_t>(lo & 0x3FFFu);
        uv_v_ = static_cast<uint16_t>((lo >> 32) & 0x3FFFu);
        break;
      case 1:
        col_ = Rgba8{static_cast<uint8_t>(lo), static_cast<uint8_t>(lo >> 32),
                     static_cast<uint8_t>(hi), static_cast<uint8_t>(hi >> 32)};
        break;
      case 5:
      case 13:
        vertex(static_cast<uint32_t>(lo & 0xFFFFu),
               static_cast<uint32_t>((lo >> 32) & 0xFFFFu),
               static_cast<uint32_t>(hi), d == 13 || ((hi >> 47) & 1u));
        break;
      case 4:
      case 12:
        vertex(static_cast<uint32_t>(lo & 0xFFFFu),
               static_cast<uint32_t>((lo >> 32) & 0xFFFFu),
               static_cast<uint32_t>((hi >> 4) & 0xFFFFFFu),
               d == 12 || ((hi >> 47) & 1u),
               static_cast<uint8_t>((hi >> 36) & 0xFFu));
        break;
      case 10:
        fog_f_ = static_cast<uint8_t>(lo & 0xFFu);
        break;
      case 6:
      case 7:
      case 8:
      case 9:
        write_reg(static_cast<uint8_t>(d), lo);
        break;
      case 14:
        write_reg(static_cast<uint8_t>(hi & 0xFFu), lo);
        break;
      default:
        break;
    }
  }

  void reglist_one(uint64_t v) {
    const uint32_t d = desc_at(reg_idx_);
    if (d <= 0xAu || d == 0xC || d == 0xD) write_reg(static_cast<uint8_t>(d), v);
    if (++reg_idx_ == nreg_) reg_idx_ = 0;
    if (regs_left_ > 0 && --regs_left_ == 0) in_pkt_ = false;
  }

  void unsupported_xfer(uint32_t bit) {
    ++st_.unsupported_xfers;
    st_.unsupported_mask |= bit;
    tx_active_ = false;
    tx_discard_ = true;
    xfer_host_.cancel();
  }

  void xfer_begin(uint32_t dir) {
    {  // paginas src(le)/dst(escreve) do xfer, retangulo exato
      // com ssax/ssay/dsax/dsay e geometria do PSM (B3 rt8).
      const uint32_t sbp = static_cast<uint32_t>(bb_ & 0x3FFFu);
      const uint32_t sbw = std::max<uint32_t>(1u, static_cast<uint32_t>((bb_ >> 16) & 0x3Fu));
      const uint32_t spsm = static_cast<uint32_t>((bb_ >> 24) & 0x3Fu);
      const uint32_t dbp = static_cast<uint32_t>((bb_ >> 32) & 0x3FFFu);
      const uint32_t dbw = std::max<uint32_t>(1u, static_cast<uint32_t>((bb_ >> 48) & 0x3Fu));
      const uint32_t dpsm = static_cast<uint32_t>((bb_ >> 56) & 0x3Fu);
      const int32_t ssax = int32_t(trxpos_ & 0x7FFu);
      const int32_t ssay = int32_t((trxpos_ >> 16) & 0x7FFu);
      const int32_t dsax = int32_t((trxpos_ >> 32) & 0x7FFu);
      const int32_t dsay = int32_t((trxpos_ >> 48) & 0x7FFu);
      const int32_t rrw = int32_t(trxreg_ & 0xFFFu);
      const int32_t rrh = int32_t((trxreg_ >> 32) & 0xFFFu);
      std::vector<std::pair<uint32_t, uint32_t>> wr, rd;
      std::vector<GpuWriteRect> rects, read_rects;
      bool read_complete = true;
      if (dir == 0 || dir == 2) {
        rect_page_ranges(dbp, dbw, dpsm, dsax, dsay, rrw, rrh, wr);
        // rt16: dst exato so casa plano com dbp alinhado a
        // pagina; desalinhado mantem subtract por pagina.
        if ((dbp & 31u) == 0 && rrw > 0 && rrh > 0)
          rects.push_back(GpuWriteRect{
              dbp / 32u, dbw, dpsm,
              GpuRect{dsax, dsay, dsax + rrw, dsay + rrh}});
      }
      if (dir == 2 || dir == 1) {
        rect_page_ranges(sbp, sbw, spsm, ssax, ssay, rrw, rrh, rd);
        if ((sbp & 31u) == 0 && rrw > 0 && rrh > 0)
          read_rects.push_back(GpuWriteRect{
              sbp / 32u, sbw, spsm,
              GpuRect{ssax, ssay, ssax + rrw, ssay + rrh}});
        else
          read_complete = false;
      }
      // rt68 A: xfer dst retangular exato (dir0 sem leitura;
      // dir2 leitura src separada, dst nao e lido).
      // rt70: dir2 dst exato entra no write-only (subtrai
      // dirty do dst sem materializar; antes wr do dst
      // entrava nas paginas do matpartial e materializava
      // dirty sob o dst mesmo com src disjunto -- log fl7e
      // rt15_barrier Xfer=3007 mats). Src em rd intacto:
      // src cruzando dirty segue matpartial clipado (hazard
      // de leitura real, contado rt70haz).
      flush_gpu_batch_touch4(
          GpuFlushReason::Xfer, wr, rd, rects, read_rects,
          dir == 0 ? GpuRt68WriteKind::XferDir0
          : dir == 2 ? GpuRt68WriteKind::XferLocalLocal
                   : GpuRt68WriteKind::Unknown,
          (dir == 0 || dir == 2) && !rects.empty(),
          read_complete);
    }
    st_.survey.barrier();
    flush_pending_copy();  // xfer le/escreve VRAM
    ++work_seq_;
    const uint32_t sbp = static_cast<uint32_t>(bb_ & 0x3FFFu);
    const uint32_t sbw = std::max<uint32_t>(1u, static_cast<uint32_t>((bb_ >> 16) & 0x3Fu));
    const uint32_t spsm = static_cast<uint32_t>((bb_ >> 24) & 0x3Fu);
    const uint32_t dbp = static_cast<uint32_t>((bb_ >> 32) & 0x3FFFu);
    const uint32_t dbw = std::max<uint32_t>(1u, static_cast<uint32_t>((bb_ >> 48) & 0x3Fu));
    const uint32_t dpsm = static_cast<uint32_t>((bb_ >> 56) & 0x3Fu);
    const uint32_t ssax = static_cast<uint32_t>(trxpos_ & 0x7FFu);
    const uint32_t ssay = static_cast<uint32_t>((trxpos_ >> 16) & 0x7FFu);
    const uint32_t dsax = static_cast<uint32_t>((trxpos_ >> 32) & 0x7FFu);
    const uint32_t dsay = static_cast<uint32_t>((trxpos_ >> 48) & 0x7FFu);
    const uint32_t rrw = static_cast<uint32_t>(trxreg_ & 0xFFFu);
    const uint32_t rrh = static_cast<uint32_t>((trxreg_ >> 32) & 0xFFFu);

    if (dir == 0) {  // HOST -> LOCAL via xfer.hpp (todos PSM suportados pela E9)
      const XferRect dst{dbp, dbw, dsax, dsay, rrw, rrh, dpsm};
      if (!xfer_host_.begin(vram_.data(), dst)) {
        unsupported_xfer(U_XFER_PSM);
        return;
      }
      st_.last_xfer_dbp=dbp; st_.last_xfer_dpsm=dpsm; st_.last_xfer_dbw=dbw; st_.last_xfer_w=rrw; st_.last_xfer_h=rrh;
      st_.last_xfer_dsax=dsax; st_.last_xfer_dsay=dsay; st_.last_xfer_dir=dir;
      if (uint64_t(rrw)*rrh >= 16384u) { ++st_.big_xfers;
        st_.big_xfer_dbp=dbp; st_.big_xfer_dpsm=dpsm; st_.big_xfer_dbw=dbw;
        st_.big_xfer_w=rrw; st_.big_xfer_h=rrh; st_.big_xfer_dsax=dsax; st_.big_xfer_dsay=dsay; }
      bump_clut_epoch();  // escrita VRAM: proximo TEX0 recarrega CLUT
      st_.xfer_px += uint64_t(rrw) * rrh;
      tx_active_ = xfer_host_.active();
      tx_discard_ = !tx_active_;
      if (tx_active_) ++st_.xfers;
    } else if (dir == 2) {  // LOCAL -> LOCAL via xfer.hpp
      const XferRect src{sbp, sbw, ssax, ssay, rrw, rrh, spsm};
      const XferRect dst{dbp, dbw, dsax, dsay, rrw, rrh, dpsm};
      const uint64_t tx0 = now_us();
      const bool loc_ok = local_to_local(vram_.data(), src, dst);
      st_.t_xloc_us += now_us() - tx0;
      st_.xfer_px += uint64_t(rrw) * rrh;
      if (!loc_ok) {
        unsupported_xfer(U_XFER_PSM);
        return;
      }
      bump_clut_epoch();  // escrita VRAM: proximo TEX0 recarrega CLUT
      tx_active_ = false;
      tx_discard_ = false;
      ++st_.xfers;
      st_.last_xfer_dbp=dbp; st_.last_xfer_dpsm=dpsm; st_.last_xfer_dbw=dbw; st_.last_xfer_w=rrw; st_.last_xfer_h=rrh;
      st_.last_xfer_dsax=dsax; st_.last_xfer_dsay=dsay; st_.last_xfer_dir=dir;
    } else {
      unsupported_xfer(U_XFER_DIR);
    }
  }

  void image_qword(uint64_t lo, uint64_t hi) {
    if (!tx_active_ || tx_discard_) {
      if (!tx_discard_) ++st_.stray_image_qwords;
      return;
    }
    flush_pending_copy();
    ++work_seq_;
    xfer_host_.push_qword(lo, hi);
    if (!xfer_host_.active()) tx_active_ = false;
  }

  void image_u64(uint64_t v) {
    if (!tx_active_ || tx_discard_) {
      if (!tx_discard_) ++st_.stray_image_qwords;
      return;
    }
    flush_pending_copy();
    ++work_seq_;
    for (int i = 0; i < 8; ++i) xfer_host_.push_byte(static_cast<uint8_t>(v >> (8 * i)));
    if (!xfer_host_.active()) tx_active_ = false;
  }

  int ctx() const { return static_cast<int>((prim_ >> 9) & 1); }

  uint32_t supported_mask() const {
    const int c = ctx();
    uint32_t m = 0;
    if ((prim_ >> 4) & 1) {
      const bool valid_psm = tex_valid_[c] && sw::psm_known(tex0_[c].psm);
      const bool valid_tex =
          valid_psm &&
          (!strict_golden_ ||
           ((prim_ & 7u) >= 3u &&
            (tex0_[c].psm == kPsmT8 || tex0_[c].psm == kPsmT4 || tex0_[c].psm == kPsmCt16) &&
            tex0_[c].cpsm == 0 && !tex0_[c].csm && tex0_[c].tfx <= 1));
      if (!valid_tex || tex0_[c].csm) m |= U_TME;
    }
    // FGE (fog): combate desenha a cena 3D com fog ligado; pular a prim
    // apagava a cena (skip_fge=1.8M, eden-gemini4 frame-t3520 so HUD).
    // Non-strict desenha sem fog; golden strict continua pulando.
    if (strict_golden_ && ((prim_ >> 5) & 1)) m |= U_FGE;
    // AA1 (barra especial lisa, gate3/eden-hud9): unica classe
    // pulada no combate (skip_aa1 +9/~3 presents = 3/present,
    // resto 0) -- separadores/moldura das barras em tri strip/
    // linha AA1 descartados, sobrava o preenchimento claro 255
    // uniforme. Non-strict desenha aliased (sem cobertura de
    // borda no alfa); golden strict segue pulando. Diff host:
    // test_special_bar_aa1_separators (AA1 == sem AA1 na VRAM).
    if (strict_golden_ && ((prim_ >> 7) & 1)) m |= U_AA1;
    if (!frame_psm_supported(psm_[c]) || (strict_golden_ && psm_[c] != 0)) m |= U_PSM;
    if (strict_golden_ && fbmsk_[c] != 0) m |= U_FBMSK;
    if (((prim_ >> 6) & 1) && (!colclamp_ || pabe_ || !valid_alpha_equation(alpha_[c])))
      m |= U_ABE;
    if ((zte_[c] || !zmsk_[c]) && !z_psm_supported(zpsm_[c])) m |= U_DEPTH;
    if ((test_[c] & 0xFFF80000u) != 0) m |= U_TEST;
    return m;
  }
  bool supported() {
    const uint32_t m = supported_mask();
    if (m != 0) {
      st_.unsupported_mask |= m;
      st_.last_skip_mask = m;
      for (int i = 0; i < 12; ++i)
        if (m & (1u << i)) ++st_.skipped_by_reason[i];
      ++st_.unsupported_prims;
      return false;
    }
    return true;
  }

  Scissor scissor(int c) const {
    return Scissor{sx0_[c], sy0_[c], sx1_[c] + 1, sy1_[c] + 1};
  }

  template <class DrawFn>
  void emit_with_pipe(int c, DrawFn&& draw_fn) {
    VramPsmSink color_sink{&vram_, fbp_[c], std::max<uint32_t>(1u, fbw_[c]), psm_[c]};
    VramZPlane depth_store{&vram_, zbp_[c], std::max<uint32_t>(1u, fbw_[c]), zpsm_[c]};
    GsPixelPipe<VramPsmSink, VramZPlane> pipe{
        color_sink,
        depth_store,
        decode_alpha_test(test_[c]),
        ((prim_ >> 6) & 1u) != 0,
        alpha_[c],
        pabe_,
        colclamp_,
        zte_[c],
        !zmsk_[c],
        depth_func(c),
        fbmsk_[c],
        zmax_for_zpsm(zpsm_[c]),
    };
    pipe.cnt=&st_.pipe; pipe.cnt_fbp=fbp_[c];
    draw_fn(pipe);
  }

  uint32_t sample_via_e9(int c, uint32_t uu, uint32_t vv) const {
    const Tex0& t = tex0_[c];
    const bool indexed = (t.psm == sw::PSMT8 || t.psm == sw::PSMT8H ||
                          t.psm == sw::PSMT4 || t.psm == sw::PSMT4HL ||
                          t.psm == sw::PSMT4HH);
    ++st_.tex_samples;
    if (indexed && !clut_loaded_[c]) { ++st_.tex_clut_miss; return 0xFF000000u; }
    uint32_t rgba = texel_rgba(vram_.data(), t.psm, t.tbp0, std::max<uint16_t>(1, t.tbw),
                               uu, vv, clut_[c], t.csa, t.cpsm, texa_);
    if (t.psm == sw::PSMCT24) rgba = (rgba & 0x00FFFFFFu) | 0xFF000000u;
    if (rgba & 0x00FFFFFFu) ++st_.texel_rgb_nz;
    if (t.psm == sw::PSMCT32) { ++st_.ct32_samples; if (rgba & 0x00FFFFFFu) ++st_.ct32_texel_nz; }
    return rgba;
  }

  // fog <0: vertice XYZ usa o registrador FOG vigente; XYZF traz
  // o F proprio. CPU nao aplica fog; e survey/plano GPU.
  void vertex(uint32_t x, uint32_t y, uint32_t z, bool adc,
              int fog = -1) {
    const uint32_t type = prim_ & 7;
    int32_t tu = int32_t(uv_u_) << 12, tv = int32_t(uv_v_) << 12;
    if (((prim_ >> 8) & 1u) == 0 && ((prim_ >> 4) & 1u)) {
      float fs = 0.0f, ft = 0.0f;
      std::memcpy(&fs, &st_s_, sizeof(fs));
      std::memcpy(&ft, &st_t_, sizeof(ft));
      const int c = ctx();
      const float w = tex_valid_[c] ? float(tex0_[c].width()) : 1.0f;
      const float h = tex_valid_[c] ? float(tex0_[c].height()) : 1.0f;
      // Q==1.0 exato (meta <=33ms): fs/1==fs em IEEE (incl. -0),
      // pula 2 div float + isfinite/fabs por vertice ST.
      if (col_q_ == 0x3F800000u) {
        tu = int32_t(fs * w * 65536.0f);
        tv = int32_t(ft * h * 65536.0f);
      } else {
        float fq = 1.0f;
        std::memcpy(&fq, &col_q_, sizeof(fq));
        if (!std::isfinite(fq) || std::fabs(fq) < 1.0e-8f) fq = 1.0f;
        tu = int32_t((fs / fq) * w * 65536.0f);
        tv = int32_t((ft / fq) * h * 65536.0f);
      }
    }
    const QVertex q{static_cast<int32_t>(x), static_cast<int32_t>(y), col_, z, tu, tv,
                    fog >= 0 ? uint8_t(fog) : fog_f_};
    if (type == 0) {
      vq_[0] = q;
      vn_ = 1;
      if (!adc) draw_point();
    } else if (type == 1) {
      vq_[vn_++] = q;
      if (vn_ == 2) {
        if (!adc) draw_line();
        vn_ = 0;
      }
    } else if (type == 2) {
      if (vn_ == 0) {
        vq_[0] = q;
        vn_ = 1;
      } else {
        vq_[1] = q;
        if (!adc) draw_line();
        vq_[0] = q;
        vn_ = 1;
      }
    } else if (type == 3) {
      vq_[vn_++] = q;
      if (vn_ == 3) {
        if (!adc) draw_tri();
        vn_ = 0;
      }
    } else if (type == 6) {
      vq_[vn_++] = q;
      if (vn_ == 2) {
        if (!adc) draw_sprite();
        vn_ = 0;
      }
    } else if (type == 4) {
      if (vn_ < 2) {
        vq_[vn_++] = q;
      } else {
        vq_[2] = q;
        if (!adc) draw_tri();
        vq_[0] = vq_[1];
        vq_[1] = vq_[2];
      }
    } else if (type == 5) {
      if (vn_ < 2) {
        vq_[vn_++] = q;
      } else {
        vq_[2] = q;
        if (!adc) draw_tri();
        vq_[1] = vq_[2];
      }
    } else {
      if (gpu_survey_enabled_) {
        const GpuPrimState ps = prim_state_snapshot(0);
        st_.survey.note(ps, gpu_classify(ps));
      }
      st_.unsupported_mask |= U_PRIM;
      st_.last_skip_mask = U_PRIM;
      ++st_.skipped_by_reason[4];
      ++st_.unsupported_prims;
    }
  }

  void note_prim(uint32_t type, int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    const int c = ctx(); const bool tme = ((prim_ >> 4) & 1u) != 0;
    ++st_.prim_type_tme[type & 7u][tme ? 1 : 0];
    if (!tme) return;
    ++st_.clamp_wms[clamp_[c]&3u]; ++st_.clamp_wmt[(clamp_[c]>>2)&3u];
    // Diag lt_* amostrado 1/64 (fila 8/8): ~25 stores/prim x ~10k
    // prim/present so p/ "ultima prim" do GS-PRIM; contadores
    // prim_type/clamp seguem exatos em toda prim.
    if ((st_.prims & 63u) != 1u) return;  // 1a prim sempre (teste UV)
    st_.lt_type=type; st_.lt_ctx=uint32_t(c); st_.lt_abe=(prim_>>6)&1u;
    st_.lt_fbp=fbp_[c]; st_.lt_psm=psm_[c]; st_.lt_texpsm=tex0_[c].psm; st_.lt_tbp=tex0_[c].tbp0;
    st_.lt_tfx=tex0_[c].tfx; st_.lt_tcc=tex0_[c].tcc?1u:0u;
    st_.lt_vert=pack(vq_[type==6?1:2].c); st_.lt_alpha_reg=uint32_t(alpha_[c]);
    st_.lt_test=uint32_t(test_[c]);
    st_.lt_clamp=clamp_[c];
    st_.lt_x0=x0>>4; st_.lt_y0=y0>>4; st_.lt_x1=x1>>4; st_.lt_y1=y1>>4;
    st_.lt_u0=vq_[0].u16>>16; st_.lt_v0=vq_[0].v16>>16;
    const int li = type==6?1:2; st_.lt_u1=vq_[li].u16>>16; st_.lt_v1=vq_[li].v16>>16;
    if (tex0_[c].psm == sw::PSMCT32) {
      st_.ct32_lt_type=type; st_.ct32_lt_ctx=uint32_t(c);
      st_.ct32_lt_fbp=fbp_[c]; st_.ct32_lt_tbp=tex0_[c].tbp0;
      st_.ct32_lt_u0=st_.lt_u0; st_.ct32_lt_v0=st_.lt_v0;
      st_.ct32_lt_u1=st_.lt_u1; st_.ct32_lt_v1=st_.lt_v1;
    }
  }

  // Trace pixel HUD: bbox cobre (150,28)? le antes/depois, so
  // registra se mudou (bissecao: quem pintou de branco e com que
  // estado). Custo: bbox por prim + read_px so nas que cobrem.
  bool hud_covers(int nv) const {
    const int c = ctx();
    if (fbp_[c] != 0u) return false;  // barra vive no FB0; prim p/ outro FB nao pinta nela
    // Y primeiro (fila 8/8): barra em y=28, maioria das prims do
    // combate esta abaixo -- sai sem min/max de X por prim.
    int32_t y0 = vq_[0].y, y1 = vq_[0].y;
    for (int i = 1; i < nv; ++i) {
      y0 = std::min(y0, vq_[i].y); y1 = std::max(y1, vq_[i].y);
    }
    if (kHudPixY < ((y0 - ofy_[c]) >> 4) || kHudPixY > ((y1 - ofy_[c]) >> 4))
      return false;
    int32_t x0 = vq_[0].x, x1 = vq_[0].x;
    for (int i = 1; i < nv; ++i) {
      x0 = std::min(x0, vq_[i].x); x1 = std::max(x1, vq_[i].x);
    }
    return kHudPixX >= ((x0 - ofx_[c]) >> 4) && kHudPixX <= ((x1 - ofx_[c]) >> 4);
  }
  uint32_t hud_pixel() const {
    const int c = ctx();
    return sw::read_px(vram_.data(), psm_[c], fbp_[c] * 32u,
                       std::max<uint32_t>(1u, fbw_[c]), kHudPixX, kHudPixY);
  }
  void hud_record(uint32_t before, int nv) {
    const uint32_t after = hud_pixel();
    if (after == before) return;
    const int c = ctx();
    PixTrace& t = st_.pix_trace[st_.pix_trace_n & 255u];
    ++st_.pix_trace_n;
    t.seq = st_.prims; t.prim = prim_; t.ctx = uint32_t(c);
    t.fbp = fbp_[c]; t.psm = psm_[c];
    t.tbp0 = tex0_[c].tbp0; t.texpsm = tex0_[c].psm; t.cbp = tex0_[c].cbp;
    t.texflags = uint32_t(tex0_[c].csa) | (uint32_t(tex0_[c].cld) << 8) |
                 (uint32_t(tex0_[c].tfx) << 16) | (tex0_[c].tcc ? 1u << 24 : 0u);
    t.vc0 = pack(vq_[0].c); t.vc1 = pack(vq_[nv - 1].c);
    t.alpha_reg = uint32_t(alpha_[c]); t.test_reg = uint32_t(test_[c]);
    t.x0 = (vq_[0].x - ofx_[c]) >> 4; t.y0 = (vq_[0].y - ofy_[c]) >> 4;
    t.x1 = (vq_[nv - 1].x - ofx_[c]) >> 4; t.y1 = (vq_[nv - 1].y - ofy_[c]) >> 4;
    t.u0 = vq_[0].u16 >> 16; t.v0 = vq_[0].v16 >> 16;
    t.u1 = vq_[nv - 1].u16 >> 16; t.v1 = vq_[nv - 1].v16 >> 16;
    t.before = before; t.after = after;
  }

  // Passo2 tiers: snapshot de estado + survey + diversao T1/T2/T3.
  // bbox clipado no scissor (proxy de custo, comparavel tri_bbox;
  // sprite usa a cobertura centro+meio-pixel do caminho CPU).
  uint64_t prim_bbox_px(int nv, int32_t* bx0=nullptr, int32_t* by0=nullptr,
                        int32_t* bx1=nullptr, int32_t* by1=nullptr) const {
    const int c = ctx();
    const Scissor sc = scissor(c);
    int32_t x0, x1, y0, y1;
    if ((prim_ & 7u) == 6u && nv == 2) {
      auto cov_lo = [](int32_t v) { return int32_t((v - 8 + 15) >> 4); };
      auto cov_hi = [](int32_t v) { return int32_t((v + 8) >> 4); };
      const int32_t ax = vq_[0].x - ofx_[c], bx = vq_[1].x - ofx_[c];
      const int32_t ay = vq_[0].y - ofy_[c], by = vq_[1].y - ofy_[c];
      x0 = std::max(sc.x0, cov_lo(std::min(ax, bx)));
      x1 = std::min(sc.x1, cov_hi(std::max(ax, bx)));
      y0 = std::max(sc.y0, cov_lo(std::min(ay, by)));
      y1 = std::min(sc.y1, cov_hi(std::max(ay, by)));
    } else {
      int32_t mnx = vq_[0].x, mxx = vq_[0].x, mny = vq_[0].y, mxy = vq_[0].y;
      for (int i = 1; i < nv; ++i) {
        mnx = std::min(mnx, vq_[i].x); mxx = std::max(mxx, vq_[i].x);
        mny = std::min(mny, vq_[i].y); mxy = std::max(mxy, vq_[i].y);
      }
      x0 = std::max(sc.x0, (mnx - ofx_[c]) >> 4);
      x1 = std::min(sc.x1, ((mxx - ofx_[c]) >> 4) + 1);
      y0 = std::max(sc.y0, (mny - ofy_[c]) >> 4);
      y1 = std::min(sc.y1, ((mxy - ofy_[c]) >> 4) + 1);
    }
    if (bx0) { *bx0 = x0; *by0 = y0; *bx1 = x1; *by1 = y1; }
    if (x1 <= x0 || y1 <= y0) return 0;
    return uint64_t(x1 - x0) * uint64_t(y1 - y0);
  }
  // Intervalo amostrado de um eixo UV apos wrap (mesma logica
  // provada do defer_qualify): [lo,hi) em texels, fechado p/ os 4
  // modos de CLAMP. REPEAT que cruza a borda satura na textura.
  static void sampled_interval(int lo, int hi, int mode, int mn, int mx,
                               int size, int& s_lo, int& s_hi) {
    if (mode == 3) {  // REGION_REPEAT: (v & mn) | mx
      if (lo >= 0 && hi > lo && (mn & (mn + 1)) == 0 && (mx & mn) == 0 &&
          (lo & ~mn) == ((hi - 1) & ~mn)) {
        s_lo = mx | (lo & mn); s_hi = (mx | ((hi - 1) & mn)) + 1; return;
      }
      s_lo = mx; s_hi = (mx | mn) + 1; return;
    }
    if (mode == 2) {  // REGION_CLAMP
      s_lo = std::max(mn, std::min(mx, lo));
      s_hi = std::max(mn, std::min(mx, hi - 1)) + 1; return;
    }
    if (mode == 1) {  // CLAMP
      s_lo = std::max(0, std::min(size - 1, lo));
      s_hi = std::max(0, std::min(size - 1, hi - 1)) + 1; return;
    }
    if (hi - lo >= size) { s_lo = 0; s_hi = size; return; }  // REPEAT
    s_lo = lo & (size - 1); s_hi = s_lo + (hi - lo);
    if (s_hi > size) { s_lo = 0; s_hi = size; }
  }
  GpuPrimState prim_state_snapshot(int nv) const {
    const int c = ctx();
    GpuPrimState s;
    s.prim = prim_;
    s.fbp = fbp_[c]; s.fbw = std::max<uint32_t>(1, fbw_[c]);
    s.frame_psm = psm_[c]; s.fbmsk = fbmsk_[c];
    s.zbp = zbp_[c]; s.zpsm = zpsm_[c];
    s.zte = zte_[c]; s.zmsk = zmsk_[c]; s.ztst = ztst_[c];
    s.test_reg = test_[c];
    s.alpha_reg = alpha_[c]; s.pabe = pabe_; s.colclamp = colclamp_;
    s.fba = fba_[c]; s.scanmsk = scanmsk_; s.dthe = dthe_;
    s.tex_valid = tex_valid_[c];
    s.tex_psm = tex0_[c].psm; s.tex_tbp0 = tex0_[c].tbp0;
    s.tex_tbw = std::max<uint16_t>(1, tex0_[c].tbw);
    s.tex_tw = tex0_[c].tw; s.tex_th = tex0_[c].th;
    s.tex_tfx = tex0_[c].tfx; s.tex_tcc = tex0_[c].tcc;
    s.tex_cbp = tex0_[c].cbp; s.tex_cpsm = tex0_[c].cpsm;
    s.tex_csa = tex0_[c].csa; s.tex_csm = tex0_[c].csm;
    s.tex_cld = tex0_[c].cld;
    s.clut_loaded = clut_loaded_[c];
    s.clut_gen = clut_content_gen_[c];
    s.texa_ta0 = texa_.ta0; s.texa_ta1 = texa_.ta1; s.texa_aem = texa_.aem;
    s.clamp_reg = clamp_[c];
    s.tex1_reg = tex1_[c];
    s.fogcol = fogcol_;
    if (nv > 0) {
      s.fog_min = s.fog_max = vq_[0].fog;
      for (int i = 1; i < nv; ++i) {
        s.fog_min = std::min<uint32_t>(s.fog_min, vq_[i].fog);
        s.fog_max = std::max<uint32_t>(s.fog_max, vq_[i].fog);
      }
    }
    const Scissor sc = scissor(c);
    s.sc_x0 = sc.x0; s.sc_y0 = sc.y0; s.sc_x1 = sc.x1; s.sc_y1 = sc.y1;
    int32_t bx0, by0, bx1, by1;
    s.bbox_px = prim_bbox_px(nv, &bx0, &by0, &bx1, &by1);
    s.bbox_w = std::max(0, bx1 - bx0);
    s.bbox_h = std::max(0, by1 - by0);
    for (int i = 0; i < nv; ++i)
      s.z_vmax = std::max(s.z_vmax, vq_[i].z);
    if (((prim_ >> 4) & 1u) && nv > 0) {
      // Feedback: paginas da regiao AMOSTRADA (UV dos vertices +
      // wrap) x paginas FB/Z. A estimativa antiga (textura
      // inteira) recusava 308M bbox_px no log mkhy; survey mede
      // as duas (feedback_whole_only = superestimativa).
      const uint32_t fb1 = fbp_[c] + s.fbw * 16u;
      const uint32_t z1 = zbp_[c] + s.fbw * 16u;
      // rt11: spill tbp0%32 + wrap 511 (intervalos modulo VRAM).
      auto overlap_wrap = [](uint32_t a0, uint32_t a1, uint32_t b0,
                             uint32_t b1) {
        if (a1 - a0 >= 512u || b1 - b0 >= 512u) return true;
        for (int sh = -512; sh <= 512; sh += 512) {
          const int64_t bb0 = int64_t(b0) + sh;
          const int64_t bb1 = int64_t(b1) + sh;
          if (int64_t(a0) < bb1 && bb0 < int64_t(a1)) return true;
        }
        return false;
      };
      const uint32_t whole_word = uint32_t(tex0_[c].tbp0) * 64u;
      const uint32_t whole0 = whole_word / 2048u;
      const uint32_t whole_rows = (tex0_[c].height() + 31u) / 32u;
      const uint32_t whole1 =
          (whole_word +
           (uint32_t(s.tex_tbw) * whole_rows + 1u) * 2048u + 2047u) /
          2048u;
      s.tex_fb_overlap_whole =
          overlap_wrap(whole0, whole1, fbp_[c], fb1) ||
          overlap_wrap(whole0, whole1, zbp_[c], z1);
      int u_lo = vq_[0].u16 >> 16, u_hi = u_lo;
      int v_lo = vq_[0].v16 >> 16, v_hi = v_lo;
      for (int i = 1; i < nv; ++i) {
        u_lo = std::min(u_lo, vq_[i].u16 >> 16);
        u_hi = std::max(u_hi, vq_[i].u16 >> 16);
        v_lo = std::min(v_lo, vq_[i].v16 >> 16);
        v_hi = std::max(v_hi, vq_[i].v16 >> 16);
      }
      int su_lo, su_hi, sv_lo, sv_hi;
      sampled_interval(u_lo, u_hi + 1, int(clamp_[c] & 3u),
                       int((clamp_[c] >> 4) & 0x3FFu),
                       int((clamp_[c] >> 14) & 0x3FFu),
                       int(tex0_[c].width()), su_lo, su_hi);
      sampled_interval(v_lo, v_hi + 1, int((clamp_[c] >> 2) & 3u),
                       int((clamp_[c] >> 24) & 0x3FFu),
                       int((clamp_[c] >> 34) & 0x3FFu),
                       int(tex0_[c].height()), sv_lo, sv_hi);
      // Geometria de pagina por PSM fonte (pagina = 8KiB):
      // CT32/CT24/T8H/T4H 64x32 stride tbw; CT16 64x64 stride tbw;
      // T8 128x64 stride tbw/2; T4 128x128 stride tbw/2.
      uint32_t page_w = 64, page_h = 32, stride = s.tex_tbw;
      if (s.tex_psm == sw::PSMT8) { page_w = 128; page_h = 64; stride = s.tex_tbw >> 1; }
      else if (s.tex_psm == sw::PSMT4) { page_w = 128; page_h = 128; stride = s.tex_tbw >> 1; }
      else if (s.tex_psm == sw::PSMCT16 || s.tex_psm == sw::PSMCT16S) page_h = 64;
      if (stride == 0 || su_hi <= su_lo || sv_hi <= sv_lo) {
        s.tex_fb_overlap = s.tex_fb_overlap_whole;  // sem prova: conservador
      } else {
        const uint32_t first_cell =
            uint32_t(std::max(0, sv_lo) / int(page_h)) * stride +
            uint32_t(std::max(0, su_lo) / int(page_w));
        const uint32_t last_cell =
            uint32_t(std::max(0, sv_hi - 1) / int(page_h)) * stride +
            uint32_t(std::max(0, su_hi - 1) / int(page_w));
        const uint32_t src0 =
            (whole_word + first_cell * 2048u) / 2048u;
        const uint32_t src1 =
            (whole_word + (last_cell + 1u) * 2048u + 2047u) / 2048u;
        s.tex_fb_overlap =
            overlap_wrap(src0, src1, fbp_[c], fb1) ||
            overlap_wrap(src0, src1, zbp_[c], z1);
      }
    }
    return s;
  }
  // Classifica + conta no survey (tempo amostrado 1/64, x64).
  // Com survey off e todas as flags GPU off, nem classifica.
  GpuDecision survey_note(int nv) {
    if (!gpu_survey_enabled_ && !gpu_any_tier_enabled())
      return GpuDecision{};
    const GpuPrimState s = prim_state_snapshot(nv);
    GpuDecision d;
    // rt16 BUG: classify_calls so incrementava em survey.note()
    // (survey ON); com survey OFF o contador ficava 0, toda prim
    // pagava 2 steady_clock e classify_us saia inflado x64.
    // Contador proprio incrementa SEMPRE; classify_calls conta
    // toda classificacao (note() nao conta mais, ver classifier).
    ++st_.survey.classify_calls;
    if (((st_.survey.classify_calls - 1u) & 63u) == 0) {
      const uint64_t t0 = now_us();
      d = gpu_classify(s);
      st_.survey.classify_us_sampled += (now_us() - t0) * 64u;
    } else {
      d = gpu_classify(s);
    }
    if (gpu_survey_enabled_) st_.survey.note(s, d);
    ++st_.gpu_family_prims[int(d.family)];
    if (d.eligible) ++st_.gpu_eligible_tier[d.tier];
    for (uint32_t r = d.reject; r; r &= r - 1)
      ++st_.gpu_reject_prims[__builtin_ctz(r)];
    if (d.reject & kRejTexFormat) ++st_.gpu_texfmt_unknown;
    if (d.eligible && (s.tex_psm == kGpuPsmT8 ||
                       s.tex_psm == kGpuPsmT4) &&
        (s.tex_tbw < 2u || (s.tex_tbw & 1u)))
      ++st_.gpu_texfmt_odd_tbw;
    return d;
  }
  // Captura o estado completo no batch novo (draw + replay CPU).
  void gpu_batch_capture(const GpuDecision& dec) {
    const int c = ctx();
    gpu_batch_.clear();
    gpu_batch_.state_key = dec.state_key;
    GpuBatchState& st = gpu_batch_.st;
    st.tier = dec.tier;
    st.prim = prim_;
    st.ctx = c;
    st.fbp = fbp_[c]; st.fbw = std::max<uint32_t>(1, fbw_[c]);
    st.frame_psm = psm_[c]; st.fbmsk = fbmsk_[c]; st.fba = fba_[c];
    st.zbp = zbp_[c]; st.zpsm = zpsm_[c];
    st.ztest = dec.ztest; st.zwrite = dec.zwrite; st.zfunc = dec.zfunc;
    st.test_reg = test_[c]; st.alpha_reg = alpha_[c];
    st.abe = ((prim_ >> 6) & 1u) != 0;
    st.pabe = pabe_; st.colclamp = colclamp_;
    const AlphaTestConfig at = decode_alpha_test(test_[c]);
    st.atest = at.enabled;
    st.atest_func = uint32_t(at.func); st.atest_ref = at.ref;
    st.fge = ((prim_ >> 5) & 1u) != 0;
    st.fogcol = fogcol_;
    st.tme = ((prim_ >> 4) & 1u) != 0;
    st.iip = ((prim_ >> 3) & 1u) != 0;
    st.tex_psm = tex0_[c].psm; st.tex_tbp0 = tex0_[c].tbp0;
    st.tex_tbw = std::max<uint16_t>(1, tex0_[c].tbw);
    st.tex_tw = tex0_[c].tw; st.tex_th = tex0_[c].th;
    st.tex_tfx = tex0_[c].tfx; st.tex_tcc = tex0_[c].tcc;
    st.tex_cbp = tex0_[c].cbp; st.tex_cpsm = tex0_[c].cpsm;
    st.tex_csa = tex0_[c].csa; st.tex_cld = tex0_[c].cld;
    st.clamp_reg = clamp_[c]; st.tex1_reg = tex1_[c];
    st.texa_ta0 = texa_.ta0; st.texa_ta1 = texa_.ta1; st.texa_aem = texa_.aem;
    if (st.tme && (st.tex_psm == sw::PSMT4 || st.tex_psm == sw::PSMT8 ||
                   st.tex_psm == sw::PSMT8H || st.tex_psm == sw::PSMT4HL ||
                   st.tex_psm == sw::PSMT4HH)) {
      st.clut_present = true;
      std::memcpy(st.clut, clut_[c].e, sizeof(st.clut));
    }
    st.scissor = scissor(c);
    gpu_batch_.sync_mirrors();
  }
  void gpu_batch_union_bbox(int nv) {
    int32_t x0, y0, x1, y1;
    prim_bbox_px(nv, &x0, &y0, &x1, &y1);
    if (gpu_batch_.prims() == 0) {
      gpu_batch_.bx0 = x0; gpu_batch_.by0 = y0;
      gpu_batch_.bx1 = x1; gpu_batch_.by1 = y1;
    } else {
      gpu_batch_.bx0 = std::min(gpu_batch_.bx0, x0);
      gpu_batch_.by0 = std::min(gpu_batch_.by0, y0);
      gpu_batch_.bx1 = std::max(gpu_batch_.bx1, x1);
      gpu_batch_.by1 = std::max(gpu_batch_.by1, y1);
    }
  }
  // Segmento por prim (GpuSegState): estado que o sink troca
  // por draw sem quebrar o batch (clamp do atlas etc, log qhgu).
  GpuSegState gpu_seg_capture(const GpuDecision& dec) const {
    const int c = ctx();
    GpuSegState g;
    g.clamp_reg = clamp_[c]; g.alpha_reg = alpha_[c];
    g.test_reg = test_[c]; g.tex1_reg = tex1_[c];
    g.fogcol = fogcol_; g.scissor = scissor(c);
    g.abe = ((prim_ >> 6) & 1u) != 0;
    g.fge = ((prim_ >> 5) & 1u) != 0;
    g.pabe = pabe_; g.colclamp = colclamp_;  // rt11 por prim
    const AlphaTestConfig at = decode_alpha_test(test_[c]);
    g.atest = at.enabled;
    g.atest_func = uint32_t(at.func); g.atest_ref = at.ref;
    g.ztest = dec.ztest; g.zwrite = dec.zwrite; g.zfunc = dec.zfunc;
    g.tex_tfx = tex0_[c].tfx; g.tex_tcc = tex0_[c].tcc;
    return g;
  }
  // Portao comum da diversao: elegivel + flag do tier + sink +
  // fora do strict golden (golden pula FGE/textura: desviar
  // mudaria o CRC D1195719). Recusa sempre contada por tier.
  bool gpu_divert_gate(const GpuDecision& dec) {
    if (!dec.eligible || gpu_replaying_) return false;
    if (strict_golden_) { ++st_.gpu_strict_tris; return false; }
    if (!gpu_tier_enabled_[dec.tier]) {
      ++st_.gpu_flag_off_tris;
      ++st_.gpu_tier_flag_off[dec.tier];
      return false;
    }
    if (!gpu_sink_) {
      ++st_.gpu_no_sink_tris;
      ++st_.gpu_tier_no_sink[dec.tier];
      return false;
    }
    // rt14: dual C>128 com sonda provando clamp nunca aceita
    // no sink via dual. rt70: desde a rt68 o sink desenha a
    // familia exata via feedback GPU (dual clampado nao
    // participa) -- gate rt14 jogava 428113 prims/janela fl7e
    // p/ CPU intercalada (barreira CpuPrim = matpartial).
    // So nao desvia sem dual E sem exact; pixel identico.
    // rt75: sprite dual C>128 volta ao replay CPU da rt69
    // (menu/HUD/Capcom integros); exact feedback so tri
    // (combate suave preservado, sem replay pesado).
    if (rt75_dual_sprite_cpu(
            dec.blend_class,
            dec.family == GpuFamily::SpriteOther ||
                dec.family == GpuFamily::SpriteConst ||
                dec.family == GpuFamily::SpriteTexOpaque,
            gpu_sink_->dual_c128_ok())) {
      ++st_.gpu_dual_cpu_prims;
      ++st_.gpu_rt75_sprite_dual_cpu;
      return false;
    }
    if (dec.blend_class == 1 &&
        !rt70_dual_divert_ok(dec.blend_class,
                             gpu_sink_->dual_c128_ok(),
                             gpu_sink_->blend_exact_ok())) {
      ++st_.gpu_dual_cpu_prims;
      return false;
    }
    if (dec.blend_class == 1 && gpu_sink_->dual_c128_ok() == 0)
      ++st_.gpu_dual_exact_prims;
    if (!gpu_batch_.empty() &&
        (gpu_batch_.state_key != dec.state_key ||
         gpu_batch_.feedback != dec.feedback))
      // Feedback separado das limpas p/ o sink decidir footprint
      // x dirty sem arrastar prim limpa p/ replay possivel -- mas
      // acumula entre si: flush por prim feedback (rt5) gerava
      // batch de 1 prim, refuse_small em 21682/21682 e submit=0
      // (log 5dyj). Quebra so na mudanca de feedback-ness.
      flush_gpu_batch(GpuFlushReason::StateChange);
    if (gpu_batch_.empty()) {
      gpu_batch_capture(dec);
      gpu_batch_.feedback = dec.feedback;
    }
    return true;
  }
  // Diversao tri T1/T3. true = saiu do caminho CPU (batch GPU).
  bool gpu_try_divert(const Vertex& a, const Vertex& b, const Vertex& d) {
    if (!gpu_divert_gate(tri_decision_)) return false;
    // Copia pendente materializa antes (mesmo invariante do
    // sprite): sem isso a copia diferida flushava DEPOIS do tri
    // desviado/replayado = ordem invertida, bug visual (rt5
    // expos ao desviar a familia blend/feedback em massa).
    flush_pending_copy();
    gpu_batch_union_bbox(3);
    gpu_batch_.tri_segs.push_back(gpu_seg_capture(tri_decision_));
    gpu_batch_.tris.push_back(
        {gpu_vertex_uv(a, vq_[0].u16, vq_[0].v16, vq_[0].fog),
         gpu_vertex_uv(b, vq_[1].u16, vq_[1].v16, vq_[1].fog),
         gpu_vertex_uv(d, vq_[2].u16, vq_[2].v16, vq_[2].fog)});
    ++st_.gpu_diverted_tris;
    ++st_.gpu_tier_diverted[tri_decision_.tier];
    st_.gpu_diverted_bbox_px += prim_bbox_px(3);
    if (gpu_batch_.prims() >= kGpuBatchMaxTris)
      flush_gpu_batch(GpuFlushReason::BatchFull);
    return true;
  }
  // Diversao sprite T2. Chamador garante: pending copy materializada
  // antes (invariante pending x batch nunca coexistem) e faz a
  // contabilidade de prim (prims/note_prim/work_seq) se desviar.
  bool gpu_try_divert_sprite(const GpuDecision& dec) {
    // Sprite const (sem TME) nunca desvia (log bqtd rt3): as
    // tiras 64x448 de clear eram o unico desvio e a GPU pagou
    // seed+readback+merge fullscreen cor+depth por batch
    // (~50ms/materialize, hits=0) pelo que o const_fill CPU
    // faz por pagina em bandas. Contado; chamador segue CPU e
    // o flush CpuPrim materializa o diferido antes (ordem).
    if (dec.family == GpuFamily::SpriteConst &&
        !(gpu_sink_ && gpu_sink_->resident_dirty())) {
      // Epoch frio: const_fill CPU (rt3). Epoch vivo/dirty: quad
      // residente sem seed/readback extra (rt8); barreira fina
      // mantem o epoch entre HUD/clear e o combate.
      if (dec.eligible && !gpu_replaying_) ++st_.gpu_const_sprite_cpu;
      return false;
    }
    if (supported_mask() != 0) return false;  // B2: CPU pularia
    if (!gpu_divert_gate(dec)) return false;
    const int c = ctx();
    gpu_batch_union_bbox(2);
    GpuSprite sp;
    for (int i = 0; i < 2; ++i) {
      const Vertex v{vq_[i].x - ofx_[c], vq_[i].y - ofy_[c], vq_[i].c,
                     vq_[i].z};
      sp.v[i] = gpu_vertex_uv(v, vq_[i].u16, vq_[i].v16, vq_[i].fog);
    }
    gpu_batch_.sprite_segs.push_back(gpu_seg_capture(dec));
    gpu_batch_.sprites.push_back(sp);
    ++st_.gpu_diverted_tris;
    ++st_.gpu_tier_diverted[dec.tier];
    st_.gpu_diverted_bbox_px += prim_bbox_px(2);
    // Quad = 2 tris no plano: 4096 sprites = 8192 tris estourava
    // kGpuPlanMaxTris e replayava o batch inteiro (rt7).
    if (gpu_batch_.prims() >= kGpuBatchMaxTris / 2)
      flush_gpu_batch(GpuFlushReason::BatchFull);
    return true;
  }

  void draw_tri() {
    tri_decision_ = survey_note(3);
    flush_pending_copy();
    const bool tr = hud_covers(3);
    const uint32_t before = tr ? hud_pixel() : 0;
    // Tri desviado p/ batch GPU nao materializa p/ o trace HUD
    // (quebraria batching); trace so enxerga prim CPU -- limitacao
    // de diag declarada, HUD segue software de qualquer forma.
    if ((++timing_n_ & 63u) != 0) { draw_tri_inner(); if (tr) hud_record(before, 3); return; }
    const uint64_t tt0 = now_us();
    draw_tri_inner();
    st_.t_tri_us += (now_us() - tt0) * 64u;  // amostrado 1/64
    if (tr) hud_record(before, 3);
  }
  void draw_tri_inner() {
    ++work_seq_;
    if (!supported()) return;
    bump_clut_epoch();
    ++st_.prims;
    const int c = ctx();
    const bool iip = ((prim_ >> 3) & 1) != 0;
    const Rgba8 flat = vq_[2].c;
    Vertex a{vq_[0].x - ofx_[c], vq_[0].y - ofy_[c], iip ? vq_[0].c : flat, vq_[0].z};
    Vertex b{vq_[1].x - ofx_[c], vq_[1].y - ofy_[c], iip ? vq_[1].c : flat, vq_[1].z};
    Vertex d{vq_[2].x - ofx_[c], vq_[2].y - ofy_[c], iip ? vq_[2].c : flat, vq_[2].z};
    note_prim(3, a.x, a.y, d.x, d.y);
    ++st_.tri_setup;
    if (!strict_golden_) {  // corte baixo risco: bbox fora do scissor
      const Scissor sc0 = scissor(c);  // nao monta pipe nem gradientes
      const int mnx=std::min({a.x,b.x,d.x})>>4, mxx=(std::max({a.x,b.x,d.x})+15)>>4;
      const int mny=std::min({a.y,b.y,d.y})>>4, mxy=(std::max({a.y,b.y,d.y})+15)>>4;
      if (mxx<sc0.x0||mnx>=sc0.x1||mxy<sc0.y0||mny>=sc0.y1) {
        ++st_.tri_setup_rej; return; }
      // Tile geometrico SAT (23/12, desenho proprio; ideia geral de
      // tile trivial-reject, nenhum codigo de terceiro): bbox cruza
      // o scissor mas o triangulo pode passar pelo canto sem cobrir
      // pixel nenhum -- pagava pipe+14 gradientes+span p/ cov=0.
      // Rejeita SO provado fora: p/ cada aresta orientada, o maximo
      // da funcao de aresta sobre os centros de pixel do retangulo
      // (bbox capado no scissor) fica abaixo do limiar de cobertura
      // (top-left 0, senao 1) => nenhum centro satisfaz w>=lim.
      // w linear => maximo num canto do retangulo. Area 0 nao
      // rejeita (caminho existente decide). HUD: pixel coberto tem
      // w>=lim nas 3 arestas por definicao, nunca rejeitado.
      // So bbox cruzando a borda: tri inteiro dentro do scissor com
      // cov=0 e subpixel raro e o SAT custaria em todo tri desenhado
      // (bench host: 20 rejeicoes/8000 no stream de combate).
      if (tri_sat_reject_enabled_ &&
          (mnx<sc0.x0||mxx>=sc0.x1||mny<sc0.y0||mxy>=sc0.y1)) {
        Vertex v0=a, v1=b, v2=d;
        auto edgef=[](const Vertex& p,const Vertex& q,int64_t px,int64_t py){
          return int64_t(q.x-p.x)*(py-p.y)-int64_t(q.y-p.y)*(px-p.x); };
        int64_t area=edgef(v0,v1,v2.x,v2.y);
        if (area<0) { std::swap(v1,v2); area=-area; }
        if (area>0) {
          const int rx0=std::max(sc0.x0,mnx), rx1=std::min(sc0.x1,mxx+1);
          const int ry0=std::max(sc0.y0,mny), ry1=std::min(sc0.y1,mxy+1);
          const Vertex* vs[3]={&v1,&v2,&v0};
          const Vertex* ve[3]={&v2,&v0,&v1};
          bool outside=false;
          for (int i=0;i<3 && !outside;++i) {
            const Vertex& p=*vs[i]; const Vertex& q=*ve[i];
            const int64_t lim=((q.y-p.y==0 && q.x-p.x>0)||q.y-p.y<0)?0:1;
            // coef de px = -(q.y-p.y); coef de py = (q.x-p.x)
            const int64_t px=int64_t((-(q.y-p.y))>0?rx1-1:rx0)*16+8;
            const int64_t py=int64_t((q.x-p.x)>0?ry1-1:ry0)*16+8;
            if (edgef(p,q,px,py)<lim) outside=true;
          }
          if (outside) { ++st_.tri_sat_rej; return; }
        }
      }
    }
    if (gpu_try_divert(a, b, d)) return;  // batch GPU T1/T3 (flag)
    flush_gpu_batch_cpu_prim(3);
    const uint64_t tri_w0 = st_.pipe.writes;
    emit_with_pipe(c, [&](auto& pipe) {
      if ((prim_ >> 4) & 1u) {
        if (strict_golden_) {
          TexVertex ta{a, vq_[0].u16, vq_[0].v16}, tb{b, vq_[1].u16, vq_[1].v16}, td{d, vq_[2].u16, vq_[2].v16};
          fill_textured_triangle(pipe, ta, tb, td, scissor(c), vram_, tex0_[c], tex0_[c].tfx == 0);
        } else {
          draw_textured_tri(pipe, c, a, b, d, iip);
        }
      } else {
        fill_triangle(pipe, a, b, d, scissor(c));
      }
    });
    if (!((prim_ >> 4) & 1u)) {  // flat: funil = escritos (sem sample)
      const uint64_t fw = st_.pipe.writes - tri_w0;
      st_.tri_cov += fw; st_.tri_shaded += fw; st_.tri_written += fw;
    }
  }

  // Triangulo texturizado (non-strict), opt 21/12/2026 meta Eden >=10fps:
  // gradientes fixed-point (sem double/pixel), early-z antes de amostrar
  // (z_rej=142k/present no combate), paleta modulada cacheada p/ flat
  // indexado (T4 do combate), sem stats por pixel. Semantica igual:
  // mesma cobertura edge/top-left, mesmo clamp UV, mesmo pipe no fim.
  template <class Pipe>
  void draw_textured_tri(Pipe& pipe, int c, Vertex a, Vertex b, Vertex d, bool iip) {
    // Iip cor constante (fila 8/8): gradientes de cor sao zero exatos,
    // flat/paleta modulada e bit-identico e pula modulate/px.
    if (iip && a.c.r==b.c.r && a.c.r==d.c.r && a.c.g==b.c.g && a.c.g==d.c.g &&
        a.c.b==b.c.b && a.c.b==d.c.b && a.c.a==b.c.a && a.c.a==d.c.a) {
      iip = false;
      ++st_.iip_const_tri;
    }
    const int64_t ax=a.x, ay=a.y, bx=b.x, by=b.y, dx=d.x, dy=d.y;  // 12.4
    // denom em 12.4^2; gradiente por pixel = dVal/dpx
    const int64_t denom=(by-dy)*(ax-dx)+(dx-bx)*(ay-dy);
    if (denom==0) return;
    const Scissor sc=scissor(c);
    const int minx=std::max(sc.x0, std::min({a.x,b.x,d.x})>>4), maxx=std::min(sc.x1-1,(std::max({a.x,b.x,d.x})+15)>>4);
    const int miny=std::max(sc.y0, std::min({a.y,b.y,d.y})>>4), maxy=std::min(sc.y1-1,(std::max({a.y,b.y,d.y})+15)>>4);
    if (minx>maxx||miny>maxy) return;
    // Sem __int128 (22/12, meta >=10fps Eden): __divti3 e libcall de
    // software no ARM emulado, 6-14x/tri x ~10k tri/present no combate.
    // int64 basta: coord 12.4 diff<=65535, u/v/cor diff<=2^27,
    // produto<=8.8e12, x16=1.4e14 << 9.2e18. Z clampado a 24 bits
    // abaixo (diff<<16<=1.1e12, produto<=7e16).
    const RecipDiv rd(denom);  // 14 gradientes, 1 reciproco
    const int64_t gx1=by-dy, gx2=dy-ay, gy1=dx-bx, gy2=ax-dx;
    auto grad16=[&](int64_t va,int64_t vb,int64_t vd)->int64_t{
      return rd.div((gx1*(va-vd)+gx2*(vb-vd))*16); };
    auto grad16y=[&](int64_t va,int64_t vb,int64_t vd)->int64_t{
      return rd.div((gy1*(va-vd)+gy2*(vb-vd))*16); };
    const int64_t gu_x=grad16(vq_[0].u16,vq_[1].u16,vq_[2].u16);
    const int64_t gu_y=grad16y(vq_[0].u16,vq_[1].u16,vq_[2].u16);
    const int64_t gv_x=grad16(vq_[0].v16,vq_[1].v16,vq_[2].v16);
    const int64_t gv_y=grad16y(vq_[0].v16,vq_[1].v16,vq_[2].v16);
    const int64_t za16=int64_t(std::min(a.z,0xFFFFFFu))<<16;
    const int64_t zb16=int64_t(std::min(b.z,0xFFFFFFu))<<16;
    const int64_t zd16=int64_t(std::min(d.z,0xFFFFFFu))<<16;
    const bool need_z=pipe.ztest||pipe.zwrite;
    const int64_t gz_x=need_z?grad16(za16,zb16,zd16):0;
    const int64_t gz_y=need_z?grad16y(za16,zb16,zd16):0;
    const Rgba8 flat=vq_[2].c;
    int64_t gc_x[4]={},gc_y[4]={};
    const int64_t c0[4]={int64_t(a.c.r)<<16,int64_t(a.c.g)<<16,int64_t(a.c.b)<<16,int64_t(a.c.a)<<16};
    // DECAL+tcc: modulate e identidade, gradientes de cor mortos.
    if (iip && !(tex0_[c].tfx==1 && tex0_[c].tcc)) {
      const int64_t c1[4]={int64_t(b.c.r)<<16,int64_t(b.c.g)<<16,int64_t(b.c.b)<<16,int64_t(b.c.a)<<16};
      const int64_t c2[4]={int64_t(d.c.r)<<16,int64_t(d.c.g)<<16,int64_t(d.c.b)<<16,int64_t(d.c.a)<<16};
      for(int i=0;i<4;++i){gc_x[i]=grad16(c0[i],c1[i],c2[i]);gc_y[i]=grad16y(c0[i],c1[i],c2[i]);}
    }
    Vertex v0=a,v1=b,v2=d;
    auto edge=[](const Vertex& p,const Vertex& q,int64_t px,int64_t py){
      return int64_t(q.x-p.x)*(py-p.y)-int64_t(q.y-p.y)*(px-p.x); };
    int64_t area=edge(v0,v1,v2.x,v2.y); if(!area) return;
    if(area<0) std::swap(v1,v2);
    auto tl=[](const Vertex& p,const Vertex& q){ int32_t ddx=q.x-p.x,ddy=q.y-p.y; return (ddy==0&&ddx>0)||ddy<0; };
    const bool t0=tl(v1,v2),t1=tl(v2,v0),t2=tl(v0,v1);
    const int tex_w=int(tex0_[c].width()), tex_h=int(tex0_[c].height());
    // origem: centro do pixel (minx,miny) relativo ao vertice a (12.4)
    const int64_t ox=int64_t(minx)*16+8-ax, oy=int64_t(miny)*16+8-ay;
    auto at=[&](int64_t va,int64_t gx,int64_t gy){ return va+(gx*ox+gy*oy)/16; };
    const int64_t u_row0=at(vq_[0].u16,gu_x,gu_y), v_row0=at(vq_[0].v16,gv_x,gv_y);
    const int64_t z_row0=at(za16,gz_x,gz_y);
    int64_t col_row0[4]; for(int i=0;i<4;++i) col_row0[i]=iip?at(c0[i],gc_x[i],gc_y[i]):c0[i];
    // paleta modulada flat indexado (mesmo cache do sprite fast)
    const bool indexed=(tex0_[c].psm==sw::PSMT8||tex0_[c].psm==sw::PSMT8H||
                        tex0_[c].psm==sw::PSMT4||tex0_[c].psm==sw::PSMT4HL||tex0_[c].psm==sw::PSMT4HH);
    uint32_t* pal=nullptr;
    const bool pal_raw = iip && indexed && clut_loaded_[c];
    if (pal_raw) pal = clut_[c].e;
    if (!iip && indexed && clut_loaded_[c]) {
      pal=get_pal(c,flat);
    }
    const uint32_t csa_eff=(tex0_[c].cpsm==0)?(tex0_[c].csa&15u):(tex0_[c].csa&31u);
    const uint16_t tbw=std::max<uint16_t>(1,tex0_[c].tbw);
    const bool early_z=pipe.ztest && !pipe.atest.enabled;

    // GPT 22/12: pipe especializado + span + LUT swizzle (combate).
    // Caso dominante: flat indexado T4/T8, FRAME CT32, Z24/Z32,
    // sem atest/fbmsk, blend ausente ou identidade (ALPHA=0xa).
    // Semantica identica ao pipe generico; span analitico evita
    // varrer bbox, LUT evita formula de swizzle por pixel (3x/px).
    {
      const AlphaEquation eq=decode_alpha(alpha_[c]);
      const bool blend_id=!pipe.abe || (eq.a==eq.b && eq.d==AlphaColorSel::Source);
      // 22/12 Switch: band_jobs=0 no combate -- direto exigia flat+sem
      // atest+sem blend+sem fbmsk e nada disparava. Agora iip (paleta
      // crua + modulacao por pixel), atest Keep, blend qualquer e
      // fbmsk entram com a mesma semantica do pipe generico.
      const bool atest_ok=!pipe.atest.enabled ||
          pipe.atest.fail_action==AlphaFailAction::Keep;
      // Direto fonte CT (meta <=33ms): tri CT32/CT24 caia no generico
      // serial (bbox inteiro, wrap+texel_rgba+pipe.put/px). Agora span
      // + LUT + bandas como indexado; alfa TEXA igual ao generico
      // (expand24, nao o |0xFF do sprite direto).
      const bool ct_src=(tex0_[c].psm==sw::PSMCT32||tex0_[c].psm==sw::PSMCT24);
      const bool direct=(pal||ct_src) && atest_ok &&
        psm_[c]==sw::PSMCT32 && (zpsm_[c]==sw::PSMZ24||zpsm_[c]==sw::PSMZ32) &&
        (tex0_[c].psm==sw::PSMT4||tex0_[c].psm==sw::PSMT8||ct_src) &&
        (pipe.zfunc!=DepthFunc::Never || !pipe.ztest);
      const int64_t bbox_all=int64_t(maxx-minx+1)*int64_t(maxy-miny+1);
      st_.tri_px_tfx[tex0_[c].tfx&3u]+=uint64_t(bbox_all);
      if (iip) st_.tri_px_iip+=uint64_t(bbox_all);
      if (pal_raw) st_.tri_px_palraw+=uint64_t(bbox_all);
      if (blend_id) st_.tri_px_blendid+=uint64_t(bbox_all);
      if (pipe.atest.enabled) st_.tri_px_atest+=uint64_t(bbox_all);
      if (ct_src) st_.tri_px_ct+=uint64_t(bbox_all);
      if (direct) st_.direct_px+=uint64_t(bbox_all);
      else { st_.generic_px+=uint64_t(bbox_all);
        const int rj = !(pal||ct_src) ? 0 : !atest_ok ? 1 :
          (psm_[c]!=sw::PSMCT32 || (zpsm_[c]!=sw::PSMZ24&&zpsm_[c]!=sw::PSMZ32) ||
           (tex0_[c].psm!=sw::PSMT4&&tex0_[c].psm!=sw::PSMT8&&!ct_src)) ? 2 : 3;
        st_.direct_reject[rj]+=uint64_t(bbox_all);
        if (rj==0) { if (indexed) st_.rej0_nocl+=uint64_t(bbox_all);
                     else st_.rej0_ct+=uint64_t(bbox_all); } }
      if (direct) {
        struct Luts{ uint16_t ct[32*64]; uint16_t zz[32*64]; uint16_t t4[128*128]; uint16_t t8[64*128];
          Luts(){ for(int y=0;y<32;++y)for(int x=0;x<64;++x){ct[y*64+x]=uint16_t(sw::off_ct32(1,x,y));zz[y*64+x]=uint16_t(sw::off_ct32(1,x,y,0x18));}
                  for(int y=0;y<128;++y)for(int x=0;x<128;++x)t4[y*128+x]=uint16_t(sw::off_t4(2,x,y));
                  for(int y=0;y<64;++y)for(int x=0;x<128;++x)t8[y*128+x]=uint16_t(sw::off_t8(2,x,y)); } };
        static const Luts lut;
        uint32_t* mem=vram_.data();
        const uint32_t fbw=std::max<uint32_t>(1,fbw_[c]);
        const uint32_t cbase=fbp_[c]*2048u, zbase=zbp_[c]*2048u;
        const bool is_t4=tex0_[c].psm==sw::PSMT4;
        const uint32_t tbase=tex0_[c].tbp0*(is_t4?512u:256u);
        const uint32_t pal_off=is_t4?csa_eff*16u:0u;
        const uint32_t* pal2=pal?pal+pal_off:nullptr; // idx<256, pal_off+idx<512
        const uint32_t sbase_ct=tex0_[c].tbp0*64u;  // fonte CT32/CT24
        const TfxId ct_tfxid=tfx_identity(tex0_[c].tfx,tex0_[c].tcc,flat);
        const uint32_t zmax=pipe.zmax;
        // Bandas horizontais (linhas disjuntas FB/Z, textura so leitura):
        // so draw grande e sem feedback tex==fb/z. Pool deadlock-safe.
        const int64_t bbox_px=int64_t(maxx-minx+1)*int64_t(maxy-miny+1);
        // tbp0 em blocos de 64 palavras, fbp/zbp em paginas de 2048:
        // comparar tbp0==fbp*32 (antes tbp0==fbp, guarda nunca disparava).
        // Overlap por faixa (fonte CT torna render-to-texture plausivel):
        // banda so se a regiao da textura nao cruza FB/Z; serial direto
        // mantem ordem do generico.
        const uint32_t src_pg0=tex0_[c].tbp0/32u;
        const uint32_t src_rows=ct_src?uint32_t((tex_h+31)/32)
            :is_t4?uint32_t((tex_h+127)/128):uint32_t((tex_h+63)/64);
        const uint32_t src_pg1=src_pg0+uint32_t(tbw)*src_rows;
        const uint32_t fb_pg1=fbp_[c]+fbw*16u, z_pg1=zbp_[c]+fbw*16u;
        const bool feedback=(src_pg0<fb_pg1&&fbp_[c]<src_pg1)||
                            (src_pg0<z_pg1&&zbp_[c]<src_pg1);
        // Bandas=6 no tri (meta <=33ms): span afunila (apice vs base),
        // claim dinamico 1a1 balanceia; sprite uniforme segue 3.
#ifdef __SWITCH__
        const int nbands=(bbox_px>=3072 && maxy-miny>=2 && !feedback)
            ? std::min(6,maxy-miny+1) : 1;
#else
        const int nbands=(bbox_px>=8192 && maxy-miny>=7 && !feedback)
            ? std::min(6,maxy-miny+1) : 1;
#endif
        // Wrap hoisted (meta <=33ms): modo/mascara 1x/tri, nao extrair
        // campos do CLAMP por pixel. REPEAT (dominante) = AND.
        const int wmode_u=int(clamp_[c]&3u), wmode_v=int((clamp_[c]>>2)&3u);
        const int wmn_u=int((clamp_[c]>>4)&0x3FFu), wmx_u=int((clamp_[c]>>14)&0x3FFu);
        const int wmn_v=int((clamp_[c]>>24)&0x3FFu), wmx_v=int((clamp_[c]>>34)&0x3FFu);
        auto wrap_u=[&](int v){ return wmode_u==0 ? v&(tex_w-1)
            : wmode_u==1 ? std::max(0,std::min(tex_w-1,v))
            : wmode_u==2 ? std::max(wmn_u,std::min(wmx_u,v)) : (v&wmn_u)|wmx_u; };
        auto wrap_v=[&](int v){ return wmode_v==0 ? v&(tex_h-1)
            : wmode_v==1 ? std::max(0,std::min(tex_h-1,v))
            : wmode_v==2 ? std::max(wmn_v,std::min(wmx_v,v)) : (v&wmn_v)|wmx_v; };
        // Tri especializado (meta <=33ms): estado vira template, branch
        // por pixel some (t4/raw/atest/blend-id/ztest). Semantica igual.
        const bool zge=pipe.zfunc==DepthFunc::Gequal, zgt=pipe.zfunc==DepthFunc::Greater;
        // Hoist estado/px (fila 8/8): mem[] pode aliasar pipe/tex0
        // aos olhos do compilador, entao abe/fbmsk/psm/tfx/flat eram
        // recarregados por pixel no loop direto. Locais = 1 load/tri.
        const bool tri_do_blend=pipe.abe&&!blend_id;
        const uint32_t tri_fbmsk=pipe.fbmsk;
        const bool tri_colclamp=pipe.colclamp, tri_pabe=pipe.pabe;
        const bool tri_ct24=tex0_[c].psm==sw::PSMCT24;
        const uint8_t tri_tfx=tex0_[c].tfx; const bool tri_tcc=tex0_[c].tcc;
        const AlphaEquation tri_eq=eq;
        const bool wrap_rep=(wmode_u==0&&wmode_v==0);
        const bool zwrite=pipe.zwrite;
        auto run_band_t=[&](auto t4c, auto prc, auto atc, auto blc, auto ztc, auto wrc, auto ctc, auto iipc){
          constexpr bool IsT4=decltype(t4c)::value, PalRaw=decltype(prc)::value;
          constexpr bool Atest=decltype(atc)::value, BlendId=decltype(blc)::value;
          constexpr bool Ztest=decltype(ztc)::value, WrapRR=decltype(wrc)::value;
          constexpr bool CtSrc=decltype(ctc)::value, Iip=decltype(iipc)::value;
        const uint8_t tfx_m=tex0_[c].tfx; const bool tcc_m=tex0_[c].tcc;
        auto modulate_col=[&](uint32_t rgba, const int64_t* colv){
          if (tfx_m==1 && tcc_m) return rgba;  // DECAL+tcc identidade, sem clamps/px
          // clamp branchless int32 (era 4x std::clamp int64/px) +
          // tfx/tcc hoisted (eram loads tex0_[c] por pixel, fila 8/8)
          auto cl=[](int64_t v)->uint32_t{
            const int32_t x=int32_t(v>>16);
            return uint32_t(x<0?0:x>255?255:x); };
          const uint32_t cr=cl(colv[0]), cg=cl(colv[1]);
          const uint32_t cb=cl(colv[2]), ca=cl(colv[3]);
          if (tfx_m==0) {
            const uint32_t m=modulate_rgba(rgba,cr|(cg<<8)|(cb<<16)|(ca<<24));
            return tcc_m?m:((m&0x00FFFFFFu)|(ca<<24));
          }
          if (tfx_m!=1 || !tcc_m)
            return apply_tfx(rgba,Rgba8{uint8_t(cr),uint8_t(cg),uint8_t(cb),uint8_t(ca)},
                             tfx_m,tcc_m);
          return rgba;  // DECAL+tcc = identidade
        };
        // EdgeBound 1x/tri (fila 8/8): cada banda refazia 3 init,
        // cada init com RecipDiv (divisao double) + 2 div -- ate 18
        // divisoes double por tri bandado, ~6,4k tri/present no
        // combate. Base em miny calculada 1x; banda copia e avanca
        // next() ate sua 1a linha (inteiro exato, mesmo B/frac/w).
        const int64_t eb_px0=int64_t(minx)*16+8, eb_py0=int64_t(miny)*16+8;
        const int64_t eb_dw[3]={-16LL*(v2.y-v1.y),-16LL*(v0.y-v2.y),-16LL*(v1.y-v0.y)};
        const int64_t eb_dwr[3]={16LL*(v2.x-v1.x),16LL*(v0.x-v2.x),16LL*(v1.x-v0.x)};
        EdgeBound eb_base[3];
        eb_base[0].init(edge(v1,v2,eb_px0,eb_py0),eb_dw[0],eb_dwr[0],t0?0:1);
        eb_base[1].init(edge(v2,v0,eb_px0,eb_py0),eb_dw[1],eb_dwr[1],t1?0:1);
        eb_base[2].init(edge(v0,v1,eb_px0,eb_py0),eb_dw[2],eb_dwr[2],t2?0:1);
        auto run_band=[&](int band, uint64_t& writes_local, uint64_t& zero_local, uint64_t* fine){
          const int rows=maxy-miny+1;
          const int by0=miny+rows*band/nbands, by1=miny+rows*(band+1)/nbands-1;
          // Span sem divisao/linha: EdgeBound Bresenham exato.
          // hi usa floor real (o trunc antigo incluia 1px
          // descoberto quando w==lim-1; generico exige w>=lim).
          EdgeBound eb[3]={eb_base[0],eb_base[1],eb_base[2]};
          for (int adv=by0-miny; adv>0; --adv) { eb[0].next(); eb[1].next(); eb[2].next(); }
          for(int y=by0;y<=by1;++y,eb[0].next(),eb[1].next(),eb[2].next()){
            int64_t lo=0, hi=int64_t(maxx-minx); bool empty=false;
            for(int i=0;i<3;++i){
              if(eb[i].mode==1) lo=std::max(lo,eb[i].B);
              else if(eb[i].mode==2) hi=std::min(hi,eb[i].B);
              else if(eb[i].empty()) empty=true; }
            if(empty||lo>hi) continue;
            const int xs=minx+int(lo), xe=minx+int(hi), ry=y-miny;
            int64_t u=u_row0+gu_y*ry+gu_x*lo, v=v_row0+gv_y*ry+gv_x*lo, z=z_row0+gz_y*ry+gz_x*lo;
            int64_t col[4]={};
            if constexpr(Iip) for(int i=0;i<4;++i) col[i]=col_row0[i]+gc_y[i]*ry+gc_x[i]*lo;
            const uint32_t crow=cbase+uint32_t(y>>5)*fbw*2048u;
            const uint32_t zrow=zbase+uint32_t(y>>5)*fbw*2048u;
            const uint16_t* clut_row=&lut.ct[(y&31)*64];  // Z = boff^0x600
            uint64_t rej=0; fine[0]+=uint64_t(xe-xs+1); // cov
            uint32_t page_key=~0u, page_base=0;
            // Iip em template (fila 8/8): flat nao paga 4 adds int64/px
            // nem o branch !iip da fonte CT; Gouraud identico.
            for(int x=xs;x<=xe;++x,u+=gu_x,v+=gv_x,z+=gz_x,
                col[0]+=Iip?gc_x[0]:0,col[1]+=Iip?gc_x[1]:0,
                col[2]+=Iip?gc_x[2]:0,col[3]+=Iip?gc_x[3]:0){
              const uint32_t zz=z<=0?0u:(z>=(int64_t(0xFFFFFFu)<<16)?0xFFFFFFu:uint32_t(z>>16));
              const uint32_t boff=uint32_t(x>>6)*2048u+clut_row[x&63];
              const uint32_t zidx=(zrow+(boff^0x600u))&(kVramWords-1u);
              const uint32_t zold=(Ztest||zwrite)?mem[zidx]:0u;  // sem z: nao le VRAM/px
              if constexpr(Ztest){ const uint32_t a=zz&zmax,b=zold&zmax;
                if(zge ? a<b : zgt ? a<=b : false) { ++rej; ++fine[1]; continue; } }
              const int iu=WrapRR?((int(u>>16)&wmn_u)|wmx_u):wrap_rep?int(u>>16)&(tex_w-1):wrap_u(int(u>>16));
              const int iv=WrapRR?((int(v>>16)&wmn_v)|wmx_v):wrap_rep?int(v>>16)&(tex_h-1):wrap_v(int(v>>16));
              uint32_t rgba;
              if constexpr(CtSrc){
                const uint32_t srow=sbase_ct+(uint32_t(iv>>5)*uint32_t(tbw)*2048u);
                uint32_t texel=mem[(srow+(uint32_t(iu>>6)*2048u)+lut.ct[(iv&31)*64+(iu&63)])&(kVramWords-1u)];
                if (tri_ct24) texel=expand24(texel,texa_);
                if constexpr(!Iip) rgba=ct_tfxid.id?apply_tfx_id(texel,ct_tfxid)
                             :apply_tfx(texel,flat,tri_tfx,tri_tcc);
                else rgba=modulate_col(texel,col);
              } else {
              uint32_t idx;
              if constexpr(IsT4){ const uint32_t pk=(uint32_t(iv>>7)<<8)|uint32_t(iu>>7);
                if(pk!=page_key){ page_key=pk; page_base=tbase+((uint32_t(iv>>7)*(tbw>>1)+uint32_t(iu>>7))*16384u); }
                const uint32_t ni=(page_base+lut.t4[(iv&127)*128+(iu&127)])&((kVramWords<<3)-1u);
                idx=(mem[ni>>3]>>((ni&7u)*4u))&0xFu; }
              else { const uint32_t pk=(uint32_t(iv>>6)<<8)|uint32_t(iu>>7);
                if(pk!=page_key){ page_key=pk; page_base=tbase+((uint32_t(iv>>6)*(tbw>>1)+uint32_t(iu>>7))*8192u); }
                const uint32_t bi=(page_base+lut.t8[(iv&63)*128+(iu&127)])&((kVramWords<<2)-1u);
                idx=(mem[bi>>2]>>((bi&3u)*8u))&0xFFu; }
              rgba=pal2[idx];
              if constexpr(PalRaw) rgba=modulate_col(rgba,col);
              }
              // sem zero-skip: rgba==0 opaco tem que escrever 0, pular
              // deixava frame anterior (ghosting, bug visual 22/12)
              if constexpr(Atest) if (!alpha_test_passes(pipe.atest.func,uint8_t(rgba>>24),pipe.atest.ref))
                { ++rej; ++fine[2]; continue; }  // fail_action Keep (garantido)
              const uint32_t cidx=(crow+boff)&(kVramWords-1u);
              if constexpr(BlendId) mem[cidx]=rgba;
              else {
                const uint32_t dst=mem[cidx];
                const uint32_t out=tri_do_blend
                    ? gs_alpha_blend_eq(rgba,dst,tri_eq,tri_colclamp,tri_pabe) : rgba;
                mem[cidx]=(out&~tri_fbmsk)|(dst&tri_fbmsk);
              }
              if(zwrite) mem[zidx]=(zold&~zmax)|(zz&zmax);
            }
            writes_local+=uint64_t(xe-xs+1)-rej;
          }
        };
        if (nbands<2) { uint64_t w=0,z=0,fine[3]={}; run_band(0,w,z,fine);
          st_.pipe.writes+=w; st_.pipe.zero_skip+=z;
          st_.tri_cov+=fine[0]; st_.tri_zrej+=fine[1]; st_.tri_arej+=fine[2];
          st_.tri_written+=w; st_.tri_shaded+=fine[0]-fine[1];
          if (pipe.ztest) st_.tri_zt+=fine[0];
          if (tri_do_blend) st_.tri_blend+=w; }
        else {
          ++st_.band_jobs; st_.band_px+=uint64_t(bbox_px);
          struct Ctx { decltype(run_band)* fn; uint64_t w[6]{}; uint64_t z[6]{};
                       uint64_t fine[6][3]{}; };
          Ctx ctx{&run_band};
          bands_.run(nbands, [](void* p,int b){ auto* c2=static_cast<Ctx*>(p);
            (*c2->fn)(b,c2->w[b],c2->z[b],c2->fine[b]); }, &ctx);
          for(int b=0;b<nbands;++b){ st_.pipe.writes+=ctx.w[b]; st_.pipe.zero_skip+=ctx.z[b];
            st_.tri_cov+=ctx.fine[b][0]; st_.tri_zrej+=ctx.fine[b][1];
            st_.tri_arej+=ctx.fine[b][2]; st_.tri_written+=ctx.w[b];
            st_.tri_shaded+=ctx.fine[b][0]-ctx.fine[b][1];
            if (pipe.ztest) st_.tri_zt+=ctx.fine[b][0];
            if (tri_do_blend) st_.tri_blend+=ctx.w[b]; }
          st_.band_worker=bands_.worker_bands(); st_.band_caller=bands_.caller_bands();
        }
        };
        {
          using std::integral_constant;
          const bool blid=blend_id && pipe.fbmsk==0;
          const bool wrr=(wmode_u==3&&wmode_v==3); // REGION_REPEAT 71,5% log
          auto disp=[&](auto t4c, auto prc, auto atc, auto ctc){
            auto d2=[&](auto blc, auto ztc){
              auto d3=[&](auto iipc){
                if (wrr) run_band_t(t4c,prc,atc,blc,ztc,integral_constant<bool,true>{},ctc,iipc);
                else run_band_t(t4c,prc,atc,blc,ztc,integral_constant<bool,false>{},ctc,iipc); };
              if (iip) d3(integral_constant<bool,true>{});
              else d3(integral_constant<bool,false>{}); };
            if (blid) { if (pipe.ztest) d2(integral_constant<bool,true>{},integral_constant<bool,true>{});
                        else d2(integral_constant<bool,true>{},integral_constant<bool,false>{}); }
            else { if (pipe.ztest) d2(integral_constant<bool,false>{},integral_constant<bool,true>{});
                   else d2(integral_constant<bool,false>{},integral_constant<bool,false>{}); } };
          auto disp2=[&](auto t4c, auto prc, auto ctc){
            if (pipe.atest.enabled) disp(t4c,prc,integral_constant<bool,true>{},ctc);
            else disp(t4c,prc,integral_constant<bool,false>{},ctc); };
          if (ct_src) disp2(integral_constant<bool,false>{},integral_constant<bool,false>{},integral_constant<bool,true>{});
          else if (is_t4) { if (pal_raw) disp2(integral_constant<bool,true>{},integral_constant<bool,true>{},integral_constant<bool,false>{});
                       else disp2(integral_constant<bool,true>{},integral_constant<bool,false>{},integral_constant<bool,false>{}); }
          else { if (pal_raw) disp2(integral_constant<bool,false>{},integral_constant<bool,true>{},integral_constant<bool,false>{});
                 else disp2(integral_constant<bool,false>{},integral_constant<bool,false>{},integral_constant<bool,false>{}); }
        }
        return;
      }
    }
    // Span analitico tambem no generico (meta <=33ms, GS-FINE
    // combate bbox 1,55M vs cov 458k/present): o direto ja usa
    // EdgeBound, mas tri fora do direto (FRAME CT24/Z16, atest
    // fail!=Keep, fonte T8H/CT16...) varria o bbox inteiro pagando
    // 3 edge int64 + 7 incrementos int64 por pixel DESCOBERTO.
    // Mesmo EdgeBound do direto: xs..xe por linha e exatamente o
    // conjunto w>=lim (top-left incluso), u/v/z/col inicializados
    // em lo com a mesma aritmetica inteira de avancar lo passos.
    // Toggle so p/ equivalencia/bench host (off = varredura antiga).
    { uint64_t gcov=0,gzrej=0; const uint64_t gw0=st_.pipe.writes;
    auto run_generic=[&](auto span_c){
      constexpr bool Span=decltype(span_c)::value;
      EdgeBound eb[3];
      if constexpr(Span){
        const int64_t px0=int64_t(minx)*16+8, py0=int64_t(miny)*16+8;
        eb[0].init(edge(v1,v2,px0,py0),-16LL*(v2.y-v1.y),16LL*(v2.x-v1.x),t0?0:1);
        eb[1].init(edge(v2,v0,px0,py0),-16LL*(v0.y-v2.y),16LL*(v0.x-v2.x),t1?0:1);
        eb[2].init(edge(v0,v1,px0,py0),-16LL*(v1.y-v0.y),16LL*(v1.x-v0.x),t2?0:1);
      }
    for(int y=miny;y<=maxy;++y){
      if constexpr(Span){ if(y>miny){ eb[0].next(); eb[1].next(); eb[2].next(); } }
      const int64_t py=int64_t(y)*16+8, px0=int64_t(minx)*16+8;
      int64_t w0=edge(v1,v2,px0,py),w1=edge(v2,v0,px0,py),w2=edge(v0,v1,px0,py);
      const int64_t dw0=-16LL*(v2.y-v1.y),dw1=-16LL*(v0.y-v2.y),dw2=-16LL*(v1.y-v0.y);
      const int ry=y-miny;
      int xs=minx, xe=maxx; int64_t lo=0;
      if constexpr(Span){
        int64_t hi=int64_t(maxx-minx); bool empty=false;
        for(int i=0;i<3;++i){
          if(eb[i].mode==1) lo=std::max(lo,eb[i].B);
          else if(eb[i].mode==2) hi=std::min(hi,eb[i].B);
          else if(eb[i].empty()) empty=true; }
        if(empty||lo>hi) continue;
        xs=minx+int(lo); xe=minx+int(hi);
        gcov+=uint64_t(xe-xs+1);
      }
      int64_t u=u_row0+gu_y*ry+gu_x*lo, v=v_row0+gv_y*ry+gv_x*lo, z=z_row0+gz_y*ry+gz_x*lo;
      int64_t col[4]; for(int i=0;i<4;++i) col[i]=col_row0[i]+gc_y[i]*ry+gc_x[i]*lo;
      for(int x=xs;x<=xe;++x,w0+=dw0,w1+=dw1,w2+=dw2,u+=gu_x,v+=gv_x,z+=gz_x,
          col[0]+=gc_x[0],col[1]+=gc_x[1],col[2]+=gc_x[2],col[3]+=gc_x[3]){
        if constexpr(!Span){
          if(!((w0>0||(w0==0&&t0))&&(w1>0||(w1==0&&t1))&&(w2>0||(w2==0&&t2)))) continue;
          ++gcov;
        }
        const uint32_t zz=z<=0?0u:(z>=(int64_t(0xFFFFFFFFu)<<16)?0xFFFFFFFFu:uint32_t(z>>16));
        if (early_z && !pipe.z_passes(zz&pipe.zmax, pipe.depth.get(x,y)&pipe.zmax)) { ++gzrej; continue; }
        int iu=int(u>>16), iv=int(v>>16);
        iu=wrap_coord(c,iu,tex_w,false); iv=wrap_coord(c,iv,tex_h,true);
        uint32_t rgba;
        if (pal) {
          const uint32_t idx=(tex0_[c].psm==sw::PSMT8)
              ? sw::rd8(vram_.data(),sw::t8_byte(tex0_[c].tbp0,tbw,uint32_t(iu),uint32_t(iv)))
              : (tex0_[c].psm==sw::PSMT4)
                    ? sw::rd4(vram_.data(),sw::t4_nibble(tex0_[c].tbp0,tbw,uint32_t(iu),uint32_t(iv)))
                    : sw::read_px(vram_.data(),tex0_[c].psm,tex0_[c].tbp0,tbw,uint32_t(iu),uint32_t(iv));
          rgba=(tex0_[c].psm==sw::PSMT8||tex0_[c].psm==sw::PSMT8H)?pal[idx&255u]:pal[(csa_eff*16u+idx)&511u];
          // pal_raw (iip, 32c03e9): paleta crua, modular por pixel
          // tambem no generico -- sem isso tri iip fora do direto
          // (FRAME CT24/Z16/atest) saia sem cor do vertice: HUD
          // azul virava branco/cinza (regressao bandas7).
          if (pal_raw) {
            const Rgba8 vc{uint8_t(std::clamp<int64_t>(col[0]>>16,0,255)),
                           uint8_t(std::clamp<int64_t>(col[1]>>16,0,255)),
                           uint8_t(std::clamp<int64_t>(col[2]>>16,0,255)),
                           uint8_t(std::clamp<int64_t>(col[3]>>16,0,255))};
            rgba=apply_tfx(rgba,vc,tex0_[c].tfx,tex0_[c].tcc);
          }
        } else {
          const uint32_t texel=texel_rgba(vram_.data(),tex0_[c].psm,tex0_[c].tbp0,tbw,
                                          uint32_t(iu),uint32_t(iv),clut_[c],tex0_[c].csa,tex0_[c].cpsm,texa_);
          const Rgba8 vc=iip?Rgba8{uint8_t(std::clamp<int64_t>(col[0]>>16,0,255)),
                                   uint8_t(std::clamp<int64_t>(col[1]>>16,0,255)),
                                   uint8_t(std::clamp<int64_t>(col[2]>>16,0,255)),
                                   uint8_t(std::clamp<int64_t>(col[3]>>16,0,255))}:flat;
          rgba=apply_tfx(texel,vc,tex0_[c].tfx,tex0_[c].tcc);
        }
        pipe.put(x,y,rgba,zz);
      }
    }
    };
    if (tri_generic_span_enabled_)
      run_generic(std::integral_constant<bool,true>{});
    else
      run_generic(std::integral_constant<bool,false>{});
    st_.tri_cov+=gcov; st_.tri_zrej+=gzrej; st_.tri_shaded+=gcov-gzrej;
    if (pipe.ztest) st_.tri_zt+=gcov;
    const uint64_t gw=st_.pipe.writes-gw0; st_.tri_written+=gw;
    if (pipe.abe) st_.tri_blend+=gw; }
  }

  void draw_point() {
    survey_note(1);
    flush_gpu_batch_cpu_prim(1);
    flush_pending_copy();
    ++work_seq_;
    if (!supported()) return;
    bump_clut_epoch();
    ++st_.prims;
    const int c = ctx();
    const Vertex p{vq_[0].x - ofx_[c], vq_[0].y - ofy_[c], vq_[0].c, vq_[0].z};
    emit_with_pipe(c, [&](auto& pipe) { fill_point(pipe, p, scissor(c)); });
  }

  void draw_line() {
    survey_note(2);
    flush_gpu_batch_cpu_prim(2);
    flush_pending_copy();
    ++work_seq_;
    if (!supported()) return;
    bump_clut_epoch();
    ++st_.prims;
    const int c = ctx();
    const bool iip = ((prim_ >> 3) & 1) != 0;
    const Vertex a{vq_[0].x - ofx_[c], vq_[0].y - ofy_[c], vq_[0].c, vq_[0].z};
    const Vertex b{vq_[1].x - ofx_[c], vq_[1].y - ofy_[c], vq_[1].c, vq_[1].z};
    emit_with_pipe(c, [&](auto& pipe) { fill_line(pipe, a, b, scissor(c), iip); });
  }

  // CLAMP wrap. WMS/WMT: 0=REPEAT,1=CLAMP,2=REGION_CLAMP,
  // 3=REGION_REPEAT. REGION_CLAMP: MIN..MAX e o retangulo.
  // REGION_REPEAT: MIN e a MASCARA e MAX e a ORIGEM do
  // sub-retangulo no atlas: coord = (v & MIN) | MAX (PCSX2
  // GSRendererHW: MINU restrito a mascara, MAXU offset).
  // 22/12 regressao Victor "bonecos/mapa sem textura": a 1a versao
  // invertia ((v & MAX) | MIN) e amostava texel quase constante.
  uint64_t clamp_[2] = {0, 0};
  struct WrapAxis { int mode, mn, mx, size;
    int apply(int v) const {
      switch (mode) {
        case 1: return std::max(0, std::min(size - 1, v));
        case 2: return std::max(mn, std::min(mx, v));
        case 3: return (v & mn) | mx;
        default: return v & (size - 1);
      }
    } };
  WrapAxis wrap_axis(int c, int size, bool is_v) const {
    const uint64_t cl = clamp_[c];
    return {int((cl >> (is_v ? 2 : 0)) & 3u),
            int((cl >> (is_v ? 24 : 4)) & 0x3FFu),
            int((cl >> (is_v ? 34 : 14)) & 0x3FFu), size};
  }
  int wrap_coord(int c, int v, int size, bool is_v) const {
    const uint64_t cl = clamp_[c];
    const int mode = int((cl >> (is_v ? 2 : 0)) & 3u);
    const int mn = int((cl >> (is_v ? 24 : 4)) & 0x3FFu);
    const int mx = int((cl >> (is_v ? 34 : 14)) & 0x3FFu);
    switch (mode) {
      case 1: return std::max(0, std::min(size - 1, v));
      case 2: return std::max(mn, std::min(mx, v));
      case 3: return (v & mn) | mx;
      default: return v & (size - 1);  // size = 1<<TW/TH, pow2
    }
  }

  struct QVertex { int32_t x, y; Rgba8 c; uint32_t z; int32_t u16, v16;
                   uint8_t fog = 255; };
  // Copia opaca grande diferida (fila 8/8, meta <=33ms): combate
  // sprite dst0 ~577k px/present = 2 copias fullscreen; se a 2a
  // sobrescreve o mesmo destino antes de qualquer leitura da 1a
  // (prim/xfer/CLUT/Present), a 1a e morta e nao executa. Sem
  // leitura entre, diferir e invisivel: flush materializa com o
  // estado snapshotado na captura. Qualifica so o caso provavel:
  // sprite TME fonte CT32/CT24 -> dst CT32/CT24, blend identidade,
  // fbmsk=0, atest off, sem ztest/zwrite, fonte disjunta do destino
  // (paginas), retangulo clipado >=32k px. Registrador comum nao
  // flush (setup entre copias e o padrao); CLUT load com cbp no
  // destino flush em write_reg. Present chama flush_pending_copy.
  struct StateSnap {
    uint32_t prim=0; QVertex vq[3]{}; int vn=0;
    uint32_t fbp[2]{}, fbw[2]{}, psm[2]{}, fbmsk[2]{};
    uint64_t alpha[2]{}, test[2]{}, clamp[2]{}, tex0_raw[2]{};
    bool zte[2]{}, zmsk[2]{}, tex_valid[2]{}, clut_loaded[2]{};
    uint8_t ztst[2]{}; uint32_t zbp[2]{}, zpsm[2]{};
    int32_t ofx[2]{}, ofy[2]{}, sx0[2]{}, sx1[2]{}, sy0[2]{}, sy1[2]{};
    Tex0 tex0[2]{}; Clut clut[2]{}; Texa texa{};
    uint64_t tex1[2]{}; uint32_t fogcol=0; uint8_t fog_f=255;
    bool pabe=false, colclamp=true; Rgba8 col{255,255,255,255};
    uint32_t col_q=0, st_s=0, st_t=0; uint16_t uv_u=0, uv_v=0;
  };
  StateSnap capture_state() const {
    StateSnap sn; sn.prim=prim_; sn.vn=vn_;
    for (int i=0;i<3;++i) sn.vq[i]=vq_[i];
    for (int i=0;i<2;++i) {
      sn.fbp[i]=fbp_[i]; sn.fbw[i]=fbw_[i]; sn.psm[i]=psm_[i];
      sn.fbmsk[i]=fbmsk_[i]; sn.alpha[i]=alpha_[i]; sn.test[i]=test_[i];
      sn.clamp[i]=clamp_[i]; sn.tex0_raw[i]=tex0_raw_[i];
      sn.zte[i]=zte_[i]; sn.zmsk[i]=zmsk_[i]; sn.tex_valid[i]=tex_valid_[i];
      sn.clut_loaded[i]=clut_loaded_[i]; sn.ztst[i]=ztst_[i];
      sn.zbp[i]=zbp_[i]; sn.zpsm[i]=zpsm_[i];
      sn.ofx[i]=ofx_[i]; sn.ofy[i]=ofy_[i];
      sn.sx0[i]=sx0_[i]; sn.sx1[i]=sx1_[i]; sn.sy0[i]=sy0_[i]; sn.sy1[i]=sy1_[i];
      sn.tex0[i]=tex0_[i]; sn.clut[i]=clut_[i]; sn.tex1[i]=tex1_[i];
    }
    sn.fogcol=fogcol_; sn.fog_f=fog_f_;
    sn.texa=texa_; sn.pabe=pabe_; sn.colclamp=colclamp_; sn.col=col_;
    sn.col_q=col_q_; sn.st_s=st_s_; sn.st_t=st_t_; sn.uv_u=uv_u_; sn.uv_v=uv_v_;
    return sn;
  }
  void restore_state(const StateSnap& sn) {
    prim_=sn.prim; vn_=sn.vn;
    for (int i=0;i<3;++i) vq_[i]=sn.vq[i];
    for (int i=0;i<2;++i) {
      fbp_[i]=sn.fbp[i]; fbw_[i]=sn.fbw[i]; psm_[i]=sn.psm[i];
      fbmsk_[i]=sn.fbmsk[i]; alpha_[i]=sn.alpha[i]; test_[i]=sn.test[i];
      clamp_[i]=sn.clamp[i]; tex0_raw_[i]=sn.tex0_raw[i];
      zte_[i]=sn.zte[i]; zmsk_[i]=sn.zmsk[i]; tex_valid_[i]=sn.tex_valid[i];
      clut_loaded_[i]=sn.clut_loaded[i]; ztst_[i]=sn.ztst[i];
      zbp_[i]=sn.zbp[i]; zpsm_[i]=sn.zpsm[i];
      ofx_[i]=sn.ofx[i]; ofy_[i]=sn.ofy[i];
      sx0_[i]=sn.sx0[i]; sx1_[i]=sn.sx1[i]; sy0_[i]=sn.sy0[i]; sy1_[i]=sn.sy1[i];
      tex0_[i]=sn.tex0[i]; clut_[i]=sn.clut[i]; tex1_[i]=sn.tex1[i];
    }
    fogcol_=sn.fogcol; fog_f_=sn.fog_f;
    texa_=sn.texa; pabe_=sn.pabe; colclamp_=sn.colclamp; col_=sn.col;
    col_q_=sn.col_q; st_s_=sn.st_s; st_t_=sn.st_t; uv_u_=sn.uv_u; uv_v_=sn.uv_v;
  }
  // Retangulo clipado se o sprite atual qualifica p/ diferir; px<0 nao.
  int64_t defer_qualify(int& rx0, int& ry0, int& rx1, int& ry1) const {
    if (strict_golden_ || !((prim_ >> 4) & 1u) || ((prim_ >> 7) & 1u)) return -1;
    const int c = ctx();
    if (!tex_valid_[c]) return -1;
    const uint32_t src = tex0_[c].psm, dst = psm_[c];
    if (src != sw::PSMCT32 && src != sw::PSMCT24) return -1;
    if (dst != sw::PSMCT32 && dst != sw::PSMCT24) return -1;
    if (fbmsk_[c] != 0 || zte_[c] || !zmsk_[c]) return -1;
    if (test_[c] & 0xFFF80000u) return -1;  // bits unsupported do supported()
    // Retangulo/tamanho antes dos decodes (fila 8/8): defer_qualify
    // roda p/ todo sprite e quase nenhum tem >=32k px.
    const int32_t ax = vq_[0].x - ofx_[c], bx = vq_[1].x - ofx_[c];
    const int32_t ay = vq_[0].y - ofy_[c], by = vq_[1].y - ofy_[c];
    auto cov_lo = [](int32_t v) { return int((v - 8 + 15) >> 4); };
    auto cov_hi = [](int32_t v) { return int((v + 8) >> 4); };
    const Scissor sc = scissor(c);
    rx0 = std::max(cov_lo(std::min(ax,bx)), sc.x0);
    rx1 = std::min(cov_hi(std::max(ax,bx)), sc.x1);
    ry0 = std::max(cov_lo(std::min(ay,by)), sc.y0);
    ry1 = std::min(cov_hi(std::max(ay,by)), sc.y1);
    if (rx1 <= rx0 || ry1 <= ry0) return -1;
    const int64_t px = int64_t(rx1 - rx0) * int64_t(ry1 - ry0);
    if (px < 32768) return -1;
    if (decode_alpha_test(test_[c]).enabled) return -1;
    if ((prim_ >> 6) & 1u) {
      if (!colclamp_ || pabe_ || !valid_alpha_equation(alpha_[c])) return -1;
      const AlphaEquation eq = decode_alpha(alpha_[c]);
      if (!(eq.a == eq.b && eq.d == AlphaColorSel::Source)) return -1;
    }
    // Fonte disjunta do destino em paginas (conservador, sem wrap):
    // executar depois nao pode ler o que a propria copia escreveu,
    // e sobrescrever nao pode mudar a fonte da copia nova.
    const uint32_t tbw = std::max<uint16_t>(1, tex0_[c].tbw);
    const uint32_t fbw = std::max<uint32_t>(1, fbw_[c]);
    // Paginas pelo retangulo UV amostrado (textura 1024x1024 inteira
    // estourava o range e nada qualificava). Wrap com bound exato
    // (fila 8/8): REGION_REPEAT/CLAMP desqualificava a copia toda;
    // o intervalo amostrado de cada modo e fechado -- REPEAT satura
    // na textura, CLAMP/REGION_CLAMP grampeia os extremos,
    // REGION_REPEAT vive em [MAX, MAX|MIN] (mascara|origem).
    auto sampled = [](int lo, int hi, int mode, int mn, int mx, int size,
                      int& s_lo, int& s_hi) {
      if (mode == 3) {
        // Mascara contigua (63/127/255/511/1023) sem cruzar periodo:
        // intervalo exato; senao bound cheio [MAX, MAX|MIN].
        if (lo >= 0 && hi > lo && (mn & (mn + 1)) == 0 && (mx & mn) == 0 &&
            (lo & ~mn) == ((hi - 1) & ~mn)) {
          s_lo = mx | (lo & mn); s_hi = (mx | ((hi - 1) & mn)) + 1; return; }
        s_lo = mx; s_hi = (mx | mn) + 1; return; }
      if (mode == 2) {
        s_lo = std::max(mn, std::min(mx, lo));
        s_hi = std::max(mn, std::min(mx, hi - 1)) + 1; return; }
      if (mode == 1) {
        s_lo = std::max(0, std::min(size - 1, lo));
        s_hi = std::max(0, std::min(size - 1, hi - 1)) + 1; return; }
      if (hi - lo >= size) { s_lo = 0; s_hi = size; return; }  // REPEAT
      s_lo = lo & (size - 1); s_hi = s_lo + (hi - lo);
      if (s_hi > size) { s_lo = 0; s_hi = size; }  // cruza a borda: tudo
    };
    int u_lo, u_hi, v_lo, v_hi;
    sampled(std::min(vq_[0].u16, vq_[1].u16) >> 16,
            std::max(vq_[0].u16, vq_[1].u16) >> 16,
            int(clamp_[c] & 3u), int((clamp_[c] >> 4) & 0x3FFu),
            int((clamp_[c] >> 14) & 0x3FFu), int(tex0_[c].width()),
            u_lo, u_hi);
    sampled(std::min(vq_[0].v16, vq_[1].v16) >> 16,
            std::max(vq_[0].v16, vq_[1].v16) >> 16,
            int((clamp_[c] >> 2) & 3u), int((clamp_[c] >> 24) & 0x3FFu),
            int((clamp_[c] >> 34) & 0x3FFu), int(tex0_[c].height()),
            v_lo, v_hi);
    if (u_hi <= u_lo || v_hi <= v_lo) return -1;
    const uint32_t src0 = tex0_[c].tbp0 / 32u +
        uint32_t(v_lo >> 5) * tbw + uint32_t(u_lo >> 6);
    const uint32_t src1 = tex0_[c].tbp0 / 32u +
        uint32_t(std::max(0, v_hi - 1) >> 5) * tbw +
        uint32_t(std::max(0, u_hi - 1) >> 6) + 1u;
    const uint32_t dst0 = fbp_[c] + uint32_t(std::max(0, ry0) >> 5) * fbw +
                          uint32_t(std::max(0, rx0) >> 6);
    const uint32_t dst1 = fbp_[c] + uint32_t(std::max(0, ry1 - 1) >> 5) * fbw +
                          uint32_t(std::max(0, rx1 - 1) >> 6) + 1u;
    if (src1 + ((tex0_[c].tbp0 % 32u) ? 1u : 0u) > 512u || dst1 > 512u) return -1;  // rt11 spill
    if (src0 < dst1 && dst0 < src1) return -1;
    return px;
  }
  void draw_sprite() {
    const GpuDecision dec = survey_note(2);
    // Sprite T2 (const/texop CT32, blend identidade, HUD fora):
    // desvia antes de defer/dedup. Copia pendente materializa
    // antes p/ manter o invariante pending x batch nunca
    // coexistem (ordem de prim). Flag off/sem sink/strict: conta
    // no gate e segue o caminho CPU intacto (defer inclusive).
    if (dec.eligible && !gpu_replaying_ && !executing_deferred_) {
      if (!strict_golden_ && gpu_tier_enabled_[dec.tier] && gpu_sink_)
        flush_pending_copy();
      if (gpu_try_divert_sprite(dec)) {
        const int c = ctx();
        ++work_seq_; dedup_valid_ = false;
        bump_clut_epoch();
        ++st_.prims;
        note_prim(6, vq_[0].x - ofx_[c], vq_[0].y - ofy_[c],
                  vq_[1].x - ofx_[c], vq_[1].y - ofy_[c]);
        return;
      }
    }
    flush_gpu_batch_cpu_prim(2);
    int rx0, ry0, rx1, ry1;
    const int64_t dpx = executing_deferred_ ? -1
        : defer_qualify(rx0, ry0, rx1, ry1);
    if (dpx >= 0) {
      const int c = ctx();
      const bool supersedes = pending_valid_ &&
          pend_fbp_ == fbp_[c] && pend_psm_ == psm_[c] &&
          pend_fbw_ == std::max<uint32_t>(1, fbw_[c]) &&
          rx0 <= pend_x0_ && ry0 <= pend_y0_ &&
          rx1 >= pend_x1_ && ry1 >= pend_y1_;
      if (pending_valid_ && !supersedes) flush_pending_copy();
      if (supersedes) st_.defer_drop_px += uint64_t(pend_px_);
      pending_ = capture_state();
      pending_valid_ = true;
      pend_fbp_ = fbp_[c]; pend_psm_ = psm_[c];
      pend_fbw_ = std::max<uint32_t>(1, fbw_[c]);
      pend_dst_end_ = pend_fbp_ + uint32_t(std::max(0, ry1 - 1) >> 5) * pend_fbw_ +
                      uint32_t(std::max(0, rx1 - 1) >> 6) + 1u;
      pend_x0_ = rx0; pend_y0_ = ry0; pend_x1_ = rx1; pend_y1_ = ry1;
      pend_px_ = dpx;
      ++st_.prims;
      note_prim(6, vq_[0].x - ofx_[c], vq_[0].y - ofy_[c],
                vq_[1].x - ofx_[c], vq_[1].y - ofy_[c]);
      ++work_seq_; dedup_valid_ = false;
      return;
    }
    flush_pending_copy();
    const bool tr = hud_covers(2);
    const uint32_t before = tr ? hud_pixel() : 0;
    if ((++timing_n_ & 63u) != 0) { draw_sprite_counted(); if (tr) hud_record(before, 2); return; }
    const uint64_t ts0 = now_us();
    draw_sprite_counted();
    st_.t_sprite_us += (now_us() - ts0) * 64u;  // amostrado 1/64
    if (tr) hud_record(before, 2);
  }
  void draw_sprite_counted() {  // spr_written = delta pipe.writes
    const uint64_t w0 = st_.pipe.writes;
    draw_sprite_inner();
    st_.spr_written += st_.pipe.writes - w0;
  }
  void draw_sprite_inner() {
    if (!supported()) return;
    bump_clut_epoch();
    if (!executing_deferred_) ++st_.prims;  // diferida contou na captura
    const int c = ctx();
    const int32_t ax = vq_[0].x - ofx_[c], bx = vq_[1].x - ofx_[c];
    const int32_t ay = vq_[0].y - ofy_[c], by = vq_[1].y - ofy_[c];
    const int32_t x0 = std::min(ax, bx), x1 = std::max(ax, bx);
    const int32_t y0 = std::min(ay, by), y1 = std::max(ay, by);
    if (!executing_deferred_) note_prim(6, ax, ay, bx, by);
    // Cobertura por centro de pixel + meio-pixel (Gemini half-texel):
    // tile do logo termina em x1=255.5 e o proximo comeca em 256.0;
    // centro 255.5 e a borda e as duas regras excluiam a coluna 255
    // (cortes pretos guest 255/319/383/447 no NAMCO, eden-gemini
    // frame-t382). cov_hi=(v+8)>>4 inclui a coluna do meio-pixel;
    // x1 inteiro (256.0) nao ganha coluna extra.
    auto cov_lo = [](int32_t v) { return int((v - 8 + 15) >> 4); };
    auto cov_hi = [](int32_t v) { return int((v + 8) >> 4); };
    const int cov_x0 = cov_lo(x0), cov_x1 = cov_hi(x1);
    const int cov_y0 = cov_lo(y0), cov_y1 = cov_hi(y1);
    const int64_t cov_px_all=int64_t(std::max(0,cov_x1-cov_x0))*int64_t(std::max(0,cov_y1-cov_y0));
    st_.spr_try+=uint64_t(cov_px_all);
    { const int64_t bp=cov_px_all;
      if (bp>=8192) { st_.spr_big_dst[fbp_[c]==0?0:fbp_[c]==210?1:fbp_[c]==140?2:3]+=uint64_t(bp);
        const uint32_t sp=tex0_[c].tbp0/32u;
        st_.spr_big_src[sp==350?0:sp==0?1:2]+=uint64_t(bp);
        // Sequencia das copias grandes (copia morta <=33ms): quem
        // copia p/ onde, em que ordem, com que blend -- decide o
        // skip provado sem chute (dst0 pode ser cena viva ou morta).
        BigSprTrace& bt = st_.big_trace[st_.big_trace_n & 255u];
        ++st_.big_trace_n;
        bt.seq = st_.prims; bt.prim = prim_; bt.ctx = uint32_t(c);
        bt.fbp = fbp_[c]; bt.psm = psm_[c];
        bt.tbp0 = tex0_[c].tbp0; bt.texpsm = tex0_[c].psm;
        bt.vc1 = pack(vq_[1].c);
        bt.alpha_reg = uint32_t(alpha_[c]); bt.test_reg = uint32_t(test_[c]);
        bt.x0 = cov_x0; bt.y0 = cov_y0; bt.x1 = cov_x1; bt.y1 = cov_y1;
        bt.u0 = vq_[0].u16 >> 16; bt.v0 = vq_[0].v16 >> 16;
        bt.u1 = vq_[1].u16 >> 16; bt.v1 = vq_[1].v16 >> 16;
        bt.fbw = fbw_[c]; bt.fbmsk = fbmsk_[c];
        bt.zbp = zbp_[c]; bt.zpsm = zpsm_[c];
        bt.zflags = (zmsk_[c] ? 1u : 0u) | (zte_[c] ? 2u : 0u);
        bt.tbw = tex0_[c].tbw;
        bt.texdim = tex0_[c].width() | (tex0_[c].height() << 16);
        bt.tfx_tcc = tex0_[c].tfx | (tex0_[c].tcc ? 256u : 0u);
        bt.clamp = clamp_[c];
        const Scissor bsc = scissor(c);
        bt.scx0 = bsc.x0; bt.scy0 = bsc.y0; bt.scx1 = bsc.x1; bt.scy1 = bsc.y1; } }

    // Sprite pequeno: qualify do dedup exige cov>=8192, entao o
    // prologo inteiro (decode alpha/atest + paginas) era custo fixo
    // pago p/ cair no else. Else identico: invalida dedup.
    if (cov_px_all < 8192) { ++work_seq_; dedup_valid_ = false; }
    // Dedup provado (meta <=33ms, overdraw): sprite identico repetido
    // sem NENHUM trabalho GS entre (tri/linha/ponto/xfer/sprite nao
    // qualificado incrementam work_seq_; escrita de registrador nao
    // muda VRAM e o estado final entra na assinatura) e no-op exato
    // se blend ausente/identidade, atest off/Keep e fonte nao
    // sobrepoe destino. Assinatura completa comparada, sem hash.
    else {
      const AlphaEquation eq_d = decode_alpha(alpha_[c]);
      const bool abe_d = ((prim_ >> 6) & 1u) != 0;
      const bool blend_id_d = !abe_d || (eq_d.a == eq_d.b && eq_d.d == AlphaColorSel::Source);
      const AlphaTestConfig at_d = decode_alpha_test(test_[c]);
      // Overlap pela regiao AMOSTRADA (uv), nao textura inteira:
      // copia fullscreen fonte pags 350-489 vs dst210 210-349 nao
      // sobrepoe (altura cheia 1024 dava falso positivo).
      const int u_lo = std::max(0, std::min(vq_[0].u16, vq_[1].u16) >> 16);
      const int u_hi = std::max(0, std::max(vq_[0].u16, vq_[1].u16) >> 16);
      const int v_lo = std::max(0, std::min(vq_[0].v16, vq_[1].v16) >> 16);
      const int v_hi = std::max(0, std::max(vq_[0].v16, vq_[1].v16) >> 16);
      const uint32_t tbw_d = std::max<uint16_t>(1, tex0_[c].tbw);
      const uint32_t src_pg = tex0_[c].tbp0 / 32u +
          uint32_t(v_lo >> 5) * tbw_d + uint32_t(u_lo >> 6);
      const uint32_t src_end = tex0_[c].tbp0 / 32u +
          uint32_t(v_hi >> 5) * tbw_d + uint32_t(u_hi >> 6) + 1u;
      const uint32_t dst_rows = uint32_t(std::max(0, cov_y1 - cov_y0) + 31) / 32u;
      const uint32_t dst_end = fbp_[c] + std::max<uint32_t>(1, fbw_[c]) * dst_rows;
      const uint32_t z_end = zbp_[c] + std::max<uint32_t>(1, fbw_[c]) * dst_rows;
      const bool wrap_pg = src_end > 512u || dst_end > 512u;
      const bool overlap = ((prim_ >> 4) & 1u) && (wrap_pg ||
          (src_pg < dst_end && fbp_[c] < src_end) ||
          (!zmsk_[c] && src_pg < z_end && zbp_[c] < src_end) ||
          ((tex0_[c].psm == sw::PSMT8 || tex0_[c].psm == sw::PSMT4 ||
            tex0_[c].psm == sw::PSMT8H || tex0_[c].psm == sw::PSMT4HL ||
            tex0_[c].psm == sw::PSMT4HH) &&
           tex0_[c].cbp / 32u < dst_end && fbp_[c] < tex0_[c].cbp / 32u + 1u));
      const int64_t cov_px = int64_t(std::max(0, cov_x1 - cov_x0)) *
                             int64_t(std::max(0, cov_y1 - cov_y0));
      const bool qualify = !strict_golden_ && blend_id_d && !overlap &&
          cov_px >= 8192 &&
          (!at_d.enabled || at_d.fail_action == AlphaFailAction::Keep);
      if (qualify) {
        const uint64_t sig[24] = {
          prim_, fbp_[c], fbw_[c], psm_[c], fbmsk_[c], zbp_[c], zpsm_[c],
          test_[c], alpha_[c], tex0_raw_[c], clamp_[c],
          clut_content_gen_[c] ^ (uint64_t(tex0_[c].cbp) |
              (uint64_t(tex0_[c].psm) << 14) | (uint64_t(tex0_[c].csa) << 20) |
              (uint64_t(tex0_[c].cpsm) << 25) | (uint64_t(tex0_[c].tfx) << 29) |
              (uint64_t(tex0_[c].tcc) << 31) | (uint64_t(tex0_[c].cld) << 32)),
          uint64_t(uint32_t(ax)) | (uint64_t(uint32_t(ay)) << 32),
          uint64_t(uint32_t(bx)) | (uint64_t(uint32_t(by)) << 32),
          uint64_t(uint32_t(vq_[0].u16)) | (uint64_t(uint32_t(vq_[0].v16)) << 32),
          uint64_t(uint32_t(vq_[1].u16)) | (uint64_t(uint32_t(vq_[1].v16)) << 32),
          pack(vq_[0].c) | (uint64_t(pack(vq_[1].c)) << 32),
          uint64_t(vq_[0].z) | (uint64_t(vq_[1].z) << 32),
          uint64_t(uint32_t(sx0_[c])) | (uint64_t(uint32_t(sy0_[c])) << 32),
          uint64_t(uint32_t(sx1_[c])) | (uint64_t(uint32_t(sy1_[c])) << 32),
          uint64_t(uint32_t(ofx_[c])) | (uint64_t(uint32_t(ofy_[c])) << 32),
          (zte_[c] ? 1u : 0u) | (zmsk_[c] ? 2u : 0u) | (pabe_ ? 4u : 0u) |
              (colclamp_ ? 8u : 0u),
          uint64_t(texa_.ta0) | (uint64_t(texa_.ta1) << 8) | (texa_.aem ? 1ull << 16 : 0),
          uint64_t(c),
        };
        if (dedup_valid_ && dedup_seq_ == work_seq_ &&
            std::memcmp(sig, dedup_sig_, sizeof(sig)) == 0) {
          st_.dedup_skip_px += uint64_t(std::max(0, cov_x1 - cov_x0)) *
                               uint64_t(std::max(0, cov_y1 - cov_y0));
          return;
        }
        std::memcpy(dedup_sig_, sig, sizeof(sig));
        dedup_seq_ = work_seq_;
        dedup_valid_ = true;
      } else {
        ++work_seq_;
        dedup_valid_ = false;
      }
    }

    // Copia morta provada (meta <=33ms): sprite fonte==destino
    // (tbp0==fbp*32), UV==XY 1:1 alinhado, TFX/blend identidade,
    // sem fbmsk/atest e Z mascarado (zte pode estar ligado: z pass
    // escreve o mesmo valor, z fail mantem).
    // CORRECAO DE PREMISSA 23/12 (log p6ac, candidato 3e0ffa77):
    // as tiras 64x448 NAO sao esta copia. prim=0x206 = sprite +
    // CTXT, TME=0: sprite de cor constante vc=0x80000000 (alfa
    // 0x80, rgb 0), tbp0=0/texpsm=0x1/uv=640,448 sao residuo de
    // registrador, nao fonte. O corte 9771263 (zte/zmsk) era
    // correto mas irrelevante p/ elas; dead_copy=0 pelo gate 0.
    // dead_rej[] conta o 1o gate que recusa (px, sprite>=8k) p/
    // nunca mais chutar qual gate barrou.
    if (!strict_golden_) {
      const uint64_t dpx_w = cov_px_all >= 8192 ? uint64_t(cov_px_all) : 0;
      auto drej = [&](int gate) { st_.dead_rej[gate] += dpx_w; };
      if (!((prim_ >> 4) & 1u)) drej(0);
      else if (tex0_[c].tbp0 != fbp_[c] * 32u) drej(1);
      else if (tex0_[c].tbw != fbw_[c]) drej(2);
      else if (int(tex0_[c].width()) < cov_x1 ||
               int(tex0_[c].height()) < cov_y1) drej(3);
      else if (!((tex0_[c].psm == sw::PSMCT32 || tex0_[c].psm == sw::PSMCT24) &&
                 (psm_[c] == sw::PSMCT32 || psm_[c] == sw::PSMCT24))) drej(4);
      else if (fbmsk_[c] != 0 || !zmsk_[c]) drej(5);
      else if ((ax & 15) != 0 || (bx & 15) != 0 || (ay & 15) != 0 ||
               (by & 15) != 0 ||
               (vq_[0].u16 & 0xFFFF) != 0 || (vq_[1].u16 & 0xFFFF) != 0 ||
               (vq_[0].v16 & 0xFFFF) != 0 || (vq_[1].v16 & 0xFFFF) != 0) drej(6);
      else if ((vq_[0].u16 >> 16) != (ax >> 4) ||
               (vq_[1].u16 >> 16) != (bx >> 4) ||
               (vq_[0].v16 >> 16) != (ay >> 4) ||
               (vq_[1].v16 >> 16) != (by >> 4)) drej(7);
      else {
        const AlphaEquation eq_s = decode_alpha(alpha_[c]);
        const bool abe_s = ((prim_ >> 6) & 1u) != 0;
        const bool blend_id_s = !abe_s || (eq_s.a == eq_s.b && eq_s.d == AlphaColorSel::Source);
        const AlphaTestConfig at_s = decode_alpha_test(test_[c]);
        const TfxId tfxid_s = tfx_identity(tex0_[c].tfx, tex0_[c].tcc, vq_[1].c);
        // dst24 preserva o byte alfa da palavra: identidade de RGB
        // basta; dst32 exige alfa identidade tambem (a_force=-1).
        if (blend_id_s && tfxid_s.id &&
            (psm_[c] == sw::PSMCT24 || tfxid_s.a_force < 0) &&
            (!at_s.enabled || at_s.fail_action == AlphaFailAction::Keep)) {
          st_.dead_copy_px += uint64_t(std::max(0, cov_x1 - cov_x0)) *
                              uint64_t(std::max(0, cov_y1 - cov_y0));
          return;
        }
        drej(8);
      }
    }

    // Rev B Gemini: caminho rapido sprite texturizado opaco (sem pipe/divisao por pixel).
    if (sprite_fast_enabled_ && !strict_golden_ && ((prim_ >> 4) & 1u)) {
      const AlphaTestConfig atest = decode_alpha_test(test_[c]);
      const bool abe = ((prim_ >> 6) & 1u) != 0;
      const bool use_z = zte_[c] || !zmsk_[c];
      const uint32_t keep = fbmsk_[c];
      if (!abe && keep == 0 && !use_z && !atest.enabled) {
        ++st_.sprite_fast_paths;
        const int x_start = cov_x0, x_end = cov_x1;
        const int y_start = cov_y0, y_end = cov_y1;
        const int dx = std::max(1, x_end - x_start);
        const int dy = std::max(1, y_end - y_start);
        const int tex_w = static_cast<int>(tex0_[c].width());
        const int tex_h = static_cast<int>(tex0_[c].height());
        const Scissor sc = scissor(c);
        const int cx0 = std::max(x_start, sc.x0);
        const int cx1 = std::min(x_end, sc.x1);
        const int cy0 = std::max(y_start, sc.y0);
        const int cy1 = std::min(y_end, sc.y1);
        if (cx0 >= cx1 || cy0 >= cy1) return;
        const uint32_t dst_bp = fbp_[c] * 32u;
        const uint32_t dst_bw = std::max<uint32_t>(1u, fbw_[c]);
        const uint32_t dst_psm = psm_[c];
        const uint32_t cr = vq_[1].c.r, cg = vq_[1].c.g, cb = vq_[1].c.b, ca = vq_[1].c.a;
        (void)cr; (void)cg; (void)cb; (void)ca;
        uint32_t u_table_buf[1280]; const int uw = cx1 - cx0; if (uw > 1280) return; uint32_t* u_table = u_table_buf;
        // opt fps: passo incremental (era divisao int64/coluna)
        const int64_t fw_u = std::max<int64_t>(1, int64_t(x1) - x0);
        const int64_t du_u = int64_t(vq_[ax < bx ? 1 : 0].u16) - vq_[ax < bx ? 0 : 1].u16;
        const int64_t step_u = du_u * 16 / fw_u;
        int64_t tu_acc = int64_t(vq_[ax < bx ? 0 : 1].u16) +
            du_u * (int64_t(cx0) * 16 + 8 - (ax < bx ? ax : bx)) / fw_u;
        { const WrapAxis wu = wrap_axis(c, tex_w, false);
          const int64_t u_lo = std::min(vq_[0].u16, vq_[1].u16), u_hi = std::max(vq_[0].u16, vq_[1].u16);
          for (int x = cx0; x < cx1; ++x, tu_acc += step_u) {
            // Gemini: half-texel/tile span — centro do pixel nunca amostra
            // a coluna do tile vizinho (corte preto de 1px a cada 64px no
            // logo, pior em sprite espelhado: divisao trunca p/ zero).
            int64_t tu16 = tu_acc;
            if (u_hi > u_lo) tu16 = std::max<int64_t>(u_lo, std::min<int64_t>(u_hi - 1, tu16));
            u_table[x - cx0] = static_cast<uint32_t>(wu.apply(int(tu16 >> 16)));
          } }
        // Paleta modulada 1x/sprite (indexada): pixel vira index+lookup.
        const bool indexed = (tex0_[c].psm == sw::PSMT8 || tex0_[c].psm == sw::PSMT8H ||
                              tex0_[c].psm == sw::PSMT4 || tex0_[c].psm == sw::PSMT4HL ||
                              tex0_[c].psm == sw::PSMT4HH);
        uint32_t* pal = (indexed && clut_loaded_[c]) ? get_pal(c, vq_[1].c) : pal_cache_[c][0];
        const uint32_t csa_eff = (tex0_[c].cpsm == 0) ? (tex0_[c].csa & 15u) : (tex0_[c].csa & 31u);
        const bool dst16 = (dst_psm == sw::PSMCT16 || dst_psm == sw::PSMCT16S);
        // opt fps: LUT swizzle nos dois casos dominantes do combate:
        // copia fullscreen CT32->CT16S (286k px/present) e sprite
        // indexado T4/T8 -> CT32. Semantica = loop generico abaixo.
        {
          const uint32_t src_psm = tex0_[c].psm;
          const bool blit16 = !indexed && (src_psm==sw::PSMCT32||src_psm==sw::PSMCT24) &&
                              (dst_psm==sw::PSMCT16S || dst_psm==sw::PSMCT24);
          const bool idx32 = indexed && clut_loaded_[c] &&
                             (dst_psm==sw::PSMCT32 || dst_psm==sw::PSMCT24) &&
                             (src_psm==sw::PSMT4||src_psm==sw::PSMT8);
          // Cinza combate copia140 (22/12): a copia fullscreen p/
          // 140/CT16S e o buffer de exibicao do PS2, mas o Present
          // exibe o FRAME0/CT32 (140 lavado max136 nunca vai pra tela
          // e nenhum tex0 amostra de 140: tbp0 log sem 4480). Pular a
          // copia corta ~1,1M writes/present no combate.
          if (blit16 && dst_psm==sw::PSMCT16S && fbp_[c]==140u) {
            if (copy140_skip_allowed_) {
              st_.pipe.copy140_skip+=uint64_t(cx1-cx0)*uint64_t(cy1-cy0);
              return;
            }
            st_.pipe.rt72_copy140_exec +=
                uint64_t(cx1-cx0)*uint64_t(cy1-cy0);
          }
          if (blit16 || idx32) {
            struct Luts{ uint16_t ct[32*64]; uint16_t c16[64*64]; uint16_t t4[128*128]; uint16_t t8[64*128];
              Luts(){ for(int y=0;y<32;++y)for(int x=0;x<64;++x)ct[y*64+x]=uint16_t(sw::off_ct32(1,x,y));
                      for(int y=0;y<64;++y)for(int x=0;x<64;++x)c16[y*64+x]=uint16_t(sw::off_ct16(1,x,y,true));
                      for(int y=0;y<128;++y)for(int x=0;x<128;++x)t4[y*128+x]=uint16_t(sw::off_t4(2,x,y));
                      for(int y=0;y<64;++y)for(int x=0;x<128;++x)t8[y*128+x]=uint16_t(sw::off_t8(2,x,y)); } };
            static const Luts lut;
            uint32_t* mem=vram_.data();
            const uint16_t tbw=std::max<uint16_t>(1,tex0_[c].tbw);
            const uint32_t sbase=tex0_[c].tbp0*64u;
            const uint32_t dbase=fbp_[c]*2048u;
            const bool is_t4=src_psm==sw::PSMT4;
            const uint32_t tbase=tex0_[c].tbp0*(is_t4?512u:256u);
            uint64_t nz=0;
            // Bandas p/ sprite grande (22/12): writes 4,46M/present no
            // combate, maioria sprite serial. Linhas disjuntas, textura
            // so leitura; sem feedback tex==fb.
            const int64_t spr_px=int64_t(cx1-cx0)*int64_t(cy1-cy0);
            st_.sprite_px+=uint64_t(spr_px);
            const TfxId tfxid=tfx_identity(tex0_[c].tfx,tex0_[c].tcc,vq_[1].c);
            if (blit16 && dst_psm==sw::PSMCT24 && tfxid.id && spr_px>=1024) {
              const int64_t lin=try_linear_sprite_copy(c,cx0,cx1,cy0,cy1,
                  u_table,ay,by,y0,y1,-2);
              if (lin>=0) {
                st_.pipe.fast_writes+=lin; st_.pipe.writes+=lin;
                st_.pipe.wr_fbp[fbp_[c]==0?0:fbp_[c]==140?1:fbp_[c]==210?2:3]+=lin;
                return;
              }
            }
            const bool spr_feedback=tex0_[c].tbp0==fbp_[c]*32u||tex0_[c].tbp0==zbp_[c]*32u;
#ifdef __SWITCH__
            // Bandas sprite 6 em draw grande (fila 8/8): claim dinamico
            // corta a cauda (worker atrasado segurava 1/3 do sprite);
            // draw medio segue 3 p/ nao pagar claim por banda miuda.
            const int spr_nbands=(spr_px>=2048 && cy1-cy0>=3 && !spr_feedback)
                ? std::min(spr_px>=16384?6:3,cy1-cy0) : 1;
#else
            const int spr_nbands=(spr_px>=6144 && cy1-cy0>=6 && !spr_feedback)
                ? std::min(spr_px>=16384?6:3,(cy1-cy0)/4) : 1;
#endif
            auto spr_band=[&](int band, uint64_t& nz_local, uint64_t& zero_local){
            const int rows=cy1-cy0;
            const int by0=cy0+rows*band/spr_nbands, by1=cy0+rows*(band+1)/spr_nbands;
            VSpanAcc vacc; vacc.init(vq_[ay<by?0:1].v16,
                int64_t(vq_[ay<by?1:0].v16)-vq_[ay<by?0:1].v16,
                int64_t(by0)*16+8-(ay<by?ay:by), int64_t(y1)-y0);
            for (int y=by0;y<by1;++y,vacc.next()) {
              int64_t tv16=vacc.cur();
              const int64_t vlo=std::min(vq_[0].v16,vq_[1].v16),vhi=std::max(vq_[0].v16,vq_[1].v16);
              if (vhi>vlo) tv16=std::max<int64_t>(vlo,std::min<int64_t>(vhi-1,tv16));
              const uint32_t vv=uint32_t(wrap_coord(c,int(tv16>>16),tex_h,true));
              if (blit16 && dst_psm==sw::PSMCT24) {
                const uint32_t srow=sbase+(vv>>5)*uint32_t(tbw)*2048u;
                const uint16_t* sl=&lut.ct[(vv&31u)*64u];
                const uint32_t drow=dbase+uint32_t(y>>5)*dst_bw*2048u;
                const uint16_t* dl=&lut.ct[(y&31)*64];
                if (tfxid.id && src_psm==sw::PSMCT32) {
                  // copia identidade: sem branch/tfx por pixel
                  for (int x=cx0;x<cx1;++x) {
                    const uint32_t uu=u_table[x-cx0];
                    const uint32_t texel=mem[(srow+(uu>>6)*2048u+sl[uu&63u])&(kVramWords-1u)];
                    uint32_t& w=mem[(drow+uint32_t(x>>6)*2048u+dl[x&63])&(kVramWords-1u)];
                    w=(w&0xFF000000u)|(texel&0xFFFFFFu);
                  }
                } else for (int x=cx0;x<cx1;++x) {
                  const uint32_t uu=u_table[x-cx0];
                  uint32_t texel=mem[(srow+(uu>>6)*2048u+sl[uu&63u])&(kVramWords-1u)];
                  if (src_psm==sw::PSMCT24) texel=(texel&0x00FFFFFFu)|0xFF000000u;
                  const uint32_t rgba=tfxid.id?apply_tfx_id(texel,tfxid)
                      :apply_tfx(texel,vq_[1].c,tex0_[c].tfx,tex0_[c].tcc);
                  uint32_t& w=mem[(drow+uint32_t(x>>6)*2048u+dl[x&63])&(kVramWords-1u)];
                  w=(w&0xFF000000u)|(rgba&0xFFFFFFu);
                }
              } else if (blit16) {
                const uint32_t srow=sbase+(vv>>5)*uint32_t(tbw)*2048u;
                const uint16_t* sl=&lut.ct[(vv&31u)*64u];
                const uint32_t drow=fbp_[c]*4096u+uint32_t(y>>6)*dst_bw*4096u;
                const uint16_t* dl=&lut.c16[(y&63)*64];
                for (int x=cx0;x<cx1;++x) {
                  const uint32_t uu=u_table[x-cx0];
                  uint32_t texel=mem[(srow+(uu>>6)*2048u+sl[uu&63u])&(kVramWords-1u)];
                  if (src_psm==sw::PSMCT24) texel=(texel&0x00FFFFFFu)|0xFF000000u;
                  const uint32_t rgba=tfxid.id?apply_tfx_id(texel,tfxid)
                      :apply_tfx(texel,vq_[1].c,tex0_[c].tfx,tex0_[c].tcc);
                  const uint32_t half=(drow+uint32_t(x>>6)*4096u+dl[x&63])&((kVramWords<<1)-1u);
                  const uint32_t sh=(half&1u)*16u;
                  mem[half>>1]=(mem[half>>1]&~(0xFFFFu<<sh))|(pack16(rgba)<<sh);
                }
              } else {
                const uint32_t drow=dbase+uint32_t(y>>5)*dst_bw*2048u;
                const uint16_t* dl=&lut.ct[(y&31)*64];
                uint32_t page_key=~0u, page_base=0;
                for (int x=cx0;x<cx1;++x) {
                  const uint32_t uu=u_table[x-cx0];
                  uint32_t idx;
                  if (is_t4) { const uint32_t pk=(vv>>7)<<8|(uu>>7);
                    if (pk!=page_key){ page_key=pk; page_base=tbase+((vv>>7)*(tbw>>1)+(uu>>7))*16384u; }
                    const uint32_t ni=(page_base+lut.t4[(vv&127u)*128u+(uu&127u)])&((kVramWords<<3)-1u);
                    idx=(mem[ni>>3]>>((ni&7u)*4u))&0xFu; }
                  else { const uint32_t pk=(vv>>6)<<8|(uu>>7);
                    if (pk!=page_key){ page_key=pk; page_base=tbase+((vv>>6)*(tbw>>1)+(uu>>7))*8192u; }
                    const uint32_t bi=(page_base+lut.t8[(vv&63u)*128u+(uu&127u)])&((kVramWords<<2)-1u);
                    idx=(mem[bi>>2]>>((bi&3u)*8u))&0xFFu; }
                  const uint32_t rgba=is_t4?pal[(csa_eff*16u+idx)&511u]:pal[idx&255u];
                  // sem zero-skip (ghosting): escreve 0; sem nz/px (stats)
                  uint32_t& w=mem[(drow+uint32_t(x>>6)*2048u+dl[x&63])&(kVramWords-1u)];
                  w = dst_psm==sw::PSMCT24 ? ((w&0xFF000000u)|(rgba&0xFFFFFFu)) : rgba;
                }
              }
            }
            };
            if (spr_nbands<2) { uint64_t zl=0; spr_band(0,nz,zl); st_.pipe.zero_skip+=zl; }
            else {
              ++st_.sprite_band_jobs;
              struct SCtx { decltype(spr_band)* fn; uint64_t nz[6]{}; uint64_t z[6]{}; };
              SCtx sctx{&spr_band};
              bands_.run(spr_nbands, [](void* pp,int b){ auto* c2=static_cast<SCtx*>(pp);
                (*c2->fn)(b,c2->nz[b],c2->z[b]); }, &sctx);
              for(int b=0;b<spr_nbands;++b){ nz+=sctx.nz[b]; st_.pipe.zero_skip+=sctx.z[b]; }
              st_.band_worker=bands_.worker_bands(); st_.band_caller=bands_.caller_bands();
            }
            const uint64_t fast_n=uint64_t(cx1-cx0)*uint64_t(cy1-cy0);
            st_.pipe.fast_writes+=fast_n; st_.pipe.writes+=fast_n;
            st_.pipe.fast_rgb_nz+=nz; st_.pipe.writes_rgb_nz+=nz;
            st_.pipe.wr_fbp[fbp_[c]==0?0:fbp_[c]==140?1:fbp_[c]==210?2:3]+=fast_n;
            return;
          }
        }
        // Fast fora de blit16/idx32 (fila 8/8): CT32->CT32 opaco,
        // fonte CT16/T8H/T4H, indexado->CT16 caiam no loop serial
        // abaixo (formula swizzle/px) sem nunca chegar ao direto
        // bandado/templado/linear. Desvia sprite grande p/ o direto
        // (equiv host direto==generico); so com paginas fonte/destino
        // disjuntas (prova conservadora textura inteira) p/ banda nao
        // ler o que outra banda escreveu -- overlap segue serial.
        {
          const int64_t fpx = int64_t(cx1 - cx0) * int64_t(cy1 - cy0);
          if (fpx >= 2048) {
            const uint32_t tbw_p = std::max<uint16_t>(1, tex0_[c].tbw);
            const uint32_t src_rows = (tex0_[c].height() + 31u) / 32u;
            const uint32_t src0 = tex0_[c].tbp0 / 32u;
            const uint32_t src1 = src0 + tbw_p * src_rows;
            const uint32_t dst_rows = uint32_t((std::max(0, cy1 - 1) >> 5) -
                                               (std::max(0, cy0) >> 5) + 1);
            const uint32_t dst0 = fbp_[c] +
                uint32_t(std::max(0, cy0) >> 5) * dst_bw;
            const uint32_t dst1 = dst0 + dst_bw * dst_rows;
            const bool disjoint = src1 <= 512u && dst1 <= 512u &&
                (src1 <= dst0 || dst1 <= src0);
            if (disjoint &&
                draw_sprite_direct(c, ax, bx, ay, by,
                                   cov_x0, cov_x1, cov_y0, cov_y1)) {
              st_.fast_direct_px += uint64_t(fpx);
              return;
            }
          }
        }
        uint64_t fast_rgb_nz_local = 0;
        VSpanAcc vacc; vacc.init(vq_[ay<by?0:1].v16,
            int64_t(vq_[ay<by?1:0].v16)-vq_[ay<by?0:1].v16,
            int64_t(cy0)*16+8-(ay<by?ay:by), int64_t(y1)-y0);
        for (int y = cy0; y < cy1; ++y, vacc.next()) {
          int64_t tv16 = vacc.cur();
          const int64_t v_lo = std::min(vq_[0].v16, vq_[1].v16), v_hi = std::max(vq_[0].v16, vq_[1].v16);
          if (v_hi > v_lo) tv16 = std::max<int64_t>(v_lo, std::min<int64_t>(v_hi - 1, tv16));
          const int tv = int(tv16 >> 16);
          const uint32_t vv = static_cast<uint32_t>(wrap_coord(c, tv, tex_h, true));
          for (int x = cx0; x < cx1; ++x) {
            const uint32_t uu = u_table[x - cx0];
            uint32_t rgba;
            if (indexed && clut_loaded_[c]) {
              const uint16_t tbw = std::max<uint16_t>(1, tex0_[c].tbw);
              const uint32_t idx = (tex0_[c].psm == sw::PSMT8)
                  ? sw::rd8(vram_.data(), sw::t8_byte(tex0_[c].tbp0, tbw, uu, vv))
                  : (tex0_[c].psm == sw::PSMT4)
                        ? sw::rd4(vram_.data(), sw::t4_nibble(tex0_[c].tbp0, tbw, uu, vv))
                        : sw::read_px(vram_.data(), tex0_[c].psm, tex0_[c].tbp0, tbw, uu, vv);
              rgba = (tex0_[c].psm == sw::PSMT8 || tex0_[c].psm == sw::PSMT8H)
                         ? pal[idx & 255u] : pal[(csa_eff * 16u + idx) & 511u];
            } else {
              const uint32_t texel = sample_via_e9(c, uu, vv);
              rgba = apply_tfx(texel, vq_[1].c, tex0_[c].tfx, tex0_[c].tcc);
            }
            if(rgba&0xFFFFFFu)++fast_rgb_nz_local;
            // BUG corrigido: destino CT16/CT16S exige pack16 (write_px grava
            // sub-palavra crua); passar RGBA32 gravava so R|G<<8 = preto/linhas.
            if (dst_psm == sw::PSMCT32) {
              vram_.data()[sw::ct32_word(dst_bp, dst_bw, uint32_t(x), uint32_t(y))] = rgba;
            } else if (dst_psm == sw::PSMCT24) {
              uint32_t& w = vram_.data()[sw::ct32_word(dst_bp, dst_bw, uint32_t(x), uint32_t(y))];
              w = (w & 0xFF000000u) | (rgba & 0xFFFFFFu);
            } else if (dst16) {
              sw::wr16(vram_.data(),
                       sw::ct16_half(dst_bp, dst_bw, uint32_t(x), uint32_t(y),
                                     dst_psm == sw::PSMCT16S),
                       pack16(rgba));
            } else {
              sw::write_px(vram_.data(), dst_psm, dst_bp, dst_bw,
                           static_cast<uint32_t>(x), static_cast<uint32_t>(y), rgba);
            }
          }
        }
        const uint64_t fast_n = uint64_t(cx1-cx0) * uint64_t(cy1-cy0);
        st_.pipe.fast_writes += fast_n; st_.pipe.writes += fast_n;
        st_.pipe.fast_rgb_nz += fast_rgb_nz_local; st_.pipe.writes_rgb_nz += fast_rgb_nz_local;
        st_.pipe.wr_fbp[fbp_[c]==0?0:fbp_[c]==140?1:fbp_[c]==210?2:3] += fast_n;
        return;
      }
    }

    if (try_const_sprite_fill(c, cov_x0, cov_x1, cov_y0, cov_y1)) return;
    if (draw_sprite_direct(c, ax, bx, ay, by, cov_x0, cov_x1, cov_y0, cov_y1)) return;
    { const Scissor sc0 = scissor(c);
      const int64_t gw = std::min(cov_x1, sc0.x1) - std::max(cov_x0, sc0.x0);
      const int64_t gh = std::min(cov_y1, sc0.y1) - std::max(cov_y0, sc0.y0);
      if (gw > 0 && gh > 0) { st_.sprite_px += uint64_t(gw * gh);
                              st_.spr_generic_px += uint64_t(gw * gh); } }
    emit_with_pipe(c, [&](auto& pipe) {
      if ((prim_ >> 4) & 1u) {
        if (strict_golden_) {
          Vertex va{ax, ay, vq_[0].c, vq_[0].z}, vb{bx, by, vq_[1].c, vq_[1].z};
          Vertex vc{bx, ay, vq_[1].c, vq_[1].z}, vd{ax, by, vq_[0].c, vq_[0].z};
          TexVertex ta{va, vq_[0].u16, vq_[0].v16}, tb{vb, vq_[1].u16, vq_[1].v16};
          TexVertex tc{vc, vq_[1].u16, vq_[0].v16}, td{vd, vq_[0].u16, vq_[1].v16};
          fill_textured_triangle(pipe, ta, tc, tb, scissor(c), vram_, tex0_[c], tex0_[c].tfx == 0);
          fill_textured_triangle(pipe, ta, tb, td, scissor(c), vram_, tex0_[c], tex0_[c].tfx == 0);
        } else {
          const int x_start = cov_x0, x_end = cov_x1;
          const int y_start = cov_y0, y_end = cov_y1;
          const int tex_w = static_cast<int>(tex0_[c].width());
          const int tex_h = static_cast<int>(tex0_[c].height());
          const Scissor sc = scissor(c);
          const int cx0=std::max(x_start,sc.x0), cx1=std::min(x_end,sc.x1);
          const int cy0=std::max(y_start,sc.y0), cy1=std::min(y_end,sc.y1);
          if (cx0>=cx1||cy0>=cy1) return;
          // opt fps: u_table 1x/sprite (era divisao int64 por pixel)
          uint32_t u_table_buf[1280]; if (cx1-cx0>1280) return;
          const int64_t fw_u=std::max<int64_t>(1,int64_t(x1)-x0);
          const int64_t du_u=int64_t(vq_[ax<bx?1:0].u16)-vq_[ax<bx?0:1].u16;
          const int64_t step_u=du_u*16/fw_u;
          int64_t tu_acc=int64_t(vq_[ax<bx?0:1].u16)+du_u*(int64_t(cx0)*16+8-(ax<bx?ax:bx))/fw_u;
          for (int x=cx0;x<cx1;++x,tu_acc+=step_u){
            int64_t tu16=tu_acc;
            const int64_t lo=std::min(vq_[0].u16,vq_[1].u16),hi=std::max(vq_[0].u16,vq_[1].u16);
            if (hi>lo) tu16=std::max<int64_t>(lo,std::min<int64_t>(hi-1,tu16));
            u_table_buf[x-cx0]=uint32_t(wrap_coord(c,int(tu16>>16),tex_w,false));
          }
          const bool indexed=(tex0_[c].psm==sw::PSMT8||tex0_[c].psm==sw::PSMT8H||
                              tex0_[c].psm==sw::PSMT4||tex0_[c].psm==sw::PSMT4HL||tex0_[c].psm==sw::PSMT4HH);
          uint32_t* pal=nullptr;
          if (indexed && clut_loaded_[c]) {
            pal=get_pal(c,vq_[1].c);
          }
          const uint32_t csa_eff=(tex0_[c].cpsm==0)?(tex0_[c].csa&15u):(tex0_[c].csa&31u);
          const uint16_t tbw=std::max<uint16_t>(1,tex0_[c].tbw);
          const bool early_z=pipe.ztest && !pipe.atest.enabled;
          VSpanAcc vacc; vacc.init(vq_[ay<by?0:1].v16,
              int64_t(vq_[ay<by?1:0].v16)-vq_[ay<by?0:1].v16,
              int64_t(cy0)*16+8-(ay<by?ay:by), int64_t(y1)-y0);
          for (int y=cy0;y<cy1;++y,vacc.next()){
            int64_t tv16=vacc.cur();
            const int64_t lo=std::min(vq_[0].v16,vq_[1].v16),hi=std::max(vq_[0].v16,vq_[1].v16);
            if (hi>lo) tv16=std::max<int64_t>(lo,std::min<int64_t>(hi-1,tv16));
            const uint32_t vv=uint32_t(wrap_coord(c,int(tv16>>16),tex_h,true));
            for (int x=cx0;x<cx1;++x){
              if (early_z && !pipe.z_passes(vq_[1].z&pipe.zmax,pipe.depth.get(x,y)&pipe.zmax)) continue;
              const uint32_t uu=u_table_buf[x-cx0];
              uint32_t rgba;
              if (pal) {
                const uint32_t idx=(tex0_[c].psm==sw::PSMT8)
                    ? sw::rd8(vram_.data(),sw::t8_byte(tex0_[c].tbp0,tbw,uu,vv))
                    : (tex0_[c].psm==sw::PSMT4)
                          ? sw::rd4(vram_.data(),sw::t4_nibble(tex0_[c].tbp0,tbw,uu,vv))
                          : sw::read_px(vram_.data(),tex0_[c].psm,tex0_[c].tbp0,tbw,uu,vv);
                rgba=(tex0_[c].psm==sw::PSMT8||tex0_[c].psm==sw::PSMT8H)?pal[idx&255u]:pal[(csa_eff*16u+idx)&511u];
              } else {
                rgba=apply_tfx(sample_via_e9(c,uu,vv),vq_[1].c,tex0_[c].tfx,tex0_[c].tcc);
              }
              pipe.put(x,y,rgba,vq_[1].z);
            }
          }
        }
      } else {
        fill_sprite(pipe, cov_x0, cov_y0, cov_x1, cov_y1, vq_[1].c, scissor(c), vq_[1].z);
      }
    });
  }

  // Copia linear de paginas (meta <=33ms, fila 8/8): sprite
  // CT32/CT24 -> CT24/CT32 1:1 (uu=x+ox, vv=y+oy), alinhado a pagina
  // (x mult 64, y mult 32): origem e destino tem o MESMO swizzle,
  // entao cada faixa de 32 linhas e um segmento contiguo de palavras
  // -- loop sequencial vetorizavel em vez de 2 LUTs + endereco/px
  // (copia fullscreen 640x448 do combate/filme). tbw pode diferir de
  // fbw (stride da faixa muda, segmento continua contiguo).
  // alpha_mode: -2 preserva alfa do destino (CT24), -1 copia alfa da
  // fonte, >=0 forca alfa (fast, estado simples garantido pelo
  // chamador); -3 = estado completo do direto (blend/atest fail
  // actions/fbmsk/tfx/ztest/zwrite Z24/Z32): era o gate lin_gate do
  // log -- a copia fullscreen pagava swizzle/px so por ter blend ou
  // z ligado. Z tem swizzle com bloco ^0x18: por bloco de 64 palavras
  // o Z correspondente e o bloco permutado, ainda sequencial.
  // Retorna writes no FB (>=0) ou -1 = nao aplicavel. Overlap
  // fonte/destino/Z e wrap de VRAM recusam (ordem importa).
  int64_t try_linear_sprite_copy(int c, int cx0, int cx1, int cy0, int cy1,
                                  const uint32_t* u_table, int32_t ay, int32_t by,
                                  int32_t y0, int32_t y1, int alpha_mode) {
    const int w = cx1 - cx0, h = cy1 - cy0;
    if (w <= 0 || h <= 0) return -1;
    if ((cx0 & 63) || (w & 63) || (cy0 & 31) || (h & 31)) {
      st_.lin_rej[0] += uint64_t(w) * uint64_t(h); return -1; }
    const uint32_t tbw = std::max<uint16_t>(1, tex0_[c].tbw);
    const uint32_t fbw = std::max<uint32_t>(1, fbw_[c]);
    const int ox = int(u_table[0]) - cx0;
    if (((cx0 + ox) & 63) || cx0 + ox < 0) { st_.lin_rej[2] += uint64_t(w)*uint64_t(h); return -1; }
    for (int x = 0; x < w; ++x)
      if (int(u_table[x]) != cx0 + x + ox) {
        st_.lin_rej[2] += uint64_t(w)*uint64_t(h); return -1; }
    const int tex_h = int(tex0_[c].height());
    int oy = 0;
    VSpanAcc vacc; vacc.init(vq_[ay<by?0:1].v16,
        int64_t(vq_[ay<by?1:0].v16)-vq_[ay<by?0:1].v16,
        int64_t(cy0)*16+8-(ay<by?ay:by), int64_t(y1)-y0);
    for (int y = cy0; y < cy1; ++y, vacc.next()) {
      int64_t tv16 = vacc.cur();
      const int64_t vlo = std::min(vq_[0].v16, vq_[1].v16),
                    vhi = std::max(vq_[0].v16, vq_[1].v16);
      if (vhi > vlo) tv16 = std::max<int64_t>(vlo, std::min<int64_t>(vhi - 1, tv16));
      const int vv = wrap_coord(c, int(tv16 >> 16), tex_h, true);
      if (y == cy0) { oy = vv - cy0; if (((cy0 + oy) & 31) || cy0 + oy < 0) { st_.lin_rej[2] += uint64_t(w)*uint64_t(h); return -1; } }
      else if (vv != y + oy) { st_.lin_rej[2] += uint64_t(w)*uint64_t(h); return -1; }
    }
    // Estado completo (-3): mesma semantica do sprite direto.
    const bool full = alpha_mode == -3;
    const bool abe = ((prim_ >> 6) & 1u) != 0;
    const AlphaEquation eq = decode_alpha(alpha_[c]);
    const bool blend_id = !abe || (eq.a == eq.b && eq.d == AlphaColorSel::Source);
    const AlphaTestConfig atest = decode_alpha_test(test_[c]);
    const bool ztest = zte_[c], zwrite = !zmsk_[c];
    const bool use_z = full && (ztest || zwrite);
    if (use_z && zpsm_[c] != sw::PSMZ24 && zpsm_[c] != sw::PSMZ32) {
      st_.lin_rej[5] += uint64_t(w)*uint64_t(h); return -1; }
    const DepthFunc zfunc = depth_func(c);
    const uint32_t zmax = zmax_for_zpsm(zpsm_[c]);
    const uint32_t zval = vq_[1].z;
    const uint32_t fbmsk = fbmsk_[c];
    const bool dst24 = psm_[c] == sw::PSMCT24;
    const bool src24 = tex0_[c].psm == sw::PSMCT24;
    const TfxId tfxid = tfx_identity(tex0_[c].tfx, tex0_[c].tcc, vq_[1].c);
    const bool simple = !full || (blend_id && fbmsk == 0 && !atest.enabled && !use_z && tfxid.id);
    const int am = !full ? alpha_mode
        : dst24 ? -2 : tfxid.a_force >= 0 ? tfxid.a_force : src24 ? 255 : -1;
    const uint32_t seg = uint32_t(w >> 6) * 2048u;       // palavras/faixa
    const uint32_t dstride = fbw * 2048u;                 // palavras/linha-pag dst/Z
    const uint32_t sstride = tbw * 2048u;                 // idem fonte
    const uint32_t d0 = fbp_[c] * 2048u + uint32_t(cy0 >> 5) * dstride +
                        uint32_t(cx0 >> 6) * 2048u;
    const uint32_t s0 = tex0_[c].tbp0 * 64u + uint32_t((cy0 + oy) >> 5) * sstride +
                        uint32_t((cx0 + ox) >> 6) * 2048u;
    const uint32_t z0 = zbp_[c] * 2048u + uint32_t(cy0 >> 5) * dstride +
                        uint32_t(cx0 >> 6) * 2048u;
    const uint32_t rows = uint32_t(h >> 5);
    const uint32_t d_end = d0 + (rows - 1) * dstride + seg;
    const uint32_t s_end = s0 + (rows - 1) * sstride + seg;
    const uint32_t z_end = z0 + (rows - 1) * dstride + seg;
    auto overlap = [](uint32_t a0, uint32_t a1, uint32_t b0, uint32_t b1) {
      return a0 < b1 && b0 < a1; };
    if (d_end > kVramWords || s_end > kVramWords ||
        (use_z && z_end > kVramWords) ||
        overlap(s0, s_end, d0, d_end) ||
        (use_z && (overlap(s0, s_end, z0, z_end) ||
                   overlap(d0, d_end, z0, z_end)))) {
      st_.lin_rej[3] += uint64_t(w)*uint64_t(h); return -1; }
    uint32_t* mem = vram_.data();
    const int nbands = (int64_t(w) * h >= 6144 && rows >= 3)
        ? std::min(6, int(rows)) : 1;  // memcpy pagina: cauda menor
    uint64_t band_writes[6] = {};
    auto band = [&](int b) {
      const uint32_t r0 = rows * uint32_t(b) / uint32_t(nbands);
      const uint32_t r1 = rows * uint32_t(b + 1) / uint32_t(nbands);
      uint64_t passed = 0;
      for (uint32_t r = r0; r < r1; ++r) {
        uint32_t* dst = mem + d0 + r * dstride;
        const uint32_t* src = mem + s0 + r * sstride;
        if (simple) {
          if (am == -1) {
            std::memcpy(dst, src, seg * 4u);
          } else if (am == -2) {
            for (uint32_t i = 0; i < seg; ++i)
              dst[i] = (dst[i] & 0xFF000000u) | (src[i] & 0xFFFFFFu);
          } else {
            const uint32_t a = uint32_t(am) << 24;
            for (uint32_t i = 0; i < seg; ++i)
              dst[i] = (src[i] & 0xFFFFFFu) | a;
          }
          passed += seg;
          continue;
        }
        uint32_t* zrow = mem + z0 + r * dstride;
        const uint32_t pages = uint32_t(w >> 6);
        for (uint32_t pg = 0; pg < pages; ++pg)
          for (uint32_t blk = 0; blk < 32u; ++blk) {
            const uint32_t off = pg * 2048u + blk * 64u;
            uint32_t* zp = zrow + pg * 2048u + (blk ^ 0x18u) * 64u;
            for (uint32_t i = 0; i < 64u; ++i) {
              uint32_t texel = src[off + i];
              if (src24) texel = (texel & 0x00FFFFFFu) | 0xFF000000u;
              const uint32_t rgba = tfxid.id ? apply_tfx_id(texel, tfxid)
                  : apply_tfx(texel, vq_[1].c, tex0_[c].tfx, tex0_[c].tcc);
              bool wr_fb = true, wr_z = true, rgb_only = false;
              if (atest.enabled &&
                  !alpha_test_passes(atest.func, uint8_t(rgba >> 24), atest.ref)) {
                switch (atest.fail_action) {
                  case AlphaFailAction::Keep: continue;
                  case AlphaFailAction::FbOnly: wr_z = false; break;
                  case AlphaFailAction::ZbOnly: wr_fb = false; break;
                  case AlphaFailAction::RgbOnly: wr_z = false; rgb_only = true; break;
                }
              }
              const uint32_t zold = use_z ? zp[i] : 0u;
              if (ztest) {
                const uint32_t a = zval & zmax, bb = zold & zmax;
                if (zfunc == DepthFunc::Gequal ? a < bb
                    : zfunc == DepthFunc::Greater ? a <= bb : false) continue;
              }
              if (wr_fb) {
                const uint32_t raw = dst[off + i];
                const uint32_t keep = fbmsk | (rgb_only ? 0xFF000000u : 0u);
                if (blend_id && keep == 0 && !dst24) dst[off + i] = rgba;
                else {
                  const uint32_t dstv = dst24 ? ((raw & 0xFFFFFFu) | 0x80000000u) : raw;
                  const uint32_t out = abe && !blend_id
                      ? gs_alpha_blend_eq(rgba, dstv, eq, colclamp_, pabe_) : rgba;
                  const uint32_t masked = (out & ~keep) | (dstv & keep);
                  dst[off + i] = dst24 ? ((raw & 0xFF000000u) | (masked & 0xFFFFFFu)) : masked;
                }
                ++passed;
              }
              if (use_z && wr_z && zwrite)
                zp[i] = (zold & ~zmax) | (zval & zmax);
            }
          }
      }
      band_writes[b] = passed;
    };
    if (nbands < 2) band(0);
    else {
      ++st_.sprite_band_jobs;
      struct Ctx { decltype(band)* fn; } ctx{&band};
      bands_.run(nbands, [](void* pp, int b) {
        (*static_cast<Ctx*>(pp)->fn)(b); }, &ctx);
      st_.band_worker = bands_.worker_bands();
      st_.band_caller = bands_.caller_bands();
    }
    const uint64_t px = uint64_t(w) * uint64_t(h);
    st_.linear_copy_px += px;
    uint64_t writes = 0;
    for (int b = 0; b < nbands; ++b) writes += band_writes[b];
    return int64_t(writes);
  }

  // Fill constante por pagina (23/12, log p6ac): as tiras 64x448
  // prim=0x206 (sem TME, vc alfa 0x80) sao o sprite dominante do
  // combate (spr_try delta 668k/present, tspr 17,6ms amostrado) e
  // pagavam o direto por pixel: LUT swizzle + load Z + branch/px.
  // Sprite sem TME, dst CT32, retangulo alinhado a pagina
  // (x mult 64, y mult 32) dentro do scissor: cada pagina FB e
  // 2048 palavras contiguas e a operacao por palavra e a mesma
  // (w&fbmsk)|(out&~fbmsk) -- ordem dentro da pagina nao importa,
  // loop sequencial vetorizavel, bandas por faixa de paginas.
  // Gates provados: blend ausente/identidade (out constante),
  // atest off ou Keep (alfa constante: passa tudo ou nada), ztest
  // so ALWAYS (0x30000 das tiras) ou sem z, zwrite constante
  // mascarado, paginas FB/Z disjuntas e sem wrap de VRAM.
  // Qualquer duvida recusa e cai no direto (equivalencia host
  // fill on/off VRAM identica nas variantes).
  bool try_const_sprite_fill(int c, int cov_x0, int cov_x1,
                             int cov_y0, int cov_y1) {
    if (!sprite_const_fill_enabled_ || strict_golden_) return false;
    if ((prim_ >> 4) & 1u) return false;  // TME: nao e constante
    if (psm_[c] != sw::PSMCT32) return false;
    const int w = cov_x1 - cov_x0, h = cov_y1 - cov_y0;
    if (w <= 0 || h <= 0 || int64_t(w) * h < 8192) return false;
    if (cov_x0 < 0 || cov_y0 < 0 || (cov_x0 & 63) || (w & 63) ||
        (cov_y0 & 31) || (h & 31)) return false;
    const Scissor sc = scissor(c);
    if (cov_x0 < sc.x0 || cov_y0 < sc.y0 || cov_x1 > sc.x1 ||
        cov_y1 > sc.y1) return false;
    const uint32_t fbw = std::max<uint32_t>(1, fbw_[c]);
    if (uint32_t(cov_x1 >> 6) > fbw) return false;  // pagina nao vaza de linha
    const bool abe = ((prim_ >> 6) & 1u) != 0;
    if (abe) {
      const AlphaEquation eq = decode_alpha(alpha_[c]);
      if (!(eq.a == eq.b && eq.d == AlphaColorSel::Source)) return false;
    }
    const AlphaTestConfig atest = decode_alpha_test(test_[c]);
    if (atest.enabled) {
      if (atest.fail_action != AlphaFailAction::Keep) return false;
      if (!alpha_test_passes(atest.func, vq_[1].c.a, atest.ref)) {
        st_.const_fill_px += uint64_t(w) * uint64_t(h);  // no-op inteiro
        return true;
      }
    }
    const bool zwrite = !zmsk_[c];
    const bool use_z = zte_[c] || zwrite;
    if (zte_[c] && ztst_[c] != 1) return false;  // so ALWAYS passa tudo
    if (use_z && zpsm_[c] != sw::PSMZ24 && zpsm_[c] != sw::PSMZ32)
      return false;
    const int cols = w >> 6, rows = h >> 5;
    const uint32_t fcol = uint32_t(cov_x0 >> 6), frow = uint32_t(cov_y0 >> 5);
    auto page = [&](uint32_t bp, int r, int k) {
      return bp + (frow + uint32_t(r)) * fbw + fcol + uint32_t(k); };
    if (page(fbp_[c], rows - 1, cols - 1) >= 512u) return false;
    if (use_z) {
      if (page(zbp_[c], rows - 1, cols - 1) >= 512u) return false;
      for (int r = 0; r < rows; ++r)
        for (int k = 0; k < cols; ++k) {
          const uint32_t zp = page(zbp_[c], r, k);
          for (int r2 = 0; r2 < rows; ++r2)
            for (int k2 = 0; k2 < cols; ++k2)
              if (zp == page(fbp_[c], r2, k2)) return false;
        }
    }
    const uint32_t out = pack(vq_[1].c), keep = fbmsk_[c];
    const uint32_t out_m = out & ~keep;
    const uint32_t zmax = zmax_for_zpsm(zpsm_[c]);
    const uint32_t z_m = vq_[1].z & zmax, z_keep = ~zmax;
    uint32_t* mem = vram_.data();
#ifdef __SWITCH__
    const int nbands = rows >= 3 ? std::min(6, rows) : 1;
#else
    const int nbands = rows >= 6 ? std::min(6, rows) : 1;
#endif
    auto band = [&](int b) {
      const int r0 = rows * b / nbands, r1 = rows * (b + 1) / nbands;
      for (int r = r0; r < r1; ++r)
        for (int k = 0; k < cols; ++k) {
          uint32_t* dst = mem + page(fbp_[c], r, k) * 2048u;
          if (keep == 0) {
            for (int i = 0; i < 2048; ++i) dst[i] = out;
          } else if (keep != 0xFFFFFFFFu) {
            for (int i = 0; i < 2048; ++i) dst[i] = (dst[i] & keep) | out_m;
          }
          if (zwrite) {
            uint32_t* zp = mem + page(zbp_[c], r, k) * 2048u;
            if (z_keep == 0) {
              for (int i = 0; i < 2048; ++i) zp[i] = z_m;
            } else {
              for (int i = 0; i < 2048; ++i) zp[i] = (zp[i] & z_keep) | z_m;
            }
          }
        }
    };
    if (nbands < 2) band(0);
    else {
      ++st_.sprite_band_jobs;
      struct Ctx { decltype(band)* fn; } ctx{&band};
      bands_.run(nbands, [](void* pp, int b) {
        (*static_cast<Ctx*>(pp)->fn)(b); }, &ctx);
      st_.band_worker = bands_.worker_bands();
      st_.band_caller = bands_.caller_bands();
    }
    const uint64_t px = uint64_t(w) * uint64_t(h);
    st_.const_fill_px += px;
    st_.sprite_px += px;
    st_.pipe.writes += px;  // mesmo passed do direto (fbmsk conta)
    return true;
  }

  // Sprite direto (22/12, latencia/fps): sprite com abe/atest/z/fbmsk
  // caia no pipe generico (3-4 formulas de swizzle/px: depth.get 2x,
  // color get/put, sample) e serial. Combate Switch: sprite_tme
  // 4290/present, writes 4,46M/present. Aqui: LUT swizzle, span por
  // linha, bandas horizontais p/ sprite grande sem feedback.
  // Semantica = pipe generico: atest Keep, ztest/zwrite, blend eq,
  // fbmsk. Fail actions != Keep e PSM fora da lista seguem genericos.
  bool draw_sprite_direct(int c, int32_t ax, int32_t bx, int32_t ay, int32_t by,
                          int cov_x0, int cov_x1, int cov_y0, int cov_y1) {
    if (!sprite_direct_enabled_ || strict_golden_) return false;
    const bool tme = ((prim_ >> 4) & 1u) != 0;  // sem TME: cor constante (clear/sombra)
    // CT24 e o destino dominante do combate (copia fullscreen
    // 640x448 2x/present, log Switch 22/12 sprd parado): sem ele
    // tudo caia no pipe generico serial.
    // dst CT16/CT16S incluido (22/12 noite): log 50ms, ~577k px/present
    // sprite generico serial, muito ctx1 dst140/CT16S fora do direto.
    if (psm_[c] != sw::PSMCT32 && psm_[c] != sw::PSMCT24 &&
        psm_[c] != sw::PSMCT16 && psm_[c] != sw::PSMCT16S) return false;
    const bool dst24 = psm_[c] == sw::PSMCT24;
    const bool dst16 = psm_[c] == sw::PSMCT16 || psm_[c] == sw::PSMCT16S;
    const uint32_t src_psm = tex0_[c].psm;
    // Meta <=33ms: generico era 528k px/present (eden-hud3) -- os
    // buracos do direto eram Z16/Z16S, fonte CT16/CT16S/T8H/T4HL/
    // T4HH e sprite sem TME, todos pipe serial com swizzle/px.
    const bool indexed = tme && (src_psm == sw::PSMT8 || src_psm == sw::PSMT4 ||
        src_psm == sw::PSMT8H || src_psm == sw::PSMT4HL || src_psm == sw::PSMT4HH);
    const bool ct_src = tme && (src_psm == sw::PSMCT32 || src_psm == sw::PSMCT24);
    const bool ct16_src = tme && (src_psm == sw::PSMCT16 || src_psm == sw::PSMCT16S);
    if (tme && !indexed && !ct_src && !ct16_src) return false;
    if (indexed && !clut_loaded_[c]) return false;
    const AlphaTestConfig atest = decode_alpha_test(test_[c]);
    const bool abe = ((prim_ >> 6) & 1u) != 0;
    const bool ztest = zte_[c], zwrite = !zmsk_[c];
    const bool use_z = ztest || zwrite;
    if (use_z && !z_psm_supported(zpsm_[c])) return false;
    const bool z16 = (zpsm_[c] == sw::PSMZ16 || zpsm_[c] == sw::PSMZ16S);
    const DepthFunc zfunc = depth_func(c);
    if (ztest && zfunc == DepthFunc::Never) return false;
    const Scissor sc = scissor(c);
    const int cx0 = std::max(cov_x0, sc.x0), cx1 = std::min(cov_x1, sc.x1);
    const int cy0 = std::max(cov_y0, sc.y0), cy1 = std::min(cov_y1, sc.y1);
    if (cx0 >= cx1 || cy0 >= cy1) return true;
    const int32_t x0 = std::min(ax, bx), x1 = std::max(ax, bx);
    const int32_t y0 = std::min(ay, by), y1 = std::max(ay, by);
    const int tex_w = int(tex0_[c].width()), tex_h = int(tex0_[c].height());
    if (cx1 - cx0 > 1280) return false;
    uint32_t u_table_buf[1280];
    const int64_t fw_u = std::max<int64_t>(1, int64_t(x1) - x0);
    const int64_t du_u = int64_t(vq_[ax < bx ? 1 : 0].u16) - vq_[ax < bx ? 0 : 1].u16;
    const int64_t step_u = du_u * 16 / fw_u;
    int64_t tu_acc = int64_t(vq_[ax < bx ? 0 : 1].u16) +
        du_u * (int64_t(cx0) * 16 + 8 - (ax < bx ? ax : bx)) / fw_u;
    if (tme) { const WrapAxis wu = wrap_axis(c, tex_w, false);
      const int64_t lo = std::min(vq_[0].u16, vq_[1].u16), hi = std::max(vq_[0].u16, vq_[1].u16);
      for (int x = cx0; x < cx1; ++x, tu_acc += step_u) {
        int64_t tu16 = tu_acc;
        if (hi > lo) tu16 = std::max<int64_t>(lo, std::min<int64_t>(hi - 1, tu16));
        u_table_buf[x - cx0] = uint32_t(wu.apply(int(tu16 >> 16)));
      } }
    uint32_t* pal = nullptr;
    if (indexed) {
      pal = get_pal(c, vq_[1].c);
    }
    const uint32_t csa_eff = (tex0_[c].cpsm == 0) ? (tex0_[c].csa & 15u) : (tex0_[c].csa & 31u);
    const uint16_t tbw = std::max<uint16_t>(1, tex0_[c].tbw);
    const AlphaEquation eq = decode_alpha(alpha_[c]);
    const bool blend_id = !abe || (eq.a == eq.b && eq.d == AlphaColorSel::Source);
    const TfxId tfxid_d = tfx_identity(tex0_[c].tfx, tex0_[c].tcc, vq_[1].c);
    const uint32_t fbmsk = fbmsk_[c];
    const uint32_t zval = vq_[1].z;
    const uint32_t zmax = zmax_for_zpsm(zpsm_[c]);
    struct Luts { uint16_t ct[32*64]; uint16_t zz[32*64]; uint16_t c16[64*64]; uint16_t c16s[64*64]; uint16_t z16[64*64]; uint16_t z16s[64*64]; uint16_t t4[128*128]; uint16_t t8[64*128];
      Luts(){ for(int y=0;y<32;++y)for(int x=0;x<64;++x){ct[y*64+x]=uint16_t(sw::off_ct32(1,x,y));zz[y*64+x]=uint16_t(sw::off_ct32(1,x,y,0x18));}
              for(int y=0;y<64;++y)for(int x=0;x<64;++x){c16[y*64+x]=uint16_t(sw::off_ct16(1,x,y,false));c16s[y*64+x]=uint16_t(sw::off_ct16(1,x,y,true));z16[y*64+x]=uint16_t(sw::off_ct16(1,x,y,false,0x18));z16s[y*64+x]=uint16_t(sw::off_ct16(1,x,y,true,0x18));}
              for(int y=0;y<128;++y)for(int x=0;x<128;++x)t4[y*128+x]=uint16_t(sw::off_t4(2,x,y));
              for(int y=0;y<64;++y)for(int x=0;x<128;++x)t8[y*128+x]=uint16_t(sw::off_t8(2,x,y)); } };
    static const Luts lut;
    uint32_t* mem = vram_.data();
    const uint32_t fbw = std::max<uint32_t>(1, fbw_[c]);
    const uint32_t dbase = fbp_[c] * 2048u, zbase = zbp_[c] * 2048u;
    const bool is_t4 = src_psm == sw::PSMT4;
    const bool is_t4h = src_psm == sw::PSMT4HL || src_psm == sw::PSMT4HH;
    const uint32_t const_rgba = pack(vq_[1].c);
    const uint32_t tbase = tex0_[c].tbp0 * (is_t4 ? 512u : 256u);
    const uint32_t sbase = tex0_[c].tbp0 * 64u;
    const int64_t spr_px = int64_t(cx1 - cx0) * int64_t(cy1 - cy0);
    // copy140 morto tambem no direto (mesma premissa do fast: Present
    // nunca apresenta 140); abe identidade escapava do fast e pagava
    // a copia fullscreen serial/bandada.
    if (dst16 && fbp_[c]==140u && ct_src && blend_id && fbmsk==0 &&
        !atest.enabled && !use_z) {
      if (copy140_skip_allowed_) {
        st_.pipe.copy140_skip += uint64_t(spr_px);
        return true;
      }
      st_.pipe.rt72_copy140_exec += uint64_t(spr_px);
    }
    st_.sprite_px += uint64_t(spr_px);
    st_.sprite_direct_px += uint64_t(spr_px);
    if (ct_src && spr_px >= 8192) {
      // Qual condicao barrava a copia linear fullscreen (lin_gate):
      // agora nenhuma -- estado completo vai sequencial (modo -3);
      // contador segue p/ o log confirmar quanto era gate.
      if (!blend_id) st_.lin_gate[0] += uint64_t(spr_px);
      if (fbmsk != 0) st_.lin_gate[1] += uint64_t(spr_px);
      if (atest.enabled) st_.lin_gate[2] += uint64_t(spr_px);
      if (use_z) st_.lin_gate[3] += uint64_t(spr_px);
      if (!tfxid_d.id) st_.lin_gate[4] += uint64_t(spr_px);
    }
    if (ct_src && !dst16 && spr_px >= 1024) {
      const int64_t lin = try_linear_sprite_copy(c, cx0, cx1, cy0, cy1,
          u_table_buf, ay, by, y0, y1, -3);
      if (lin >= 0) {
        st_.pipe.writes += uint64_t(lin);
        return true;
      }
    }
    const bool feedback = tex0_[c].tbp0 == fbp_[c] * 32u || tex0_[c].tbp0 == zbp_[c] * 32u;
#ifdef __SWITCH__
    const int nbands = (spr_px >= 2048 && cy1 - cy0 >= 3 && !feedback)
        ? std::min(spr_px >= 16384 ? 6 : 3, cy1 - cy0) : 1;
#else
    const int nbands = (spr_px >= 6144 && cy1 - cy0 >= 6 && !feedback)
        ? std::min(spr_px >= 16384 ? 6 : 3, (cy1 - cy0) / 4) : 1;
#endif
    // Sprite direto templado (meta <=33ms, fila 8/8 tfeed 61ms):
    // era o unico hot path com ~15 branches de estado por pixel
    // (src/dst/z/atest/blend/fbmsk) + zidx E zhalf calculados sempre;
    // tri ja era templado (cdefea0). Estado vira template
    // Src x Dst x Z x Simple, corpo textualmente o mesmo com
    // if constexpr -- bit-identico (equiv host direto==generico).
    // Src: 0 const(sem TME) 1 T4 2 T8 3 T8H/T4HL/T4HH 4 CT16 5 CT32/24
    // Dst: 0 CT32 1 CT24 2 CT16/CT16S. Z: 0 sem 1 Z24/Z32 2 Z16/Z16S.
    // Simple: blend identidade + fbmsk 0 + atest off (store direto).
    // Hoist estado/px sprite (fila 8/8): src_psm/tfx/tcc/flat/atest/
    // blend eram loads de tex0_/vq_/membro por pixel (alias mem[]).
    const bool spr_ct24=src_psm==sw::PSMCT24;
    const int spr_idx_kind=src_psm==sw::PSMT8H?0:src_psm==sw::PSMT4HL?1:2;
    const uint8_t spr_tfx=tex0_[c].tfx; const bool spr_tcc=tex0_[c].tcc;
    const Rgba8 spr_flat=vq_[1].c;
    const bool spr_do_blend=abe&&!blend_id;
    const bool spr_ztest_early=ztest&&!atest.enabled;
    const bool spr_ztest_late=ztest&&atest.enabled;
    const uint32_t* pal_base = pal ? pal + ((is_t4 || is_t4h) ? csa_eff * 16u : 0u)
                                   : nullptr;  // idx<=15/255, sem wrap &511
    auto run_band_t = [&](auto src_c, auto dst_c, auto z_c, auto simple_c) {
      constexpr int Src = decltype(src_c)::value, Dst = decltype(dst_c)::value;
      constexpr int Z = decltype(z_c)::value;
      constexpr bool Simple = decltype(simple_c)::value;
    auto run_band = [&](int band, uint64_t& writes_local) {
      const int rows = cy1 - cy0;
      const int by0 = cy0 + rows * band / nbands, by1 = cy0 + rows * (band + 1) / nbands;
      uint64_t passed = 0;
      VSpanAcc vacc; vacc.init(vq_[ay<by?0:1].v16,
          int64_t(vq_[ay<by?1:0].v16)-vq_[ay<by?0:1].v16,
          int64_t(by0)*16+8-(ay<by?ay:by), int64_t(y1)-y0);
      for (int y = by0; y < by1; ++y, vacc.next()) {
        int64_t tv16 = vacc.cur();
        const int64_t vlo = std::min(vq_[0].v16, vq_[1].v16), vhi = std::max(vq_[0].v16, vq_[1].v16);
        if (vhi > vlo) tv16 = std::max<int64_t>(vlo, std::min<int64_t>(vhi - 1, tv16));
        const uint32_t vv = uint32_t(wrap_coord(c, int(tv16 >> 16), tex_h, true));
        // Setup de linha so da variante do template (fila 8/8): era
        // dst/z/src 32+16 calculados toda linha c/ branches de PSM.
        const uint32_t drow = Dst!=2 ? dbase + uint32_t(y >> 5) * fbw * 2048u : 0;
        const uint32_t zrow = Z==1 ? zbase + uint32_t(y >> 5) * fbw * 2048u : 0;
        const uint16_t* dl = Dst!=2 ? &lut.ct[(y & 31) * 64] : nullptr;
        const uint16_t* zl = Z==1 ? &lut.zz[(y & 31) * 64] : nullptr;
        const uint32_t drow16 = Dst==2 ? fbp_[c] * 4096u + uint32_t(y >> 6) * fbw * 4096u : 0;
        const uint16_t* dl16 = Dst!=2 ? nullptr : psm_[c] == sw::PSMCT16S
            ? &lut.c16s[(y & 63) * 64] : &lut.c16[(y & 63) * 64];
        const uint32_t zrow16 = Z==2 ? zbp_[c] * 4096u + uint32_t(y >> 6) * fbw * 4096u : 0;
        const uint16_t* zl16 = Z!=2 ? nullptr : zpsm_[c] == sw::PSMZ16S
            ? &lut.z16s[(y & 63) * 64] : &lut.z16[(y & 63) * 64];
        const uint32_t srow = (Src==3||Src==5) ? sbase + (vv >> 5) * uint32_t(tbw) * 2048u : 0;
        const uint16_t* sl = (Src==3||Src==5) ? &lut.ct[(vv & 31u) * 64u] : nullptr;
        const uint32_t srow16 = Src==4 ? tex0_[c].tbp0 * 128u + (vv >> 6) * uint32_t(tbw) * 4096u : 0;
        const uint16_t* sl16 = Src!=4 ? nullptr : src_psm == sw::PSMCT16S
            ? &lut.c16s[(vv & 63u) * 64u] : &lut.c16[(vv & 63u) * 64u];
        uint32_t page_key = ~0u, page_base = 0;
        (void)drow; (void)zrow; (void)dl; (void)zl; (void)drow16; (void)dl16;
        (void)zrow16; (void)zl16; (void)srow; (void)sl; (void)srow16; (void)sl16;
        (void)page_key; (void)page_base;
        const uint32_t* up = u_table_buf;  // walk, sem x-cx0/px
        // Chunk por coluna de pagina (meta <=33ms): (x>>6)*2048
        // era shift+mult por pixel p/ FB e Z separados, com 2
        // loads de LUT (dl e zl=dl^0x600). Agora pagecol hoisted
        // por chunk de 64px e boff unico: zidx usa boff^0x600,
        // cidx usa boff -- mesmos enderecos, ordem identica.
        for (int chunk = cx0; chunk < cx1;) {
        const int chunk_end = std::min(cx1, (chunk & ~63) + 64);
        const uint32_t pagecol32 = uint32_t(chunk >> 6) * 2048u;
        const uint32_t pagecol16 = uint32_t(chunk >> 6) * 4096u;
        (void)pagecol32; (void)pagecol16;
        for (int x = chunk; x < chunk_end; ++x, ++up) {
          uint32_t zidx = 0, zhalf = 0, zold = 0, boff = 0;
          if constexpr (Z == 1) {
            boff = pagecol32 + (uint32_t(zl[x & 63]) ^ 0x600u);
            zidx = (zrow + (boff ^ 0x600u)) & (kVramWords - 1u);
            zold = mem[zidx];
          } else if constexpr (Z == 2) {
            zhalf = (zrow16 + pagecol16 + zl16[x & 63]) &
                    ((kVramWords << 1) - 1u);
            zold = uint32_t(uint16_t(mem[zhalf >> 1] >> ((zhalf & 1u) * 16u)));
          }
          if constexpr (Z != 0) {
            if (spr_ztest_early) {
              const uint32_t a = zval & zmax, b = zold & zmax;
              if (zfunc == DepthFunc::Gequal ? a < b : zfunc == DepthFunc::Greater ? a <= b : false) continue;
            }
          }
          const uint32_t uu = *up;
          uint32_t rgba;
          if constexpr (Src == 0) {
            rgba = const_rgba;
          } else if constexpr (Src == 1 || Src == 2) {
            uint32_t idx;
            if constexpr (Src == 1) { const uint32_t pk = (vv >> 7) << 8 | (uu >> 7);
              if (pk != page_key) { page_key = pk; page_base = tbase + ((vv >> 7) * (tbw >> 1) + (uu >> 7)) * 16384u; }
              const uint32_t ni = (page_base + lut.t4[(vv & 127u) * 128u + (uu & 127u)]) & ((kVramWords << 3) - 1u);
              idx = (mem[ni >> 3] >> ((ni & 7u) * 4u)) & 0xFu; }
            else { const uint32_t pk = (vv >> 6) << 8 | (uu >> 7);
              if (pk != page_key) { page_key = pk; page_base = tbase + ((vv >> 6) * (tbw >> 1) + (uu >> 7)) * 8192u; }
              const uint32_t bi = (page_base + lut.t8[(vv & 63u) * 128u + (uu & 127u)]) & ((kVramWords << 2) - 1u);
              idx = (mem[bi >> 2] >> ((bi & 3u) * 8u)) & 0xFFu; }
            rgba = pal_base[idx];
          } else if constexpr (Src == 3) {  // T8H/T4HL/T4HH: indice no alfa CT32
            const uint32_t w = mem[(srow + (uu >> 6) * 2048u + sl[uu & 63u]) & (kVramWords - 1u)];
            const uint32_t idx = spr_idx_kind==0 ? (w >> 24)
                : spr_idx_kind==1 ? ((w >> 24) & 0xFu) : (w >> 28);
            rgba = pal_base[idx];
          } else if constexpr (Src == 4) {
            const uint32_t half = (srow16 + (uu >> 6) * 4096u + sl16[uu & 63u]) &
                                  ((kVramWords << 1) - 1u);
            const uint32_t texel = expand16(
                uint16_t(mem[half >> 1] >> ((half & 1u) * 16u)), texa_);
            rgba = tfxid_d.id ? apply_tfx_id(texel, tfxid_d)
                              : apply_tfx(texel, spr_flat, spr_tfx, spr_tcc);
          } else {
            uint32_t texel = mem[(srow + (uu >> 6) * 2048u + sl[uu & 63u]) & (kVramWords - 1u)];
            if (spr_ct24) texel = (texel & 0x00FFFFFFu) | 0xFF000000u;
            rgba = tfxid_d.id ? apply_tfx_id(texel, tfxid_d)
                              : apply_tfx(texel, spr_flat, spr_tfx, spr_tcc);
          }
          bool wr_fb = true, wr_z = true, rgb_only = false;
          if constexpr (!Simple) {
            if (atest.enabled &&
                !alpha_test_passes(atest.func, uint8_t(rgba >> 24), atest.ref)) {
              switch (atest.fail_action) {
                case AlphaFailAction::Keep: continue;
                case AlphaFailAction::FbOnly: wr_z = false; break;
                case AlphaFailAction::ZbOnly: wr_fb = false; break;
                case AlphaFailAction::RgbOnly: wr_z = false; rgb_only = true; break;
              }
            }
            if constexpr (Z != 0) {
              if (spr_ztest_late) {
                const uint32_t a = zval & zmax, b = zold & zmax;
                if (zfunc == DepthFunc::Gequal ? a < b : zfunc == DepthFunc::Greater ? a <= b : false) continue;
              }
            }
          }
          if (wr_fb) {
            if constexpr (Dst == 2) {
              const uint32_t half = (drow16 + pagecol16 +
                  dl16[x & 63]) & ((kVramWords << 1) - 1u);
              const uint32_t sh = (half & 1u) * 16u;
              if constexpr (Simple) {
                mem[half >> 1] = (mem[half >> 1] & ~(0xFFFFu << sh)) |
                                 (pack16(rgba) << sh);
              } else {
                const uint32_t keep = fbmsk | (rgb_only ? 0xFF000000u : 0u);
                if (blend_id && keep == 0) {
                  mem[half >> 1] = (mem[half >> 1] & ~(0xFFFFu << sh)) |
                                   (pack16(rgba) << sh);
                } else {
                  const uint32_t dst = expand16(
                      uint16_t(mem[half >> 1] >> sh), Texa{});
                  const uint32_t out = spr_do_blend
                      ? gs_alpha_blend_eq(rgba, dst, eq, colclamp_, pabe_) : rgba;
                  const uint32_t masked = (out & ~keep) | (dst & keep);
                  mem[half >> 1] = (mem[half >> 1] & ~(0xFFFFu << sh)) |
                                   (pack16(masked) << sh);
                }
              }
            } else {
              const uint32_t cidx = (drow + (Z == 1 ? boff
                  : pagecol32 + uint32_t(dl[x & 63]))) & (kVramWords - 1u);
              if constexpr (Simple && Dst == 0) {
                mem[cidx] = rgba;
              } else if constexpr (Simple) {  // Dst CT24: preserva alfa
                const uint32_t raw = mem[cidx];
                mem[cidx] = (raw & 0xFF000000u) | (rgba & 0xFFFFFFu);
              } else {
                const uint32_t keep = fbmsk | (rgb_only ? 0xFF000000u : 0u);
                if (blend_id && keep == 0 && Dst == 0) mem[cidx] = rgba;
                else {
                  const uint32_t raw = mem[cidx];
                  const uint32_t dst = Dst == 1 ? ((raw & 0xFFFFFFu) | 0x80000000u) : raw;
                  const uint32_t out = spr_do_blend
                      ? gs_alpha_blend_eq(rgba, dst, eq, colclamp_, pabe_) : rgba;
                  const uint32_t masked = (out & ~keep) | (dst & keep);
                  mem[cidx] = Dst == 1 ? ((raw & 0xFF000000u) | (masked & 0xFFFFFFu)) : masked;
                }
              }
            }
            ++passed;
          }
          if constexpr (Z != 0) {
            if (wr_z && zwrite) {
              if constexpr (Z == 2) {
                const uint32_t sh = (zhalf & 1u) * 16u;
                mem[zhalf >> 1] = (mem[zhalf >> 1] & ~(0xFFFFu << sh)) |
                                  (((zold & ~zmax) | (zval & zmax)) << sh);
              } else mem[zidx] = (zold & ~zmax) | (zval & zmax);
            }
          }
        }
        chunk = chunk_end;
        }
      }
      writes_local += passed;
    };
    if (nbands < 2) { uint64_t w = 0; run_band(0, w); st_.pipe.writes += w; }
    else {
      ++st_.sprite_band_jobs;
      struct Ctx { decltype(run_band)* fn; uint64_t w[6]{}; };
      Ctx ctx{&run_band};
      bands_.run(nbands, [](void* pp, int b) { auto* c2 = static_cast<Ctx*>(pp);
        (*c2->fn)(b, c2->w[b]); }, &ctx);
      for (int b = 0; b < nbands; ++b) st_.pipe.writes += ctx.w[b];
      st_.band_worker = bands_.worker_bands(); st_.band_caller = bands_.caller_bands();
    }
    };
    {
      using std::integral_constant;
      const int src_kind = !tme ? 0 : is_t4 ? 1 : src_psm == sw::PSMT8 ? 2
          : indexed ? 3 : ct16_src ? 4 : 5;
      const int dst_kind = dst16 ? 2 : dst24 ? 1 : 0;
      const int z_kind = !use_z ? 0 : z16 ? 2 : 1;
      const bool simple = blend_id && fbmsk == 0 && !atest.enabled;
      auto disp = [&](auto src_c) {
        auto d2 = [&](auto dst_c) {
          auto d3 = [&](auto z_c) {
            if (simple) run_band_t(src_c, dst_c, z_c, integral_constant<bool, true>{});
            else run_band_t(src_c, dst_c, z_c, integral_constant<bool, false>{}); };
          if (z_kind == 0) d3(integral_constant<int, 0>{});
          else if (z_kind == 1) d3(integral_constant<int, 1>{});
          else d3(integral_constant<int, 2>{}); };
        if (dst_kind == 0) d2(integral_constant<int, 0>{});
        else if (dst_kind == 1) d2(integral_constant<int, 1>{});
        else d2(integral_constant<int, 2>{}); };
      if (src_kind == 0) disp(integral_constant<int, 0>{});
      else if (src_kind == 1) disp(integral_constant<int, 1>{});
      else if (src_kind == 2) disp(integral_constant<int, 2>{});
      else if (src_kind == 3) disp(integral_constant<int, 3>{});
      else if (src_kind == 4) disp(integral_constant<int, 4>{});
      else disp(integral_constant<int, 5>{});
    }
    return true;
  }

  DepthFunc depth_func(int c) const { return static_cast<DepthFunc>(ztst_[c] & 3u); }

  Vram& vram_;
  BandPool bands_{2};  // GS worker + 2 bandas = 3 nucleos do Switch
  GsStats st_{};
  bool strict_golden_ = true;
  bool sprite_fast_enabled_ = true;
  bool copy140_skip_allowed_ = false;  // rt72 default seguro: executa
  bool sprite_direct_enabled_ = true;
  bool sprite_const_fill_enabled_ = true;
  bool tri_generic_span_enabled_ = true;
  bool tri_sat_reject_enabled_ = true;
  bool gpu_tier_enabled_[kGpuTierCount] = {};  // gs_gpu_* default OFF
  bool gpu_survey_enabled_ = false;  // fatia1: survey OFF padrao (imposto/prim), opt-in set_gpu_survey_enabled
  GpuDrawSink* gpu_sink_ = nullptr;
  GpuTriBatch gpu_batch_{};
  GpuDecision tri_decision_{};
  bool gpu_replaying_ = false;  // replay de batch recusado: nao re-desvia
  bool fba_[2] = {false, false};
  uint32_t scanmsk_ = 0;
  bool dthe_ = false;
  uint8_t fog_f_ = 255;      // FOG vigente (survey/plano; CPU sem fog)
  uint32_t fogcol_ = 0;      // FOGCOL
  uint64_t tex1_[2] = {0, 0};  // TEX1 por contexto (CPU nearest)
  bool in_pkt_ = false;
  uint32_t flg_ = 0, nreg_ = 1, reg_idx_ = 0, loops_left_ = 0;
  uint64_t regs_left_ = 0, desc_ = 0;
  uint32_t prim_ = 0;
  Rgba8 col_{255, 255, 255, 255};
  uint32_t col_q_ = 0x3F800000u;
  uint32_t fbp_[2] = {0, 0}, fbw_[2] = {10, 10}, psm_[2] = {0, 0}, fbmsk_[2] = {0, 0};
  uint64_t alpha_[2] = {0, 0};
  bool pabe_ = false;
  bool colclamp_ = true;
  uint64_t test_[2] = {0, 0};
  bool zte_[2] = {false, false};
  uint8_t ztst_[2] = {1, 1};
  uint32_t zbp_[2] = {0, 0};
  uint32_t zpsm_[2] = {sw::PSMZ32, sw::PSMZ32};  // PSM Z completo
  bool zmsk_[2] = {true, true};
  int32_t ofx_[2] = {0, 0}, ofy_[2] = {0, 0};
  int32_t sx0_[2] = {0, 0}, sx1_[2] = {2047, 2047}, sy0_[2] = {0, 0}, sy1_[2] = {2047, 2047};
  uint64_t bb_ = 0, trxpos_ = 0, trxreg_ = 0;
  HostToLocal xfer_host_;
  bool tx_active_ = false, tx_discard_ = false;
  Tex0 tex0_[2]{};
  uint64_t tex0_raw_[2] = {0, 0};
  bool tex_valid_[2] = {false, false};
  Clut clut_[2]{};
  bool clut_loaded_[2] = {false, false};
  uint64_t clut_epoch_ = 0;
  uint64_t clut_content_gen_[2] = {0, 0};
  uint32_t cbp_slot_[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};  // CBP0/CBP1 (CLD 2-5)
  uint64_t clut_key_[2] = {~0ull, ~0ull};  // cache load CLUT (215 loads/present combate)
  // Cache da paleta modulada por (epoch CLUT, TEX0, cor do vertice):
  // reconstruir 512 entradas por sprite indexado custava ~270M apply_tfx
  // na rodada eden-gpt (529k sprites) e segurava o guest a ~1 vsync/s.
  uint32_t pal_cache_[2][64][512] = {};
  uint64_t pal_key_[2][64];
  int pal_slots_ = 64;
  int pal_last_[2] = {0, 0};
  struct PalFast {
    uint64_t tex0_raw = 0, gen = 0;
    uint32_t fields = 0, vc = 0;
    int slot = 0;
    bool valid = false;
  };
  PalFast pal_fast_[2]{};
  uint64_t work_seq_ = 0, dedup_seq_ = 0, timing_n_ = 0;
  bool pending_valid_ = false, executing_deferred_ = false;
  StateSnap pending_{};
  uint32_t pend_fbp_ = 0, pend_psm_ = 0, pend_fbw_ = 0, pend_dst_end_ = 0;
  int pend_x0_ = 0, pend_y0_ = 0, pend_x1_ = 0, pend_y1_ = 0;
  int64_t pend_px_ = 0;
  uint64_t dedup_sig_[24] = {};
  bool dedup_valid_ = false;
  Texa texa_{};
  uint32_t st_s_ = 0, st_t_ = 0;
  uint16_t uv_u_ = 0, uv_v_ = 0;
  QVertex vq_[3]{};
  int vn_ = 0;
};


inline void GsCore::flush_gpu_batch(GpuFlushReason reason) {
  if (gpu_batch_.empty()) {
    // RT residente: barreira real sem batch ainda materializa o
    // diferido (CpuPrim/Xfer/Materialize/FlagOff).
    if (gpu_sink_ && gpu_flush_is_real_barrier(reason))
      gpu_sink_->barrier(reason);
    return;
  }
  ++st_.gpu_flush[int(reason)];
  st_.survey.barrier();
  const int tier = gpu_batch_.st.tier;
  const bool ok = gpu_sink_ && gpu_sink_->submit_reason(gpu_batch_, reason);
  if (ok) {
    ++st_.gpu_submit_calls;
    st_.gpu_submit_tris += gpu_batch_.tris.size();
    if (tier >= 1 && tier < kGpuTierCount) {
      ++st_.gpu_submit_tier[tier];
      st_.gpu_submit_tier_prims[tier] += gpu_batch_.prims();
    }
  } else {
    // Fallback explicito: replay CPU bit-identico do batch inteiro
    // com o estado capturado (sink recusou/ausente). Nunca descarta
    // prim em silencio. Tri tex replaya pelo draw_textured_tri e
    // sprite pelo draw_sprite_inner: o mesmo caminho que a CPU
    // teria feito sem a diversao.
    ++st_.gpu_fallback_replays;
    st_.gpu_fallback_tris += gpu_batch_.prims();
    // rt47b: batch blend real (ABE nao-identidade, mesma
    // regra gpu_rt47_blend_refuse) recusado: desfecho do
    // replay reportado ao sink p/ gate janela. Ok = todas
    // as prims (tris+sprites) replayadas abaixo.
    bool rt47b_blend_batch = false;
    for (const auto& g : gpu_batch_.tri_segs)
      if (g.abe && !gs_alpha_identity(g.alpha_reg))
        rt47b_blend_batch = true;
    for (const auto& g : gpu_batch_.sprite_segs)
      if (g.abe && !gs_alpha_identity(g.alpha_reg))
        rt47b_blend_batch = true;
    const size_t rt47b_prims =
        gpu_batch_.tris.size() + gpu_batch_.sprites.size();
    size_t rt47b_replayed = 0;
    if (tier >= 1 && tier < kGpuTierCount)
      st_.gpu_tier_replay[tier] += gpu_batch_.prims();
    const GpuBatchState bs = gpu_batch_.st;
    const int c = bs.ctx & 1;
    StateSnap cur = capture_state();
    gpu_replaying_ = true;
    prim_ = bs.prim; vn_ = 0;
    fbp_[c] = bs.fbp; fbw_[c] = bs.fbw; psm_[c] = bs.frame_psm;
    fbmsk_[c] = bs.fbmsk; fba_[c] = bs.fba;
    alpha_[c] = bs.alpha_reg; test_[c] = bs.test_reg;
    clamp_[c] = bs.clamp_reg;
    zte_[c] = bs.ztest; zmsk_[c] = !bs.zwrite;
    ztst_[c] = static_cast<uint8_t>(bs.zfunc & 3u);
    zbp_[c] = bs.zbp; zpsm_[c] = bs.zpsm;
    ofx_[c] = 0; ofy_[c] = 0;  // vertices do batch ja sao relativos
    sx0_[c] = bs.scissor.x0; sx1_[c] = bs.scissor.x1 - 1;
    sy0_[c] = bs.scissor.y0; sy1_[c] = bs.scissor.y1 - 1;
    tex0_[c] = Tex0{};
    tex0_[c].tbp0 = static_cast<uint16_t>(bs.tex_tbp0);
    tex0_[c].tbw = static_cast<uint16_t>(bs.tex_tbw);
    tex0_[c].psm = static_cast<uint8_t>(bs.tex_psm);
    tex0_[c].tw = static_cast<uint8_t>(bs.tex_tw);
    tex0_[c].th = static_cast<uint8_t>(bs.tex_th);
    tex0_[c].tcc = bs.tex_tcc;
    tex0_[c].tfx = static_cast<uint8_t>(bs.tex_tfx);
    tex0_[c].cbp = static_cast<uint16_t>(bs.tex_cbp);
    tex0_[c].cpsm = static_cast<uint8_t>(bs.tex_cpsm);
    tex0_[c].csa = static_cast<uint8_t>(bs.tex_csa);
    tex0_[c].cld = static_cast<uint8_t>(bs.tex_cld);
    tex_valid_[c] = true;
    clut_loaded_[c] = true;
    if (bs.clut_present) {
      std::memcpy(clut_[c].e, bs.clut, sizeof(clut_[c].e));
      clut_[c].csm2 = false;
    }
    texa_ = Texa{static_cast<uint8_t>(bs.texa_ta0),
                 static_cast<uint8_t>(bs.texa_ta1), bs.texa_aem};
    pabe_ = bs.pabe; colclamp_ = bs.colclamp;
    tex1_[c] = bs.tex1_reg; fogcol_ = bs.fogcol;
    // Paleta modulada cacheada e chaveada por geracao de conteudo:
    // a CLUT do batch nao pode reusar slot da CLUT vigente, nem o
    // slot inserido no replay pode valer p/ a CLUT restaurada.
    ++clut_content_gen_[c];
    size_t tri_i = 0;
    for (const auto& t : gpu_batch_.tris) {
      if (tri_i < gpu_batch_.tri_segs.size()) {
        const GpuSegState& g = gpu_batch_.tri_segs[tri_i];
        clamp_[c] = g.clamp_reg; alpha_[c] = g.alpha_reg;
        test_[c] = g.test_reg; tex1_[c] = g.tex1_reg;
        fogcol_ = g.fogcol;
        sx0_[c] = g.scissor.x0; sx1_[c] = g.scissor.x1 - 1;
        sy0_[c] = g.scissor.y0; sy1_[c] = g.scissor.y1 - 1;
        zte_[c] = g.ztest; zmsk_[c] = !g.zwrite;
        ztst_[c] = static_cast<uint8_t>(g.zfunc & 3u);
        tex0_[c].tfx = static_cast<uint8_t>(g.tex_tfx);
        tex0_[c].tcc = g.tex_tcc;
        prim_ = (prim_ & ~((1u << 5) | (1u << 6))) |
                (g.fge ? (1u << 5) : 0u) | (g.abe ? (1u << 6) : 0u);
        pabe_ = g.pabe; colclamp_ = g.colclamp;  // rt11
      }
      ++tri_i; ++rt47b_replayed;
      Vertex vs[3];
      for (int i = 0; i < 3; ++i) {
        vs[i] = gpu_vertex_back(t[i]);
        vq_[i] = QVertex{t[i].fx, t[i].fy, vs[i].c, t[i].z,
                         t[i].u16, t[i].v16, t[i].fog};
      }
      emit_with_pipe(c, [&](auto& pipe) {
        if (bs.tme)
          draw_textured_tri(pipe, c, vs[0], vs[1], vs[2], bs.iip);
        else
          fill_triangle(pipe, vs[0], vs[1], vs[2], scissor(c));
      });
    }
    size_t spr_i = 0;
    for (const auto& sp : gpu_batch_.sprites) {
      if (spr_i < gpu_batch_.sprite_segs.size()) {
        const GpuSegState& g = gpu_batch_.sprite_segs[spr_i];
        clamp_[c] = g.clamp_reg; alpha_[c] = g.alpha_reg;
        test_[c] = g.test_reg; tex1_[c] = g.tex1_reg;
        fogcol_ = g.fogcol;
        sx0_[c] = g.scissor.x0; sx1_[c] = g.scissor.x1 - 1;
        sy0_[c] = g.scissor.y0; sy1_[c] = g.scissor.y1 - 1;
        zte_[c] = g.ztest; zmsk_[c] = !g.zwrite;
        ztst_[c] = static_cast<uint8_t>(g.zfunc & 3u);
        tex0_[c].tfx = static_cast<uint8_t>(g.tex_tfx);
        tex0_[c].tcc = g.tex_tcc;
        prim_ = (prim_ & ~((1u << 5) | (1u << 6))) |
                (g.fge ? (1u << 5) : 0u) | (g.abe ? (1u << 6) : 0u);
        pabe_ = g.pabe; colclamp_ = g.colclamp;  // rt11
      }
      ++spr_i; ++rt47b_replayed;
      for (int i = 0; i < 2; ++i) {
        const Vertex v = gpu_vertex_back(sp.v[i]);
        vq_[i] = QVertex{sp.v[i].fx, sp.v[i].fy, v.c, sp.v[i].z,
                         sp.v[i].u16, sp.v[i].v16, sp.v[i].fog};
      }
      const bool was_deferred = executing_deferred_;
      executing_deferred_ = true;  // prim ja contada na diversao
      draw_sprite_inner();
      executing_deferred_ = was_deferred;
    }
    gpu_replaying_ = false;
    restore_state(cur);
    ++clut_content_gen_[c];
    if (rt47b_blend_batch && gpu_sink_)
      gpu_sink_->note_rt47b_blend_replay(
          rt47b_prims > 0 && rt47b_replayed == rt47b_prims);
  }
  gpu_batch_.clear();
}

inline void GsCore::flush_pending_copy() {
  if (!pending_valid_ || executing_deferred_) return;
  pending_valid_ = false;
  st_.defer_flush_px += uint64_t(pend_px_);
  StateSnap cur = capture_state();
  restore_state(pending_);
  // rt10: a copia diferida escreve VRAM sem passar pela
  // barreira do sink -- valid stale, memo de textura velho e
  // merge posterior sobrescrevendo a copia (bugs de imagem
  // kgtk). Barreira fina antes de executar: materializa dirty
  // que cruza fonte/destino, subtrai valid do destino e
  // registra a escrita no memo (touch2 write=dst read=src).
  if (gpu_sink_ &&
      (!gpu_batch_.empty() || gpu_sink_->resident_dirty() ||
       gpu_sink_->resident_valid())) {
    std::vector<std::pair<uint32_t, uint32_t>> wr, rd;
    std::vector<GpuWriteRect> rects, read_rects;
    GpuRt68WriteKind kind = GpuRt68WriteKind::Unknown;
    bool write_exact = false, read_complete = true;
    cpu_prim_touch(2, wr, rd, rects, read_rects, kind,
                   write_exact, read_complete);
    gpu_sink_->set_barrier_touch4(wr, rd, rects, read_rects,
                                  kind, write_exact,
                                  read_complete);
    flush_gpu_batch(GpuFlushReason::CpuPrim);
  }
  executing_deferred_ = true;
  draw_sprite_counted();
  executing_deferred_ = false;
  restore_state(cur);
}

}  // namespace ur::gs
