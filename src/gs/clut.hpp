// src/gs/clut.hpp
// CLUT CSM1 com cache de 512 entradas (carregado por TEX0.CLD), TEXA e fetch de texel por PSM.
// Suportado: CLUT CT32 (8 e 4 bits) e CT16 de 4 bits. CLUT CT16 de 8 bits e CSM2 retornam false
// (o chamador deve sinalizar, nunca adivinhar).
#pragma once
#include <cstdint>

#include "gs/swizzle.hpp"

namespace ur::gs {

struct Texa {
  uint8_t ta0 = 0, ta1 = 0x80;
  bool aem = false;
  static Texa decode(uint64_t v) {
    Texa t;
    t.ta0 = static_cast<uint8_t>(v & 0xFF);
    t.aem = ((v >> 15) & 1) != 0;
    t.ta1 = static_cast<uint8_t>((v >> 32) & 0xFF);
    return t;
  }
};

// PSMCT16 -> 0xAABBGGRR. Os 5 bits vão para o topo do byte (<<3), sem replicar bits; alfa via TEXA.
constexpr uint32_t expand16(uint32_t c, const Texa& t) {
  const uint32_t a = (c & 0x8000u) ? t.ta1 : ((!t.aem || c != 0) ? t.ta0 : 0u);
  return (a << 24) | ((c & 0x7C00u) << 9) | ((c & 0x03E0u) << 6) | ((c & 0x001Fu) << 3);
}
constexpr uint32_t expand24(uint32_t c, const Texa& t) {
  const uint32_t rgb = c & 0xFFFFFFu;
  return (((!t.aem || rgb != 0) ? t.ta0 : 0u) << 24) | rgb;
}

struct Clut {
  uint32_t e[512] = {};  // 0xAABBGGRR
  bool csm2 = false;
};

// posição (x,y) da entrada i de uma CLUT CT32 de 256 entradas, imagem CT32 com bw=1 em CBP
constexpr uint32_t clut32_i8_off(uint32_t i) {
  return sw::off_ct32(1, (i & 7u) | ((i >> 1) & 8u), ((i >> 3) & 1u) | ((i >> 4) & 0xEu));
}

// Carrega a CLUT do bloco CBP no cache. Retorna false se o formato ainda não é suportado.
// changed (opcional): alguma entrada difere do buffer atual --
// chamador nao precisa memcpy+memcmp de 2KB por load (138/present).
inline bool clut_load_csm1(Clut& c, const uint32_t* m, uint32_t cbp, uint32_t cpsm, uint32_t csa, bool is8bit,
                           const Texa& texa, bool* changed = nullptr) {
  auto put = [&](uint32_t i, uint32_t v) {
    if (changed && c.e[i] != v) *changed = true;
    c.e[i] = v;
  };
  if (cpsm == 0) {  // CT32
    if (is8bit) {
      // LUT de offsets 1x (formula swizzle por entrada x138 loads)
      struct Offs { uint16_t o[256]; Offs(){ for(uint32_t i=0;i<256;++i) o[i]=uint16_t(clut32_i8_off(i)); } };
      static const Offs offs;
      for (uint32_t g = csa & 15u; g < 16; ++g)
        for (uint32_t j = 0; j < 16; ++j) {
          const uint32_t i = g * 16 + j;
          put(i, m[(cbp * 64u + offs.o[i]) & (kVramWords - 1u)]);
        }
    } else {
      for (uint32_t j = 0; j < 16; ++j)
        put((csa & 15u) * 16 + j, m[(cbp * 64u + sw::off_ct32(1, j & 7u, j >> 3)) & (kVramWords - 1u)]);
    }
    return true;
  }
  if ((cpsm == sw::PSMCT16 || cpsm == sw::PSMCT16S) && !is8bit) {
    for (uint32_t j = 0; j < 16; ++j)
      put(((csa & 31u) * 16 + j) & 511u, expand16(sw::rd16(m, (cbp * 128u + sw::col16(j, 0)) & ((kVramWords << 1) - 1u)), texa));
    return true;
  }
  return false;
}

// Texel RGBA (0xAABBGGRR) de uma textura. tbp0 em BLOCOS (como no registrador TEX0).
inline uint32_t texel_rgba(const uint32_t* m, uint32_t psm, uint32_t tbp0, uint32_t tbw, uint32_t u, uint32_t v,
                           const Clut& clut, uint32_t csa, uint32_t cpsm, const Texa& texa) {
  const uint32_t csa_eff = (cpsm == 0) ? (csa & 15u) : (csa & 31u);
  switch (psm) {
    case sw::PSMCT32: return m[sw::ct32_word(tbp0, tbw, u, v)];
    case sw::PSMCT24: return expand24(m[sw::ct32_word(tbp0, tbw, u, v)], texa);
    case sw::PSMCT16: return expand16(sw::read_px(m, psm, tbp0, tbw, u, v), texa);
    case sw::PSMCT16S: return expand16(sw::read_px(m, psm, tbp0, tbw, u, v), texa);
    case sw::PSMT8:
    case sw::PSMT8H: return clut.e[sw::read_px(m, psm, tbp0, tbw, u, v) & 255u];
    case sw::PSMT4:
    case sw::PSMT4HL:
    case sw::PSMT4HH: return clut.e[(csa_eff * 16u + sw::read_px(m, psm, tbp0, tbw, u, v)) & 511u];
    default: return 0;
  }
}

}  // namespace ur::gs
