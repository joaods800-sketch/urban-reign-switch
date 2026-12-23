// tests/test_scene.cpp
#include <algorithm>
#include <vector>

#include "check.hpp"
#include "demo/block_test_scene.hpp"
#include "gs/raster.hpp"
#include "gs/scanout.hpp"
#include "gs/sinks.hpp"
#include "gs/vram.hpp"
#include "present/present.hpp"
#include "util/crc32.hpp"

using namespace ur;
using namespace ur::gs;

static uint32_t crc_of(const std::vector<uint32_t>& v) {
  return util::crc32_words_le(v.data(), v.size(), 0xFF000000u);
}

int main() {
  const int W = demo::kW, H = demo::kH;

  LinearSink ref(W, H);
  demo::draw_block_test_scene(ref);
  int holes = 0;
  for (uint32_t p : ref.px)
    if ((p >> 24) != 0xFF) ++holes;
  CHECK(holes == 0);
  const uint32_t crc_ref = crc_of(ref.px);

  struct Cfg {
    uint32_t fbp, fbw;
  };
  const Cfg cfgs[] = {{0, 10}, {0, 16}, {100, 10}, {37, 12}};
  for (const Cfg& cfg : cfgs) {
    Vram v;
    VramSink vs{&v, cfg.fbp, cfg.fbw};
    demo::draw_block_test_scene(vs);

    int mism = 0;
    for (int y = 0; y < H; ++y)
      for (int x = 0; x < W; ++x)
        if (v.data()[addr_ct32(cfg.fbp, cfg.fbw, x, y)] != ref.px[static_cast<size_t>(y) * W + x]) ++mism;
    CHECK(mism == 0);

    std::vector<uint32_t> out(static_cast<size_t>(W) * H);
    scanout_rgba(v, DispFb{cfg.fbp, cfg.fbw, W, H}, out.data(), W);
    CHECK(crc_of(out) == crc_ref);

    if (cfg.fbp == 0 && cfg.fbw == 10) {
      {
        Vram bad;
        std::copy(v.data(), v.data() + kVramWords, bad.data());
        const uint32_t a = addr_ct32(0, 10, 0, 0) & ~63u;
        const uint32_t b = addr_ct32(0, 10, 8, 0) & ~63u;
        for (int i = 0; i < 64; ++i) std::swap(bad.data()[a + i], bad.data()[b + i]);
        std::vector<uint32_t> o2(out.size());
        scanout_rgba(bad, DispFb{0, 10, W, H}, o2.data(), W);
        CHECK(crc_of(o2) != crc_ref);
      }
      {
        Vram bad;
        std::copy(v.data(), v.data() + kVramWords, bad.data());
        bad.data()[addr_ct32(0, 10, 100, 100)] ^= 1u;
        std::vector<uint32_t> o2(out.size());
        scanout_rgba(bad, DispFb{0, 10, W, H}, o2.data(), W);
        CHECK(crc_of(o2) != crc_ref);
      }
    }
  }

  {
    std::vector<uint32_t> src(64 * 48), dst(64 * 48, 0);
    for (size_t i = 0; i < src.size(); ++i) src[i] = static_cast<uint32_t>(i * 2654435761u);
    present::blit_nearest_fit(src.data(), 64, 48, dst.data(), 64, 48, 64, 0);
    CHECK(src == dst);
  }
  {
    const int OW = 1920, OH = 1080;
    std::vector<uint32_t> src(static_cast<size_t>(W) * H, 0xFF112233u), dst(static_cast<size_t>(OW) * OH, 0);
    present::blit_nearest_fit(src.data(), W, H, dst.data(), OW, OH, OW, 0xFF000000u);
    CHECK(dst[0] == 0xFF000000u);
    CHECK(dst[static_cast<size_t>(OH / 2) * OW + OW / 2] == 0xFF112233u);
    CHECK(dst[static_cast<size_t>(OH / 2) * OW + (OW - 1)] == 0xFF000000u);
  }
  return TEST_RESULT();
}
