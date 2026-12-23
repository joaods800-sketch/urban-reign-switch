// src/gs/vram.hpp
// VRAM do GS: a ÚNICA autoridade de imagem do projeto.
// PSMCT32: página 64x32 px (2048 palavras), bloco 8x8 px (64 palavras).
// ATENÇÃO: as tabelas abaixo vêm de conhecimento do layout do GS e DEVEM ser
// validadas contra um dump real de VRAM (ver "próximos passos").
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ur::gs {

inline constexpr uint32_t kVramWords = 1u << 20;  // 4 MiB
inline constexpr uint32_t kPageWords = 2048;

// Ordem dos blocos dentro de uma página (4 linhas x 8 colunas de blocos).
inline constexpr uint8_t kBlockTable32[4][8] = {
    {0, 1, 4, 5, 16, 17, 20, 21},
    {2, 3, 6, 7, 18, 19, 22, 23},
    {8, 9, 12, 13, 24, 25, 28, 29},
    {10, 11, 14, 15, 26, 27, 30, 31},
};

// Ordem das palavras dentro de um bloco 8x8.
inline constexpr uint8_t kColumnTable32[8][8] = {
    {0, 1, 4, 5, 8, 9, 12, 13},
    {2, 3, 6, 7, 10, 11, 14, 15},
    {16, 17, 20, 21, 24, 25, 28, 29},
    {18, 19, 22, 23, 26, 27, 30, 31},
    {32, 33, 36, 37, 40, 41, 44, 45},
    {34, 35, 38, 39, 42, 43, 46, 47},
    {48, 49, 52, 53, 56, 57, 60, 61},
    {50, 51, 54, 55, 58, 59, 62, 63},
};


// PSMZ32 uses the GS page geometry but a Z-specific block and column order.
// zbp is in GS pages (2048 words); zbw is pages per row.
inline constexpr uint8_t kColumnTableZ32[2][8] = {
    {0, 1, 4, 5, 8, 9, 12, 13},
    {2, 3, 6, 7, 10, 11, 14, 15},
};

constexpr uint32_t addr_zt32(uint32_t zbp, uint32_t zbw, uint32_t x, uint32_t y) {
  const uint32_t page = zbp + (y >> 5) * zbw + (x >> 6);
  const uint32_t ct_block = kBlockTable32[(y >> 3) & 3u][(x >> 3) & 7u];
  const uint32_t z_block = ct_block ^ 0x18u;
  const uint32_t bx = x & 7u;
  const uint32_t by = y & 7u;
  const uint32_t column = by >> 1;
  const uint32_t word = kColumnTableZ32[by & 1u][bx];
  return ((page << 11) | (z_block << 6) | (column << 4) | word) & (kVramWords - 1u);
}

// fbp: base em páginas (unidade de 2048 palavras). fbw: largura em unidades de 64 px.
constexpr uint32_t addr_ct32(uint32_t fbp, uint32_t fbw, uint32_t x, uint32_t y) {
  const uint32_t page = fbp + (y >> 5) * fbw + (x >> 6);
  const uint32_t block = kBlockTable32[(y >> 3) & 3u][(x >> 3) & 7u];
  const uint32_t word = kColumnTable32[y & 7u][x & 7u];
  return ((page << 11) | (block << 6) | word) & (kVramWords - 1u);
}

class Vram {
 public:
  Vram() : w_(kVramWords, 0u) {}
  uint32_t* data() { return w_.data(); }
  const uint32_t* data() const { return w_.data(); }

  void clear(uint32_t v = 0) { w_.assign(kVramWords, v); }
  uint32_t z32_get(uint32_t zbp, uint32_t zbw, uint32_t x, uint32_t y) const {
    return w_[addr_zt32(zbp, zbw, x, y)];
  }
  void z32_put(uint32_t zbp, uint32_t zbw, uint32_t x, uint32_t y, uint32_t z) {
    w_[addr_zt32(zbp, zbw, x, y)] = z;
  }

 private:
  std::vector<uint32_t> w_;
};

}  // namespace ur::gs
