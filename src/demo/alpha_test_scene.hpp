#pragma once
#include <cstdint>
#include "gs/alpha_test.hpp"
#include "gs/raster.hpp"
#include "gs/sinks.hpp"
#include "gs/vram.hpp"

namespace ur::demo {

inline constexpr int kAlphaTestW = 32;
inline constexpr int kAlphaTestH = 24;

inline uint64_t make_test_reg(bool ate, gs::AlphaTestFunc func, uint8_t ref,
                              gs::AlphaFailAction fail_action) {
  return (ate ? 1ull : 0ull) | (uint64_t(func) << 1) |
         (uint64_t(ref) << 4) | (uint64_t(fail_action) << 12);
}

inline void draw_alpha_test_scene(gs::Vram& vram, uint32_t fbp, uint32_t fbw) {
  gs::VramSink base{&vram, fbp, fbw};
  const gs::Scissor sc{0, 0, kAlphaTestW, kAlphaTestH};
  gs::fill_sprite(base, 0, 0, kAlphaTestW, kAlphaTestH, gs::Rgba8{16, 24, 48, 255}, sc, 10);
  const uint64_t test_cfg = make_test_reg(true, gs::AlphaTestFunc::Gequal, 128,
                                          gs::AlphaFailAction::Keep);
  gs::GsAlphaTestSink<gs::VramSink> at_sink{base, gs::decode_alpha_test(test_cfg)};
  gs::fill_sprite(at_sink, 2, 4, 14, 20, gs::Rgba8{240, 40, 40, 96}, sc, 20);
  gs::fill_sprite(at_sink, 18, 4, 30, 20, gs::Rgba8{40, 220, 90, 220}, sc, 20);
}

}  // namespace ur::demo
