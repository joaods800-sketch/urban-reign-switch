// tests/test_raster.cpp
#include <vector>

#include "check.hpp"
#include "gs/raster.hpp"

using namespace ur::gs;

struct CountSink {
  int w, h;
  std::vector<uint8_t> n;
  int writes = 0;
  CountSink(int w_, int h_) : w(w_), h(h_), n(static_cast<size_t>(w_) * h_, 0) {}
  void put(int x, int y, uint32_t) {
    CHECK(x >= 0 && x < w && y >= 0 && y < h);
    if (x >= 0 && x < w && y >= 0 && y < h) ++n[static_cast<size_t>(y) * w + x];
    ++writes;
  }
};
struct ColorSink {
  uint32_t last = 0;
  int writes = 0, bad = 0;
  uint32_t expect;
  explicit ColorSink(uint32_t e) : expect(e) {}
  void put(int, int, uint32_t c) {
    ++writes;
    if (c != expect) ++bad;
  }
};

static uint32_t s_rng = 12345;
static uint32_t next() {
  s_rng = s_rng * 1664525u + 1013904223u;
  return s_rng >> 8;
}

int main() {
  const int W = 640, H = 448;
  const Scissor full{0, 0, W, H};
  const Rgba8 any{1, 2, 3, 255};

  for (int it = 0; it < 500; ++it) {
    const int32_t x0 = static_cast<int32_t>(next() % (300 * 16)), y0 = static_cast<int32_t>(next() % (200 * 16));
    const int32_t x1 = x0 + 1 + static_cast<int32_t>(next() % (200 * 16));
    const int32_t y1 = y0 + 1 + static_cast<int32_t>(next() % (200 * 16));
    const Vertex a{x0, y0, any}, b{x1, y0, any}, c{x1, y1, any}, d{x0, y1, any};
    for (int split = 0; split < 2; ++split) {
      CountSink s(W, H);
      if (split == 0) {
        fill_triangle(s, a, b, c, full);
        fill_triangle(s, a, c, d, full);
      } else {
        fill_triangle(s, a, b, d, full);
        fill_triangle(s, b, c, d, full);
      }
      int mism = 0;
      const int ya = std::max(0, y0 / 16 - 2), yb = std::min(H - 1, y1 / 16 + 2);
      const int xa = std::max(0, x0 / 16 - 2), xb = std::min(W - 1, x1 / 16 + 2);
      for (int y = ya; y <= yb; ++y)
        for (int x = xa; x <= xb; ++x) {
          const int32_t cx = x * 16 + 8, cy = y * 16 + 8;
          const int expected = (cx >= x0 && cx < x1 && cy >= y0 && cy < y1) ? 1 : 0;
          if (s.n[static_cast<size_t>(y) * W + x] != expected) ++mism;
        }
      CHECK(mism == 0);
    }
  }

  {
    const Rgba8 col{200, 17, 99, 255};
    ColorSink s(pack(col));
    fill_triangle(s, Vertex{fx(10), fx(10), col}, Vertex{fx(300), fx(40), col}, Vertex{fx(120), fx(300), col}, full);
    CHECK(s.writes > 1000);
    CHECK(s.bad == 0);
  }
  {
    CountSink s(W, H);
    fill_triangle(s, Vertex{fx(0), fx(0), any}, Vertex{fx(50), fx(50), any}, Vertex{fx(100), fx(100), any}, full);
    CHECK(s.writes == 0);
  }
  {
    CountSink s(W, H);
    const Scissor sc{100, 100, 200, 150};
    fill_triangle(s, Vertex{fx(0), fx(0), any}, Vertex{fx(639), fx(0), any}, Vertex{fx(0), fx(447), any}, sc);
    int outside = 0;
    for (int y = 0; y < H; ++y)
      for (int x = 0; x < W; ++x)
        if (s.n[static_cast<size_t>(y) * W + x] && !(x >= 100 && x < 200 && y >= 100 && y < 150)) ++outside;
    CHECK(outside == 0);
    CHECK(s.writes > 0);
  }
  return TEST_RESULT();
}
