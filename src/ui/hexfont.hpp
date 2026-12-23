// src/ui/hexfont.hpp
// Fonte 3x5 só de dígitos hex, para o overlay opcional (Triângulo).
#pragma once
#include <cstddef>
#include <cstdint>

namespace ur::ui {

// bit (14 - (linha*3 + coluna)) = pixel aceso.
inline constexpr uint16_t kGlyph3x5[16] = {0x7B6F, 0x2C97, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249,
                                           0x7BEF, 0x7BCF, 0x7BED, 0x6BAE, 0x7927, 0x6B6E, 0x79E7, 0x79E4};

inline void fill_rect(uint32_t* dst, size_t stride, int x, int y, int w, int h, uint32_t c) {
  for (int j = 0; j < h; ++j)
    for (int i = 0; i < w; ++i) dst[static_cast<size_t>(y + j) * stride + static_cast<size_t>(x + i)] = c;
}

inline void draw_hex32(uint32_t* dst, size_t stride, int x, int y, int scale, uint32_t value, uint32_t fg,
                       uint32_t bg) {
  fill_rect(dst, stride, x, y, 33 * scale, 7 * scale, bg);
  for (int d = 0; d < 8; ++d) {
    const uint16_t g = kGlyph3x5[(value >> (28 - 4 * d)) & 0xFu];
    for (int r = 0; r < 5; ++r)
      for (int c = 0; c < 3; ++c)
        if (g & (1u << (14 - (r * 3 + c))))
          fill_rect(dst, stride, x + (1 + d * 4 + c) * scale, y + (1 + r) * scale, scale, scale, fg);
  }
}

}  // namespace ur::ui
