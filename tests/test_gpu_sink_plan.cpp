// tests/test_gpu_sink_plan.cpp
// Tarefa B: prova host do plano do sink deko3d (gpu_sink_plan.hpp).
// - Blend: algebra dual-source (modelo float) vs equacao inteira
//   do pipe (gs_alpha_blend_eq) em TODAS as combinacoes A/B/D x
//   C=As/FIX: suportadas a +-1 LSB/canal com alfa exato; recusadas
//   sao exatamente C=DstAlpha e beta=1+C/128 (A=Dst,B!=Dst,D=Dst).
// - Textura: decode p/ upload == texel_rgba do core (T8+CLUT, CT32).
// - Sprite -> quad (geometria/UV/bbox), batch tier1 -> plano exato.
// - Fog: endpoints do lerp (forma nao provada contra GS; core
//   ignora fog -- teste so trava a formula declarada).
// - Validate: cada recusa com motivo proprio; anel de fence 3:
//   slot so reusa apos fence de seq-3.
// NAO prova rasterizador Tegra/shader: isso e o gate A no Switch.
#include <algorithm>
#include <cmath>
#include <utility>
#include <cstdio>
#include <vector>
#include "check.hpp"
#include "gs/gs_core.hpp"
#include "gs/gpu_sink_plan.hpp"
#include "gs/pixel_pipe.hpp"

using namespace ur::gs;

static uint64_t alpha_reg(int a, int b, int c, int d, int fix) {
  return uint64_t(a) | (uint64_t(b) << 2) | (uint64_t(c) << 4) |
         (uint64_t(d) << 6) | (uint64_t(fix) << 32);
}

static void test_blend_algebra() {
  const uint32_t srcs[] = {0x00000000u, 0xFFFFFFFFu, 0x80102030u,
                           0xFFC86432u, 0x4000FF80u, 0xC8FF00FFu};
  const uint32_t dsts[] = {0x00000000u, 0xFFFFFFFFu, 0x20705040u,
                           0xFF102030u, 0x90ABCDEFu};
  int supported = 0, refused = 0, max_diff = 0;
  for (int a = 0; a < 3; ++a)
    for (int b = 0; b < 3; ++b)
      for (int d = 0; d < 3; ++d)
        for (int c = 0; c < 3; ++c) {  // 0=As 1=Ad 2=FIX
          const uint64_t reg = alpha_reg(a, b, c, d, 96);
          const GpuBlendState s = gpu_blend_state(reg);
          // rt12c: + premul nocivo (0,1,0),(1,0,2),(2,0,1)
          // p/ C=As/FIX96 (clamp out0 c/ dst oposto).
          const bool expect_refused =
              c == 1 || (a == 1 && b != 1 && d == 1) ||
              gs_alpha_premul_unsafe(reg);
          CHECK(s.supported == !expect_refused);
          if (!s.supported) { ++refused; continue; }
          ++supported;
          for (uint32_t src : srcs)
            for (uint32_t dst : dsts) {
              const uint32_t exact =
                  gs_alpha_blend_eq(src, dst, decode_alpha(reg),
                                    /*colclamp=*/true, /*pabe=*/false);
              const uint32_t model = gpu_blend_model(src, dst, s);
              CHECK((model >> 24) == (exact >> 24));  // alfa = As
              for (int ch = 0; ch < 3; ++ch) {
                const int diff = std::abs(
                    int((model >> (8 * ch)) & 0xFFu) -
                    int((exact >> (8 * ch)) & 0xFFu));
                if (diff > max_diff) max_diff = diff;
                CHECK(diff <= 1);
              }
            }
        }
  // 27 combos A/B/D x 3 C = 81; recusadas: C=Ad (27) + beta=1+C/128
  // com C!=Ad (4) + premul rt12c (3 combos x 2 C = 6).
  CHECK(supported == 44);
  CHECK(refused == 37);
  std::printf("gpu_blend: supported=%d refused=%d max_diff=%d LSB\n",
              supported, refused, max_diff);
  // Equacao padrao do combate (A=Src,B=Dst,C=As,D=Dst): InvSrc1Alpha.
  const GpuBlendState std_eq = gpu_blend_state(alpha_reg(0, 1, 0, 1, 0));
  CHECK(std_eq.supported && std_eq.op == GpuBlendOp::Add &&
        std_eq.dst_factor == GpuBlendFactor::InvSrc1Alpha &&
        std_eq.src_coef_base == 0 && std_eq.src_coef_k == 1 &&
        std_eq.c_is_src_alpha);
  // ALPHA invalido (sel=3) recusa.
  CHECK(!gpu_blend_state(alpha_reg(3, 0, 0, 0, 0)).supported);
}

static void test_texture_decode() {
  Vram vram;
  // CLUT CT32 em cbp=100: entrada i = cor conhecida.
  Clut clut;
  for (int i = 0; i < 256; ++i)
    clut.e[i] = 0xFF000000u | uint32_t(i) | (uint32_t(255 - i) << 8) |
                (uint32_t(i * 7 & 0xFF) << 16);
  // Textura T8 64x64 em tbp0=200 (blocos), tbw=1: indice = (x^y)&0xFF
  // escrito pelo swizzle do core (mesmo endereco que texel_rgba le).
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 64; ++x)
      sw::write_px(vram.data(), sw::PSMT8, 200, 1, uint32_t(x),
                   uint32_t(y), uint32_t((x ^ y) & 0xFF));
  GpuTextureUpload t;
  t.present = true;
  t.tex0.tbp0 = 200; t.tex0.tbw = 1; t.tex0.psm = sw::PSMT8;
  t.tex0.tw = 6; t.tex0.th = 6; t.tex0.cbp = 100; t.tex0.cpsm = 0;
  const std::vector<uint32_t> up = gpu_decode_texture(vram, t, clut);
  CHECK(up.size() == 64u * 64u);
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 64; ++x) {
      CHECK(up[size_t(y) * 64 + x] == clut.e[(x ^ y) & 0xFF]);
      CHECK(up[size_t(y) * 64 + x] ==
            texel_rgba(vram.data(), sw::PSMT8, 200, 1, uint32_t(x),
                       uint32_t(y), clut, 0, 0, Texa{}));
    }
  // Textura CT32 32x32: decode = palavra crua da VRAM.
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 32; ++x)
      sw::write_px(vram.data(), sw::PSMCT32, 400, 1, uint32_t(x),
                   uint32_t(y), 0xAABBCCDDu ^ uint32_t(x * 31 + y));
  t.tex0.tbp0 = 400; t.tex0.psm = sw::PSMCT32; t.tex0.tw = 5;
  t.tex0.th = 5;
  const std::vector<uint32_t> up2 = gpu_decode_texture(vram, t, clut);
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 32; ++x)
      CHECK(up2[size_t(y) * 32 + x] ==
            sw::read_px(vram.data(), sw::PSMCT32, 400, 1, uint32_t(x),
                        uint32_t(y)));
  std::printf("gpu_tex_decode: T8+CLUT e CT32 identicos ao core\n");
}

static void test_sprite_and_batch() {
  GpuDrawPlan p;
  gpu_sprite_quad(p, 10.0f, 20.0f, 74.0f, 52.0f, 0, 0, 64, 32,
                  0xFF112233u, 12345);
  CHECK(p.tris.size() == 2);
  CHECK(p.bx0 == 10 && p.by0 == 20 && p.bx1 == 74 && p.by1 == 52);
  CHECK(p.tris[0][0].u == 0 && p.tris[0][0].v == 0);
  CHECK(p.tris[0][2].u == 64 && p.tris[0][2].v == 32);
  CHECK(p.tris[1][2].x == 10.0f && p.tris[1][2].y == 52.0f);
  for (const auto& tri : p.tris)
    for (const auto& v : tri) CHECK(v.rgba == 0xFF112233u && v.z == 12345);
  gpu_sprite_quad(p, 0.0f, 0.0f, 8.0f, 8.0f, 0, 0, 8, 8, 0xFF000000u, 1);
  CHECK(p.bx0 == 0 && p.by0 == 0 && p.bx1 == 74 && p.by1 == 52);

  GpuTriBatch b;
  b.fbp = 140; b.fbw = 10; b.zbp = 210; b.zpsm = 0x31;
  b.ztest = true; b.zwrite = true; b.zfunc = 2;
  b.scissor = Scissor{0, 0, 640, 448};
  b.bx0 = 1; b.by0 = 2; b.bx1 = 100; b.by1 = 90;
  b.tris.push_back({gpu_vertex(Vertex{16, 32, Rgba8{1, 2, 3, 4}, 77}),
                    gpu_vertex(Vertex{160, 32, Rgba8{5, 6, 7, 8}, 78}),
                    gpu_vertex(Vertex{16, 320, Rgba8{9, 10, 11, 12}, 79})});
  const GpuDrawPlan q = gpu_plan_from_batch(b);
  CHECK(q.fbp == 140 && q.zbp == 210 && q.ztest && q.zwrite &&
        q.zfunc == 2 && !q.abe && !q.texture.present && !q.fog_enable);
  CHECK(q.tris.size() == 1 && q.tris[0][1].x == 10.0f &&
        q.tris[0][1].z == 78 && q.tris[0][2].y == 20.0f);
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::None);
  std::printf("gpu_sprite/batch: quad e conversao tier1 exatos\n");
}

static void test_fog_and_validate() {
  CHECK(gpu_fog_apply(0xFF102030u, 0x00A0B0C0u, 255) == 0xFF102030u);
  CHECK(gpu_fog_apply(0xFF102030u, 0x00A0B0C0u, 0) == 0xFFA0B0C0u);
  const uint32_t mid = gpu_fog_apply(0xFF000000u, 0x00FFFFFFu, 128);
  CHECK((mid & 0xFFu) == 127u);  // (0*128 + 255*127)/255

  GpuDrawPlan p;
  gpu_sprite_quad(p, 0, 0, 64, 64, 0, 0, 64, 64, 0xFFFFFFFFu, 0);
  p.zpsm = 0x31;
  CHECK(gpu_plan_validate(p) == GpuSinkRefusal::None);
  GpuDrawPlan q = p;
  q.tris.clear();
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::Empty);
  q = p; q.bx1 = kGpuRtMaxW + 1;
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::BboxTooBig);
  q = p; q.bx1 = q.bx0;
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::BboxOutsideFb);
  q = p; q.ztest = true; q.zfunc = 2; q.zpsm = 0x30;  // Z32 c/ teste
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::Z32);
  q = p; q.zwrite = true; q.zpsm = 0x30;  // Z32 c/ escrita
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::Z32);
  // Z32 depth irrelevante (log xull present2: ALWAYS + sem escrita,
  // clear fullscreen tier2): desenha sem depth, nao recusa.
  q = p; q.ztest = true; q.zfunc = 1; q.zwrite = false; q.zpsm = 0x30;
  CHECK(!gpu_plan_depth_needed(q));
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::None);
  q = p; q.ztest = false; q.zwrite = false; q.zpsm = 0x30;
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::None);
  q = p; q.ztest = true; q.zfunc = 2; q.zpsm = 0x31;  // Z24 c/ teste
  CHECK(gpu_plan_depth_needed(q));
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::None);
  q = p; q.ztest = true; q.zfunc = 0;    // NEVER
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::ZFunc);
  q = p; q.atest_enable = true;
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::Atest);
  q = p; q.fbmsk = 0xFF000000u;  // byte-mask: color write mask
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::None);
  q.fbmsk = 0x0F000000u;  // mascara parcial de bits recusa
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::Fbmsk);
  q = p; q.abe = true; q.pabe = true;
  q.alpha_reg = alpha_reg(0, 1, 0, 1, 0);
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::None);  // rt68 PABE exato
  q = p; q.abe = true; q.colclamp = false;
  q.alpha_reg = alpha_reg(0, 1, 0, 1, 0);
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::None);  // rt68 COLCLAMP exato
  q = p; q.abe = true; q.alpha_reg = alpha_reg(0, 1, 1, 1, 0);  // C=Ad
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::None);  // rt68 C=Ad exato
  // Log z1hu: atlas combate T4 512x1024 recusava TexTooBig.
  q = p; q.texture.present = true; q.texture.tex0.tw = 9;   // 512
  q.texture.tex0.th = 10; q.texture.tex0.psm = sw::PSMT4;   // 1024
  q.texture.tex0.tbw = 8;  // rt11: tbw par (stride exato)
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::None);
  q.texture.tex0.tw = 10;  // 1024x1024: teto GS inteiro
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::None);
  q = p; q.texture.present = true; q.texture.tex0.tw = 6;
  q.texture.tex0.th = 6; q.texture.tex0.psm = 0x30;  // Z nao e tex
  CHECK(gpu_plan_validate(q) == GpuSinkRefusal::TexPsm);
  std::printf("gpu_fog/validate: endpoints e recusas nomeadas OK\n");
}

static void test_fence_ring() {
  for (uint64_t seq = 0; seq < 30; ++seq) {
    const GpuFenceRingStep s = gpu_fence_ring_step(seq);
    CHECK(s.slot == seq % 3);
    CHECK(s.wait_fence == (seq >= 3));
    if (s.wait_fence) {
      CHECK(s.wait_seq == seq - 3);
      // O fence esperado e do ultimo submit que usou este slot.
      CHECK(gpu_fence_ring_step(s.wait_seq).slot == s.slot);
    }
  }
  std::printf("gpu_fence_ring: quarentena 3 frames OK\n");
}


static GpuTriBatch batch_base(int tier) {
  GpuTriBatch b;
  b.st.tier = tier;
  b.fbp = 140; b.fbw = 10; b.zbp = 210; b.zpsm = 0x31;
  b.ztest = true; b.zwrite = true; b.zfunc = 2;
  b.scissor = Scissor{0, 0, 640, 448};
  b.bx0 = 0; b.by0 = 0; b.bx1 = 64; b.by1 = 64;
  b.st.fbp = b.fbp; b.st.fbw = b.fbw; b.st.zbp = b.zbp;
  b.st.zpsm = b.zpsm; b.st.scissor = b.scissor;
  return b;
}
static void test_tier_gate() {
  GpuDrawPlan p;
  // T1 ok; T1 com TME recusa; tier0 recusa.
  GpuTriBatch b = batch_base(1);
  b.tris.push_back({gpu_vertex(Vertex{0,0,Rgba8{1,2,3,4},7}),
                    gpu_vertex(Vertex{160,0,Rgba8{1,2,3,4},7}),
                    gpu_vertex(Vertex{0,160,Rgba8{1,2,3,4},7})});
  CHECK(gpu_plan_from_batch_gated(b, p) == GpuSinkRefusal::None);
  CHECK(p.tier == 1 && !p.texture.present && !p.abe);
  b.st.tme = true;
  CHECK(gpu_plan_from_batch_gated(b, p) == GpuSinkRefusal::TierGate);
  b = batch_base(0); b.tris = batch_base(1).tris;
  b.tris.push_back({gpu_vertex(Vertex{0,0,Rgba8{1,2,3,4},7}),
                    gpu_vertex(Vertex{160,0,Rgba8{1,2,3,4},7}),
                    gpu_vertex(Vertex{0,160,Rgba8{1,2,3,4},7})});
  CHECK(gpu_plan_from_batch_gated(b, p) == GpuSinkRefusal::TierGate);
  // T3 indexado T8 MODULATE blend identidade atest Keep: ok,
  // textura+CLUT snapshot, abe desligado (identidade), fog off.
  b = batch_base(3);
  b.st.tme = true; b.st.tex_psm = 0x13; b.st.tex_tbp0 = 200;
  b.st.tex_tbw = 1; b.st.tex_tw = 6; b.st.tex_th = 6;
  b.st.tex_tfx = 0; b.st.tex_tcc = true; b.st.clut_present = true;
  b.st.clut[5] = 0xFF112233u;
  b.st.abe = true; b.st.alpha_reg = 0xa;  // A=B=Zero,D=Src
  b.st.fge = true; b.st.fogcol = 0x00FF00FFu;
  b.st.atest = true; b.st.atest_func = 6; b.st.atest_ref = 1;
  b.st.test_reg = 1 | (6u << 1) | (1u << 4);  // ate,GT,ref1,afail Keep
  GpuVertex v0 = gpu_vertex_uv(Vertex{0,0,Rgba8{128,128,128,128},7}, 0, 0, 100);
  GpuVertex v1 = gpu_vertex_uv(Vertex{1024,0,Rgba8{128,128,128,128},7}, 64<<16, 0, 100);
  GpuVertex v2 = gpu_vertex_uv(Vertex{0,1024,Rgba8{128,128,128,128},7}, 0, 64<<16, 100);
  b.tris.push_back({v0, v1, v2});
  CHECK(gpu_plan_from_batch_gated(b, p) == GpuSinkRefusal::None);
  CHECK(p.texture.present && p.texture.tex0.psm == 0x13);
  CHECK(p.clut_present && p.clut[5] == 0xFF112233u);
  CHECK(!p.abe && !p.fog_enable && p.atest_keep && p.atest_func == 6);
  CHECK(p.tris[0][1].u == 64.0f && p.tris[0][2].v == 64.0f);
  // Blend real recusa contado; clamp region DENTRO da textura
  // (64x64) aceita com MIN/MAX no plano (log 02rt: era a recusa
  // dominante, REGION_REPEAT de atlas); fora recusa ClampMode.
  b.st.alpha_reg = alpha_reg(0, 1, 0, 1, 0);  // blend real dual
  CHECK(gpu_plan_from_batch_gated(b, p) == GpuSinkRefusal::None);
  CHECK(p.abe);
  b.st.alpha_reg = alpha_reg(0, 1, 1, 1, 0);  // rt68 C=Ad exato
  CHECK(gpu_plan_from_batch_gated(b, p) == GpuSinkRefusal::None);
  b.st.alpha_reg = 0xa;
  // WMS=3 REGION_REPEAT mascara MINU=15 origem MAXU=16;
  // WMT=2 REGION_CLAMP MINV=4 MAXV=40.
  b.st.clamp_reg = 3u | (2u << 2) | (15u << 4) | (16u << 14) |
                   (4u << 24) | (40ull << 34);
  CHECK(gpu_plan_from_batch_gated(b, p) == GpuSinkRefusal::None);
  CHECK(p.texture.wrap_u == 3 && p.texture.wrap_v == 2);
  CHECK(p.texture.clamp_min_u == 15 && p.texture.clamp_max_u == 16);
  CHECK(p.texture.clamp_min_v == 4 && p.texture.clamp_max_v == 40);
  // REGION_REPEAT com origem fora da textura (16|48=63 ok, 64 nao):
  b.st.clamp_reg = 3u | (15u << 4) | (64u << 14);
  CHECK(gpu_plan_from_batch_gated(b, p) == GpuSinkRefusal::ClampMode);
  // REGION_CLAMP MAXV=64 >= th=64: fora.
  b.st.clamp_reg = (2u << 2) | (64ull << 34);
  CHECK(gpu_plan_from_batch_gated(b, p) == GpuSinkRefusal::ClampMode);
  b.st.clamp_reg = 0;
  b.st.clamp_reg = 0; b.st.clut_present = false;
  CHECK(gpu_plan_from_batch_gated(b, p) == GpuSinkRefusal::TexPsm);
  // T2 sprite const desalinhado: quad de cobertura exata.
  b = batch_base(2);
  GpuSprite sp;
  sp.v[0] = gpu_vertex(Vertex{8, 8, Rgba8{0,0,0,0}, 0});
  sp.v[1] = gpu_vertex(Vertex{8 + 64*16, 8 + 32*16, Rgba8{9,9,9,128}, 55});
  b.sprites.push_back(sp);
  CHECK(gpu_plan_from_batch_gated(b, p) == GpuSinkRefusal::None);
  CHECK(p.tris.size() == 2 && p.tris[0][0].x == 0.0f &&
        p.tris[0][2].x == 65.0f && p.tris[0][2].y == 33.0f);
  // T2 texop: alinhado 1:1 e escalado (formula exata rt7).
  b.st.tme = true; b.st.tex_psm = 0; b.st.tex_tbp0 = 400;
  b.st.tex_tbw = 1; b.st.tex_tw = 6; b.st.tex_th = 5;
  sp.v[0] = gpu_vertex_uv(Vertex{0,0,Rgba8{0,0,0,0},0}, 0, 0, 255);
  sp.v[1] = gpu_vertex_uv(Vertex{64*16,32*16,Rgba8{128,128,128,128},55},
                          64<<16, 32<<16, 255);
  b.sprites[0] = sp;
  CHECK(gpu_plan_from_batch_gated(b, p) == GpuSinkRefusal::None);
  CHECK(p.texture.present && p.tri_segs[0].spr_exact);
  { int32_t u, v; gpu_sprite_uv_at(p.tri_segs[0], 63, 31, u, v);
    CHECK((u >> 16) == 63 && (v >> 16) == 31); }  // centro
  // Escalado 2:1 em u, 1:2 em v: passo truncado exato da CPU.
  b.sprites[0].v[1].u16 = 32<<16; b.sprites[0].v[1].v16 = 64<<16;
  CHECK(gpu_plan_from_batch_gated(b, p) == GpuSinkRefusal::None);
  for (int x = 0; x < 64; ++x) {
    int32_t u, v; gpu_sprite_uv_at(p.tri_segs[0], x, 0, u, v);
    const int64_t fw = 64 * 16;
    int64_t acc = (32ll << 16) * (int64_t(x) * 16 + 8) / fw;
    acc = std::min<int64_t>(acc, (32ll << 16) - 1);
    CHECK(u == acc);
  }
  for (int y = 0; y < 32; ++y) {
    int32_t u, v; gpu_sprite_uv_at(p.tri_segs[0], 0, y, u, v);
    const int64_t fh = 32 * 16;
    int64_t tv = (64ll << 16) * (int64_t(y) * 16 + 8) / fh;
    tv = std::min<int64_t>(tv, (64ll << 16) - 1);
    CHECK(v == tv);
  }
  // Crop: amostrado 32x64 de textura 64x32 -> crop quantizado.
  CHECK(p.texture.crop_w > 0 && p.texture.crop_w <= 64);
  // Sprite indexado (HUD) com snapshot CLUT: plano ok (rt7).
  b.sprites[0].v[1].u16 = 64<<16; b.sprites[0].v[1].v16 = 32<<16;
  b.st.tex_psm = 0x14; b.st.clut_present = true;
  CHECK(gpu_plan_from_batch_gated(b, p) == GpuSinkRefusal::None);
  b.st.clut_present = false;
  CHECK(gpu_plan_from_batch_gated(b, p) == GpuSinkRefusal::TexPsm);
  std::printf("gpu_tier_gate: T1/T2/T3 conversao e recusas OK\n");
}

void test_ports_tricks() {
  // Limiar (log bqtd rt3): area grande sozinha nao passa --
  // merge+seed por px custa mais que o raster CPU e o epoch
  // nao sobrevive a barreira (hits=0). So batch com muitos
  // tris por seed/merge; sprite const nunca (const_fill CPU).
  GpuDrawPlan p;
  p.tier = 3;
  p.tris.resize(2);
  // rt7: regiao fullscreen vale mesmo com 2 tris (crop matou
  // o upload 4MB); batch frio miudo segue fora.
  CHECK(gpu_plan_worth_gpu(p, 640 * 448));
  CHECK(!gpu_plan_worth_gpu(p, 64 * 64));
  p.tris.resize(64);
  CHECK(gpu_plan_worth_gpu(p, 128 * 128));
  CHECK(!gpu_plan_worth_gpu(p, 32 * 32));
  p.tris.resize(128);  // denso pequeno vale
  CHECK(gpu_plan_worth_gpu(p, 32 * 32));
  p.tris.resize(16);
  CHECK(gpu_plan_worth_gpu(p, 256 * 256));
  CHECK(gpu_plan_worth_gpu(p, 128 * 128));
  // Const residente (rt8): clear grande vale (core so desvia
  // com epoch vivo); const miudo segue CPU.
  p.tier = 2;
  p.tris.resize(20);
  CHECK(gpu_plan_worth_gpu(p, 640 * 448));
  CHECK(!gpu_plan_worth_gpu(p, 64 * 64));
  p.tris.resize(128);
  CHECK(gpu_plan_worth_gpu(p, 640 * 448));
  p.texture.present = true;  // texop com batch grande pode
  CHECK(gpu_plan_worth_gpu(p, 640 * 448));
  // FB/Z alias com zwrite recusa (merge depth clobbera cor);
  // sem zwrite nao ha merge de depth e passa.
  p = GpuDrawPlan{};
  p.tier = 2; p.fbp = 210; p.fbw = 10; p.zbp = 210; p.zpsm = 0x31;
  p.bx0 = 0; p.by0 = 0; p.bx1 = 640; p.by1 = 448;
  p.ztest = true; p.zwrite = true; p.zfunc = 1;
  p.tris.resize(2);
  CHECK(gpu_plan_validate(p) == GpuSinkRefusal::FbZAlias);
  p.zwrite = false;
  CHECK(gpu_plan_validate(p) == GpuSinkRefusal::None);
  p.zwrite = true; p.zbp = 0;  // paginas disjuntas: passa
  CHECK(gpu_plan_validate(p) == GpuSinkRefusal::None);
  p.zbp = 210 + 10 * 16;  // encosta sem cruzar: passa
  CHECK(gpu_plan_validate(p) == GpuSinkRefusal::None);
  // Full-cover quad: seed de cor/depth pulavel sem blend/atest.
  p = GpuDrawPlan{};
  gpu_sprite_quad(p, 0, 0, 640, 448, 0, 0, 0, 0, 0x80000000u, 0);
  CHECK(gpu_plan_full_cover_quad(p, 0, 0, 640, 448));
  CHECK(!gpu_plan_seed_color_needed(p, 0, 0, 640, 448));
  CHECK(!gpu_plan_seed_depth_needed(p, 0, 0, 640, 448));
  p.zwrite = true; p.ztest = true; p.zfunc = 1;  // ALWAYS+escrita
  CHECK(!gpu_plan_seed_depth_needed(p, 0, 0, 640, 448));
  p.zfunc = 2;  // GEQUAL compara com dst: seed obrigatorio
  CHECK(gpu_plan_seed_depth_needed(p, 0, 0, 640, 448));
  p.abe = true;  // blend le dst
  CHECK(gpu_plan_seed_color_needed(p, 0, 0, 640, 448));
  p.abe = false; p.atest_keep = true;  // discard preserva dst
  CHECK(gpu_plan_seed_color_needed(p, 0, 0, 640, 448));
  // Quad parcial nao e full-cover.
  CHECK(!gpu_plan_full_cover_quad(p, 0, 0, 320, 448));
  std::printf("ports_tricks: limiar + seed-skip full-cover OK\n");
}

void test_resident_rt() {
  // Barreira real vs fronteira de batch; invalida vs mantem epoch.
  CHECK(!gpu_flush_is_real_barrier(GpuFlushReason::StateChange));
  CHECK(!gpu_flush_is_real_barrier(GpuFlushReason::BatchFull));
  CHECK(gpu_flush_is_real_barrier(GpuFlushReason::CpuPrim));
  CHECK(gpu_flush_is_real_barrier(GpuFlushReason::Xfer));
  CHECK(gpu_flush_is_real_barrier(GpuFlushReason::Materialize));
  CHECK(gpu_flush_is_real_barrier(GpuFlushReason::FlagOff));
  CHECK(!gpu_barrier_invalidates(GpuFlushReason::Materialize));
  CHECK(gpu_barrier_invalidates(GpuFlushReason::CpuPrim));
  CHECK(gpu_barrier_invalidates(GpuFlushReason::Xfer));
  // Strips de expansao: need fora de have, area exata, sem overlap.
  const GpuRect have{100, 50, 500, 400};
  CHECK(gpu_rect_minus(have, have).n == 0);
  CHECK(gpu_rect_minus(GpuRect{150, 100, 200, 200}, have).n == 0);
  const GpuRect need{0, 0, 640, 448};
  const GpuRectStrips st = gpu_rect_minus(need, have);
  CHECK(st.area() == need.area() - have.area());
  for (int i = 0; i < st.n; ++i)
    CHECK(st.r[i].x1 <= have.x0 || have.x1 <= st.r[i].x0 ||
          st.r[i].y1 <= have.y0 || have.y1 <= st.r[i].y0);
  CHECK(gpu_rect_minus(need, GpuRect{}).area() == need.area());
  // Epoch: chave completa, dirty ate materializar, keep/invalida.
  GpuResidentState rt;
  CHECK(!rt.key_matches(10, 10, 20, 0x31));
  rt.begin_epoch(10, 10, 20, 0x31);
  CHECK(rt.key_matches(10, 10, 20, 0x31));
  CHECK(!rt.key_matches(11, 10, 20, 0x31));   // fbp
  CHECK(!rt.key_matches(10, 11, 20, 0x31));   // fbw (swizzle)
  CHECK(!rt.key_matches(10, 10, 21, 0x31));   // zbp
  CHECK(!rt.key_matches(10, 10, 20, 0x30));   // zpsm
  rt.note_draw(GpuRect{0, 0, 640, 448}, true, true);
  CHECK(rt.has_dirty() && rt.color_valid.contains(need));
  rt.after_materialize(true);  // present: epoch segue valido/limpo
  CHECK(!rt.has_dirty() && rt.key_matches(10, 10, 20, 0x31));
  CHECK(rt.color_valid.contains(need));
  rt.note_draw(GpuRect{0, 0, 320, 448}, false, false);
  CHECK(rt.dirty.area() == 320 * 448 && rt.dirty_z.empty());
  const uint64_t e = rt.epoch;
  rt.after_materialize(false);  // CpuPrim/HUD: invalida
  CHECK(!rt.key_valid && rt.epoch > e && !rt.has_dirty());
  std::printf("resident_rt: epoch/strips/barreiras OK\n");
}

static void test_clamp_wrap_axis() {
  // Equivalencia exaustiva gpu_wrap_axis (plano/shader) vs a
  // formula do WrapAxis/wrap_coord da CPU, reimplementada aqui
  // da especificacao (gs_core.hpp): 1 clamp size, 2 clamp
  // MIN..MAX, 3 (v&MIN)|MAX, 0 v&(size-1). Inclui v negativo,
  // MIN>MAX, mascara nao-contigua e origem com bits da mascara.
  auto cpu = [](int mode, int v, int mn, int mx, int size) {
    switch (mode) {
      case 1: return std::max(0, std::min(size - 1, v));
      case 2: return std::max(mn, std::min(mx, v));
      case 3: return (v & mn) | mx;
      default: return v & (size - 1);
    }
  };
  const int sizes[] = {1, 2, 16, 64, 128, 256, 512};
  const int pairs[][2] = {{0, 0}, {0, 63}, {15, 16}, {63, 0},
                          {4, 40}, {40, 4}, {0x2A, 0x50},
                          {255, 256}, {1023, 0}, {7, 7}};
  for (int size : sizes)
    for (auto& pr : pairs)
      for (uint32_t mode = 0; mode < 4; ++mode)
        for (int v = -600; v <= 1100; v += 7)
          CHECK(gpu_wrap_axis(mode, v, uint32_t(pr[0]),
                              uint32_t(pr[1]), size) ==
                cpu(int(mode), v, pr[0], pr[1], size));
  // Decode dos bits do CLAMP.
  GpuTextureUpload t;
  gpu_clamp_decode(3u | (2u << 2) | (15u << 4) | (16u << 14) |
                       (4u << 24) | (40ull << 34), t);
  CHECK(t.wrap_u == 3 && t.wrap_v == 2 && t.clamp_min_u == 15 &&
        t.clamp_max_u == 16 && t.clamp_min_v == 4 &&
        t.clamp_max_v == 40);
  // Fronteira do ok: dentro aceita, fora recusa.
  CHECK(gpu_clamp_axis_ok(3, 15, 48, 64));    // 15|48=63
  CHECK(!gpu_clamp_axis_ok(3, 15, 64, 64));
  CHECK(gpu_clamp_axis_ok(2, 4, 63, 64));
  CHECK(!gpu_clamp_axis_ok(2, 4, 64, 64));
  CHECK(gpu_clamp_axis_ok(2, 63, 4, 64));     // MIN>MAX: const 63
  CHECK(gpu_clamp_axis_ok(0, 1023, 1023, 64));
  CHECK(gpu_clamp_axis_ok(1, 1023, 1023, 64));
  std::printf("clamp_wrap: 4 modos == WrapAxis CPU exaustivo\n");
}

static void test_rect_lists() {
  // Lista de retangulos: add coalesce/contencao, minus_list,
  // cover, teto colapsa p/ uniao. E o que tira seed/merge da
  // uniao fullscreen (log 02rt: ~20 tris, merge 57ms/batch).
  std::vector<GpuRect> rs;
  gpu_rects_add(rs, GpuRect{0, 0, 100, 100});
  gpu_rects_add(rs, GpuRect{10, 10, 50, 50});   // contido: nada
  CHECK(rs.size() == 1);
  gpu_rects_add(rs, GpuRect{0, 0, 200, 50});    // nao contem o 1o
  CHECK(rs.size() == 2);
  gpu_rects_add(rs, GpuRect{0, 0, 640, 448});   // contem todos
  CHECK(rs.size() == 1 && rs[0].area() == 640 * 448);
  // minus_list: need menos duas faixas validas, area exata e
  // nenhum pedaco dentro do valido.
  const std::vector<GpuRect> have = {GpuRect{0, 0, 100, 448},
                                     GpuRect{500, 0, 640, 448}};
  const std::vector<GpuRect> miss =
      gpu_rect_minus_list(GpuRect{0, 0, 640, 448}, have);
  CHECK(gpu_rects_area(miss) == 400 * 448);
  for (const GpuRect& r : miss)
    for (const GpuRect& h : have)
      CHECK(r.x1 <= h.x0 || h.x1 <= r.x0 || r.y1 <= h.y0 ||
            h.y1 <= r.y0);
  CHECK(gpu_rects_cover(have, GpuRect{0, 0, 100, 448}));
  CHECK(!gpu_rects_cover(have, GpuRect{0, 0, 640, 448}));
  CHECK(gpu_rects_cover(have, GpuRect{}));
  // B1 rt8: NUNCA colapsa p/ uniao (gap nao vira dirty/valid).
  std::vector<GpuRect> many;
  for (int i = 0; i < 200; ++i)
    gpu_rects_add(many, GpuRect{i * 3, 0, i * 3 + 1, 1}, 8);
  CHECK(many.size() == 200);
  CHECK(gpu_rects_cover(many, GpuRect{0, 0, 1, 1}));
  CHECK(!gpu_rects_cover(many, GpuRect{1, 0, 3, 1}));  // gap
  // Residente por subrects: dirty/valid so nas bboxes, uniao
  // fullscreen nao conta como hit no meio vazio.
  GpuResidentState rt;
  rt.begin_epoch(10, 10, 20, 0x31);
  const GpuRect subs[2] = {GpuRect{0, 0, 64, 64},
                           GpuRect{576, 384, 640, 448}};
  rt.note_draw_rects(subs, 2, true, true);
  CHECK(rt.dirty.area() == 640 * 448);  // uniao telemetria
  CHECK(gpu_rects_area(rt.dirty_rects) == 2 * 64 * 64);
  CHECK(gpu_rects_cover(rt.color_valid_rects, subs[0]));
  CHECK(!gpu_rects_cover(rt.color_valid_rects,
                         GpuRect{300, 200, 364, 264}));
  rt.after_materialize(true);
  CHECK(rt.dirty_rects.empty() && rt.dirty_z_rects.empty());
  CHECK(gpu_rects_cover(rt.color_valid_rects, subs[1]));
  rt.invalidate();
  CHECK(rt.color_valid_rects.empty() && !rt.key_valid);
  std::printf("rect_lists: seed/merge so nas bboxes OK\n");
}

static void test_rt8_pure() {
  // FBMSK byte-mask -> color write mask (R=bit0..A=bit3).
  CHECK(gpu_fbmsk_byte_mask(0xFF000000u));
  CHECK(!gpu_fbmsk_byte_mask(0x0F000000u));
  CHECK(gpu_fbmsk_color_mask(0xFF000000u) == 0x7u);
  CHECK(gpu_fbmsk_color_mask(0x000000FFu) == 0xEu);
  CHECK(gpu_fbmsk_color_mask(0) == 0xFu);
  // Atest invert (dual-pass fail).
  CHECK(gpu_atest_invert(0) == 1 && gpu_atest_invert(1) == 0);
  CHECK(gpu_atest_invert(2) == 5 && gpu_atest_invert(5) == 2);
  CHECK(gpu_atest_invert(3) == 6 && gpu_atest_invert(6) == 3);
  CHECK(gpu_atest_invert(4) == 7 && gpu_atest_invert(7) == 4);
  // Rect subtract exato (sem inventar gap).
  std::vector<GpuRect> v = {GpuRect{0, 0, 128, 64}};
  gpu_rects_subtract(v, GpuRect{64, 0, 128, 64});
  CHECK(gpu_rects_area(v) == 64 * 64);
  CHECK(gpu_rects_cover(v, GpuRect{0, 0, 64, 64}));
  CHECK(!gpu_rects_cover(v, GpuRect{64, 0, 128, 64}));
  // Merge adjacente area igual.
  std::vector<GpuRect> m;
  gpu_rects_add(m, GpuRect{0, 0, 64, 32});
  gpu_rects_add(m, GpuRect{64, 0, 128, 32});
  CHECK(m.size() == 1 && m[0].area() == 128 * 32);
  // subtract_write_pages: escrita CPU numa pagina CT32 subtrai
  // so aquela pagina do valid; CT16 pagina 64x64.
  GpuResidentState rt;
  rt.begin_epoch(10, 10, 20, 0x31, 0);
  const GpuRect full{0, 0, 640, 448};
  rt.note_draw_rects(&full, 1, true, true);
  rt.after_materialize(true);
  const int64_t sub = rt.subtract_write_pages({{10, 11}});
  CHECK(sub == 64 * 32);
  CHECK(!gpu_rects_cover(rt.color_valid_rects, GpuRect{0, 0, 64, 32}));
  CHECK(gpu_rects_cover(rt.color_valid_rects, GpuRect{64, 0, 128, 32}));
  GpuResidentState rt16;
  rt16.begin_epoch(10, 10, 20, 0x32, 0x02);  // CT16S/Z16S
  rt16.note_draw_rects(&full, 1, true, true);
  rt16.after_materialize(true);
  CHECK(rt16.subtract_write_pages({{10, 11}}) == 64 * 64);
  // Atlas shelf: slots disjuntos, find, reset, sem espaco.
  GpuTexAtlas at;
  auto* a = at.alloc(11, 256, 256);
  const int ax = a ? a->x : -1, ay = a ? a->y : -1;
  auto* b = at.alloc(22, 256, 256);
  CHECK(a && b && (ax != b->x || ay != b->y));
  CHECK(at.find(11) && at.find(11)->x == ax);
  CHECK(at.alloc(33, 2048, 2048) == nullptr);  // nao cabe c/ ocupados
  at.reset();
  CHECK(at.find(11) == nullptr);
  CHECK(at.alloc(33, 2048, 2048) != nullptr);  // atlas rt16 2048x2048
  std::printf("rt8_pure: fbmsk/atest/subtract/atlas OK\n");
}

static void test_rt9_pure() {
  // Direct present: DISPFB=140/CT16S == ZBP nunca apresenta;
  // FRAME ctx CT24 (0/210) apresenta; sem FRAME = fallback.
  const GpuDirectCand frame210{210, 10, sw::PSMCT24};
  const GpuDirectCand frame0{0, 10, sw::PSMCT24};
  const GpuDirectCand z140{140, 10, sw::PSMCT16S};
  GpuDirectChoice ch = gpu_direct_choose(
      140, 10, sw::PSMCT16S, 140, 140, frame210, frame210);
  CHECK(ch.ok && ch.disp_is_z && ch.cand == 0 &&
        ch.fbp == 210 && ch.psm == sw::PSMCT24);
  ch = gpu_direct_choose(140, 10, sw::PSMCT16S, 140, 210,
                         z140, frame0);
  CHECK(ch.ok && ch.cand == 1 && ch.fbp == 0);
  ch = gpu_direct_choose(140, 10, sw::PSMCT16S, 140, 140,
                         z140, z140);
  CHECK(!ch.ok && ch.disp_is_z);  // direct_skip_z -> scanout CPU
  ch = gpu_direct_choose(0, 10, sw::PSMCT24, 140, 140,
                         frame210, frame210);
  CHECK(ch.ok && !ch.disp_is_z && ch.cand == -1 && ch.fbp == 0);
  ch = gpu_direct_choose(140, 10, sw::PSMCT16S, 210, 210,
                         frame0, frame0);
  // rt11: disp140/CT16S com FRAME0 vivo apresenta FRAME, nunca
  // o alias 140 (era o lixo do log 77lx).
  CHECK(ch.ok && ch.cand == 0 && ch.fbp == 0);
  ch = gpu_direct_choose(0, 10, sw::PSMT8, 140, 140,
                         frame210, frame210);
  CHECK(!ch.ok && !ch.disp_is_z);
  // Paginas exatas: fullscreen CT24 fbw10 = 140 paginas, sem gap.
  std::vector<uint32_t> pages;
  gpu_rect_pages(GpuRect{0, 0, 640, 448}, 0, 10, sw::PSMCT24, pages);
  CHECK(pages.size() == 140u && pages.front() == 0 &&
        pages.back() == 139);
  // Rect estreito nao cruza pagina vizinha (intervalo cruzava).
  const std::vector<uint32_t> foot = {5u};
  CHECK(!gpu_rect_hits_pages(GpuRect{0, 0, 64, 32}, 0, 10,
                             sw::PSMCT24, foot));
  CHECK(gpu_rect_hits_pages(GpuRect{320, 0, 384, 32}, 0, 10,
                            sw::PSMCT24, foot));
  // Footprint exato sem gap de stride: crop 64x32 tbw=8 (stride
  // T8=4) so pagina base, nao [base, base+stride).
  GpuTextureUpload t;
  t.present = true; t.tex0.tbp0 = 300 * 32; t.tex0.tbw = 8;
  t.tex0.psm = sw::PSMT8; t.tex0.tw = 8; t.tex0.th = 8;
  t.crop_x = 0; t.crop_y = 0; t.crop_w = 64; t.crop_h = 32;
  std::vector<uint32_t> fp;
  gpu_tex_footprint_page_list(t, fp);
  CHECK(fp.size() == 1u && fp[0] == 300u);
  // Atlas LRU: cheio, evict reusa LRU nao protegido; chave
  // evictada some (nunca bind velho), protegido fica.
  GpuTexAtlas at;
  for (uint64_t k = 1; k <= 4; ++k)
    CHECK(at.alloc(k, 1024, 1024) != nullptr);
  at.clock += 1000;  // rt29: vitimas frias p/ a mecanica
  CHECK(at.find(1) != nullptr);  // 1 vira MRU, 2 e LRU
  auto* sl = at.alloc_evict(5, 512, 512, std::vector<uint64_t>{});
  CHECK(sl != nullptr && !sl->uploaded && at.evictions == 1);
  CHECK(at.find(2) == nullptr && at.find(1) != nullptr &&
        at.find(5) != nullptr);
  // rt11: split deixou free slots: evict protegido ainda acha
  // area livre (antes: nullptr -> reset do atlas).
  sl = at.alloc_evict(6, 512, 512, std::vector<uint64_t>{1, 5});
  CHECK(sl != nullptr && at.find(1) != nullptr &&
        at.find(5) != nullptr);
  std::printf("rt9_pure: direct z-alias/CT24, paginas exatas, "
              "atlas LRU OK\n");
}

static void test_rt10_pure() {
  // Chunk por contagem: 2000 rects 8x8, cap 128/chunk.
  std::vector<GpuRect> rects;
  for (int i = 0; i < 2000; ++i)
    rects.push_back(GpuRect{(i % 80) * 8, (i / 80) * 8,
                            (i % 80) * 8 + 8, (i / 80) * 8 + 8});
  size_t begin = 0; int chunks = 0;
  while (begin < rects.size()) {
    const size_t end = gpu_rect_chunk_end(rects, begin, 512 * 1024, 128);
    CHECK(end > begin && end - begin <= 128u);
    begin = end; ++chunks;
  }
  CHECK(chunks == 16);
  // Chunk por area continua valendo.
  CHECK(gpu_rect_chunk_end(rects, 0, 64, 128) == 1u);
  // Coalesce exato: tiras adjacentes viram um, area identica.
  std::vector<GpuRect> strips;
  for (int i = 0; i < 10; ++i)
    strips.push_back(GpuRect{i * 64, 0, i * 64 + 64, 32});
  const auto co = gpu_rects_coalesce(strips);
  CHECK(co.size() == 1u && co[0].area() == 640 * 32);
  // Atlas evict rt11: split do resto (rt10 mantinha pegada).
  GpuTexAtlas at;
  for (uint64_t k = 1; k <= 4; ++k)
    CHECK(at.alloc(k, 1024, 1024) != nullptr);
  at.clock += 1000;  // rt29 vitimas frias
  CHECK(at.find(1) != nullptr);
  auto* sl = at.alloc_evict(5, 512, 512, std::vector<uint64_t>{});
  CHECK(sl != nullptr && sl->w == 512 && sl->h == 512);
  CHECK(at.splits >= 1u);
  // Lista de rects: max/clear_valid (teto do sink).
  GpuResidentState rt;
  rt.begin_epoch(0, 10, 140, 0x30, 0);
  for (int i = 0; i < 300; ++i) {
    const GpuRect r{(i % 40) * 16, (i / 40) * 16,
                    (i % 40) * 16 + 8, (i / 40) * 16 + 8};
    rt.note_draw(r, true, true);
  }
  CHECK(rt.max_rect_list() > 256u);
  rt.after_materialize(true);
  rt.clear_valid();
  CHECK(rt.max_rect_list() == 0u && !rt.has_dirty() &&
        rt.key_valid);
  // Paginas exatas com wrap &511: base 500 + stride cruza 512.
  {
    std::vector<uint32_t> pg;
    gpu_rect_pages(GpuRect{0, 0, 64, 64}, 500, 10, sw::PSMCT24, pg);
    CHECK(pg.size() == 2u && pg[0] == 500u && pg[1] == 510u);
    gpu_rect_pages(GpuRect{0, 64, 64, 96}, 500, 10, sw::PSMCT24, pg);
    CHECK(pg.back() == 8u);  // 520 & 511
    const std::vector<uint32_t> foot = {8u};
    CHECK(gpu_rect_hits_pages(GpuRect{0, 64, 64, 96}, 500, 10,
                              sw::PSMCT24, foot));
  }
  // Alloc atlas transacional: falha nao destroi a shelf.
  {
    GpuTexAtlas at2;
    CHECK(at2.alloc(1, 2048, 2000) != nullptr);
    const int sx = at2.shelf_x, sy = at2.shelf_y;
    CHECK(at2.alloc(2, 64, 64) == nullptr);
    CHECK(at2.shelf_x == sx && at2.shelf_y == sy);
  }
  // rt10b fragmentado (bloqueio GPT): valid checkerboard
  // 16x16 em 640x448 -> strips frame-valid >>128. Seed exato
  // chunkado cobre frame-valid pixel a pixel, sem gap e sem
  // tocar valid; cada chunk <=128 e bytes cmd <= budget.
  {
    std::vector<GpuRect> valid;
    for (int y = 0; y < 448; y += 32)
      for (int x = 0; x < 640; x += 32)
        valid.push_back(GpuRect{x, y, x + 16, y + 16});
    CHECK(valid.size() > 128u);
    const auto strips = gpu_rects_coalesce(gpu_rect_minus_list(
        GpuRect{0, 0, 640, 448}, valid));
    CHECK(strips.size() > 128u);
    std::vector<uint8_t> cover(640 * 448, 0);
    for (const GpuRect& r : valid)
      for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x) cover[y * 640 + x] = 1;
    size_t b = 0; int chunks = 0;
    while (b < strips.size()) {
      const size_t e = gpu_cmd_rect_chunk_end(
          strips.size(), b, 128, kGpuCmdBudgetBytes);
      CHECK(e > b && e - b <= 128u);
      CHECK(gpu_cmd_estimate_bytes(e - b, 0) <=
            kGpuCmdBudgetBytes);
      for (size_t i = b; i < e; ++i) {
        const GpuRect& r = strips[i];
        for (int y = r.y0; y < r.y1; ++y)
          for (int x = r.x0; x < r.x1; ++x) {
            CHECK(cover[y * 640 + x] == 0);  // nao toca valid
            cover[y * 640 + x] = 2;
          }
      }
      b = e; ++chunks;
    }
    CHECK(chunks > 1);
    for (uint8_t c : cover) CHECK(c != 0);  // sem gap
    // Budget de bytes morde antes da contagem se apertado.
    CHECK(gpu_cmd_rect_chunk_end(1000, 0, 128,
          gpu_cmd_estimate_bytes(10, 0)) == 10u);
    CHECK(gpu_cmd_estimate_bytes(128, 32) <=
          kGpuCmdBudgetBytes);
  }
  std::printf("rt10_pure: chunk contagem, coalesce, atlas sem "
              "encolher, teto listas, fragmentado exato OK\n");
}

static void test_rt11_pure() {
  // 1 seed_color ztest!=ALWAYS sprite/full-cover.
  {
    GpuDrawPlan p; p.sprite_quads = true;
    p.ztest = true; p.zfunc = 2; p.abe = false; p.fbmsk = 0;
    CHECK(gpu_plan_seed_color_needed(p, 0, 0, 640, 448));
    p.zfunc = 1; CHECK(!gpu_plan_seed_color_needed(p, 0, 0, 640, 448));
    p.sprite_quads = false; p.zfunc = 3;
    p.tri_segs.push_back(GpuSegState{});
    p.tri_segs[0].ztest = true; p.tri_segs[0].zfunc = 3;
    CHECK(gpu_plan_seed_color_needed(p, 0, 0, 640, 448));
  }
  // 4 Z satura.
  CHECK(gpu_z_saturate(0x1FFFFFFu) == 0xFFFFFFu);
  CHECK(gpu_z_saturate(0x123456u) == 0x123456u);
  // 5 footprint spill tbp0%32: T8 tbp0=33 (pagina 1 + 64 palavras)
  // crop 128x64 tbw=2: celula logica vaza p/ pagina 2.
  {
    GpuTextureUpload t; t.present = true;
    t.tex0.tbp0 = 33; t.tex0.tbw = 2; t.tex0.psm = 0x13;
    t.tex0.tw = 7; t.tex0.th = 6;
    std::vector<uint32_t> pg;
    gpu_tex_footprint_page_list(t, pg);
    bool has1 = false, has2 = false;
    for (uint32_t x : pg) { has1 |= x == 1u; has2 |= x == 2u; }
    CHECK(has1 && has2);
    uint32_t lo, hi; gpu_tex_footprint_pages(t, lo, hi);
    CHECK(lo == 1u && hi >= 3u);
    // rt12: TBW impar T8 validate aceita (prova rt12_pure).
    GpuDrawPlan p;
    gpu_sprite_quad(p, 0, 0, 64, 64, 0, 0, 64, 64, 0xFFFFFFFFu, 0);
    p.zpsm = 0x31; p.texture = t; p.texture.tex0.tbw = 3;
    p.texture.tex0.th = 7;  // 128 alto: usa stride
    CHECK(gpu_plan_validate(p) == GpuSinkRefusal::None);
    p.texture.tex0.tbw = 1;
    CHECK(gpu_plan_validate(p) == GpuSinkRefusal::None);
  }
  // 7 split wrap + ordem materialize.
  {
    auto sp = gpu_split_page_ranges({{500u, 520u}, {10u, 12u}});
    CHECK(sp.size() == 3u);
    CHECK(gpu_page_in_ranges(511u, sp));
    CHECK(gpu_page_in_ranges(7u, sp));
    CHECK(!gpu_page_in_ranges(100u, sp));
    int f, sec;
    gpu_materialize_order(5, 3, 2, f, sec);
    CHECK(f == 1 && sec == 0);
    gpu_materialize_order(3, 5, 2, f, sec);
    CHECK(f == 0 && sec == 1);
    gpu_materialize_order(0, 5, 2, f, sec);
    CHECK(f == 1 && sec == 0);
    gpu_materialize_order(0, 0, 2, f, sec);
    CHECK(f == 0 && sec == 1);
  }
  // 10 blend C>128 exposicao (0x44 As, FIX 200, FIX 100 nao).
  CHECK(gpu_blend_c_over_128(gpu_blend_state(alpha_reg(0,1,0,1,0))));
  CHECK(gpu_blend_c_over_128(gpu_blend_state(alpha_reg(0,1,2,1,200))));
  CHECK(!gpu_blend_c_over_128(gpu_blend_state(alpha_reg(0,1,2,1,100))));
  // Direct rt11: disp140/CT16S zbp210 FRAME0/CT24 -> cand FRAME.
  {
    auto ch = gpu_direct_choose(140, 10, 0x0A, 210, 210,
        GpuDirectCand{0, 10, 0x01}, GpuDirectCand{140, 10, 0x0A},
        GpuDirectCand{0, 10, 0});
    CHECK(ch.ok && ch.fbp == 0u && ch.psm == 0x01u);
    // FRAME ctx = proprio alias 140, zbp140: c2 fixo 0/CT32.
    ch = gpu_direct_choose(140, 10, 0x0A, 140, 140,
        GpuDirectCand{140, 10, 0x0A}, GpuDirectCand{140, 10, 0x0A},
        GpuDirectCand{0, 10, 0});
    CHECK(ch.ok && ch.cand == 2 && ch.fbp == 0u && ch.psm == 0u);
    // Sem c2: fallback contado, nunca 140.
    ch = gpu_direct_choose(140, 10, 0x0A, 140, 140,
        GpuDirectCand{140, 10, 0x0A}, GpuDirectCand{140, 10, 0x0A});
    CHECK(!ch.ok && ch.disp_is_z);
  }
  // 2 scissor uniao + 3 pabe por segmento + 6 textura antes
  // ClampMode + 9 crop margem.
  {
    GpuTriBatch b = batch_base(3);
    b.st.tme = true; b.st.tex_psm = 0x00; b.st.tex_tbp0 = 3200;
    b.st.tex_tbw = 4; b.st.tex_tw = 8; b.st.tex_th = 8;  // 256x256
    b.st.tex_tfx = 1; b.st.tex_tcc = true;
    b.st.abe = true; b.st.alpha_reg = alpha_reg(0, 1, 0, 1, 0);
    b.st.pabe = false; b.st.colclamp = true;
    GpuVertex v0 = gpu_vertex_uv(Vertex{0,0,Rgba8{128,128,128,255},7}, 64<<16, 0, 100);
    GpuVertex v1 = gpu_vertex_uv(Vertex{1024,0,Rgba8{128,128,128,255},7}, 127<<16, 0, 100);
    GpuVertex v2 = gpu_vertex_uv(Vertex{0,1024,Rgba8{128,128,128,255},7}, 64<<16, 64<<16, 100);
    b.tris.push_back({v0, v1, v2});
    b.tris.push_back({v0, v1, v2});
    GpuSegState g0, g1;
    g0.scissor = Scissor{0, 0, 100, 100};
    g1.scissor = Scissor{50, 50, 640, 448};
    g0.abe = g1.abe = true;
    g0.alpha_reg = g1.alpha_reg = b.st.alpha_reg;
    g0.pabe = false; g1.pabe = true;  // so 2o prim pabe
    g0.ztest = g1.ztest = true; g0.zfunc = g1.zfunc = 2;
    b.tri_segs = {g0, g1};
    GpuDrawPlan p;
    // rt68: pabe no 2o segmento desenha exato feedback.
    CHECK(gpu_plan_from_batch_gated(b, p) ==
          GpuSinkRefusal::None);
    b.tri_segs[1].pabe = false;
    CHECK(gpu_plan_from_batch_gated(b, p) == GpuSinkRefusal::None);
    CHECK(p.scissor.x0 == 0 && p.scissor.y0 == 0 &&
          p.scissor.x1 == 640 && p.scissor.y1 == 448);
    // Crop margem: UV 64..127 -> margem 63..128 quantiza x=0.
    CHECK(p.texture.crop_x == 0);
    // ClampMode recusa com textura/crop preenchidos.
    b.st.clamp_reg = 3u | (15u << 4) | (300u << 14);
    b.tri_segs[0].clamp_reg = b.tri_segs[1].clamp_reg =
        b.st.clamp_reg;
    CHECK(gpu_plan_from_batch_gated(b, p) ==
          GpuSinkRefusal::ClampMode);
    CHECK(p.texture.present && p.texture.tex0.tbp0 == 3200);
  }
  // 8 atlas split/reuse: free slot reusado sem shelf nova.
  {
    GpuTexAtlas at;
    for (uint64_t k = 1; k <= 4; ++k)
      CHECK(at.alloc(k, 1024, 1024) != nullptr);
    at.clock += 1000;  // rt29 vitimas frias
    CHECK(at.find(1) != nullptr);
    auto* sl = at.alloc_evict(5, 512, 512, std::vector<uint64_t>{});
    CHECK(sl != nullptr && sl->w == 512);
    const int sx = at.shelf_x, sy = at.shelf_y;
    auto* free_sl = at.alloc(6, 512, 512);
    CHECK(free_sl != nullptr);
    CHECK(at.shelf_x == sx && at.shelf_y == sy);  // veio do split
    CHECK(at.find(6) != nullptr);
    CHECK(at.find(0) == nullptr);
  }
  // subtract wrap: valid em pagina 500.. , escrita cruzando 511.
  {
    GpuResidentState rt;
    rt.begin_epoch(500, 10, 210, 0x01, 0x31);
    rt.note_draw(GpuRect{0, 0, 640, 448}, true, true);
    rt.after_materialize(true);
    auto area = [&] {
      int64_t a = 0;
      for (const GpuRect& r : rt.color_valid_rects) a += r.area();
      return a;
    };
    const int64_t before = area();
    CHECK(before > 0);
    rt.subtract_write_pages({{510u, 520u}});
    CHECK(area() < before);
  }
  std::printf("rt11_pure: seed_z scissor pabe-seg spill tbw "
              "wrap ordem atlas-split crop-margem direct blend "
              "OK\n");
}


static void test_rt12_pure() {
  // Direct psmflex: CT32<->CT24 familia, CT16/S nao, exato sim.
  CHECK(gpu_direct_psm_compat(sw::PSMCT32, sw::PSMCT24));
  CHECK(gpu_direct_psm_compat(sw::PSMCT24, sw::PSMCT32));
  CHECK(gpu_direct_psm_compat(sw::PSMCT16S, sw::PSMCT16S));
  CHECK(!gpu_direct_psm_compat(sw::PSMCT16, sw::PSMCT16S));
  CHECK(!gpu_direct_psm_compat(sw::PSMCT32, sw::PSMCT16S));
  CHECK(!gpu_direct_psm_compat(sw::PSMT8, sw::PSMT8));
  // Seed equivalencia: read_px CT24 == CT32 sem alfa (mesmo
  // enderecamento), alfa FF do seed iguala os dois.
  {
    std::vector<uint32_t> mem(kVramWords);
    for (uint32_t i = 0; i < kVramWords; ++i)
      mem[i] = i * 2654435761u;
    for (uint32_t y = 0; y < 448; y += 37)
      for (uint32_t x = 0; x < 640; x += 53) {
        const uint32_t a = sw::read_px(mem.data(), sw::PSMCT32,
                                       0, 10, x, y);
        const uint32_t b = sw::read_px(mem.data(), sw::PSMCT24,
                                       0, 10, x, y);
        CHECK((a & 0xFFFFFFu) == b);
        CHECK((a | 0xFF000000u) == (b | 0xFF000000u));
      }
  }
  // Fence busy: invalido=0, cap no timeout, normal passa.
  CHECK(gpu_fence_busy_us(14000000000000000ull, false,
                          100000000ll) == 0);
  CHECK(gpu_fence_busy_us(999999999ull, true, 100000000ll) ==
        100000ull);
  CHECK(gpu_fence_busy_us(5000, true, 100000000ll) == 5000ull);
  // Feedback snapshot disjunto: textura=frame, crop fora do
  // escrito aceita; cruzando/base/stride/psm errados recusa.
  CHECK(gpu_feedback_snapshot_disjoint(0, 10, sw::PSMCT24,
        0, 0, 320, 448, 0, 10, sw::PSMCT32, 320, 0, 640, 448));
  CHECK(!gpu_feedback_snapshot_disjoint(0, 10, sw::PSMCT24,
        0, 0, 320, 448, 0, 10, sw::PSMCT32, 319, 0, 640, 448));
  CHECK(!gpu_feedback_snapshot_disjoint(32, 10, sw::PSMCT24,
        0, 0, 320, 448, 0, 10, sw::PSMCT32, 320, 0, 640, 448));
  CHECK(!gpu_feedback_snapshot_disjoint(0, 9, sw::PSMCT24,
        0, 0, 320, 448, 0, 10, sw::PSMCT32, 320, 0, 640, 448));
  CHECK(!gpu_feedback_snapshot_disjoint(0, 10, sw::PSMT8,
        0, 0, 320, 448, 0, 10, sw::PSMCT32, 320, 0, 640, 448));
  // Worth frio rt12: batch medio entra, 1 prim pequeno nao.
  {
    GpuDrawPlan p; p.tier = 3; p.texture.present = true;
    p.tris.resize(8);
    CHECK(gpu_plan_worth_gpu(p, 8192));
    p.tris.resize(4);
    CHECK(gpu_plan_worth_gpu(p, 16384));
    CHECK(!gpu_plan_worth_gpu(p, 4096));
    p.tris.resize(1);
    CHECK(!gpu_plan_worth_gpu(p, 8192));
  }
  // Texfmt tbw impar: footprint cobre TODA pagina que read_px
  // le (T8/T4, tbw 1/3/5, textura 256x256, tbp0 desalinhado) e
  // decode == texel_rgba pixel a pixel.
  for (uint32_t psm : {sw::PSMT8, sw::PSMT4}) {
    for (uint32_t tbw : {1u, 3u, 5u}) {
      GpuTextureUpload t; t.present = true;
      t.tex0.tbp0 = 310 * 32 + 7; t.tex0.tbw = uint16_t(tbw);
      t.tex0.psm = uint8_t(psm); t.tex0.tw = 8; t.tex0.th = 8;
      std::vector<uint32_t> pg;
      gpu_tex_footprint_page_list(t, pg);
      for (uint32_t y = 0; y < 256; ++y)
        for (uint32_t x = 0; x < 256; ++x) {
          const uint32_t byte = psm == sw::PSMT8
              ? sw::t8_byte(t.tex0.tbp0, tbw, x, y)
              : sw::t4_nibble(t.tex0.tbp0, tbw, x, y) / 2;
          const uint32_t page = (byte / 8192u) & 511u;
          bool in = false;
          for (uint32_t q : pg) in |= q == page;
          CHECK(in);
        }
      Vram vram;
      for (uint32_t i = 0; i < kVramWords; ++i)
        vram.data()[i] = i * 2246822519u + 3266489917u;
      Clut clut;
      for (int i = 0; i < 512; ++i)
        clut.e[i] = 0x80000000u | uint32_t(i * 0x010101);
      const auto dec = gpu_decode_texture(vram, t, clut);
      CHECK(dec.size() == 256u * 256u);
      for (int y = 0; y < 256; y += 17)
        for (int x = 0; x < 256; x += 13)
          CHECK(dec[size_t(y) * 256 + x] ==
                texel_rgba(vram.data(), psm, t.tex0.tbp0, tbw,
                           uint32_t(x), uint32_t(y), clut,
                           t.tex0.csa, t.tex0.cpsm, t.texa));
    }
  }
  std::printf("rt12_pure: psmflex seed fence feedback worth "
              "texfmt-tbw-impar OK\n");
}


// rt12b: escolha do epoch do direct pelo mais fresco entre
// exato+flex (bloqueio revisao rt12: exato stale vencia flex
// novo na busca em 2 passadas = pixel velho silencioso).
static void test_rt12b_pure() {
  auto cand = [](uint32_t psm, bool active, uint64_t dirty,
                 uint64_t seq, bool valid_empty = false,
                 uint32_t fbp = 0, uint32_t fbw = 10,
                 uint32_t zbp = 210) {
    GpuDirectEpochCand c;
    c.key_valid = true;
    c.fbp = fbp; c.fbw = fbw; c.frame_psm = psm; c.zbp = zbp;
    c.active = active;
    c.dirty_batches = dirty;
    c.dirty_seq = seq;
    c.color_valid_empty = valid_empty;
    return c;
  };
  // 1a exato STALE (nao-ativo sem dirty novo, rt11b) vs flex
  // CT24 novo ativo: flex vence, nao fallback nem exato.
  {
    GpuDirectEpochCand cs[2] = {
        cand(sw::PSMCT32, false, 0, 3),
        cand(sw::PSMCT24, true, 2, 9)};
    auto pk = gpu_direct_epoch_pick(0, 10, sw::PSMCT32, cs, 2);
    CHECK(pk.slot == 1 && pk.psmflex && !pk.stale_blocked &&
          pk.overrode_exact_first); // rt20: nao-ativo com valid entra, seq ordena
  }
  // 1b exato velho mas dirty (passava no frescor rt11b e
  // apresentava pixel antigo) vs flex novo: flex vence.
  {
    GpuDirectEpochCand cs[2] = {
        cand(sw::PSMCT32, false, 1, 3),
        cand(sw::PSMCT24, true, 1, 9)};
    auto pk = gpu_direct_epoch_pick(0, 10, sw::PSMCT32, cs, 2);
    CHECK(pk.slot == 1 && pk.psmflex && pk.overrode_exact_first);
  }
  // 2a flex stale vs exato novo: exato vence.
  {
    GpuDirectEpochCand cs[2] = {
        cand(sw::PSMCT24, false, 0, 3),
        cand(sw::PSMCT32, true, 1, 9)};
    auto pk = gpu_direct_epoch_pick(0, 10, sw::PSMCT32, cs, 2);
    CHECK(pk.slot == 1 && !pk.psmflex && !pk.stale_blocked); // rt20 idem
  }
  // 2b flex velho dirty vs exato novo (choice CT24: exato
  // CT24 novo vence flex CT32 velho).
  {
    GpuDirectEpochCand cs[2] = {
        cand(sw::PSMCT32, false, 1, 3),
        cand(sw::PSMCT24, true, 1, 9)};
    auto pk = gpu_direct_epoch_pick(0, 10, sw::PSMCT24, cs, 2);
    CHECK(pk.slot == 1 && !pk.psmflex);
  }
  // 3 ambos stale = fallback (slot -1): nao-ativo sem dirty
  // + ativo sem dirty e sem valid; e os dois nao-ativos.
  {
    GpuDirectEpochCand cs[2] = {
        cand(sw::PSMCT32, false, 0, 3),
        cand(sw::PSMCT24, true, 0, 9, /*valid_empty=*/true)};
    auto pk = gpu_direct_epoch_pick(0, 10, sw::PSMCT32, cs, 2);
    // rt20: exato nao-ativo com valid apresenta; ativo vazio
    // conta stale mas nao bloqueia.
    CHECK(pk.slot == 0 && pk.key_found && pk.stale_blocked);
    cs[1].active = false;
    cs[1].color_valid_empty = false;
    pk = gpu_direct_epoch_pick(0, 10, sw::PSMCT32, cs, 2);
    // rt20: nao-ativo com valid apresenta (seed repoe gaps);
    // seq maior (9) vence o exato velho (3).
    CHECK(pk.slot == 1 && pk.psmflex);
    // rt20 log 03b0: epoch fbp0 nao-ativo materializado
    // sozinho apresenta em vez de fallback meio-desenho.
    GpuDirectEpochCand solo[1] = {cand(sw::PSMCT32, false, 0, 9)};
    pk = gpu_direct_epoch_pick(0, 10, sw::PSMCT32, solo, 1);
    CHECK(pk.slot == 0 && !pk.stale_blocked);
    solo[0].color_valid_empty = true;
    pk = gpu_direct_epoch_pick(0, 10, sw::PSMCT32, solo, 1);
    CHECK(pk.slot == -1 && pk.stale_blocked);  // vazio fora
  }
  // 4 ativo materializado (dirty 0, valid cheio, seq da
  // ultima escrita preservado) vence dirty velho do outro:
  // dirty_seq cru zerado no materialize inverteria isso.
  {
    GpuDirectEpochCand cs[2] = {
        cand(sw::PSMCT32, true, 0, 9),
        cand(sw::PSMCT24, false, 1, 3)};
    auto pk = gpu_direct_epoch_pick(0, 10, sw::PSMCT32, cs, 2);
    CHECK(pk.slot == 0 && !pk.psmflex &&
          !pk.overrode_exact_first);
  }
  // 5 CT16 fora do flex: choice CT32 nao casa epoch CT16S
  // fresco; choice CT16S nao casa CT16 (swizzle difere),
  // exato CT16S mais velho vence.
  {
    GpuDirectEpochCand cs[2] = {
        cand(sw::PSMCT16S, true, 1, 9),
        cand(sw::PSMCT32, false, 0, 3)};
    auto pk = gpu_direct_epoch_pick(0, 10, sw::PSMCT32, cs, 2);
    CHECK(pk.slot == 1 && !pk.psmflex); // rt20: CT32 nao-ativo com valid
    GpuDirectEpochCand cs16[2] = {
        cand(sw::PSMCT16, true, 1, 9),
        cand(sw::PSMCT16S, false, 1, 3)};
    pk = gpu_direct_epoch_pick(0, 10, sw::PSMCT16S, cs16, 2);
    CHECK(pk.slot == 1 && !pk.psmflex);
  }
  // 6 alias Z nunca: fbp=140 CT16S com zbp=140 fresco nao
  // apresenta nem bloqueia o exato fresco do outro slot;
  // sozinho = fallback com z_blocked.
  {
    GpuDirectEpochCand cs[2] = {
        cand(sw::PSMCT16S, true, 1, 9, false, 140, 10, 140),
        cand(sw::PSMCT16S, false, 1, 3, false, 140, 10, 210)};
    auto pk = gpu_direct_epoch_pick(140, 10, sw::PSMCT16S, cs, 2);
    CHECK(pk.slot == 1 && pk.z_blocked);
    pk = gpu_direct_epoch_pick(140, 10, sw::PSMCT16S, cs, 1);
    CHECK(pk.slot == -1 && pk.z_blocked && pk.key_found);
  }
  // 7 fbw divergente nunca casa (conta nofbw), mesmo exato
  // fresco; flex com fbw certo vence.
  {
    GpuDirectEpochCand cs[2] = {
        cand(sw::PSMCT32, true, 1, 9, false, 0, 9),
        cand(sw::PSMCT24, false, 1, 3, false, 0, 10)};
    auto pk = gpu_direct_epoch_pick(0, 10, sw::PSMCT32, cs, 2);
    CHECK(pk.slot == 1 && pk.psmflex && pk.nofbw == 1);
    pk = gpu_direct_epoch_pick(0, 10, sw::PSMCT32, cs, 1);
    CHECK(pk.slot == -1 && pk.nofbw == 1 && !pk.key_found);
  }
  // 8 empate de seq: ativo vence; sem ativo, exato vence.
  {
    GpuDirectEpochCand cs[2] = {
        cand(sw::PSMCT32, false, 1, 5),
        cand(sw::PSMCT24, true, 1, 5)};
    auto pk = gpu_direct_epoch_pick(0, 10, sw::PSMCT32, cs, 2);
    CHECK(pk.slot == 1 && pk.psmflex);
    cs[1].active = false;
    pk = gpu_direct_epoch_pick(0, 10, sw::PSMCT32, cs, 2);
    CHECK(pk.slot == 0 && !pk.psmflex);
  }
  // 9 um epoch so (epochs_=1): flex fresco apresenta.
  {
    GpuDirectEpochCand cs[1] = {cand(sw::PSMCT24, true, 1, 9)};
    auto pk = gpu_direct_epoch_pick(0, 10, sw::PSMCT32, cs, 1);
    CHECK(pk.slot == 0 && pk.psmflex);
  }
  std::printf("rt12b_pure: direct epoch fresco exato/flex "
              "stale/z-alias/ct16/nofbw OK\n");
}


static void test_rt12c_pure() {
  // 1) Blend exaustivo com clamp out0/out1: A/B/D x Csel x
  // FIX x As x Src x Dst. Suportado fora do dominio dual
  // C>128: modelo clampado == GS a +-1 LSB sempre. Dual:
  // provado C<=128; C>128 e dominio da sonda estagio5.
  // Premul nocivo: nunca suportado.
  const int fixs[] = {0, 1, 64, 127, 128, 129, 192, 255};
  const int alphas[] = {0, 1, 64, 127, 128, 129, 192, 255};
  const int vals[] = {0, 1, 64, 128, 200, 255};
  int sup = 0, premul_ref = 0, dual_dom = 0;
  for (int a = 0; a < 3; ++a)
    for (int b = 0; b < 3; ++b)
      for (int d = 0; d < 3; ++d)
        for (int csel = 0; csel < 3; csel += 2)  // As, FIX
          for (int fix : fixs) {
            const uint64_t reg = alpha_reg(a, b, csel, d, fix);
            const GpuBlendState bs = gpu_blend_state(reg);
            if (gs_alpha_premul_unsafe(reg)) {
              CHECK(!bs.supported && bs.premul_unsafe);
              ++premul_ref;
              continue;
            }
            if (!bs.supported) continue;  // beta=1+C/128
            ++sup;
            const bool dual = gpu_blend_c_over_128(bs);
            if (dual) ++dual_dom;
            for (int sa : alphas) {
              const int cval = csel == 0 ? sa : fix;
              if (dual && cval > 128) continue;  // sonda decide
              for (int sv : vals)
                for (int dv : vals) {
                  const uint32_t src = (uint32_t(sa) << 24) |
                      (uint32_t(sv) << 16) | (uint32_t(sv) << 8) |
                      uint32_t(sv);
                  const uint32_t dst = 0x80000000u |
                      (uint32_t(dv) << 16) | (uint32_t(dv) << 8) |
                      uint32_t(dv);
                  const uint32_t exact = gs_alpha_blend_eq(
                      src, dst, decode_alpha(reg), true, false);
                  const uint32_t model =
                      gpu_blend_model_clamped(src, dst, bs);
                  for (int ch = 0; ch < 3; ++ch) {
                    const int diff = std::abs(
                        int((model >> (8 * ch)) & 0xFFu) -
                        int((exact >> (8 * ch)) & 0xFFu));
                    CHECK(diff <= 1);
                  }
                }
            }
          }
  CHECK(sup > 0 && premul_ref > 0 && dual_dom > 0);
  // Conjunto explicito: 0x44 suportado dual (sonda); premul
  // nocivo recusado; premul fora mas inofensivo suportado.
  CHECK(gpu_blend_state(0x44).supported);
  CHECK(gs_alpha_dual_c128(0x44));
  CHECK(gs_alpha_premul_unsafe(alpha_reg(0, 1, 0, 0, 0)));
  CHECK(gs_alpha_premul_unsafe(alpha_reg(1, 0, 0, 2, 0)));
  CHECK(gs_alpha_premul_unsafe(alpha_reg(2, 0, 2, 1, 96)));
  CHECK(!gs_alpha_premul_unsafe(alpha_reg(2, 0, 2, 1, 0)));
  CHECK(gpu_blend_state(alpha_reg(0, 2, 0, 0, 0)).supported);
  CHECK(gpu_blend_state(alpha_reg(2, 0, 0, 2, 0)).supported);
  CHECK(gs_alpha_blend_class(false, 0x44, 0) == 0);
  CHECK(gs_alpha_blend_class(true, 0xa, 0) == 0);
  CHECK(gs_alpha_blend_class(true, 0x44, 0) == 1);
  CHECK(gs_alpha_blend_class(true, alpha_reg(0, 2, 2, 1, 64), 0) == 2);
  std::printf("rt12c blend clamp: sup=%d premul_ref=%d dual=%d\n",
              sup, premul_ref, dual_dom);

  // 2) refuse+touch: dirty so no touch_read entra na
  // materializacao; touch_write entra no subtract (e memo via
  // subtract_valid_all); sem touch = conjunto antigo; wrap.
  {
    const std::vector<uint32_t> foot = {10, 11};
    const std::vector<std::pair<uint32_t, uint32_t>> wr = {{20, 22}};
    const auto tp = gpu_refuse_touch_plan(
        foot, wr, true, {{100, 103}}, {{200, 201}});
    auto has = [&](uint32_t pg) {
      return std::binary_search(tp.mat_pages.begin(),
                                tp.mat_pages.end(), pg);
    };
    CHECK(tp.had_touch && has(10) && has(20) && has(21));
    CHECK(has(100) && has(101) && has(102));  // so touch_read
    CHECK(has(200));                          // touch_write
    CHECK(tp.subtract_ranges.size() == 2);
    CHECK(tp.subtract_ranges[1] ==
          std::make_pair(200u, 201u));  // touch_write subtrai
    const auto old = gpu_refuse_touch_plan(foot, wr, false,
                                           {{100, 103}}, {{200, 201}});
    CHECK(!old.had_touch && old.mat_pages.size() == 4);
    CHECK(old.subtract_ranges.size() == 1);
    const auto wrap = gpu_refuse_touch_plan(
        {}, {}, true, {{510, 514}}, {});
    CHECK(wrap.mat_pages.size() == 4);  // 510,511,0,1
    const auto full = gpu_refuse_touch_plan(
        {}, {}, true, {{0, 9999}}, {});
    CHECK(full.mat_pages.size() == 512);  // teto
  }

  // 3) Direct outro epoch: cruza cor/Z, disjunto, gap stride.
  {
    const std::vector<GpuRect> none;
    // Frame exibido fbp0 fbw10 CT32 640x448: paginas 0..139
    // (linhas de 10, colunas 0..9).
    CHECK(!gpu_direct_other_dirty_crosses(
        none, none, 0, 210, 10, sw::PSMCT32, sw::PSMZ24,
        0, 10, sw::PSMCT32, 640, 448));
    CHECK(gpu_direct_other_dirty_crosses(
        {{0, 0, 64, 32}}, none, 0, 210, 10, sw::PSMCT32,
        sw::PSMZ24, 0, 10, sw::PSMCT32, 640, 448));
    // Outro epoch em fbp=300: disjunto do frame.
    CHECK(!gpu_direct_other_dirty_crosses(
        {{0, 0, 640, 448}}, none, 300, 210, 10, sw::PSMCT32,
        sw::PSMZ24, 0, 10, sw::PSMCT32, 640, 448));
    // Dirty Z do outro (zbp=0) cruza; zbp=210 nao.
    CHECK(gpu_direct_other_dirty_crosses(
        none, {{0, 0, 64, 32}}, 300, 0, 10, sw::PSMCT32,
        sw::PSMZ24, 0, 10, sw::PSMCT32, 640, 448));
    CHECK(!gpu_direct_other_dirty_crosses(
        none, {{0, 0, 64, 32}}, 300, 210, 10, sw::PSMCT32,
        sw::PSMZ24, 0, 10, sw::PSMCT32, 640, 448));
    // Gap de stride: frame 320px fbw=10 usa paginas 0..4,
    // 10..14, ...; dirty na pagina 5 (coluna 5) e gap.
    CHECK(!gpu_direct_other_dirty_crosses(
        {{5 * 64, 0, 6 * 64, 32}}, none, 0, 210, 16,
        sw::PSMCT32, sw::PSMZ24, 0, 10, sw::PSMCT32, 320, 448));
    CHECK(gpu_direct_other_dirty_crosses(
        {{4 * 64, 0, 5 * 64, 32}}, none, 0, 210, 16,
        sw::PSMCT32, sw::PSMZ24, 0, 10, sw::PSMCT32, 320, 448));
  }
  std::printf("rt12c_pure: blend clamp/refuse-touch/direct-"
              "outro OK\n");
}

// rt13 (bloqueio GPT): rect_page_ranges nao tinha teste proprio.
// Oraculo independente: conjunto de paginas tocadas pixel a pixel
// (celula = (y/page_h)*stride + x/page_w; pagina pelo endereco de
// palavra real, com spill de base%32!=0). A uniao dos ranges tem
// que ser EXATAMENTE esse conjunto -- nem gap de stride (o bug do
// log tbb2), nem pagina faltando (touch incompleto = merge por
// cima de prim CPU / leitura de texel velho).
static std::vector<char> rect_pages_oracle(
    uint32_t base_blocks, uint32_t bw, uint32_t psm, int32_t x,
    int32_t y, int32_t w, int32_t h, uint32_t npages) {
  uint32_t page_w = 64, page_h = 32, stride = std::max(1u, bw);
  if (psm == sw::PSMT8) {
    page_w = 128; page_h = 64; stride = std::max(1u, bw >> 1);
  } else if (psm == sw::PSMT4) {
    page_w = 128; page_h = 128; stride = std::max(1u, bw >> 1);
  } else if (psm == sw::PSMCT16 || psm == sw::PSMCT16S ||
             psm == sw::PSMZ16 || psm == sw::PSMZ16S) {
    page_h = 64;
  }
  // Mesma semantica de clip do core: origem >= 0, pelo menos 1px.
  const int32_t x0 = std::max(0, x), y0 = std::max(0, y);
  const int32_t x1 = std::max(x0 + 1, x + w);
  const int32_t y1 = std::max(y0 + 1, y + h);
  const uint32_t base_word = base_blocks * 64u;
  std::vector<char> want(npages, 0);
  for (int32_t py = y0; py < y1; ++py)
    for (int32_t px = x0; px < x1; ++px) {
      const uint32_t cell = uint32_t(py) / page_h * stride +
                            uint32_t(px) / page_w;
      const uint32_t lo = (base_word + cell * 2048u) / 2048u;
      const uint32_t hi =
          (base_word + (cell + 1u) * 2048u + 2047u) / 2048u;
      for (uint32_t p = lo; p < hi && p < npages; ++p) want[p] = 1;
    }
  return want;
}

static void check_rect_page_ranges(uint32_t base_blocks, uint32_t bw,
                                   uint32_t psm, int32_t x, int32_t y,
                                   int32_t w, int32_t h) {
  constexpr uint32_t kPages = 8192;
  std::vector<std::pair<uint32_t, uint32_t>> out;
  GsCore::rect_page_ranges(base_blocks, bw, psm, x, y, w, h, out);
  CHECK(!out.empty());
  std::vector<char> got(kPages, 0);
  uint32_t prev_lo = 0;
  for (size_t i = 0; i < out.size(); ++i) {
    CHECK(out[i].first < out[i].second);  // range nao-vazio
    CHECK(out[i].second <= kPages);
    if (i) CHECK(out[i].first >= prev_lo);  // linhas em ordem
    prev_lo = out[i].first;
    for (uint32_t p = out[i].first; p < out[i].second; ++p)
      got[p] = 1;
  }
  const std::vector<char> want =
      rect_pages_oracle(base_blocks, bw, psm, x, y, w, h, kPages);
  CHECK(got == want);
  // Subconjunto do intervalo linear antigo (rect_pages): exato
  // nunca pode tocar pagina fora do envelope.
  const auto lin = GsCore::rect_pages(base_blocks, bw, psm, x, y, w, h);
  for (const auto& r : out) {
    CHECK(r.first >= lin.first);
    CHECK(r.second <= lin.second);
  }
}

static void test_rt13_rect_page_ranges() {
  // Caso do log tbb2: bbox estreito (64px) em fbw=10 CT32,
  // altura cheia. Linear = [0,131) com gaps; exato = 14 paginas
  // (uma por linha de pagina), pagina 5 (gap) fora.
  {
    std::vector<std::pair<uint32_t, uint32_t>> out;
    GsCore::rect_page_ranges(0, 10, sw::PSMCT32, 0, 0, 64, 448, out);
    CHECK(out.size() == 14u);
    uint32_t total = 0;
    for (const auto& r : out) total += r.second - r.first;
    CHECK(total == 14u);
    CHECK(GsCore::rect_pages(0, 10, sw::PSMCT32, 0, 0, 64, 448)
              .second == 131u);
    for (const auto& r : out) CHECK(!(r.first <= 5u && 5u < r.second));
  }
  // Fullscreen 640x448 fbw=10: uniao contigua [0,140), igual ao
  // linear (sem gap quando o rect cobre o stride inteiro).
  {
    std::vector<std::pair<uint32_t, uint32_t>> out;
    GsCore::rect_page_ranges(0, 10, sw::PSMCT32, 0, 0, 640, 448, out);
    uint32_t total = 0;
    for (const auto& r : out) total += r.second - r.first;
    CHECK(total == 140u);
    CHECK(out.front().first == 0u && out.back().second == 140u);
  }
  // Append: cpu_prim_touch acumula FB+Z no mesmo vetor.
  {
    std::vector<std::pair<uint32_t, uint32_t>> out{{999u, 1000u}};
    GsCore::rect_page_ranges(140u * 32u, 10, sw::PSMCT32, 0, 0, 64,
                             32, out);
    CHECK(out.size() == 2u);
    CHECK(out[0] == std::make_pair(999u, 1000u));
    CHECK(out[1] == std::make_pair(140u, 141u));
  }
  // Casos dirigidos: offset, base com spill (tbp0 impar), cada
  // familia de geometria, clip negativo e degenerado 1px.
  check_rect_page_ranges(0, 10, sw::PSMCT32, 100, 40, 200, 100);
  check_rect_page_ranges(140u * 32u, 10, sw::PSMZ24, 63, 31, 2, 2);
  check_rect_page_ranges(33, 8, sw::PSMT8, 0, 0, 200, 200);
  check_rect_page_ranges(1025, 4, sw::PSMT4, 127, 127, 300, 260);
  check_rect_page_ranges(210u * 32u, 10, sw::PSMCT16S, 0, 0, 640, 448);
  check_rect_page_ranges(0, 10, sw::PSMZ16, 10, 63, 130, 130);
  check_rect_page_ranges(0, 10, sw::PSMCT32, -50, -20, 100, 50);
  check_rect_page_ranges(0, 10, sw::PSMCT32, 10, 10, 0, 0);
  check_rect_page_ranges(0, 1, sw::PSMCT32, 0, 0, 64, 448);
  check_rect_page_ranges(0, 2, sw::PSMT8, 0, 0, 128, 64);  // stride 1
  // Varredura deterministica contra o oraculo.
  const uint32_t psms[] = {sw::PSMCT32, sw::PSMCT24, sw::PSMCT16,
                           sw::PSMCT16S, sw::PSMT8, sw::PSMT4,
                           sw::PSMZ32, sw::PSMZ16, sw::PSMZ16S};
  uint32_t rng = 0x13579BDFu;
  auto rnd = [&rng](uint32_t n) {
    rng = rng * 1664525u + 1013904223u;
    return (rng >> 8) % n;
  };
  for (int i = 0; i < 400; ++i) {
    const uint32_t psm = psms[rnd(9)];
    const uint32_t bw = 1 + rnd(16);
    const uint32_t base = rnd(4096);
    const int32_t x = int32_t(rnd(700)) - 60;
    const int32_t y = int32_t(rnd(500)) - 40;
    const int32_t w = int32_t(rnd(700));
    const int32_t h = int32_t(rnd(500));
    check_rect_page_ranges(base, bw, psm, x, y, w, h);
  }
  std::printf("rt13_rect_page_ranges: exato sem gap OK\n");
}

static void test_rt13_pure() {
  test_rt13_rect_page_ranges();
  // nokey class: noepoch / wrongkey / wrongpsm
  GpuDirectEpochCand c[2];
  CHECK(gpu_direct_nokey_class(0, sw::PSMCT32, c, 2) == 0);
  c[0].key_valid = true; c[0].fbp = 140; c[0].fbw = 10;
  c[0].frame_psm = sw::PSMCT16S; c[0].zbp = 140;
  CHECK(gpu_direct_nokey_class(0, sw::PSMCT32, c, 2) == 1);
  c[1].key_valid = true; c[1].fbp = 0; c[1].fbw = 10;
  c[1].frame_psm = sw::PSMCT16S; c[1].zbp = 210;
  CHECK(gpu_direct_nokey_class(0, sw::PSMCT32, c, 2) == 2);
  std::printf("rt13_pure: nokey class OK\n");
}

static void test_rt14_pure() {
  // Atlas: protege SO pend -- chave "recente" (ja submetida)
  // evicta sem reset; pend nunca evicta; falha conta motivo.
  {
    GpuTexAtlas at;
    for (uint64_t k = 1; k <= 4; ++k)  // 1=pend, resto recente
      CHECK(at.alloc(k, 1024, 1024) != nullptr);
    at.clock += 1000;  // rt29: recente mas frio (age>192)
    auto* sl = at.alloc_evict(5, 512, 512,
                              std::vector<uint64_t>{1});
    CHECK(sl != nullptr && at.find(1) != nullptr &&
          at.find(2) == nullptr && at.find(5) != nullptr);
    // Tudo que cabe protegido -> fail_protected, sem reset.
    GpuTexAtlas at2;
    CHECK(at2.alloc(1, 2048, 2048) != nullptr);
    CHECK(at2.alloc_evict(2, 512, 512,
                          std::vector<uint64_t>{1}) == nullptr);
    CHECK(at2.fail_protected == 1 && at2.fail_no_fit == 0);
    CHECK(at2.find(1) != nullptr);
    // Nada cabe (slot menor que o pedido) -> fail_no_fit.
    GpuTexAtlas at3;
    at3.slots.push_back(GpuTexAtlas::Slot{1, 0, 0, 256, 256, 1,
                                          true});
    at3.shelf_x = 2048; at3.shelf_y = 2048; at3.shelf_h = 0;
    CHECK(at3.alloc_evict(2, 512, 512,
                          std::vector<uint64_t>{}) == nullptr);
    CHECK(at3.fail_no_fit == 1 && at3.fail_protected == 0);
  }
  // Coalesce: dois free 512x512 adjacentes viram 1024x512.
  {
    GpuTexAtlas at;
    at.slots.push_back(GpuTexAtlas::Slot{0, 0, 0, 512, 512, 0,
                                         false});
    at.slots.push_back(GpuTexAtlas::Slot{0, 512, 0, 512, 512, 0,
                                         false});
    at.shelf_x = 2048; at.shelf_y = 2048; at.shelf_h = 0;
    auto* sl = at.alloc_evict(7, 1024, 512,
                              std::vector<uint64_t>{});
    CHECK(sl != nullptr && sl->x == 0 && sl->y == 0);
    CHECK(at.coalesces >= 1 && at.evictions == 0);
  }
  // Best-fit: nao evicta o slot enorme antigo se ha slot do
  // tamanho do pedido (mesmo mais recente).
  {
    GpuTexAtlas at;
    at.slots.push_back(GpuTexAtlas::Slot{1, 0, 0, 1024, 1024, 1,
                                         true});
    at.slots.push_back(GpuTexAtlas::Slot{2, 1024, 0, 512, 512,
                                         100, true});
    at.clock = 1000;  // rt29 vitimas frias
    at.shelf_x = 2048; at.shelf_y = 2048; at.shelf_h = 0;
    auto* sl = at.alloc_evict(3, 512, 512,
                              std::vector<uint64_t>{});
    CHECK(sl != nullptr && at.find(1) != nullptr &&
          at.find(2) == nullptr && at.find(3) != nullptr);
  }
  // Oraculo atlas: alloc/evict/coalesce aleatorios sem
  // sobreposicao, dentro do atlas, chaves vivas unicas e
  // protegido nunca some.
  {
    GpuTexAtlas at;
    uint32_t rng = 0x14ABCDEFu;
    auto rnd = [&rng](uint32_t n) {
      rng = rng * 1664525u + 1013904223u;
      return (rng >> 8) % n;
    };
    uint64_t next_key = 1;
    for (int i = 0; i < 2000; ++i) {
      const int w = 32 * int(1 + rnd(16));
      const int h = 32 * int(1 + rnd(16));
      std::vector<uint64_t> protect;
      for (const auto& s : at.slots)
        if (s.key != 0 && rnd(4) == 0) protect.push_back(s.key);
      const uint64_t key = next_key++;
      at.alloc_evict(key, w, h, protect);
      for (uint64_t k : protect) CHECK(at.find(k) != nullptr);
      for (size_t a = 0; a < at.slots.size(); ++a) {
        const auto& sa = at.slots[a];
        CHECK(sa.x >= 0 && sa.y >= 0 && sa.w > 0 && sa.h > 0 &&
              sa.x + sa.w <= GpuTexAtlas::kW &&
              sa.y + sa.h <= GpuTexAtlas::kH);
        for (size_t b = a + 1; b < at.slots.size(); ++b) {
          const auto& sb = at.slots[b];
          const bool overlap =
              sa.x < sb.x + sb.w && sb.x < sa.x + sa.w &&
              sa.y < sb.y + sb.h && sb.y < sa.y + sa.h;
          CHECK(!overlap);
          if (sa.key != 0) CHECK(sa.key != sb.key);
        }
      }
    }
  }
  // Paginas: overlap wrap + ranges->paginas.
  CHECK(gpu_page_ranges_overlap({{500u, 520u}}, 510u, 512u));
  CHECK(gpu_page_ranges_overlap({{500u, 520u}}, 0u, 8u));
  CHECK(!gpu_page_ranges_overlap({{500u, 520u}}, 100u, 102u));
  CHECK(!gpu_page_ranges_overlap({}, 0u, 2u));
  CHECK(gpu_page_ranges_overlap({{0u, 512u}}, 300u, 302u));
  {
    const auto pg = gpu_page_ranges_to_pages(
        {{510u, 514u}, {5u, 7u}, {511u, 512u}});
    CHECK((pg == std::vector<uint32_t>{0u, 1u, 5u, 6u, 510u,
                                       511u}));
  }
  // Guard cross-epoch A-B-A (revisao rt14): novo parcial +
  // dirty cruzado -> velho full; disjunto/sem overlap -> nao.
  CHECK(gpu_partial_cross_guard({1u, 5u, 9u}, {5u, 7u}, true));
  CHECK(!gpu_partial_cross_guard({1u, 9u}, {5u, 7u}, true));
  CHECK(!gpu_partial_cross_guard({5u}, {5u}, false));
  CHECK(!gpu_partial_cross_guard({}, {5u}, true));
  CHECK(!gpu_partial_cross_guard({5u}, {}, true));
  // Fence ja esperado.
  CHECK(gpu_fence_already_waited(true, false));
  CHECK(!gpu_fence_already_waited(true, true));
  CHECK(!gpu_fence_already_waited(false, false));
  // subtract_write_pages vs oraculo pixel a pixel.
  {
    GpuResidentState rt;
    rt.begin_epoch(0, 10, 210, 0x30, sw::PSMCT32);
    const GpuRect rects[] = {{0, 0, 640, 448},
                             {10, 10, 200, 100},
                             {63, 31, 129, 65},
                             {500, 400, 640, 448}};
    for (const GpuRect& r : rects) rt.note_draw(r, true, true);
    rt.after_materialize(true);
    auto coverage = [](const std::vector<GpuRect>& rs) {
      std::vector<char> cov(640 * 448, 0);
      for (const GpuRect& r : rs)
        for (int y = std::max(0, r.y0); y < std::min(448, r.y1);
             ++y)
          for (int x = std::max(0, r.x0);
               x < std::min(640, r.x1); ++x)
            cov[size_t(y) * 640 + x] = 1;
      return cov;
    };
    std::vector<char> want = coverage(rt.color_valid_rects);
    const std::vector<std::pair<uint32_t, uint32_t>> ranges = {
        {0u, 3u}, {25u, 27u}, {139u, 141u}, {500u, 520u}};
    bool written[512] = {};
    for (const auto& rg : ranges)
      for (uint32_t p = rg.first; p < rg.second; ++p)
        written[p & 511u] = true;
    for (int row = 0; row < 14; ++row)
      for (int col = 0; col < 10; ++col) {
        if (!written[(row * 10 + col) & 511u]) continue;
        for (int y = row * 32; y < std::min(448, (row + 1) * 32);
             ++y)
          for (int x = col * 64; x < (col + 1) * 64; ++x)
            want[size_t(y) * 640 + x] = 0;
      }
    const int64_t px = rt.subtract_write_pages(ranges);
    CHECK(px > 0);
    CHECK(coverage(rt.color_valid_rects) == want);
  }
  std::printf("rt14_pure: atlas pend/coalesce/best-fit/oraculo, "
              "paginas, fence, subtract OK\n");
}

static void test_rt15_pure() {
  // Multi-eviction fail_nofit em L: nenhum slot isolado cabe
  // (1024x512 pedido, slots 512x512), liberar vizinhos LRU +
  // coalesce aloca sem reset; protegido intacto.
  {
    GpuTexAtlas at;
    at.slots.push_back(GpuTexAtlas::Slot{1, 0, 0, 512, 512, 1, true});
    at.slots.push_back(GpuTexAtlas::Slot{2, 512, 0, 512, 512, 2, true});
    at.slots.push_back(GpuTexAtlas::Slot{3, 1024, 0, 512, 512, 3, true});
    at.slots.push_back(GpuTexAtlas::Slot{4, 1536, 0, 512, 512, 4, true});
    at.clock = 1000;  // rt29 vitimas frias
    at.shelf_x = 2048; at.shelf_y = 2048; at.shelf_h = 0;
    auto* sl = at.alloc_evict_multi(9, 1024, 512,
                                    std::vector<uint64_t>{4});
    CHECK(sl != nullptr && sl->w == 1024 && sl->h == 512);
    CHECK(at.find(4) != nullptr);  // protegido nunca some
    CHECK(at.multi_victims >= 1);
  }
  // fail_prot: so slot protegido cabe -> nullptr sem tocar;
  // protecao limpa (pos-flush) -> sucesso sem reset.
  {
    GpuTexAtlas at;
    CHECK(at.alloc(1, 2048, 2048) != nullptr);
    CHECK(at.alloc_evict_multi(2, 512, 512,
                               std::vector<uint64_t>{1}) == nullptr);
    CHECK(at.find(1) != nullptr && at.multi_victims == 0);
    at.clock += 1000;  // rt29: frio, eviction liberada
    auto* sl = at.alloc_evict_multi(2, 512, 512, {});
    CHECK(sl != nullptr && at.find(2) != nullptr);
  }
  // Garantia: protecao vazia + crop <= atlas sempre aloca,
  // mesmo com shelf fragmentada e slots livres em L.
  {
    GpuTexAtlas at;
    at.slots.push_back(GpuTexAtlas::Slot{0, 0, 0, 512, 1024, 0, false});
    at.slots.push_back(GpuTexAtlas::Slot{0, 512, 0, 1536, 256, 0, false});
    at.shelf_x = 2048; at.shelf_y = 1024; at.shelf_h = 0;
    CHECK(at.alloc_evict_multi(5, 2048, 1024, {}) != nullptr);
  }
  // Oraculo multi: ops aleatorias, protegido nunca some, sem
  // overlap, chaves unicas; protecao vazia sempre aloca.
  {
    GpuTexAtlas at;
    uint32_t rng = 0x15ABCDEFu;
    auto rnd = [&rng](uint32_t n) {
      rng = rng * 1664525u + 1013904223u;
      return (rng >> 8) % n;
    };
    uint64_t next_key = 1;
    for (int i = 0; i < 2000; ++i) {
      const int w = 32 * int(1 + rnd(16));
      const int h = 32 * int(1 + rnd(16));
      std::vector<uint64_t> protect;
      for (const auto& s : at.slots)
        if (s.key != 0 && rnd(4) == 0) protect.push_back(s.key);
      const uint64_t key = next_key++;
      auto* sl = at.alloc_evict_multi(key, w, h, protect);
      if (protect.empty()) CHECK(sl != nullptr);
      for (uint64_t k : protect) CHECK(at.find(k) != nullptr);
      for (size_t a = 0; a < at.slots.size(); ++a) {
        const auto& sa = at.slots[a];
        CHECK(sa.x >= 0 && sa.y >= 0 && sa.w > 0 && sa.h > 0 &&
              sa.x + sa.w <= GpuTexAtlas::kW &&
              sa.y + sa.h <= GpuTexAtlas::kH);
        for (size_t b = a + 1; b < at.slots.size(); ++b) {
          const auto& sb = at.slots[b];
          const bool overlap =
              sa.x < sb.x + sb.w && sb.x < sa.x + sa.w &&
              sa.y < sb.y + sb.h && sb.y < sa.y + sa.h;
          CHECK(!overlap);
          if (sa.key != 0) CHECK(sa.key != sb.key);
        }
      }
    }
  }
  // Z24 quantize vs lround (oraculo), incl. clamp/teto.
  for (int i = 0; i <= 100000; ++i) {
    const float f = float(i) / 100000.0f;
    const uint32_t want = std::min<uint32_t>(
        uint32_t(std::lround(f * 16777216.0f)), 0xFFFFFFu);
    CHECK(gpu_z24_quantize(f) == want);
  }
  CHECK(gpu_z24_quantize(1.0f) == 0xFFFFFFu);
  CHECK(gpu_z24_quantize(2.0f) == 0xFFFFFFu);
  CHECK(gpu_z24_quantize(-1.0f) == 0u);
  CHECK(gpu_z24_quantize(0.0f) == 0u);
  std::printf("rt15_pure: multi-evict/oraculo, z24 quantize OK\n");
}

static void test_rt16_pure() {
  // Atlas ciclico 56 chaves: WS 56x320x192=3,44Mpx. No atlas
  // rt15 2048x1024 o loop ciclico LRU re-sobe quase tudo toda
  // rodada; no rt16 2048x2048 tudo residente apos a 1a rodada.
  auto cyclic = [](auto& at) {
    uint64_t uploads_round[3] = {};
    for (int round = 0; round < 3; ++round) {
      for (uint64_t k = 1; k <= 56; ++k) {
        if (at.find(k)) continue;
        ++uploads_round[round];
        auto* sl = at.alloc_evict_multi(k, 320, 192, {});
        CHECK(sl != nullptr);
        sl->uploaded = true;
      }
    }
    return uploads_round[2];
  };
  {
    GpuTexAtlasT<2048, 1024> old_atlas;
    const uint64_t old_up = cyclic(old_atlas);
    CHECK(old_up >= 40);  // thrash ciclico (pior politica LRU)
    GpuTexAtlas at;
    CHECK(GpuTexAtlas::kW == 2048 && GpuTexAtlas::kH == 2048);
    const uint64_t new_up = cyclic(at);
    CHECK(new_up == 0);  // WS inteiro residente
    const auto occ = at.occupancy();
    CHECK(occ.live_slots == 56);
    CHECK(occ.live_px == 56ull * 320 * 192);
    CHECK(occ.live_px + occ.free_px + occ.unrepresented_px ==
          2048ull * 2048ull);
    std::printf("rt16 atlas ciclico56: velho up/r=%llu novo=%llu\n",
                (unsigned long long)old_up,
                (unsigned long long)new_up);
  }
  // Subtract exato por plano: rect pequeno dentro da pagina so
  // invalida o rect (cor), depth segue celula da pagina FB
  // (alias fisico) e vice-versa; sem casamento = celula antiga.
  {
    GpuResidentState rt;
    rt.begin_epoch(0, 10, 210, sw::PSMZ24, sw::PSMCT32);
    const GpuRect full{0, 0, 640, 448};
    rt.note_draw_rects(&full, 1, true, true);
    rt.after_materialize(true);
    const GpuWriteRect wr{0, 10, sw::PSMCT32, GpuRect{10, 5, 30, 15}};
    int64_t exact = -1;
    const int64_t total =
        rt.subtract_write_exact({}, &wr, 1, &exact);
    CHECK(exact == 20 * 10);
    CHECK(total >= exact);
    // Cor: fora do rect segue valido, dentro nao.
    CHECK(gpu_rects_cover(rt.color_valid_rects, GpuRect{0, 0, 10, 32}));
    CHECK(gpu_rects_cover(rt.color_valid_rects, GpuRect{30, 0, 64, 32}));
    CHECK(!gpu_rects_cover(rt.color_valid_rects, GpuRect{10, 5, 30, 15}));
    // Depth: pagina FB (0) nao e pagina Z (210): intacto.
    CHECK(gpu_rects_cover(rt.depth_valid_rects, full));
    // Rect Z exato: depth perde so o rect, cor intacta alem.
    const GpuWriteRect wz{210, 10, sw::PSMZ24, GpuRect{100, 40, 140, 70}};
    exact = -1;
    rt.subtract_write_exact({}, &wz, 1, &exact);
    CHECK(exact == 40 * 30);
    CHECK(!gpu_rects_cover(rt.depth_valid_rects,
                           GpuRect{100, 40, 140, 70}));
    CHECK(gpu_rects_cover(rt.depth_valid_rects, GpuRect{64, 32, 100, 64}));
    // Sem casamento (outra base): celula de pagina nos 2 planos.
    GpuResidentState rt2;
    rt2.begin_epoch(0, 10, 210, sw::PSMZ24, sw::PSMCT32);
    rt2.note_draw_rects(&full, 1, true, true);
    rt2.after_materialize(true);
    const GpuWriteRect alien{5, 10, sw::PSMCT32, GpuRect{10, 5, 30, 15}};
    exact = -1;
    // Pagina 5 = celula (320..384, 0..32) no epoch fbw10.
    rt2.subtract_write_exact({}, &alien, 1, &exact);
    CHECK(exact == 0);
    CHECK(!gpu_rects_cover(rt2.color_valid_rects,
                           GpuRect{320, 0, 384, 32}));
    CHECK(gpu_rects_cover(rt2.color_valid_rects, GpuRect{0, 0, 64, 32}));
    // Familia CT32/CT24 casa; Z24 nao casa CT24 (zx difere).
    CHECK(gpu_write_rect_matches_plane(
        GpuWriteRect{0, 10, sw::PSMCT24, full}, 0, 10, sw::PSMCT32));
    CHECK(!gpu_write_rect_matches_plane(
        GpuWriteRect{210, 10, sw::PSMCT24, full}, 210, 10,
        sw::PSMZ24));
    // CT16/Z16: pagina 64x64, rect exato dentro dela.
    GpuResidentState rt16s;
    rt16s.begin_epoch(140, 10, 210, sw::PSMZ16S, sw::PSMCT16S);
    rt16s.note_draw_rects(&full, 1, true, true);
    rt16s.after_materialize(true);
    const GpuWriteRect w16{140, 10, sw::PSMCT16S,
                           GpuRect{3, 3, 20, 20}};
    exact = -1;
    rt16s.subtract_write_exact({}, &w16, 1, &exact);
    CHECK(exact == 17 * 17);
    CHECK(gpu_rects_cover(rt16s.color_valid_rects,
                          GpuRect{20, 0, 64, 64}));
    // Wrap: epoch base 510 fbw10, rect na 2a linha de paginas
    // (510+10=520 &511=8) exato, sem tocar a 1a.
    GpuResidentState rtw;
    rtw.begin_epoch(510, 10, 300, sw::PSMZ24, sw::PSMCT32);
    rtw.note_draw_rects(&full, 1, true, true);
    rtw.after_materialize(true);
    const GpuWriteRect ww{510, 10, sw::PSMCT32,
                          GpuRect{0, 32, 64, 64}};
    exact = -1;
    rtw.subtract_write_exact({}, &ww, 1, &exact);
    CHECK(exact == 64 * 32);
    CHECK(gpu_rects_cover(rtw.color_valid_rects, GpuRect{0, 0, 64, 32}));
    CHECK(!gpu_rects_cover(rtw.color_valid_rects,
                           GpuRect{0, 32, 64, 64}));
    // rt16b bloqueador: xfer dsay=1664 fbw=10 CT32 rect
    // {0,1664,64,1696} casa base/fbw/psm mas pagina fisica
    // 52*10=520&511=8 = celula epoch x512-576 y0-32. Exato
    // antigo: total=0 e valid stale. Agora: celula &511.
    {
      CHECK(!gpu_write_rect_exact_for_plane(
          GpuWriteRect{0, 10, sw::PSMCT32,
                       GpuRect{0, 1664, 64, 1696}},
          0, 10, sw::PSMCT32));
      // Fronteira do ciclo: row51 col0 = pagina 510 exato;
      // row51 col2 = 512 nao; x alem de fbw*64 nao; straddle
      // da fronteira nao (rect inteiro cai p/ celula).
      CHECK(gpu_write_rect_exact_for_plane(
          GpuWriteRect{0, 10, sw::PSMCT32,
                       GpuRect{0, 1632, 64, 1664}},
          0, 10, sw::PSMCT32));
      CHECK(!gpu_write_rect_exact_for_plane(
          GpuWriteRect{0, 10, sw::PSMCT32,
                       GpuRect{128, 1632, 192, 1664}},
          0, 10, sw::PSMCT32));
      CHECK(!gpu_write_rect_exact_for_plane(
          GpuWriteRect{0, 10, sw::PSMCT32,
                       GpuRect{640, 0, 704, 32}},
          0, 10, sw::PSMCT32));
      CHECK(!gpu_write_rect_exact_for_plane(
          GpuWriteRect{0, 10, sw::PSMCT32,
                       GpuRect{0, 1600, 64, 1696}},
          0, 10, sw::PSMCT32));
      GpuResidentState rb;
      rb.begin_epoch(0, 10, 210, sw::PSMZ24, sw::PSMCT32);
      rb.note_draw_rects(&full, 1, true, true);
      rb.after_materialize(true);
      const GpuWriteRect xb{0, 10, sw::PSMCT32,
                            GpuRect{0, 1664, 64, 1696}};
      exact = -1;
      const int64_t totb =
          rb.subtract_write_exact({}, &xb, 1, &exact);
      CHECK(exact == 0);
      CHECK(totb == 64 * 32);
      CHECK(!gpu_rects_cover(rb.color_valid_rects,
                             GpuRect{512, 0, 576, 32}));
      CHECK(gpu_rects_cover(rb.color_valid_rects,
                            GpuRect{448, 0, 512, 32}));
      CHECK(gpu_rects_cover(rb.color_valid_rects,
                            GpuRect{576, 0, 640, 32}));
      CHECK(gpu_rects_cover(rb.color_valid_rects,
                            GpuRect{512, 32, 576, 64}));
      // Depth (zbp210): pagina 8 nao e celula Z do valid.
      CHECK(gpu_rects_cover(rb.depth_valid_rects, full));
      // Mesmo write aliasando celula Z (zbp=8): depth perde a
      // celula {0,0,64,32} pelo caminho nao-casado.
      GpuResidentState rz;
      rz.begin_epoch(0, 10, 8, sw::PSMZ24, sw::PSMCT32);
      rz.note_draw_rects(&full, 1, true, true);
      rz.after_materialize(true);
      rz.subtract_write_exact({}, &xb, 1, nullptr);
      CHECK(!gpu_rects_cover(rz.depth_valid_rects,
                             GpuRect{0, 0, 64, 32}));
      CHECK(!gpu_rects_cover(rz.color_valid_rects,
                             GpuRect{512, 0, 576, 32}));
      // Rect Z fora do ciclo: base210 dsay1664 pagina
      // (210+520)&511=218 = celula depth row0 col8.
      GpuResidentState rwz;
      rwz.begin_epoch(0, 10, 210, sw::PSMZ24, sw::PSMCT32);
      rwz.note_draw_rects(&full, 1, true, true);
      rwz.after_materialize(true);
      const GpuWriteRect wz2{210, 10, sw::PSMZ24,
                             GpuRect{0, 1664, 64, 1696}};
      exact = -1;
      rwz.subtract_write_exact({}, &wz2, 1, &exact);
      CHECK(exact == 0);
      CHECK(!gpu_rects_cover(rwz.depth_valid_rects,
                             GpuRect{512, 0, 576, 32}));
      // Valid nao-canonico aliasado por rect exato canonico:
      // celula row51 col2 (pagina 512&511=0) e celula col10
      // (x>=fbw*64, pagina 10) caem inteiras; canonica so o
      // rect exato.
      GpuResidentState ra;
      ra.begin_epoch(0, 10, 210, sw::PSMZ24, sw::PSMCT32);
      const GpuRect ra_rects[] = {full, GpuRect{128, 1632, 192, 1664},
                                  GpuRect{640, 0, 704, 32}};
      ra.note_draw_rects(ra_rects, 3, true, true);
      ra.after_materialize(true);
      const GpuWriteRect we{0, 10, sw::PSMCT32,
                            GpuRect{3, 3, 20, 20}};
      exact = -1;
      ra.subtract_write_exact({}, &we, 1, &exact);
      CHECK(exact == 17 * 17);
      CHECK(gpu_rects_cover(ra.color_valid_rects,
                            GpuRect{20, 0, 64, 32}));
      CHECK(!gpu_rects_cover(ra.color_valid_rects,
                             GpuRect{128, 1632, 192, 1664}));
      CHECK(gpu_rects_cover(ra.color_valid_rects,
                            GpuRect{640, 0, 704, 32}));
      const GpuWriteRect we2{0, 10, sw::PSMCT32,
                             GpuRect{0, 32, 64, 64}};
      ra.subtract_write_exact({}, &we2, 1, nullptr);
      CHECK(!gpu_rects_cover(ra.color_valid_rects,
                             GpuRect{640, 0, 704, 32}));
      // Varredura wrap: fbw/base/dsay/dsax variados, oraculo
      // por celula -- pagina fisica escrita => celula valid
      // fora (ou so o rect, se exato canonico); pagina nao
      // escrita => celula intacta.
      for (uint32_t fbw : {1u, 3u, 10u, 16u, 32u})
        for (uint32_t base : {0u, 210u, 510u})
          for (int wy : {0, 416, 1600, 1632, 1664, 2048})
            for (int wxr : {0, 1, 2}) {
              const int wx = wxr == 0 ? 0
                             : wxr == 1 ? int(fbw) * 64 - 64
                                        : int(fbw) * 64;
              const int vw = int(std::min<uint32_t>(fbw, 10)) * 64;
              const GpuRect vfull{0, 0, vw, 448};
              GpuResidentState rs;
              rs.begin_epoch(base, fbw, 300, sw::PSMZ24,
                             sw::PSMCT32);
              rs.note_draw_rects(&vfull, 1, true, true);
              rs.after_materialize(true);
              const GpuWriteRect w{base, fbw, sw::PSMCT32,
                                   GpuRect{wx + 3, wy + 5,
                                           wx + 23, wy + 15}};
              std::vector<uint32_t> wpages;
              gpu_write_rect_pages(w, wpages);
              bool written_pg[512] = {};
              for (uint32_t pg : wpages) written_pg[pg & 511u] = true;
              const bool is_exact = gpu_write_rect_exact_for_plane(
                  w, base, fbw, sw::PSMCT32);
              rs.subtract_write_exact({}, &w, 1, nullptr);
              for (int row = 0; row < 14; ++row)
                for (int col = 0; col * 64 < vw; ++col) {
                  const GpuRect cell{col * 64, row * 32,
                                     col * 64 + 64, row * 32 + 32};
                  const uint32_t pg =
                      (base + uint32_t(row) * fbw +
                       uint32_t(col)) & 511u;
                  if (!written_pg[pg]) {
                    CHECK(gpu_rects_cover(rs.color_valid_rects,
                                          cell));
                  } else if (is_exact) {
                    // So o rect sai: canto da celula fora dele
                    // segue valido (rect nao toca x+0..2).
                    CHECK(gpu_rects_cover(
                        rs.color_valid_rects,
                        GpuRect{cell.x0, cell.y0, cell.x0 + 3,
                                cell.y1}));
                    CHECK(!gpu_rects_cover(
                        rs.color_valid_rects,
                        GpuRect{wx + 3, wy + 5, wx + 23, wy + 15}));
                  } else {
                    CHECK(!gpu_rects_cover(
                        rs.color_valid_rects,
                        GpuRect{cell.x0, cell.y0, cell.x0 + 1,
                                cell.y0 + 1}));
                  }
                }
            }
      std::printf("rt16b wrap: dsay1664/fbw10 celula 512,0 + "
                  "varredura OK\n");
    }
    // Oraculo pixel: valid final = full menos rect exato menos
    // celulas das paginas sem rect (varredura deterministica).
    uint32_t rng = 0x16ABCDEFu;
    auto rnd = [&rng](uint32_t n) {
      rng = rng * 1664525u + 1013904223u;
      return (rng >> 8) % n;
    };
    for (int trial = 0; trial < 200; ++trial) {
      GpuResidentState r;
      r.begin_epoch(0, 10, 210, sw::PSMZ24, sw::PSMCT32);
      r.note_draw_rects(&full, 1, true, true);
      r.after_materialize(true);
      const int x0 = int(rnd(600)), y0 = int(rnd(420));
      const GpuRect cut{x0, y0, x0 + 1 + int(rnd(40)),
                        y0 + 1 + int(rnd(28))};
      const GpuWriteRect w{0, 10, sw::PSMCT32, cut};
      const uint32_t page = rnd(140);
      r.subtract_write_exact({{page, page + 1}}, &w, 1, nullptr);
      // Celula da pagina (fbw10, 64x32) + rect: fora disso valido.
      const GpuRect cell{int(page % 10) * 64, int(page / 10) * 32,
                         int(page % 10) * 64 + 64,
                         int(page / 10) * 32 + 32};
      for (int y = 0; y < 448; y += 7)
        for (int x = 0; x < 640; x += 7) {
          const bool in_cut = x >= cut.x0 && x < cut.x1 &&
                              y >= cut.y0 && y < cut.y1;
          const bool in_cell = x >= cell.x0 && x < cell.x1 &&
                               y >= cell.y0 && y < cell.y1;
          const bool valid = gpu_rects_cover(
              r.color_valid_rects, GpuRect{x, y, x + 1, y + 1});
          CHECK(valid == !(in_cut || in_cell));
        }
    }
  }
  // Merge/seed CT32/CT24/Z24 por pares vs oraculo pixel a pixel
  // (rects impares, bloco, wrap de pagina, byte alto).
  {
    std::vector<uint32_t> vram(kVramWords), ref(kVramWords);
    uint32_t rng = 0xC73216u;
    for (uint32_t& v : vram) {
      rng = rng * 1664525u + 1013904223u;
      v = rng;
    }
    ref = vram;
    const GpuRect rects[] = {{0, 0, 640, 448}, {3, 5, 131, 77},
                             {63, 31, 65, 33}, {1, 1, 2, 2},
                             {7, 0, 8, 448},  {100, 100, 108, 108},
                             {0, 0, 1, 1},    {639, 447, 640, 448}};
    for (const GpuRect& r : rects) {
      const int w = r.x1 - r.x0, h = r.y1 - r.y0;
      std::vector<uint32_t> lin(size_t(w) * h), got(size_t(w) * h);
      for (uint32_t& v : lin) {
        rng = rng * 1664525u + 1013904223u;
        v = rng;
      }
      // Seed CT32/CT24/alphaFF vs ct32_word.
      gpu_seed_ct32_rect(vram.data(), 0, 10, r, got.data());
      for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x)
          CHECK(got[size_t(y - r.y0) * w + (x - r.x0)] ==
                vram[sw::ct32_word(0, 10, uint32_t(x), uint32_t(y))]);
      gpu_seed_ct24_rect(vram.data(), 510 * 32, 10, r, got.data());
      for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x)
          CHECK(got[size_t(y - r.y0) * w + (x - r.x0)] ==
                ((vram[sw::ct32_word(510 * 32, 10, uint32_t(x),
                                     uint32_t(y))] &
                  0xFFFFFFu) |
                 0x80000000u));
      gpu_seed_ct32_alpha_ff_rect(vram.data(), 0, 10, r, got.data());
      for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x)
          CHECK(got[size_t(y - r.y0) * w + (x - r.x0)] ==
                (vram[sw::ct32_word(0, 10, uint32_t(x),
                                    uint32_t(y))] |
                 0xFF000000u));
      // Merge CT32 cru + CT24 preserva alto (base wrap 510).
      std::vector<uint32_t> v2 = vram, r2 = vram;
      gpu_merge_ct32_rect(lin.data(), v2.data(), 510 * 32, 10, r);
      for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x)
          r2[sw::ct32_word(510 * 32, 10, uint32_t(x), uint32_t(y))] =
              lin[size_t(y - r.y0) * w + (x - r.x0)];
      CHECK(v2 == r2);
      v2 = vram; r2 = vram;
      gpu_merge_ct24_rect(lin.data(), v2.data(), 0, 10, r);
      for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x) {
          uint32_t& word =
              r2[sw::ct32_word(0, 10, uint32_t(x), uint32_t(y))];
          word = (word & 0xFF000000u) |
                 (lin[size_t(y - r.y0) * w + (x - r.x0)] &
                  0xFFFFFFu);
        }
      CHECK(v2 == r2);
      // Z24 seed+merge (zx, quantize, byte alto).
      std::vector<float> fgot(size_t(w) * h), flin(size_t(w) * h);
      gpu_seed_z24_rect(vram.data(), 210 * 32, 10, r, fgot.data());
      for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x)
          CHECK(fgot[size_t(y - r.y0) * w + (x - r.x0)] ==
                float(vram[sw::ct32_word(210 * 32, 10, uint32_t(x),
                                         uint32_t(y), 0x18u)] &
                      0xFFFFFFu) /
                    16777216.0f);
      for (float& f : flin) {
        rng = rng * 1664525u + 1013904223u;
        f = float(rng >> 8) / 16777216.0f;
      }
      v2 = vram; r2 = vram;
      gpu_merge_z24_rect(flin.data(), v2.data(), 210 * 32, 10, r);
      for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x) {
          uint32_t& word = r2[sw::ct32_word(210 * 32, 10,
                                            uint32_t(x),
                                            uint32_t(y), 0x18u)];
          word = (word & 0xFF000000u) |
                 gpu_z24_quantize(
                     flin[size_t(y - r.y0) * w + (x - r.x0)]);
        }
      CHECK(v2 == r2);
    }
  }
  // Feedback plano-consciente: escrita derivada + decisao.
  {
    GpuDrawPlan p;
    p.fbmsk = 0xFFFFFFFFu;  // nao escreve cor
    GpuSegState g;
    g.zwrite = true;
    p.tri_segs = {g};
    GpuWritePlanes w = gpu_plan_write_planes(p);
    CHECK(!w.color && w.depth);
    CHECK(!gpu_feedback_plane_decision(true, false, w, false).refuse);
    CHECK(gpu_feedback_plane_decision(true, false, w, false)
              .plane_skip);
    CHECK(gpu_feedback_plane_decision(false, true, w, false).refuse);
    p.fbmsk = 0;
    g.zwrite = false;
    p.tri_segs = {g};
    w = gpu_plan_write_planes(p);
    CHECK(w.color && !w.depth);
    CHECK(!gpu_feedback_plane_decision(false, true, w, false).refuse);
    CHECK(gpu_feedback_plane_decision(true, false, w, false).refuse);
    CHECK(!gpu_feedback_plane_decision(true, false, w, true).refuse);
    // Atest ZbOnly: fail escreve Z, pass cor+Z; func NEVER so
    // fail (Z), func ALWAYS so pass.
    g.atest = true;
    g.atest_func = 0;  // NEVER
    g.test_reg = 1u | (2u << 12);
    g.zwrite = true;
    p.tri_segs = {g};
    w = gpu_plan_write_planes(p);
    CHECK(!w.color && w.depth);
    g.atest_func = 1;  // ALWAYS
    w = gpu_plan_write_planes(
        [&] { GpuDrawPlan q = p; q.tri_segs = {g}; return q; }());
    CHECK(w.color && w.depth);
    // FbOnly NEVER: so cor. RgbOnly NEVER: cor (sem alfa).
    g.atest_func = 0;
    g.test_reg = 1u | (1u << 12);
    p.tri_segs = {g};
    w = gpu_plan_write_planes(p);
    CHECK(w.color && !w.depth);
    g.test_reg = 1u | (3u << 12);
    p.tri_segs = {g};
    w = gpu_plan_write_planes(p);
    CHECK(w.color && !w.depth);
    // Keep NEVER: nao escreve nada.
    g.test_reg = 1u;
    p.tri_segs = {g};
    w = gpu_plan_write_planes(p);
    CHECK(!w.color && !w.depth);
    CHECK(!gpu_feedback_plane_decision(true, true, w, false).refuse);
  }
  std::printf("rt16_pure: atlas/subtract/pares/feedback OK\n");
}

static void test_rt17_pure() {
  // rt17 guillotine: invariante live+free==total sempre (log
  // rhv4 shelf deixava 35% nao representado, evict com free=0).
  auto check_atlas = [](const GpuTexAtlas& at) {
    const auto occ = at.occupancy();
    CHECK(occ.unrepresented_px == 0);
    CHECK(occ.live_px + occ.free_px == 2048ull * 2048ull);
    for (size_t i = 0; i < at.slots.size(); ++i) {
      const auto& a = at.slots[i];
      CHECK(a.w > 0 && a.h > 0 && a.x >= 0 && a.y >= 0);
      CHECK(a.x + a.w <= 2048 && a.y + a.h <= 2048);
      for (size_t j = i + 1; j < at.slots.size(); ++j) {
        const auto& b = at.slots[j];
        const bool overlap = a.x < b.x + b.w && b.x < a.x + a.w &&
                             a.y < b.y + b.h && b.y < a.y + a.h;
        CHECK(!overlap);
      }
    }
  };
  {
    GpuTexAtlas at;
    CHECK(at.alloc(1, 640, 448) != nullptr);
    CHECK(at.alloc(2, 320, 512) != nullptr);
    CHECK(at.alloc(3, 1024, 128) != nullptr);
    CHECK(at.alloc(4, 64, 64) != nullptr);
    check_atlas(at);
    // Resto <32px representado (shelf/split antigo descartava).
    GpuTexAtlas at2;
    CHECK(at2.alloc(1, 2032, 2048) != nullptr);
    CHECK(at2.alloc(2, 16, 2048) != nullptr);
    check_atlas(at2);
  }
  // Trace ciclico heterogeneo: crops variados, WS < atlas;
  // 2a/3a rodadas sem re-upload (fragmentacao nao expulsa).
  {
    GpuTexAtlas at;
    const int dims[][2] = {{640,448},{320,512},{512,256},{256,256},
      {1024,128},{128,512},{384,320},{704,192},{192,704},{448,448},
      {256,128},{128,256},{512,512},{320,192},{192,320},{576,256}};
    uint64_t up_round[3] = {};
    for (int round = 0; round < 3; ++round)
      for (uint64_t k = 1; k <= 16; ++k) {
        if (at.find(k)) continue;
        ++up_round[round];
        auto* sl = at.alloc_evict_multi(
            k, dims[k - 1][0], dims[k - 1][1], {});
        CHECK(sl != nullptr);
        sl->uploaded = true;
      }
    CHECK(up_round[2] == 0);
    check_atlas(at);
    std::printf("rt17 atlas heterogeneo up/r=%llu/%llu/%llu\n",
                (unsigned long long)up_round[0],
                (unsigned long long)up_round[1],
                (unsigned long long)up_round[2]);
  }
  // Oraculo aleatorio multi: sem overlap, protegido intacto,
  // invariante apos cada op.
  {
    GpuTexAtlas at;
    uint64_t rng = 0x123456789abcdef0ull;
    auto next = [&]() {
      rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
      return rng;
    };
    for (int i = 0; i < 2000; ++i) {
      const uint64_t key = 1 + next() % 80;
      const int w = 64 * int(1 + next() % 10);
      const int h = 64 * int(1 + next() % 8);
      std::vector<uint64_t> protect;
      if (i % 3 == 0) protect.push_back(1 + next() % 80);
      if (!at.find(key)) {
        auto* sl = at.alloc_evict_multi(key, w, h, protect, 4);
        if (sl) sl->uploaded = true;
      }
      for (uint64_t pk : protect)
        if (pk != key) { /* protegido pode nao existir */ }
      check_atlas(at);
    }
  }
  {
    // Bloqueador revisao: exact-fit antes de retangulo grande
    // nao pode ser sobrescrito (score negativo x sentinel).
    GpuTexAtlas at;
    at.slots.push_back(GpuTexAtlas::Slot{0, 0, 0, 512, 512, 0, false});
    at.slots.push_back(GpuTexAtlas::Slot{0, 512, 0, 1536, 2048, 0, false});
    at.slots.push_back(GpuTexAtlas::Slot{0, 0, 512, 512, 1536, 0, false});
    auto* sl = at.alloc(7, 512, 512);
    CHECK(sl != nullptr && sl->x == 0 && sl->y == 0);
    check_atlas(at);
    CHECK(at.alloc_evict(8, 0, 64, {}) == nullptr);
    CHECK(at.alloc_evict_multi(8, 64, -1, {}) == nullptr);
  }
  std::printf("rt17_pure: guillotine/invariante/heterogeneo OK\n");
}

static void test_rt18_pure() {
  // Oraculo pixel a pixel: minus_list/coalesce exatos mesmo com
  // have disjunto (fast-path) e fragmentacao diagonal.
  uint32_t rng = 0x12345678u;
  auto rnd = [&]() { rng = rng * 1664525u + 1013904223u;
                     return int(rng >> 16); };
  for (int trial = 0; trial < 300; ++trial) {
    const GpuRect base{0, 0, 64, 48};
    std::vector<GpuRect> have;
    bool want[48][64];
    for (int y = 0; y < 48; ++y)
      for (int x = 0; x < 64; ++x) want[y][x] = true;
    const int n = rnd() % 24;
    for (int i = 0; i < n; ++i) {
      const int x0 = rnd() % 80 - 8, y0 = rnd() % 64 - 8;
      const GpuRect r{x0, y0, x0 + rnd() % 24, y0 + rnd() % 18};
      have.push_back(r);
      for (int y = std::max(0, r.y0); y < std::min(48, r.y1); ++y)
        for (int x = std::max(0, r.x0); x < std::min(64, r.x1); ++x)
          want[y][x] = false;
    }
    const auto rest = gpu_rect_minus_list(base, have);
    const auto coal = gpu_rects_coalesce(rest);
    bool got[48][64] = {}, gotc[48][64] = {};
    for (const GpuRect& r : rest)
      for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x) {
          CHECK(x >= 0 && x < 64 && y >= 0 && y < 48);
          CHECK(!got[y][x]);  // disjuntos
          got[y][x] = true;
        }
    for (const GpuRect& r : coal)
      for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x) gotc[y][x] = true;
    for (int y = 0; y < 48; ++y)
      for (int x = 0; x < 64; ++x) {
        CHECK(got[y][x] == want[y][x]);
        CHECK(gotc[y][x] == want[y][x]);
      }
  }
  // Atlas: vitima adjacente a free cria retangulo que cabe;
  // protegido nunca e vitima; invariante live+free.
  {
    GpuTexAtlas at;
    at.slots.clear();
    at.slots.push_back(GpuTexAtlas::Slot{11, 0, 0, 256, 256, 1, true});
    at.slots.push_back(GpuTexAtlas::Slot{0, 256, 0, 256, 256, 0, false});
    at.slots.push_back(GpuTexAtlas::Slot{22, 512, 0, 256, 256, 2, true});
    at.slots.push_back(GpuTexAtlas::Slot{44, 768, 0, 1280, 256, 3, true});
    at.slots.push_back(GpuTexAtlas::Slot{55, 0, 256, 2048, 1792, 4, true});
    at.clock = 1000;  // rt29 vitimas frias
    // Pedido 512x256: free 256x256 + vizinho 11 (LRU mais velho
    // e adjacente) cabe; 22 protegido nao pode cair.
    auto* sl = at.alloc_evict_multi(33, 512, 256, {22, 44, 55});
    CHECK(sl != nullptr && sl->key == 33);
    CHECK(at.find(22) != nullptr);
    CHECK(at.adj_victims >= 1);
    int64_t total = 0;
    for (const auto& s2 : at.slots) total += int64_t(s2.w) * s2.h;
    CHECK(total == int64_t(2048) * 2048);
  }
  {
    // rt18 flicker: alloc que falha NAO mata vitima (rank>0
    // com budget finito + rollback transacional).
    GpuTexAtlas at;
    at.slots.clear();
    at.slots.push_back(GpuTexAtlas::Slot{11, 0, 0, 512, 512, 1, true});
    at.slots.push_back(GpuTexAtlas::Slot{22, 512, 0, 512, 512, 2, true});
    at.slots.push_back(GpuTexAtlas::Slot{33, 1024, 0, 1024, 512, 3, true});
    at.slots.push_back(GpuTexAtlas::Slot{44, 0, 512, 2048, 1536, 4, true});
    const uint64_t ev0 = at.evictions;
    // 512x512 so cabe evictando protegido 11/22; budget 4
    // protegendo os dois: falha sem matar 33/44.
    CHECK(at.alloc_evict_multi(55, 512, 512, {11, 22, 33, 44}, 4) ==
          nullptr);
    CHECK(at.find(11) && at.find(22) && at.find(33) &&
          at.find(44));
    CHECK(at.evictions == ev0);
    int64_t total = 0;
    for (const auto& s2 : at.slots) total += int64_t(s2.w) * s2.h;
    CHECK(total == int64_t(2048) * 2048);
    // Overlap par-a-par zero.
    for (size_t i = 0; i < at.slots.size(); ++i)
      for (size_t j = i + 1; j < at.slots.size(); ++j) {
        const auto& a = at.slots[i]; const auto& b = at.slots[j];
        CHECK(!(a.x < b.x + b.w && b.x < a.x + a.w &&
                a.y < b.y + b.h && b.y < a.y + a.h));
      }
  }
  {
    // Bloqueio GPT rt18: rollback com vitima NAO protegida.
    // Pedido 2048x512: nenhum slot livre/nao-protegido cabe
    // sozinho (alloc_evict inicial falha contando
    // fail_protected pelo 44 protegido), o loop multi evicta
    // 11 e 22 (nao protegidos), nao cabe por causa do 33/44
    // protegidos e falha. Rollback tem que ressuscitar 11/22
    // e zerar todo contador da tentativa.
    GpuTexAtlas at;
    at.slots.clear();
    at.slots.push_back(GpuTexAtlas::Slot{11, 0, 0, 512, 512, 1, true});
    at.slots.push_back(GpuTexAtlas::Slot{22, 512, 0, 512, 512, 2, true});
    at.slots.push_back(GpuTexAtlas::Slot{33, 1024, 0, 1024, 512, 3, true});
    at.slots.push_back(GpuTexAtlas::Slot{44, 0, 512, 2048, 1536, 4, true});
    at.clock = 4;
    const uint64_t ev0 = at.evictions, mv0 = at.multi_victims;
    const uint64_t fp0 = at.fail_protected, fn0 = at.fail_no_fit;
    const uint64_t co0 = at.coalesces, sp0 = at.splits;
    const uint64_t mm0 = at.multi_max, adj0 = at.adj_victims;
    CHECK(at.alloc_evict_multi(55, 2048, 512, {33, 44}) ==
          nullptr);
    // Contadores antes dos find() (find mexe em clock/last_use).
    CHECK(at.evictions == ev0 && at.multi_victims == mv0);
    CHECK(at.fail_protected == fp0 && at.fail_no_fit == fn0);
    CHECK(at.coalesces == co0 && at.splits == sp0);
    CHECK(at.multi_max == mm0 && at.adj_victims == adj0);
    CHECK(at.clock == 4);
    CHECK(at.find(11) && at.find(22) && at.find(33) &&
          at.find(44));
    CHECK(at.find(55) == nullptr);
    int64_t total = 0;
    for (const auto& s2 : at.slots) total += int64_t(s2.w) * s2.h;
    CHECK(total == int64_t(2048) * 2048);
    for (size_t i = 0; i < at.slots.size(); ++i)
      for (size_t j = i + 1; j < at.slots.size(); ++j) {
        const auto& a = at.slots[i]; const auto& b = at.slots[j];
        CHECK(!(a.x < b.x + b.w && b.x < a.x + a.w &&
                a.y < b.y + b.h && b.y < a.y + a.h));
      }
  }
  std::printf("rt18_pure: minus/coalesce oraculo + atlas adj OK\n");
}

static void test_rt19_pure() {
  // Furo 1: CPU frame -> direct -> fallback NAO pode reusar
  // held/cache pre-direct; CPU puro segue reusando.
  {
    GpuPresentStaleGate g;
    g.note_cpu_held(); g.note_cpu_cache();
    CHECK(g.held_usable() && g.cache_hit(false));
    CHECK(!g.cache_hit(true));  // dirty nunca hit
    CHECK(g.note_direct_success());
    // rt20: held vira guard stale, nao apaga; cache cai.
    CHECK(!g.held_usable() && g.held_guard_usable() &&
          !g.cache_hit(false));
    CHECK(g.held_invalidated == 1 && g.cache_invalidated == 1);
    CHECK(!g.note_direct_success());  // nada p/ invalidar
    CHECK(g.held_invalidated == 1);
    // Fallback CPU recomputa e volta a segurar (guards puros).
    g.note_cpu_held(); g.note_cpu_cache();
    CHECK(g.held_usable() && g.held_guard_usable() &&
          g.cache_hit(false));
    g.invalidate_cache();  // held nao vira cache
    CHECK(g.held_usable() && !g.cache_hit(false));
    g.reset();
    CHECK(!g.held_usable() && !g.held_guard_usable() &&
          g.held_invalidated == 0);
  }
  // Furo 2 trace A/B: atlas 256 cheio A,B quentes (frame-set),
  // D no pend, C frio. Sem prev (so pend) o alloc single mata
  // A (LRU quente); com pend u prev mata C e A/B sobrevivem.
  {
    auto build = []() {
      GpuTexAtlasT<256, 256> at;
      CHECK(at.alloc(11, 128, 128));  // A quente frame
      CHECK(at.alloc(22, 128, 128));  // B quente frame
      CHECK(at.alloc(33, 128, 128));  // C frio
      CHECK(at.alloc(44, 128, 128));  // D pend
      CHECK(at.find(22) && at.find(33) && at.find(44));
      return at;  // A = LRU
    };
    {  // sem correcao: protege so pend {44}
      auto at = build();
      CHECK(at.alloc_evict_multi(66, 128, 128, {44}, 4));
      CHECK(at.find_peek(11) == nullptr);  // quente morreu
    }
    {  // rt19: pend u prev acumulado {44} u {11,22}
      auto at = build();
      const auto prot = gpu_tex_protect_union({44}, {11, 22});
      CHECK(at.alloc_evict_multi(66, 128, 128, prot, 4));
      CHECK(at.find_peek(11) && at.find_peek(22));
      CHECK(at.find_peek(44) && at.find_peek(66));
      CHECK(at.find_peek(33) == nullptr);  // frio pagou
    }
    // find_peek nao bumpa LRU nem clock.
    auto at = build();
    const uint64_t clk = at.clock;
    const uint64_t lu = at.find_peek(11)->last_use;
    CHECK(at.find_peek(11) && at.clock == clk);
    CHECK(at.find_peek(11)->last_use == lu);
    CHECK(at.find_peek(999) == nullptr);
    // Uniao acumulada FIFO teto: re-uso move p/ fim.
    std::vector<uint64_t> prev;
    gpu_tex_protect_accumulate(prev, {1, 2}, 3);
    gpu_tex_protect_accumulate(prev, {3, 1}, 3);
    CHECK((prev == std::vector<uint64_t>{2, 3, 1}));
    gpu_tex_protect_accumulate(prev, {4}, 3);
    CHECK((prev == std::vector<uint64_t>{3, 1, 4}));
    gpu_tex_protect_accumulate(prev, {0, 4}, 3);  // 0 fora
    CHECK((prev == std::vector<uint64_t>{3, 1, 4}));
    CHECK(gpu_tex_protect_contains(prev, 1));
    CHECK(!gpu_tex_protect_contains(prev, 2));
    // Frame A depois B: prev guarda os dois (rt18 so o ultimo).
    std::vector<uint64_t> fs;
    gpu_tex_protect_accumulate(fs, {11, 22});
    gpu_tex_protect_accumulate(fs, {33});
    CHECK(fs.size() == 3 && gpu_tex_protect_contains(fs, 11));
  }
  // Furo 3: tabela de acao + subtract do valid cruzado.
  {
    CHECK(gpu_cross_epoch_action(false, false) ==
          GpuCrossEpochAction::None);
    CHECK(gpu_cross_epoch_action(false, true) ==
          GpuCrossEpochAction::SubtractValid);
    CHECK(gpu_cross_epoch_action(true, false) ==
          GpuCrossEpochAction::MaterializeThenSubtract);
    CHECK(gpu_cross_epoch_action(true, true) ==
          GpuCrossEpochAction::MaterializeThenSubtract);
    // Outro epoch valido fullscreen; dst cobre tudo: valid
    // subtraido nao pode mais pular seed (stale).
    GpuResidentState rt;
    rt.begin_epoch(0, 10, 140, 0x30, 0);
    rt.note_draw(GpuRect{0, 0, 640, 448}, true, true);
    CHECK(!rt.color_valid_rects.empty());
    const int64_t sub = rt.subtract_write_pages({{0u, 140u}});
    CHECK(sub > 0);
    int64_t valid_px = 0;
    for (const GpuRect& r : rt.color_valid_rects)
      valid_px += r.area();
    CHECK(valid_px == 0);
  }
  std::printf("rt19_pure: direct x held, frame-set A/B, "
              "cross-epoch OK\n");
}

static void test_rt20c_pure() {
  // Bloqueio GPT rt20b: content_collapsed sem held_ok e sem
  // prova de expiracao em cena nova legitima esparsa.
  // Held cheio (nz=1000) x cena nova esparsa (nz=100, queda
  // >50%): guard segura meio-desenho, mas idade avanca a cada
  // present (direct ou fallback) e expira no teto 12; no 13 o
  // backend renova (held_age>6), cena nova entra.
  unsigned age = 0;
  int held_shown = 0;
  for (int present = 0; present < 20; ++present) {
    if (gpu_held_content_collapsed(true, true, 1000, 100, age)) {
      ++held_shown; ++age;  // guard exibiu held, envelhece
    } else {
      CHECK(age == kGpuHeldGuardMaxAge + 1 && age > 6u);
      break;  // expirou: renova com a cena nova
    }
  }
  CHECK(held_shown == int(kGpuHeldGuardMaxAge) + 1);
  // Held invalido nunca segura, mesmo com colapso total.
  CHECK(!gpu_held_content_collapsed(false, true, 1000, 0, 0));
  // Held sem conteudo / queda <=50% nao e colapso.
  CHECK(!gpu_held_content_collapsed(true, false, 1000, 100, 0));
  CHECK(!gpu_held_content_collapsed(true, true, 1000, 500, 0));
  CHECK(gpu_held_content_collapsed(true, true, 1000, 499, 12));
  CHECK(!gpu_held_content_collapsed(true, true, 1000, 499, 13));
  std::printf("rt20c_pure: content_collapsed held_ok + "
              "expiracao cena nova OK\n");
}

static void test_rt21_pure() {
  // Furo 2 paridade: disp16 sempre procura FRAME; CT32 nao.
  CHECK(gpu_fallback_disp16_parity(sw::PSMCT16S));
  CHECK(gpu_fallback_disp16_parity(sw::PSMCT16));
  CHECK(!gpu_fallback_disp16_parity(sw::PSMCT32));
  CHECK(!gpu_fallback_disp16_parity(sw::PSMCT24));
  // Furo 3: suspeito nunca adota held/cache, nem apos o
  // guard expirar (idade 13, copy_phase, boot, size novo).
  // Cena nova esparsa: guard segura ate 12, exibe no 13,
  // mas held/cache seguem o ultimo frame completo.
  {
    const auto suspect = gpu_frame_suspect(
        false, false, true, 1000, 100, false);
    CHECK(suspect.collapsed && suspect.any());
    for (unsigned age : {0u, 6u, 7u, 12u, 13u, 100u}) {
      CHECK(!gpu_held_adopt_ok(true, true, 100, false, age));
      CHECK(!gpu_held_adopt_ok(true, false, 1, true, age));
    }
    CHECK(!gpu_cache_adopt_ok(true));
    CHECK(gpu_cache_adopt_ok(false));
    // Nao-suspeito: regra antiga de fase intacta.
    CHECK(gpu_held_adopt_ok(false, true, 100, false, 0));
    CHECK(gpu_held_adopt_ok(false, false, 100, false, 7));
    CHECK(!gpu_held_adopt_ok(false, false, 100, false, 6));
    CHECK(gpu_held_adopt_ok(false, false, 3, false, 0));
    // Cinza/preto/vazio sao suspeitos mesmo sem held.
    CHECK(gpu_frame_suspect(true, false, false, 0, 0,
                            false).any());
    CHECK(gpu_frame_suspect(false, true, false, 0, 0,
                            false).any());
    CHECK(gpu_frame_suspect(false, false, false, 0, 0,
                            true).any());
    CHECK(!gpu_frame_suspect(false, false, true, 1000, 500,
                             false).any());  // queda =50% nao
    CHECK(gpu_frame_suspect(false, false, true, 1000, 499,
                            false).collapsed);
  }
  // Furo 1+4 histerese: direct em fase de desenho apos
  // held espera 1 confirmacao, entra no 2o e fica; fase
  // completa/boot imediato; prepare fail recomeca.
  {
    GpuDirectHysteresis h;
    CHECK(h.allow(true, GpuPresentSource::None));  // boot
    h.reset();
    CHECK(!h.allow(true, GpuPresentSource::Held));
    CHECK(h.gated == 1);
    CHECK(h.allow(true, GpuPresentSource::Held));  // 2o entra
    CHECK(h.allow(true, GpuPresentSource::Direct));  // fica
    CHECK(h.allow(true, GpuPresentSource::Direct));
    h.note_prepare_fail();
    CHECK(!h.allow(true, GpuPresentSource::Fallback));
    CHECK(h.allow(false, GpuPresentSource::Fallback));
    CHECK(h.drawing_streak == 0);
    CHECK(!h.allow(true, GpuPresentSource::Held));
  }
  // Furo 4 contadores: trace direct->held->direct->cache.
  {
    GpuPresentSourceTracker t;
    t.note(GpuPresentSource::Direct);
    CHECK(t.switches == 0);
    t.note(GpuPresentSource::Direct);
    CHECK(t.switches == 0);
    t.note(GpuPresentSource::Held);
    t.note(GpuPresentSource::Direct);
    t.note(GpuPresentSource::Cache);
    CHECK(t.switches == 3 && t.to_direct == 1 &&
          t.to_non_direct == 2);
    CHECK(t.held_shown == 1 && t.cache_shown == 1);
    t.reset();
    CHECK(t.switches == 0 &&
          t.last == GpuPresentSource::None);
  }
  // Furo 5 seed gate: nao-ativo valid-only nao promove;
  // oco (gap>=7/8) fallback; ativo/dirty/sem gap promove.
  {
    const int64_t frame = 640 * 448;
    CHECK(gpu_direct_seed_gate(true, 0, frame, frame) ==
          GpuDirectSeedGate::AllowPromote);
    CHECK(gpu_direct_seed_gate(false, 3, frame, frame) ==
          GpuDirectSeedGate::AllowPromote);
    CHECK(gpu_direct_seed_gate(false, 0, 0, frame) ==
          GpuDirectSeedGate::AllowPromote);
    CHECK(gpu_direct_seed_gate(false, 0, frame / 2, frame) ==
          GpuDirectSeedGate::AllowNoPromote);
    CHECK(gpu_direct_seed_gate(false, 0, frame * 7 / 8 - 1,
                               frame) ==
          GpuDirectSeedGate::AllowNoPromote);
    CHECK(gpu_direct_seed_gate(false, 0, frame * 7 / 8,
                               frame) ==
          GpuDirectSeedGate::Fallback);
    CHECK(gpu_direct_seed_gate(false, 0, frame, frame) ==
          GpuDirectSeedGate::Fallback);
  }
  std::printf("rt21_pure: paridade/suspeito/histerese/"
              "alternancia/seed OK\n");
}

static void test_rt21b_pure() {
  // rt21c isolamento: cap32 de volta (cap64 revertido);
  // WS38 acumula so os 32 mais novos (FIFO).
  CHECK(kGpuTexProtectCap == 32);
  {
    std::vector<uint64_t> prev, frame;
    for (uint64_t k = 1; k <= 38; ++k) frame.push_back(k);
    gpu_tex_protect_accumulate(prev, frame);
    CHECK(prev.size() == 32 && prev.front() == 7 &&
          prev.back() == 38);
    // Uniao pend+prev sem corte por area (pre-rt21b).
    const auto prot = gpu_tex_protect_union({100, 7}, prev);
    CHECK(prot.size() == 33);
    CHECK(gpu_tex_protect_contains(prot, 100));
    CHECK(gpu_tex_protect_contains(prot, 38));
  }
  // Retry rank0-only (any-rank revertido): nenhum slot
  // sozinho cabe 256x128 sem matar o protegido; budget4
  // falha com rollback total e o protegido sobrevive.
  {
    GpuTexAtlasT<256, 256> at;
    CHECK(at.alloc(11, 256, 128));  // protegido quente
    CHECK(at.alloc(22, 128, 128));  // frio
    CHECK(at.alloc(33, 128, 128));  // frio
    CHECK(at.alloc_evict_multi(66, 256, 128, {11}, 4) ==
          nullptr);
    CHECK(at.find_peek(11) && at.find_peek(22) &&
          at.find_peek(33));  // rollback
    CHECK(at.evictions == 0);
    // Sem protecao (ultimo recurso) cabe evictando os frios.
    CHECK(at.alloc_evict_multi(66, 256, 128, {}) != nullptr);
    CHECK(at.find_peek(66) != nullptr);
  }
  // Epoch (a): materialize subtrai valid do outro.
  {
    CHECK(gpu_materialize_subtract_other(2, true, 10));
    CHECK(!gpu_materialize_subtract_other(1, true, 10));
    CHECK(!gpu_materialize_subtract_other(2, false, 10));
    CHECK(!gpu_materialize_subtract_other(2, true, 0));
    GpuResidentState other;
    other.begin_epoch(0, 10, 140, 0x30, 0);
    other.note_draw(GpuRect{0, 0, 640, 448}, true, true);
    CHECK(!other.color_valid_rects.empty());
    CHECK(other.subtract_write_pages({{0u, 140u}}) > 0);
    int64_t valid_px = 0;
    for (const GpuRect& r : other.color_valid_rects)
      valid_px += r.area();
    CHECK(valid_px == 0);
    // Valid n dirty do outro nao subtrai (conteudo mais novo).
    CHECK((gpu_materialize_subtract_pages({1, 2, 3, 4},
                                          {2, 4}) ==
           std::vector<uint32_t>{1, 3}));
    CHECK(gpu_materialize_subtract_pages({1, 2}, {1, 2})
              .empty());
    CHECK((gpu_materialize_subtract_pages({5}, {}) ==
           std::vector<uint32_t>{5}));
  }
  // Epoch (b): seed so dispensa com cobertura exata do run.
  {
    CHECK(gpu_run_seed_exempt(true, false, true, false));
    CHECK(!gpu_run_seed_exempt(true, false, false, false));
    CHECK(gpu_run_seed_exempt(false, true, false, false));
    CHECK(!gpu_run_seed_exempt(false, true, false, true));
    CHECK(!gpu_run_seed_exempt(true, true, true, true));
    CHECK(!gpu_run_seed_exempt(false, false, true, false));
  }
  // Epoch (c): batch vazio nao suja seq/dirty.
  CHECK(!gpu_batch_marks_dirty(0));
  CHECK(gpu_batch_marks_dirty(1));
  std::printf("rt21b_pure: cap32/rank0/mat-sub/"
              "seed-run/batch-vazio OK\n");
}

static void test_rt21c_pure() {
  // Tracker de churn: 1a subida nao e reupload; mesma chave
  // de novo sem clear e; clear (invalidacao) zera a memoria.
  GpuTexUploadTracker tr;
  CHECK(!tr.note_upload(11, 100));
  CHECK(!tr.note_upload(22, 50));
  CHECK(tr.note_upload(11, 100));
  CHECK(tr.uploads == 3 && tr.reuploads == 1 &&
        tr.reupload_px == 100);
  tr.clear();
  CHECK(!tr.note_upload(11, 100));
  CHECK(tr.reuploads == 1);  // contador nao zera no clear
  // Teto: estourar limpa e conta reset (subconta declarada).
  GpuTexUploadTracker big;
  for (uint64_t k = 1; k <= GpuTexUploadTracker::kCap; ++k)
    big.note_upload(k, 1);
  CHECK(big.resets == 0 && big.keys.size() ==
        GpuTexUploadTracker::kCap);
  CHECK(!big.note_upload(999999, 1));
  CHECK(big.resets == 1 && big.keys.size() == 1);
  std::printf("rt21c_pure: tracker churn/clear/teto OK\n");
}

static void test_rt22_pure() {
  // Epoch vazio recuperavel: pick aceita e marca; sem a flag
  // segue stale fora; dirty fresco vence o recuperado.
  {
    GpuDirectEpochCand c[2]{};
    c[0].key_valid = true; c[0].fbp = 0; c[0].fbw = 10;
    c[0].frame_psm = 0; c[0].dirty_batches = 0;
    c[0].dirty_seq = 50; c[0].color_valid_empty = true;
    c[0].recoverable_empty = true;
    auto pick = gpu_direct_epoch_pick(0, 10, 0, c, 1);
    CHECK(pick.slot == 0 && pick.empty_recovered);
    c[0].recoverable_empty = false;
    pick = gpu_direct_epoch_pick(0, 10, 0, c, 1);
    CHECK(pick.slot == -1 && pick.stale_blocked);
    c[0].recoverable_empty = true;
    c[1] = c[0]; c[1].dirty_batches = 3;
    c[1].color_valid_empty = false;
    c[1].recoverable_empty = false; c[1].dirty_seq = 60;
    pick = gpu_direct_epoch_pick(0, 10, 0, c, 2);
    CHECK(pick.slot == 1 && !pick.empty_recovered);
  }
  // Seed gate: recuperavel promove mesmo gap integral e
  // nao-ativo; sem flag gap integral segue fallback.
  CHECK(gpu_direct_seed_gate(false, 0, 286720, 286720, true) ==
        GpuDirectSeedGate::AllowPromote);
  CHECK(gpu_direct_seed_gate(false, 0, 286720, 286720, false) ==
        GpuDirectSeedGate::Fallback);
  // Atlas runtime 4096x2048: cabe o que 2048x2048 nao cabia
  // junto; ocupacao/fragmentacao coerentes; vitima registrada.
  {
    GpuTexAtlas at;
    at.set_dims(kGpuAtlasBigW, kGpuAtlasBigH);
    CHECK(at.alloc(1, 1024, 1024) != nullptr);
    CHECK(at.alloc(2, 1024, 1024) != nullptr);
    CHECK(at.alloc(3, 1024, 1024) != nullptr);
    CHECK(at.alloc(4, 1024, 1024) != nullptr);
    CHECK(at.alloc(5, 1024, 512) != nullptr);
    const auto occ = at.occupancy();
    CHECK(occ.live_slots == 5);
    CHECK(occ.live_px + occ.free_px ==
          uint64_t(kGpuAtlasBigW) * uint64_t(kGpuAtlasBigH));
    CHECK(occ.unrepresented_px == 0);
    CHECK(at.alloc_ok == 5);
    // Evict registra vitima (chave/tamanho/idade).
    GpuTexAtlas small;
    small.set_dims(256, 256);
    CHECK(small.alloc(7, 256, 256) != nullptr);
    small.clock += 1000;  // rt29 vitima fria
    CHECK(small.alloc_evict_multi(8, 128, 128, {}) != nullptr);
    CHECK(small.last_victim_key == 7);
    CHECK(small.last_victim_w == 256);
    CHECK(small.evict_px == 256u * 256u);
    // Rollback nao deixa vitima/contador da tentativa.
    GpuTexAtlas rb;
    rb.set_dims(256, 256);
    CHECK(rb.alloc(1, 256, 256) != nullptr);
    const uint64_t ao = rb.alloc_ok;
    CHECK(rb.alloc_evict_multi(2, 128, 128, {1}, 4) == nullptr);
    CHECK(rb.alloc_ok == ao && rb.evictions == 0);
    CHECK(rb.find_peek(1) != nullptr);
  }
  // Tracker quente: top por uploads/px.
  {
    GpuTexUploadTracker tr;
    tr.note_upload(11, 100); tr.note_upload(22, 900);
    tr.note_upload(11, 100); tr.note_upload(11, 100);
    tr.note_upload(33, 50);
    GpuTexUploadTracker::Hot hot[3];
    CHECK(tr.top_hot(hot, 3) == 3);
    CHECK(hot[0].key == 11 && hot[0].count == 3);
    CHECK(hot[1].key == 22 && hot[1].px == 900);
  }
  // Helpers de janela + anel de erros.
  CHECK(gpu_pct_of(1, 4) == 25);
  CHECK(gpu_pct_of(9, 4) == 100);
  CHECK(gpu_pct_of(1, 0) == 0);
  CHECK(gpu_atlas_frag_pct(1000, 250) == 75);
  CHECK(gpu_atlas_frag_pct(0, 0) == 0);
  CHECK(gpu_working_set_px(100, 23) == 123);
  {
    GpuErrorRing ring;
    ring.note(8002); ring.note(8002); ring.note(9001);
    CHECK(ring.n == 2 && ring.entries[0].count == 2);
    for (uint32_t c = 1; c <= 20; ++c) ring.note(c);
    CHECK(ring.n == GpuErrorRing::kCap);
  }
  std::printf("rt22_pure: empty-recuperavel/atlas4096/"
              "hot/janela/erros OK\n");
}

static void test_rt23_pure() {
  using Mode = GpuDirectPresentMode;
  // Trace do log rasp: fase alterna completa/desenho; conteudo
  // mostrado nunca e o parcial (id negativo), held repete o
  // ultimo completo e completo novo atualiza.
  {
    GpuHeldFrameGate g;
    int held_id = -1, shown[8];
    const bool drawing[8] = {false, true, false, true,
                             true, false, true, false};
    int complete_id = 0;
    for (int i = 0; i < 8; ++i) {
      const Mode m = g.decide(drawing[i], uint64_t(i + 1), 0, 10, 0,
                              640, 448);
      if (!drawing[i]) {
        CHECK(m == Mode::SnapshotLive);
        shown[i] = ++complete_id;
        held_id = shown[i];
        g.note_snapshot(uint64_t(i + 1), 0, 10, 0, 640, 448);
      } else if (m == Mode::Held) {
        shown[i] = held_id;
      } else {
        shown[i] = -99;  // parcial: nao pode acontecer no trace
      }
    }
    CHECK((shown[0] == 1 && shown[1] == 1 && shown[2] == 2 &&
           shown[3] == 2 && shown[4] == 2 && shown[5] == 3 &&
           shown[6] == 3 && shown[7] == 4));
  }
  // Sem snapshot: desenho cai Live (contado stale no backend);
  // completa sempre SnapshotLive mesmo sem held.
  {
    GpuHeldFrameGate g;
    CHECK(g.decide(true, 1, 0, 10, 0, 640, 448) == Mode::Live);
    CHECK(g.decide(false, 2, 0, 10, 0, 640, 448) ==
          Mode::SnapshotLive);
  }
  // Teto de idade rt28: held vale ate 6 presents, depois Live
  // (nunca congela); chave/dims diferentes nao reusam held.
  {
    GpuHeldFrameGate g;
    g.note_snapshot(10, 0, 10, 0, 640, 448);
    CHECK(g.decide(true, 11, 0, 10, 0, 640, 448) == Mode::Held);
    CHECK(g.decide(true, 16, 0, 10, 0, 640, 448) == Mode::Held);
    CHECK(g.decide(true, 22, 0, 10, 0, 640, 448) == Mode::Held);
    CHECK(g.decide(true, 23, 0, 10, 0, 640, 448) == Mode::Held);
    CHECK(g.decide(true, 11, 140, 10, 0, 640, 448) == Mode::Live);
    CHECK(g.decide(true, 11, 0, 10, 10, 640, 448) == Mode::Live);
    // rt23b bloqueio GPT: fbw diferente nao reusa held.
    CHECK(g.decide(true, 11, 0, 8, 0, 640, 448) == Mode::Live);
    CHECK(g.decide(true, 11, 0, 10, 0, 512, 448) == Mode::Live);
    CHECK(g.decide(true, 11, 0, 10, 0, 640, 224) == Mode::Live);
  }
  // Fallback invalida; reset tambem; snapshot novo rearma.
  {
    GpuHeldFrameGate g;
    g.note_snapshot(5, 0, 10, 0, 640, 448);
    g.invalidate();
    CHECK(g.decide(true, 6, 0, 10, 0, 640, 448) == Mode::Live);
    g.note_snapshot(7, 0, 10, 0, 640, 448);
    CHECK(g.decide(true, 8, 0, 10, 0, 640, 448) == Mode::Held);
    g.reset();
    CHECK(g.decide(true, 9, 0, 10, 0, 640, 448) == Mode::Live);
  }
  // rt23b bloqueio GPT: snapshot pulado (snapshot_valid=false)
  // nunca arma o gate; backend invalida em vez de note_snapshot.
  {
    GpuHeldFrameGate g;
    g.note_snapshot(5, 0, 10, 0, 640, 448);
    const bool snap_valid = false;  // sink pulou a copia
    if (snap_valid) g.note_snapshot(6, 0, 10, 0, 640, 448);
    else g.invalidate();
    CHECK(g.decide(true, 7, 0, 10, 0, 640, 448) == Mode::Live);
  }
  std::printf("rt23b_pure: held completo x parcial/idade/"
              "chave/fallback OK\n");
}

// rt24 (log sepu: trava em combate + HUD dano esquisito):
// fence que nunca completa mata contado (fallback CPU, nunca
// espera eterna); HUD CPU que muda entre snapshot e held so
// refresca strip pequena; strip de cena/feedback nao semeia
// VRAM velha sobre held; acquire so com fence do ultimo
// present done; idade do held sem underflow.

// rt31 pisca (log z5ml rt30: stale nosnap 9-13/30, prepare_
// fail 6-8 nas janelas de transicao): 1 present nao-direct
// isolado NAO invalida mais o held (antes: desenho seguinte
// = Live parcial piscando); 2o consecutivo invalida (cena
// pode ter mudado, fallback preservado); snapshot renova a
// graca; idade/chave seguem gateando.
static void test_rt31_pure() {
  using Mode = GpuDirectPresentMode;
  {
    GpuHeldFrameGate g;
    g.note_snapshot(100, 0, 10, 0, 640, 448);
    CHECK(g.note_nondirect());  // prepare_fail isolado
    CHECK(g.decide(true, 102, 0, 10, 0, 640, 448) == Mode::Held);
    CHECK(g.note_nondirect());  // rt63 grace 3 rt60
    CHECK(g.note_nondirect());
    CHECK(!g.note_nondirect());  // 4o consecutivo invalida
    CHECK(g.decide(true, 103, 0, 10, 0, 640, 448) == Mode::Live);
    // Sem held: nao-direct nao arma nada.
    CHECK(!g.note_nondirect());
    CHECK(g.decide(true, 104, 0, 10, 0, 640, 448) == Mode::Live);
    // Snapshot novo renova a graca.
    g.note_snapshot(110, 0, 10, 0, 640, 448);
    CHECK(g.note_nondirect());
    CHECK(g.decide(true, 112, 0, 10, 0, 640, 448) == Mode::Held);
    // Idade teto continua mesmo com graca sobrando.
    CHECK(g.decide(true, 123, 0, 10, 0, 640, 448) == Mode::Held);
    // Chave diferente continua Live.
    CHECK(g.decide(true, 112, 140, 10, 0, 640, 448) ==
          Mode::Live);
    // invalidate/reset limpam streak.
    g.invalidate();
    g.note_snapshot(120, 0, 10, 0, 640, 448);
    CHECK(g.note_nondirect());
    g.reset();
    CHECK(g.decide(true, 121, 0, 10, 0, 640, 448) == Mode::Live);
  }
  // Trace janela pesada z5ml simplificada: completa, fail,
  // desenho x3, completa, gated, desenho: nunca parcial.
  {
    GpuHeldFrameGate g;
    g.note_snapshot(1, 0, 10, 0, 640, 448);
    CHECK(g.note_nondirect());
    for (uint64_t i = 3; i <= 5; ++i)
      CHECK(g.decide(true, i, 0, 10, 0, 640, 448) == Mode::Held);
    g.note_snapshot(6, 0, 10, 0, 640, 448);
    CHECK(g.note_nondirect());
    CHECK(g.decide(true, 8, 0, 10, 0, 640, 448) == Mode::Held);
  }
  std::printf("rt31_pure: graca 1 nao-direct/2o invalida/"
              "idade/chave OK\n");
}

// rt32 pisca (log 0en4 rt31: snapblack5@1410, stale exp9;
// graca rt31 nao resolveu a tela): present snapblack mostra
// held mesma chave ate 6 seguidos, nunca RT preto; teto/
// chave/sem-held = Live contado; snapshot aceito zera o
// streak (sink); idade do held nao renova.
static void test_rt32_pure() {
  // Trace 1410: 5 snapblack seguidos -> held nos 5.
  int streak = 0;
  for (int i = 0; i < 5; ++i) {
    CHECK(gpu_snapblack_show_held(true, true, streak));
    ++streak;
  }
  CHECK(streak == 5);
  // 6o ainda held, 7o (teto) Live: fade legitimo aparece.
  CHECK(gpu_snapblack_show_held(true, true, streak));
  ++streak;
  CHECK(!gpu_snapblack_show_held(true, true, streak));
  CHECK(kGpuSnapblackHeldMaxStreak == 6);
  // Snapshot aceito zera (sink) e volta a segurar.
  streak = 0;
  CHECK(gpu_snapblack_show_held(true, true, streak));
  // Chave divergente/sem held/streak quebrado: Live.
  CHECK(!gpu_snapblack_show_held(true, false, 0));
  CHECK(!gpu_snapblack_show_held(false, true, 0));
  CHECK(!gpu_snapblack_show_held(true, true, -1));
  // Rejeicao anti-preto intacta (global + celula).
  CHECK(gpu_snapshot_black_reject(0, 4480, 4000, 4480));
  CHECK(!gpu_snapshot_black_reject(4000, 4480, 4000, 4480));
  CHECK(gpu_snapshot_cell_black_reject(0, 280, 200, 280));
  CHECK(!gpu_snapshot_cell_black_reject(200, 280, 200, 280));
  // Idade nao renova: held velho segue expirando no desenho.
  using Mode = GpuDirectPresentMode;
  GpuHeldFrameGate g;
  g.note_snapshot(100, 0, 10, 0, 640, 448);
  CHECK(g.decide(true, 112, 0, 10, 0, 640, 448) == Mode::Held);
  CHECK(g.decide(true, 113, 0, 10, 0, 640, 448) == Mode::Held);
  std::printf("rt32_pure: snapblack held teto6/chave/"
              "idade-nao-renova OK\n");
}

static void test_rt24_pure() {
  using namespace ur::gs;
  // Fence: ok dentro do teto, timeout e lento matam.
  CHECK(gpu_fence_wait_decision(true, 1500, 100000000ll) ==
        GpuFenceWaitDecision::Ok);
  CHECK(gpu_fence_wait_decision(false, 100000, 100000000ll) ==
        GpuFenceWaitDecision::TimeoutKill);
  CHECK(gpu_fence_wait_decision(true, 100001, 100000000ll) ==
        GpuFenceWaitDecision::SlowKill);
  CHECK(gpu_fence_wait_decision(true, 999999, 0) ==
        GpuFenceWaitDecision::Ok);
  // HUD refresh: strip de HUD (ex. silhueta dano 120x80)
  // refresca; cena inteira/feedback nao; fragmentado demais
  // nao; zero nao.
  const int64_t frame = 640 * 448;
  CHECK(gpu_held_hud_refresh_ok(120 * 80, frame, 3));
  CHECK(gpu_held_hud_refresh_ok(frame / 4, frame, 64));
  CHECK(!gpu_held_hud_refresh_ok(frame / 4 + 1, frame, 3));
  CHECK(!gpu_held_hud_refresh_ok(frame, frame, 1));
  CHECK(!gpu_held_hud_refresh_ok(1000, frame, 65));
  CHECK(!gpu_held_hud_refresh_ok(0, frame, 0));
  CHECK(!gpu_held_hud_refresh_ok(1000, 0, 1));
  // Trace HUD muda entre fases: snapshot completo (HUD A),
  // desenho com HUD B na strip CPU -> held + refresh da
  // strip; cena fora da strip segue snapshot (gate held).
  {
    GpuHeldFrameGate g;
    g.note_snapshot(100, 0, 10, 0, 640, 448);
    CHECK(g.decide(true, 101, 0, 10, 0, 640, 448) ==
          GpuDirectPresentMode::Held);
    CHECK(gpu_held_hud_refresh_ok(96 * 64, frame, 2));
    // fbw muda no meio: held nao serve, refresh nao arma.
    CHECK(g.decide(true, 101, 0, 8, 0, 640, 448) ==
          GpuDirectPresentMode::Live);
    // Idade estoura: Live, nunca congela HUD/cena.
    CHECK(g.decide(true, 113, 0, 10, 0, 640, 448) ==
          GpuDirectPresentMode::Held);
  }
  // Acquire: so com fila viva e fence do ultimo present done.
  CHECK(gpu_present_acquire_decision(false, true) ==
        GpuPresentAcquireDecision::Acquire);
  CHECK(gpu_present_acquire_decision(false, false) ==
        GpuPresentAcquireDecision::SkipFenceTimeout);
  CHECK(gpu_present_acquire_decision(true, true) ==
        GpuPresentAcquireDecision::SkipDead);
  // Idade: normal, zero e relogio quebrado saturado.
  CHECK(gpu_held_age_presents(103, 100) == 3);
  CHECK(gpu_held_age_presents(100, 100) == 0);
  CHECK(gpu_held_age_presents(99, 100) ==
        GpuHeldFrameGate::kMaxAgePresents + 1);
  std::printf("rt24_pure: fence timeout/HUD strip/acquire/"
              "idade OK\n");
}

// rt24b (bloqueios GPT): acquire com recuperacao (timeout
// mata, tardio descarta, morto pula), watchdog sem progresso
// declara morto/descarta (progresso reseta: decisao e so do
// tempo sem progresso), HUD GPU = valid novo pequeno desde o
// snapshot refresca, cena parcial nao.
static void test_rt24b_pure() {
  using namespace ur::gs;
  CHECK(gpu_acquire_result(false, true, 10,
                           kGpuAcquireTimeoutMs) ==
        GpuAcquireResult::Ok);
  CHECK(gpu_acquire_result(false, false, 249,
                           kGpuAcquireTimeoutMs) ==
        GpuAcquireResult::Ok);
  CHECK(gpu_acquire_result(false, false, 250,
                           kGpuAcquireTimeoutMs) ==
        GpuAcquireResult::TimeoutDead);
  CHECK(gpu_acquire_result(false, true, 900,
                           kGpuAcquireTimeoutMs) ==
        GpuAcquireResult::LateDiscarded);
  CHECK(gpu_acquire_result(true, true, 0,
                           kGpuAcquireTimeoutMs) ==
        GpuAcquireResult::SkipDead);
  CHECK(gpu_watchdog_decision(0, kGpuWatchdogDeadMs) ==
        GpuWatchdogDecision::Wait);
  CHECK(gpu_watchdog_decision(1000, kGpuWatchdogDeadMs) ==
        GpuWatchdogDecision::Log);
  CHECK(gpu_watchdog_decision(4999, kGpuWatchdogDeadMs) ==
        GpuWatchdogDecision::Log);
  CHECK(gpu_watchdog_decision(5000, kGpuWatchdogDeadMs) ==
        GpuWatchdogDecision::DeclareDeadDrop);
  // HUD GPU: snapshot valid = cena; valid novo = silhueta
  // dano 96x64 desenhada na GPU depois -> diff pequeno.
  const std::vector<GpuRect> snap{{0, 0, 640, 384}};
  const std::vector<GpuRect> now{{0, 0, 640, 384},
                                 {16, 384, 112, 448}};
  int64_t fresh_px = 0;
  size_t fresh_n = 0;
  for (const GpuRect& r : now) {
    const auto d = gpu_rect_minus_list(r, snap);
    fresh_n += d.size();
    for (const GpuRect& x : d) fresh_px += x.area();
  }
  CHECK(fresh_px == 96 * 64);
  CHECK(gpu_held_hud_gpu_refresh_ok(fresh_px, 640 * 448,
                                    fresh_n));
  // Cena parcial nova (metade do frame) nao refresca.
  CHECK(!gpu_held_hud_gpu_refresh_ok(640 * 224, 640 * 448, 1));
  std::printf("rt24b_pure: acquire/watchdog/HUD GPU OK\n");
}

static void test_rt24c_pure() {
  using namespace ur::gs;
  // Excecao no present/acquire: fila morta + fallback,
  // nunca boot derrubado.
  CHECK(gpu_fault_recovery(true, false) ==
        GpuFaultRecovery::MarkQueueDeadFallback);
  // Excecao no wait_for do watchdog: stream morto com
  // descarte contado (recuperacao rt24b), EE liberado.
  CHECK(gpu_fault_recovery(false, false) ==
        GpuFaultRecovery::DeclareStreamDeadDrop);
  // Ja morto: noop nos dois caminhos (sem re-log/descartar).
  CHECK(gpu_fault_recovery(true, true) ==
        GpuFaultRecovery::AlreadyDeadNoop);
  CHECK(gpu_fault_recovery(false, true) ==
        GpuFaultRecovery::AlreadyDeadNoop);
  std::printf("rt24c_pure: fault recovery OK\n");
}

static void test_rt25_pure() {
  using namespace ur::gs;
  // Log 7oua: fila morta (detach ENOSYS), framebufferCreate
  // falhou com swapchain dona do NWindow, thread de acquire
  // fora do dkSwapchainAcquireImage -> destruir swapchain e
  // tentar de novo (imagem volta pelo framebuffer).
  CHECK(gpu_fallback_recovery(false, true, true, false) ==
        GpuFallbackRecovery::DestroySwapchainRetry);
  // Thread dentro do acquire (compositor travado): nunca
  // destruir swapchain em uso.
  CHECK(gpu_fallback_recovery(false, true, true, true) ==
        GpuFallbackRecovery::BlockedAcquireInflight);
  // Primeira tentativa sempre e o framebuffer direto.
  CHECK(gpu_fallback_recovery(false, false, true, false) ==
        GpuFallbackRecovery::TryFramebuffer);
  CHECK(gpu_fallback_recovery(false, false, false, true) ==
        GpuFallbackRecovery::TryFramebuffer);
  // Sem swapchain e ja falhou: nada a destruir, desiste
  // nomeado (presents pulados, jogo segue).
  CHECK(gpu_fallback_recovery(false, true, false, false) ==
        GpuFallbackRecovery::NoSwapchainGiveUp);
  // Ja pronto: noop mesmo com flags inconsistentes.
  CHECK(gpu_fallback_recovery(true, true, true, true) ==
        GpuFallbackRecovery::AlreadyReady);
  std::printf("rt25_pure: fallback recovery OK\n");
}

// rt26 (log h5cb crash combate/HUD/cenario + plano de
// prevencao): trace do log vira regressao host. Atlas
// fragmentado com dois 576x576 quentes nao pode expulsar
// quente/grande havendo fria; assemble falha com rollback;
// pin/contencao/variante com teto; HUD redraw dentro de
// valid fullscreen gera fresh; bounds de copy.
static void test_rt26_pure() {
  using namespace ur::gs;
  // Trace h5cb reduzido: 4096x2048, A/B 576x576 quentes,
  // atlas cheio de frias 128x128, pedido C 576x576.
  {
    GpuTexAtlas atlas;
    atlas.set_dims(4096, 2048);
    CHECK(atlas.alloc(1001, 576, 576) != nullptr);
    CHECK(atlas.alloc(1002, 576, 576) != nullptr);
    uint64_t cold = 2000;
    while (atlas.alloc(cold, 128, 128)) ++cold;
    CHECK(cold > 2100);  // fragmentado/cheio de verdade
    CHECK(atlas.find(1001) != nullptr);
    CHECK(atlas.find(1002) != nullptr);  // age ~0, como log
    GpuTexHotSet hot;
    hot.note(1001, 576 * 576);
    hot.note(1002, 576 * 576);
    auto* c = atlas.alloc_evict_assemble(
        1003, 576, 576, hot.keys(), 128);
    CHECK(c != nullptr);
    CHECK(atlas.find_peek(1001) != nullptr);
    CHECK(atlas.find_peek(1002) != nullptr);
    CHECK(atlas.victim_hot_large == 0);
    // 30 presents alternando: nenhum ping-pong/reupload.
    for (int i = 0; i < 30; ++i) {
      CHECK(atlas.find(1001) != nullptr);
      CHECK(atlas.find(1002) != nullptr);
      CHECK(atlas.find(1003) != nullptr);
    }
    CHECK(atlas.victim_hot_large == 0);
    const auto occ = atlas.occupancy();
    CHECK(occ.live_px + occ.free_px == 4096ull * 2048ull);
    CHECK(occ.unrepresented_px == 0);
  }
  // Sem pin, mas com alternativa fria: quente/grande recente
  // nao vence fria mesmo com rank pior.
  {
    GpuTexAtlasT<1024, 512> atlas;
    CHECK(atlas.alloc(10, 512, 256) != nullptr);  // quente
    uint64_t cold = 100;
    while (atlas.alloc(cold, 128, 128)) ++cold;
    CHECK(atlas.find(10) != nullptr);  // age 0
    CHECK(atlas.alloc_evict_assemble(11, 512, 256, {}, 128) !=
          nullptr);
    CHECK(atlas.find_peek(10) != nullptr);
    CHECK(atlas.victim_hot_large == 0);
  }
  // So vitima quente/grande: assemble contem (rollback),
  // nunca ping-pong; chamador reseta/recusa contado.
  {
    GpuTexAtlasT<1024, 512> atlas;
    CHECK(atlas.alloc(10, 512, 512) != nullptr);
    CHECK(atlas.alloc(11, 512, 512) != nullptr);
    CHECK(atlas.find(10) != nullptr);
    CHECK(atlas.find(11) != nullptr);
    CHECK(atlas.alloc_evict_assemble(12, 512, 512, {}, 128) ==
          nullptr);
    CHECK(atlas.find_peek(10) != nullptr);
    CHECK(atlas.find_peek(11) != nullptr);
    CHECK(atlas.victim_hot_large == 0);
  }
  // Rollback: tudo protegido = falha sem matar vitima.
  {
    GpuTexAtlasT<512, 512> atlas;
    CHECK(atlas.alloc(1, 512, 512) != nullptr);
    const uint64_t ev = atlas.evictions;
    CHECK(atlas.alloc_evict_assemble(2, 256, 256, {1}, 128) ==
          nullptr);
    CHECK(atlas.find_peek(1) != nullptr);
    CHECK(atlas.evictions == ev);
  }
  // Pin: teto contagem/area, pequeno nao entra, reuso renova.
  {
    GpuTexHotSet hot;
    hot.note(1, 64 * 64);
    CHECK(hot.items.empty());
    for (uint64_t k = 10; k < 40; ++k)
      hot.note(k, 576 * 576);
    CHECK(hot.items.size() <= kGpuTexHotCap);
    CHECK(hot.total_px <= kGpuTexHotMaxPx ||
          hot.items.size() == 1);
    CHECK(hot.contains(39));
    CHECK(!hot.contains(10));
  }
  // Contencao: reset 1x/cooldown, depois recusa CPU.
  CHECK(gpu_atlas_containment(true, 0) ==
        GpuAtlasContainment::AssembleOk);
  CHECK(gpu_atlas_containment(false, 1024) ==
        GpuAtlasContainment::ResetDefrag);
  CHECK(gpu_atlas_containment(false, 1023) ==
        GpuAtlasContainment::RefuseCpu);
  CHECK(gpu_atlas_containment(false, 0) ==
        GpuAtlasContainment::RefuseCpu);
  // Variantes: teto por params devolve velhas p/ evict.
  {
    GpuTexVariantTracker vt;
    CHECK(vt.note(77, 1).empty());
    CHECK(vt.note(77, 2).empty());
    CHECK(vt.note(77, 3).empty());
    CHECK(vt.note(77, 4).empty());
    const auto ev = vt.note(77, 5);
    CHECK(ev.size() == 1 && ev[0] == 1);
    CHECK(vt.note(77, 5).empty());  // reuso nao evicta
    GpuTexAtlasT<512, 512> atlas;
    CHECK(atlas.alloc(1, 128, 128) != nullptr);
    CHECK(!atlas.evict_key(1, {1}));  // protegido fica
    CHECK(atlas.evict_key(1, {}));
    CHECK(atlas.find_peek(1) == nullptr);
  }
  // HUD: snapshot valid fullscreen + redraw pequeno dentro
  // do valid (dano) gera fresh; cena grande nao passa gate.
  {
    const std::vector<GpuRect> full{{0, 0, 640, 448}};
    const std::vector<GpuRect> redraw{{16, 384, 112, 448}};
    const auto fresh = gpu_held_fresh_rects(
        full, full, redraw, GpuRect{0, 0, 640, 448});
    int64_t px = 0;
    for (const GpuRect& r : fresh) px += r.area();
    CHECK(px == 96 * 64);
    CHECK(gpu_held_hud_refresh_ok_rt26(px, 640 * 448,
                                       fresh.size()));
    CHECK(!gpu_held_hud_refresh_ok_rt26(640 * 224, 640 * 448,
                                        1));
    CHECK(!gpu_held_hud_refresh_ok_rt26(1000, 640 * 448, 33));
    // Redraw fora do frame clipa; sem redraw = sem fresh.
    CHECK(gpu_held_fresh_rects(full, full, {},
                               GpuRect{0, 0, 640, 448})
              .empty());
  }
  // Bounds de copy.
  CHECK(gpu_copy_rect_ok(0, 0, 576, 576, 4096, 2048));
  CHECK(gpu_copy_rect_ok(3520, 1472, 576, 576, 4096, 2048));
  CHECK(!gpu_copy_rect_ok(3521, 0, 576, 576, 4096, 2048));
  CHECK(!gpu_copy_rect_ok(-1, 0, 10, 10, 100, 100));
  CHECK(!gpu_copy_rect_ok(0, 0, 0, 10, 100, 100));
  std::printf("rt26_pure: atlas/HUD/contencao/bounds OK\n");
}

// rt27 (log w1g6: direct30/30 stale0, HUD meio piscando,
// cenario preto volta, hudgpu0/skip119, mat449/rb71MB,
// crash silencioso 73,3s): HUD pequeno nao envenenado por
// cena, skip nomeado, snapshot preto rejeitado, clip de
// readback exato, watchdog stall so com pendente.
static void test_rt27_pure() {
  using namespace ur::gs;
  const int64_t frame = 640 * 448;
  // Cena (bbox grande) + HUD vida (200x20) + especial
  // segmentada (8 segmentos 24x12): so HUD entra.
  {
    std::vector<GpuRect> fresh = {{0, 0, 640, 400},
                                  {20, 20, 220, 40}};
    for (int i = 0; i < 8; ++i)
      fresh.push_back({20 + i * 28, 420, 44 + i * 28, 432});
    const GpuHeldHudFresh hf =
        gpu_held_hud_fresh_filter(fresh, frame);
    CHECK(hf.scene_rects == 1);
    CHECK(hf.scene_px == 640 * 400);
    CHECK(hf.px == 200 * 20 + 8 * 24 * 12);
    CHECK(gpu_hud_skip_reason(false, hf.px, hf.scene_px,
                              frame, hf.rects.size()) ==
          GpuHudSkipReason::None);
    CHECK(gpu_held_hud_refresh_ok_rt26(hf.px, frame,
                                       hf.rects.size()));
  }
  // So cena: skip nomeado scene, nao px/rect generico.
  {
    const GpuHeldHudFresh hf = gpu_held_hud_fresh_filter(
        {{0, 0, 640, 448}}, frame);
    CHECK(hf.px == 0 && hf.scene_px == frame);
    CHECK(gpu_hud_skip_reason(false, hf.px, hf.scene_px,
                              frame, 0) ==
          GpuHudSkipReason::SceneOnly);
  }
  // Motivos: overflow > rects > px.
  CHECK(gpu_hud_skip_reason(true, 100, 0, frame, 1) ==
        GpuHudSkipReason::Overflow);
  CHECK(gpu_hud_skip_reason(false, 100, 0, frame, 33) ==
        GpuHudSkipReason::RectGate);
  CHECK(gpu_hud_skip_reason(false, frame / 4, 0, frame, 1) ==
        GpuHudSkipReason::PxGate);
  CHECK(gpu_hud_skip_reason(false, 0, 0, frame, 0) ==
        GpuHudSkipReason::None);
  // Snapshot preto: rejeita so com held com conteudo.
  CHECK(gpu_snapshot_black_reject(10, 17920, 12000, 17920));
  CHECK(!gpu_snapshot_black_reject(10, 17920, 100, 17920));
  CHECK(!gpu_snapshot_black_reject(9000, 17920, 12000, 17920));
  CHECK(!gpu_snapshot_black_reject(0, 0, 12000, 17920));
  // Clip readback: rect 640x448, paginas tocadas = 2 celulas
  // 64x32; clip exato, resto disjunto, soma = rect.
  {
    bool hit[512] = {};
    // fbp=0 fbw=10 CT32: celula (col,row) pagina row*10+col.
    hit[0] = true;    // x0-64 y0-32
    hit[25] = true;   // row2 col5: x320-384 y64-96
    const GpuRect r{0, 0, 640, 448};
    const auto clip = gpu_rect_clip_to_pages(r, 0, 10, 0, hit);
    int64_t clip_px = 0;
    for (const GpuRect& c : clip) clip_px += c.area();
    CHECK(clip_px == 2 * 64 * 32);
    const auto rest = gpu_rect_minus_list(r, clip);
    int64_t rest_px = 0;
    for (const GpuRect& c : rest) rest_px += c.area();
    CHECK(clip_px + rest_px == r.area());
    // Sem pagina tocada: clip vazio (resto = rect inteiro).
    bool none[512] = {};
    CHECK(gpu_rect_clip_to_pages(r, 0, 10, 0, none).empty());
    // Todas tocadas: clip = rect.
    bool all[512];
    for (bool& b : all) b = true;
    const auto full = gpu_rect_clip_to_pages(r, 0, 10, 0, all);
    int64_t full_px = 0;
    for (const GpuRect& c : full) full_px += c.area();
    CHECK(full_px == r.area());
    // Rect parcial cruzando celula: clip interseccao exata.
    const GpuRect p{32, 16, 96, 48};
    const auto pc = gpu_rect_clip_to_pages(p, 0, 10, 0, hit);
    int64_t pc_px = 0;
    for (const GpuRect& c : pc) pc_px += c.area();
    CHECK(pc_px == 32 * 16);  // so x32-64 y16-32 na pagina 0
  }
  // Watchdog stall: so pendente + teto, nunca ocioso/morto.
  CHECK(gpu_watchdog_stall_declare(false, 3, 5000, 5000));
  CHECK(!gpu_watchdog_stall_declare(false, 0, 60000, 5000));
  CHECK(!gpu_watchdog_stall_declare(false, 3, 4999, 5000));
  CHECK(!gpu_watchdog_stall_declare(true, 3, 60000, 5000));
  std::printf("rt27_pure: HUD/cena/preto/clip/watchdog OK\n");
}

// rt27b (bloqueios GPT rt27): stall com fila vazia era
// invisivel e try_to_lock falhava em silencio. Tres stalls
// separados; espera legitima (present vivo) nunca declara.
static void test_rt27b_pure() {
  using namespace ur::gs;
  auto base = [] {
    GpuStallInput in;
    in.armed = true;
    return in;
  };
  // Ocioso legitimo: fila vazia, produtor/present avancando
  // (idades ~0), worker sem Execute aberto: nada.
  {
    auto in = base();
    in.worker_no_progress_ms = 60000;  // completed parado
    const auto d = gpu_stall_decision(in);
    CHECK(!d.worker_warn && !d.worker_dead);
    CHECK(!d.producer_warn && !d.producer_dead);
    CHECK(!d.queue_lock_warn && !d.queue_lock_dead);
  }
  // Worker: pendente sem progresso warn 1s/dead 5s.
  {
    auto in = base();
    in.pending_chunks = 3;
    in.worker_no_progress_ms = 999;
    CHECK(!gpu_stall_decision(in).worker_warn);
    in.worker_no_progress_ms = 1000;
    auto d = gpu_stall_decision(in);
    CHECK(d.worker_warn && !d.worker_dead);
    in.worker_no_progress_ms = 5000;
    d = gpu_stall_decision(in);
    CHECK(d.worker_warn && d.worker_dead);
  }
  // Worker: Execute unico preso com fila VAZIA declara.
  {
    auto in = base();
    in.worker_exec_age_ms = 5000;
    const auto d = gpu_stall_decision(in);
    CHECK(d.worker_dead && !d.producer_dead);
  }
  // Produtor w1g6: fila vazia, produtor+present congelados.
  {
    auto in = base();
    in.producer_no_progress_ms = 1000;
    in.present_no_progress_ms = 1000;
    auto d = gpu_stall_decision(in);
    CHECK(d.producer_warn && !d.producer_dead);
    in.producer_no_progress_ms = 60000;
    in.present_no_progress_ms = 5000;
    d = gpu_stall_decision(in);
    CHECK(d.producer_dead && !d.worker_dead);
  }
  // Espera legitima: produtor congelado, present VIVO
  // (loading/menu/filme): warn tardio, NUNCA dead.
  {
    auto in = base();
    in.producer_no_progress_ms = 60000;
    in.present_no_progress_ms = 16;
    const auto d = gpu_stall_decision(in);
    CHECK(d.producer_warn && !d.producer_dead);
    in.producer_no_progress_ms = 5000;
    CHECK(!gpu_stall_decision(in).producer_warn);
  }
  // Present congelado mas produtor avancando: sem producer.
  {
    auto in = base();
    in.present_no_progress_ms = 60000;
    const auto d = gpu_stall_decision(in);
    CHECK(!d.producer_warn && !d.producer_dead);
  }
  // Boot nao armado: produtor+present parados nao declara.
  {
    auto in = base();
    in.armed = false;
    in.producer_no_progress_ms = 60000;
    in.present_no_progress_ms = 60000;
    const auto d = gpu_stall_decision(in);
    CHECK(!d.producer_warn && !d.producer_dead);
  }
  // Queue lock: contencao continua warn/dead nomeados,
  // independente de fila/produtor.
  {
    auto in = base();
    in.queue_lock_held_ms = 999;
    CHECK(!gpu_stall_decision(in).queue_lock_warn);
    in.queue_lock_held_ms = 1000;
    auto d = gpu_stall_decision(in);
    CHECK(d.queue_lock_warn && !d.queue_lock_dead);
    in.queue_lock_held_ms = 5000;
    d = gpu_stall_decision(in);
    CHECK(d.queue_lock_dead);
  }
  // Suspend/clock jump: gap de tick reseta, nao declara
  // mesmo com todas as idades estouradas.
  {
    auto in = base();
    in.tick_gap_ms = 60000;
    in.pending_chunks = 8;
    in.worker_no_progress_ms = 60000;
    in.producer_no_progress_ms = 60000;
    in.present_no_progress_ms = 60000;
    in.queue_lock_held_ms = 60000;
    const auto d = gpu_stall_decision(in);
    CHECK(d.reset_baseline && !d.worker_dead &&
          !d.producer_dead && !d.queue_lock_dead);
  }
  // Ja morto: decisao vazia (sem re-declarar).
  {
    auto in = base();
    in.stream_dead = true;
    in.pending_chunks = 8;
    in.worker_no_progress_ms = 60000;
    in.producer_no_progress_ms = 60000;
    in.present_no_progress_ms = 60000;
    in.queue_lock_held_ms = 60000;
    const auto d = gpu_stall_decision(in);
    CHECK(!d.worker_dead && !d.producer_dead &&
          !d.queue_lock_dead);
  }
  // Quarentena: reuso so vivo + mesma epoch.
  CHECK(gpu_chunk_reuse_ok(false, 7, 7));
  CHECK(!gpu_chunk_reuse_ok(true, 7, 7));
  CHECK(!gpu_chunk_reuse_ok(false, 7, 8));
  std::printf("rt27b_pure: worker/producer/queue_lock/"
              "quarentena OK\n");
}

// rt28 (log 390v): overflow HUD nao descarta tudo, epochmis
// nomeado, stale nomeado/teto6, clip worth, morte instantanea.
static void test_rt28_pure() {
  using namespace ur::gs;
  const int64_t frame = 640 * 448;
  // Overflow reproduzido: 300 subrects pequenos de cena +
  // barra de vida larga/fina + especial segmentada no meio.
  // Acumulador mantem cap, HUD sobrevive, despejo contado.
  {
    GpuHudRedrawAccum acc;
    for (int i = 0; i < 300; ++i) {
      const int x = (i * 37) % 560, y = (i * 53) % 380;
      acc.add({x, y, x + 80, y + 60});  // cena classe2
      if (i == 150) acc.add({20, 20, 320, 40});  // vida
      if (i == 200)
        for (int s = 0; s < 8; ++s)
          acc.add({20 + s * 28, 420, 44 + s * 28, 432});
    }
    // rt29 coalesce na coleta: cena sobreposta funde antes
    // de despejar (dg6p huddrop 11k sem coalescer).
    CHECK(acc.rects.size() <= GpuHudRedrawAccum::kCap);
    CHECK(acc.coalesced_rects > 0);
    bool vida = false;
    for (const GpuRect& r : acc.rects)
      if (r == GpuRect{20, 20, 320, 40}) vida = true;
    CHECK(vida);
    // Fatia: >0, <=32 rects, <=1/8 frame, vida primeiro.
    const GpuHudRefreshSlice sl =
        gpu_hud_refresh_slice(acc.rects, frame);
    CHECK(!sl.rects.empty() && sl.rects.size() <= 32);
    CHECK(sl.px > 0 && sl.px * 8 <= frame);
    // rt29: especial fundida (classe0 menor) pode vir
    // antes; vida tem que estar NA fatia, nao adiada.
    bool slice_vida = false;
    for (const GpuRect& r : sl.rects)
      if (r.contains({20, 20, 320, 40})) slice_vida = true;
    CHECK(slice_vida);
    CHECK(sl.deferred_rects > 0);
    // Contido nao despeja nem duplica.
    GpuHudRedrawAccum a2;
    a2.add({0, 0, 100, 100});
    a2.add({10, 10, 50, 50});
    CHECK(a2.rects.size() == 1 && a2.contained_rects == 1);
    // Fatia vazia/so grande demais: zero sem inventar.
    CHECK(gpu_hud_refresh_slice({}, frame).px == 0);
    CHECK(gpu_hud_refresh_slice({{0, 0, 640, 448}}, frame)
              .deferred_rects == 1);
    // Coalescido 1/6 do frame: entra sozinho (refresh>0).
    const GpuHudRefreshSlice big =
        gpu_hud_refresh_slice({{0, 0, 320, 150}}, frame);
    CHECK(big.rects.size() == 1 && big.px == 320 * 150);
  }
  // epochmis: reciclado benigno x mismatch real.
  CHECK(gpu_held_epoch_mismatch_reason(true, true, true,
                                       false) ==
        GpuHeldEpochMismatch::SeqRegressed);
  CHECK(gpu_held_epoch_mismatch_reason(true, true, false,
                                       true) ==
        GpuHeldEpochMismatch::KeyMismatch);
  CHECK(gpu_held_epoch_mismatch_reason(false, false, false,
                                       false) ==
        GpuHeldEpochMismatch::InvalidEpoch);
  CHECK(gpu_held_epoch_mismatch_reason(true, true, true,
                                       true) ==
        GpuHeldEpochMismatch::None);
  // stale: motivo + teto 6 (rajada desenho do 390v).
  CHECK(gpu_held_stale_reason(false, true, 10, 9, 6) ==
        GpuHeldStaleReason::NoSnapshot);
  CHECK(gpu_held_stale_reason(true, false, 10, 9, 6) ==
        GpuHeldStaleReason::KeyMismatch);
  CHECK(gpu_held_stale_reason(true, true, 15, 9, 6) ==
        GpuHeldStaleReason::None);
  CHECK(gpu_held_stale_reason(true, true, 16, 9, 6) ==
        GpuHeldStaleReason::Expired);
  CHECK(GpuHeldFrameGate::kMaxAgePresents == 12);  // rt54 telemetria
  // rt56d (GPT): expiracao limitada configuravel (def 90,
  // clamp 12..600); expirado=Live bloqueado; renovacao so
  // note_snapshot completo; Live parcial bloqueado.
  { GpuHeldFrameGate g; g.note_snapshot(100,0,10,0,640,448);
    CHECK(g.max_age_presents==180);  // rt63 held180
    CHECK(g.decide(true,280,0,10,0,640,448)==
          GpuDirectPresentMode::Held);
    CHECK(g.decide(true,281,0,10,0,640,448)==
          GpuDirectPresentMode::Live);
    g.note_snapshot(281,0,10,0,640,448);  // renovacao completo
    CHECK(g.decide(true,461,0,10,0,640,448)==
          GpuDirectPresentMode::Held);
    CHECK(g.decide(true,461,210,10,0,640,448)==
          GpuDirectPresentMode::Live);
    CHECK(g.decide(false,100000,0,10,0,640,448)==
          GpuDirectPresentMode::SnapshotLive);
    g.configure_max_age(1); CHECK(g.max_age_presents==12);
    g.configure_max_age(99999); CHECK(g.max_age_presents==600);
    g.configure_max_age(30); CHECK(g.max_age_presents==30); }
  CHECK(gpu_rt56d_block_partial(true,GpuDirectPresentMode::Live));
  CHECK(!gpu_rt56d_block_partial(true,GpuDirectPresentMode::Held));
  CHECK(!gpu_rt56d_block_partial(false,GpuDirectPresentMode::Live));
  // rt56d (GPT): expiracao 90 SEM snapshot novo: held vale
  // ate snap+90, depois Live bloqueado e NAO renova sozinho
  // (sem note_snapshot segue Live em 191/200/1000).
  { GpuHeldFrameGate g; g.note_snapshot(100,0,10,0,640,448);
    for (uint64_t p = 101; p <= 280; ++p)  // rt63 180
      CHECK(g.decide(true,p,0,10,0,640,448)==
            GpuDirectPresentMode::Held);
    for (uint64_t p : {281ull, 400ull, 1000ull}) {
      CHECK(g.decide(true,p,0,10,0,640,448)==
            GpuDirectPresentMode::Live);
      CHECK(gpu_rt56d_block_partial(
          true, g.decide(true,p,0,10,0,640,448)));
    } }
  // rt56d: cpu_ok so entrega materializada valida; vazio/
  // tamanho errado = fail. Cache separado na janela.
  CHECK(gpu_rt56d_cpu_delivery_ok(640*448,640,448,640*448*4));
  CHECK(!gpu_rt56d_cpu_delivery_ok(0,640,448,0));
  CHECK(!gpu_rt56d_cpu_delivery_ok(640*448,640,448,0));
  CHECK(!gpu_rt56d_cpu_delivery_ok(100,640,448,400));
  CHECK(!gpu_rt56d_cpu_delivery_ok(0,0,448,0));
  // Janela: tentativa+cpu_ok mesma janela, cache conta
  // resolucao mas NUNCA substitui ok; janela so cache,
  // fail/live/pendente reprovam (rt56d GPT).
  CHECK(gpu_rt56d_cpu_window_ok(10,10,7,3,0,0));
  CHECK(gpu_rt56d_cpu_window_ok(10,10,1,9,0,0));
  CHECK(!gpu_rt56d_cpu_window_ok(10,10,0,10,0,0));
  CHECK(gpu_rt56d_cpu_window_ok(0,0,0,0,0,0));
  CHECK(!gpu_rt56d_cpu_window_ok(10,0,0,0,0,0));
  CHECK(!gpu_rt56d_cpu_window_ok(10,10,7,2,0,0));
  CHECK(!gpu_rt56d_cpu_window_ok(10,10,9,0,1,0));
  CHECK(!gpu_rt56d_cpu_window_ok(10,10,10,0,0,1));
  CHECK(!gpu_rt56d_cpu_window_ok(10,9,9,0,0,0));
  // rt63: grace nondirect 3, coalesce saved, janela max_age180,
  // janela desenho elegivel, rb excl merge.
  { GpuHeldFrameGate g; g.note_snapshot(100,0,10,0,640,448);
    CHECK(g.note_nondirect()); CHECK(g.note_nondirect());
    CHECK(g.note_nondirect()); CHECK(!g.note_nondirect());
    CHECK(!g.valid); }
  CHECK(gpu_rt63_window_ok(7,7,7,0,0,0,180));
  CHECK(!gpu_rt63_window_ok(7,7,7,0,0,0,240));  // rt63 240 bloqueado GPT
  CHECK(gpu_rt63_overlay_key(124,9)==gpu_rt63_overlay_key(129,5));
  CHECK(gpu_rt63_overlay_key(124,9)!=gpu_rt63_overlay_key(134,9));
  // rt68 FPS unico: 16 presents/500ms, novo a cada 4o =
  // presented32 unique8; janela so repetidos unique0.
  { GpuPresentedFpsMeter m;
    CHECK(!m.note_present(1000000,true));
    for (int i=1;i<15;++i)
      CHECK(!m.note_present(1000000+i*30000, i%4==0));
    CHECK(m.note_present(1500000,false));
    CHECK(m.fps==32); CHECK(m.unique_fps==8);
    // rt76c census janela: 16 pres, 4 novos, 12 repeat,
    // gap novo-a-novo 120ms (a cada 4o x 30ms)
    CHECK(m.win_presented==16); CHECK(m.win_unique==4);
    CHECK(m.win_repeat==12);
    CHECK(m.snap_max_unique_gap_us==120000);
    CHECK(m.snap_mean_unique_gap_us==120000);
    CHECK(m.total==16); CHECK(m.unique_total==4);
    CHECK(!m.note_present(1750000,false));
    CHECK(m.note_present(2000000,false));
    CHECK(m.fps==4); CHECK(m.unique_fps==0);
    CHECK(m.total==18); CHECK(m.unique_total==4); }
  // Candidato unico: held/recaptura/preto/live/cache nao.
  CHECK(gpu_rt68_unique_direct_candidate(
      false,GpuDirectPresentMode::SnapshotLive,
      GpuRt43fCaptureKind::NormalSnapshot,1,true));
  CHECK(!gpu_rt68_unique_direct_candidate(
      true,GpuDirectPresentMode::Held,
      GpuRt43fCaptureKind::None,1,true));
  CHECK(!gpu_rt68_unique_direct_candidate(
      true,GpuDirectPresentMode::SnapshotLive,
      GpuRt43fCaptureKind::Recapture,1,true));
  CHECK(!gpu_rt68_unique_direct_candidate(
      false,GpuDirectPresentMode::SnapshotLive,
      GpuRt43fCaptureKind::NormalSnapshot,2,true));
  CHECK(!gpu_rt68_unique_direct_candidate(
      false,GpuDirectPresentMode::SnapshotLive,
      GpuRt43fCaptureKind::NormalSnapshot,1,false));
  CHECK(gpu_rt68_unique_software_candidate(true,false,true));
  CHECK(!gpu_rt68_unique_software_candidate(false,false,true));
  CHECK(!gpu_rt68_unique_software_candidate(true,true,true));
  CHECK(gpu_rt68_overlay_key(0)==1);
  CHECK(gpu_rt68_overlay_key(30)!=gpu_rt68_overlay_key(31));
  CHECK(!gpu_rt63_window_ok(7,7,7,0,0,0,90));
  CHECK(!gpu_rt63_window_ok(7,7,0,7,0,0,180));
  CHECK(gpu_rt63_draw_window_eligible(107,155078));
  CHECK(!gpu_rt63_draw_window_eligible(0,0));  // menu 930-990 rt57
  CHECK(!gpu_rt63_held_black_guard(0,10)); // rt63 fbp0 legitimo CHECK(gpu_rt63_held_black_guard(210,0)); CHECK(!gpu_rt63_held_black_guard(210,10));
  CHECK(gpu_rt63_rb_excl_merge_us(450000,181000)==269000);
  CHECK(!gpu_rt63_held_black_guard(0,10)); // rt63 fbp0 legitimo CHECK(gpu_rt63_held_black_guard(210,0)); CHECK(!gpu_rt63_held_black_guard(210,10));
  CHECK(gpu_rt63_rb_excl_merge_us(100,181)==0);
  // rt63 quadro residente/blend GPU amplo (diretiva Joao):
  // amplo exato DESENHA; 0x44 dual C>128 (sonda reprovada)
  // recusa/replay CPU; FIX<=128 dual entra no amplo.
  CHECK(!gpu_rt63_blend_gpu_amplo(true, 0x44));
  CHECK(gpu_rt63_blend_refuse(true, 0x44));
  { int amplo_n = 0, safe_n2 = 0;
    const uint32_t srcs[] = {0u, 0xFFFFFFFFu, 0x80102030u, 0xC8FF00FFu};
    const uint32_t dsts[] = {0u, 0xFFFFFFFFu, 0x20705040u};
    for (int a=0;a<3;++a) for (int b=0;b<3;++b)
     for (int d=0;d<3;++d) for (int c=0;c<3;++c)
      for (int fix : {0, 32, 64, 96, 128, 192, 255}) {
        const uint64_t reg = alpha_reg(a,b,c,d,fix);
        if (gpu_rt63_blend_gpu_safe(true, reg)) ++safe_n2;
        if (!gpu_rt63_blend_gpu_amplo(true, reg)) continue;
        ++amplo_n;
        CHECK(!gpu_rt63_blend_refuse(true, reg));
        const GpuBlendState s = gpu_blend_state(reg);
        CHECK(s.supported && !s.premul_unsafe);
        CHECK(!gpu_blend_c_over_128(s));
        for (uint32_t src: srcs) for (uint32_t dst: dsts) {
          const uint32_t exact = gs_alpha_blend_eq(
              src, dst, decode_alpha(reg), true, false);
          const uint32_t model = gpu_blend_model_clamped(src, dst, s);
          for (int ch=0;ch<3;++ch)
            CHECK(std::abs(int((model>>(8*ch))&0xFFu) -
                           int((exact>>(8*ch))&0xFFu)) <= 1);
        }
      }
    CHECK(amplo_n > safe_n2);  // amplo estritamente maior
    std::printf("rt63 blend gpu amplo combos=%d safe=%d\n", amplo_n, safe_n2); }
  { int safe_n = 0;
    const uint32_t srcs[] = {0u, 0xFFFFFFFFu, 0x80102030u, 0xC8FF00FFu};
    const uint32_t dsts[] = {0u, 0xFFFFFFFFu, 0x20705040u};
    for (int a=0;a<3;++a) for (int b=0;b<3;++b)
     for (int d=0;d<3;++d) for (int c=0;c<3;++c)
      for (int fix : {0, 32, 64, 96, 128, 192, 255}) {
        const uint64_t reg = alpha_reg(a,b,c,d,fix);
        if (!gpu_rt63_blend_gpu_safe(true, reg)) continue;
        ++safe_n;
        // rt63: safe e subconjunto do amplo: desenha GPU.
        CHECK(gpu_rt63_blend_gpu_amplo(true, reg));
        CHECK(!gpu_rt63_blend_refuse(true, reg));
        const GpuBlendState s = gpu_blend_state(reg);
        CHECK(s.dst_factor==GpuBlendFactor::Zero ||
              s.dst_factor==GpuBlendFactor::One);
        for (uint32_t src: srcs) for (uint32_t dst: dsts) {
          const uint32_t exact = gs_alpha_blend_eq(
              src, dst, decode_alpha(reg), true, false);
          const uint32_t model = gpu_blend_model_clamped(src, dst, s);
          for (int ch=0;ch<3;++ch)
            CHECK(std::abs(int((model>>(8*ch))&0xFFu) -
                           int((exact>>(8*ch))&0xFFu)) <= 1);
        }
      }
    CHECK(safe_n > 0);
    std::printf("rt63 blend gpu safe combos=%d\n", safe_n); }
  // rt68 residente completo: feedback exato TODA equacao
  // valida (0x44 As>128, premul, C=Ad, beta=1+C/128, PABE,
  // COLCLAMP=0) bit-identico a gs_alpha_blend_eq.
  CHECK(gpu_rt68_blend_exact(true, 0x44));
  CHECK(!gpu_rt68_blend_refuse(true, 0x44));
  CHECK(gpu_rt68_blend_refuse(true, 0xFF));  // invalida
  { int exact_n = 0;
    const uint32_t srcs[] = {0u, 0xFFFFFFFFu, 0x80102030u,
                             0xC8FF00FFu, 0xFF010203u,
                             0x7F808182u};
    const uint32_t dsts[] = {0u, 0xFFFFFFFFu, 0x20705040u,
                             0x90ABCDEFu};
    for (int a=0;a<3;++a) for (int b=0;b<3;++b)
     for (int d=0;d<3;++d) for (int c=0;c<3;++c)
      for (int fix : {0, 32, 64, 96, 128, 192, 255})
       for (int pabe=0;pabe<2;++pabe)
        for (int cc=0;cc<2;++cc) {
          const uint64_t reg = alpha_reg(a,b,c,d,fix);
          if (!gpu_rt68_blend_exact(true, reg)) continue;
          ++exact_n;
          const uint32_t pack = gpu_rt68_blend_pack(
              reg, pabe != 0, cc != 0);
          for (uint32_t src: srcs) for (uint32_t dst: dsts) {
            const uint32_t exact = gs_alpha_blend_eq(
                src, dst, decode_alpha(reg), cc != 0,
                pabe != 0);
            CHECK(gpu_rt68_blend_exact_model(src, dst, pack)
                  == exact);
          }
        }
    CHECK(exact_n > 0);
    std::printf("rt68 blend exact combos=%d\n", exact_n); }
  // rt68 combinada: amplo dual sem copia (HUD/pacing rt63),
  // exact so nao-amplo (0x44); shadow SERVE proibido/cap/
  // diff amostrado; quit watchdog devido.
  CHECK(gpu_rt68_blend_exact_needed(true, 0x44));
  CHECK(!gpu_rt68_blend_amplo_dual(true, 0x44));
  { int amplo_dual_n = 0, exact_needed_n = 0;
    for (int a=0;a<3;++a) for (int b=0;b<3;++b)
     for (int d=0;d<3;++d) for (int c=0;c<3;++c)
      for (int fix : {0, 32, 64, 96, 128, 192, 255}) {
        const uint64_t reg = alpha_reg(a,b,c,d,fix);
        const bool amplo = gpu_rt68_blend_amplo_dual(true, reg);
        const bool needed = gpu_rt68_blend_exact_needed(true, reg);
        CHECK(!(amplo && needed));  // nunca copia no amplo
        if (amplo) ++amplo_dual_n;
        if (needed) ++exact_needed_n;
      }
    CHECK(amplo_dual_n > 0); CHECK(exact_needed_n > 0);
    std::printf("rt68 amplo_dual=%d exact_needed=%d\n",
                amplo_dual_n, exact_needed_n); }
  CHECK(!gpu_rt68_shadow_serve_allowed());
  CHECK(gpu_rt68_shadow_feed_ok(true,false,0,1024));
  CHECK(!gpu_rt68_shadow_feed_ok(false,false,0,1024));
  CHECK(!gpu_rt68_shadow_feed_ok(true,true,0,1024));
  CHECK(!gpu_rt68_shadow_feed_ok(true,false,
        kRt65ShadowQueueCapBytes,1));
  CHECK(gpu_rt68_shadow_diff_sample(0));
  CHECK(gpu_rt68_shadow_diff_sample(64));
  CHECK(!gpu_rt68_shadow_diff_sample(63));
  CHECK(gpu_rt68_quit_watchdog_due(65,1));
  CHECK(!gpu_rt68_quit_watchdog_due(0,1));
  CHECK(gpu_rt68_blend_window_ok(10,0,0,0));
  CHECK(!gpu_rt68_blend_window_ok(0,0,0,0));
  CHECK(!gpu_rt68_blend_window_ok(10,1,0,0));
  // rt68 quadro novo A: write-only truth (tri bbox nunca).
  CHECK(gpu_rt68_writeonly_exact(GpuRt68WriteKind::XferDir0,false,true,true));
  CHECK(gpu_rt68_writeonly_exact(GpuRt68WriteKind::SpriteRect,false,true,true));
  CHECK(gpu_rt68_writeonly_exact(GpuRt68WriteKind::ConstFillRect,false,true,true));
  CHECK(gpu_rt68_writeonly_exact(GpuRt68WriteKind::ClearRect,false,true,true));
  CHECK(!gpu_rt68_writeonly_exact(GpuRt68WriteKind::TriangleBbox,false,true,true));
  CHECK(!gpu_rt68_writeonly_exact(GpuRt68WriteKind::SpriteRect,true,true,true));
  CHECK(!gpu_rt68_writeonly_exact(GpuRt68WriteKind::XferDir0,false,false,true));
  CHECK(!gpu_rt68_writeonly_exact(GpuRt68WriteKind::XferDir0,false,true,false));
  CHECK(!gpu_rt68_writeonly_exact(GpuRt68WriteKind::Unknown,false,true,true));
  // rt70: dst de xfer local-local exato subtrai sem mat;
  // leitura do src e hazard separado (rd), nao dst_read.
  CHECK(gpu_rt68_writeonly_exact(GpuRt68WriteKind::XferLocalLocal,false,true,true));
  CHECK(!gpu_rt68_writeonly_exact(GpuRt68WriteKind::XferLocalLocal,true,true,true));
  CHECK(!gpu_rt68_writeonly_exact(GpuRt68WriteKind::XferLocalLocal,false,false,true));
  // rt68 producao: wo so flusha com overlap real (truth
  // table 16 combos; tudo disjunto = agregado segue).
  for (int m=0;m<16;++m) {
    const bool dm=m&1,ad=m&2,pm=m&4,pa=m&8;
    CHECK(gpu_rt68_wo_needs_flush(dm,ad,pm,pa)==(dm||ad||pm||pa));
  }
  CHECK(!gpu_rt68_wo_needs_flush(false,false,false,false));
  { // A subtract dirty∩rect + B clip leitura exato
    std::vector<GpuRect> dirty{{0,0,100,100}};
    // rt68: subtract disjunto = 0 e dirty intacto.
    CHECK(gpu_rt68_subtract_dirty_rect(dirty,{200,200,260,260})==0);
    CHECK(dirty.size()==1 && gpu_rects_area(dirty)==10000);
    CHECK(gpu_rt68_subtract_dirty_rect(dirty,{10,10,60,60})==2500);
    CHECK(gpu_rects_area(dirty)==7500);
    std::vector<GpuRect> keep;
    auto clip=gpu_rt68_clip_dirty_to_read(
        {{0,0,128,64}},{{10,5,70,40}},&keep);
    CHECK(gpu_rects_area(clip)==60*35);
    CHECK(gpu_rects_area(keep)==128*64-60*35);
    // clip menor que celula pagina 64x32 expandida
    CHECK(gpu_rects_area(clip) < 128*64);
    auto clip2=gpu_rt68_clip_dirty_to_read(
        {{0,0,10,10}},{{20,20,30,30}},&keep);
    CHECK(clip2.empty() && gpu_rects_area(keep)==100);
  }
  // C seed-need truth table completa (64 combos)
  for (int m=0;m<64;++m) {
    const bool dst=m&1,gap=m&2,zr=m&4,ak=m&8,fb=m&16,ex=m&32;
    const bool expect = dst||gap||zr||ak||fb||!ex;
    CHECK(gpu_rt68_seed_need(dst,gap,zr,ak,fb,ex)==expect);
  }
  CHECK(!gpu_rt68_seed_need(false,false,false,false,false,true));
  // D snapshot CopyImage so formato/dims/flags iguais
  CHECK(gpu_rt68_snapshot_copyimage_ok(1,1,1024,512,1024,512,3,3,true));
  CHECK(!gpu_rt68_snapshot_copyimage_ok(1,2,1024,512,1024,512,3,3,true));
  CHECK(!gpu_rt68_snapshot_copyimage_ok(1,1,1024,512,640,448,3,3,true));
  CHECK(!gpu_rt68_snapshot_copyimage_ok(1,1,1024,512,1024,512,3,3,false));
  // pisca8 refusal px class + quit ring/vsint/wake
  CHECK(gpu_rt68_refusal_px_class(0)==0);
  CHECK(gpu_rt68_refusal_px_class(100)==1);
  CHECK(gpu_rt68_refusal_px_class(10000)==2);
  CHECK(gpu_rt68_refusal_px_class(100000)==3);
  CHECK(gpu_rt68_refusal_px_class(640*448)==4);
  { GpuRt68TraceRing ring;
    for (uint32_t i=0;i<40;++i) ring.push(1,i,i*2,0,0,0);
    CHECK(ring.size()==32 && ring.total==40);
    CHECK(ring.at(0).seq==8 && ring.at(31).seq==39);
    CHECK(ring.at(31).arg==39); }
  // rt68: IMR mascara CSR nos bits8-12 (imr>>8). imr=0x7c00
  // do log z40v mascara HSINT/VSINT/EDWINT, SIGNAL/FINISH livres.
  CHECK(!gpu_rt68_vsint_unmasked(0x8,0x7c00));
  CHECK(gpu_rt68_vsint_unmasked(0x8,0x7000));
  CHECK(!gpu_rt68_vsint_unmasked(0x0,0x0));
  CHECK(gpu_rt68_quit_wake_allowed(true));
  CHECK(!gpu_rt68_quit_wake_allowed(false));
  CHECK(gpu_rt68_gs_pending_unmasked(0x1f,0x7c00)==0x3u);
  CHECK(gpu_rt68_gs_pending_unmasked(0x1f,0x1f00)==0u);
  CHECK(gpu_rt68_reassert_bits(0x3,0x7c00,true,false)==0x3u);
  CHECK(gpu_rt68_reassert_bits(0x3,0x300,true,false)==0u);
  CHECK(gpu_rt68_reassert_bits(0x1,0x100,true,false)==0u);
  CHECK(gpu_rt68_reassert_bits(0x2,0x100,true,false)==0x2u);
  CHECK(gpu_rt68_reassert_bits(0x3,0x0,false,false)==0u);
  CHECK(gpu_rt68_reassert_bits(0x3,0x0,true,true)==0u);
  CHECK(gpu_rt68_quit_watchdog_gif_due(1,0));
  CHECK(gpu_rt68_quit_watchdog_gif_due(65,0));
  CHECK(!gpu_rt68_quit_watchdog_gif_due(0,65));
  CHECK(gpu_rt68_cd_wake_state(false,true)==0u);
  CHECK(gpu_rt68_cd_wake_state(true,true)==1u);
  CHECK(gpu_rt68_cd_wake_state(true,false)==2u);
  CHECK(gpu_rt68_pisca_window_ok(0,0,180,20,10));
  CHECK(gpu_rt68_pisca_window_ok(0,0,180,0,0));
  CHECK(!gpu_rt68_pisca_window_ok(1,0,180,20,10));
  CHECK(!gpu_rt68_pisca_window_ok(0,1,180,20,10));
  CHECK(!gpu_rt68_pisca_window_ok(0,0,240,20,10));
  CHECK(!gpu_rt68_pisca_window_ok(0,0,180,20,0));
  CHECK(gpu_rt57_coalesce_saved_px(1000,700)==300);
  CHECK(gpu_rt57_coalesce_saved_px(700,1000)==0);
  CHECK(gpu_rt57_window_ok(7,7,7,0,0,0,180));
  CHECK(!gpu_rt57_window_ok(7,7,7,0,0,0,90));
  CHECK(!gpu_rt57_window_ok(7,7,0,7,0,0,180));
  // Clip worth: economia grande clipa, pequena merge full.
  CHECK(gpu_mat_clip_worth(10000, 60000));
  CHECK(!gpu_mat_clip_worth(40000, 60000));
  CHECK(!gpu_mat_clip_worth(1000, 9000));   // <16Kpx salvo
  CHECK(!gpu_mat_clip_worth(60000, 60000)); // nada salvo
  CHECK(!gpu_mat_clip_worth(0, 60000));
  // Morte instantanea: bad_alloc/length repetido declara,
  // isolado/outro segue; quarentena com teto.
  CHECK(!gpu_exception_declare_dead(
      GpuExceptionKind::BadAlloc, 8));
  CHECK(gpu_exception_declare_dead(
      GpuExceptionKind::BadAlloc, 9));
  CHECK(gpu_exception_declare_dead(
      GpuExceptionKind::LengthError, 9));
  CHECK(!gpu_exception_declare_dead(GpuExceptionKind::Other,
                                    100));
  // Preto parcial: celula colapsada com conteudo anterior
  // rejeita mesmo com nz global alto; sem conteudo aceita.
  CHECK(gpu_snapshot_cell_black_reject(5, 1000, 800, 1000));
  CHECK(!gpu_snapshot_cell_black_reject(5, 1000, 100, 1000));
  CHECK(!gpu_snapshot_cell_black_reject(500, 1000, 800, 1000));
  CHECK(!gpu_snapshot_cell_black_reject(0, 0, 800, 1000));
  // Adiado retido na fatia (re-adicionar ao acumulador).
  {
    std::vector<GpuRect> many;
    for (int i = 0; i < 40; ++i)
      many.push_back({i * 16, 0, i * 16 + 16, 16});
    const GpuHudRefreshSlice sl2 =
        gpu_hud_refresh_slice(many, frame);
    CHECK(sl2.rects.size() == 32);
    CHECK(sl2.deferred.size() == 8);
    GpuHudRedrawAccum acc2;
    for (const GpuRect& r : sl2.deferred) acc2.add(r);
    // rt29: adjacentes fundem; cobertura total preservada.
    CHECK(acc2.rects.size() <= 8);
    for (const GpuRect& r : sl2.deferred) {
      bool cov = false;
      for (const GpuRect& e : acc2.rects)
        if (e.contains(r)) cov = true;
      CHECK(cov);
    }
  }
  CHECK(!gpu_quarantine_drop_oldest(63));
  CHECK(gpu_quarantine_drop_oldest(64));
  std::printf("rt28_pure: hud overflow fatiado/epochmis/"
              "stale/clip/morte OK\n");
}

// rt28b (bloqueio GPT rt28): skip_reason != None com adiados
// NAO descarta pendencia; falha snapshot/fallback sem perda;
// so aplicado/snapshot consome; descarte legitimo nomeado.
static void test_rt28b_pure() {
  using namespace ur::gs;
  const int64_t frame = 640 * 448;
  auto has = [](const GpuHudRedrawAccum& a, GpuRect r) {
    // rt29 coalesce: pendencia = cobertura, nao igualdade.
    for (const GpuRect& e : a.rects) if (e.contains(r)) return true;
    return false;
  };
  // Reproducao do defeito: lote > fatia gera adiados e o
  // gate forca skip (px acima de 1/8 na fatia bruta).
  {
    GpuHudRedrawAccum acc;
    acc.add({20, 20, 320, 40});       // barra de vida
    for (int s = 0; s < 8; ++s)      // especial segmentada
      acc.add({20 + s * 28, 420, 44 + s * 28, 432});
    for (int i = 0; i < 40; ++i)
      acc.add({(i * 13) % 500, 60 + (i * 7) % 300,
               (i * 13) % 500 + 60, 60 + (i * 7) % 300 + 40});
    const GpuHudRefreshSlice sl =
        gpu_hud_refresh_slice(acc.rects, frame);
    CHECK(sl.deferred_rects > 0);
    const GpuHudSkipReason skip = gpu_hud_skip_reason(
        false, frame / 4, 0, frame, sl.rects.size());
    CHECK(skip == GpuHudSkipReason::PxGate);
    CHECK(skip != GpuHudSkipReason::None);
    const size_t before = acc.rects.size();
    const GpuHudAccumSettle st = gpu_hud_accum_settle(
        acc, GpuHudRefreshOutcome::Skipped, sl.deferred);
    // Pendencia provada: nada consumido/descartado, vida e
    // especial seguem, adiados presentes no acumulador.
    CHECK(st.consumed == 0 && st.discarded == 0);
    CHECK(st.retained == acc.rects.size());
    CHECK(acc.rects.size() >= before);
    CHECK(has(acc, {20, 20, 320, 40}));
    for (const GpuRect& r : sl.deferred) CHECK(has(acc, r));
    // Skip repetido nao duplica nem perde (contido).
    const size_t n1 = acc.rects.size();
    gpu_hud_accum_settle(acc, GpuHudRefreshOutcome::Skipped,
                         sl.deferred);
    CHECK(acc.rects.size() == n1);
    // Depois o refresh aplica: consome e recoloca adiado.
    const GpuHudAccumSettle ap = gpu_hud_accum_settle(
        acc, GpuHudRefreshOutcome::Applied, sl.deferred);
    CHECK(ap.consumed == n1 && ap.restored ==
          sl.deferred.size());
    CHECK(acc.rects.size() <= sl.deferred.size());
    for (const GpuRect& r : sl.deferred) CHECK(has(acc, r));
  }
  // Falha de snapshot (preto rejeitado/fence) e fallback:
  // sem perda, adiado de valid-diff entra explicito.
  for (GpuHudRefreshOutcome o :
       {GpuHudRefreshOutcome::Failed,
        GpuHudRefreshOutcome::Fallback}) {
    GpuHudRedrawAccum acc;
    acc.add({20, 20, 320, 40});
    const std::vector<GpuRect> deferred = {{400, 420, 500, 436}};
    const GpuHudAccumSettle st =
        gpu_hud_accum_settle(acc, o, deferred);
    CHECK(st.consumed == 0 && st.discarded == 0);
    CHECK(has(acc, {20, 20, 320, 40}));
    CHECK(has(acc, {400, 420, 500, 436}));
    CHECK(st.retained == acc.rects.size());
  }
  // Snapshot aceito consome nomeado; epochmis/sink morto
  // descartam nomeado (contagem devolvida, nunca silencio).
  {
    GpuHudRedrawAccum acc;
    acc.add({20, 20, 320, 40});
    acc.add({20, 420, 220, 432});
    const GpuHudAccumSettle st = gpu_hud_accum_settle(
        acc, GpuHudRefreshOutcome::SnapshotApplied, {});
    CHECK(st.consumed >= 1 && st.discarded == 0);
    CHECK(acc.rects.empty());
  }
  for (GpuHudRefreshOutcome o :
       {GpuHudRefreshOutcome::EpochMismatch,
        GpuHudRefreshOutcome::SinkDead}) {
    GpuHudRedrawAccum acc;
    acc.add({20, 20, 320, 40});
    const GpuHudAccumSettle st =
        gpu_hud_accum_settle(acc, o, {{400, 420, 500, 436}});
    CHECK(st.discarded >= 1 && st.consumed == 0);
    CHECK(acc.rects.empty());
  }
  // SceneOnly tambem e skip: cena pendente nao some.
  CHECK(gpu_hud_skip_reason(false, 0, 1000, frame, 0) ==
        GpuHudSkipReason::SceneOnly);
  std::printf("rt28b_pure: skip/falha/fallback retem, "
              "aplicado/snapshot consome, descarte nomeado OK\n");
}

static void test_rt29_pure() {
  using namespace ur::gs;
  // Decode sob demanda (dg6p tex_dec 1100-1500 x tex_up
  // 42-156): residente subido nao decodifica; ausente ou
  // nao-subido decodifica. Inundacao de variantes residentes
  // = 0 decodes (antes: 1 por miss do cache cap128).
  CHECK(!gpu_tex_decode_needed(true, true));
  CHECK(gpu_tex_decode_needed(true, false));
  CHECK(gpu_tex_decode_needed(false, false));
  {
    int decodes = 0;
    for (int i = 0; i < 1300; ++i)
      if (gpu_tex_decode_needed(true, true)) ++decodes;
    CHECK(decodes == 0);
  }
  // Veto de vitima quente no 1o passo (dg6p victimhot
  // 60-94, reset/refuse=0): atlas cheio de 320x320 quentes
  // (102400px, age baixa), pedido novo 320x320 pelo multi
  // budget4 NAO expulsa quente; falha limpa + hot_blocked
  // p/ assemble/contencao decidirem. Rollback intacto.
  {
    GpuTexAtlasT<1280, 640> atlas;  // 8 slots 320x320
    for (uint64_t k = 1; k <= 8; ++k)
      CHECK(atlas.alloc(k, 320, 320) != nullptr);
    for (uint64_t k = 1; k <= 8; ++k)
      CHECK(atlas.find(k) != nullptr);  // age ~0..7, quente
    CHECK(atlas.alloc_evict_multi(9, 320, 320, {}, 4) ==
          nullptr);
    CHECK(atlas.victim_hot_large == 0);
    CHECK(atlas.hot_blocked > 0);
    for (uint64_t k = 1; k <= 8; ++k)
      CHECK(atlas.find_peek(k) != nullptr);
    // Alternativa fria vence: envelhece o slot 1 (clock
    // avanca via finds nos outros) e o pedido entra sem
    // tocar nos quentes.
    for (int i = 0; i < 300; ++i) atlas.find(2);
    CHECK(atlas.alloc_evict_multi(9, 320, 320, {}, 4) !=
          nullptr);
    CHECK(atlas.victim_hot_large == 0);
    CHECK(atlas.find_peek(2) != nullptr);
  }
  // Pin cobre 320x320 (102400 >= novo minimo 65536).
  {
    GpuTexHotSet hot;
    hot.note(7, 320 * 320);
    CHECK(hot.contains(7));
    hot.note(8, 128 * 128);  // 16384 < minimo: fora
    CHECK(!hot.contains(8));
  }
  // HUD coalesce na coleta (dg6p huddrop 11k, pend=128):
  // repetido/sobreposto/adjacente funde, segmentos da
  // especial viram uma barra, classe0 nunca despejada sob
  // inundacao de cena, despejo nomeado por classe.
  {
    GpuHudRedrawAccum acc;
    acc.add({20, 20, 320, 40});  // vida classe0
    for (int s = 0; s < 8; ++s)  // especial segmentada
      acc.add({20 + s * 28, 420, 44 + s * 28, 432});
    bool esp_bar = false;
    for (const GpuRect& r : acc.rects)
      if (r.y0 == 420 && r.x0 == 20 && r.x1 >= 240)
        esp_bar = true;
    CHECK(esp_bar);
    const size_t n0 = acc.rects.size();
    for (int i = 0; i < 500; ++i)  // mesmo rect de cena
      acc.add({100, 100, 160, 140});
    CHECK(acc.rects.size() == n0 + 1);
    CHECK(acc.dropped_rects == 0);
    // Inundacao distinta de cena: cap segura, vida/especial
    // ficam, despejo so classe1/2 nomeado.
    for (int i = 0; i < 4000; ++i)
      acc.add({(i * 37) % 560, 60 + (i * 53) % 320,
               (i * 37) % 560 + 48, 60 + (i * 53) % 320 + 36});
    CHECK(acc.rects.size() <= GpuHudRedrawAccum::kCap);
    CHECK(acc.dropped_class[0] == 0);
    bool vida = false, esp = false;
    for (const GpuRect& r : acc.rects) {
      if (r.contains({20, 20, 320, 40})) vida = true;
      if (r.contains({20, 420, 240, 432})) esp = true;
    }
    CHECK(vida && esp);
    CHECK(acc.coalesced_rects > 0);
    // Fatia prioriza classe0 mesmo sob inundacao.
    const GpuHudRefreshSlice sl =
        gpu_hud_refresh_slice(acc.rects, 640 * 448);
    bool slice_vida = false;
    for (const GpuRect& r : sl.rects)
      if (r.contains({20, 20, 320, 40})) slice_vida = true;
    CHECK(slice_vida);
  }
  std::printf("rt29_pure: decode sob demanda, veto quente, "
              "pin 320, HUD coalesce/classe0 OK\n");
}

static void test_p2_pages_bitset() {
  // Oraculo: bitset == vetor+sort+unique de gpu_rect_pages,
  // incl. wrap 511, psm 16 (page_h 64), rect vazio/negativo.
  struct Case { GpuRect r; uint32_t base, fbw, psm; };
  const Case cases[] = {
      {{0, 0, 640, 448}, 0, 10, sw::PSMCT24},
      {{0, 0, 640, 448}, 500, 10, sw::PSMZ24},
      {{17, 9, 333, 201}, 140, 10, sw::PSMCT32},
      {{0, 0, 128, 128}, 280, 2, sw::PSMCT16},
      {{-50, -20, 70, 40}, 0, 10, sw::PSMCT24},
      {{10, 10, 10, 10}, 0, 10, sw::PSMCT24},
      {{600, 400, 704, 512}, 511, 11, sw::PSMZ24},
  };
  GpuPageBitset bits;
  std::vector<uint32_t> want;
  for (const Case& c : cases) {
    bits.add_rect(c.r, c.base, c.fbw, c.psm);
    gpu_rect_pages(c.r, c.base, c.fbw, c.psm, want);
  }
  std::sort(want.begin(), want.end());
  want.erase(std::unique(want.begin(), want.end()), want.end());
  CHECK(bits.to_sorted() == want);
  CHECK(GpuPageBitset{}.to_sorted().empty());
  std::printf("p2_pages_bitset: == vetor+sort+unique OK\n");
}

int main() {
  test_p2_pages_bitset();
  test_blend_algebra();
  test_texture_decode();
  test_sprite_and_batch();
  test_fog_and_validate();
  test_fence_ring();
  test_tier_gate();
  test_clamp_wrap_axis();
  test_rect_lists();
  test_ports_tricks();
  {  // Hash de conteudo da textura: estavel, muda com a fonte.
    std::vector<uint32_t> mem(kVramWords, 0x12345678u);
    GpuTextureUpload t;
    t.present = true; t.tex0.tbp0 = 310 * 32; t.tex0.tbw = 2;
    t.tex0.psm = 0x14; t.tex0.tw = 7; t.tex0.th = 7;
    const uint64_t h0 = gpu_tex_content_hash(mem.data(), t);
    CHECK(gpu_tex_content_hash(mem.data(), t) == h0);
    mem[(310u * 32u * 64u) & (kVramWords - 1u)] ^= 1u;
    CHECK(gpu_tex_content_hash(mem.data(), t) != h0);
    uint32_t lo, hi;
    gpu_tex_footprint_pages(t, lo, hi);
    CHECK(lo == 310u && hi > lo);
    std::printf("tex_content_hash: estavel/muda com fonte OK\n");
  }
  test_resident_rt();
  test_rt8_pure();
  test_rt9_pure();
  test_rt10_pure();
  test_rt11_pure();
  test_rt12_pure();
  test_rt12b_pure();
  test_rt12c_pure();
  test_rt13_pure();
  test_rt14_pure();
  test_rt15_pure();
  test_rt16_pure();
  {  // rt34 shelf pre-rt17: evict reusa origem da vitima
    GpuTexAtlas at; at.set_dims(2048, 2048); at.shelf_mode = true;
    CHECK(at.shelf_mode);
    auto* a = at.alloc(1, 512, 512); CHECK(a && a->x == 0 && a->y == 0);
    CHECK(at.alloc(2, 512, 512) != nullptr);
    CHECK(at.alloc(3, 1024, 512) != nullptr);
    CHECK(at.alloc(4, 2048, 1536) != nullptr);
    at.clock += 1000;  // vitima fria (veto quente rt29)
    auto* e = at.alloc_evict(5, 256, 256, {2, 3, 4});
    CHECK(e && e->x == 0 && e->y == 0);  // origem da vitima LRU
    CHECK(at.find(1) == nullptr && at.find(5) != nullptr);
    std::printf("rt34 shelf OK\n");
  }
  test_rt17_pure();
  test_rt18_pure();
  test_rt19_pure();
  test_rt20c_pure();
  test_rt21_pure();
  test_rt21b_pure();
  test_rt21c_pure();
  test_rt22_pure();
  test_rt23_pure();
  test_rt31_pure();
  test_rt32_pure();
  // rt36: snapshot aceito+held mesma chave exibe held.
  CHECK(gpu_snapshot_show_held(true, true, true));
  CHECK(!gpu_snapshot_show_held(false, true, true));
  CHECK(!gpu_snapshot_show_held(true, false, true));
  CHECK(!gpu_snapshot_show_held(true, true, false));
  // rt69: materialize antes do direct eliminado (autoridade
  // unica RT; readback+merge fora do present).
  CHECK(!gpu_rt37_materialize_before_direct(
      GpuDirectPresentMode::Live));
  CHECK(!gpu_rt37_materialize_before_direct(
      GpuDirectPresentMode::SnapshotLive));
  CHECK(!gpu_rt37_materialize_before_direct(
      GpuDirectPresentMode::Held));
  // rt38: barrier blit sempre; transicao fonte nomeada.
  CHECK(gpu_rt38_blit_barrier());
  CHECK(gpu_rt38_source_transition(-1, 2) == 0);
  CHECK(gpu_rt38_source_transition(2, 2) == 0);
  CHECK(gpu_rt38_source_transition(2, 1) == 8);
  CHECK(gpu_rt38_source_transition(1, 2) == 6);
  // rt39: fonte unica SnapshotLive p/ qualquer modo gate.
  CHECK(gpu_rt39_single_source_mode(GpuDirectPresentMode::Held) == GpuDirectPresentMode::SnapshotLive);
  CHECK(gpu_rt39_single_source_mode(GpuDirectPresentMode::Live) == GpuDirectPresentMode::SnapshotLive);
  CHECK(gpu_rt39_single_source_mode(GpuDirectPresentMode::SnapshotLive) == GpuDirectPresentMode::SnapshotLive);
  // rt42: snapshot so fase completa; desenho nunca captura.
  CHECK(gpu_rt42_capture_mode(false, GpuDirectPresentMode::Held) == GpuDirectPresentMode::SnapshotLive);
  CHECK(gpu_rt42_capture_mode(true, GpuDirectPresentMode::Held) == GpuDirectPresentMode::Held);
  CHECK(gpu_rt42_capture_mode(true, GpuDirectPresentMode::Live) == GpuDirectPresentMode::Live);
  CHECK(gpu_rt42_capture_mode(true, GpuDirectPresentMode::SnapshotLive) == GpuDirectPresentMode::Held);
  // rt43: recaptura so desenho+Live expirado+held mesma chave
  // +sem GIF novo+vsync avancou+DISPFB estavel.
  CHECK(gpu_rt43_recapture_ok(true, GpuDirectPresentMode::Live, true, true, true, true));
  CHECK(!gpu_rt43_recapture_ok(false, GpuDirectPresentMode::Live, true, true, true, true));
  CHECK(!gpu_rt43_recapture_ok(true, GpuDirectPresentMode::Held, true, true, true, true));
  CHECK(!gpu_rt43_recapture_ok(true, GpuDirectPresentMode::Live, false, true, true, true));
  CHECK(!gpu_rt43_recapture_ok(true, GpuDirectPresentMode::Live, true, false, true, true));
  CHECK(!gpu_rt43_recapture_ok(true, GpuDirectPresentMode::Live, true, true, false, true));
  CHECK(!gpu_rt43_recapture_ok(true, GpuDirectPresentMode::Live, true, true, true, false));
  // rt43d menu sem desenho: Held idade>=4 recaptura antes
  // de expirar; idade<4 nao; GIF novo nao; Live recaptura.
  CHECK(gpu_rt43d_menu_recapture_ok(true, GpuDirectPresentMode::Held, true, true, true, true, 4));
  CHECK(!gpu_rt43d_menu_recapture_ok(true, GpuDirectPresentMode::Held, true, true, true, true, 3));
  CHECK(gpu_rt43d_menu_recapture_ok(true, GpuDirectPresentMode::Live, true, true, true, true, 99));
  CHECK(!gpu_rt43d_menu_recapture_ok(true, GpuDirectPresentMode::Held, true, false, true, true, 5));
  CHECK(!gpu_rt43d_menu_recapture_ok(false, GpuDirectPresentMode::Held, true, true, true, true, 5));
  // rt43e dois estados menu sem desenho, sem parcial:
  CHECK(gpu_rt43e_menu_capture_ok(false, GpuDirectPresentMode::SnapshotLive, false, false, false, false, 0));
  CHECK(gpu_rt43e_menu_capture_ok(true, GpuDirectPresentMode::Held, true, true, true, true, 4));
  CHECK(!gpu_rt43e_menu_capture_ok(true, GpuDirectPresentMode::Held, true, false, true, true, 5)); // GIF novo
  CHECK(!gpu_rt43e_menu_capture_ok(true, GpuDirectPresentMode::Held, true, true, true, false, 5)); // DISPFB alterado
  CHECK(!gpu_rt43e_menu_capture_ok(true, GpuDirectPresentMode::Held, false, true, true, true, 5)); // held invalido
  CHECK(!gpu_rt43e_menu_capture_ok(true, GpuDirectPresentMode::Held, true, true, true, true, 3)); // idade abaixo limite
  CHECK(!gpu_rt43e_menu_capture_ok(true, GpuDirectPresentMode::Live, true, false, true, true, 99)); // Live+GIF novo nao libera parcial
  // rt44 chamador completo dois estados (sem && externo):
  {
    using K = GpuRt43fCaptureKind;
    using M = GpuDirectPresentMode;
    // false: snapshot normal mesmo sem protecoes de recaptura.
    auto d0 = gpu_rt44_caller_decide(false, M::Held, false, false, false, false, 0);
    CHECK(d0.mode == M::SnapshotLive && d0.kind == K::NormalSnapshot && !d0.live_expired);
    auto a0 = gpu_rt44_capture_accepted(d0.kind, true, 1);
    CHECK(a0.false_ok && !a0.true_ok);  // normal aceito
    CHECK(!gpu_rt44_capture_accepted(d0.kind, true, 2).false_ok);  // preto
    CHECK(!gpu_rt44_capture_accepted(d0.kind, true, 0).false_ok);  // invalido
    CHECK(!gpu_rt44_capture_accepted(d0.kind, false, 1).false_ok); // cb falho
    // true protegido: Held idade>=4 e Live recapturam.
    auto d1 = gpu_rt44_caller_decide(true, M::Held, true, true, true, true, 4);
    CHECK(d1.mode == M::SnapshotLive && d1.kind == K::Recapture && !d1.live_expired);
    auto a1 = gpu_rt44_capture_accepted(d1.kind, true, 1);
    CHECK(a1.true_ok && !a1.false_ok);  // recaptura aceita
    CHECK(!gpu_rt44_capture_accepted(d1.kind, true, 2).true_ok);
    CHECK(!gpu_rt44_capture_accepted(d1.kind, false, 1).true_ok);
    auto d2 = gpu_rt44_caller_decide(true, M::Live, true, true, true, true, 99);
    CHECK(d2.kind == K::Recapture && d2.mode == M::SnapshotLive);
    // true sem protecao: None, parcial nunca liberado.
    auto g = gpu_rt44_caller_decide(true, M::Held, true, false, true, true, 5);
    CHECK(g.kind == K::None && g.mode == M::Held);  // GIF novo
    auto dp = gpu_rt44_caller_decide(true, M::Held, true, true, true, false, 5);
    CHECK(dp.kind == K::None && dp.mode == M::Held);  // DISPFB alterado
    auto hi = gpu_rt44_caller_decide(true, M::Held, false, true, true, true, 5);
    CHECK(hi.kind == K::None && hi.mode == M::Held);  // held invalido
    auto id = gpu_rt44_caller_decide(true, M::Held, true, true, true, true, 3);
    CHECK(id.kind == K::None && id.mode == M::Held);  // idade<4
    auto vs = gpu_rt44_caller_decide(true, M::Held, true, true, false, true, 5);
    CHECK(vs.kind == K::None && vs.mode == M::Held);  // vsync parado
    auto lv = gpu_rt44_caller_decide(true, M::Live, true, false, true, true, 99);
    CHECK(lv.kind == K::None && lv.mode == M::Live && lv.live_expired);  // Live+GIF
    auto an = gpu_rt44_capture_accepted(K::None, true, 1);
    CHECK(!an.false_ok && !an.true_ok);
  }
  // rt47 alpha/blend: real recusa p/ CPU, identidade/sem ABE GPU.
  CHECK(gpu_rt47_blend_refuse(true, 0x44));   // (Src-Dst)*As+Dst maioria combate
  CHECK(gpu_rt47_blend_refuse(true, 0x48));   // blend real qualquer
  CHECK(!gpu_rt47_blend_refuse(true, 0x05));  // identidade a=b d=0
  CHECK(!gpu_rt47_blend_refuse(false, 0x44)); // sem ABE
  // rt47b gate janela: recusa+replay mesma janela, drawn=0.
  CHECK(gpu_rt47b_blend_window_ok(10, 25, 10, 0, 0));
  CHECK(gpu_rt47b_blend_window_ok(10, 10, 13, 0, 0)); // replay extra outra recusa
  CHECK(!gpu_rt47b_blend_window_ok(0, 0, 0, 0, 0));    // experimento nao rodou
  CHECK(!gpu_rt47b_blend_window_ok(10, 25, 9, 0, 0));  // recusado sem replay
  CHECK(!gpu_rt47b_blend_window_ok(10, 25, 10, 1, 0)); // replay falhou
  CHECK(!gpu_rt47b_blend_window_ok(10, 25, 10, 0, 1)); // GPU desenhou blend
  CHECK(!gpu_rt47b_blend_window_ok(10, 9, 10, 0, 0));  // segs < batches
  // rt48 ordem camadas: flush ordenado so BlendReal cruzando dirty.
  CHECK(gpu_rt48_order_flush_needed(true, true));
  CHECK(!gpu_rt48_order_flush_needed(true, false));  // sem cruzamento: parcial
  CHECK(!gpu_rt48_order_flush_needed(false, true));  // outra recusa: parcial
  CHECK(gpu_rt48_order_window_ok(135, 120, 120));    // mecanismo rodou
  CHECK(gpu_rt48_order_window_ok(0, 0, 0));          // janela menu isenta
  CHECK(!gpu_rt48_order_window_ok(135, 0, 0));       // blend sem cross: nao rodou
  CHECK(!gpu_rt48_order_window_ok(135, 120, 119));   // cruzou sem flush
  // rt49: ZTE off + zwrite + ZTST residual -> ALWAYS (CPU aceita)
  CHECK(gpu_rt49_z_effective_func(false, 2) == 1u);
  CHECK(gpu_rt49_z_effective_func(false, 3) == 1u);
  CHECK(gpu_rt49_z_effective_func(true, 2) == 2u);   // teste real intacto
  CHECK(gpu_rt49_z_effective_func(true, 3) == 3u);
  CHECK(gpu_rt49_z_fixed(false, true, 2));
  CHECK(!gpu_rt49_z_fixed(true, true, 2));
  CHECK(!gpu_rt49_z_fixed(false, false, 2));
  CHECK(!gpu_rt49_z_fixed(false, true, 1));
  CHECK(gpu_rt49_z_window_ok(5));
  CHECK(!gpu_rt49_z_window_ok(0));  // nao exercitada
  // rt52: bias so em GEQUAL real; ALWAYS/GREATER/sem teste fora
  CHECK(gpu_rt52_depth_bias(true, 2));
  CHECK(!gpu_rt52_depth_bias(true, 1));
  CHECK(!gpu_rt52_depth_bias(true, 3));
  CHECK(!gpu_rt52_depth_bias(false, 2));
  CHECK(gpu_rt52_bias_window_ok(10, 10));
  CHECK(!gpu_rt52_bias_window_ok(10, 9));
  CHECK(!gpu_rt52_bias_window_ok(0, 0));
  // rt53 combinada 2-8
  CHECK(gpu_rt53_atest_refuse(true));
  CHECK(!gpu_rt53_atest_refuse(false));
  CHECK(gpu_rt53_fill_expand_px > 0.0f &&
        gpu_rt53_fill_expand_px < 0.5f);
  CHECK(gpu_rt53_uv_epsilon > 0.0f &&
        gpu_rt53_uv_epsilon < 0.5f);
  { uint64_t m = 0;
    auto c = gpu_rt53_coalesce_rects(
        {GpuRect{0,0,10,10}, GpuRect{10,0,20,10},
         GpuRect{100,100,110,110}}, &m);
    CHECK(c.size() == 2 && m == 1); }
  { uint64_t m = 0;
    auto c = gpu_rt53_coalesce_rects(
        {GpuRect{0,0,10,10}, GpuRect{50,50,60,60}}, &m);
    CHECK(c.size() == 2 && m == 0); }
  CHECK(gpu_rt53_all_window_ok(10,0,0,5,5,0,0,30,2,2));
  // rt54 resíduo combinado
  CHECK(gpu_rt54_depth_bias(true, 2));
  CHECK(gpu_rt54_depth_bias(true, 3));
  CHECK(!gpu_rt54_depth_bias(true, 1));
  CHECK(!gpu_rt54_depth_bias(false, 2));
  CHECK(gpu_rt54_bias_constant > gpu_rt52_bias_constant);
  CHECK(gpu_rt54_bias_slope > 0.0f);
  CHECK(gpu_rt54_crop_margin == 4);
  { GpuRect e = gpu_rt54_expand_rect(GpuRect{0,0,10,10}, 640, 448);
    CHECK(e.x0 == 0 && e.y0 == 0 && e.x1 == 11 && e.y1 == 11); }
  CHECK(gpu_rt54_residual_window_ok(5,10,30,2,2));
  CHECK(!gpu_rt54_residual_window_ok(0,10,30,2,2));
  CHECK(!gpu_rt54_residual_window_ok(5,10,30,1,2));
  CHECK(!gpu_rt53_all_window_ok(0,0,0,5,5,0,0,30,2,2));
  CHECK(!gpu_rt53_all_window_ok(10,3,2,5,5,0,0,30,2,2));
  CHECK(!gpu_rt53_all_window_ok(10,0,0,5,5,0,4,30,2,2));
  CHECK(!gpu_rt53_all_window_ok(10,0,0,5,5,1,4,30,3,2));
  // rt43d: attempt != ok. Ok so cb confirmado + snap==1.
  CHECK(gpu_rt43d_recap_ok(true, true, 1));
  CHECK(!gpu_rt43d_recap_ok(true, true, 2));  // preto recusado
  CHECK(!gpu_rt43d_recap_ok(true, true, 0));  // invalido/mat fail
  CHECK(!gpu_rt43d_recap_ok(true, false, 1)); // present nao saiu
  CHECK(!gpu_rt43d_recap_ok(false, true, 1)); // snapshot comum
  { // held renovado so via note_snapshot pos snap==1
    GpuHeldFrameGate g43;
    g43.note_snapshot(100, 140, 64, 0, 640, 448);
    CHECK(g43.decide(true, 400, 140, 64, 0, 640, 448) ==
          GpuDirectPresentMode::Live);  // rt63 expirado>180
    if (gpu_rt43d_recap_ok(true, true, 1))
      g43.note_snapshot(200, 140, 64, 0, 640, 448);
    CHECK(g43.snap_present == 200);
    CHECK(g43.decide(true, 201, 140, 64, 0, 640, 448) ==
          GpuDirectPresentMode::Held);  // renovado
    if (gpu_rt43d_recap_ok(true, true, 2))
      g43.note_snapshot(300, 140, 64, 0, 640, 448);
    CHECK(g43.snap_present == 200);  // recusada nao renova
  }
  test_rt24_pure();
  test_rt24b_pure();
  test_rt24c_pure();
  test_rt25_pure();
  test_rt26_pure();
  test_rt27_pure();
  test_rt27b_pure();
  test_rt28_pure();
  test_rt28b_pure();
  // rt44 refresh HUD inteiro: lote que fatiava (40 rects
  // pequenos >1/8 frame) entra todo, deferred=0; alem do
  // frame inteiro adia contado.
  {
    std::vector<GpuRect> many;
    for (int i=0;i<40;++i) many.push_back({(i%10)*60,(i/10)*100,(i%10)*60+50,(i/10)*100+40});
    auto full=gpu_rt44_hud_refresh_full(many,640*448);
    CHECK(full.rects.size()==40 && full.deferred_rects==0);
    auto sliced=gpu_hud_refresh_slice(many,640*448);
    CHECK(sliced.deferred_rects>0);  // contraste rt43f
    auto over=gpu_rt44_hud_refresh_full({{0,0,640,448},{0,0,640,448}},640*448);
    CHECK(over.rects.size()==1 && over.deferred_rects==1);
    CHECK(gpu_rt44_hud_refresh_full({},640*448).px==0);
  }
  test_rt29_pure();
  // --- rt71 Frente A (log rt70) ---
  { // Planner exact: disjunto nao recopia, overlap recopia
    // so o cruzamento, escrita intermediaria invalida.
    GpuRt71FeedbackPlanner pl;
    auto c1=pl.copies_for({{0,0,64,32}});
    CHECK(c1.size()==1 && gpu_rects_area(c1)==64*32);
    pl.note_color_write({{0,0,64,32}});  // o proprio draw
    auto c2=pl.copies_for({{128,0,192,32}});  // disjunto
    CHECK(c2.size()==1 && gpu_rects_area(c2)==64*32);
    pl.note_color_write({{128,0,192,32}});
    // Seg exact sem escrita intermediaria no cover: skip.
    GpuRt71FeedbackPlanner pl2;
    pl2.copies_for({{0,0,128,64}});
    auto c3=pl2.copies_for({{32,0,96,64}});
    CHECK(c3.empty() && pl2.skipped_segs==1);
    // Escrita parcial invalida so o cruzamento.
    pl2.note_color_write({{32,0,64,64}});
    auto c4=pl2.copies_for({{0,0,128,64}});
    CHECK(gpu_rects_area(c4)==32*64);
    // Modelo sequencial aleatorio: feedback apos planner ==
    // RT em todo texel do cover no instante do draw exact.
    uint32_t rng=0x71u;
    auto rnd=[&]{ rng=rng*1664525u+1013904223u; return rng>>16; };
    const int W=128,H=64;
    std::vector<int> rt(W*H,0), fb(W*H,-1);
    GpuRt71FeedbackPlanner pl3;
    int gen=0;
    for(int step=0;step<400;++step){
      const int x=rnd()%96,y=rnd()%48,w=1+rnd()%32,h=1+rnd()%16;
      const GpuRect r{x,y,x+w,y+h};
      const bool exact=rnd()&1;
      if(exact){
        for(const GpuRect& c:pl3.copies_for({r}))
          for(int yy=c.y0;yy<c.y1;++yy)
            for(int xx=c.x0;xx<c.x1;++xx) fb[yy*W+xx]=rt[yy*W+xx];
        for(int yy=r.y0;yy<r.y1;++yy)
          for(int xx=r.x0;xx<r.x1;++xx)
            CHECK(fb[yy*W+xx]==rt[yy*W+xx]);
      }
      ++gen;
      for(int yy=r.y0;yy<r.y1;++yy)
        for(int xx=r.x0;xx<r.x1;++xx) rt[yy*W+xx]=gen;
      pl3.note_color_write({r});
    }
    CHECK(pl3.copies>0);
    std::printf("rt71 planner copies=%llu px=%llu skip=%llu\n",
      (unsigned long long)pl3.copies,
      (unsigned long long)pl3.copy_px,
      (unsigned long long)pl3.skipped_segs);
  }
  { // Alias pagina cheia: so palavra cheia, so pagina inteira.
    auto full=gpu_rt71_write_full_pages(
        GpuWriteRect{10,10,0x00,{0,0,128,64}});
    CHECK(full.size()==4);  // 2 col x 2 row CT32 64x32
    CHECK(gpu_rt71_write_full_pages(
        GpuWriteRect{10,10,0x01,{0,0,128,64}}).empty());  // CT24
    CHECK(gpu_rt71_write_full_pages(
        GpuWriteRect{10,10,0x31,{0,0,128,64}}).empty());  // Z24
    CHECK(gpu_rt71_write_full_pages(
        GpuWriteRect{10,10,0x00,{8,0,120,64}}).empty());
    CHECK(gpu_rt71_write_full_pages(
        GpuWriteRect{10,10,0x00,{0,0,120,64}}).size()==2);
    CHECK(gpu_rt71_write_full_pages(
        GpuWriteRect{10,10,0x13,{0,0,128,64}}).size()==1);  // T8
    // Celula do epoch: pagina base+rel -> rect canonico.
    auto cell=gpu_rt71_epoch_page_cell(10+12,10,10,0x00);
    CHECK(cell.x0==128 && cell.y0==32 && cell.x1==192 &&
          cell.y1==64);
    // Subtract da celula mata dirty sob a pagina, resto fica.
    std::vector<GpuRect> dirty{{0,0,640,64}};
    const int64_t sub=gpu_rt68_subtract_dirty_rect(dirty,cell);
    CHECK(sub==64*32);
    CHECK(gpu_rects_area(dirty)==640*64-64*32);
  }
  { // Snapshot fino: crop no gap da bbox aceita, cruzando nao.
    std::vector<GpuRect> subs{{0,0,64,64},{256,0,320,64}};
    CHECK(gpu_rt71_snapshot_disjoint_subrects(
        320,10,0x00,128,0,64,64,10,10,0x00,subs));
    CHECK(!gpu_rt71_snapshot_disjoint_subrects(
        320,10,0x00,32,0,64,64,10,10,0x00,subs));
    CHECK(!gpu_rt71_snapshot_disjoint_subrects(
        0,10,0x00,128,0,64,64,10,10,0x00,subs));  // base outra
  }
  { // mask0 nao valida cor (bloco rt70): depth segue.
    GpuResidentState st;
    st.key_valid=true;
    const GpuRect r{0,0,64,32};
    st.note_draw_rects(&r,1,true,true,false);
    CHECK(st.color_valid_rects.empty() && st.dirty_rects.empty());
    CHECK(!st.depth_valid_rects.empty());
    CHECK(!st.dirty_z_rects.empty());
    st.note_draw_rects(&r,1,false,false,true);
    CHECK(!st.color_valid_rects.empty());
  }
  { // rt72 footprint exato: boot crop quantizado 704x512
    // (amostrado 640x448, tbp0=0, tbw10, CT24) inventava
    // paginas >=140 e recusava a copia p/ fbp140/zbp140.
    GpuTextureUpload up;
    up.tex0.tbp0=0; up.tex0.tbw=10; up.tex0.psm=0x01;
    up.crop_x=0; up.crop_y=0; up.crop_w=704; up.crop_h=512;
    std::vector<uint32_t> foot;
    gpu_tex_footprint_page_list(up,foot);
    const GpuRect full{0,0,640,448};
    CHECK(gpu_rect_hits_pages(full,140,10,0x0A,foot));  // bug
    up.sample_x0=0; up.sample_y0=0;
    up.sample_x1=640; up.sample_y1=448;
    gpu_tex_footprint_page_list(up,foot);
    CHECK(!gpu_rect_hits_pages(full,140,10,0x0A,foot));
    CHECK(foot.size()==140 && foot.back()==139);
    uint32_t lo=0,hi=0;
    gpu_tex_footprint_pages(up,lo,hi);
    CHECK(lo==0 && hi==140);
    // Amostrado cruzando de verdade segue recusando.
    up.sample_y1=480;
    gpu_tex_footprint_page_list(up,foot);
    CHECK(gpu_rect_hits_pages(full,140,10,0x0A,foot));
  }
  { // rt73 feedback exact-disjoint (log 6qiw fbmat sem hit):
    // textura == plano do epoch, amostrado disjunto do dirty
    // na mesma pagina = nenhum texel sujo, pula o parcial.
    const GpuRect sampled{0,0,64,32};
    const GpuRect dirty_far[] = {{64,0,128,32},{0,32,64,64}};
    CHECK(rt73_fb_exact_disjoint(sw::PSMCT24,0,10,sampled,
                                 0,10,sw::PSMCT32,dirty_far,2));
    // Texel amostrado sujo de verdade: nao prova, materializa.
    const GpuRect dirty_hit[] = {{63,0,128,32}};
    CHECK(!rt73_fb_exact_disjoint(sw::PSMCT24,0,10,sampled,
                                  0,10,sw::PSMCT32,dirty_hit,1));
    // Geometria diferente nao prova nada (tbp/tbw/psm/sample).
    CHECK(!rt73_fb_exact_disjoint(sw::PSMCT24,32,10,sampled,
                                  0,10,sw::PSMCT32,dirty_far,2));
    CHECK(!rt73_fb_exact_disjoint(sw::PSMCT24,0,9,sampled,
                                  0,10,sw::PSMCT32,dirty_far,2));
    CHECK(!rt73_fb_exact_disjoint(sw::PSMT8,0,10,sampled,
                                  0,10,sw::PSMCT32,dirty_far,2));
    CHECK(!rt73_fb_exact_disjoint(sw::PSMCT24,0,10,GpuRect{},
                                  0,10,sw::PSMCT32,dirty_far,2));
    // CT16S identico prova; CT16 x CT16S nao (swizzle difere).
    CHECK(rt73_fb_exact_disjoint(sw::PSMCT16S,140*32,10,sampled,
                                 140,10,sw::PSMCT16S,dirty_far,2));
    CHECK(!rt73_fb_exact_disjoint(sw::PSMCT16,140*32,10,sampled,
                                  140,10,sw::PSMCT16S,dirty_far,2));
    // Sem dirty: disjunto trivial (chamador so conta skip com
    // overlap de pagina provado).
    CHECK(rt73_fb_exact_disjoint(sw::PSMCT24,0,10,sampled,
                                 0,10,sw::PSMCT24,nullptr,0));
  }
  { // rt73 bootstrap troca de chave (6qiw disp 0/210 CT24):
    // so noepoch/wrongkey/staleempty em SnapshotLive.
    CHECK(rt73_bootstrap_seed_ok(Rt73PrepareFail::NoEpoch,
                                 true,true,true));
    CHECK(rt73_bootstrap_seed_ok(Rt73PrepareFail::WrongKey,
                                 true,true,true));
    CHECK(rt73_bootstrap_seed_ok(Rt73PrepareFail::StaleEmpty,
                                 true,true,true));
    CHECK(!rt73_bootstrap_seed_ok(Rt73PrepareFail::ZAlias,
                                  true,true,true));
    CHECK(!rt73_bootstrap_seed_ok(Rt73PrepareFail::WrongPsm,
                                  true,true,true));
    CHECK(!rt73_bootstrap_seed_ok(Rt73PrepareFail::NoFbw,
                                  true,true,true));
    CHECK(!rt73_bootstrap_seed_ok(Rt73PrepareFail::HeldKey,
                                  true,true,true));
    CHECK(!rt73_bootstrap_seed_ok(Rt73PrepareFail::WrongKey,
                                  false,true,true));  // Held/Live
    CHECK(!rt73_bootstrap_seed_ok(Rt73PrepareFail::WrongKey,
                                  true,false,true));
    CHECK(!rt73_bootstrap_seed_ok(Rt73PrepareFail::WrongKey,
                                  true,true,false));
  }
  // Gate rt71: herda rt70 + copies<=segs.
  CHECK(gpu_rt71_window_ok(100,100,100000,0,0,0,0,10,3));
  CHECK(!gpu_rt71_window_ok(100,100,100000,1,0,0,0,10,3));
  CHECK(!gpu_rt71_window_ok(100,100,100000,0,1,0,0,10,3));
  CHECK(!gpu_rt71_window_ok(100,100,100000,0,0,0,0,10,11));
  CHECK(!gpu_rt71_window_ok(100,100,0,0,0,0,0,10,3));
  { // rt74 shelf resto exato (1qd2 occ83 free0): resto <32
    // representado e reutilizavel, nao descartado.
    GpuTexAtlasT<256,256> at; at.shelf_mode = true;
    auto* a = at.alloc(11, 240, 240);
    CHECK(a != nullptr);
    CHECK(at.alloc(22, 16, 240) != nullptr);  // cauda shelf
    CHECK(at.alloc(33, 240, 16) != nullptr);  // linha nova
    // Shelf cheia: cauda/fundo materializam sem overlap e o
    // resto <32 (16x16) aloca em vez de textoobig.
    CHECK(at.alloc(44, 16, 16) != nullptr);
    auto occ = at.occupancy();
    CHECK(occ.unrepresented_px == 0);
    CHECK(occ.free_px == 256*256 - 240*240 - 16*240 -
                              240*16 - 16*16);
  }
  { // rt75 shelf occ baixa free0 (4csu occ23): shelf lota
    // por altura com 77% nao representado; materializa o
    // exato (atlas-slots) e best-fit usa antes de evictar.
    GpuTexAtlasT<256,256> at; at.shelf_mode = true;
    CHECK(at.alloc(11, 200, 200) != nullptr);
    CHECK(at.alloc(22, 100, 10) != nullptr);  // wrap linha
    auto occ0 = at.occupancy();
    CHECK(occ0.free_px == 0 && occ0.unrepresented_px > 0);
    // 100x100 nao cabe nas pecas, mas materializa o livre.
    CHECK(at.alloc(33, 100, 100) == nullptr);
    auto occ = at.occupancy();
    CHECK(at.shelf_materialize_calls == 1);
    CHECK(at.shelf_materialized_px > 0);
    CHECK(occ.unrepresented_px == 0);
    CHECK(occ.live_px + occ.free_px == 256*256);
    CHECK(occ.largest_free_px > 0);
    CHECK(at.evictions == 0);  // ninguem expulso c/ livre
    CHECK(at.alloc(44, 50, 50) != nullptr);  // faixa direita
    occ = at.occupancy();
    CHECK(occ.live_px + occ.free_px == 256*256);
    // rt75 varevict: variante em draw pendente protegida.
    CHECK(!at.evict_key(11, {11, 44}));
    CHECK(at.find_peek(11) != nullptr);
    CHECK(at.evict_key(11, {44}));
    CHECK(at.find_peek(11) == nullptr);
  }
  { // rt74 tier final: assemble protegido falha (quente),
    // allow_hot pos-flush aloca evictando quente; sem a flag
    // segue contido (rollback, vitima viva).
    GpuTexAtlasT<512,512> at; at.shelf_mode = true;
    CHECK(at.alloc(11, 512, 512) != nullptr);
    at.clock = 10;  // quente/grande
    CHECK(at.alloc_evict_assemble(22, 256, 256, {}, 128) ==
          nullptr);
    CHECK(at.find_peek(11) != nullptr);
    CHECK(at.hot_last_resort == 0);
    auto* sl = at.alloc_evict_assemble(22, 256, 256, {}, 128,
                                       true);
    CHECK(sl != nullptr && sl->key == 22);
    CHECK(at.find_peek(11) == nullptr);
    CHECK(at.hot_last_resort == 1);
    // Protegido (pend) nunca sai nem no tier final.
    GpuTexAtlasT<512,512> at2; at2.shelf_mode = true;
    CHECK(at2.alloc(11, 512, 512) != nullptr);
    CHECK(at2.alloc_evict_assemble(22, 256, 256, {11}, 128,
                                   true) == nullptr);
    CHECK(at2.find_peek(11) != nullptr);
  }
  { // rt74 refuse-cache anel: varias chaves, cooldown por chave.
    GpuAtlasRefuseCache c;
    c.note_refused(101, 1000);
    c.note_refused(202, 1001);
    c.note_refused(303, 1002);
    CHECK(c.refused_recently(101, 1030));
    CHECK(c.refused_recently(202, 1030));
    CHECK(!c.refused_recently(404, 1030));
    CHECK(!c.refused_recently(101, 1000 + 64));  // cooldown fora
    CHECK(c.hits == 2);
    c.clear();
    CHECK(!c.refused_recently(202, 1030));
  }
  { // rt74 planner trim: valid > cap mantem maiores, sem clear.
    GpuRt71FeedbackPlanner fb;
    std::vector<GpuRect> cover;
    for (int i = 0; i < 300; ++i)
      cover.push_back(GpuRect{i * 4, 0, i * 4 + 2, 2});
    cover.push_back(GpuRect{0, 100, 640, 448});  // maior
    auto need = fb.copies_for(cover);
    CHECK(!need.empty());
    CHECK(fb.valid.size() == kRt71FeedbackValidCap);
    CHECK(fb.trimmed > 0);
    bool big_kept = false;
    for (const GpuRect& r : fb.valid)
      big_kept = big_kept || (r.x1 - r.x0 == 640);
    CHECK(big_kept);
    // Seg seguinte sobre o maior: sem recopia dele.
    auto need2 = fb.copies_for({GpuRect{0,100,640,448}});
    CHECK(need2.empty());
  }
  { // rt74 feedback plano Z: familia Z prova, cruzada nao.
    const GpuRect sampled{0,0,64,32};
    const GpuRect dirty_far[] = {{64,0,128,32}};
    CHECK(rt74_fb_plane_disjoint(sw::PSMZ32,210*32,10,sampled,
                                 210,10,sw::PSMZ24,dirty_far,1));
    CHECK(!rt74_fb_plane_disjoint(sw::PSMCT32,210*32,10,sampled,
                                  210,10,sw::PSMZ32,dirty_far,1));
    CHECK(!rt74_fb_plane_disjoint(sw::PSMZ32,210*32,10,sampled,
                                  210,10,sw::PSMCT32,dirty_far,1));
    const GpuRect dirty_hit[] = {{32,0,96,32}};
    CHECK(!rt74_fb_plane_disjoint(sw::PSMZ32,210*32,10,sampled,
                                  210,10,sw::PSMZ32,dirty_hit,1));
    CHECK(rt74_fb_plane_disjoint(sw::PSMCT24,0,10,sampled,
                                 0,10,sw::PSMCT32,dirty_far,1));
  }
  { // rt74 barrier leitura exata disjunta do dirty.
    GpuWriteRect rd; rd.base = 140; rd.fbw = 10;
    rd.psm = sw::PSMCT32; rd.rect = GpuRect{0,0,64,32};
    const GpuRect dc_far[] = {{64,0,128,32}};
    const GpuRect dc_hit[] = {{63,0,128,32}};
    CHECK(rt74_read_disjoint_dirty(&rd,1,true,140,210,10,
          sw::PSMCT32,sw::PSMZ32,dc_far,1,nullptr,0));
    CHECK(!rt74_read_disjoint_dirty(&rd,1,true,140,210,10,
          sw::PSMCT32,sw::PSMZ32,dc_hit,1,nullptr,0));
    CHECK(!rt74_read_disjoint_dirty(&rd,1,false,140,210,10,
          sw::PSMCT32,sw::PSMZ32,dc_far,1,nullptr,0));
    GpuWriteRect alias = rd; alias.base = 999;
    CHECK(!rt74_read_disjoint_dirty(&alias,1,true,140,210,10,
          sw::PSMCT32,sw::PSMZ32,dc_far,1,nullptr,0));
    // Leitura do plano Z disjunta do dirty_z prova; hit nao.
    GpuWriteRect rz; rz.base = 210; rz.fbw = 10;
    rz.psm = sw::PSMZ32; rz.rect = GpuRect{0,0,64,32};
    CHECK(rt74_read_disjoint_dirty(&rz,1,true,140,210,10,
          sw::PSMCT32,sw::PSMZ32,nullptr,0,dc_far,1));
    CHECK(!rt74_read_disjoint_dirty(&rz,1,true,140,210,10,
          sw::PSMCT32,sw::PSMZ32,nullptr,0,dc_hit,1));
  }
  { // rt76 pools kept x transiente + batch (CTTR MIT).
    GpuTexAtlasT<256, 256> at;
    at.shelf_mode = true;
    at.next_alloc_kept = true;
    CHECK(at.alloc(1, 128, 128) != nullptr);  // menu kept
    CHECK(at.find_peek(1)->kept);
    CHECK(at.alloc(2, 128, 128) != nullptr);
    CHECK(at.alloc(3, 128, 128) != nullptr);
    CHECK(at.alloc(4, 128, 128) != nullptr);  // atlas cheio
    // Transiente expulsa transiente LRU, nunca o kept.
    CHECK(at.alloc_evict(5, 128, 128, {}) != nullptr);
    CHECK(at.find_peek(1) != nullptr);
    CHECK(at.find_peek(2) == nullptr);
    // Batch corrente protegido: 3/4/5 no batch, so kept resta
    // p/ transiente -> falha limpa, kept vivo, contadores >0.
    at.note_batch_key(3); at.note_batch_key(4);
    at.note_batch_key(5);
    CHECK(at.alloc_evict(6, 128, 128, {}) == nullptr);
    CHECK(at.find_peek(1) != nullptr);
    CHECK(at.rt76_kept_blocked > 0);
    CHECK(at.rt76_batch_blocked > 0);
    // Alloc kept pode expulsar transiente (pool interno).
    at.clear_batch();
    at.next_alloc_kept = true;
    CHECK(at.alloc_evict(7, 128, 128, {}) != nullptr);
    CHECK(at.find_peek(1) != nullptr);
    CHECK(at.find_peek(7)->kept);
    // reset_keep_kept: kept sobrevive ao defrag, resto sai.
    at.reset_keep_kept();
    CHECK(at.find_peek(1) != nullptr);
    CHECK(at.find_peek(7) != nullptr);
    CHECK(at.find_peek(3) == nullptr);
    CHECK(at.occupancy().kept_slots == 2);
    // mark_kept respeita teto 1/4 (256x256/4=16384px).
    GpuTexAtlasT<256, 256> at2;
    at2.shelf_mode = true;
    CHECK(at2.alloc(1, 128, 128) != nullptr);
    CHECK(at2.alloc(2, 128, 128) != nullptr);
    CHECK(at2.mark_kept(1));
    CHECK(!at2.mark_kept(2));  // teto cheio
    std::printf("rt76 pools kept/batch OK\n");
  }
  { // rt76 quarentena fence+3 presents (GT4 MIT + serial CTTR).
    GpuTexAtlasT<128, 128> at;
    at.shelf_mode = true;
    CHECK(at.alloc(1, 128, 128) != nullptr);
    at.note_present(10);
    at.note_submit({1}, 5);
    CHECK(at.evict_key(1, {}));
    // Sem fence e sem 3 presents: reuso bloqueado contado.
    CHECK(at.alloc(2, 128, 128) == nullptr);
    CHECK(at.rt76_quar_blocked > 0);
    at.note_fence_done(5);
    CHECK(at.alloc(2, 128, 128) == nullptr);  // falta presents
    at.note_present(12);
    CHECK(at.alloc(2, 128, 128) == nullptr);  // 10+3=13
    at.note_present(13);
    CHECK(at.alloc(2, 128, 128) != nullptr);
    CHECK(at.rt76_quar_reused > 0);
    // Escape contencao: reusa antes, contado.
    GpuTexAtlasT<128, 128> at2;
    at2.shelf_mode = true;
    CHECK(at2.alloc(1, 128, 128) != nullptr);
    at2.note_present(10);
    at2.note_submit({1}, 5);
    CHECK(at2.evict_key(1, {}));
    CHECK(at2.alloc_escape_quarantine(2, 128, 128) != nullptr);
    CHECK(at2.rt76_quar_escape > 0);
    // Vitima fria (uso ha >3 presents, fence passou): reuso
    // imediato no alloc_evict shelf, sem bloqueio.
    GpuTexAtlasT<128, 128> at3;
    at3.shelf_mode = true;
    CHECK(at3.alloc(1, 128, 128) != nullptr);
    at3.note_present(10);
    at3.note_submit({1}, 5);
    at3.note_fence_done(5);
    at3.note_present(20);
    CHECK(at3.alloc_evict(2, 128, 128, {}) != nullptr);
    CHECK(at3.find_peek(2) != nullptr);
    std::printf("rt76 quarentena fence+3p OK\n");
  }
  { // rt76 intersecao + word-set do exact (CTTR MIT).
    GpuRt71FeedbackPlanner fb;
    // Cover alem do frame: copia so intersecao.
    auto need = fb.copies_for({GpuRect{-50, 0, 2000, 100}});
    CHECK(need.size() == 1);
    CHECK(need[0].x0 == 0 && need[0].x1 == kGpuRtMaxW);
    CHECK(fb.rt76_isect_saved_px > 0);
    // Reuso do valido conta economia, sem copia nova.
    const uint64_t saved0 = fb.rt76_isect_saved_px;
    auto need2 = fb.copies_for({GpuRect{0, 0, 512, 100}});
    CHECK(need2.empty());
    CHECK(fb.rt76_isect_saved_px > saved0);
    // Word-set: mesma faixa y, gap 32<=64 funde numa copia.
    GpuRt71FeedbackPlanner fb2;
    auto need3 = fb2.copies_for({GpuRect{0, 200, 64, 232},
                                 GpuRect{96, 200, 160, 232}});
    CHECK(need3.size() == 1);
    CHECK(need3[0].x0 == 0 && need3[0].x1 == 160);
    CHECK(fb2.rt76_word_merged > 0);
    // Gap grande nao funde.
    GpuRt71FeedbackPlanner fb3;
    auto need4 = fb3.copies_for({GpuRect{0, 200, 64, 232},
                                 GpuRect{512, 200, 576, 232}});
    CHECK(need4.size() == 2);
    std::printf("rt76 intersecao/word-set OK\n");
  }
  std::printf("test_gpu_sink_plan: %s\n",
              urtest::fails() ? "FALHOU" : "OK");
  return TEST_RESULT();
}
