// tests/test_z16_frame_psm.cpp — correcao Claude: ZBUF nibble -> PSM Z
// completo (Z16/Z16S no swizzle Z, nao CT16/CT16S), FRAME so PSM de cor,
// skipped_by_reason/last_*_psm.
#include <utility>
#include "check.hpp"
#include "gs/gif_writer.hpp"
#include "gs/gs_core.hpp"
#include "gs/psm_sink.hpp"
#include "gs/swizzle.hpp"
#include "gs/vram.hpp"
#include "gs/zplane.hpp"

using namespace ur::gs;

static constexpr uint32_t OFX = 2048u * 16u, OFY = 2048u * 16u;

static void setup(GifWriter& w, uint32_t frame_psm, uint32_t z_nibble) {
  w.ad_begin(5);
  w.ad(R_FRAME_1, 0u | (10ull << 16) | (static_cast<uint64_t>(frame_psm) << 24));
  w.ad(R_ZBUF_1, 100u | (static_cast<uint64_t>(z_nibble) << 24));  // zbp=100, zmsk=0
  w.ad(R_TEST_1, (1ull << 16) | (3ull << 17));  // zte=1, ztst=GREATER
  w.ad(R_XYOFFSET_1, OFX | (static_cast<uint64_t>(OFY) << 32));
  w.ad(R_SCISSOR_1, (639ull << 16) | (447ull << 48));
}

static void sprite(GifWriter& w, Rgba8 c, uint32_t z) {
  w.tag(2, true, true, 6u, 0, 2, 0x51);
  w.rgbaq(c); w.xyz2(OFX + 16u * 16u, OFY + 16u * 16u, z, false);
  w.rgbaq(c); w.xyz2(OFX + 64u * 16u, OFY + 64u * 16u, z, false);
}

int main() {
  CHECK(decode_zbuf_psm(0x0) == sw::PSMZ32);
  CHECK(decode_zbuf_psm(0x1) == sw::PSMZ24);
  CHECK(decode_zbuf_psm(0x2) == sw::PSMZ16);
  CHECK(decode_zbuf_psm(0xA) == sw::PSMZ16S);
  CHECK(!z_psm_supported(decode_zbuf_psm(0x3)));
  CHECK(frame_psm_supported(sw::PSMCT32) && frame_psm_supported(sw::PSMCT24) &&
        frame_psm_supported(sw::PSMCT16) && frame_psm_supported(sw::PSMCT16S));
  CHECK(!frame_psm_supported(sw::PSMT8) && !frame_psm_supported(sw::PSMZ16));

  for (const auto& cfg : {std::pair<uint32_t, uint32_t>{0x2, sw::PSMZ16},
                          {0xA, sw::PSMZ16S}}) {
    Vram v; v.clear(0);
    GifWriter w;
    setup(w, sw::PSMCT32, cfg.first);
    sprite(w, Rgba8{255, 0, 0, 255}, 0x8000u);
    sprite(w, Rgba8{0, 255, 0, 255}, 0x4000u);  // z menor: GREATER bloqueia
    GsCore g(v);
    g.set_strict_golden_compat(false);
    g.feed(w.q.data(), w.qwords());
    CHECK(g.stats().unsupported_prims == 0);
    CHECK(g.stats().prims == 2);
    CHECK(g.active_zpsm(0) == cfg.second);
    CHECK(g.stats().last_z_psm == cfg.second);
    CHECK(g.stats().last_frame_psm == sw::PSMCT32);
    // cor vermelha preservada (segundo sprite barrado pelo Z16)
    CHECK(sw::read_px(v.data(), sw::PSMCT32, 0, 10, 32, 32) == 0xFF0000FFu);
    // profundidade no enderecamento Z (xor 0x18), nao no CT16 cru
    CHECK(sw::read_px(v.data(), cfg.second, 100u * 32u, 10, 32, 32) == 0x8000u);
    const uint32_t ct_psm = cfg.second == sw::PSMZ16 ? sw::PSMCT16 : sw::PSMCT16S;
    CHECK(sw::read_px(v.data(), ct_psm, 100u * 32u, 10, 32, 32) != 0x8000u);
  }

  {  // FRAME com PSM de textura: pula e conta o motivo
    Vram v; v.clear(0);
    GifWriter w;
    setup(w, sw::PSMT8, 0x2);
    sprite(w, Rgba8{255, 0, 0, 255}, 0x8000u);
    GsCore g(v);
    g.set_strict_golden_compat(false);
    g.feed(w.q.data(), w.qwords());
    CHECK(g.stats().prims == 0);
    CHECK(g.stats().unsupported_prims == 1);
    CHECK(g.stats().skipped_by_reason[2] == 1);  // U_PSM
    CHECK(g.stats().last_skip_mask == U_PSM);
    CHECK(g.stats().last_frame_psm == sw::PSMT8);
  }

  {  // ZBUF nibble invalido com zte: pula por U_DEPTH
    Vram v; v.clear(0);
    GifWriter w;
    setup(w, sw::PSMCT32, 0x3);
    sprite(w, Rgba8{255, 0, 0, 255}, 0x8000u);
    GsCore g(v);
    g.set_strict_golden_compat(false);
    g.feed(w.q.data(), w.qwords());
    CHECK(g.stats().prims == 0);
    CHECK(g.stats().skipped_by_reason[10] == 1);  // U_DEPTH
  }

  {  // FRAME CT16S desenha (psm_sink)
    Vram v; v.clear(0);
    GifWriter w;
    setup(w, sw::PSMCT16S, 0xA);
    sprite(w, Rgba8{255, 255, 255, 255}, 0x8000u);
    GsCore g(v);
    g.set_strict_golden_compat(false);
    g.feed(w.q.data(), w.qwords());
    CHECK(g.stats().unsupported_prims == 0);
    CHECK(sw::read_px(v.data(), sw::PSMCT16S, 0, 10, 32, 32) != 0);
  }
  return TEST_RESULT();
}
