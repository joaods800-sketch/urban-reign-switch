// tests/test_swizzle.cpp
#include <vector>

#include "check.hpp"
#include "gs/swizzle.hpp"
#include "gs/vram.hpp"
#include "util/crc32.hpp"

using namespace ur::gs;
using ur::util::crc32_words_le;

// CRC da imagem 256x256 (raster) dos endereços, com bw=4 e bp=0
template <class F>
uint32_t map_crc(F f) {
  std::vector<uint32_t> v;
  v.reserve(256 * 256);
  for (uint32_t y = 0; y < 256; ++y)
    for (uint32_t x = 0; x < 256; ++x) v.push_back(f(x, y));
  return crc32_words_le(v.data(), v.size());
}

int main() {
  CHECK(map_crc([](uint32_t x, uint32_t y) { return sw::off_ct32(4, x, y); }) == 0xB0FF22C8u);
  CHECK(map_crc([](uint32_t x, uint32_t y) { return sw::off_ct32(4, x, y, 0x18); }) == 0x2320ABA9u);
  CHECK(map_crc([](uint32_t x, uint32_t y) { return sw::off_ct16(4, x, y); }) == 0x4F6C360Au);
  CHECK(map_crc([](uint32_t x, uint32_t y) { return sw::off_ct16(4, x, y, true); }) == 0x0AB3DA89u);
  CHECK(map_crc([](uint32_t x, uint32_t y) { return sw::off_t8(4, x, y); }) == 0xD97BAA59u);
  CHECK(map_crc([](uint32_t x, uint32_t y) { return sw::off_t4(4, x, y); }) == 0x98628748u);

  // CT32 novo == addr_ct32 antigo (fbp em páginas -> bp = fbp*32)
  for (uint32_t y = 0; y < 96; y += 7)
    for (uint32_t x = 0; x < 256; x += 5) {
      CHECK(sw::ct32_word(3u * 32u, 5, x, y, 0) == addr_ct32(3, 5, x, y));
      CHECK(sw::ct32_word(3u * 32u, 5, x, y, 0x18) == addr_zt32(3, 5, x, y));
    }

  // bijeção dentro de uma página
  auto bij = [](uint32_t w, uint32_t h, uint32_t n, auto f) {
    std::vector<uint8_t> seen(n, 0);
    for (uint32_t y = 0; y < h; ++y)
      for (uint32_t x = 0; x < w; ++x) {
        const uint32_t a = f(x, y);
        if (a >= n || seen[a]) return false;
        seen[a] = 1;
      }
    return true;
  };
  CHECK(bij(64, 32, 2048, [](uint32_t x, uint32_t y) { return sw::off_ct32(1, x, y); }));
  CHECK(bij(64, 64, 4096, [](uint32_t x, uint32_t y) { return sw::off_ct16(1, x, y); }));
  CHECK(bij(128, 64, 8192, [](uint32_t x, uint32_t y) { return sw::off_t8(2, x, y); }));
  CHECK(bij(128, 128, 16384, [](uint32_t x, uint32_t y) { return sw::off_t4(2, x, y); }));
  CHECK(bij(256, 256, 65536, [](uint32_t x, uint32_t y) { return sw::off_t4(4, x, y); }));

  // leitura/escrita em todos os PSM, sem colisão
  Vram v;
  const uint32_t psms[] = {sw::PSMCT32, sw::PSMCT24, sw::PSMCT16, sw::PSMCT16S, sw::PSMT8,
                           sw::PSMT4, sw::PSMT8H, sw::PSMT4HL, sw::PSMT4HH, sw::PSMZ32,
                           sw::PSMZ24, sw::PSMZ16, sw::PSMZ16S};
  for (uint32_t psm : psms) {
    v.clear(0);
    uint32_t h = 0x12345678u ^ psm;
    auto rnd = [&] {
      h = h * 1664525u + 1013904223u;
      return h >> 8;
    };
    uint32_t want[20][20];
    for (uint32_t y = 0; y < 20; ++y)
      for (uint32_t x = 0; x < 20; ++x) {
        want[y][x] = rnd();
        sw::write_px(v.data(), psm, 0, 2, x, y, want[y][x]);
      }
    const uint32_t bpp = sw::psm_stream_bpp(psm);
    const uint32_t mask = bpp >= 32 ? 0xFFFFFFFFu : ((1u << bpp) - 1u);
    size_t bad = 0;
    for (uint32_t y = 0; y < 20; ++y)
      for (uint32_t x = 0; x < 20; ++x)
        if (sw::read_px(v.data(), psm, 0, 2, x, y) != (want[y][x] & mask)) ++bad;
    CHECK(bad == 0);
  }
  return TEST_RESULT();
}
