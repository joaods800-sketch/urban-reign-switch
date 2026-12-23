#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>
#include "demo/alpha_test_scene.hpp"
#include "gs/alpha_test.hpp"
#include "gs/depth.hpp"
#include "gs/gs_core.hpp"
#include "gs/sinks.hpp"
#include "gs/vram.hpp"
#include "util/crc32.hpp"

using namespace ur::gs;

namespace {
uint32_t run_mode(AlphaTestFunc func, uint8_t ref, uint8_t alpha,
                  AlphaFailAction fail_action, uint32_t dst_init, uint32_t z_init) {
  LinearSink color(1, 1);
  color.put(0, 0, dst_init);
  DepthPlane depth(1, 1, z_init);
  GsDepthSink<LinearSink, DepthPlane> depth_sink{color, depth, true, true, DepthFunc::Greater};
  AlphaTestConfig cfg{true, func, ref, fail_action};
  GsAlphaTestSink<GsDepthSink<LinearSink, DepthPlane>> sink{depth_sink, cfg};
  sink.put(0, 0, (uint32_t(alpha) << 24) | 0x003060C0u, z_init + 100u);
  return color.get(0, 0);
}
}  // namespace

int main() {
  const uint64_t raw = 1ull | (uint64_t(AlphaTestFunc::Gequal) << 1) |
                       (uint64_t(0x80u) << 4) | (uint64_t(AlphaFailAction::RgbOnly) << 12);
  const AlphaTestConfig dec = decode_alpha_test(raw);
  assert(dec.enabled && dec.func == AlphaTestFunc::Gequal &&
         dec.ref == 0x80u && dec.fail_action == AlphaFailAction::RgbOnly);

  assert(!alpha_test_passes(AlphaTestFunc::Never, 255, 0));
  assert(alpha_test_passes(AlphaTestFunc::Always, 0, 255));
  assert(!alpha_test_passes(AlphaTestFunc::Less, 128, 128));
  assert(alpha_test_passes(AlphaTestFunc::Less, 127, 128));
  assert(alpha_test_passes(AlphaTestFunc::Lequal, 128, 128));
  assert(!alpha_test_passes(AlphaTestFunc::Lequal, 129, 128));
  assert(alpha_test_passes(AlphaTestFunc::Equal, 128, 128));
  assert(!alpha_test_passes(AlphaTestFunc::Equal, 127, 128));
  assert(alpha_test_passes(AlphaTestFunc::Gequal, 128, 128));
  assert(!alpha_test_passes(AlphaTestFunc::Gequal, 127, 128));
  assert(alpha_test_passes(AlphaTestFunc::Greater, 129, 128));
  assert(!alpha_test_passes(AlphaTestFunc::Greater, 128, 128));
  assert(!alpha_test_passes(AlphaTestFunc::Notequal, 128, 128));
  assert(alpha_test_passes(AlphaTestFunc::Notequal, 129, 128));

  const uint32_t dst = 0xAA112233u;
  assert(run_mode(AlphaTestFunc::Gequal, 128, 10, AlphaFailAction::Keep, dst, 50) == dst);
  assert(run_mode(AlphaTestFunc::Gequal, 128, 10, AlphaFailAction::FbOnly, dst, 50) == 0x0A3060C0u);
  assert(run_mode(AlphaTestFunc::Gequal, 128, 10, AlphaFailAction::ZbOnly, dst, 50) == dst);
  assert(run_mode(AlphaTestFunc::Gequal, 128, 10, AlphaFailAction::RgbOnly, dst, 50) == 0xAA3060C0u);

  Vram vram;
  ur::demo::draw_alpha_test_scene(vram, 0, 10);
  assert(vram.data()[addr_ct32(0, 10, 6, 10)] == 0xFF301810u);
  assert(vram.data()[addr_ct32(0, 10, 22, 10)] == 0xDC5ADC28u);

  std::vector<uint32_t> region(size_t(ur::demo::kAlphaTestW) * ur::demo::kAlphaTestH);
  for (int y = 0; y < ur::demo::kAlphaTestH; ++y)
    for (int x = 0; x < ur::demo::kAlphaTestW; ++x)
      region[size_t(y) * ur::demo::kAlphaTestW + x] = vram.data()[addr_ct32(0, 10, x, y)];
  const uint32_t crc = ur::util::crc32_words_le(region.data(), region.size(), 0xFF000000u);
  assert(crc == 0x1C941394u);  // golden Entrega 5 (Gemini), Claude revisa depois
  std::cout << "alpha_test host checks PASS crc=" << std::hex << crc << "\n";
  return 0;
}
