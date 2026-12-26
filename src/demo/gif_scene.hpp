// src/demo/gif_scene.hpp
#pragma once
#include <cstdint>
#include <utility>
#include <vector>
#include "demo/block_test_scene.hpp"
#include "gs/gif_writer.hpp"

namespace ur::demo {

inline constexpr uint32_t kGifOffset = 2048u * 16u;

struct GifDrawer {
  gs::GifWriter& w;
  void vtx(const gs::Vertex& v) {
    w.rgbaq(v.c);
    w.xyz2(static_cast<uint32_t>(v.x + static_cast<int32_t>(kGifOffset)),
           static_cast<uint32_t>(v.y + static_cast<int32_t>(kGifOffset)), 0, false);
  }
  void tri(const gs::Vertex& a, const gs::Vertex& b, const gs::Vertex& c) {
    w.tag(3, true, true, gs::prim_bits(3, true, 0), 0, 2, 0x51);
    vtx(a); vtx(b); vtx(c);
  }
  void sprite(int32_t x0, int32_t y0, int32_t x1, int32_t y1, gs::Rgba8 c) {
    w.tag(2, true, true, gs::prim_bits(6, false, 0), 0, 2, 0x51);
    vtx(gs::Vertex{gs::fx(x0), gs::fx(y0), c});
    vtx(gs::Vertex{gs::fx(x1), gs::fx(y1), c});
  }
};

inline std::vector<uint64_t> build_gif_scene(uint32_t fbp, uint32_t fbw) {
  gs::GifWriter w;
  gs::gif_setup_frame(w, fbp, fbw, kW, kH, kGifOffset, kGifOffset);
  GifDrawer d{w};
  draw_block_test_scene_t(d);
  return std::move(w.q);
}

} // namespace ur::demo
