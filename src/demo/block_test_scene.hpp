// src/demo/block_test_scene.hpp
// Cena da Entrega 1 (provada no Switch, CRC D1195719), adaptada ao Drawer.
#pragma once
#include <cstdint>
#include "gs/raster.hpp"
#include "gs/sinks.hpp"

namespace ur::demo {

inline constexpr int kW = 640;
inline constexpr int kH = 448;

struct DirectDrawer {
  gs::VramSink s;
  gs::Scissor sc;
  void tri(const gs::Vertex& a, const gs::Vertex& b, const gs::Vertex& c) {
    gs::fill_triangle(s, a, b, c, sc);
  }
  void sprite(int32_t x0, int32_t y0, int32_t x1, int32_t y1, gs::Rgba8 c) {
    gs::fill_sprite(s, x0, y0, x1, y1, c, sc);
  }
};

template <typename Drawer>
void draw_block_test_scene_t(Drawer& d) {
  using namespace ur::gs;
  const Rgba8 red{255, 0, 0, 255}, green{0, 255, 0, 255}, blue{0, 0, 255, 255};
  const Rgba8 yellow{255, 255, 0, 255}, white{255, 255, 255, 255}, black{0, 0, 0, 255};
  const Rgba8 cyan{0, 255, 255, 255}, magenta{255, 0, 255, 255};

  {
    const Vertex a{fx(0), fx(0), red}, b{fx(kW), fx(0), green};
    const Vertex c{fx(kW), fx(kH), blue}, e{fx(0), fx(kH), yellow};
    d.tri(a, b, c);
    d.tri(a, c, e);
  }
  {
    const int32_t cx = fx(320) + 5, cy = fx(224) + 3;
    const int32_t rx[6] = {90, 45, -45, -90, -45, 45};
    const int32_t ry[6] = {0, 78, 78, 0, -78, -78};
    const Rgba8 rim[6] = {red, yellow, green, cyan, blue, magenta};
    const Vertex ctr{cx, cy, white};
    for (int i = 0; i < 6; ++i) {
      const int j = (i + 1) % 6;
      const Vertex p{cx + rx[i] * 16 + ((i & 1) ? 3 : 0), cy + ry[i] * 16, rim[i]};
      const Vertex q{cx + rx[j] * 16 + ((j & 1) ? 3 : 0), cy + ry[j] * 16, rim[j]};
      d.tri(ctr, p, q);
    }
  }
  auto shallow = [&](int x0, int y0, int x1, int y1, Rgba8 c) {
    const int32_t t = 40;
    const Vertex a{fx(x0), fx(y0), c}, b{fx(x1), fx(y1), c};
    const Vertex bt{fx(x1), fx(y1) + t, c}, at{fx(x0), fx(y0) + t, c};
    d.tri(a, b, bt);
    d.tri(a, bt, at);
  };
  auto steep = [&](int x0, int y0, int x1, int y1, Rgba8 c) {
    const int32_t t = 40;
    const Vertex a{fx(x0), fx(y0), c}, b{fx(x1), fx(y1), c};
    const Vertex bt{fx(x1) + t, fx(y1), c}, at{fx(x0) + t, fx(y0), c};
    d.tri(a, b, bt);
    d.tri(a, bt, at);
  };
  shallow(0, 0, 639, 447, white);
  shallow(0, 447, 639, 0, black);
  shallow(0, 100, 639, 340, white);
  shallow(0, 380, 639, 300, black);
  steep(200, 0, 260, 447, white);
  steep(500, 447, 430, 0, black);

  for (int x = 0; x < kW; x += 64) d.sprite(x, 0, x + 1, kH, cyan);
  for (int y = 0; y < kH; y += 32) d.sprite(0, y, kW, y + 1, cyan);

  for (int by = 0; by < kH / 8; ++by) {
    for (int bx = 0; bx < kW / 8; ++bx) {
      d.sprite(bx * 8, by * 8, bx * 8 + 1, by * 8 + 1, black);
      d.sprite(bx * 8 + 7, by * 8 + 7, bx * 8 + 8, by * 8 + 8, white);
    }
  }
}

template <typename Sink>
void draw_block_test_scene(Sink& s) {
  struct Adapter {
    Sink& s;
    gs::Scissor sc{0, 0, kW, kH};
    void tri(const gs::Vertex& a, const gs::Vertex& b, const gs::Vertex& c) {
      gs::fill_triangle(s, a, b, c, sc);
    }
    void sprite(int32_t x0, int32_t y0, int32_t x1, int32_t y1, gs::Rgba8 c) {
      gs::fill_sprite(s, x0, y0, x1, y1, c, sc);
    }
  } a{s};
  draw_block_test_scene_t(a);
}

} // namespace ur::demo
