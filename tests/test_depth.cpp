#include <cstdint>
#include <cstdio>
#include <vector>

#include "gs/alpha.hpp"
#include "gs/depth.hpp"
#include "gs/raster.hpp"

struct PixelSink {
  int w, h;
  std::vector<uint32_t> px;
  PixelSink(int width, int height)
      : w(width), h(height), px(static_cast<size_t>(width) * height, 0) {}
  uint32_t get(int x, int y) const {
    return px[static_cast<size_t>(y) * w + x];
  }
  void put(int x, int y, uint32_t p) {
    px[static_cast<size_t>(y) * w + x] = p;
  }
  void put(int x, int y, uint32_t p, uint32_t) { put(x, y, p); }
};

static uint32_t crc32_words(const std::vector<uint32_t>& px) {
  uint32_t crc = 0xFFFFFFFFu;
  for (uint32_t word : px) {
    word |= 0xFF000000u;
    for (unsigned byte = 0; byte < 4; ++byte) {
      crc ^= (word >> (byte * 8)) & 0xFFu;
      for (unsigned bit = 0; bit < 8; ++bit)
        crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
  }
  return ~crc;
}

int main() {
  using namespace ur::gs;
  PixelSink color(16, 12);
  DepthPlane z(16, 12, 0);
  for (int y = 0; y < color.h; ++y)
    for (int x = 0; x < color.w; ++x)
      color.put(x, y, 0xFF101820u);

  // GEQUAL/Greater semantics are explicit. New larger Z wins in this test.
  GsDepthSink<PixelSink> depth{color, z, true, true, DepthFunc::Greater};
  fill_sprite(depth, 1, 2, 10, 9, Rgba8{240, 48, 32, 255}, Scissor{0, 0, 16, 12}, 0x80000000u);
  fill_sprite(depth, 6, 4, 15, 11, Rgba8{32, 220, 64, 255}, Scissor{0, 0, 16, 12}, 0x40000000u);
  fill_sprite(depth, 8, 0, 13, 6, Rgba8{48, 96, 240, 255}, Scissor{0, 0, 16, 12}, 0xC0000000u);
  fill_sprite(depth, 9, 4, 14, 8, Rgba8{240, 208, 32, 255}, Scissor{0, 0, 16, 12}, 0xA0000000u);

  if (color.get(7, 5) != pack(Rgba8{240, 48, 32, 255}) ||
      color.get(9, 2) != pack(Rgba8{48, 96, 240, 255}) ||
      color.get(13, 5) != pack(Rgba8{240, 208, 32, 255}) ||
      z.get(7, 5) != 0x80000000u || z.get(9, 2) != 0xC0000000u) {
    std::fprintf(stderr, "depth ordering/write check failed\n");
    return 1;
  }

  // Equal passes GEQUAL; NEVER rejects; ALWAYS passes without writing Z.
  GsDepthSink<PixelSink> gequal{color, z, true, false, DepthFunc::Gequal};
  gequal.put(0, 0, 0xFFABCDEFu, 0);
  if (color.get(0, 0) != 0xFFABCDEFu) {
    std::fprintf(stderr, "GEQUAL check failed\n");
    return 1;
  }
  GsDepthSink<PixelSink> never{color, z, true, true, DepthFunc::Never};
  never.put(0, 0, 0xFF010203u, 0xFFFFFFFFu);
  if (color.get(0, 0) != 0xFFABCDEFu || z.get(0, 0) != 0) {
    std::fprintf(stderr, "NEVER check failed\n");
    return 1;
  }
  GsDepthSink<PixelSink> always{color, z, true, false, DepthFunc::Always};
  always.put(0, 0, 0xFF556677u, 0xFFFFFFFFu);
  if (color.get(0, 0) != 0xFF556677u || z.get(0, 0) != 0) {
    std::fprintf(stderr, "ALWAYS/no-Z-write check failed\n");
    return 1;
  }

  // Triangle Z is interpolated from the three vertex values.
  PixelSink tri_color(16, 12);
  DepthPlane tri_z(16, 12, 0);
  GsDepthSink<PixelSink> tri_sink{tri_color, tri_z, true, true, DepthFunc::Greater};
  fill_triangle(tri_sink,
      Vertex{fx(1), fx(1), Rgba8{255, 0, 0, 255}, 100},
      Vertex{fx(14), fx(1), Rgba8{0, 255, 0, 255}, 200},
      Vertex{fx(1), fx(10), Rgba8{0, 0, 255, 255}, 300},
      Scissor{0, 0, 16, 12});
  if (tri_z.get(4, 3) <= 100u || tri_z.get(4, 3) >= 300u) {
    std::fprintf(stderr, "triangle Z interpolation check failed\n");
    return 1;
  }

  // Alpha is applied only after the depth adapter accepts the fragment.
  z.clear(0);
  GsDepthSink<PixelSink> depth_for_alpha{color, z, true, true, DepthFunc::Greater};
  GsAlphaSink<GsDepthSink<PixelSink>> alpha{depth_for_alpha, true, 0x44u};
  color.put(2, 2, 0xFF301008u);
  alpha.put(2, 2, 0x4040C0F0u, 0x10u);
  const uint32_t accepted = color.get(2, 2);
  alpha.put(2, 2, 0x40FFFFFFu, 0x08u);  // fails depth, must not blend
  if (color.get(2, 2) != accepted || z.get(2, 2) != 0x10u) {
    std::fprintf(stderr, "alpha/depth ordering check failed\n");
    return 1;
  }

  const uint32_t crc = crc32_words(color.px);
  std::printf("depth_crc=%08X\n", crc);
  constexpr uint32_t kGolden = 0x864ABD39u;
  if (kGolden != 0u && crc != kGolden) {
    std::fprintf(stderr, "golden mismatch: expected %08X, got %08X\n", kGolden, crc);
    return 1;
  }
  return 0;
}
