#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>
#include "demo/primitives_scene.hpp"
#include "gs/gs_core.hpp"
#include "gs/vram.hpp"
#include "util/crc32.hpp"

using namespace ur::gs;

int main() {
  Vram vram;
  ur::demo::draw_primitives_scene(vram, 0, 10);
  assert(vram.data()[addr_ct32(0, 10, 8, 8)] == 0xFF20E0FFu);
  assert(vram.data()[addr_ct32(0, 10, 4, 20)] == 0xFF0000FFu);
  assert(vram.data()[addr_ct32(0, 10, 56, 20)] == 0xFF00FF00u);
  assert(vram.data()[addr_ct32(0, 10, 8, 36)] == 0xFFFF8000u);
  assert(vram.data()[addr_ct32(0, 10, 32, 52)] == 0xFFFFFF00u);
  // ADC (XYZ3) não desenha o segmento do salto; (40,36) só aparece como
  // início do segmento seguinte, com a cor capturada no XYZ3 (amarelo).
  assert(vram.data()[addr_ct32(0, 10, 40, 36)] == 0xFFFFFF00u);
  assert(vram.data()[addr_ct32(0, 10, 58, 52)] == 0xFFFF00FFu);

  std::vector<uint32_t> region(size_t(ur::demo::kPrimitivesW) * ur::demo::kPrimitivesH);
  for (int y = 0; y < ur::demo::kPrimitivesH; ++y)
    for (int x = 0; x < ur::demo::kPrimitivesW; ++x)
      region[size_t(y) * ur::demo::kPrimitivesW + x] = vram.data()[addr_ct32(0, 10, x, y)];
  const uint32_t crc = ur::util::crc32_words_le(region.data(), region.size(), 0xFF000000u);
  assert(crc == 0x3430257Cu);  // golden Entrega 6 (Gemini), Claude revisa depois
  std::cout << "primitives host checks PASS crc=" << std::hex << crc << "\n";
  return 0;
}
