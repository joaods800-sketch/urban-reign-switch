// src/gs/swizzle.hpp
// Endereçamento da memória local do GS por FÓRMULA de bits (sem tabelas copiadas), para
// PSMCT32/CT24/CT16/CT16S/T8/T4/T8H/T4HL/T4HH e Z32/Z24/Z16/Z16S.
// Validado contra a referência do PCSX2 por CRC de mapeamento: ver tests/test_swizzle.cpp.
// BP = unidade de 64 palavras (bloco), como em TEX0.TBP0 / TEX0.CBP / BITBLTBUF.SBP/DBP.
// (FRAME.FBP, ZBUF.ZBP e DISPFB.FBP são em páginas de 2048 palavras: passe fbp*32.)
// BW = unidade de 64 pixels (TEX0.TBW, FRAME.FBW, BITBLTBUF.SBW/DBW).
#pragma once
#include <cstdint>

#include "gs/vram.hpp"

namespace ur::gs::sw {

constexpr uint32_t b(uint32_t v, int n) { return (v >> n) & 1u; }

// ordem dos blocos dentro da página
constexpr uint32_t blk32(uint32_t bx, uint32_t by) { return b(bx, 0) | b(by, 0) << 1 | b(bx, 1) << 2 | b(by, 1) << 3 | b(bx, 2) << 4; }  // CT32 e T8
constexpr uint32_t blk16(uint32_t bx, uint32_t by) { return b(by, 0) | b(bx, 0) << 1 | b(by, 1) << 2 | b(bx, 1) << 3 | b(by, 2) << 4; }  // CT16 e T4
constexpr uint32_t blk16s(uint32_t bx, uint32_t by) { return b(by, 0) | b(bx, 0) << 1 | b(by, 2) << 2 | b(by, 1) << 3 | b(bx, 1) << 4; }  // CT16S

// ordem dos elementos dentro do bloco
constexpr uint32_t col32(uint32_t x, uint32_t r) { return b(x, 0) | b(r, 0) << 1 | (b(x, 1) | b(x, 2) << 1) << 2 | (r >> 1) << 4; }
constexpr uint32_t col16(uint32_t x, uint32_t r) {
  return b(x, 3) | b(x, 0) << 1 | b(r, 0) << 2 | b(x, 1) << 3 | b(x, 2) << 4 | b(r, 1) << 5 | b(r, 2) << 6;
}
constexpr uint32_t col8(uint32_t x, uint32_t r) {
  uint32_t c = b(x, 3) << 1 | b(x, 0) << 2 | b(x, 1) << 4 | b(x, 2) << 5;
  c |= b(r, 0) << 3 | b(r, 1);
  c ^= (b(r, 1) ^ b(r, 2)) << 5;
  return c | b(r, 2) << 6 | b(r, 3) << 7;
}
constexpr uint32_t col4(uint32_t x, uint32_t r) {
  uint32_t c = b(x, 3) << 1 | b(x, 4) << 2 | b(x, 0) << 3 | b(x, 1) << 5 | b(x, 2) << 6;
  c |= b(r, 0) << 4 | b(r, 1);
  c ^= (b(r, 1) ^ b(r, 2)) << 6;
  return c | b(r, 2) << 7 | b(r, 3) << 8;
}

// offset em elementos (u32 / u16 / u8 / nibble) relativo ao BP. zx = 0x18 para buffers Z.
constexpr uint32_t off_ct32(uint32_t bw, uint32_t x, uint32_t y, uint32_t zx = 0) {
  return ((y >> 5) * bw + (x >> 6)) * 2048u + (blk32((x >> 3) & 7u, (y >> 3) & 3u) ^ zx) * 64u + col32(x & 7u, y & 7u);
}
constexpr uint32_t off_ct16(uint32_t bw, uint32_t x, uint32_t y, bool s = false, uint32_t zx = 0) {
  const uint32_t blk = s ? blk16s((x >> 4) & 3u, (y >> 3) & 7u) : blk16((x >> 4) & 3u, (y >> 3) & 7u);
  return ((y >> 6) * bw + (x >> 6)) * 4096u + (blk ^ zx) * 128u + col16(x & 15u, y & 7u);
}
constexpr uint32_t off_t8(uint32_t bw, uint32_t x, uint32_t y) {
  return ((y >> 6) * (bw >> 1) + (x >> 7)) * 8192u + blk32((x >> 4) & 7u, (y >> 4) & 3u) * 256u + col8(x & 15u, y & 15u);
}
constexpr uint32_t off_t4(uint32_t bw, uint32_t x, uint32_t y) {
  return ((y >> 7) * (bw >> 1) + (x >> 7)) * 16384u + blk16((x >> 5) & 3u, (y >> 4) & 7u) * 512u + col4(x & 31u, y & 15u);
}

// índices absolutos (com wrap em 4 MiB)
constexpr uint32_t ct32_word(uint32_t bp, uint32_t bw, uint32_t x, uint32_t y, uint32_t zx = 0) {
  return (bp * 64u + off_ct32(bw, x, y, zx)) & (kVramWords - 1u);
}
constexpr uint32_t ct16_half(uint32_t bp, uint32_t bw, uint32_t x, uint32_t y, bool s = false, uint32_t zx = 0) {
  return (bp * 128u + off_ct16(bw, x, y, s, zx)) & ((kVramWords << 1) - 1u);
}
constexpr uint32_t t8_byte(uint32_t bp, uint32_t bw, uint32_t x, uint32_t y) {
  return (bp * 256u + off_t8(bw, x, y)) & ((kVramWords << 2) - 1u);
}
constexpr uint32_t t4_nibble(uint32_t bp, uint32_t bw, uint32_t x, uint32_t y) {
  return (bp * 512u + off_t4(bw, x, y)) & ((kVramWords << 3) - 1u);
}

// acesso a sub-palavras (little-endian, como o GS)
inline uint32_t rd16(const uint32_t* m, uint32_t i) { return (m[i >> 1] >> ((i & 1u) * 16u)) & 0xFFFFu; }
inline void wr16(uint32_t* m, uint32_t i, uint32_t v) {
  const uint32_t s = (i & 1u) * 16u;
  m[i >> 1] = (m[i >> 1] & ~(0xFFFFu << s)) | ((v & 0xFFFFu) << s);
}
inline uint32_t rd8(const uint32_t* m, uint32_t i) { return (m[i >> 2] >> ((i & 3u) * 8u)) & 0xFFu; }
inline void wr8(uint32_t* m, uint32_t i, uint32_t v) {
  const uint32_t s = (i & 3u) * 8u;
  m[i >> 2] = (m[i >> 2] & ~(0xFFu << s)) | ((v & 0xFFu) << s);
}
inline uint32_t rd4(const uint32_t* m, uint32_t i) { return (m[i >> 3] >> ((i & 7u) * 4u)) & 0xFu; }
inline void wr4(uint32_t* m, uint32_t i, uint32_t v) {
  const uint32_t s = (i & 7u) * 4u;
  m[i >> 3] = (m[i >> 3] & ~(0xFu << s)) | ((v & 0xFu) << s);
}

enum Psm : uint32_t {
  PSMCT32 = 0x00, PSMCT24 = 0x01, PSMCT16 = 0x02, PSMCT16S = 0x0A,
  PSMT8 = 0x13, PSMT4 = 0x14, PSMT8H = 0x1B, PSMT4HL = 0x24, PSMT4HH = 0x2C,
  PSMZ32 = 0x30, PSMZ24 = 0x31, PSMZ16 = 0x32, PSMZ16S = 0x3A,
};

constexpr bool psm_known(uint32_t p) {
  switch (p) {
    case PSMCT32: case PSMCT24: case PSMCT16: case PSMCT16S: case PSMT8: case PSMT4:
    case PSMT8H: case PSMT4HL: case PSMT4HH: case PSMZ32: case PSMZ24: case PSMZ16: case PSMZ16S:
      return true;
    default:
      return false;
  }
}

// bits por pixel no fluxo IMAGE (host<->local)
constexpr uint32_t psm_stream_bpp(uint32_t p) {
  switch (p) {
    case PSMCT32: case PSMZ32: return 32;
    case PSMCT24: case PSMZ24: return 24;
    case PSMCT16: case PSMCT16S: case PSMZ16: case PSMZ16S: return 16;
    case PSMT8: case PSMT8H: return 8;
    default: return 4;
  }
}

inline uint32_t read_px(const uint32_t* m, uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y) {
  switch (psm) {
    case PSMCT32: return m[ct32_word(bp, bw, x, y)];
    case PSMCT24: return m[ct32_word(bp, bw, x, y)] & 0xFFFFFFu;
    case PSMCT16: return rd16(m, ct16_half(bp, bw, x, y));
    case PSMCT16S: return rd16(m, ct16_half(bp, bw, x, y, true));
    case PSMT8: return rd8(m, t8_byte(bp, bw, x, y));
    case PSMT4: return rd4(m, t4_nibble(bp, bw, x, y));
    case PSMT8H: return m[ct32_word(bp, bw, x, y)] >> 24;
    case PSMT4HL: return (m[ct32_word(bp, bw, x, y)] >> 24) & 0xFu;
    case PSMT4HH: return (m[ct32_word(bp, bw, x, y)] >> 28) & 0xFu;
    case PSMZ32: return m[ct32_word(bp, bw, x, y, 0x18)];
    case PSMZ24: return m[ct32_word(bp, bw, x, y, 0x18)] & 0xFFFFFFu;
    case PSMZ16: return rd16(m, ct16_half(bp, bw, x, y, false, 0x18));
    case PSMZ16S: return rd16(m, ct16_half(bp, bw, x, y, true, 0x18));
    default: return 0;
  }
}

inline void write_px(uint32_t* m, uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y, uint32_t v) {
  switch (psm) {
    case PSMCT32: m[ct32_word(bp, bw, x, y)] = v; break;
    case PSMCT24: { uint32_t& w = m[ct32_word(bp, bw, x, y)]; w = (w & 0xFF000000u) | (v & 0xFFFFFFu); break; }
    case PSMCT16: wr16(m, ct16_half(bp, bw, x, y), v); break;
    case PSMCT16S: wr16(m, ct16_half(bp, bw, x, y, true), v); break;
    case PSMT8: wr8(m, t8_byte(bp, bw, x, y), v); break;
    case PSMT4: wr4(m, t4_nibble(bp, bw, x, y), v); break;
    case PSMT8H: { uint32_t& w = m[ct32_word(bp, bw, x, y)]; w = (w & 0x00FFFFFFu) | ((v & 0xFFu) << 24); break; }
    case PSMT4HL: { uint32_t& w = m[ct32_word(bp, bw, x, y)]; w = (w & 0xF0FFFFFFu) | ((v & 0xFu) << 24); break; }
    case PSMT4HH: { uint32_t& w = m[ct32_word(bp, bw, x, y)]; w = (w & 0x0FFFFFFFu) | ((v & 0xFu) << 28); break; }
    case PSMZ32: m[ct32_word(bp, bw, x, y, 0x18)] = v; break;
    case PSMZ24: { uint32_t& w = m[ct32_word(bp, bw, x, y, 0x18)]; w = (w & 0xFF000000u) | (v & 0xFFFFFFu); break; }
    case PSMZ16: wr16(m, ct16_half(bp, bw, x, y, false, 0x18), v); break;
    case PSMZ16S: wr16(m, ct16_half(bp, bw, x, y, true, 0x18), v); break;
    default: break;
  }
}

}  // namespace ur::gs::sw
