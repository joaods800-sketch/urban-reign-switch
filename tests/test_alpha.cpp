// tests/test_alpha.cpp
#include <cstdint>
#include <cstdio>
#include <vector>

#include "gs/alpha.hpp"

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
};

static uint32_t crc32_words(const std::vector<uint32_t>& px) {
  uint32_t crc = 0xFFFFFFFFu;
  for (uint32_t word : px) {
    // Match scanout_rgba(): display alpha is forced opaque.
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

  // GS ALPHA: (Cs - Cd) * As / 128 + Cd, equivalent to source-alpha blend.
  constexpr uint64_t src_over =
      (uint64_t{0} << 0) | (uint64_t{1} << 2) |
      (uint64_t{0} << 4) | (uint64_t{1} << 6);
  PixelSink sink(16, 12);

  // Background: opaque dark blue.
  for (int y = 0; y < sink.h; ++y)
    for (int x = 0; x < sink.w; ++x)
      sink.put(x, y, 0xFF301008u);

  // Three overlapping source rectangles with distinct alpha.
  GsAlphaSink<PixelSink> blend{sink, true, src_over};
  for (int y = 2; y < 9; ++y)
    for (int x = 1; x < 10; ++x)
      blend.put(x, y, 0x4040C0F0u);
  for (int y = 4; y < 11; ++y)
    for (int x = 6; x < 15; ++x)
      blend.put(x, y, 0x60E02040u);
  for (int y = 0; y < 5; ++y)
    for (int x = 9; x < 13; ++x)
      blend.put(x, y, 0x4060F020u);

  // Exact equation sanity checks.
  if (gs_alpha_blend(0x4040C0F0u, 0xFF301008u, src_over) != 0x4038687Cu) {
    std::fprintf(stderr, "half-alpha equation check failed\\n");
    return 1;
  }
  if (gs_alpha_blend(0x80112233u, 0xFFABCDEFu, src_over) != 0x80112233u) {
    std::fprintf(stderr, "GS 0x80 full-alpha check failed\\n");
    return 1;
  }
  PixelSink bypass_target(1, 1);
  bypass_target.put(0, 0, 0xFFABCDEFu);
  GsAlphaSink<PixelSink> bypass{bypass_target, false, src_over};
  bypass.put(0, 0, 0x40112233u);
  if (bypass_target.get(0, 0) != 0x40112233u) {
    std::fprintf(stderr, "ABE-off bypass check failed\\n");
    return 1;
  }

  const uint32_t crc = crc32_words(sink.px);
  std::printf("alpha_crc=%08X\n", crc);
  constexpr uint32_t kGolden = 0xE947061Bu;
  if (crc != kGolden) {
    std::fprintf(stderr, "golden mismatch: expected %08X, got %08X\n", kGolden, crc);
    return 1;
  }
  return 0;
}
