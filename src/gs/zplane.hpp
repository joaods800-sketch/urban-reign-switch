// src/gs/zplane.hpp — plano Z fisico na VRAM unica (correcao Claude).
// ZBUF.PSM tem so 4 bits: guarda o nibble baixo do PSM Z completo
// (0=Z32 0x30, 1=Z24 0x31, 2=Z16 0x32, 0xA=Z16S 0x3A). Usar o nibble cru
// como PSM lia/escrevia como CT32/CT24/CT16/CT16S: swizzle sem o xor 0x18
// dos buffers Z e, p/ Z16/Z16S, profundidade no lugar errado da VRAM.
#pragma once
#include <algorithm>
#include <cstdint>
#include "gs/swizzle.hpp"
#include "gs/vram.hpp"

namespace ur::gs {

inline constexpr uint32_t kZpsmInvalid = 0xFFu;

constexpr uint32_t decode_zbuf_psm(uint32_t nibble) {
  switch (nibble & 0xFu) {
    case 0x0: return sw::PSMZ32;
    case 0x1: return sw::PSMZ24;
    case 0x2: return sw::PSMZ16;
    case 0xA: return sw::PSMZ16S;
    default: return kZpsmInvalid;
  }
}

constexpr bool z_psm_supported(uint32_t psm) {
  return psm == sw::PSMZ32 || psm == sw::PSMZ24 || psm == sw::PSMZ16 ||
         psm == sw::PSMZ16S;
}

constexpr uint32_t zmax_for_zpsm(uint32_t zpsm) {
  switch (zpsm) {
    case sw::PSMZ16:
    case sw::PSMZ16S: return 0xFFFFu;
    case sw::PSMZ24: return 0xFFFFFFu;
    default: return 0xFFFFFFFFu;
  }
}

// zbp em paginas (unidade do ZBUF.ZBP), zbw em paginas de 64px (FRAME.FBW).
struct VramZPlane {
  Vram* vram = nullptr;
  uint32_t zbp_pages = 0;
  uint32_t zbw_pages = 1;
  uint32_t zpsm = sw::PSMZ32;  // PSM completo, nunca o nibble do ZBUF
  uint32_t get(int x, int y) const {
    if (!z_psm_supported(zpsm)) return 0;
    return sw::read_px(vram->data(), zpsm, zbp_pages * 32u,
                       std::max<uint32_t>(1u, zbw_pages),
                       static_cast<uint32_t>(x), static_cast<uint32_t>(y));
  }
  void put(int x, int y, uint32_t z) {
    if (!z_psm_supported(zpsm)) return;
    sw::write_px(vram->data(), zpsm, zbp_pages * 32u,
                 std::max<uint32_t>(1u, zbw_pages),
                 static_cast<uint32_t>(x), static_cast<uint32_t>(y), z);
  }
};

}  // namespace ur::gs
