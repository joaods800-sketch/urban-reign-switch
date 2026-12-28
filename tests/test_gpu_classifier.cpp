// tests/test_gpu_classifier.cpp
// Passo2 tiers: classifier puro (familia/tier/recusa/chave), survey
// (tiers/subfamilias/runs) e equivalencia pixel a pixel dos tiers
// atras de flag default OFF: T1 tri opaco, T2 sprite const/texop
// CT32, T3 tri texturizado T4/T8 com blend identidade+fog+atest
// Keep (familia real do log mkhy). Stream misto executado (a) tudo
// CPU flags OFF, (b) flags ON + sink-modelo host (seed/desenha
// fora/merge na VRAM unica), (c) sink recusando 1o submit (replay
// CPU), (d) flags ON sem sink, (e) so T2 ON. VRAM palavra a
// palavra identica; fallback/flag_off/no_sink sempre contados;
// strict golden nunca desvia. Blend real valido desvia desde
// rt64 (amplo dual rt63 ou feedback exato da equacao inteira);
// equacao invalida e ABE+PABE/COLCLAMP=0 (CPU pula a prim)
// seguem recusando contado.
#include <algorithm>
#include <cstring>
#include <vector>
#include "check.hpp"
#include "gs/gif_writer.hpp"
#include "gs/gpu_classifier.hpp"
#include "gs/gpu_model.hpp"
#include "gs/gs_core.hpp"
#include "gs/vram.hpp"
#include "util/crc32.hpp"

using namespace ur;
using namespace ur::gs;

static GpuPrimState base_state() {
  GpuPrimState s;
  s.prim = 3;  // tri flat, sem TME/ABE
  s.fbp = 0; s.fbw = 10; s.frame_psm = kGpuPsmCt32; s.fbmsk = 0;
  s.zbp = 140; s.zpsm = kGpuPsmZ24;
  s.zte = true; s.zmsk = false; s.ztst = 2;  // GEQUAL + escreve Z
  s.test_reg = (1ull << 16) | (2ull << 17);
  s.alpha_reg = 0xa;  // identidade (combate mkhy)
  s.sc_x0 = 0; s.sc_y0 = 0; s.sc_x1 = 640; s.sc_y1 = 448;
  s.bbox_px = 1000; s.bbox_w = 40; s.bbox_h = 25;
  return s;
}
static GpuPrimState tex_tri_state() {  // T3: T4 IIP ABE-id FGE
  GpuPrimState s = base_state();
  s.prim = 3u | (1u << 3) | (1u << 4) | (1u << 5) | (1u << 6);
  s.tex_valid = true; s.tex_psm = kGpuPsmT4; s.tex_tbp0 = 310;
  s.tex_tbw = 2; s.tex_tw = 7; s.tex_th = 7; s.tex_tfx = 0;
  s.tex_tcc = true; s.tex_cbp = 340; s.tex_cpsm = 0; s.tex_cld = 1;
  s.clut_loaded = true; s.clut_gen = 7;
  s.fog_min = 90; s.fog_max = 255; s.fogcol = 0x00112233;
  return s;
}

static void test_classifier() {
  const GpuPrimState base = base_state();
  GpuDecision d = gpu_classify(base);
  CHECK(d.family == GpuFamily::OpaqueTriFlat);
  CHECK(d.tier == 1 && d.eligible && d.reject == kRejNone);
  CHECK(d.ztest && d.zwrite && d.zfunc == 2);

  auto flip = [&](auto fn, uint32_t bit) {
    GpuPrimState s = base; fn(s);
    GpuDecision dd = gpu_classify(s);
    CHECK(!dd.eligible && dd.tier == 0);
    CHECK((dd.reject & bit) != 0);
  };
  {  // blend real tri dual-source = T3 (rt5)
    GpuPrimState s = base; s.prim |= 1u << 6; s.alpha_reg = 0x44;
    CHECK(gpu_classify(s).tier == 3 && gpu_classify(s).eligible);
  }
  {  // rt64 feedback exato: C=DstAlpha (0x54) e beta=1+C/128
     // (A=Dst,B=Zero,D=Dst) sem forma dual, mas elegiveis T3
     // (modelo exato == gs_alpha_blend_eq, test_gpu_sink_plan).
    GpuPrimState s = base; s.prim |= 1u << 6; s.alpha_reg = 0x54;
    GpuDecision dd = gpu_classify(s);
    CHECK(dd.tier == 3 && dd.eligible &&
          (dd.reject & kRejBlendEq) == 0);
    s.alpha_reg = 1u | (2u << 2) | (1u << 6);
    dd = gpu_classify(s);
    CHECK(dd.tier == 3 && dd.eligible &&
          (dd.reject & kRejBlendEq) == 0);
  }
  // Equacao invalida (A=3 ou C=3) segue recusando: CPU pula.
  flip([](GpuPrimState& s) { s.prim |= 1u << 6; s.alpha_reg = 0x03; },
       kRejBlendEq);
  flip([](GpuPrimState& s) { s.prim |= 1u << 6; s.alpha_reg = 0x74; },
       kRejBlendEq);
  {  // rt12: T4/T8 tbw impar/<2 elegivel (prova footprint/
    // decode em test_gpu_sink_plan rt12_pure); psm desconhecido
    // segue recusando texfmt.
    GpuPrimState s = tex_tri_state(); s.tex_tbw = 3; s.tex_th = 8;
    GpuDecision dd = gpu_classify(s);
    CHECK(dd.eligible && (dd.reject & kRejTexFormat) == 0);
    s.tex_tbw = 1;
    CHECK(gpu_classify(s).eligible);
    s.tex_tbw = 2;
    CHECK(gpu_classify(s).eligible);
    s.tex_psm = 0x07;  // psm nao decodificavel
    dd = gpu_classify(s);
    CHECK(!dd.eligible && (dd.reject & kRejTexFormat) != 0);
  }
  // rt8 estados gratis (CPU ignora / dual-pass / byte-mask):
  // elegivel, bit segue contado no survey.
  auto soft = [&](auto fn, uint32_t bit) {
    GpuPrimState s = base; fn(s);
    GpuDecision dd = gpu_classify(s);
    CHECK(dd.eligible);
    CHECK((dd.reject & bit) != 0);
  };
  soft([](GpuPrimState& s) { s.test_reg |= 1 | (1ull << 12); },
       kRejAtestFail);
  { GpuPrimState s = base; s.fbmsk = 0xFF000000u;  // byte-mask
    CHECK(gpu_classify(s).eligible); }
  soft([](GpuPrimState& s) { s.fba = true; }, kRejFba);
  soft([](GpuPrimState& s) { s.test_reg |= 1ull << 14; }, kRejDate);
  soft([](GpuPrimState& s) { s.prim |= 1u << 7; }, kRejAa1);
  soft([](GpuPrimState& s) { s.prim |= 1u << 10; }, kRejFix);
  flip([](GpuPrimState& s) { s.fbmsk = 0x0F000000u; }, kRejFbmsk);
  // Z16 exato so com z_vmax <= 0xFFFF; zpsm invalido c/ zte recusa.
  { GpuPrimState s = base; s.zpsm = kGpuPsmZ16; s.z_vmax = 0xFFFF;
    CHECK(gpu_classify(s).eligible); }
  flip([](GpuPrimState& s) { s.zpsm = kGpuPsmZ16; s.z_vmax = 0x10000; },
       kRejZ);
  flip([](GpuPrimState& s) { s.zpsm = 0x20; }, kRejZ);
  { GpuPrimState s = base; s.prim |= 1u << 6;
    s.alpha_reg = 0x54; s.frame_psm = kGpuPsmCt24;  // C=Ad CT24
    CHECK(gpu_classify(s).eligible); }
  // rt7: FRAME CT24/CT16 elegivel (seed/merge por PSM);
  // PSM de textura/Z no FRAME segue fora.
  { GpuPrimState s = base; s.frame_psm = kGpuPsmCt24;
    CHECK(gpu_classify(s).eligible); }
  { GpuPrimState s = base; s.frame_psm = kGpuPsmCt16s;
    CHECK(gpu_classify(s).eligible); }
  flip([](GpuPrimState& s) { s.frame_psm = kGpuPsmT8; }, kRejFramePsm);
  flip([](GpuPrimState& s) { s.zpsm = kGpuPsmZ32; }, kRejZ);
  flip([](GpuPrimState& s) { s.ztst = 0; }, kRejZ);
  // rt7: SCANMSK/DTHE ignorados pela CPU = elegivel.
  { GpuPrimState s = base; s.scanmsk = 1; s.dthe = true;
    CHECK(gpu_classify(s).eligible); }
  // rt7: depth irrelevante (zte=0/zmsk=1) com zpsm Z16 passa
  // (sprite_fast do log 4hrq, rej_z+rej_state=425880).
  { GpuPrimState s = base; s.zte = false; s.zmsk = true;
    s.zpsm = kGpuPsmZ16; s.scanmsk = 2; s.dthe = true;
    CHECK(gpu_classify(s).eligible); }
  flip([](GpuPrimState& s) { s.test_reg |= 1ull << 20; }, kRejState);
  flip([](GpuPrimState& s) { s.prim = 1; }, kRejPointLine);
  flip([](GpuPrimState& s) { s.prim = 7; }, kRejType);
  // ABE identidade / FGE / atest Keep sozinhos = T3 elegivel.
  {
    GpuPrimState s = base; s.prim |= 1u << 6;
    d = gpu_classify(s);
    CHECK(d.tier == 3 && d.eligible && d.blend_identity);
    s = base; s.prim |= 1u << 5;
    CHECK(gpu_classify(s).tier == 3);
    s = base; s.test_reg |= 1 | (6ull << 1) | (40ull << 4);
    d = gpu_classify(s);
    CHECK(d.tier == 3 && d.atest_keep);
    // PABE/COLCLAMP=0 com ABE: supported() da CPU pula a prim
    // (U_ABE); GPU nao pode desenhar o que a CPU pulou -- vale
    // p/ identidade (acima, alpha 0xa) e blend real (0x44).
    // rt64 tinha removido a recusa: bug real, restaurada rt69.
    s = base; s.prim |= 1u << 6; s.pabe = true;
    CHECK(!gpu_classify(s).eligible &&
          (gpu_classify(s).reject & kRejBlendEq));
    s.pabe = false; s.colclamp = false;
    CHECK(!gpu_classify(s).eligible &&
          (gpu_classify(s).reject & kRejBlendEq));
    s = base; s.prim |= 1u << 6; s.alpha_reg = 0x44; s.pabe = true;
    CHECK(!gpu_classify(s).eligible &&
          (gpu_classify(s).reject & kRejBlendEq));
    s.pabe = false; s.colclamp = false;
    CHECK(!gpu_classify(s).eligible &&
          (gpu_classify(s).reject & kRejBlendEq));
    // Sem ABE, PABE/COLCLAMP nao afetam a prim (CPU desenha).
    s = base; s.pabe = true; s.colclamp = false;
    CHECK(gpu_classify(s).eligible);
  }
  // T3 texturizado (familia do combate) e suas recusas.
  {
    const GpuPrimState t = tex_tri_state();
    d = gpu_classify(t);
    CHECK(d.family == GpuFamily::BlendTri);
    CHECK(d.tier == 3 && d.eligible && d.reject == kRejNone);
    auto tflip = [&](auto fn, uint32_t bit) {
      GpuPrimState s = t; fn(s);
      GpuDecision dd = gpu_classify(s);
      CHECK(!dd.eligible && (dd.reject & bit) != 0);
    };
    { GpuPrimState s = t; s.alpha_reg = 0x54;  // C=Ad: exact rt64
      GpuDecision dd = gpu_classify(s);
      CHECK(dd.tier == 3 && dd.eligible &&
            (dd.reject & kRejBlendEq) == 0); }
    tflip([](GpuPrimState& s) { s.alpha_reg = 0x03; }, kRejBlendEq);
    tflip([](GpuPrimState& s) { s.pabe = true; }, kRejBlendEq);
    tflip([](GpuPrimState& s) { s.colclamp = false; }, kRejBlendEq);
    // CT32/T8H/T4HH decodificam igual ao fetch CPU: T3 (rt5).
    { GpuPrimState s = t; s.tex_tfx = 2;  // HIGHLIGHT: shader==CPU
      CHECK(gpu_classify(s).eligible); }
    { GpuPrimState s = t; s.tex_tfx = 3;
      CHECK(gpu_classify(s).eligible); }
    tflip([](GpuPrimState& s) { s.clut_loaded = false; }, kRejClut);
    tflip([](GpuPrimState& s) { s.tex_csm = true; }, kRejClut);
    { GpuPrimState s = t; s.tex_fb_overlap = true;
      GpuDecision dd = gpu_classify(s);
      CHECK(dd.eligible && dd.feedback &&
            (dd.reject & kRejFeedback) != 0); }  // sink decide
    tflip([](GpuPrimState& s) { s.tex_valid = false; }, kRejState);
    GpuPrimState s = t; s.tex_psm = kGpuPsmT8; s.tex_tfx = 1;
    s.tex_tcc = false;
    CHECK(gpu_classify(s).tier == 3);  // T8 DECAL tcc0 tambem T3
    s = t; s.prim &= ~(1u << 3);       // flat texturizado
    CHECK(gpu_classify(s).tier == 3);
  }
  // T2 sprite: const, texturizado qualquer formato, blend
  // dual, FRAME CT24/CT16 (rt7, log 4hrq fam_sprtex/sprother).
  {
    GpuPrimState s = base; s.prim = 6;
    d = gpu_classify(s);
    CHECK(d.family == GpuFamily::SpriteConst && d.tier == 2);
    s.prim = 6 | (1u << 6);  // ABE identidade
    CHECK(gpu_classify(s).tier == 2);
    s.alpha_reg = 0x44;  // blend real dual-source: elegivel
    CHECK(gpu_classify(s).tier == 2 && gpu_classify(s).eligible);
    s.alpha_reg = 0x54;  // C=DstAlpha: feedback exato rt64, T2
    CHECK(gpu_classify(s).tier == 2 && gpu_classify(s).eligible &&
          (gpu_classify(s).reject & kRejBlendEq) == 0);
    s.alpha_reg = 0x03;  // invalida: recusa (CPU pula)
    CHECK(!gpu_classify(s).eligible &&
          (gpu_classify(s).reject & kRejBlendEq));
    s.alpha_reg = 0x44; s.pabe = true;  // CPU pula: recusa
    CHECK(!gpu_classify(s).eligible &&
          (gpu_classify(s).reject & kRejBlendEq));
    s.pabe = false; s.colclamp = false;
    CHECK(!gpu_classify(s).eligible &&
          (gpu_classify(s).reject & kRejBlendEq));
    s = base; s.prim = 6 | (1u << 4); s.tex_valid = true;
    s.tex_psm = kGpuPsmCt32;
    d = gpu_classify(s);
    CHECK(d.family == GpuFamily::SpriteTexOpaque && d.tier == 2);
    s.tex_psm = kGpuPsmT4Hh; s.clut_loaded = true;  // HUD indexado
    CHECK(gpu_classify(s).tier == 2 && gpu_classify(s).eligible);
    s.tex_psm = kGpuPsmCt24;
    CHECK(gpu_classify(s).tier == 2);
    s.tex_tfx = 3;  // HIGHLIGHT2 HUD
    CHECK(gpu_classify(s).tier == 2);
    s = base; s.prim = 6; s.frame_psm = kGpuPsmCt24;
    CHECK(gpu_classify(s).tier == 2);
    s.frame_psm = kGpuPsmCt16s;
    CHECK(gpu_classify(s).tier == 2);
    // Feedback de sprite: sink decide (como tri).
    s = base; s.prim = 6 | (1u << 4); s.tex_valid = true;
    s.tex_psm = kGpuPsmCt24; s.tex_fb_overlap = true;
    d = gpu_classify(s);
    CHECK(d.eligible && d.feedback);
    s = base; s.prim = 6; s.bbox_w = 1400;  // CPU nao desenha
    CHECK(gpu_classify(s).reject & kRejState);
    s = base; s.prim = 6 | (1u << 4) | (1u << 6); s.tex_valid = true;
    s.tex_psm = kGpuPsmCt32;
    CHECK(gpu_classify(s).family == GpuFamily::SpriteOther);
    CHECK(gpu_classify(s).tier == 2);
  }
  // Familias blend/atest/iip.
  {
    GpuPrimState s = base; s.prim |= 1u << 6; s.alpha_reg = 0x44;
    CHECK(gpu_classify(s).family == GpuFamily::BlendTri);
    s = base; s.test_reg |= 1;
    CHECK(gpu_classify(s).family == GpuFamily::AtestTri);
    s = base; s.prim |= 1u << 3;
    d = gpu_classify(s);
    CHECK(d.family == GpuFamily::OpaqueTriIip && d.tier == 1);
  }
  // Sem Z e so-escreve-Z sao elegiveis; zfunc efetivo ALWAYS.
  {
    GpuPrimState s = base; s.zte = false; s.zmsk = true;
    d = gpu_classify(s);
    CHECK(d.eligible && !d.ztest && !d.zwrite);
    s.zmsk = false; s.ztst = 0;
    d = gpu_classify(s);
    CHECK(d.eligible && !d.ztest && d.zwrite && d.zfunc == 1);
    s.zpsm = kGpuPsmZ32; s.zte = true; s.ztst = 3;
    CHECK(gpu_classify(s).reject & kRejZ);  // depth: so Z24 exato
  }
  // Chave de estado: destino/scissor/zfunc/CLUT/alpha/atest mudam;
  // tamanho nao; IIP so quebra com TME.
  {
    const uint64_t k0 = gpu_classify(base).state_key;
    CHECK(gpu_classify(base).state_key == k0);
    GpuPrimState s = base; s.fbp = 140;
    CHECK(gpu_classify(s).state_key != k0);
    // Segmento por prim (log qhgu): scissor/ztst/clamp/alpha/
    // test/tex1/fogcol/tfx NAO quebram batch (uniform por draw).
    s = base; s.sc_x1 = 320;
    CHECK(gpu_classify(s).state_key == k0);
    s = base; s.ztst = 3; s.test_reg = (1ull << 16) | (3ull << 17);
    CHECK(gpu_classify(s).state_key == k0);
    s = base; s.bbox_px = 5;
    CHECK(gpu_classify(s).state_key == k0);
    s = base; s.prim |= 1u << 3;  // IIP sem TME: mesmo batch
    CHECK(gpu_classify(s).state_key == k0);
    const GpuPrimState t = tex_tri_state();
    const uint64_t kt = gpu_classify(t).state_key;
    s = t; s.clut_gen = 8;
    CHECK(gpu_classify(s).state_key != kt);
    s = t; s.prim &= ~(1u << 3);  // flat x IIP texturizado quebra
    CHECK(gpu_classify(s).state_key != kt);
    s = t; s.alpha_reg = 0x2a;    // outra identidade: segmento
    CHECK(gpu_classify(s).state_key == kt);
    s = t; s.tex1_reg = 1ull << 5;  // filtro ignorado dos 2 lados
    CHECK(gpu_classify(s).state_key == kt);
    s = t; s.clamp_reg = 2u | (2u << 2) | (10u << 4) | (60u << 14) | (5u << 24) | (50ull << 34);
    CHECK(gpu_classify(s).state_key == kt);  // clamp do atlas
    s = t; s.tex_tbp0 = 999;  // textura muda: quebra
    CHECK(gpu_classify(s).state_key != kt);
    // Cobertura rt5: blend real tri dual-source, texfmt CT/T8H,
    // feedback suspeito elegivel (sink decide).
    s = t; s.alpha_reg = 0x44;  // (Src-Dst)*As+Dst
    CHECK(gpu_classify(s).eligible);
    // rt12c/rt13 state_key: so dual C>128 (1) separa batch;
    // identidade (0) e outro real (2) dividem (alpha por
    // segmento) -- separar 0/2 fragmentou batches no tbb2.
    {
      GpuPrimState id = t;  // alpha 0xa identidade
      GpuPrimState du = t; du.alpha_reg = 0x44;
      GpuPrimState ot = t;
      ot.alpha_reg = (0u) | (2u << 2) | (2u << 4) | (1u << 6) |
                     (64ull << 32);  // (Src-0)*FIX64+Dst
      CHECK(gpu_classify(id).blend_class == 0);
      CHECK(gpu_classify(du).blend_class == 1);
      CHECK(gpu_classify(ot).blend_class == 2);
      CHECK(gpu_classify(du).state_key != gpu_classify(id).state_key);
      CHECK(gpu_classify(ot).state_key == gpu_classify(id).state_key);
      CHECK(gpu_classify(ot).state_key != gpu_classify(du).state_key);
      CHECK(gpu_classify(ot).eligible);
      // Premul nocivo p/ dual (Src-Dst)*As+Src: elegivel via
      // feedback exato rt64; survey segue contando o premul.
      GpuPrimState pm = t;
      pm.alpha_reg = (0u) | (1u << 2) | (0u << 4) | (0u << 6);
      GpuDecision dp = gpu_classify(pm);
      CHECK(dp.eligible && (dp.reject & kRejBlendEq) == 0);
      GpuSurvey sv2;
      sv2.note(pm, dp);
      sv2.note(du, gpu_classify(du));
      CHECK(sv2.premul_prims == 1 && sv2.premul_px == pm.bbox_px);
      CHECK(sv2.premul_alpha_reg == pm.alpha_reg);
      CHECK(sv2.blend_class_px[1] == 2 * du.bbox_px);  // pm+du dual
    }
    s = t; s.alpha_reg = 0x54;  // C=DstAlpha: exact rt64
    CHECK(gpu_classify(s).eligible);
    s = t; s.tex_psm = kGpuPsmCt32;
    CHECK(gpu_classify(s).eligible);
    s = t; s.tex_psm = kGpuPsmT8H;
    CHECK(gpu_classify(s).eligible);
    s = t; s.tex_fb_overlap = true;
    d = gpu_classify(s);
    CHECK(d.eligible && d.feedback);
  }
  // Conversao de vertice exata em toda a faixa 12.4.
  for (int32_t fxv = -32768; fxv <= 65535; ++fxv) {
    const GpuVertex g = gpu_vertex(Vertex{fxv, fxv, Rgba8{1, 2, 3, 4}, 7});
    CHECK(g.x * 16.0f == float(fxv));
    CHECK(gpu_vertex_back(g).x == fxv);
  }
  std::printf("gpu_classifier: tiers/familias/recusas/chave/vertice OK\n");
}

static void test_survey() {
  GpuSurvey sv;
  const GpuPrimState base = base_state();
  for (int i = 0; i < 10; ++i) sv.note(base, gpu_classify(base));
  GpuPrimState blend = base; blend.prim |= 1u << 6;
  blend.alpha_reg = 0x44;  // blend real: T3, quebra run (tier)
  sv.note(blend, gpu_classify(blend));
  for (int i = 0; i < 5; ++i) sv.note(base, gpu_classify(base));
  // Subfamilias: tri tex blend-id+fog, sprite texop, feedback so
  // na textura inteira, atest fail.
  GpuPrimState t = tex_tri_state();
  t.tex_fb_overlap_whole = true; t.tex1_reg = 1ull << 5;  // linear
  sv.note(t, gpu_classify(t));
  GpuPrimState sp = base; sp.prim = 6 | (1u << 4); sp.tex_valid = true;
  sp.tex_psm = kGpuPsmCt32;
  sv.note(sp, gpu_classify(sp));
  GpuPrimState af = base; af.test_reg |= 1 | (6ull << 1) | (1ull << 12);
  sv.note(af, gpu_classify(af));
  sv.barrier();
  CHECK(sv.fam_prims[int(GpuFamily::OpaqueTriFlat)] == 15);
  CHECK(sv.fam_prims[int(GpuFamily::BlendTri)] == 2);
  CHECK(sv.tier_prims[1] == 15 && sv.tier_prims[2] == 1);
  CHECK(sv.tier_prims[3] == 3 && sv.tier_prims[0] == 0);
  CHECK(sv.eligible_prims == 19);
  CHECK(sv.reject_px[3] == 0);  // blend real dual nao recusa
  CHECK(sv.reject_px[4] == 1000);  // atestfail
  CHECK(sv.abe_prims == 2 && sv.blend_id_px == 1000);
  CHECK(sv.blend_real_px == 1000 && sv.blend_bad_px == 0);
  CHECK(sv.eq_a_px[0] == 1000 && sv.eq_a_px[2] == 1000);
  CHECK(sv.eq_b_px[1] == 1000 && sv.eq_b_px[2] == 1000);
  CHECK(sv.eq_d_px[0] == 1000);
  CHECK(sv.eq_d_px[1] == 1000);
  CHECK(sv.tfx_px[0] == 2000 && sv.tcc_px[1] == 2000);
  CHECK(sv.tex_psm_px[5] == 1000);  // T4
  CHECK(sv.tex_psm_px[0] == 1000);  // CT32
  CHECK(sv.clut_cpsm_px[0] == 1000 && sv.clut_missing_px == 0);
  CHECK(sv.ztest_px[1] == 19000 && sv.ztst_px[2] == 19000);
  CHECK(sv.zpsm_px[1] == 19000);    // Z24
  CHECK(sv.atest_px[1] == 1000 && sv.atest_fail_px[1] == 1000);
  CHECK(sv.atest_func_px[6] == 1000);
  CHECK(sv.feedback_px == 0 && sv.feedback_whole_px == 1000);
  CHECK(sv.feedback_whole_only_px == 1000);
  CHECK(sv.fge_px[1] == 1000 && sv.fog_some_px == 1000);
  CHECK(sv.tex1_linear_px == 1000 && sv.tex1_nearest_px == 1000);
  CHECK(sv.frame_psm_px[0] == 19000);
  CHECK(sv.runs == 6 && sv.max_run == 10);
  CHECK(sv.run_prims_ge8 == 10 && sv.run_prims_ge32 == 0);
  CHECK(sv.run_bbox_px_ge8 == 10000);
  std::printf("gpu_survey: tiers/subfamilias/recusa/runs OK\n");
}

// ---- streams p/ equivalencia pixel a pixel ----
static constexpr uint32_t OFX = 2048u * 16u, OFY = 2048u * 16u;
static uint32_t rng_state = 12345;
static uint32_t rnd() {
  rng_state = rng_state * 1664525u + 1013904223u;
  return rng_state >> 8;
}

static void ad_regs(GifWriter& w, std::vector<std::pair<uint8_t, uint64_t>> regs) {
  w.ad_begin(uint32_t(regs.size()));
  for (auto& r : regs) w.ad(r.first, r.second);
}
// FRAME fbp0 fbw10 CT32, ZBUF zbp210 Z24 escreve, TEST zte GEQUAL.
static void setup_opaque(GifWriter& w) {
  gif_setup_frame(w, 0, 10, 640, 448, OFX, OFY);
  ad_regs(w, {{R_ZBUF_1, 210ull | (1ull << 24)},
              {R_TEST_1, (1ull << 16) | (2ull << 17)},
              {R_ALPHA_1, 0x44ull}});
}
static void tri(GifWriter& w, uint32_t prim, const Vertex vs[3]) {
  w.tag(3, true, true, prim, 0, 2, 0x51);
  for (int i = 0; i < 3; ++i) {
    w.rgbaq(vs[i].c);
    w.xyz2(uint32_t(vs[i].x + int32_t(OFX)), uint32_t(vs[i].y + int32_t(OFY)),
           vs[i].z, false);
  }
}
static Vertex rv(int x, int y, uint32_t z) {
  return Vertex{fx(x) + int32_t(rnd() % 16), fx(y) + int32_t(rnd() % 16),
                Rgba8{uint8_t(rnd()), uint8_t(rnd()), uint8_t(rnd()),
                      uint8_t(128 + rnd() % 128)},
                z};
}

static GifWriter mixed_stream() {
  GifWriter w;
  setup_opaque(w);
  // 40 tris opacos T1 (flat+iip, z variando, subpixel).
  for (int i = 0; i < 40; ++i) {
    const int x = int(rnd() % 560), y = int(rnd() % 380);
    Vertex vs[3] = {rv(x, y, 1000 + rnd() % 500000),
                    rv(x + 20 + int(rnd() % 60), y + int(rnd() % 20),
                       1000 + rnd() % 500000),
                    rv(x + int(rnd() % 20), y + 20 + int(rnd() % 60),
                       1000 + rnd() % 500000)};
    tri(w, (i & 1) ? (3u | 8u) : 3u, vs);
  }
  // Intercalado CPU: blend real tri (ABE 0x44).
  {
    Vertex vs[3] = {rv(100, 100, 900000), rv(300, 120, 900000),
                    rv(120, 300, 900000)};
    tri(w, 3u | 8u | (1u << 6), vs);
  }
  for (int i = 0; i < 10; ++i) {
    const int x = int(rnd() % 560), y = int(rnd() % 380);
    Vertex vs[3] = {rv(x, y, 2000), rv(x + 40, y, 3000), rv(x, y + 40, 4000)};
    tri(w, 3u | 8u, vs);
  }
  // Sprite const: T2 (flag T2 off neste stream = CPU contado).
  {
    w.tag(2, true, true, 6u, 0, 2, 0x51);
    w.rgbaq(Rgba8{10, 200, 30, 128});
    w.xyz2(OFX + fx(50), OFY + fx(50), 999999, false);
    w.rgbaq(Rgba8{10, 200, 30, 128});
    w.xyz2(OFX + fx(200), OFY + fx(150), 999999, false);
  }
  // Atest Keep tri (T3, flag off = CPU) + fbmsk tri (CPU).
  ad_regs(w, {{R_TEST_1, 1ull | (6ull << 1) | (40ull << 4) |
                             (1ull << 16) | (2ull << 17)}});
  {
    Vertex vs[3] = {rv(0, 0, 950000), rv(640, 0, 950000), rv(0, 448, 950000)};
    tri(w, 3u | 8u, vs);
  }
  ad_regs(w, {{R_TEST_1, (1ull << 16) | (2ull << 17)},
              {R_FRAME_1, (10ull << 16) | (0xFF000000ull << 32)}});
  {
    Vertex vs[3] = {rv(200, 200, 960000), rv(500, 220, 960000),
                    rv(220, 420, 960000)};
    tri(w, 3u, vs);
  }
  ad_regs(w, {{R_FRAME_1, 10ull << 16},
              {R_SCISSOR_1, (319ull << 16) | (223ull << 48)},
              {R_TEST_1, 0ull},
              {R_ZBUF_1, 210ull | (1ull << 24) | (1ull << 32)}});
  for (int i = 0; i < 8; ++i) {
    const int x = int(rnd() % 280), y = int(rnd() % 200);
    Vertex vs[3] = {rv(x, y, 0), rv(x + 30, y + 5, 0), rv(x + 5, y + 30, 0)};
    tri(w, 3u | 8u, vs);
  }
  return w;
}

static void seed_vram(Vram& v) {
  uint32_t s = 999;
  for (uint32_t i = 0; i < kVramWords; ++i) {
    s = s * 1664525u + 1013904223u;
    v.data()[i] = s;  // FB/Z/textura/CLUT: padrao identico nos lados
  }
}
static bool same_vram(const Vram& a, const Vram& b) {
  return std::equal(a.data(), a.data() + kVramWords, b.data());
}

static void test_pixel_equivalence() {
  rng_state = 12345;
  const GifWriter w = mixed_stream();

  Vram va; seed_vram(va);
  GsStats sa;
  {
    GsCore g(va); g.set_gpu_survey_enabled(true);
    g.set_strict_golden_compat(false);
    CHECK(!g.gpu_opaque_tri_enabled());  // default OFF
    CHECK(!g.gpu_sprite_enabled() && !g.gpu_texblend_tri_enabled());
    g.feed(w.q.data(), w.qwords());
    g.flush_gpu_batch(GpuFlushReason::Materialize);
    sa = g.stats();
  }
  CHECK(sa.survey.tier_prims[1] >= 58);
  CHECK(sa.gpu_tier_flag_off[1] >= 58);
  CHECK(sa.gpu_diverted_tris == 0);
  CHECK(sa.survey.fam_prims[int(GpuFamily::BlendTri)] == 1);
  CHECK(sa.survey.fam_prims[int(GpuFamily::SpriteConst)] == 1);
  CHECK(sa.survey.fam_prims[int(GpuFamily::AtestTri)] == 1);
  CHECK(sa.survey.max_run >= 40);

  // (b) T1 ON + modelo host: pixel a pixel identico (T2/T3 CPU).
  Vram vb; seed_vram(vb);
  {
    GsCore g(vb); g.set_gpu_survey_enabled(true);
    g.set_strict_golden_compat(false);
    GpuModelSink model(vb);
    g.set_gpu_draw_sink(&model);
    g.set_gpu_opaque_tri_enabled(true);
    g.feed(w.q.data(), w.qwords());
    g.flush_gpu_batch(GpuFlushReason::Materialize);
    const GsStats& sb = g.stats();
    CHECK(sb.gpu_tier_diverted[1] >= 58);
    CHECK(sb.gpu_submit_calls >= 3);
    CHECK(sb.gpu_submit_tris == sb.gpu_diverted_tris);
    CHECK(sb.gpu_fallback_replays == 0);
    CHECK(model.merged_px > 0);
    std::printf("gpu_model T1: submits=%llu tris=%llu merged_px=%llu\n",
                (unsigned long long)sb.gpu_submit_calls,
                (unsigned long long)sb.gpu_submit_tris,
                (unsigned long long)model.merged_px);
  }
  CHECK(same_vram(va, vb));
  CHECK(util::crc32_words_le(va.data(), kVramWords) ==
        util::crc32_words_le(vb.data(), kVramWords));

  // (c) sink recusando o 1o submit: replay CPU, identico, contado.
  Vram vc; seed_vram(vc);
  {
    GsCore g(vc); g.set_gpu_survey_enabled(true);
    g.set_strict_golden_compat(false);
    GpuModelSink model(vc);
    model.set_fail_next(true);
    g.set_gpu_draw_sink(&model);
    g.set_gpu_opaque_tri_enabled(true);
    g.feed(w.q.data(), w.qwords());
    g.flush_gpu_batch(GpuFlushReason::Materialize);
    CHECK(g.stats().gpu_fallback_replays == 1);
    CHECK(g.stats().gpu_tier_replay[1] >= 40);
  }
  CHECK(same_vram(va, vc));

  // (d) flag ON sem sink: CPU, contado, identico.
  Vram vd; seed_vram(vd);
  {
    GsCore g(vd); g.set_gpu_survey_enabled(true);
    g.set_strict_golden_compat(false);
    g.set_gpu_opaque_tri_enabled(true);
    g.feed(w.q.data(), w.qwords());
    CHECK(g.stats().gpu_no_sink_tris >= 58);
    CHECK(g.stats().gpu_diverted_tris == 0);
  }
  CHECK(same_vram(va, vd));
  std::printf("gpu_pixel T1: CPU vs modelo vs replay vs sem-sink identicos\n");
}

// ---- stream da familia real (mkhy): T3 tex+blend-id+fog, T2
// sprite const/texop, HUD indexado/blend real software ----
// FB fbp0 (pag 0..139), Z zbp140 (140..299), texturas 310+,
// CLUT cbp340: regiao amostrada fora de FB/Z (sem feedback).
// TBP0/CBP/DBP em blocos de 64 palavras (pagina = valor/32).
static uint64_t tex0_reg(uint32_t tbp, uint32_t tbw, uint32_t psm,
                         uint32_t tw, uint32_t th, bool tcc, uint32_t tfx,
                         uint32_t cbp, uint32_t cld) {
  return uint64_t(tbp) | (uint64_t(tbw) << 14) | (uint64_t(psm) << 20) |
         (uint64_t(tw) << 26) | (uint64_t(th) << 30) |
         (tcc ? 1ull << 34 : 0) | (uint64_t(tfx) << 35) |
         (uint64_t(cbp) << 37) | (uint64_t(cld) << 61);
}
static uint64_t clamp_reg(uint32_t wms, uint32_t wmt, uint32_t minu,
                          uint32_t maxu, uint32_t minv, uint32_t maxv) {
  return uint64_t(wms) | (uint64_t(wmt) << 2) | (uint64_t(minu) << 4) |
         (uint64_t(maxu) << 14) | (uint64_t(minv) << 24) |
         (uint64_t(maxv) << 34);
}
static void uv_q(GifWriter& w, int u16, int v16) {
  w.q.push_back(uint64_t(uint32_t(u16) & 0x3FFFu) |
                (uint64_t(uint32_t(v16) & 0x3FFFu) << 32));
  w.q.push_back(0);
}
// Tri texturizado UV+RGBAQ+XYZF2 (fog por vertice).
static void tex_tri(GifWriter& w, uint32_t prim, const Vertex vs[3],
                    const int uv[3][2], const uint8_t fog[3]) {
  w.tag(3, true, true, prim, 0, 3, 0x413);
  for (int i = 0; i < 3; ++i) {
    uv_q(w, uv[i][0], uv[i][1]);
    w.rgbaq(vs[i].c);
    w.q.push_back(uint64_t(uint32_t(vs[i].x + int32_t(OFX)) & 0xFFFFu) |
                  (uint64_t(uint32_t(vs[i].y + int32_t(OFY)) & 0xFFFFu) << 32));
    w.q.push_back((uint64_t(vs[i].z & 0xFFFFFFu) << 4) |
                  (uint64_t(fog[i]) << 36));
  }
}
static void sprite_uv(GifWriter& w, uint32_t prim, Vertex a, Vertex b,
                      int ua, int va, int ub, int vb) {
  w.tag(2, true, true, prim, 0, 3, 0x513);
  uv_q(w, ua, va); w.rgbaq(a.c);
  w.xyz2(uint32_t(a.x + int32_t(OFX)), uint32_t(a.y + int32_t(OFY)), a.z, false);
  uv_q(w, ub, vb); w.rgbaq(b.c);
  w.xyz2(uint32_t(b.x + int32_t(OFX)), uint32_t(b.y + int32_t(OFY)), b.z, false);
}
static void sprite_const(GifWriter& w, uint32_t prim, Vertex a, Vertex b) {
  w.tag(2, true, true, prim, 0, 2, 0x51);
  w.rgbaq(a.c);
  w.xyz2(uint32_t(a.x + int32_t(OFX)), uint32_t(a.y + int32_t(OFY)), a.z, false);
  w.rgbaq(b.c);
  w.xyz2(uint32_t(b.x + int32_t(OFX)), uint32_t(b.y + int32_t(OFY)), b.z, false);
}
static Vertex sv_(int x, int y, uint32_t z, Rgba8 c) {
  return Vertex{fx(x), fx(y), c, z};
}
static void rand_tex_tris(GifWriter& w, uint32_t prim, int n, int uvmax) {
  for (int i = 0; i < n; ++i) {
    const int x = int(rnd() % 520), y = int(rnd() % 340);
    Vertex vs[3] = {rv(x, y, 400000 + rnd() % 200000),
                    rv(x + 30 + int(rnd() % 70), y + int(rnd() % 30),
                       400000 + rnd() % 200000),
                    rv(x + int(rnd() % 30), y + 30 + int(rnd() % 70),
                       400000 + rnd() % 200000)};
    int uv[3][2];
    uint8_t fog[3];
    for (int k = 0; k < 3; ++k) {
      uv[k][0] = int(rnd() % uint32_t(uvmax)) * 16 + int(rnd() % 16);
      uv[k][1] = int(rnd() % uint32_t(uvmax)) * 16 + int(rnd() % 16);
      fog[k] = uint8_t(rnd());
    }
    tex_tri(w, prim, vs, uv, fog);
  }
}
static void upload(GifWriter& w, uint32_t dbp, uint32_t dbw, uint32_t rw,
                   uint32_t rh, uint32_t pattern) {
  ad_regs(w, {{R_BITBLTBUF, (uint64_t(dbp) << 32) | (uint64_t(dbw) << 48)},
              {R_TRXPOS, 0ull},
              {R_TRXREG, uint64_t(rw) | (uint64_t(rh) << 32)},
              {R_TRXDIR, 0ull}});
  const uint32_t words = rw * rh;
  w.tag((words + 3) / 4, true, false, 0, 2, 0, 0);
  for (uint32_t i = 0; i < (words + 3) / 4; ++i) {
    const uint64_t a = pattern + i * 2654435761u;
    w.q.push_back(a | (a << 32));
    w.q.push_back((a ^ 0x9E3779B9u) | ((a ^ 0x9E3779B9u) << 32));
  }
}

static GifWriter tier_stream() {
  GifWriter w;
  gif_setup_frame(w, 0, 10, 640, 448, OFX, OFY);
  const uint64_t test_z = (1ull << 16) | (2ull << 17);  // zte GEQUAL
  const uint64_t test_keep = 1ull | (6ull << 1) | (40ull << 4) | test_z;
  ad_regs(w, {{R_ZBUF_1, 140ull | (1ull << 24)},       // Z24 escreve
              {R_TEST_1, test_z},
              {R_ALPHA_1, 0xaull},                     // blend identidade
              {R_CLAMP_1, 0ull},                       // repeat
              {R_TEX1_1, 0ull},
              {R_FOGCOL, 0x00112233ull},
              {R_TEX0_1, tex0_reg(310 * 32, 2, 0x14, 7, 7, true, 0, 340 * 32, 1)}});
  // 1) T3: T4 IIP TME FGE ABE-id (prim do combate mkhy 0x7c).
  rand_tex_tris(w, 3u | 8u | 16u | 32u | 64u, 12, 120);
  // 2) T3: T4 flat DECAL tcc0, clamp region-clamp, atest Keep.
  ad_regs(w, {{R_TEX0_1, tex0_reg(310 * 32, 2, 0x14, 7, 7, false, 1, 340 * 32, 1)},
              {R_CLAMP_1, clamp_reg(2, 2, 10, 60, 5, 50)},
              {R_TEST_1, test_keep}});
  rand_tex_tris(w, 3u | 16u | 64u, 6, 120);
  // 3) T3: T8 flat MODULATE, clamp region-repeat, sem FGE/atest.
  ad_regs(w, {{R_TEX0_1, tex0_reg(320 * 32, 2, 0x13, 7, 6, true, 0, 340 * 32, 1)},
              {R_CLAMP_1, clamp_reg(3, 3, 63, 64, 31, 32)},
              {R_TEST_1, test_z}});
  rand_tex_tris(w, 3u | 16u | 64u, 6, 120);
  // 4) CPU: tri tex blend real (tier 4) entre batches T3.
  ad_regs(w, {{R_ALPHA_1, 0x44ull}, {R_CLAMP_1, 0ull}});
  rand_tex_tris(w, 3u | 8u | 16u | 64u, 1, 120);
  ad_regs(w, {{R_ALPHA_1, 0xaull}, {R_TEST_1, test_keep}});
  // 5) T2: sprite const ABE-id + atest Keep + Z.
  for (int i = 0; i < 3; ++i)
    sprite_const(w, 6u | 64u,
                 sv_(40 + i * 90, 300, 800000, Rgba8{uint8_t(30 + i * 60),
                     200, 90, uint8_t(20 + i * 80)}),
                 sv_(110 + i * 90, 380, 800000, Rgba8{30, 200, 90, 128}));
  // 6) T2: sprite texop CT32 (normal, espelhado, escalado).
  ad_regs(w, {{R_TEX0_1, tex0_reg(350 * 32, 2, 0x00, 7, 6, true, 0, 340 * 32, 0)}});
  sprite_uv(w, 6u | 16u | 64u, sv_(20, 20, 810000, Rgba8{128, 128, 128, 128}),
            sv_(148, 84, 810000, Rgba8{128, 128, 128, 128}),
            0, 0, 128 * 16, 64 * 16);
  sprite_uv(w, 6u | 16u | 64u, sv_(200, 20, 810000, Rgba8{200, 90, 40, 90}),
            sv_(328, 84, 810000, Rgba8{200, 90, 40, 90}),
            128 * 16, 64 * 16, 0, 0);  // espelhado
  sprite_uv(w, 6u | 16u | 64u, sv_(380, 20, 810000, Rgba8{255, 255, 255, 255}),
            sv_(636, 180, 810000, Rgba8{255, 255, 255, 255}),
            8 * 16, 4 * 16, 40 * 16, 20 * 16);  // ampliado
  sprite_uv(w, 6u | 16u | 64u, sv_(20, 200, 810000, Rgba8{70, 160, 220, 30}),
            sv_(84, 232, 810000, Rgba8{70, 160, 220, 30}),
            0, 0, 128 * 16, 64 * 16);  // reduzido, atest corta alfa<40
  // 7) HUD software: sprite T4HH blend real (nunca desvia).
  ad_regs(w, {{R_TEX0_1, tex0_reg(330 * 32, 2, 0x2c, 7, 7, true, 0, 340 * 32, 1)},
              {R_ALPHA_1, 0x44ull}});
  sprite_uv(w, 6u | 16u | 64u, sv_(480, 300, 900000, Rgba8{255, 255, 255, 128}),
            sv_(620, 420, 900000, Rgba8{255, 255, 255, 128}),
            0, 0, 64 * 16, 32 * 16);
  sprite_uv(w, 6u | 16u | 64u, sv_(480, 180, 900000, Rgba8{255, 255, 255, 128}),
            sv_(560, 260, 900000, Rgba8{255, 255, 255, 128}),
            0, 0, 32 * 16, 32 * 16);
  // 8) T2: tira const 64x448 (sprconst grande do log).
  ad_regs(w, {{R_ALPHA_1, 0xaull}, {R_TEST_1, test_z}});
  sprite_const(w, 6u, sv_(576, 0, 820000, Rgba8{12, 34, 56, 128}),
               sv_(640, 448, 820000, Rgba8{12, 34, 56, 128}));
  // 9) CPU: tri tex com feedback amostrado (textura = FB).
  // 40 prims: feedback acumula em batch (rt5 flushava por prim,
  // batch de 1, refuse_small em tudo, submit=0 -- log 5dyj).
  ad_regs(w, {{R_TEX0_1, tex0_reg(0, 10, 0x14, 9, 8, true, 0, 340 * 32, 1)}});
  rand_tex_tris(w, 3u | 8u | 16u | 64u, 40, 120);
  // 10) T3 de volta + fbmsk CPU + atest-fail CPU no meio.
  ad_regs(w, {{R_TEX0_1, tex0_reg(310 * 32, 2, 0x14, 7, 7, true, 0, 340 * 32, 1)}});
  rand_tex_tris(w, 3u | 8u | 16u | 32u | 64u, 4, 120);
  ad_regs(w, {{R_FRAME_1, (10ull << 16) | (0xFF000000ull << 32)}});
  rand_tex_tris(w, 3u | 16u | 64u, 1, 120);
  ad_regs(w, {{R_FRAME_1, 10ull << 16},
              {R_TEST_1, 1ull | (6ull << 1) | (40ull << 4) |
                             (1ull << 12) | test_z}});  // afail=1
  rand_tex_tris(w, 3u | 16u | 64u, 1, 120);
  ad_regs(w, {{R_TEST_1, test_z}});
  // 11) Upload textura+CLUT (barreira xfer) e T3 amostrando novo.
  upload(w, 310 * 32, 2, 64, 32, 0x13572468u);
  upload(w, 340 * 32, 1, 64, 8, 0x24681357u);
  ad_regs(w, {{R_TEX0_1, tex0_reg(310 * 32, 2, 0x14, 7, 7, true, 0, 340 * 32, 1)}});
  rand_tex_tris(w, 3u | 8u | 16u | 32u | 64u, 4, 120);
  // 12) T2 texop DECAL tcc0 fecha o stream.
  ad_regs(w, {{R_TEX0_1, tex0_reg(350 * 32, 2, 0x00, 7, 6, false, 1, 340 * 32, 0)}});
  sprite_uv(w, 6u | 16u, sv_(100, 320, 830000, Rgba8{90, 90, 90, 200}),
            sv_(228, 384, 830000, Rgba8{90, 90, 90, 200}),
            0, 0, 128 * 16, 64 * 16);
  // 13) rt7: sprite CT24 escalado blend real tfx3 em FRAME
  // CT24; sprite T4 em FRAME CT16S sem depth (zmsk, zpsm Z16);
  // tri tfx3. Modelo == CPU palavra a palavra.
  ad_regs(w, {{R_FRAME_1, (10ull << 16) | (1ull << 24)},
              {R_ALPHA_1, 0x44ull},
              {R_TEX0_1, tex0_reg(350 * 32, 2, 0x01, 7, 6, true, 3, 340 * 32, 0)}});
  sprite_uv(w, 6u | 16u | 64u, sv_(30, 30, 840000, Rgba8{200, 100, 50, 90}),
            sv_(270, 150, 840000, Rgba8{200, 100, 50, 90}),
            0, 0, 64 * 16, 32 * 16);
  ad_regs(w, {{R_FRAME_1, 140ull | (10ull << 16) | (0x0Aull << 24)},
              {R_TEST_1, 0ull},
              {R_ZBUF_1, 210ull | (2ull << 24) | (1ull << 32)},
              {R_ALPHA_1, 0xaull},
              {R_TEX0_1, tex0_reg(310 * 32, 2, 0x14, 7, 7, true, 0, 340 * 32, 1)}});
  sprite_uv(w, 6u | 16u | 64u, sv_(10, 10, 0, Rgba8{128, 128, 128, 128}),
            sv_(330, 210, 0, Rgba8{128, 128, 128, 128}),
            0, 0, 128 * 16, 128 * 16);
  ad_regs(w, {{R_FRAME_1, 10ull << 16},
              {R_TEST_1, test_z},
              {R_ZBUF_1, 140ull | (1ull << 24)},
              {R_TEX0_1, tex0_reg(310 * 32, 2, 0x14, 7, 7, true, 3, 340 * 32, 1)}});
  rand_tex_tris(w, 3u | 8u | 16u | 64u, 4, 120);
  return w;
}

static void test_tier_equivalence() {
  rng_state = 777;
  const GifWriter w = tier_stream();

  // (a) flags OFF: tudo CPU, survey mede tiers/subfamilias.
  Vram va; seed_vram(va);
  GsStats sa;
  {
    GsCore g(va); g.set_gpu_survey_enabled(true);
    g.set_strict_golden_compat(false);
    g.feed(w.q.data(), w.qwords());
    g.flush_gpu_batch(GpuFlushReason::Materialize);
    sa = g.stats();
  }
  CHECK(sa.gpu_diverted_tris == 0);
  CHECK(sa.survey.tier_prims[3] >= 32);
  CHECK(sa.survey.tier_prims[2] >= 9);
  CHECK(sa.gpu_tier_flag_off[3] == sa.survey.tier_prims[3]);
  // Sprite const nunca desvia (bqtd): contado const_cpu, nao flag_off.
  CHECK(sa.gpu_const_sprite_cpu ==
        sa.gpu_family_prims[int(GpuFamily::SpriteConst)]);
  CHECK(sa.gpu_const_sprite_cpu == 4);
  CHECK(sa.gpu_tier_flag_off[2] ==
        sa.survey.tier_prims[2] - sa.gpu_const_sprite_cpu);
  // P0: family/eligible sempre contados (survey on aqui; em
  // producao survey OFF e os contadores seguem vivos).
  CHECK(sa.gpu_eligible_tier[3] == sa.survey.tier_prims[3]);
  CHECK(sa.gpu_eligible_tier[2] == sa.survey.tier_prims[2]);
  CHECK(sa.gpu_family_prims[int(GpuFamily::BlendTri)] > 0);
  CHECK(sa.survey.blend_id_px > 0 && sa.survey.blend_real_px > 0);
  CHECK(sa.survey.tex_psm_px[5] > 0);   // T4
  CHECK(sa.survey.tex_psm_px[4] > 0);   // T8
  CHECK(sa.survey.tex_psm_px[0] > 0);   // CT32 texop
  CHECK(sa.survey.tex_psm_px[8] > 0);   // T4HH HUD
  CHECK(sa.survey.feedback_px > 0);
  CHECK(sa.survey.fog_some_px > 0);
  CHECK(sa.survey.atest_fail_px[0] > 0 && sa.survey.atest_fail_px[1] > 0);
  // rt7: HUD indexado/blend nao rejeita mais (desvia T2).
  CHECK(sa.survey.reject_px[3] == 0);
  CHECK(sa.survey.reject_px[2] == 0);
  CHECK(sa.survey.reject_px[12] > 0);   // feedback
  for (int i = 0; i < kGpuRejectBits; ++i)
    if (sa.survey.reject_px[i])
      std::printf("  rej %s=%llu\n", gpu_reject_name(i),
                  (unsigned long long)sa.survey.reject_px[i]);
  std::printf("gpu_tiers survey: tier2=%llu tier3=%llu tier0=%llu\n",
              (unsigned long long)sa.survey.tier_prims[2],
              (unsigned long long)sa.survey.tier_prims[3],
              (unsigned long long)sa.survey.tier_prims[0]);

  // (b) T1+T2+T3 ON + modelo: pixel a pixel identico.
  Vram vb; seed_vram(vb);
  {
    GsCore g(vb); g.set_gpu_survey_enabled(true);
    g.set_strict_golden_compat(false);
    GpuModelSink model(vb);
    g.set_gpu_draw_sink(&model);
    g.set_gpu_opaque_tri_enabled(true);
    g.set_gpu_sprite_enabled(true);
    g.set_gpu_texblend_tri_enabled(true);
    g.feed(w.q.data(), w.qwords());
    g.flush_gpu_batch(GpuFlushReason::Materialize);
    const GsStats& sb = g.stats();
    CHECK(sb.gpu_tier_diverted[3] == sa.survey.tier_prims[3]);
    CHECK(sb.gpu_tier_diverted[2] ==
          sa.survey.tier_prims[2] - sa.gpu_const_sprite_cpu);
    CHECK(sb.gpu_const_sprite_cpu == sa.gpu_const_sprite_cpu);
    // P0 encaminhamento provado: eligible -> diverted -> submit.
    CHECK(sb.gpu_eligible_tier[3] == sb.gpu_tier_diverted[3]);
    CHECK(sb.gpu_submit_tier[3] > 0);
    // Batch feedback (40 prims, textura=FB) recusa no sink e
    // replaya CPU identico: submit = divertido - feedback.
    CHECK(sb.gpu_submit_tier_prims[3] == sb.gpu_tier_diverted[3] - 40);
    CHECK(sb.gpu_submit_tier_prims[2] == sb.gpu_tier_diverted[2]);
    CHECK(sb.gpu_fallback_replays == 1);
    CHECK(sb.gpu_tier_replay[3] == 40);
    CHECK(sb.gpu_submit_calls >= 6);  // estados/barreiras separam
    // Feedback nao flush por prim: 40 prims feedback = 1 batch.
    CHECK(sb.gpu_submit_calls < sb.gpu_diverted_tris / 4);
    CHECK(model.merged_px > 0);
    std::printf("gpu_model T2+T3: submits=%llu div2=%llu div3=%llu merged=%llu\n",
                (unsigned long long)sb.gpu_submit_calls,
                (unsigned long long)sb.gpu_tier_diverted[2],
                (unsigned long long)sb.gpu_tier_diverted[3],
                (unsigned long long)model.merged_px);
  }
  CHECK(same_vram(va, vb));
  CHECK(util::crc32_words_le(va.data(), kVramWords) ==
        util::crc32_words_le(vb.data(), kVramWords));

  // (c) sink recusa o 1o submit (batch T3): replay CPU identico.
  Vram vc; seed_vram(vc);
  {
    GsCore g(vc); g.set_gpu_survey_enabled(true);
    g.set_strict_golden_compat(false);
    GpuModelSink model(vc);
    model.set_fail_next(true);
    g.set_gpu_draw_sink(&model);
    g.set_gpu_sprite_enabled(true);
    g.set_gpu_texblend_tri_enabled(true);
    g.feed(w.q.data(), w.qwords());
    g.flush_gpu_batch(GpuFlushReason::Materialize);
    // 1 replay injetado + 1 batch feedback recusado.
    CHECK(g.stats().gpu_fallback_replays == 2);
    CHECK(g.stats().gpu_tier_replay[3] >= 12 + 40);
  }
  CHECK(same_vram(va, vc));

  // (d) flags ON sem sink: CPU contado, identico.
  Vram vd; seed_vram(vd);
  {
    GsCore g(vd); g.set_gpu_survey_enabled(true);
    g.set_strict_golden_compat(false);
    g.set_gpu_sprite_enabled(true);
    g.set_gpu_texblend_tri_enabled(true);
    g.feed(w.q.data(), w.qwords());
    CHECK(g.stats().gpu_no_sink_tris ==
          sa.survey.tier_prims[2] + sa.survey.tier_prims[3] -
              sa.gpu_const_sprite_cpu);
    CHECK(g.stats().gpu_diverted_tris == 0);
  }
  CHECK(same_vram(va, vd));

  // (e) so T2 ON: sprite desvia, T3 fica CPU contado, identico.
  Vram ve; seed_vram(ve);
  {
    GsCore g(ve);
    g.set_strict_golden_compat(false);
    GpuModelSink model(ve);
    g.set_gpu_draw_sink(&model);
    g.set_gpu_sprite_enabled(true);
    g.feed(w.q.data(), w.qwords());
    g.flush_gpu_batch(GpuFlushReason::Materialize);
    CHECK(g.stats().gpu_tier_diverted[2] ==
          sa.survey.tier_prims[2] - sa.gpu_const_sprite_cpu);
    CHECK(g.stats().gpu_tier_diverted[3] == 0);
    CHECK(g.stats().gpu_tier_flag_off[3] == sa.survey.tier_prims[3]);
  }
  CHECK(same_vram(va, ve));

  // Strict golden: flag ON nunca desvia (protege D1195719).
  Vram vf; seed_vram(vf);
  {
    GsCore g(vf);
    g.set_strict_golden_compat(true);
    GpuModelSink model(vf);
    g.set_gpu_draw_sink(&model);
    g.set_gpu_sprite_enabled(true);
    g.set_gpu_texblend_tri_enabled(true);
    g.feed(w.q.data(), w.qwords());
    g.flush_gpu_batch(GpuFlushReason::Materialize);
    CHECK(g.stats().gpu_diverted_tris == 0);
    CHECK(g.stats().gpu_strict_tris > 0);
  }
  std::printf("gpu_pixel T2+T3: CPU vs modelo vs replay vs sem-sink vs "
              "so-T2 identicos; strict nao desvia\n");
}

static void test_segment_stream() {
  // Clamp/alpha/atest mudando por tri (combate qhgu): um batch
  // so, modelo == CPU == replay. + blend real, CT32, feedback
  // disjunto do bbox.
  rng_state = 4242;
  GifWriter w;
  gif_setup_frame(w, 0, 10, 640, 448, OFX, OFY);
  const uint64_t test_z = (1ull << 16) | (2ull << 17);
  ad_regs(w, {{R_ZBUF_1, 140ull | (1ull << 24)},
              {R_TEST_1, test_z},
              {R_ALPHA_1, 0xaull},
              {R_TEX0_1, tex0_reg(310 * 32, 2, 0x14, 7, 7, true, 0, 340 * 32, 1)}});
  for (int i = 0; i < 24; ++i) {
    ad_regs(w, {{R_CLAMP_1, clamp_reg(2, 2, uint32_t(i % 40),
                                      uint32_t(60 + i % 40), 0, 90)},
                {R_ALPHA_1, (i % 3 == 0) ? 0x44ull : 0xaull},
                {R_TEST_1, (i % 4 == 0)
                     ? (1ull | (6ull << 1) | (uint64_t(20 + i) << 4) | test_z)
                     : test_z}});
    rand_tex_tris(w, 3u | 8u | 16u | 64u, 1, 120);
  }
  // CT32 tex tri blend real.
  ad_regs(w, {{R_TEX0_1, tex0_reg(350 * 32, 2, 0x00, 7, 6, true, 0, 340 * 32, 0)},
              {R_CLAMP_1, 0ull}, {R_ALPHA_1, 0x44ull}, {R_TEST_1, test_z}});
  rand_tex_tris(w, 3u | 8u | 16u | 64u, 6, 120);
  // Feedback disjunto: textura nas paginas 100.. do FB, bbox longe.
  ad_regs(w, {{R_TEX0_1, tex0_reg(100 * 32, 2, 0x14, 7, 7, true, 0, 340 * 32, 1)},
              {R_ALPHA_1, 0xaull}});
  {
    Vertex vs[3] = {rv(10, 10, 500000), rv(90, 10, 500000), rv(10, 90, 500000)};
    int uv[3][2] = {{0, 0}, {100 * 16, 0}, {0, 100 * 16}};
    uint8_t fog[3] = {255, 255, 255};
    tex_tri(w, 3u | 16u | 64u, vs, uv, fog);
  }
  Vram va; seed_vram(va);
  { GsCore g(va); g.set_strict_golden_compat(false);
    g.feed(w.q.data(), w.qwords()); }
  Vram vb; seed_vram(vb);
  uint64_t submits = 0, diverted = 0;
  { GsCore g(vb); g.set_strict_golden_compat(false);
    GpuModelSink model(vb);
    g.set_gpu_draw_sink(&model);
    g.set_gpu_texblend_tri_enabled(true);
    g.feed(w.q.data(), w.qwords());
    g.flush_gpu_batch(GpuFlushReason::Materialize);
    submits = g.stats().gpu_submit_calls;
    diverted = g.stats().gpu_diverted_tris;
    CHECK(g.stats().gpu_fallback_replays == 0);
  }
  CHECK(diverted == 31);
  // rt12c: classe blend na state_key quebra batch a cada troca
  // identidade<->dual (stream alterna a cada 3 prims: 18); clamp/
  // atest/test seguem segmento. Sink agrega pend entre batches.
  CHECK(submits <= 20);
  CHECK(same_vram(va, vb));
  // Replay do batch segmentado (sink recusa 1o): identico.
  Vram vc; seed_vram(vc);
  { GsCore g(vc); g.set_strict_golden_compat(false);
    GpuModelSink model(vc); model.set_fail_next(true);
    g.set_gpu_draw_sink(&model);
    g.set_gpu_texblend_tri_enabled(true);
    g.feed(w.q.data(), w.qwords());
    g.flush_gpu_batch(GpuFlushReason::Materialize);
    CHECK(g.stats().gpu_fallback_replays >= 1);
  }
  CHECK(same_vram(va, vc));
  std::printf("gpu_segment: clamp/alpha/atest por prim, blend real, "
              "CT32, feedback disjunto: modelo==CPU==replay submits=%llu\n",
              (unsigned long long)submits);
}

static void test_rt14_dual_clut() {
  // Dual C>128: sonda=0 nao desvia (CPU direto, contado);
  // sem sonda/ok desvia como antes. Pixel identico nos tres.
  auto dual_stream = [] {
    GifWriter w;
    setup_opaque(w);  // ALPHA=0x44 (dual C>128)
    Vertex vs[3] = {Vertex{fx(100), fx(100), Rgba8{200, 30, 30, 128}, 900000},
                    Vertex{fx(300), fx(120), Rgba8{30, 200, 30, 128}, 900000},
                    Vertex{fx(120), fx(300), Rgba8{30, 30, 200, 128}, 900000}};
    tri(w, 3u | 8u | (1u << 6), vs);
    return w;
  };
  const GifWriter w = dual_stream();
  Vram va; seed_vram(va);
  { GsCore g(va); g.set_strict_golden_compat(false);
    g.feed(w.q.data(), w.qwords()); }
  for (int probe : {-1, 0, 1}) {
    Vram vb; seed_vram(vb);
    GsCore g(vb); g.set_strict_golden_compat(false);
    GpuModelSink model(vb);
    model.set_dual_c128_ok(probe);
    model.set_blend_exact_ok(0);  // rt70: sem exact, gate rt14 vale
    g.set_gpu_draw_sink(&model);
    g.set_gpu_texblend_tri_enabled(true);
    g.feed(w.q.data(), w.qwords());
    g.flush_gpu_batch(GpuFlushReason::Materialize);
    if (probe == 0) {
      CHECK(g.stats().gpu_dual_cpu_prims == 1);
      CHECK(g.stats().gpu_diverted_tris == 0);
      CHECK(model.submits == 0);
    } else {
      CHECK(g.stats().gpu_dual_cpu_prims == 0);
      CHECK(g.stats().gpu_diverted_tris == 1);
    }
    CHECK(same_vram(va, vb));
  }
  // rt70: sonda clamp (0) + exact feedback (1) desvia dual
  // C>128 p/ GPU exata em vez de CPU intercalada (fl7e
  // rt14_dual_cpu=428113); pixel identico ao CPU.
  {
    Vram vb; seed_vram(vb);
    GsCore g(vb); g.set_strict_golden_compat(false);
    GpuModelSink model(vb);
    model.set_dual_c128_ok(0);
    model.set_blend_exact_ok(1);
    g.set_gpu_draw_sink(&model);
    g.set_gpu_texblend_tri_enabled(true);
    g.feed(w.q.data(), w.qwords());
    g.flush_gpu_batch(GpuFlushReason::Materialize);
    CHECK(g.stats().gpu_dual_cpu_prims == 0);
    CHECK(g.stats().gpu_dual_exact_prims == 1);
    CHECK(g.stats().gpu_diverted_tris == 1);
    CHECK(same_vram(va, vb));
  }
  // rt75: sprite dual C>128 (menu/HUD/Capcom) volta CPU
  // mesmo com exact disponivel; pixel == CPU puro. Tri dual
  // acima segue exact (combate suave sem replay pesado).
  {
    GifWriter sw_;
    gif_setup_frame(sw_, 0, 10, 640, 448, OFX, OFY);
    ad_regs(sw_, {{R_ZBUF_1, 140ull | (1ull << 24)},
                  {R_TEST_1, (1ull << 16) | (2ull << 17)},
                  {R_ALPHA_1, 0x44ull},
                  {R_TEX0_1, tex0_reg(350 * 32, 2, 0x00, 7, 6,
                                      true, 0, 340 * 32, 0)}});
    sprite_uv(sw_, 6u | 16u | 64u,
              sv_(20, 20, 810000, Rgba8{200, 30, 30, 200}),
              sv_(200, 120, 810000, Rgba8{200, 30, 30, 200}),
              0, 0, 100 * 16, 60 * 16);
    Vram vs_; seed_vram(vs_);
    { GsCore g(vs_); g.set_strict_golden_compat(false);
      g.feed(sw_.q.data(), sw_.qwords()); }
    Vram vt_; seed_vram(vt_);
    GsCore g(vt_); g.set_strict_golden_compat(false);
    GpuModelSink model(vt_);
    model.set_dual_c128_ok(0);
    model.set_blend_exact_ok(1);
    g.set_gpu_draw_sink(&model);
    g.set_gpu_sprite_enabled(true);
    g.feed(sw_.q.data(), sw_.qwords());
    g.flush_gpu_batch(GpuFlushReason::Materialize);
    CHECK(g.stats().gpu_rt75_sprite_dual_cpu == 1);
    CHECK(g.stats().gpu_dual_exact_prims == 0);
    CHECK(g.stats().gpu_tier_diverted[2] == 0);
    CHECK(same_vram(vs_, vt_));
  }
  // CLUT exato: cbp dentro da faixa do FB mas disjunto do
  // bbox do batch pendente nao flush; cbp sobre o bbox flush.
  {
    GifWriter cw;
    gif_setup_frame(cw, 0, 10, 640, 448, OFX, OFY);
    ad_regs(cw, {{R_ZBUF_1, 140ull | (1ull << 24)},
                 {R_TEST_1, (1ull << 16) | (2ull << 17)},
                 {R_ALPHA_1, 0xaull},
                 {R_TEX0_1, tex0_reg(310 * 32, 2, 0x14, 7, 7,
                                     true, 0, 340 * 32, 1)}});
    Vertex vs[3] = {sv_(10, 10, 500000, Rgba8{255, 255, 255, 255}),
                    sv_(90, 10, 500000, Rgba8{255, 255, 255, 255}),
                    sv_(10, 90, 500000, Rgba8{255, 255, 255, 255})};
    const int uv[3][2] = {{0, 0}, {100 * 16, 0}, {0, 100 * 16}};
    const uint8_t fog[3] = {255, 255, 255};
    tex_tri(cw, 3u | 16u | 64u, vs, uv, fog);
    // cbp pagina 100: faixa FB antiga disparava; bbox usa
    // paginas 0/1/10/11 (FB) e 210+ (Z): disjunto -> skip.
    ad_regs(cw, {{R_TEX0_1, tex0_reg(310 * 32, 2, 0x14, 7, 7,
                                     true, 0, 100 * 32, 1)}});
    // cbp pagina 0: sobre o bbox -> flush materialize.
    ad_regs(cw, {{R_TEX0_1, tex0_reg(310 * 32, 2, 0x14, 7, 7,
                                     true, 0, 0, 1)}});
    Vram vc; seed_vram(vc);
    GsCore g(vc); g.set_strict_golden_compat(false);
    GpuModelSink model(vc);
    g.set_gpu_draw_sink(&model);
    g.set_gpu_texblend_tri_enabled(true);
    g.feed(cw.q.data(), cw.qwords());
    CHECK(g.stats().gpu_diverted_tris == 1);
    // skip: TEX0 inicial (sem batch/dirty) + cbp100 disjunto.
    CHECK(g.stats().gpu_clut_mat_skip == 2);
    CHECK(g.stats().gpu_clut_mat_flush == 1);
    CHECK(model.submits == 1);  // flush do cbp sobre bbox
  }
  std::printf("rt14_dual_clut: dual sonda 0 CPU, CLUT exato "
              "skip/flush OK\n");
}

// rt16 BUG classify sampling: com survey OFF, classify_calls
// ficava 0 (so note() contava), toda prim pagava 2 steady_clock
// e classify_us saia x64. Contador conta toda classificacao;
// com survey ON nao dobra.
static void test_rt16_classify_counter() {
  auto stream = [] {
    GifWriter w;
    setup_opaque(w);
    for (int i = 0; i < 130; ++i) {
      Vertex vs[3] = {rv(10, 10, 1000), rv(60, 10, 1000),
                      rv(10, 60, 1000)};
      tri(w, 3u, vs);
    }
    return w;
  };
  {
    Vram v; seed_vram(v);
    GsCore g(v);
    g.set_gpu_survey_enabled(false);
    g.set_gpu_tier_enabled(1, true);
    GifWriter w = stream();
    g.feed(w.q.data(), w.qwords());
    CHECK(g.stats().survey.classify_calls == 130);
  }
  {
    Vram v; seed_vram(v);
    GsCore g(v);
    g.set_gpu_survey_enabled(true);
    g.set_gpu_tier_enabled(1, true);
    GifWriter w = stream();
    g.feed(w.q.data(), w.qwords());
    CHECK(g.stats().survey.classify_calls == 130);
  }
  std::printf("rt16_classify_counter OK\n");
}

// rt69: ABE+PABE / ABE+COLCLAMP=0 a CPU pula a prim
// (supported U_ABE). Sprite desvia ANTES do supported(), entao
// classifier elegivel desenhava na GPU o que a CPU pulava
// (bug rt64). Prova: stream so com essas prims, flags ON +
// modelo == flags OFF palavra a palavra, desvio zero.
static void test_pabe_colclamp_skip() {
  GifWriter w;
  gif_setup_frame(w, 0, 10, 640, 448, OFX, OFY);
  ad_regs(w, {{R_ZBUF_1, 140ull | (1ull << 24)},
              {R_TEST_1, (1ull << 16) | (2ull << 17)},
              {R_ALPHA_1, 0x44ull},
              {R_CLAMP_1, 0ull},
              {R_TEX0_1, tex0_reg(350 * 32, 2, 0x00, 7, 6, true, 0,
                                  340 * 32, 0)}});
  auto prims = [&] {
    sprite_uv(w, 6u | 16u | 64u,
              sv_(20, 20, 810000, Rgba8{200, 90, 40, 90}),
              sv_(148, 84, 810000, Rgba8{200, 90, 40, 90}),
              0, 0, 128 * 16, 64 * 16);
    Vertex vs[3] = {rv(100, 100, 900000), rv(300, 120, 900000),
                    rv(120, 300, 900000)};
    tri(w, 3u | 8u | (1u << 6), vs);
  };
  ad_regs(w, {{R_PABE, 1ull}});
  prims();
  ad_regs(w, {{R_PABE, 0ull}, {R_COLCLAMP, 0ull}});
  prims();
  ad_regs(w, {{R_COLCLAMP, 1ull}});

  Vram va; seed_vram(va);
  uint64_t skipped_off = 0;
  { GsCore g(va); g.set_strict_golden_compat(false);
    g.feed(w.q.data(), w.qwords());
    skipped_off = g.stats().unsupported_prims; }
  CHECK(skipped_off == 4);  // 2 sprites + 2 tris pulados
  Vram vb; seed_vram(vb);
  { GsCore g(vb); g.set_strict_golden_compat(false);
    GpuModelSink model(vb);
    g.set_gpu_draw_sink(&model);
    g.set_gpu_sprite_enabled(true);
    g.set_gpu_texblend_tri_enabled(true);
    g.feed(w.q.data(), w.qwords());
    g.flush_gpu_batch(GpuFlushReason::Materialize);
    CHECK(g.stats().gpu_diverted_tris == 0);
    CHECK(g.stats().unsupported_prims == skipped_off);
    CHECK(model.submits == 0); }
  CHECK(same_vram(va, vb));
  std::printf("rt69_pabe_colclamp_skip: CPU pula, GPU nao "
              "desenha, VRAM identica OK\n");
}

int main() {
  test_classifier();
  test_segment_stream();
  test_survey();
  test_pixel_equivalence();
  test_tier_equivalence();
  test_rt14_dual_clut();
  test_rt16_classify_counter();
  test_pabe_colclamp_skip();
  return TEST_RESULT();
}
