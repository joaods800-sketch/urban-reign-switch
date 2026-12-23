// tests/test_scanout_stats.cpp — GS-NZ-BUF: nz_rgb/nz_alpha/max_rgb por buffer.
// Separa "nada escrito" de "escrito preto (so alfa)" de "RGB presente".
#include "check.hpp"
#include "gs/scanout.hpp"
#include <vector>

using namespace ur::gs;

int main() {
  {  // buffer zerado: tudo 0
    Vram v;
    const DispFb d{0, 10, 640, 448, sw::PSMCT24, 0, 0};
    const ScanoutBufferStats s = scanout_buffer_stats(v, d);
    CHECK(s.nz_rgb == 0 && s.nz_alpha == 0 && s.max_rgb == 0);
  }
  {  // CT32 em fbp=210: 1 pixel RGB+alfa, 1 so alfa (preto escrito), 1 so RGB
    Vram v;
    const uint32_t bp = 210 * 32u;
    sw::write_px(v.data(), sw::PSMCT32, bp, 10, 5, 5, 0x80102030u);   // r=0x30 g=0x20 b=0x10 a=0x80
    sw::write_px(v.data(), sw::PSMCT32, bp, 10, 6, 5, 0xFF000000u);   // so alfa
    sw::write_px(v.data(), sw::PSMCT32, bp, 10, 7, 5, 0x000000C8u);   // so RGB (r=200)
    const DispFb d{210, 10, 640, 448, sw::PSMCT32, 0, 0};
    const ScanoutBufferStats s = scanout_buffer_stats(v, d);
    CHECK(s.nz_rgb == 2);
    CHECK(s.nz_alpha == 2);
    CHECK(s.max_rgb == 200);
    // outro buffer (fbp=0) nao ve esses pixels
    const DispFb d0{0, 10, 640, 448, sw::PSMCT32, 0, 0};
    const ScanoutBufferStats s0 = scanout_buffer_stats(v, d0);
    CHECK(s0.nz_rgb == 0 && s0.nz_alpha == 0 && s0.max_rgb == 0);
  }
  {  // CT24: byte de alfa preservado na palavra conta em nz_alpha
    Vram v;
    sw::write_px(v.data(), sw::PSMCT32, 0, 10, 3, 3, 0x7F000000u);  // alfa cru, RGB preto
    sw::write_px(v.data(), sw::PSMCT24, 0, 10, 4, 3, 0x00000040u);  // r=64
    const DispFb d{0, 10, 640, 448, sw::PSMCT24, 0, 0};
    const ScanoutBufferStats s = scanout_buffer_stats(v, d);
    CHECK(s.nz_rgb == 1);
    CHECK(s.nz_alpha == 1);
    CHECK(s.max_rgb == 64);
  }
  {  // CT16S em fbp=140: bit15 = alfa, canais de 5 bits <<3
    Vram v;
    const uint32_t bp = 140 * 32u;
    sw::write_px(v.data(), sw::PSMCT16S, bp, 10, 2, 2, 0x8000u);                 // so alfa
    sw::write_px(v.data(), sw::PSMCT16S, bp, 10, 3, 2, uint32_t(31u | (16u << 5)));  // r=31<<3, g=16<<3
    const DispFb d{140, 10, 640, 448, sw::PSMCT16S, 0, 0};
    const ScanoutBufferStats s = scanout_buffer_stats(v, d);
    CHECK(s.nz_rgb == 1);
    CHECK(s.nz_alpha == 1);
    CHECK(s.max_rgb == (31u << 3));
  }
  {  // PSM nao suportado / dimensao invalida: zeros, sem crash
    Vram v;
    const DispFb bad{0, 10, 640, 448, sw::PSMT8, 0, 0};
    const ScanoutBufferStats s = scanout_buffer_stats(v, bad);
    CHECK(s.nz_rgb == 0 && s.nz_alpha == 0 && s.max_rgb == 0);
    const DispFb empty{0, 10, 0, 0, sw::PSMCT32, 0, 0};
    const ScanoutBufferStats e = scanout_buffer_stats(v, empty);
    CHECK(e.nz_rgb == 0 && e.nz_alpha == 0 && e.max_rgb == 0);
  }
  {  // scanout por faixas == scanout inteiro (Present bandado, fila 8/8)
    Vram v;
    uint32_t seed = 0x12345678u;
    for (size_t i = 0; i < kVramWords; ++i) {  // VRAM pseudoaleatoria
      seed = seed * 1664525u + 1013904223u; v.data()[i] = seed;
    }
    const uint32_t psms[] = {sw::PSMCT32, sw::PSMCT24, sw::PSMCT16, sw::PSMCT16S};
    for (uint32_t psm : psms) {
      const DispFb d{37, 10, 640, 448, psm, 3, 5};
      std::vector<uint32_t> full(640u * 448u, 0xDEADBEEFu);
      std::vector<uint32_t> banded(640u * 448u, 0xDEADBEEFu);
      scanout_rgba(v, d, full.data(), 640);
      const int nb = 6;
      for (int b = 0; b < nb; ++b)
        scanout_rgba_rows(v, d, banded.data(), 640,
                          448u * uint32_t(b) / nb, 448u * uint32_t(b + 1) / nb);
      CHECK(full == banded);
    }
  }
  return TEST_RESULT();
}
