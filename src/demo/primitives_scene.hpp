#pragma once
#include <cstdint>
#include <vector>
#include "gs/gs_core.hpp"
#include "gs/vram.hpp"

namespace ur::demo {

inline constexpr int kPrimitivesW = 64;
inline constexpr int kPrimitivesH = 64;

inline std::vector<uint64_t> build_primitives_scene(uint32_t fbp, uint32_t fbw) {
  std::vector<uint64_t> q;
  auto push_ad = [&](uint64_t v, uint8_t reg) { q.push_back(v); q.push_back(reg); };
  const uint64_t frame1 = uint64_t(fbp) | (uint64_t(fbw) << 16);
  const uint64_t scissor1 = uint64_t(kPrimitivesW - 1) << 16 |
                            (uint64_t(kPrimitivesH - 1) << 48);
  const uint64_t test1 = 1ull | (5ull << 1) | (128ull << 4);
  q.push_back(uint64_t(19) | (uint64_t(1) << 60));  // 19 pares A+D
  q.push_back(0xE);
  push_ad(frame1, gs::R_FRAME_1);
  push_ad(scissor1, gs::R_SCISSOR_1);
  push_ad(test1, gs::R_TEST_1);
  push_ad(0u, gs::R_PRIM);
  push_ad(0xFF20E0FFu, gs::R_RGBAQ);
  push_ad(uint64_t(8 * 16) | (uint64_t(8 * 16) << 16) | (uint64_t(100) << 32), gs::R_XYZ2);
  push_ad(1u | (1u << 3), gs::R_PRIM);
  push_ad(0xFF0000FFu, gs::R_RGBAQ);
  push_ad(uint64_t(4 * 16) | (uint64_t(20 * 16) << 16) | (uint64_t(50) << 32), gs::R_XYZ2);
  push_ad(0xFF00FF00u, gs::R_RGBAQ);
  push_ad(uint64_t(56 * 16) | (uint64_t(20 * 16) << 16) | (uint64_t(200) << 32), gs::R_XYZ2);
  push_ad(2u | (1u << 3), gs::R_PRIM);
  push_ad(0xFFFF8000u, gs::R_RGBAQ);
  push_ad(uint64_t(8 * 16) | (uint64_t(36 * 16) << 16) | (uint64_t(80) << 32), gs::R_XYZ2);
  push_ad(0xFFFFFF00u, gs::R_RGBAQ);
  push_ad(uint64_t(32 * 16) | (uint64_t(52 * 16) << 16) | (uint64_t(90) << 32), gs::R_XYZ2);
  push_ad(uint64_t(40 * 16) | (uint64_t(36 * 16) << 16) | (uint64_t(95) << 32), gs::R_XYZ3);
  push_ad(0xFFFF00FFu, gs::R_RGBAQ);
  push_ad(uint64_t(58 * 16) | (uint64_t(52 * 16) << 16) | (uint64_t(110) << 32), gs::R_XYZ2);
  return q;
}

inline void draw_primitives_scene(gs::Vram& vram, uint32_t fbp, uint32_t fbw) {
  const auto q = build_primitives_scene(fbp, fbw);
  gs::GsCore core(vram);
  core.feed(q.data(), q.size() / 2);
}

}  // namespace ur::demo
