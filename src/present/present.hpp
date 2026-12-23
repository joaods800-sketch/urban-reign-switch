// src/present/present.hpp
// Escala vizinho-mais-próximo em inteiros, com pillarbox/letterbox centralizado.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ur::present {

inline void blit_nearest_fit(const uint32_t* src, int sw, int sh, uint32_t* dst, int dw, int dh,
                             size_t dstride_px, uint32_t bg) {
  int ow = static_cast<int>(static_cast<int64_t>(sw) * dh / sh);
  int oh = dh;
  if (ow > dw) {
    ow = dw;
    oh = static_cast<int>(static_cast<int64_t>(sh) * dw / sw);
  }
  const int ox = (dw - ow) / 2;
  const int oy = (dh - oh) / 2;
  for (int y = 0; y < dh; ++y) {
    uint32_t* row = dst + static_cast<size_t>(y) * dstride_px;
    for (int x = 0; x < dw; ++x) row[x] = bg;
  }
  std::vector<int> sx(static_cast<size_t>(ow));
  for (int x = 0; x < ow; ++x)
    sx[static_cast<size_t>(x)] = static_cast<int>((static_cast<int64_t>(2 * x + 1) * sw) / (2 * static_cast<int64_t>(ow)));
  for (int y = 0; y < oh; ++y) {
    const int syi = static_cast<int>((static_cast<int64_t>(2 * y + 1) * sh) / (2 * static_cast<int64_t>(oh)));
    const uint32_t* srow = src + static_cast<size_t>(syi) * static_cast<size_t>(sw);
    uint32_t* row = dst + static_cast<size_t>(oy + y) * dstride_px + static_cast<size_t>(ox);
    for (int x = 0; x < ow; ++x) row[x] = srow[sx[static_cast<size_t>(x)]];
  }
}

}  // namespace ur::present
