// tests/test_gif.cpp
#include <algorithm>
#include <cstring>
#include <vector>
#include <tuple>
#include <utility>
#include "check.hpp"
#include "demo/gif_scene.hpp"
#include "gs/gif_writer.hpp"
#include "gs/gs_core.hpp"
#include "gs/scanout.hpp"
#include "gs/sinks.hpp"
#include "gs/vram.hpp"
#include "util/crc32.hpp"

using namespace ur;
using namespace ur::gs;

static constexpr uint32_t SENT = 0xDEADBEEFu;
static constexpr uint32_t OFX = 2048u * 16u, OFY = 2048u * 16u;
static uint32_t s_rng = 777;
static uint32_t rnd() {
  s_rng = s_rng * 1664525u + 1013904223u;
  return s_rng >> 8;
}
static bool same(const Vram& a, const Vram& b) {
  return std::equal(a.data(), a.data() + kVramWords, b.data());
}
static GifWriter setup(uint32_t fbp, uint32_t fbw) {
  GifWriter w;
  gif_setup_frame(w, fbp, fbw, 640, 448, OFX, OFY);
  return w;
}
static void prim_verts(GifWriter& w, uint32_t prim, const std::vector<Vertex>& vs) {
  w.tag(static_cast<uint32_t>(vs.size()), true, true, prim, 0, 2, 0x51);
  for (const Vertex& v : vs) {
    w.rgbaq(v.c);
    w.xyz2(static_cast<uint32_t>(v.x + static_cast<int32_t>(OFX)),
           static_cast<uint32_t>(v.y + static_cast<int32_t>(OFY)), 0, false);
  }
}
static void run(Vram& v, const GifWriter& w, GsStats* out = nullptr) {
  GsCore g(v);
  g.feed(w.q.data(), w.qwords());
  if (out) *out = g.stats();
}
static const Scissor kFull{0, 0, 640, 448};

static void test_scene_via_gif() {
  const int W = demo::kW, H = demo::kH;
  LinearSink ref(W, H);
  demo::draw_block_test_scene(ref);
  const uint32_t crc_ref = util::crc32_words_le(ref.px.data(), ref.px.size(), 0xFF000000u);
  CHECK(crc_ref == 0xD1195719u);
  const struct { uint32_t fbp, fbw; } cfgs[] = {{0, 10}, {37, 12}};
  for (const auto& cfg : cfgs) {
    const std::vector<uint64_t> stream = demo::build_gif_scene(cfg.fbp, cfg.fbw);
    Vram v;
    GsCore g(v);
    g.feed(stream.data(), stream.size() / 2);
    CHECK(g.stats().unsupported_mask == 0);
    CHECK(g.stats().prims > 0);
    std::vector<uint32_t> out(static_cast<size_t>(W) * H);
    scanout_rgba(v, DispFb{cfg.fbp, cfg.fbw, W, H}, out.data(), W);
    CHECK(util::crc32_words_le(out.data(), out.size(), 0xFF000000u) == crc_ref);
    Vram v2;
    GsCore g2(v2);
    size_t pos = 0;
    const size_t n = stream.size() / 2;
    while (pos < n) {
      size_t c = 1 + rnd() % 97;
      if (pos + c > n) c = n - pos;
      g2.feed(stream.data() + 2 * pos, c);
      pos += c;
    }
    CHECK(same(v, v2));
  }
}

static void test_prim_types() {
  const Rgba8 R{255, 0, 0, 255}, G{0, 255, 0, 255}, B{0, 0, 255, 255}, Y{255, 255, 0, 255};
  const Vertex v0{fx(10), fx(10), R}, v1{fx(100) + 3, fx(12), G},
               v2{fx(14), fx(60) + 5, B}, v3{fx(105), fx(64), Y};

  {
    GifWriter w = setup(0, 10);
    prim_verts(w, 4u | 8u, {v0, v1, v2, v3});
    Vram a, b;
    a.clear(SENT); b.clear(SENT);
    run(a, w);
    VramSink s{&b, 0, 10};
    fill_triangle(s, v0, v1, v2, kFull);
    fill_triangle(s, v1, v2, v3, kFull);
    CHECK(same(a, b));
  }
  {
    GifWriter w = setup(0, 10);
    prim_verts(w, 5u | 8u, {v0, v1, v2, v3});
    Vram a, b;
    a.clear(SENT); b.clear(SENT);
    run(a, w);
    VramSink s{&b, 0, 10};
    fill_triangle(s, v0, v1, v2, kFull);
    fill_triangle(s, v0, v2, v3, kFull);
    CHECK(same(a, b));
  }
  {
    GifWriter w = setup(0, 10);
    prim_verts(w, 3u, {v0, v1, v2});
    Vram a, b;
    a.clear(SENT); b.clear(SENT);
    run(a, w);
    VramSink s{&b, 0, 10};
    fill_triangle(s, Vertex{v0.x, v0.y, B}, Vertex{v1.x, v1.y, B}, Vertex{v2.x, v2.y, B}, kFull);
    CHECK(same(a, b));
  }
  {
    GifWriter w = setup(0, 10);
    w.tag(3, true, true, 3u | 8u, 0, 2, 0x51);
    for (int i = 0; i < 3; ++i) {
      const Vertex& v = (i == 0) ? v0 : (i == 1 ? v1 : v2);
      w.rgbaq(v.c);
      w.xyz2(static_cast<uint32_t>(v.x + static_cast<int32_t>(OFX)),
             static_cast<uint32_t>(v.y + static_cast<int32_t>(OFY)), 0, i == 2);
    }
    Vram a, b;
    a.clear(SENT); b.clear(SENT);
    GsStats st;
    run(a, w, &st);
    CHECK(same(a, b));
    CHECK(st.prims == 0);
  }
  {
    GifWriter w = setup(0, 10);
    prim_verts(w, 3u | 8u | 16u, {v0, v1, v2});
    Vram a, b;
    a.clear(SENT); b.clear(SENT);
    GsStats st;
    run(a, w, &st);
    CHECK(same(a, b));
    CHECK(st.unsupported_prims == 1);
    CHECK((st.unsupported_mask & U_TME) != 0);
  }
  {
    GifWriter w = setup(0, 10);
    w.ad_begin(1);
    w.ad(R_PRIM, 3u | 8u);
    w.tag(3, true, false, 0, 1, 2, 0x51);
    const Vertex vs[3] = {v0, v1, v2};
    for (const Vertex& v : vs) {
      w.q.push_back(static_cast<uint64_t>(v.c.r) | (static_cast<uint64_t>(v.c.g) << 8) |
                    (static_cast<uint64_t>(v.c.b) << 16) | (static_cast<uint64_t>(v.c.a) << 24));
      w.q.push_back(static_cast<uint64_t>(v.x + static_cast<int32_t>(OFX)) |
                    (static_cast<uint64_t>(v.y + static_cast<int32_t>(OFY)) << 16));
    }
    Vram a, b;
    a.clear(SENT); b.clear(SENT);
    run(a, w);
    VramSink s{&b, 0, 10};
    fill_triangle(s, v0, v1, v2, kFull);
    CHECK(same(a, b));
  }
}

static void test_transfers() {
  const uint32_t rrw = 37, rrh = 13, dsax = 5, dsay = 9;
  const size_t npx = static_cast<size_t>(rrw) * rrh;
  std::vector<uint32_t> img(((npx + 3) / 4) * 4, 0u);
  for (size_t i = 0; i < npx; ++i) img[i] = rnd() & 0x00FFFFFFu;
  GifWriter w;
  gif_setup_frame(w, 0, 10, 640, 448, OFX, OFY);
  w.ad_begin(4);
  w.ad(R_BITBLTBUF, (static_cast<uint64_t>(10) << 48));
  w.ad(R_TRXPOS, (static_cast<uint64_t>(dsax) << 32) | (static_cast<uint64_t>(dsay) << 48));
  w.ad(R_TRXREG, static_cast<uint64_t>(rrw) | (static_cast<uint64_t>(rrh) << 32));
  w.ad(R_TRXDIR, 0);
  w.tag(static_cast<uint32_t>(img.size() / 4), true, false, 0, 2, 0, 0);
  for (size_t i = 0; i < img.size(); i += 4) {
    w.q.push_back(static_cast<uint64_t>(img[i]) | (static_cast<uint64_t>(img[i + 1]) << 32));
    w.q.push_back(static_cast<uint64_t>(img[i + 2]) | (static_cast<uint64_t>(img[i + 3]) << 32));
  }

  Vram v;
  v.clear(SENT);
  GsStats st;
  run(v, w, &st);
  CHECK(st.unsupported_xfers == 0);
  CHECK(st.stray_image_qwords == 0);
  size_t bad = 0, touched = 0;
  for (uint32_t i = 0; i < npx; ++i)
    if (v.data()[addr_ct32(0, 10, dsax + i % rrw, dsay + i / rrw)] != img[i]) ++bad;
  for (uint32_t k = 0; k < kVramWords; ++k)
    if (v.data()[k] != SENT) ++touched;
  CHECK(bad == 0);
  CHECK(touched == npx);

  GifWriter c;
  c.ad_begin(4);
  c.ad(R_BITBLTBUF, (static_cast<uint64_t>(10) << 16) | (static_cast<uint64_t>(32 * 60) << 32) |
                        (static_cast<uint64_t>(10) << 48));
  c.ad(R_TRXPOS, static_cast<uint64_t>(dsax) | (static_cast<uint64_t>(dsay) << 16));
  c.ad(R_TRXREG, static_cast<uint64_t>(rrw) | (static_cast<uint64_t>(rrh) << 32));
  c.ad(R_TRXDIR, 2);
  GsStats st2;
  run(v, c, &st2);
  CHECK(st2.unsupported_xfers == 0);
  size_t bad2 = 0;
  for (uint32_t i = 0; i < npx; ++i)
    if (v.data()[addr_ct32(60, 10, i % rrw, i / rrw)] != img[i]) ++bad2;
  CHECK(bad2 == 0);

  GifWriter u;
  u.ad_begin(4);
  u.ad(R_BITBLTBUF, (static_cast<uint64_t>(10) << 48) | (static_cast<uint64_t>(2) << 56));
  u.ad(R_TRXPOS, 0);
  u.ad(R_TRXREG, 8 | (static_cast<uint64_t>(8) << 32));
  u.ad(R_TRXDIR, 0);
  u.tag(8, true, false, 0, 2, 0, 0);
  for (int i = 0; i < 8; ++i) {
    u.q.push_back(0x1111111122222222ull);
    u.q.push_back(0x3333333344444444ull);
  }
  Vram z;
  z.clear(SENT);
  GsStats st3;
  run(z, u, &st3);
  // E10 (Gemini): DPSM CT16 agora e suportado via xfer.hpp; a
  // transferencia escreve na VRAM em vez de cair em unsupported.
  CHECK(st3.unsupported_xfers == 0);
  CHECK((st3.unsupported_mask & U_XFER_PSM) == 0);
  CHECK(st3.stray_image_qwords == 0);
  Vram z2;
  z2.clear(SENT);
  CHECK(!same(z, z2));
}

// Filme (CSC/IPU -> VRAM -> quad): tiles 16x16 CT32 via BITBLTBUF/TRXREG/IMAGE
// em tbp11200 e quad sprite full-screen com UV PACKED (descritor 3: U em
// bits 0..13, V em bits 32..45 do qword — diferente do registrador UV A+D,
// V em bits 16..29). Com o decode A+D no caminho PACKED, v era sempre 0 e o
// quad amostrava so a linha 0 da textura (barra preta do filme: ct32_nz=0
// em 25,5M amostras no Eden, present90). Linha 0 preta aqui de proposito.
static void test_movie_quad_packed_uv() {
  GifWriter w;
  w.ad_begin(5);
  w.ad(R_FRAME_1, 0 | (10ull << 16) | (1ull << 24));  // fbp0 fbw10 CT24
  w.ad(R_XYOFFSET_1, static_cast<uint64_t>(OFX) | (static_cast<uint64_t>(OFY) << 32));
  w.ad(R_SCISSOR_1, (639ull << 16) | (447ull << 48));
  w.ad(R_TEX0_1, 11200ull | (10ull << 14) | (10ull << 26) | (10ull << 30));
  w.ad(R_TEST_1, 0);
  for (int ty = 0; ty < 448; ty += 16)
    for (int tx = 0; tx < 640; tx += 16) {
      w.tag(4, true, false, 0, 0, 1, 0xE);  // setup guest: nloop4 nreg1 A+D
      w.ad(R_BITBLTBUF, (11200ull << 32) | (10ull << 48));
      w.ad(R_TRXPOS, (static_cast<uint64_t>(tx) << 32) | (static_cast<uint64_t>(ty) << 48));
      w.ad(R_TRXREG, 16 | (16ull << 32));
      w.ad(R_TRXDIR, 0);
      w.tag(64, true, false, 0, 2, 0, 0);  // IMAGE 16x16 CT32
      for (int i = 0; i < 256; i += 4) {
        uint32_t px[4];
        for (int k = 0; k < 4; ++k) {
          const int x = tx + (i + k) % 16, y = ty + (i + k) / 16;
          px[k] = y == 0 ? 0x80000000u
                         : 0x80000000u | (static_cast<uint32_t>((x + 1) & 255) << 16) |
                               (static_cast<uint32_t>((y + 1) & 255) << 8) | 0x40u;
        }
        w.q.push_back(px[0] | (static_cast<uint64_t>(px[1]) << 32));
        w.q.push_back(px[2] | (static_cast<uint64_t>(px[3]) << 32));
      }
    }
  // Quad sprite PACKED [UV, RGBAQ, XYZ2], PRIM via PRE (sprite|TME|FST).
  w.tag(2, true, true, 6u | (1u << 4) | (1u << 8), 0, 3, 0x513);
  auto vert = [&](int x, int y, int u, int v) {
    w.q.push_back(static_cast<uint64_t>(u << 4) | (static_cast<uint64_t>(v << 4) << 32));
    w.q.push_back(0);
    w.rgbaq(Rgba8{128, 128, 128, 128});
    w.xyz2(static_cast<uint32_t>(OFX + (x << 4)), static_cast<uint32_t>(OFY + (y << 4)), 0, false);
  };
  vert(0, 0, 0, 0);
  vert(640, 448, 640, 448);

  Vram v;
  v.clear(0);
  GsCore g(v);
  g.set_strict_golden_compat(false);
  g.feed(w.q.data(), w.qwords());
  g.flush_pending_copy();  // copia fullscreen diferida materializa no Present
  const GsStats& st = g.stats();
  CHECK(st.xfers == 1120);
  CHECK(st.unsupported_xfers == 0);
  CHECK(st.stray_image_qwords == 0);
  CHECK(st.lt_u1 == 640 && st.lt_v1 == 448);
  // sprite CT32->CT24 agora vai pelo fast/direto bandado (22/12),
  // nao amostra mais pelo pipe generico: ct32_samples nao conta.
  CHECK(st.sprite_px >= 640u * 448u);
  // Copia linear de paginas (meta <=33ms): quad 1:1 alinhado CT32->CT24
  // tem que disparar e dar o pixel exato do padrao (x=100,y=100:
  // r=0x40 g=101 b=101), nao so "nao-zero".
  CHECK(st.linear_copy_px >= 640u * 448u);
  CHECK((sw::read_px(v.data(), sw::PSMCT24, 0, 10, 100, 100) & 0xFFFFFFu) ==
        (0x40u | (101u << 8) | (101u << 16)));
  CHECK((sw::read_px(v.data(), sw::PSMCT24, 0, 10, 639, 447) & 0xFFFFFFu) ==
        (0x40u | (192u << 8) | (128u << 16)));
  CHECK((sw::read_px(v.data(), sw::PSMCT24, 0, 10, 320, 224) & 0xFFFFFFu) != 0);
}

// IMAGE dividido em varias tags GIF (transferencia continua entre tags;
// NLOOP max 32767 qwords obriga dividir frame grande) e HWREG (escrita de
// 64 bits = 8 bytes de imagem, nao um qword com metade zerada).
static void test_image_split_and_hwreg() {
  GifWriter w;
  w.ad_begin(4);
  w.ad(R_BITBLTBUF, (11200ull << 32) | (10ull << 48));
  w.ad(R_TRXPOS, 0);
  w.ad(R_TRXREG, 16 | (16ull << 32));
  w.ad(R_TRXDIR, 0);
  w.tag(32, false, false, 0, 2, 0, 0);
  for (int i = 0; i < 128; i += 4) {
    w.q.push_back(0x80000040ull | (0x80000041ull << 32));
    w.q.push_back(0x80000042ull | (0x80000043ull << 32));
  }
  w.tag(32, true, false, 0, 2, 0, 0);
  for (int i = 0; i < 128; i += 4) {
    w.q.push_back(0x80000050ull | (0x80000051ull << 32));
    w.q.push_back(0x80000052ull | (0x80000053ull << 32));
  }
  // HWREG: 4x2 CT32 em dbp11300, 4 escritas A+D de 64 bits (2 px cada).
  w.ad_begin(4);
  w.ad(R_BITBLTBUF, (11300ull << 32) | (1ull << 48));
  w.ad(R_TRXPOS, 0);
  w.ad(R_TRXREG, 4 | (2ull << 32));
  w.ad(R_TRXDIR, 0);
  w.ad_begin(4);
  for (int i = 0; i < 4; ++i)
    w.ad(R_HWREG, (0x80000060ull + i * 2) | ((0x80000061ull + i * 2) << 32));

  Vram v;
  v.clear(0);
  GsStats st;
  run(v, w, &st);
  CHECK(st.stray_image_qwords == 0);
  size_t bad = 0;
  for (uint32_t y = 0; y < 16; ++y)
    for (uint32_t x = 0; x < 16; ++x)
      if ((sw::read_px(v.data(), sw::PSMCT32, 11200, 10, x, y) & 0xFFu) == 0) ++bad;
  CHECK(bad == 0);  // metade de baixo (2a tag IMAGE) tambem chegou
  for (uint32_t i = 0; i < 8; ++i)
    CHECK(sw::read_px(v.data(), sw::PSMCT32, 11300, 1, i % 4, i / 4) == 0x80000060u + i);
}

// Descritores PACKED restantes: TEX0_1 (6) nao pode ser ignorado e o Q do
// ST PACKED (hi do qword) nao pode ser apagado pelo RGBAQ PACKED seguinte.
static void test_packed_tex0_and_st_q() {
  GifWriter w;
  w.ad_begin(3);
  w.ad(R_FRAME_1, 0 | (10ull << 16) | (1ull << 24));
  w.ad(R_XYOFFSET_1, static_cast<uint64_t>(OFX) | (static_cast<uint64_t>(OFY) << 32));
  w.ad(R_SCISSOR_1, (639ull << 16) | (447ull << 48));
  // TEX0_1 via descritor PACKED 6: tbp11200 tbw10 psm0 tw6 th6.
  w.tag(1, true, false, 0, 0, 1, 0x6);
  w.q.push_back(11200ull | (10ull << 14) | (6ull << 26) | (6ull << 30));
  w.q.push_back(0);
  // Sprite ST (FST=0) PACKED [ST, RGBAQ, XYZ2]: s/t 0..1 com q=2 no 2o
  // vertice -> u/v finais = (1/2)*64 = 32.
  w.ad_begin(1);
  w.ad(R_PRIM, 6u | (1u << 4));
  w.tag(2, true, false, 0, 0, 3, 0x512);
  auto vert = [&](int x, int y, float s, float t, float q) {
    uint32_t sb, tb, qb;
    std::memcpy(&sb, &s, 4);
    std::memcpy(&tb, &t, 4);
    std::memcpy(&qb, &q, 4);
    w.q.push_back(sb | (static_cast<uint64_t>(tb) << 32));
    w.q.push_back(qb);
    w.rgbaq(Rgba8{128, 128, 128, 128});
    w.xyz2(static_cast<uint32_t>(OFX + (x << 4)), static_cast<uint32_t>(OFY + (y << 4)), 0, false);
  };
  vert(0, 0, 0.0f, 0.0f, 1.0f);
  vert(64, 64, 1.0f, 1.0f, 2.0f);

  Vram v;
  v.clear(0);
  GsCore g(v);
  g.set_strict_golden_compat(false);
  g.feed(w.q.data(), w.qwords());
  CHECK(g.tex0(0).tbp0 == 11200);
  CHECK(g.stats().lt_u1 == 32 && g.stats().lt_v1 == 32);
}


// Sprite direto (22/12) == pipe generico pixel a pixel: CT32, T4,
// CT24 dst, Z16/Z16S, fonte CT16S/T8H/T4HH e sem TME (buracos do
// generico 528k px/present eden-hud3), abe+atest+ztest/zwrite,
// sprite grande (bandas ligadas). Modos 7-10 (templado 22/12 noite):
// dst CT16S, Simple (blend-id+atest off), fbmsk, fonte T8.
static void test_sprite_direct_equiv() {
  for (int mode = 0; mode < 12; ++mode) {
    GifWriter w;
    w.ad_begin(8);
    // mode2: destino CT24 (copia fullscreen combate) psm=1<<24
    // mode7: dst CT16S; mode9: fbmsk parcial
    // mode11: copia linear estado completo (alinhado 640x448, dst
    // CT24+fbmsk, blend/atest/z, tbw12!=fbw10) == generico
    w.ad(R_FRAME_1, (10ull << 16) | (mode == 2 || mode == 11 ? (1ull << 24) : mode == 7 ? (0xAull << 24) : 0ull) |
                    (mode == 9 || mode == 11 ? (0xFF00FF00ull << 32) : 0ull));
    w.ad(R_XYOFFSET_1, static_cast<uint64_t>(OFX) | (static_cast<uint64_t>(OFY) << 32));
    w.ad(R_SCISSOR_1, (639ull << 16) | (447ull << 48));
    // zbp140, zmsk0; nibble Z: 1=Z24 2=Z16 0xA=Z16S
    w.ad(R_ZBUF_1, 140ull | ((mode == 3 || mode == 5 ? 0xAull
                              : mode == 4 || mode == 6 ? 2ull : 1ull) << 24));
    // TEST: ate=1, atest=GREATER(6?) -> ver decode; zte=1 ztst=GEQUAL(2)
    // mode8: atest off + ALPHA=0 (blend identidade c/ ABE) = Simple templado
    w.ad(R_TEST_1, (mode == 8 ? 0ull : 1ull | (6ull << 1) | (40ull << 4)) | (1ull << 16) | (2ull << 17));
    w.ad(R_ALPHA_1, mode == 8 ? 0ull : 0x44ull);           // blend padrao combate
    if (mode == 1 || mode == 3 || mode == 6 || mode == 10)  // T4/T8H/T4HH/T8 cbp13456 cld1
      w.ad(R_TEX0_1, 13440ull | (2ull << 14) |
                     ((mode == 1 ? 0x14ull : mode == 3 ? 0x1Bull : mode == 10 ? 0x13ull : 0x2Cull) << 20) |
                     (7ull << 26) | (6ull << 30) | (1ull << 34) |
                     (13456ull << 37) | (1ull << 61));
    else if (mode == 4)  // fonte CT16S tbp13440 tbw2
      w.ad(R_TEX0_1, 13440ull | (2ull << 14) | (0x0Aull << 20) | (7ull << 26) |
                     (6ull << 30) | (1ull << 34));
    else if (mode == 11)  // TEX0 CT32 tbp10240(pag320) tbw12 tw10 th10 tcc1
      w.ad(R_TEX0_1, 10240ull | (12ull << 14) | (10ull << 26) | (10ull << 30) | (1ull << 34));
    else            // TEX0 CT32 tbp11200 tbw10 tw10 th10 tcc1 tfx0
      w.ad(R_TEX0_1, 11200ull | (10ull << 14) | (10ull << 26) | (10ull << 30) | (1ull << 34));
    w.ad(R_TEXFLUSH, 0);
    // sprite PACKED [UV,RGBAQ,XYZ2] prim sprite|TME|FST|ABE
    // (mode5 sem TME: cor constante)
    w.tag(2, true, true, 6u | (mode == 5 ? 0u : (1u << 4)) | (1u << 6) | (1u << 8), 0, 3, 0x513);
    auto vert = [&](int x, int y, int u, int v, uint32_t z) {
      w.q.push_back(static_cast<uint64_t>(u << 4) | (static_cast<uint64_t>(v << 4) << 32));
      w.q.push_back(0);
      w.rgbaq(Rgba8{100, 150, 200, 90});
      w.xyz2(static_cast<uint32_t>(OFX + (x << 4)), static_cast<uint32_t>(OFY + (y << 4)), z, false);
    };
    if (mode == 11) { vert(0, 0, 0, 0, 0x800000); vert(640, 448, 640, 448, 0x800000); }
    else {
      vert(10, 20, 0, 0, 0x800000);
      vert(400, 300, (mode == 1 || mode == 3 || mode == 4 || mode == 6 || mode == 10) ? 128 : 640,
           (mode == 1 || mode == 3 || mode == 4 || mode == 6 || mode == 10) ? 64 : 448, 0x800000);
    }
    Vram a, b;
    for (Vram* v : {&a, &b}) {
      v->clear(0x3F201008u);
      // textura + CLUT + Z pre-preenchidos identicos
      for (uint32_t i = 0; i < 200000; ++i) v->data()[(11200u * 64u + i) & (kVramWords - 1u)] = 0x80000000u | (i * 2654435761u >> 8);
      for (uint32_t i = 0; i < 512; ++i) v->data()[(13456u * 64u + i) & (kVramWords - 1u)] = 0x80000000u | ((i * 37u) & 0xFFFFFFu);
      for (uint32_t i = 0; i < 300000; ++i) v->data()[(140u * 2048u + i) & (kVramWords - 1u)] = (i * 40503u) & 0xFFFFFFu;
    }
    GsCore ga(a), gb(b);
    ga.set_strict_golden_compat(false);
    gb.set_strict_golden_compat(false);
    gb.set_sprite_direct_enabled(false);
    ga.feed(w.q.data(), w.qwords());
    gb.feed(w.q.data(), w.qwords());
    CHECK(ga.stats().sprite_direct_px > 0);
    if (mode == 11) CHECK(ga.stats().linear_copy_px >= 640u * 448u);
    CHECK(gb.stats().sprite_direct_px == 0);
    if (!same(a, b)) {
      for (uint32_t i = 0; i < kVramWords; ++i)
        if (a.data()[i] != b.data()[i]) {
          std::printf("mode=%d diff word=%u a=%08x b=%08x\n", mode, i, a.data()[i], b.data()[i]);
          break;
        }
    }
    CHECK(same(a, b));
  }
}

// CLAMP REGION_REPEAT (regressao 22/12 boneco/mapa sem textura):
// MINU/MINV = mascara, MAXU/MAXV = origem do sub-retangulo no atlas,
// coordenada = (v & MIN) | MAX. Invertido amostava texel quase
// constante (cor chapada). Sprite UV 0..64 tem que ler atlas
// (128..192, 64..128).
static void test_clamp_region_repeat() {
  GifWriter w;
  w.ad_begin(6);
  w.ad(R_FRAME_1, 10ull << 16);  // fbp0 fbw10 CT32
  w.ad(R_XYOFFSET_1, static_cast<uint64_t>(OFX) | (static_cast<uint64_t>(OFY) << 32));
  w.ad(R_SCISSOR_1, (639ull << 16) | (447ull << 48));
  w.ad(R_TEX0_1, 11200ull | (10ull << 14) | (10ull << 26) | (10ull << 30) | (1ull << 34));
  // WMS=WMT=3, MINU=MINV=63 (mascara), MAXU=128, MAXV=64 (origem)
  w.ad(R_CLAMP_1, 3ull | (3ull << 2) | (63ull << 4) | (128ull << 14) |
                      (63ull << 24) | (64ull << 34));
  w.ad(R_TEXFLUSH, 0);
  w.tag(2, true, true, 6u | (1u << 4) | (1u << 8), 0, 3, 0x513);
  auto vert = [&](int x, int y, int u, int v) {
    w.q.push_back(static_cast<uint64_t>(u << 4) | (static_cast<uint64_t>(v << 4) << 32));
    w.q.push_back(0);
    w.rgbaq(Rgba8{128, 128, 128, 128});
    w.xyz2(static_cast<uint32_t>(OFX + (x << 4)), static_cast<uint32_t>(OFY + (y << 4)), 0, false);
  };
  vert(0, 0, 0, 0);
  vert(64, 64, 64, 64);
  Vram v;
  v.clear(0);
  for (uint32_t y = 0; y < 192; ++y)
    for (uint32_t x = 0; x < 256; ++x)
      sw::write_px(v.data(), sw::PSMCT32, 11200, 10, x, y,
                   0x80000000u | (x & 0xFFu) | ((y & 0xFFu) << 8));
  GsCore g(v);
  g.set_strict_golden_compat(false);
  g.feed(w.q.data(), w.qwords());
  // tela (10,20) <- atlas (128+10, 64+20); tela (63,63) <- (191,127)
  CHECK((sw::read_px(v.data(), sw::PSMCT32, 0, 10, 10, 20) & 0xFFFFFFu) ==
        (138u | (84u << 8)));
  CHECK((sw::read_px(v.data(), sw::PSMCT32, 0, 10, 63, 63) & 0xFFFFFFu) ==
        (191u | (127u << 8)));
  CHECK((sw::read_px(v.data(), sw::PSMCT32, 0, 10, 0, 0) & 0xFFFFFFu) ==
        (128u | (64u << 8)));
}

// Dedup provado: mesmo sprite 2x sem trabalho entre = 2a execucao
// pulada (dedup_skip_px>0, VRAM igual a 1 execucao); apos um tri
// (work_seq muda) o sprite executa de novo.
static void test_sprite_dedup() {
  auto build = [](int sprites, bool tri_between) {
    GifWriter w;
    w.ad_begin(5);
    w.ad(R_FRAME_1, 10ull << 16);
    w.ad(R_XYOFFSET_1, static_cast<uint64_t>(OFX) | (static_cast<uint64_t>(OFY) << 32));
    w.ad(R_SCISSOR_1, (639ull << 16) | (447ull << 48));
    w.ad(R_TEX0_1, 11200ull | (10ull << 14) | (10ull << 26) | (10ull << 30) | (1ull << 34));
    w.ad(R_TEXFLUSH, 0);
    for (int i = 0; i < sprites; ++i) {
      if (tri_between && i == 1) {  // tri sem textura longe do sprite
        w.tag(3, true, true, 3u, 0, 2, 0x51);
        for (int k = 0; k < 3; ++k) {
          w.rgbaq(Rgba8{255, 0, 0, 128});
          w.xyz2(static_cast<uint32_t>(OFX + ((500 + k * 10) << 4)),
                 static_cast<uint32_t>(OFY + (400 << 4)), 0, false);
        }
      }
      w.tag(2, true, true, 6u | (1u << 4) | (1u << 8), 0, 3, 0x513);
      auto vert = [&](int x, int y, int u, int v) {
        w.q.push_back(static_cast<uint64_t>(u << 4) | (static_cast<uint64_t>(v << 4) << 32));
        w.q.push_back(0);
        w.rgbaq(Rgba8{128, 128, 128, 128});
        w.xyz2(static_cast<uint32_t>(OFX + (x << 4)), static_cast<uint32_t>(OFY + (y << 4)), 0, false);
      };
      vert(0, 0, 0, 0);
      vert(128, 128, 128, 128);
    }
    return w;
  };
  auto run = [&](GifWriter w) {
    Vram v; v.clear(0);
    for (uint32_t i = 0; i < 100000; ++i)
      v.data()[(11200u * 64u + i) & (kVramWords - 1u)] = 0x80000000u | (i & 0xFFFFFFu);
    GsCore g(v); g.set_strict_golden_compat(false);
    g.feed(w.q.data(), w.qwords());
    return std::pair<Vram, uint64_t>(std::move(v), g.stats().dedup_skip_px);
  };
  auto one = run(build(1, false));
  auto two = run(build(2, false));
  auto tri = run(build(2, true));
  CHECK(one.second == 0);
  CHECK(two.second == 128u * 128u);
  CHECK(same(one.first, two.first));
  CHECK(tri.second == 0);
}

// HUD branco (22/12, eden-hud3 clutforce=162516/16047): no GS o
// buffer CLUT so carrega em escrita TEX0/TEX2 com CLD permitindo;
// TEXFLUSH/epoch forcando reload no draw lia VRAM ja reusada por
// outra textura (cbp reciclado) e a barra BRAD virava branca.
// Buffer e autoridade: TEXFLUSH sozinho NAO recarrega; reescrever
// TEX0 cld=1 recarrega; CLD=4 com cbp==CBP0 nao recarrega.
static void test_clut_buffer_authority() {
  auto sprite_at = [](GifWriter& w, int x0) {
    w.tag(2, true, true, 6u | (1u << 4) | (1u << 8), 0, 3, 0x513);
    auto vert = [&](int x, int y, int u, int v) {
      w.q.push_back(static_cast<uint64_t>(u << 4) | (static_cast<uint64_t>(v << 4) << 32));
      w.q.push_back(0);
      w.rgbaq(Rgba8{128, 128, 128, 128});
      w.xyz2(static_cast<uint32_t>(OFX + (x << 4)), static_cast<uint32_t>(OFY + (y << 4)), 0, false);
    };
    vert(x0, 0, 0, 0);
    vert(x0 + 64, 64, 64, 64);
  };
  GifWriter w;
  w.ad_begin(5);
  w.ad(R_FRAME_1, 10ull << 16);
  w.ad(R_XYOFFSET_1, static_cast<uint64_t>(OFX) | (static_cast<uint64_t>(OFY) << 32));
  w.ad(R_SCISSOR_1, (639ull << 16) | (447ull << 48));
  w.ad(R_TEX0_1, 13440ull | (2ull << 14) | (0x14ull << 20) | (7ull << 26) | (6ull << 30) |
                 (1ull << 34) | (13456ull << 37) | (1ull << 61));
  w.ad(R_TEXFLUSH, 0);
  sprite_at(w, 0);
  Vram v; v.clear(0);
  for (uint32_t i = 0; i < 100000; ++i) v.data()[(13440u * 64u + i) & (kVramWords - 1u)] = 0x11111111u;
  for (uint32_t i = 0; i < 512; ++i) v.data()[(13456u * 64u + i) & (kVramWords - 1u)] = 0x80FF0000u;  // azul
  GsCore g(v); g.set_strict_golden_compat(false);
  g.feed(w.q.data(), w.qwords());
  CHECK((sw::read_px(v.data(), sw::PSMCT32, 0, 10, 10, 10) & 0xFFFFFFu) == 0xFF0000u);
  for (uint32_t i = 0; i < 512; ++i) v.data()[(13456u * 64u + i) & (kVramWords - 1u)] = 0x8000FF00u;  // verde
  GifWriter w2;
  w2.ad_begin(1);
  w2.ad(R_TEXFLUSH, 0);
  sprite_at(w2, 100);
  g.feed(w2.q.data(), w2.qwords());
  // TEXFLUSH nao recarrega CLUT: segue azul do buffer.
  CHECK((sw::read_px(v.data(), sw::PSMCT32, 0, 10, 110, 10) & 0xFFFFFFu) == 0xFF0000u);
  // Reescrever TEX0 cld=1 recarrega da VRAM (verde), mesmo valor.
  GifWriter w2b;
  w2b.ad_begin(1);
  w2b.ad(R_TEX0_1, 13440ull | (2ull << 14) | (0x14ull << 20) | (7ull << 26) | (6ull << 30) |
                 (1ull << 34) | (13456ull << 37) | (1ull << 61));
  sprite_at(w2b, 300);
  g.feed(w2b.q.data(), w2b.qwords());
  CHECK((sw::read_px(v.data(), sw::PSMCT32, 0, 10, 310, 10) & 0xFFFFFFu) == 0x00FF00u);
  // CLD=0: TEXFLUSH/epoch nao recarrega da VRAM (buffer e autoridade).
  // VRAM vira branco, TEX0 cld=0 + TEXFLUSH: sprite segue verde.
  for (uint32_t i = 0; i < 512; ++i) v.data()[(13456u * 64u + i) & (kVramWords - 1u)] = 0x80FFFFFFu;
  GifWriter w3;
  w3.ad_begin(2);
  w3.ad(R_TEX0_1, 13440ull | (2ull << 14) | (0x14ull << 20) | (7ull << 26) | (6ull << 30) |
                 (1ull << 34) | (13456ull << 37));  // cld=0
  w3.ad(R_TEXFLUSH, 0);
  sprite_at(w3, 200);
  g.feed(w3.q.data(), w3.qwords());
  CHECK((sw::read_px(v.data(), sw::PSMCT32, 0, 10, 210, 10) & 0xFFFFFFu) == 0x00FF00u);
  // CLD=2 carrega e copia cbp p/ CBP0 (VRAM branca -> branco);
  // depois VRAM azul + TEX0 cld=4 (cbp==CBP0) + TEXFLUSH: nao
  // recarrega, segue branco do buffer.
  GifWriter w4;
  w4.ad_begin(1);
  w4.ad(R_TEX0_1, 13440ull | (2ull << 14) | (0x14ull << 20) | (7ull << 26) | (6ull << 30) |
                 (1ull << 34) | (13456ull << 37) | (2ull << 61));
  sprite_at(w4, 400);
  g.feed(w4.q.data(), w4.qwords());
  CHECK((sw::read_px(v.data(), sw::PSMCT32, 0, 10, 410, 10) & 0xFFFFFFu) == 0xFFFFFFu);
  for (uint32_t i = 0; i < 512; ++i) v.data()[(13456u * 64u + i) & (kVramWords - 1u)] = 0x80FF0000u;
  GifWriter w5;
  w5.ad_begin(2);
  w5.ad(R_TEX0_1, 13440ull | (2ull << 14) | (0x14ull << 20) | (7ull << 26) | (6ull << 30) |
                 (1ull << 34) | (13456ull << 37) | (4ull << 61));
  w5.ad(R_TEXFLUSH, 0);
  sprite_at(w5, 500);
  g.feed(w5.q.data(), w5.qwords());
  CHECK((sw::read_px(v.data(), sw::PSMCT32, 0, 10, 510, 10) & 0xFFFFFFu) == 0xFFFFFFu);
  CHECK(g.stats().clut_force_reloads == 0);
}

// Fill constante por pagina (tiras prim=0x206 do log p6ac):
// equivalencia fill on/off (off = sprite direto) VRAM identica
// nas variantes que disparam e nas que recusam.
static void test_const_sprite_fill() {
  struct Var { uint32_t fbmsk; uint64_t test; uint64_t zbuf;
               uint32_t prim; int x1; bool fires; uint64_t alpha = 0x44ull; };
  const Var vars[] = {
    // tira real: fbmsk RGB, TEST ZTE+ALWAYS, zmsk=1
    {0x00FFFFFFu, 0x30000ull, 140ull | (1ull << 32), 0x206u, 64, true},
    // fbmsk=0, sem z
    {0u, 0ull, 140ull | (1ull << 32), 0x206u, 128, true},
    // zwrite (zmsk=0) + ztest ALWAYS
    {0x00FFFFFFu, 0x30000ull, 210ull, 0x206u, 64, true},
    // atest Keep falhando (ATE, LESS ref=0, AFAIL=Keep): no-op
    {0u, 1ull | (2ull << 1) | 0x30000ull, 140ull | (1ull << 32), 0x206u, 64, true},
    // atest Keep passando (GREATER ref=0)
    {0u, 1ull | (6ull << 1) | 0x30000ull, 140ull | (1ull << 32), 0x206u, 64, true},
    // ABE identidade (ALPHA=0: A=B=Source, D=Source)
    {0x00FFFFFFu, 0x30000ull, 140ull | (1ull << 32), 0x246u, 64, true, 0ull},
    // recusa: ABE nao-identidade (ALPHA=0x44 das tiras fullscreen)
    {0x00FFFFFFu, 0x30000ull, 140ull | (1ull << 32), 0x246u, 64, false},
    // recusa: ztest GEQUAL (ztst=2)
    {0x00FFFFFFu, 0x50000ull, 140ull | (1ull << 32), 0x206u, 64, false},
    // recusa: largura nao alinhada a pagina
    {0x00FFFFFFu, 0x30000ull, 140ull | (1ull << 32), 0x206u, 96, false},
  };
  for (const Var& var : vars) {
    auto build = [&]() {
      GifWriter w;
      w.ad_begin(6);
      w.ad(R_FRAME_2, (10ull << 16) | (uint64_t(var.fbmsk) << 32));
      w.ad(R_TEST_2, var.test);
      w.ad(R_ZBUF_2, var.zbuf);
      w.ad(R_ALPHA_2, var.alpha);
      w.ad(R_XYOFFSET_2, static_cast<uint64_t>(OFX) |
                          (static_cast<uint64_t>(OFY) << 32));
      w.ad(R_SCISSOR_2, (639ull << 16) | (447ull << 48));
      w.tag(2, true, true, var.prim, 0, 2, 0x51);
      w.rgbaq(Rgba8{0, 0, 0, 128});
      w.xyz2(OFX, OFY, 0x123456u, false);
      w.rgbaq(Rgba8{0, 0, 0, 128});
      w.xyz2(OFX + uint32_t(var.x1 << 4), OFY + uint32_t(448 << 4),
             0x123456u, false);
      return w;
    };
    Vram base;
    for (uint32_t i = 0; i < kVramWords; ++i) base.data()[i] = i * 2654435761u;
    Vram va = base, vb = base;
    const GifWriter w = build();
    GsCore ga(va); ga.set_strict_golden_compat(false);
    ga.feed(w.q.data(), w.qwords());
    GsCore gb(vb); gb.set_strict_golden_compat(false);
    gb.set_sprite_const_fill_enabled(false);
    gb.feed(w.q.data(), w.qwords());
    CHECK(same(va, vb));
    if (var.fires) CHECK(ga.stats().const_fill_px ==
                         uint64_t(var.x1) * 448u);
    else CHECK(ga.stats().const_fill_px == 0);
    CHECK(gb.stats().const_fill_px == 0);
  }
}

// Trace pixel HUD (bissecao branco): sprite cobrindo (150,28)
// registra antes/depois; sprite fora nao registra; copia grande
// entra no anel big_trace com dst/src.
static void test_hud_pixel_trace() {
  GifWriter w = setup(0, 10);
  const Rgba8 blue{18, 69, 122, 128}, white{255, 255, 255, 128};
  prim_verts(w, 6u, {Vertex{fx(100), fx(10), blue}, Vertex{fx(200), fx(40), blue}});
  prim_verts(w, 6u, {Vertex{fx(300), fx(10), white}, Vertex{fx(400), fx(40), white}});
  prim_verts(w, 6u, {Vertex{fx(0), fx(0), white}, Vertex{fx(640), fx(448), white}});
  Vram v; v.clear(0);
  GsCore g(v); g.set_strict_golden_compat(false);
  g.feed(w.q.data(), w.qwords());
  const GsStats& st = g.stats();
  CHECK(st.pix_trace_n == 2);  // azul, depois branco fullscreen
  CHECK((st.pix_trace[0].after & 0xFFFFFFu) == 0x7A4512u);
  CHECK((st.pix_trace[1].before & 0xFFFFFFu) == 0x7A4512u);
  CHECK((st.pix_trace[1].after & 0xFFFFFFu) == 0xFFFFFFu);
  CHECK(st.big_trace_n == 1);
  CHECK(st.big_trace[0].fbp == 0 && st.big_trace[0].x1 == 640);
  g.clear_traces();
  CHECK(g.stats().pix_trace_n == 0 && g.stats().big_trace_n == 0);
}

// Copia morta provada: sprite fonte==destino UV==XY identidade e
// no-op (VRAM intacta, contador sobe); UV deslocado nao pula.
static void test_dead_self_copy() {
  auto build = [](int du, bool zte = false, bool zmsk = true) {
    GifWriter w;
    w.ad_begin(6);
    w.ad(R_FRAME_1, 10ull << 16);
    // Log Switch 23/12 (urban_3_0z26): tiras 64x448 fonte==destino
    // com TEST=0x30000 (ZTE=1, ZTST=ALWAYS) e ZMSK=1 nao pulavam
    // (dead_copy=0) -- com Z mascarado, z pass escreve o mesmo valor
    // e z fail mantem: no-op igual.
    w.ad(R_TEST_1, zte ? 0x30000ull : 0ull);
    w.ad(R_ZBUF_1, 140ull | (zmsk ? (1ull << 32) : 0ull));
    w.ad(R_XYOFFSET_1, static_cast<uint64_t>(OFX) | (static_cast<uint64_t>(OFY) << 32));
    w.ad(R_SCISSOR_1, (639ull << 16) | (447ull << 48));
    // TEX0 tbp0=0 tbw=10 psm=CT32 tw=10 th=9 tcc=1 tfx=MODULATE
    w.ad(R_TEX0_1, (10ull << 14) | (10ull << 26) | (9ull << 30) | (1ull << 34));
    w.tag(2, true, true, 6u | (1u << 4) | (1u << 8), 0, 3, 0x513);
    auto vert = [&](int x, int y) {
      w.q.push_back(static_cast<uint64_t>((x + du) << 4) |
                    (static_cast<uint64_t>(y << 4) << 32));
      w.q.push_back(0);
      w.rgbaq(Rgba8{128, 128, 128, 128});
      w.xyz2(static_cast<uint32_t>(OFX + (x << 4)),
             static_cast<uint32_t>(OFY + (y << 4)), 0, false);
    };
    vert(0, 0); vert(640, 448);
    return w;
  };
  Vram v; for (uint32_t i = 0; i < kVramWords; ++i) v.data()[i] = i * 2654435761u;
  Vram before = v;
  GsCore g(v); g.set_strict_golden_compat(false);
  const GifWriter w = build(0);
  g.feed(w.q.data(), w.qwords());
  CHECK(g.stats().dead_copy_px == 640u * 448u);
  CHECK(same(v, before));
  const GifWriter w2 = build(64);
  g.feed(w2.q.data(), w2.qwords());
  CHECK(g.stats().dead_copy_px == 640u * 448u);  // deslocado nao pulou
  CHECK(!same(v, before));
  // ZTE ligado + ZMSK=1 (tira real do log): pula, VRAM intacta.
  Vram v3 = before;
  GsCore g3(v3); g3.set_strict_golden_compat(false);
  const GifWriter w3 = build(0, true, true);
  g3.feed(w3.q.data(), w3.qwords());
  CHECK(g3.stats().dead_copy_px == 640u * 448u);
  CHECK(same(v3, before));
  // ZTE ligado + ZMSK=0 (escreve Z): nao pula.
  Vram v4 = before;
  GsCore g4(v4); g4.set_strict_golden_compat(false);
  const GifWriter w4 = build(0, true, false);
  g4.feed(w4.q.data(), w4.qwords());
  CHECK(g4.stats().dead_copy_px == 0);
  // Tira real do log p6ac (23/12): prim=0x206 (sprite+CTXT, TME=0),
  // vc alfa 0x80, TEST=0x30000. Nao e copia fonte==destino: e sprite
  // constante; dead_rej[0] (sem TME) tem que contar os px e o
  // big_trace tem que trazer fbmsk/zbp/scissor p/ decidir corte.
  {
    GifWriter w5;
    w5.ad_begin(5);
    w5.ad(R_FRAME_2, (10ull << 16) | (0x00FFFFFFull << 32));  // fbmsk RGB
    w5.ad(R_TEST_2, 0x30000ull);
    w5.ad(R_ZBUF_2, 140ull | (1ull << 32));  // zmsk=1
    w5.ad(R_XYOFFSET_2, static_cast<uint64_t>(OFX) |
                        (static_cast<uint64_t>(OFY) << 32));
    w5.ad(R_SCISSOR_2, (639ull << 16) | (447ull << 48));
    prim_verts(w5, 0x206u, {Vertex{fx(0), fx(0), Rgba8{0, 0, 0, 128}},
                            Vertex{fx(64), fx(448), Rgba8{0, 0, 0, 128}}});
    Vram v5; v5.clear(0x11223344u);
    GsCore g5(v5); g5.set_strict_golden_compat(false);
    g5.feed(w5.q.data(), w5.qwords());
    CHECK(g5.stats().dead_copy_px == 0);
    CHECK(g5.stats().dead_rej[0] == 64u * 448u);
    CHECK(g5.stats().big_trace_n == 1);
    const BigSprTrace& bt = g5.stats().big_trace[0];
    CHECK(bt.prim == 0x206u && bt.fbmsk == 0x00FFFFFFu && bt.fbw == 10u);
    CHECK(bt.zbp == 140u && bt.zflags == 3u);  // zmsk|zte
    CHECK(bt.scx1 == 640 && bt.scy1 == 448);
    // fbmsk preserva RGB, escreve alfa 0x80.
    CHECK(sw::read_px(v5.data(), sw::PSMCT32, 0, 10, 10, 10) == 0x80223344u);
    CHECK(sw::read_px(v5.data(), sw::PSMCT32, 0, 10, 100, 10) == 0x11223344u);
  }
}

// RawGif direto: feed_bytes desalinhado (offset 5 = header da fila)
// em pedacos == feed alinhado, VRAM identica.
static void test_feed_bytes_equiv() {
  const std::vector<uint64_t> stream = demo::build_gif_scene(0, 10);
  const size_t nqw = stream.size() / 2;
  std::vector<uint8_t> bytes(5 + nqw * 16);
  std::memcpy(bytes.data() + 5, stream.data(), nqw * 16);
  Vram va, vb;
  GsCore ga(va), gb(vb);
  ga.feed(stream.data(), nqw);
  size_t pos = 0;
  while (pos < nqw) {
    size_t c = 1 + rnd() % 61;
    if (pos + c > nqw) c = nqw - pos;
    gb.feed_bytes(bytes.data() + 5 + pos * 16, c);
    pos += c;
  }
  CHECK(same(va, vb));
  CHECK(ga.stats().qwords == gb.stats().qwords);
}

// Copia opaca grande diferida (fila 8/8): 2 copias fullscreen p/ o
// mesmo dst sem leitura entre = 1a morta (defer_drop), VRAM final =
// so a 2a. Com prim entre, flush materializa a 1a antes (defer_flush)
// e o resultado e o da execucao imediata.
static void test_deferred_copy() {
  auto build = [](bool tri_between, bool region_repeat = false) {
    GifWriter w;
    w.ad_begin(region_repeat ? 5 : 4);
    w.ad(R_FRAME_1, 10ull << 16);  // fbp0 fbw10 CT32
    w.ad(R_XYOFFSET_1, static_cast<uint64_t>(OFX) | (static_cast<uint64_t>(OFY) << 32));
    w.ad(R_SCISSOR_1, (639ull << 16) | (447ull << 48));
    w.ad(R_TEXFLUSH, 0);
    if (region_repeat)  // REGION_REPEAT mascara 1023 origem 0
      w.ad(R_CLAMP_1, 3ull | (3ull << 2) | (1023ull << 4) |
                      (1023ull << 24));
    auto copy = [&](uint32_t tbp) {
      w.ad_begin(1);
      w.ad(R_TEX0_1, uint64_t(tbp) | (10ull << 14) | (10ull << 26) |
                     (10ull << 30) | (1ull << 34));
      w.tag(2, true, true, 6u | (1u << 4) | (1u << 8), 0, 3, 0x513);
      auto vert = [&](int x, int y, int u, int v) {
        w.q.push_back(static_cast<uint64_t>(u << 4) |
                      (static_cast<uint64_t>(v << 4) << 32));
        w.q.push_back(0);
        w.rgbaq(Rgba8{128, 128, 128, 128});
        w.xyz2(static_cast<uint32_t>(OFX + (x << 4)),
               static_cast<uint32_t>(OFY + (y << 4)), 0, false);
      };
      vert(0, 0, 0, 0);
      vert(640, 448, 640, 448);
    };
    copy(11200);  // fonte pag350
    if (tri_between) {
      w.tag(3, true, true, 3u, 0, 2, 0x51);
      for (int k = 0; k < 3; ++k) {
        w.rgbaq(Rgba8{255, 0, 0, 128});
        w.xyz2(static_cast<uint32_t>(OFX + ((100 + k * 40) << 4)),
               static_cast<uint32_t>(OFY + ((100 + (k == 2 ? 40 : 0)) << 4)),
               0, false);
      }
    }
    copy(6720);  // fonte pag210
    return w;
  };
  auto run = [&](bool tri_between, bool region_repeat = false) {
    Vram v; v.clear(0x11111111u);
    for (uint32_t i = 0; i < 300000; ++i)
      v.data()[(11200u * 64u + i) & (kVramWords - 1u)] = 0x80000000u | (i & 0xFFFFu);
    for (uint32_t i = 0; i < 300000; ++i)
      v.data()[(6720u * 64u + i) & (kVramWords - 1u)] = 0x80000000u | 0x00AB0000u | (i & 0xFFFFu);
    GifWriter w = build(tri_between, region_repeat);
    GsCore g(v); g.set_strict_golden_compat(false);
    g.feed(w.q.data(), w.qwords());
    const uint64_t drop = g.stats().defer_drop_px;
    const uint64_t flush = g.stats().defer_flush_px;
    g.flush_pending_copy();
    return std::tuple<Vram, uint64_t, uint64_t>(std::move(v), drop, flush);
  };
  auto dead = run(false);
  CHECK(std::get<1>(dead) == 640u * 448u);   // 1a copia morta
  CHECK(std::get<2>(dead) == 0);
  // VRAM final = fonte B (0xAB no canal B), sem resto da fonte A
  CHECK((sw::read_px(std::get<0>(dead).data(), sw::PSMCT32, 0, 10, 320, 224) &
         0x00FF0000u) == 0x00AB0000u);
  auto rr = run(false, true);  // REGION_REPEAT tambem difere/morre
  CHECK(std::get<1>(rr) == 640u * 448u);
  CHECK(same(std::get<0>(dead), std::get<0>(rr)));
  auto live = run(true);
  CHECK(std::get<1>(live) == 0);             // prim entre: nada morre
  CHECK(std::get<2>(live) == 640u * 448u);   // 1a materializou no flush
  CHECK(same(std::get<0>(dead), std::get<0>(live)));  // B cobre tudo
}

static void test_recip_div() {
  // Property: RecipDiv == divisao truncada em toda a faixa do tri
  uint64_t x = 88172645463325252ull;
  auto rnd64 = [&] { x ^= x << 13; x ^= x >> 7; x ^= x << 17; return x; };
  for (int i = 0; i < 200000; ++i) {
    int64_t d = int64_t(rnd64() % (1ull << 40)) - (1ll << 39);
    if (d == 0) d = 7;
    if (i % 7 == 0) d = int64_t(rnd64() % 2000) - 1000, d = d ? d : 3;
    const int64_t n = int64_t(rnd64() % (1ull << 56)) - (1ll << 55);
    CHECK(RecipDiv(d).div(n) == n / d);
  }
  for (int64_t d : {-1ll, 1ll, -16ll, 16ll, 255ll, -65536ll})
    for (int64_t n : {0ll, 1ll, -1ll, (1ll << 55), -(1ll << 55), 123456789ll})
      CHECK(RecipDiv(d).div(n) == n / d);
}

// HUD branco (regressao 32c03e9): tri iip indexado fora do direto
// (FRAME CT24) caia no generico com paleta CRUA sem modular pelo
// vertice -- barra azul virava branca/cinza. CLUT branca + vc azul
// tem que sair azul, nao branco.
static void test_iip_indexed_generic_modulate() {
  GifWriter w;
  w.ad_begin(4);
  w.ad(R_FRAME_1, (10ull << 16) | (1ull << 24));  // fbp0 fbw10 CT24
  w.ad(R_XYOFFSET_1, static_cast<uint64_t>(OFX) | (static_cast<uint64_t>(OFY) << 32));
  w.ad(R_SCISSOR_1, (639ull << 16) | (447ull << 48));
  w.ad(R_TEX0_1, 13440ull | (2ull << 14) | (0x14ull << 20) | (7ull << 26) | (6ull << 30) |
                 (1ull << 34) | (13456ull << 37) | (1ull << 61));
  w.tag(3, true, true, 3u | 8u | 16u, 0, 3, 0x513);  // tri iip tme
  auto vert = [&](int x, int y, int u, int v, Rgba8 c) {
    w.q.push_back(static_cast<uint64_t>(u << 4) | (static_cast<uint64_t>(v << 4) << 32));
    w.q.push_back(0);
    w.rgbaq(c);
    w.xyz2(static_cast<uint32_t>(OFX + (x << 4)), static_cast<uint32_t>(OFY + (y << 4)), 0, false);
  };
  vert(0, 0, 0, 0, Rgba8{0, 0, 128, 128});
  vert(200, 0, 64, 0, Rgba8{0, 0, 128, 128});
  vert(0, 200, 0, 64, Rgba8{0, 64, 128, 128});
  Vram v; v.clear(0);
  for (uint32_t i = 0; i < 100000; ++i) v.data()[(13440u * 64u + i) & (kVramWords - 1u)] = 0x11111111u;
  for (uint32_t i = 0; i < 512; ++i) v.data()[(13456u * 64u + i) & (kVramWords - 1u)] = 0x80FFFFFFu;
  GsCore g(v); g.set_strict_golden_compat(false);
  g.feed(w.q.data(), w.qwords());
  const uint32_t px = sw::read_px(v.data(), sw::PSMCT24, 0, 10, 10, 10);
  CHECK((px & 0xFFu) == 0);            // R modulado a 0 (cru seria 255)
  CHECK(((px >> 16) & 0xFFu) > 200);   // B presente (azul)
}

// Barra especial segmentada (Victor 23/12): quad tri iip T8 com
// indice alternando escuro/claro a cada 4px + vc gradiente, em
// CT24/Z16 (generico, familia HUD) e CT32/Z24 (direto): segmentos
// e gradiente horizontal preservados, VRAM equivalente. Lisa =
// pal_raw sem modulacao (regressao 32c03e9, corrigida 91f703d).
static void test_special_bar_segmented() {
  auto run_bar = [&](uint32_t frame_psm, uint32_t z_nib) {
    GifWriter w;
    w.ad_begin(7);
    w.ad(R_FRAME_1, (10ull << 16) | (uint64_t(frame_psm) << 24));
    w.ad(R_XYOFFSET_1, uint64_t(OFX) | (uint64_t(OFY) << 32));
    w.ad(R_SCISSOR_1, (639ull << 16) | (447ull << 48));
    w.ad(R_ZBUF_1, 140ull | (uint64_t(z_nib) << 24) | (1ull << 32));
    w.ad(R_TEST_1, 0);
    w.ad(R_ALPHA_1, 0x44);
    w.ad(R_CLAMP_1, 0);
    w.ad_begin(1);
    w.ad(R_TEX0_1, 13440ull | (2ull << 14) | (0x13ull << 20) | (7ull << 26) |
                       (6ull << 30) | (1ull << 34) | (15000ull << 37) | (1ull << 61));
    w.tag(6, true, true, 3u | 8u | 16u | (1u << 8) | (1u << 6), 0, 3, 0x513);
    auto vert = [&](int x, int y, int u, int v, Rgba8 c) {
      w.q.push_back(uint64_t(u << 4) | (uint64_t(v << 4) << 32));
      w.q.push_back(0);
      w.rgbaq(c);
      w.xyz2(OFX + (x << 4), OFY + (y << 4), 0x800000, false);
    };
    const Rgba8 L{255, 180, 180, 128}, R{180, 220, 255, 128};
    vert(10, 10, 0, 0, L); vert(74, 10, 64, 0, R); vert(10, 16, 0, 8, L);
    vert(74, 10, 64, 0, R); vert(74, 16, 64, 8, R); vert(10, 16, 0, 8, L);
    Vram v; v.clear(0);
    for (int y = 0; y < 64; ++y)
      for (int x = 0; x < 128; ++x)
        sw::write_px(v.data(), 0x13, 13440, 2, x, y, ((x / 4) % 2) ? 1u : 0u);
    for (uint32_t i = 0; i < 512; ++i)
      v.data()[(15000u * 64u + i) & (kVramWords - 1u)] = 0x80F0F0F0u;
    v.data()[(15000u * 64u + clut32_i8_off(0)) & (kVramWords - 1u)] = 0x80202020u;
    GsCore g(v); g.set_strict_golden_compat(false);
    g.feed(w.q.data(), w.qwords());
    return v;
  };
  Vram gen = run_bar(1, 2);   // CT24/Z16 generico
  Vram dir = run_bar(0, 1);   // CT32/Z24 direto
  auto r_at = [](Vram& v, uint32_t psm, int x) {
    return sw::read_px(v.data(), psm, 0, 10, x, 12) & 0xFFu;
  };
  // Alternancia escuro/claro ao longo de x (segmentos de 4px).
  CHECK(r_at(gen, 1, 12) < 100 && r_at(gen, 1, 16) > 200);
  CHECK(r_at(gen, 1, 20) < 100 && r_at(gen, 1, 24) > 200);
  // Gradiente horizontal dentro do segmento escuro (vc iip).
  CHECK(r_at(gen, 1, 12) != r_at(gen, 1, 68));
  // Direto == generico pixel a pixel na barra.
  for (int x = 10; x < 74; ++x) CHECK(r_at(gen, 1, x) == r_at(dir, 0, x));
}

// Barra especial lisa no Switch gate3 (trace eden-hud9): a UNICA
// classe de prim pulada no combate e AA1 (skip_aa1 +9 a cada ~3
// presents = 3/present, skip_abe/tme/psm/...=0). Separadores/
// moldura da barra em tri strip/linha AA1 eram descartados pelo
// supported() e sobrava o preenchimento claro uniforme (255).
// AA1 non-strict desenha aliased (sem cobertura de borda); diff
// obrigatorio: AA1 == mesma prim sem AA1, pixel a pixel.
static void test_special_bar_aa1_separators() {
  auto run_bar = [&](bool aa1) {
    GifWriter w = setup(0, 10);
    const Rgba8 bright{255, 255, 255, 128}, dark{16, 16, 16, 128};
    // Preenchimento claro da barra (sprite sem textura).
    prim_verts(w, 6u, {Vertex{fx(10), fx(10), bright},
                       Vertex{fx(74), fx(18), bright}});
    // Separadores escuros a cada 16px: tri strip AA1 (tipo 4).
    const uint32_t prim = 4u | (aa1 ? (1u << 7) : 0u);
    for (int sx = 26; sx < 74; sx += 16) {
      prim_verts(w, prim, {Vertex{fx(sx), fx(10), dark},
                           Vertex{fx(sx + 2), fx(10), dark},
                           Vertex{fx(sx), fx(18), dark},
                           Vertex{fx(sx + 2), fx(18), dark}});
    }
    // Linha AA1 (tipo 2, strip) sobre a borda inferior.
    prim_verts(w, 2u | (aa1 ? (1u << 7) : 0u),
               {Vertex{fx(10), fx(17), dark}, Vertex{fx(73), fx(17), dark}});
    Vram v; v.clear(0);
    GsCore g(v); g.set_strict_golden_compat(false);
    g.feed(w.q.data(), w.qwords());
    CHECK(g.stats().skipped_by_reason[6] == 0);  // U_AA1 nao pula
    return v;
  };
  Vram v_aa1 = run_bar(true);
  Vram v_ref = run_bar(false);
  CHECK(same(v_aa1, v_ref));  // diff AA1 x aliased: VRAM identica
  auto r_at = [](Vram& v, int x, int y) {
    return sw::read_px(v.data(), sw::PSMCT32, 0, 10, x, y) & 0xFFu;
  };
  // Segmentos: claro entre separadores, escuro no separador.
  CHECK(r_at(v_aa1, 18, 13) == 255 && r_at(v_aa1, 26, 13) < 100);
  CHECK(r_at(v_aa1, 34, 13) == 255 && r_at(v_aa1, 42, 13) < 100);
  CHECK(r_at(v_aa1, 50, 13) == 255 && r_at(v_aa1, 58, 13) < 100);
  CHECK(r_at(v_aa1, 18, 17) < 100);  // linha AA1 da borda
}

// Funil fino (maestros 23/12) + rejeicao bbox/scissor pre-pipe:
// tri fora do scissor nao escreve nem monta pipe (setup_rej), tri
// dentro conta cov/written, sprite conta try/written.
static void test_fine_funnel() {
  GifWriter w = setup(0, 10);
  const Rgba8 red{255, 0, 0, 128};
  prim_verts(w, 3u, {Vertex{fx(10), fx(10), red}, Vertex{fx(110), fx(10), red},
                     Vertex{fx(10), fx(110), red}});
  prim_verts(w, 3u, {Vertex{fx(-500), fx(10), red}, Vertex{fx(-400), fx(10), red},
                     Vertex{fx(-500), fx(110), red}});
  prim_verts(w, 6u, {Vertex{fx(200), fx(10), red}, Vertex{fx(300), fx(60), red}});
  Vram v; v.clear(0);
  GsCore g(v); g.set_strict_golden_compat(false);
  g.feed(w.q.data(), w.qwords());
  const GsStats& st = g.stats();
  CHECK(st.tri_setup == 2 && st.tri_setup_rej == 1);
  CHECK(st.tri_cov > 4000 && st.tri_written == st.tri_cov);
  CHECK(st.tri_shaded == st.tri_cov && st.tri_zrej == 0);
  CHECK(st.spr_try == 100u * 50u && st.spr_written == st.spr_try);
}

// Span analitico no tri texturizado GENERICO (GS-FINE combate:
// bbox 1,55M vs cov 458k/present; direto ja tinha EdgeBound, o
// generico varria bbox). Equivalencia span on/off VRAM+funil
// identicos em variantes fora do direto (FRAME CT24; atest
// FbOnly) com slivers subpixel/iip/blend/z, + propriedade
// EdgeBound == predicado edge/top-left pixel a pixel.
static void test_tri_generic_span() {
  // Propriedade do span (inclui aresta pelo centro do pixel).
  {
    uint32_t s = 424242;
    auto rr = [&] { s = s * 1664525u + 1013904223u; return s >> 8; };
    for (int it = 0; it < 3000; ++it) {
      Vertex v[3];
      for (int i = 0; i < 3; ++i) {
        const int32_t x = int32_t(rr() % 300) * 16 +
            ((it % 3 == 0) ? 8 : int32_t(rr() % 16));
        const int32_t y = int32_t(rr() % 300) * 16 +
            ((it % 4 == 0) ? 8 : int32_t(rr() % 16));
        v[i] = Vertex{x, y, Rgba8{0, 0, 0, 0}};
      }
      auto edge = [](const Vertex& p, const Vertex& q, int64_t px, int64_t py) {
        return int64_t(q.x - p.x) * (py - p.y) - int64_t(q.y - p.y) * (px - p.x);
      };
      Vertex v0 = v[0], v1 = v[1], v2 = v[2];
      int64_t area = edge(v0, v1, v2.x, v2.y);
      if (!area) continue;
      if (area < 0) std::swap(v1, v2);
      auto tl = [](const Vertex& p, const Vertex& q) {
        return (q.y == p.y && q.x > p.x) || q.y < p.y;
      };
      const bool t0 = tl(v1, v2), t1 = tl(v2, v0), t2 = tl(v0, v1);
      const int minx = std::min({v0.x, v1.x, v2.x}) >> 4;
      const int maxx = (std::max({v0.x, v1.x, v2.x}) + 15) >> 4;
      const int miny = std::min({v0.y, v1.y, v2.y}) >> 4;
      const int maxy = (std::max({v0.y, v1.y, v2.y}) + 15) >> 4;
      EdgeBound eb[3];
      const int64_t px0 = int64_t(minx) * 16 + 8, py0 = int64_t(miny) * 16 + 8;
      eb[0].init(edge(v1, v2, px0, py0), -16LL * (v2.y - v1.y), 16LL * (v2.x - v1.x), t0 ? 0 : 1);
      eb[1].init(edge(v2, v0, px0, py0), -16LL * (v0.y - v2.y), 16LL * (v0.x - v2.x), t1 ? 0 : 1);
      eb[2].init(edge(v0, v1, px0, py0), -16LL * (v1.y - v0.y), 16LL * (v1.x - v0.x), t2 ? 0 : 1);
      for (int y = miny; y <= maxy; ++y) {
        if (y > miny) { eb[0].next(); eb[1].next(); eb[2].next(); }
        int64_t lo = 0, hi = int64_t(maxx - minx);
        bool empty = false;
        for (int i = 0; i < 3; ++i) {
          if (eb[i].mode == 1) lo = std::max(lo, eb[i].B);
          else if (eb[i].mode == 2) hi = std::min(hi, eb[i].B);
          else if (eb[i].empty()) empty = true;
        }
        for (int x = minx; x <= maxx; ++x) {
          const int64_t px = int64_t(x) * 16 + 8, py = int64_t(y) * 16 + 8;
          const int64_t w0 = edge(v1, v2, px, py), w1 = edge(v2, v0, px, py),
                        w2 = edge(v0, v1, px, py);
          const bool pred = (w0 > 0 || (w0 == 0 && t0)) &&
                            (w1 > 0 || (w1 == 0 && t1)) &&
                            (w2 > 0 || (w2 == 0 && t2));
          const bool span = !empty && lo <= hi &&
                            int64_t(x - minx) >= lo && int64_t(x - minx) <= hi;
          CHECK(pred == span);
        }
      }
    }
  }
  struct Var { uint32_t frame_psm; uint64_t test; uint32_t prim; };
  const Var vars[] = {
    {1u, 0x50000ull, 3u | 8u | 16u | 64u},  // CT24 + blend + z GEQUAL
    {0u, 1ull | (6ull << 1) | (128ull << 4) | (1ull << 12) | 0x50000ull,
     3u | 8u | 16u},  // CT32 + atest FbOnly (fora do direto)
  };
  for (const Var& var : vars) {
    GifWriter w;
    w.ad_begin(7);
    w.ad(R_FRAME_1, (10ull << 16) | (uint64_t(var.frame_psm) << 24));
    w.ad(R_TEST_1, var.test);
    w.ad(R_ZBUF_1, 140ull);
    w.ad(R_ALPHA_1, 0x44ull);
    w.ad(R_XYOFFSET_1, static_cast<uint64_t>(OFX) |
                        (static_cast<uint64_t>(OFY) << 32));
    w.ad(R_SCISSOR_1, (639ull << 16) | (447ull << 48));
    w.ad(R_TEX0_1, 13440ull | (2ull << 14) | (0x14ull << 20) | (7ull << 26) |
                   (6ull << 30) | (1ull << 34) | (13456ull << 37) | (1ull << 61));
    uint32_t s = 987654;
    auto rr = [&] { s = s * 1664525u + 1013904223u; return s >> 8; };
    for (int tri = 0; tri < 240; ++tri) {
      w.tag(3, true, true, var.prim, 0, 3, 0x513);
      const int bx = int(rr() % 640) - 40, by = int(rr() % 448) - 40;
      for (int i = 0; i < 3; ++i) {
        // Slivers: bbox grande, cobertura fina (o desperdicio alvo).
        const int x = bx + (i == 0 ? 0 : int(rr() % 420) - 60);
        const int y = by + (i == 0 ? 0 : int(rr() % 28) - 6);
        const int u = int(rr() % 128), v = int(rr() % 64);
        w.q.push_back(static_cast<uint64_t>(u << 4) |
                      (static_cast<uint64_t>(v << 4) << 32));
        w.q.push_back(0);
        w.rgbaq(Rgba8{uint8_t(rr()), uint8_t(rr()), uint8_t(rr()),
                      uint8_t(rr())});
        w.xyz2(uint32_t(int32_t(OFX) + x * 16 + int(rr() % 16)),
               uint32_t(int32_t(OFY) + y * 16 + int(rr() % 16)),
               rr() & 0xFFFFFFu, false);
      }
    }
    Vram base;
    for (uint32_t i = 0; i < kVramWords; ++i) base.data()[i] = i * 2654435761u;
    for (uint32_t i = 0; i < 100000; ++i)
      base.data()[(13440u * 64u + i) & (kVramWords - 1u)] = 0x11111111u * (i + 1);
    for (uint32_t i = 0; i < 512; ++i)
      base.data()[(13456u * 64u + i) & (kVramWords - 1u)] =
          0x80000000u | (i * 0x010101u & 0xFFFFFFu);
    Vram va = base, vb = base;
    GsCore ga(va); ga.set_strict_golden_compat(false);
    ga.feed(w.q.data(), w.qwords());
    GsCore gb(vb); gb.set_strict_golden_compat(false);
    gb.set_tri_generic_span_enabled(false);
    gb.feed(w.q.data(), w.qwords());
    CHECK(same(va, vb));
    CHECK(ga.stats().generic_px > 0 && ga.stats().direct_px == 0);
    CHECK(ga.stats().generic_px > ga.stats().tri_cov * 2);  // slivers
    CHECK(ga.stats().tri_cov == gb.stats().tri_cov);
    CHECK(ga.stats().tri_zrej == gb.stats().tri_zrej);
    CHECK(ga.stats().tri_written == gb.stats().tri_written);
    CHECK(ga.stats().pipe.writes == gb.stats().pipe.writes);
  }
}

// Blend SWAR (lanes 21 bits) == formula por canal, todas as
// formas A/B/C/D x fix extremos x colclamp/pabe, valores de
// fronteira (0/1/127/128/255) + aleatorios.
static void test_blend_swar() {
  auto ref = [](uint32_t src, uint32_t dst, const AlphaEquation& e,
                bool colclamp, bool pabe) {
    const uint8_t sa = uint8_t(src >> 24), da = uint8_t(dst >> 24);
    if (pabe && !(sa & 0x80u)) return src;
    if (e.a == e.b) {
      if (e.d == AlphaColorSel::Source) return src;
      if (e.d == AlphaColorSel::Destination)
        return (uint32_t(sa) << 24) | (dst & 0xFFFFFFu);
      return uint32_t(sa) << 24;
    }
    auto ch = [&](uint8_t s, uint8_t d) -> uint32_t {
      const int32_t av = alpha_color(e.a, s, d), bv = alpha_color(e.b, s, d);
      const int32_t cv = alpha_factor(e.c, sa, da, e.fix);
      const int32_t dv = alpha_color(e.d, s, d);
      const int32_t v = (((av - bv) * cv) >> 7) + dv;
      return uint32_t(colclamp ? std::clamp(v, 0, 255) : (v & 0xFF));
    };
    return (uint32_t(sa) << 24) |
           (ch(uint8_t(src >> 16), uint8_t(dst >> 16)) << 16) |
           (ch(uint8_t(src >> 8), uint8_t(dst >> 8)) << 8) |
           ch(uint8_t(src), uint8_t(dst));
  };
  uint32_t s = 12345;
  auto rr = [&] { s = s * 1664525u + 1013904223u; return s; };
  const uint32_t vals[] = {0u, 1u, 127u, 128u, 255u, 0x80u, 0x7Fu};
  for (int a = 0; a < 3; ++a) for (int b = 0; b < 3; ++b)
  for (int c = 0; c < 3; ++c) for (int d = 0; d < 3; ++d)
  for (uint32_t fix : vals) {
    const AlphaEquation e{AlphaColorSel(a), AlphaColorSel(b),
                          AlphaFactorSel(c), AlphaColorSel(d), uint8_t(fix)};
    for (int i = 0; i < 2000; ++i) {
      uint32_t src, dst;
      if (i < 343) {
        src = vals[i % 7] | vals[(i / 7) % 7] << 8 |
              vals[(i / 49) % 7] << 16 | vals[rr() % 7] << 24;
        dst = vals[rr() % 7] | vals[rr() % 7] << 8 | vals[rr() % 7] << 16 |
              vals[rr() % 7] << 24;
      } else { src = rr(); dst = rr(); }
      for (int cc = 0; cc < 2; ++cc) for (int pb = 0; pb < 2; ++pb)
        CHECK(gs_alpha_blend_eq(src, dst, e, cc != 0, pb != 0) ==
              ref(src, dst, e, cc != 0, pb != 0));
    }
  }
}

// fill_triangle com span == varredura bbox de referencia
// (cobertura top-left + interpolacao Gouraud/flat), slivers
// subpixel aleatorios, sequencia de puts identica.
static void test_fill_triangle_span() {
  struct Rec {
    std::vector<std::tuple<int, int, uint32_t, uint32_t>> puts;
    void put(int x, int y, uint32_t c, uint32_t z) {
      puts.emplace_back(x, y, c, z);
    }
  };
  uint32_t s = 31337;
  auto rr = [&] { s = s * 1664525u + 1013904223u; return s >> 8; };
  for (int it = 0; it < 600; ++it) {
    Vertex v[3];
    const int bx = int(rr() % 640) - 40, by = int(rr() % 448) - 40;
    const bool flat = (it % 2 == 0);
    for (int k = 0; k < 3; ++k) {
      const int x = bx + (k == 0 ? 0 : int(rr() % 420) - 60);
      const int y = by + (k == 0 ? 0 : int(rr() % 60) - 10);
      v[k] = Vertex{x * 16 + int(rr() % 16), y * 16 + int(rr() % 16),
                    flat ? Rgba8{200, 100, 50, 128}
                         : Rgba8{uint8_t(rr()), uint8_t(rr()),
                                 uint8_t(rr()), uint8_t(rr())},
                    flat ? 12345u : (rr() & 0xFFFFFFu)};
    }
    Rec got;
    fill_triangle(got, v[0], v[1], v[2], kFull);
    // Referencia: bbox + predicado + mesma interpolacao.
    Rec want;
    Vertex v0 = v[0], v1 = v[1], v2 = v[2];
    auto edge = [](const Vertex& p, const Vertex& q, int64_t px, int64_t py) {
      return int64_t(q.x - p.x) * (py - p.y) - int64_t(q.y - p.y) * (px - p.x);
    };
    int64_t area = edge(v0, v1, v2.x, v2.y);
    if (area != 0) {
      if (area < 0) { std::swap(v1, v2); area = -area; }
      auto tl = [](const Vertex& p, const Vertex& q) {
        return (q.y == p.y && q.x > p.x) || q.y < p.y;
      };
      const bool t0 = tl(v1, v2), t1 = tl(v2, v0), t2 = tl(v0, v1);
      const int minx = std::max(0, std::min({v0.x, v1.x, v2.x}) >> 4);
      const int maxx = std::min(639, (std::max({v0.x, v1.x, v2.x}) + 15) >> 4);
      const int miny = std::max(0, std::min({v0.y, v1.y, v2.y}) >> 4);
      const int maxy = std::min(447, (std::max({v0.y, v1.y, v2.y}) + 15) >> 4);
      const bool is_flat = pack(v0.c) == pack(v1.c) &&
                           pack(v0.c) == pack(v2.c) &&
                           v0.z == v1.z && v0.z == v2.z;
      for (int y = miny; y <= maxy; ++y)
        for (int x = minx; x <= maxx; ++x) {
          const int64_t px = int64_t(x) * 16 + 8, py = int64_t(y) * 16 + 8;
          const int64_t w0 = edge(v1, v2, px, py), w1 = edge(v2, v0, px, py),
                        w2 = edge(v0, v1, px, py);
          if (!((w0 > 0 || (w0 == 0 && t0)) && (w1 > 0 || (w1 == 0 && t1)) &&
                (w2 > 0 || (w2 == 0 && t2))))
            continue;
          if (is_flat) { want.put(x, y, pack(v0.c), v0.z); continue; }
          const int64_t h = area / 2;
          Rgba8 c{uint8_t((w0 * v0.c.r + w1 * v1.c.r + w2 * v2.c.r + h) / area),
                  uint8_t((w0 * v0.c.g + w1 * v1.c.g + w2 * v2.c.g + h) / area),
                  uint8_t((w0 * v0.c.b + w1 * v1.c.b + w2 * v2.c.b + h) / area),
                  uint8_t((w0 * v0.c.a + w1 * v1.c.a + w2 * v2.c.a + h) / area)};
          const uint64_t sum = uint64_t(w0) * v0.z + uint64_t(w1) * v1.z +
                               uint64_t(w2) * v2.z;
          const uint32_t z = uint32_t((sum + uint64_t(area / 2)) / uint64_t(area));
          want.put(x, y, pack(c), z);
        }
    }
    CHECK(got.puts == want.puts);
  }
}

// Vertice ST: Q=1.0 exato (fast-path sem div float) e Q=2 com
// S/T dobrados == cena UV equivalente, VRAM identica.
static void test_stq_vertex() {
  auto build = [](int mode) {  // 0=UV 1=ST Q1 2=ST Q2
    GifWriter w;
    w.ad_begin(6);
    w.ad(R_FRAME_1, 10ull << 16);
    w.ad(R_TEST_1, 0x50000ull);
    w.ad(R_ZBUF_1, 140ull);
    w.ad(R_XYOFFSET_1, static_cast<uint64_t>(OFX) |
                        (static_cast<uint64_t>(OFY) << 32));
    w.ad(R_SCISSOR_1, (639ull << 16) | (447ull << 48));
    w.ad(R_TEX0_1, 13440ull | (2ull << 14) | (0x14ull << 20) | (7ull << 26) |
                   (6ull << 30) | (1ull << 34) | (13456ull << 37) | (1ull << 61));
    auto fbits = [](float f) {
      uint32_t u; std::memcpy(&u, &f, 4); return u;
    };
    uint32_t s = 24680;
    auto rr = [&] { s = s * 1664525u + 1013904223u; return s >> 8; };
    for (int tri = 0; tri < 200; ++tri) {
      const uint32_t prim = 3u | 8u | 16u | (mode == 0 ? (1u << 8) : 0u);
      w.tag(3, true, true, prim, 0, 3, mode == 0 ? 0x513 : 0x512);
      const int bx = int(rr() % 600), by = int(rr() % 410);
      for (int i = 0; i < 3; ++i) {
        const int u = int(rr() % 128), v = int(rr() % 64);
        if (mode == 0) {
          w.q.push_back(static_cast<uint64_t>(u << 4) |
                        (static_cast<uint64_t>(v << 4) << 32));
          w.q.push_back(0);
        } else {
          const float q = mode == 1 ? 1.0f : 2.0f;
          w.q.push_back(uint64_t(fbits(q * float(u) / 128.0f)) |
                        (uint64_t(fbits(q * float(v) / 64.0f)) << 32));
          w.q.push_back(fbits(q));
        }
        w.rgbaq(Rgba8{128, 128, 128, 128});
        const int x = bx + (i == 1 ? 40 : 0), y = by + (i == 2 ? 40 : 0);
        w.xyz2(OFX + uint32_t(x << 4), OFY + uint32_t(y << 4), 0x800000,
               false);
      }
    }
    return w;
  };
  Vram base;
  for (uint32_t i = 0; i < kVramWords; ++i) base.data()[i] = i * 2654435761u;
  for (uint32_t i = 0; i < 512; ++i)
    base.data()[(13456u * 64u + i) & (kVramWords - 1u)] =
        0x80000000u | (i * 0x010101u & 0xFFFFFFu);
  Vram ref = base;
  {
    GsCore g(ref); g.set_strict_golden_compat(false);
    const GifWriter w = build(0);
    g.feed(w.q.data(), w.qwords());
    CHECK(g.stats().tri_cov > 0);
  }
  for (int mode = 1; mode <= 2; ++mode) {
    Vram v = base;
    GsCore g(v); g.set_strict_golden_compat(false);
    const GifWriter w = build(mode);
    g.feed(w.q.data(), w.qwords());
    CHECK(same(v, ref));
  }
}

// Paleta modulada 64 slots (p95 23/12): equivalencia slots 8 vs 64
// VRAM identica com 40 cores flat rotativas (thrash nos 8) e menos
// rebuilds com 64.
static void test_pal_slots() {
  GifWriter w;
  w.ad_begin(6);
  w.ad(R_FRAME_1, (10ull << 16));
  w.ad(R_XYOFFSET_1, static_cast<uint64_t>(OFX) | (static_cast<uint64_t>(OFY) << 32));
  w.ad(R_SCISSOR_1, (639ull << 16) | (447ull << 48));
  w.ad(R_ZBUF_1, 210ull | (1ull << 24));
  w.ad(R_TEST_1, 0x30000ull);
  w.ad(R_TEX0_1, 13440ull | (2ull << 14) | (0x13ull << 20) | (7ull << 26) |
                 (7ull << 30) | (1ull << 34) | (13456ull << 37) | (1ull << 61));
  for (int i = 0; i < 400; ++i) {
    const Rgba8 c{uint8_t((i % 40) * 37 % 256), uint8_t((i % 40) * 91 % 256),
                  uint8_t((i % 40) * 53 % 256), 128};
    w.tag(2, true, true, 6u | (1u << 4) | (1u << 8), 0, 3, 0x513);
    auto vert = [&](int x, int y, int u, int v) {
      w.q.push_back(static_cast<uint64_t>(u << 4) | (static_cast<uint64_t>(v << 4) << 32));
      w.q.push_back(0); w.rgbaq(c);
      w.xyz2(OFX + uint32_t(x << 4), OFY + uint32_t(y << 4), 0x800000, false);
    };
    const int x = (i % 20) * 32, y = ((i / 20) % 14) * 32;
    vert(x, y, 0, 0); vert(x + 24, y + 24, 64, 64);
  }
  Vram base;
  for (uint32_t i = 0; i < kVramWords; ++i) base.data()[i] = i * 2654435761u;
  uint64_t reb[2] = {0, 0};
  Vram ref;
  for (int k = 0; k < 2; ++k) {
    Vram v = base;
    GsCore g(v); g.set_strict_golden_compat(false);
    g.set_pal_slots(k == 0 ? 8 : 64);
    g.feed(w.q.data(), w.qwords());
    reb[k] = g.stats().pal_rebuilds;
    if (k == 0) ref = v; else CHECK(same(v, ref));
  }
  CHECK(reb[0] > 300 && reb[1] <= 40);
}

// MODULATE SIMD (p95 23/12): exaustivo t x vc por canal vs formula
// escalar min(255,(t*vc)>>7), canais distintos p/ pegar lane trocada.
static void test_modulate_simd() {
  for (uint32_t t = 0; t < 256; ++t)
    for (uint32_t vc = 0; vc < 256; ++vc) {
      const uint32_t tex = t | ((255 - t) << 8) | ((t ^ 0x5Au) << 16) | (0xA5u << 24);
      const uint32_t c = vc | ((vc ^ 0x3Cu) << 8) | ((255 - vc) << 16) | (vc << 24);
      const uint32_t m = modulate_rgba(tex, c);
      auto ref = [](uint32_t a, uint32_t b) {
        const uint32_t p = (a * b) >> 7; return p > 255 ? 255u : p; };
      CHECK((m & 0xFFu) == ref(t, vc));
      CHECK(((m >> 8) & 0xFFu) == ref(255 - t, vc ^ 0x3Cu));
      CHECK(((m >> 16) & 0xFFu) == ref(t ^ 0x5Au, 255 - vc));
      CHECK((m >> 24) == ref(0xA5u, vc));
    }
}

// Tile geometrico SAT (23/12): tri cruzando borda/canto do scissor
// sem cobrir pixel e rejeitado antes do setup; VRAM identica on/off
// (texturizado IIP direto/generico + flat), contador prova o hit.
static void test_tri_sat_reject() {
  uint32_t s = 424242;
  auto rr = [&] { s = s * 1664525u + 1013904223u; return s >> 8; };
  GifWriter w;
  w.ad_begin(7);
  w.ad(R_FRAME_1, (10ull << 16));
  w.ad(R_XYOFFSET_1, static_cast<uint64_t>(OFX) | (static_cast<uint64_t>(OFY) << 32));
  w.ad(R_SCISSOR_1, (639ull << 16) | (447ull << 48));
  w.ad(R_ZBUF_1, 210ull | (1ull << 24));
  w.ad(R_TEST_1, 0x50000ull);  // zte + GEQUAL
  w.ad(R_ALPHA_1, 0x44ull);
  w.ad(R_TEX0_1, 13440ull | (2ull << 14) | (0x13ull << 20) | (7ull << 26) |
                 (7ull << 30) | (1ull << 34) | (13456ull << 37) | (1ull << 61));
  for (int i = 0; i < 6000; ++i) {
    const bool tex = (i % 3) != 0;
    w.tag(3, true, true, 3u | 8u | (tex ? (1u << 4) : 0u) | (1u << 6) | (1u << 8),
          0, 3, 0x513);
    // centros perto das bordas/cantos: bbox cruza, triangulo nem sempre
    const int cx = int(rr() % 760) - 60, cy = int(rr() % 568) - 60;
    for (int k = 0; k < 3; ++k) {
      const int u = int(rr() % 128), v = int(rr() % 128);
      w.q.push_back(static_cast<uint64_t>(u << 4) |
                    (static_cast<uint64_t>(v << 4) << 32));
      w.q.push_back(0);
      w.rgbaq(Rgba8{uint8_t(rr()), uint8_t(rr()), uint8_t(rr()), 128});
      const int x = cx + int(rr() % 48) - 24, y = cy + int(rr() % 48) - 24;
      w.xyz2(OFX + uint32_t((x << 4) + int(rr() % 16)),
             OFY + uint32_t((y << 4) + int(rr() % 16)),
             0x400000u + (rr() % 0x400000u), false);
    }
  }
  Vram base;
  for (uint32_t i = 0; i < kVramWords; ++i) base.data()[i] = i * 2654435761u;
  Vram a = base, b = base;
  GsCore ga(a), gb(b);
  ga.set_strict_golden_compat(false);
  gb.set_strict_golden_compat(false);
  gb.set_tri_sat_reject_enabled(false);
  ga.feed(w.q.data(), w.qwords());
  gb.feed(w.q.data(), w.qwords());
  CHECK(ga.stats().tri_sat_rej > 0);
  CHECK(gb.stats().tri_sat_rej == 0);
  CHECK(ga.stats().tri_cov == gb.stats().tri_cov);
  CHECK(same(a, b));
}

int main() {
  test_tri_sat_reject();
  test_modulate_simd();
  test_pal_slots();
  test_stq_vertex();
  test_fill_triangle_span();
  test_blend_swar();
  test_tri_generic_span();
  test_fine_funnel();
  test_iip_indexed_generic_modulate();
  test_special_bar_segmented();
  test_special_bar_aa1_separators();
  test_recip_div();
  test_deferred_copy();
  test_feed_bytes_equiv();
  test_dead_self_copy();
  test_const_sprite_fill();
  test_hud_pixel_trace();
  test_clut_buffer_authority();
  test_sprite_dedup();
  test_clamp_region_repeat();
  test_scene_via_gif();
  test_sprite_direct_equiv();
  test_prim_types();
  test_transfers();
  test_movie_quad_packed_uv();
  test_image_split_and_hwreg();
  test_packed_tex0_and_st_q();
  return TEST_RESULT();
}
