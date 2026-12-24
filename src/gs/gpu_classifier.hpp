// src/gs/gpu_classifier.hpp
// Passo 2 (23/12/2026): classificacao PURA de primitiva GS em
// familia de custo + tier de risco p/ draw GPU. Sem deko3d, sem
// codigo de terceiro (crystal-engine GPL e so ideia de classificar
// por estado; desenho e predicados sao daqui).
//
// Log do Victor c92ca133 (urban__6__0_mkhy.log, present=3000)
// matou o tier1 como familia alvo: elig=0, blendtri=8.623.645
// prims/2,056B bbox_px (tme 1,935B, abe 2,056B, fge 1,462B,
// feedback conservador 308M, atest 1,8M), sprconst=36.904/1,259B,
// sprtexop=710.132/1,026B, sprother=402.333/535M. A familia real
// e tri texturizado indexado com blend+fog e sprite const/texop.
// Tiers por risco (cada um atras de flag propria, default OFF):
// - T1 gs_gpu_opaque_tri: tri sem TME/ABE/FGE/atest (o antigo
//   tier1; volume zero no log, mantido provado).
// - T2 gs_gpu_sprite: sprite const (sem TME, core mantem CPU:
//   const_fill) e sprite texturizado de qualquer formato que
//   texel_rgba decodifica (CT32/24/16/16S, T8/T4/T8H/T4H com
//   CLUT snapshot), ABE ausente/identidade/dual-source, tfx
//   qualquer (shader == apply_tfx), atest off/Keep (rt7, log
//   4hrq: fam_sprtex=426164 + fam_sprother=266826 fora por
//   texfmt/state/fpsm/z; spr_px=1,05B, tspr~10ms/present).
//   FRAME CT32/CT24/CT16/CT16S (seed/merge por PSM no sink).
//   Z so bloqueia se depth importa (zwrite ou teste !=ALWAYS):
//   sprite_fast do combate tem zte=0/zmsk=1 com zpsm Z16 e
//   caia em rej_z+rej_state (425880) sem tocar depth.
// - T3 gs_gpu_texblend_tri: tri TME indexado T4/T8 (CLUT CSM1
//   carregada, tfx MODULATE/DECAL) ou tri sem TME, com ABE
//   ausente ou equacao identidade (combate usa ALPHA=0xa:
//   A=B=Zero,D=Src), FGE livre, atest off/Keep. Blend real,
//   tfx HIGHLIGHT, fonte CT/T8H/T4H, atest fail!=Keep, fbmsk,
//   DATE/FBA/feedback amostrado: recusados com bit contado
//   (tier 4 futuro; sink deko3d ja desenha blend real a +-1 LSB,
//   mas isso nao e pixel-identico vs CPU e exige gate proprio).
//
// Contrato fog/filtro (honesto): o core CPU hoje desenha prim
// FGE SEM fog e amostra textura NEAREST sem mip (TEX1 ignorado).
// Tier elegivel com FGE/TEX1 so e pixel-identico se o sink
// tambem nao aplicar fog e forcar nearest/no-mip. Survey mede
// FGE/fog por vertice e TEX1 p/ decidir quando ligar fog/filtro
// nos dois lados juntos (mudanca de imagem, gate do Victor).
//
// Invariantes (docs/PASSO2-CLASSIFICACAO-GS-GPU.md):
// - VRAM unica autoridade: draw GPU materializa de volta na VRAM
//   ou o sink recusa e o core faz replay CPU contado.
// - Elegivel e subconjunto do que o core desenha: prim que o
//   supported() pula (blend invalido/PABE/COLCLAMP=0, frame
//   ou Z psm nao suportado, TEX invalida/CSM2) nunca desvia --
//   GPU nao pode desenhar o que a CPU nao desenharia.
// - Fallback explicito: toda recusa tem bit contado no survey.
#pragma once
#include <cstdint>
#include "gs/alpha.hpp"  // rt12c premul/classe blend puros

namespace ur::gs {

// PSMs (espelho de sw:: em swizzle.hpp; duplicado p/ header puro
// nao arrastar swizzle/VRAM p/ quem so classifica).
inline constexpr uint32_t kGpuPsmCt32 = 0x00, kGpuPsmCt24 = 0x01;
inline constexpr uint32_t kGpuPsmCt16 = 0x02, kGpuPsmCt16s = 0x0A;
inline constexpr uint32_t kGpuPsmT8 = 0x13, kGpuPsmT4 = 0x14;
inline constexpr uint32_t kGpuPsmT8H = 0x1B, kGpuPsmT4Hl = 0x24,
                          kGpuPsmT4Hh = 0x2C;
inline constexpr uint32_t kGpuPsmZ32 = 0x30, kGpuPsmZ24 = 0x31,
                          kGpuPsmZ16 = 0x32, kGpuPsmZ16S = 0x3A;

enum class GpuFamily : uint8_t {
  OpaqueTriFlat = 0,   // tri sem TME/ABE/atest, flat
  OpaqueTriIip,        // tri sem TME/ABE/atest, gouraud
  OpaqueTriTexIdx,     // tri TME indexado ABE0 sem atest
  OpaqueTriTexCt,      // tri TME CT16/24/32 ABE0 sem atest
  BlendTri,            // tri ABE1 (familia real do combate)
  AtestTri,            // tri atest ligado, ABE0
  SpriteConst,         // sprite sem TME (tiras const do combate)
  SpriteTexOpaque,     // sprite TME ABE0 sem atest
  SpriteOther,         // sprite ABE1 e/ou atest (HUD vive aqui)
  PointLine,           // ponto/linha (volume desprezivel, software)
  Other,               // tipo invalido/estado fora do mapa
  Count
};
inline constexpr int kGpuFamilyCount = int(GpuFamily::Count);
inline const char* gpu_family_name(GpuFamily f) {
  switch (f) {
    case GpuFamily::OpaqueTriFlat: return "op_tri_flat";
    case GpuFamily::OpaqueTriIip: return "op_tri_iip";
    case GpuFamily::OpaqueTriTexIdx: return "op_tri_texidx";
    case GpuFamily::OpaqueTriTexCt: return "op_tri_texct";
    case GpuFamily::BlendTri: return "blend_tri";
    case GpuFamily::AtestTri: return "atest_tri";
    case GpuFamily::SpriteConst: return "spr_const";
    case GpuFamily::SpriteTexOpaque: return "spr_tex_op";
    case GpuFamily::SpriteOther: return "spr_other";
    case GpuFamily::PointLine: return "pt_line";
    default: return "other";
  }
}

// Tiers de risco. 0 = nao elegivel (software). Cada tier tem flag
// propria no core, default OFF: T1 gs_gpu_opaque_tri, T2
// gs_gpu_sprite, T3 gs_gpu_texblend_tri.
inline constexpr int kGpuTierCount = 4;  // indices 0..3

// Motivos de recusa (bitmask): o que impede a prim de entrar em
// T1-T3. Survey conta bbox_px por bit (tri+sprite; pode somar >
// total: mostra o que bloqueia a expansao p/ o tier 4).
enum GpuReject : uint32_t {
  kRejNone = 0,
  kRejPointLine = 1u << 0,
  kRejType = 1u << 1,       // tipo de prim invalido
  kRejTexFormat = 1u << 2,  // fonte fora dos tiers (tri CT/T8H/
                            // T4H/CT16; sprite indexado/CT24/CT16)
  kRejBlendEq = 1u << 3,    // ABE com equacao nao-identidade, ou
                            // invalida/PABE/COLCLAMP=0 (CPU pula)
  kRejAtestFail = 1u << 4,  // atest ligado com fail != Keep
  kRejFbmsk = 1u << 5,      // mascara de FB parcial
  kRejFba = 1u << 6,        // FBA=1 (alfa MSB forcado)
  kRejDate = 1u << 7,       // DATE (destination alpha test)
  kRejAa1 = 1u << 8,        // AA1 (CPU desenha aliased, GPU nao desvia)
  kRejFix = 1u << 9,        // PRIM.FIX fragment value
  kRejFramePsm = 1u << 10,  // FRAME != CT32 (CT24/Z16 = HUD, fora)
  kRejZ = 1u << 11,         // zpsm != Z24/Z32 ou ZTST NEVER c/ teste
  kRejFeedback = 1u << 12,  // regiao amostrada cruza FB/Z
  kRejClut = 1u << 13,      // indexado sem CLUT carregada ou CSM2
  kRejState = 1u << 14,     // TEST alto/scanmsk/dither/TEX invalida/
                            // sprite largo demais p/ o caminho CPU
  kRejTfx = 1u << 15,       // tfx HIGHLIGHT/HIGHLIGHT2 em tri
};
inline constexpr int kGpuRejectBits = 16;
inline const char* gpu_reject_name(int bit) {
  static const char* kNames[kGpuRejectBits] = {
      "ptline", "type",   "texfmt", "blendeq", "atestfail", "fbmsk",
      "fba",    "date",   "aa1",    "fix",     "fpsm",      "z",
      "feedback", "clut", "state",  "tfx"};
  return (bit >= 0 && bit < kGpuRejectBits) ? kNames[bit] : "?";
}

// Snapshot completo do estado que decide a prim. Quem chama (core)
// preenche do estado vigente; classifier nao le VRAM nem registrador.
struct GpuPrimState {
  uint32_t prim = 0;        // PRIM cru (tipo/iip/tme/fge/abe/aa1/fst/ctxt/fix)
  uint32_t fbp = 0, fbw = 1, frame_psm = 0, fbmsk = 0;
  uint32_t zbp = 0, zpsm = kGpuPsmZ32;
  bool zte = false, zmsk = true;   // zmsk=1: nao escreve Z
  uint32_t ztst = 1;               // 0 NEVER 1 ALWAYS 2 GEQUAL 3 GREATER
  uint64_t test_reg = 0;           // TEST cru (ate/atst/aref/afail/date/zte/ztst)
  uint64_t alpha_reg = 0;          // ALPHA cru (A/B/C/D/FIX)
  bool pabe = false, colclamp = true;
  bool fba = false;                // FBA do contexto
  uint32_t scanmsk = 0;            // SCANMSK global
  bool dthe = false;               // DTHE global (dither)
  bool tex_valid = false;
  uint32_t tex_psm = 0, tex_tbp0 = 0, tex_tbw = 1, tex_tw = 0, tex_th = 0;
  uint32_t tex_tfx = 0; bool tex_tcc = true;
  uint32_t tex_cbp = 0, tex_cpsm = 0, tex_csa = 0; bool tex_csm = false;
  uint32_t tex_cld = 0;
  bool clut_loaded = false;
  uint64_t clut_gen = 0;           // geracao de conteudo da CLUT (core)
  uint32_t texa_ta0 = 0, texa_ta1 = 0x80; bool texa_aem = false;
  uint64_t clamp_reg = 0;
  uint64_t tex1_reg = 0;           // TEX1 cru (filtro/mip; CPU ignora)
  // Feedback: regiao AMOSTRADA (UV dos vertices + wrap) cruza FB/Z
  // (caller). whole = textura inteira cruza (estimativa antiga,
  // survey mede o quanto ela superestimava: 308M px no mkhy).
  bool tex_fb_overlap = false;
  bool tex_fb_overlap_whole = false;
  uint32_t fog_min = 255, fog_max = 255;  // F dos vertices da prim
  uint32_t fogcol = 0;                    // FOGCOL (0x00BBGGRR)
  int32_t sc_x0 = 0, sc_y0 = 0, sc_x1 = 0, sc_y1 = 0;  // scissor [x0,x1)
  uint64_t bbox_px = 0;  // bbox clipado no scissor (proxy de custo)
  int32_t bbox_w = 0, bbox_h = 0;
  uint32_t z_vmax = 0;  // maior Z dos vertices (Z16 exato rt8)
};

struct GpuDecision {
  GpuFamily family = GpuFamily::Other;
  int tier = 0;              // 0 software; 1/2/3 elegivel (flag do tier)
  bool eligible = false;     // tier > 0
  uint32_t reject = kRejNone;
  uint64_t state_key = 0;    // igualdade = mesmo estado GPU (batch/run)
  // Estado efetivo p/ o draw (so valido se eligible):
  bool ztest = false, zwrite = false;
  uint32_t zfunc = 1;        // ztst efetivo (ALWAYS se so escreve)
  bool blend_identity = false;  // ABE1 com equacao identidade
  int blend_class = 0;  // rt12c: 0 sem/ident 1 dual C>128 2 outro
  bool atest_keep = false;      // atest ligado, fail=Keep
  bool feedback = false;        // amostrado cruza FB/Z: sink
                                // decide (dirty/bbox) ou recusa
};

namespace gpu_detail {
inline uint64_t mix(uint64_t h, uint64_t v) {
  h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
  return h;
}
inline bool tex_indexed(uint32_t psm) {
  return psm == kGpuPsmT8 || psm == kGpuPsmT4 || psm == kGpuPsmT8H ||
         psm == kGpuPsmT4Hl || psm == kGpuPsmT4Hh;
}
// Equacao ALPHA valida (A/B/C/D <= 2) e identidade de RGB com
// alfa=As: A==B e D==Src (combate: ALPHA=0xa). C nao importa.
inline bool alpha_valid(uint64_t reg) {
  return (reg & 3u) <= 2u && ((reg >> 2) & 3u) <= 2u &&
         ((reg >> 4) & 3u) <= 2u && ((reg >> 6) & 3u) <= 2u;
}
inline bool alpha_identity(uint64_t reg) {
  return alpha_valid(reg) && (reg & 3u) == ((reg >> 2) & 3u) &&
         ((reg >> 6) & 3u) == 0u;
}
}  // namespace gpu_detail

// Classifica + decide o tier. Pura: mesmo estado -> mesma decisao.
inline GpuDecision gpu_classify(const GpuPrimState& s) {
  using namespace gpu_detail;
  GpuDecision d;
  const uint32_t type = s.prim & 7u;
  const bool iip = (s.prim >> 3) & 1u, tme = (s.prim >> 4) & 1u;
  const bool fge = (s.prim >> 5) & 1u, abe = (s.prim >> 6) & 1u;
  const bool aa1 = (s.prim >> 7) & 1u, fix = (s.prim >> 10) & 1u;
  const bool atest = (s.test_reg & 1u) != 0;
  const uint32_t afail = uint32_t((s.test_reg >> 12) & 3u);
  const bool date = (s.test_reg >> 14) & 1u;
  const bool is_tri = type >= 3 && type <= 5;
  const bool is_sprite = type == 6;
  d.blend_identity = abe && alpha_identity(s.alpha_reg);
  d.blend_class = gs_alpha_blend_class(abe, s.alpha_reg, s.frame_psm);
  d.atest_keep = atest && afail == 0;

  // Familia (mutuamente exclusiva, ordem = custo/semantica dominante).
  if (is_tri) {
    if (abe) d.family = GpuFamily::BlendTri;
    else if (atest) d.family = GpuFamily::AtestTri;
    else if (!tme) d.family = iip ? GpuFamily::OpaqueTriIip
                                  : GpuFamily::OpaqueTriFlat;
    else d.family = tex_indexed(s.tex_psm) ? GpuFamily::OpaqueTriTexIdx
                                           : GpuFamily::OpaqueTriTexCt;
  } else if (is_sprite) {
    if (!tme) d.family = GpuFamily::SpriteConst;
    else if (!abe && !atest) d.family = GpuFamily::SpriteTexOpaque;
    else d.family = GpuFamily::SpriteOther;
  } else if (type <= 2) {
    d.family = GpuFamily::PointLine;
  } else {
    d.family = GpuFamily::Other;
  }

  // Bloqueios duros p/ T1-T3 (todos contados, nao so o primeiro).
  uint32_t r = kRejNone;
  if (type <= 2) r |= kRejPointLine;
  if (!is_tri && !is_sprite && type > 2) r |= kRejType;
  if (tme) {
    if (!s.tex_valid) r |= kRejState;
    if (tex_indexed(s.tex_psm) && (!s.clut_loaded || s.tex_csm))
      r |= kRejClut;
    if (s.tex_fb_overlap) r |= kRejFeedback;
    if (is_tri || is_sprite) {
      // Todo formato que texel_rgba decodifica igual ao fetch
      // CPU (CT32/24/16/16S, T8/T4, T8H/T4H com CLUT snapshot)
      // -- decode do sink e o mesmo texel_rgba, tri e sprite.
      // Log qhgu rej_texfmt=603921; log 4hrq rej_texfmt=692486
      // (sprite CT24 tbp0=0 + indexado HUD fora). tfx qualquer:
      // shader replica apply_tfx inteiro (HIGHLIGHT incluso).
      if (s.tex_psm != kGpuPsmCt32 && s.tex_psm != kGpuPsmCt24 &&
          s.tex_psm != kGpuPsmCt16 && s.tex_psm != kGpuPsmCt16s &&
          s.tex_psm != kGpuPsmT8 && s.tex_psm != kGpuPsmT4 &&
          s.tex_psm != kGpuPsmT8H && s.tex_psm != kGpuPsmT4Hl &&
          s.tex_psm != kGpuPsmT4Hh)
        r |= kRejTexFormat;
      // rt12: T8/T4 tbw impar/<2 nao recusa mais (prova em
      // gpu_sink_plan rt12_pure: stride tbw>>1 e o do
      // enderecamento e o do footprint/hash; decode texel_rgba
      // == fetch CPU). rej_texfmt restante = psm desconhecido.
    }
  }
  // Blend real entra (T3 tri, T2 sprite) quando a equacao tem
  // forma dual-source exata a +-1 LSB (gpu_blend_state:
  // C!=DstAlpha, beta!=1+C/128). Log qhgu rej_blendeq=333279;
  // log 4hrq sprite alpha=0x44 (Src-Dst)*As/128+Dst = dual ok.
  if (abe && !d.blend_identity) {
    const uint32_t ba = uint32_t(s.alpha_reg & 3u);
    const uint32_t bb = uint32_t((s.alpha_reg >> 2) & 3u);
    const uint32_t bc = uint32_t((s.alpha_reg >> 4) & 3u);
    const uint32_t bd = uint32_t((s.alpha_reg >> 6) & 3u);
    // C=DstAlpha com FRAME CT24: dst da CPU e 0x80 constante
    // (VramPsmSink get CT24 forca alfa 0x80) = FIX 128 exato.
    // rt12c: premul fora de [0,1] c/ dst de sinal oposto =
    // clamp UNORM de out0 quebraria o pixel (fora do dominio
    // dual C>128 da sonda): recusa contada, replay CPU.
    const uint64_t eff_reg =
        (bc == 1u && s.frame_psm == kGpuPsmCt24)
            ? ((s.alpha_reg & ~0x30ull & ~(0xFFull << 32)) |
               (2ull << 4) | (128ull << 32))
            : s.alpha_reg;
    const bool dual_ok = (is_tri || is_sprite) && alpha_valid(s.alpha_reg) &&
                         (bc != 1u || s.frame_psm == kGpuPsmCt24) &&
                         !(ba == 1u && bb != 1u && bd == 1u) &&
                         !gs_alpha_premul_unsafe(eff_reg);
    if (!dual_ok) r |= kRejBlendEq;
  }
  if (abe && (s.pabe || !s.colclamp)) r |= kRejBlendEq;  // CPU pula
  if (atest && afail != 0) r |= kRejAtestFail;  // dual-pass rt8
  // FBMSK byte-mask (cada byte 00/FF): color write mask do
  // Tegra por canal, exato. Mascara parcial de bits segue fora.
  if (s.fbmsk != 0) {
    bool byte_mask = true;
    for (int i = 0; i < 4; ++i) {
      const uint32_t b = (s.fbmsk >> (8 * i)) & 0xFFu;
      if (b != 0 && b != 0xFFu) byte_mask = false;
    }
    if (!byte_mask) r |= kRejFbmsk;
  }
  // FBA/DATE/AA1/FIX: a CPU ignora os quatro (FBA/DATE so
  // armazenados, AA1 desenha aliased fora do strict, FIX nem
  // lido) -- GPU ignorar igual e pixel-identico ao caminho
  // atual. Bit segue contado no survey, nao e bloqueio (rt8).
  if (s.fba) r |= kRejFba;
  if (date) r |= kRejDate;
  if (aa1) r |= kRejAa1;
  if (fix) r |= kRejFix;
  // FRAME de cor que o sink semeia/mergeia por PSM (CT24
  // preserva byte alfa no merge; CT16/S expand16/pack16
  // roundtrip exato). Log 4hrq rej_fpsm=442034 (dst CT24/16S).
  if (s.frame_psm != kGpuPsmCt32 && s.frame_psm != kGpuPsmCt24 &&
      s.frame_psm != kGpuPsmCt16 && s.frame_psm != kGpuPsmCt16s)
    r |= kRejFramePsm;
  // TEST alto: supported() pula a prim -- GPU nao desenha.
  // SCANMSK/DTHE: core CPU ignora os dois (so armazena), sink
  // ignorar = mesma imagem; nao bloqueia (rej_state=425880 no
  // log 4hrq era scanmsk/dthe sobre sprite sem depth).
  if ((s.test_reg & 0xFFF80000ull) != 0) r |= kRejState;
  // Sprite clipado >1280px de largura: caminho CPU nao desenha
  // (u_table de 1280); GPU nao pode desenhar o que a CPU nao fez.
  if (is_sprite && s.bbox_w > 1280) r |= kRejState;
  // Z: depth so importa com zwrite ou teste != ALWAYS. Sem
  // isso (zte=0 ou ALWAYS, zmsk=1) qualquer zpsm passa: pixel
  // nao le nem escreve Z (sprite_fast 425880 no log 4hrq).
  // Com depth, so Z24 (ZF32 exato); Z32/Z16 recusados aqui p/
  // nao desviar+replayar em ciclo no sink.
  const bool depth_needed = !s.zmsk || (s.zte && s.ztst != 1u);
  // Z24 exato em ZF32; Z16/Z16S exato se todo vertice cabe em
  // 16 bits (interpolacao/mascara da CPU nao enrola; seed/merge
  // por read_px/write_px do zpsm no sink, rt8).
  if (depth_needed && s.zpsm != kGpuPsmZ24 &&
      !((s.zpsm == kGpuPsmZ16 || s.zpsm == kGpuPsmZ16S) &&
        s.z_vmax <= 0xFFFFu))
    r |= kRejZ;
  if (s.zte && s.ztst == 0) r |= kRejZ;  // NEVER nao escreve nada
  // B2: zpsm invalido com zte||!zmsk = CPU pula a prim
  // (supported U_DEPTH); GPU nao pode desenhar o que CPU pulou
  // (zte ALWAYS+zmsk com zpsm lixo desenhava no rt7).
  if ((s.zte || !s.zmsk) && s.zpsm != kGpuPsmZ32 &&
      s.zpsm != kGpuPsmZ24 && s.zpsm != kGpuPsmZ16 &&
      s.zpsm != kGpuPsmZ16S)
    r |= kRejZ;
  d.reject = r;

  // Forma do tier (risco crescente). Sem bloqueio = elegivel.
  int shape = 0;
  if (is_tri)
    shape = (!tme && !abe && !fge && !atest) ? 1 : 3;
  else if (is_sprite)
    shape = 2;
  // Feedback (tri e sprite) nao e recusa dura: sink confere
  // footprint amostrado x dirty do RT/bbox do batch e recusa
  // contado (replay apos materializar) so se cruza de verdade.
  d.feedback = (is_tri || is_sprite) && (r & kRejFeedback) != 0;
  // Nao-bloqueios contados: feedback (sink decide), atest fail
  // (dual-pass no sink), FBA/DATE/AA1/FIX (CPU ignora).
  const uint32_t r_soft = kRejFeedback | kRejAtestFail | kRejFba |
                          kRejDate | kRejAa1 | kRejFix;
  const uint32_t r_hard = r & ~r_soft;
  d.tier = (shape > 0 && r_hard == kRejNone) ? shape : 0;
  d.eligible = d.tier > 0;
  d.ztest = s.zte;
  d.zwrite = !s.zmsk;
  d.zfunc = s.zte ? s.ztst : 1u;  // so escreve = ALWAYS

  // Chave de batch: so o que o sink nao troca por segmento.
  // Log qhgu (rt4): flush_state=514235 p/ 701284 divertidos --
  // clamp_reg (regiao do atlas por objeto) e afins mudavam quase
  // toda prim, batch ~1,3 prim caia no refuse_small e replayava
  // na CPU (672297 prims), e cada replay/barreira matava epoch+
  // cache de textura (tex_hit=0, upload 4MB x255). Campos por
  // prim viram GpuSegState (uniform/estado por draw no sink,
  // restaurado por prim no replay): clamp, alpha identidade,
  // test/atest, zte/zmsk/ztst, scissor, tfx/tcc, abe/fge,
  // fogcol, tex1 (fog/filtro ignorados dos dois lados). Batch
  // quebra so em tier, tme/iip, FB, Z (zbp/zpsm = chave do
  // epoch residente), textura/CLUT/texa (decode/upload unico).
  uint64_t h = 0x243F6A8885A308D3ull;
  h = mix(h, uint64_t(d.tier));
  // rt12c: classe de blend na chave (0 sem/identidade, 1 dual
  // C>128, 2 outro real): recusa dual do sink (sonda) nao
  // arrasta prim de outra classe no mesmo batch p/ replay.
  // rt13: so a classe 1 separa -- 0 e 2 submetem igual (alpha
  // por segmento no sink); separar 0/2 fragmentou batches
  // 11257->22876 no log tbb2 sem ganho (colateral ja era 0).
  h = mix(h, uint64_t(d.blend_class == 1 ? 1 : 0) + 0xB1E4Dull);
  h = mix(h, s.prim & (1u << 4));  // tme
  if (tme && is_tri) h = mix(h, iip ? 1u : 0u);
  h = mix(h, uint64_t(s.fbp) | (uint64_t(s.fbw) << 16) |
                 (uint64_t(s.frame_psm) << 24) | (uint64_t(s.fbmsk) << 32));
  h = mix(h, uint64_t(s.zbp) | (uint64_t(s.zpsm) << 16));
  if (tme) {
    h = mix(h, uint64_t(s.tex_tbp0) | (uint64_t(s.tex_tbw) << 16) |
                   (uint64_t(s.tex_psm) << 24) | (uint64_t(s.tex_tw) << 32) |
                   (uint64_t(s.tex_th) << 40));
    h = mix(h, uint64_t(s.tex_cbp) | (uint64_t(s.tex_cpsm) << 16) |
                   (uint64_t(s.tex_csa) << 24) | (s.tex_csm ? 1ull << 32 : 0));
    h = mix(h, s.clut_gen);  // CLUT recarregada = outro batch
    h = mix(h, uint64_t(s.texa_ta0) | (uint64_t(s.texa_ta1) << 8) |
                   (s.texa_aem ? 1ull << 16 : 0));
  }
  d.state_key = h;
  return d;
}

// Survey: familias (prims+bbox_px), elegivel por tier, recusa px
// por motivo, subfamilias que decidem a expansao (equacao blend
// A/B/C/D, tfx/tcc, formato textura/CLUT, ztest/zmsk/ztst/zpsm,
// atest func/fail, feedback amostrado x inteiro, fog, filtro
// TEX1, clamp, fst/iip, frame psm) e runs consecutivos de mesmo
// estado nos tiers elegiveis (batch puro grande = submit GPU
// amortizavel; run curto = ping-pong CPU/GPU).
struct GpuSurvey {
  uint64_t fam_prims[kGpuFamilyCount] = {};
  uint64_t fam_bbox_px[kGpuFamilyCount] = {};
  uint64_t eligible_prims = 0, eligible_bbox_px = 0;
  uint64_t eligible_noz_prims = 0, eligible_noz_bbox_px = 0;
  uint64_t tier_prims[kGpuTierCount] = {};   // indice = tier (0=software)
  uint64_t tier_bbox_px[kGpuTierCount] = {};
  uint64_t reject_px[kGpuRejectBits] = {};   // tri+sprite
  // Subfamilias (bbox_px salvo nota):
  uint64_t abe_prims = 0, abe_px = 0, blend_id_px = 0, blend_real_px = 0,
           blend_bad_px = 0;  // invalida/PABE/COLCLAMP=0 (CPU pula)
  uint64_t eq_a_px[3] = {}, eq_b_px[3] = {}, eq_c_px[3] = {},
           eq_d_px[3] = {};   // so equacao valida com ABE
  // rt12c: premul recusado (px/prims + ultimo alpha_reg) e
  // px por classe de blend (0 sem/ident 1 dual 2 outro).
  uint64_t premul_px = 0, premul_prims = 0, premul_alpha_reg = 0;
  uint64_t blend_class_px[3] = {};
  uint64_t tfx_px[4] = {}, tcc_px[2] = {};          // TME
  uint64_t tex_psm_px[10] = {};  // ct32 ct24 ct16 ct16s t8 t4 t8h t4hl t4hh outra
  uint64_t clut_cpsm_px[4] = {};  // indexado: ct32 ct16 ct16s outra
  uint64_t clut_missing_px = 0, csm_px = 0;
  uint64_t ztest_px[2] = {}, zmsk_px[2] = {}, ztst_px[4] = {},
           zpsm_px[5] = {};  // z32 z24 z16 z16s outra
  uint64_t atest_px[2] = {}, atest_fail_px[4] = {}, atest_func_px[8] = {};
  uint64_t feedback_px = 0, feedback_whole_px = 0,
           feedback_whole_only_px = 0;  // TME: amostrado / inteiro / so inteiro
  uint64_t fge_px[2] = {}, fog_all255_px = 0, fog_some_px = 0;
  uint64_t tex1_nearest_px = 0, tex1_linear_px = 0, tex1_mip_px = 0;  // TME
  uint64_t clamp_wms_px[4] = {}, clamp_wmt_px[4] = {};                // TME
  uint64_t fst_px[2] = {}, iip_px[2] = {};  // fst TME; iip tri
  uint64_t frame_psm_px[5] = {};  // ct32 ct24 ct16 ct16s outra
  uint64_t classify_calls = 0;
  uint64_t classify_us_sampled = 0;  // amostrado 1/64 pelo core (x64)
  // Runs (tiers elegiveis): fechados + corrente.
  uint64_t runs = 0, run_prims_ge8 = 0, run_prims_ge32 = 0;
  uint64_t run_bbox_px_ge8 = 0, max_run = 0;
  uint64_t cur_key = 0, cur_len = 0, cur_bbox_px = 0;
  bool cur_active = false;

  void close_run() {
    if (!cur_active) return;
    ++runs;
    if (cur_len > max_run) max_run = cur_len;
    if (cur_len >= 8) { run_prims_ge8 += cur_len; run_bbox_px_ge8 += cur_bbox_px; }
    if (cur_len >= 32) run_prims_ge32 += cur_len;
    cur_active = false; cur_len = 0; cur_bbox_px = 0;
  }
  // Barreira de ordem (xfer/present/flush): run nao cruza.
  void barrier() { close_run(); }

  void note(const GpuPrimState& s, const GpuDecision& d) {
    // rt16: classify_calls e contado pelo core em toda
    // classificacao (survey on ou off); contar aqui tambem
    // dobrava com survey ON e zerava a amostragem com OFF.
    const int f = int(d.family);
    ++fam_prims[f];
    fam_bbox_px[f] += s.bbox_px;
    ++tier_prims[d.tier];
    tier_bbox_px[d.tier] += s.bbox_px;
    const uint32_t type = s.prim & 7u;
    const bool is_tri = type >= 3 && type <= 5;
    const bool is_sprite = type == 6;
    const bool tme = (s.prim >> 4) & 1u, abe = (s.prim >> 6) & 1u;
    const bool fge = (s.prim >> 5) & 1u;
    const uint64_t px = s.bbox_px;
    if (is_tri || is_sprite) {
      uint32_t r = d.reject;
      while (r) {
        const int bit = __builtin_ctz(r);
        reject_px[bit] += px;
        r &= r - 1;
      }
      if (abe) {
        ++abe_prims; abe_px += px;
        blend_class_px[d.blend_class] += px;
        if (!d.blend_identity && gs_alpha_premul_unsafe(s.alpha_reg)) {
          premul_px += px; ++premul_prims;
          premul_alpha_reg = s.alpha_reg;
        }
        if (!gpu_detail::alpha_valid(s.alpha_reg) || s.pabe || !s.colclamp)
          blend_bad_px += px;
        else {
          eq_a_px[s.alpha_reg & 3u] += px;
          eq_b_px[(s.alpha_reg >> 2) & 3u] += px;
          eq_c_px[(s.alpha_reg >> 4) & 3u] += px;
          eq_d_px[(s.alpha_reg >> 6) & 3u] += px;
          if (d.blend_identity) blend_id_px += px;
          else blend_real_px += px;
        }
      }
      ztest_px[s.zte ? 1 : 0] += px;
      zmsk_px[s.zmsk ? 1 : 0] += px;
      if (s.zte) ztst_px[s.ztst & 3u] += px;
      zpsm_px[s.zpsm == kGpuPsmZ32 ? 0 : s.zpsm == kGpuPsmZ24 ? 1
              : s.zpsm == kGpuPsmZ16 ? 2 : s.zpsm == kGpuPsmZ16S ? 3 : 4] += px;
      const bool atest = (s.test_reg & 1u) != 0;
      atest_px[atest ? 1 : 0] += px;
      if (atest) {
        atest_fail_px[(s.test_reg >> 12) & 3u] += px;
        atest_func_px[(s.test_reg >> 1) & 7u] += px;
      }
      fge_px[fge ? 1 : 0] += px;
      if (fge) {
        if (s.fog_min >= 255) fog_all255_px += px;
        else fog_some_px += px;
      }
      frame_psm_px[s.frame_psm == kGpuPsmCt32 ? 0
                   : s.frame_psm == kGpuPsmCt24 ? 1
                   : s.frame_psm == kGpuPsmCt16 ? 2
                   : s.frame_psm == kGpuPsmCt16s ? 3 : 4] += px;
      if (is_tri) iip_px[((s.prim >> 3) & 1u) ? 1 : 0] += px;
      if (tme) {
        tfx_px[s.tex_tfx & 3u] += px;
        tcc_px[s.tex_tcc ? 1 : 0] += px;
        tex_psm_px[s.tex_psm == kGpuPsmCt32 ? 0 : s.tex_psm == kGpuPsmCt24 ? 1
                   : s.tex_psm == kGpuPsmCt16 ? 2 : s.tex_psm == kGpuPsmCt16s ? 3
                   : s.tex_psm == kGpuPsmT8 ? 4 : s.tex_psm == kGpuPsmT4 ? 5
                   : s.tex_psm == kGpuPsmT8H ? 6 : s.tex_psm == kGpuPsmT4Hl ? 7
                   : s.tex_psm == kGpuPsmT4Hh ? 8 : 9] += px;
        if (gpu_detail::tex_indexed(s.tex_psm)) {
          clut_cpsm_px[s.tex_cpsm == 0 ? 0 : s.tex_cpsm == kGpuPsmCt16 ? 1
                       : s.tex_cpsm == kGpuPsmCt16s ? 2 : 3] += px;
          if (!s.clut_loaded) clut_missing_px += px;
          if (s.tex_csm) csm_px += px;
        }
        if (s.tex_fb_overlap) feedback_px += px;
        if (s.tex_fb_overlap_whole) {
          feedback_whole_px += px;
          if (!s.tex_fb_overlap) feedback_whole_only_px += px;
        }
        const uint32_t mmag = uint32_t((s.tex1_reg >> 5) & 1u);
        const uint32_t mmin = uint32_t((s.tex1_reg >> 6) & 7u);
        const uint32_t mxl = uint32_t((s.tex1_reg >> 2) & 7u);
        if (mmag == 0 && mmin == 0) tex1_nearest_px += px;
        else tex1_linear_px += px;
        if (mxl > 0) tex1_mip_px += px;
        clamp_wms_px[s.clamp_reg & 3u] += px;
        clamp_wmt_px[(s.clamp_reg >> 2) & 3u] += px;
        fst_px[((s.prim >> 8) & 1u) ? 1 : 0] += px;
      }
    }
    if (d.eligible) {
      ++eligible_prims;
      eligible_bbox_px += px;
      if (!d.ztest && !d.zwrite) {
        ++eligible_noz_prims;
        eligible_noz_bbox_px += px;
      }
    }
    if (!d.eligible) { close_run(); return; }
    if (cur_active && cur_key == d.state_key) {
      ++cur_len; cur_bbox_px += px;
    } else {
      close_run();
      cur_active = true; cur_key = d.state_key;
      cur_len = 1; cur_bbox_px = px;
    }
  }
};

}  // namespace ur::gs
