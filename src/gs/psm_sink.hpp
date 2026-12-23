// src/gs/psm_sink.hpp — sink de cor do FRAME na VRAM unica (correcao Claude).
// FRAME.PSM so aceita formatos de cor; PSM de textura/Z no FRAME e prim
// nao suportada (contada em skipped_by_reason), nao desenho silencioso
// no formato errado.
#pragma once
#include <algorithm>
#include <cstdint>
#include "gs/clut.hpp"
#include "gs/swizzle.hpp"
#include "gs/vram.hpp"

namespace ur::gs {

constexpr bool frame_psm_supported(uint32_t psm) {
  return psm == sw::PSMCT32 || psm == sw::PSMCT24 || psm == sw::PSMCT16 ||
         psm == sw::PSMCT16S;
}

constexpr uint32_t pack16(uint32_t c) {
  return ((c >> 3) & 0x1Fu) | (((c >> 11) & 0x1Fu) << 5) |
         (((c >> 19) & 0x1Fu) << 10) | (((c >> 31) & 1u) << 15);
}

// fbp em paginas (unidade do FRAME.FBP), fbw em paginas de 64px (FRAME.FBW).
struct VramPsmSink {
  Vram* vram = nullptr;
  uint32_t fbp_pages = 0;
  uint32_t fbw_pages = 1;
  uint32_t psm = sw::PSMCT32;
  uint32_t get(int x, int y) const {
    if (!frame_psm_supported(psm)) return 0;
    const uint32_t raw = sw::read_px(vram->data(), psm, fbp_pages * 32u,
                       std::max<uint32_t>(1u, fbw_pages),
                       static_cast<uint32_t>(x), static_cast<uint32_t>(y));
    if (psm == sw::PSMCT16 || psm == sw::PSMCT16S) return expand16(raw, Texa{});
    if (psm == sw::PSMCT24) return raw | 0x80000000u;
    return raw;
  }
  void put(int x, int y, uint32_t rgba) {
    if (!frame_psm_supported(psm)) return;
    sw::write_px(vram->data(), psm, fbp_pages * 32u,
                 std::max<uint32_t>(1u, fbw_pages),
                 static_cast<uint32_t>(x), static_cast<uint32_t>(y),
                 (psm == sw::PSMCT16 || psm == sw::PSMCT16S) ? pack16(rgba) : rgba);
  }
};

}  // namespace ur::gs
