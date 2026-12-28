// src/gs/tfx.hpp
// TEX0.TFX (MODULATE/DECAL/HIGHLIGHT/HIGHLIGHT2) + identidade de
// TFX. Extraido de gs_core.hpp (23/12, tiers GPU): o sink-modelo
// host precisa da MESMA formula exata do core p/ a prova pixel a
// pixel; uma copia divergiria em silencio.
#pragma once
#include <algorithm>
#include <cstdint>
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif
#include "gs/raster.hpp"

namespace ur::gs {

// MODULATE 4 canais SIMD (p95 23/12: tri IIP pal_raw dominante,
// shaded 305-490k/present, tfx=0 em 100% do bbox no log 3vng; era
// 4x clamp+mult+min escalar/px). min(255,(t*vc)>>7) por canal,
// bit-identico (produto <=65025 cabe u16; >>7 e min em lane u16).
// vc ja clampado 0..255 empacotado. Fallback escalar identico.
inline uint32_t modulate_rgba(uint32_t texel, uint32_t vc) {
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
  const uint16x8_t t = vmovl_u8(vcreate_u8(texel));
  const uint16x8_t v = vmovl_u8(vcreate_u8(vc));
  const uint16x8_t p = vminq_u16(vshrq_n_u16(vmulq_u16(t, v), 7),
                                  vdupq_n_u16(255));
  return vget_lane_u32(vreinterpret_u32_u8(vmovn_u16(p)), 0);
#elif defined(__SSE2__)
  const __m128i t = _mm_unpacklo_epi8(_mm_cvtsi32_si128(int(texel)),
                                      _mm_setzero_si128());
  const __m128i v = _mm_unpacklo_epi8(_mm_cvtsi32_si128(int(vc)),
                                      _mm_setzero_si128());
  __m128i p = _mm_srli_epi16(_mm_mullo_epi16(t, v), 7);
  p = _mm_min_epi16(p, _mm_set1_epi16(255));
  return uint32_t(_mm_cvtsi128_si32(_mm_packus_epi16(p, p)));
#else
  const uint32_t r = std::min(255u, ((texel & 0xFFu) * (vc & 0xFFu)) >> 7);
  const uint32_t g = std::min(255u, (((texel >> 8) & 0xFFu) * ((vc >> 8) & 0xFFu)) >> 7);
  const uint32_t b = std::min(255u, (((texel >> 16) & 0xFFu) * ((vc >> 16) & 0xFFu)) >> 7);
  const uint32_t a = std::min(255u, (((texel >> 24) & 0xFFu) * ((vc >> 24) & 0xFFu)) >> 7);
  return r | (g << 8) | (b << 16) | (a << 24);
#endif
}

// TEX0.TFX (GS): 0=MODULATE, 1=DECAL, 2=HIGHLIGHT, 3=HIGHLIGHT2.
// Codigo non-strict tratava tfx==0 como DECAL e tfx!=0 como modulate (invertido).
// TCC=0: textura sem alfa -> alfa do vertice (modulate/decal).
inline uint32_t apply_tfx(uint32_t texel, Rgba8 vc, uint8_t tfx, bool tcc) {
  const uint32_t tr=texel&0xFFu, tg=(texel>>8)&0xFFu, tb=(texel>>16)&0xFFu, ta=(texel>>24)&0xFFu;
  uint32_t r,g,b,a;
  switch (tfx) {
    case 1:  // DECAL
      r=tr; g=tg; b=tb; a=tcc?ta:vc.a; break;
    case 2:  // HIGHLIGHT
      r=std::min(255u,(tr*vc.a>>7)+vc.r); g=std::min(255u,(tg*vc.a>>7)+vc.g);
      b=std::min(255u,(tb*vc.a>>7)+vc.b); a=tcc?std::min(255u,ta+vc.a):vc.a; break;
    case 3:  // HIGHLIGHT2
      r=std::min(255u,(tr*vc.a>>7)+vc.r); g=std::min(255u,(tg*vc.a>>7)+vc.g);
      b=std::min(255u,(tb*vc.a>>7)+vc.b); a=tcc?ta:vc.a; break;
    default: { // MODULATE (SIMD 4 canais, bit-identico)
      const uint32_t m = modulate_rgba(texel, pack(vc));
      return tcc ? m : ((m & 0x00FFFFFFu) | (uint32_t(vc.a) << 24));
    }
  }
  return r|(g<<8)|(b<<16)|(a<<24);
}

// TFX identidade (meta <=33ms): copia fullscreen usa vc=128 (neutro
// PS2) em MODULATE -> (tr*128)>>7==tr exato; DECAL idem. Evita
// apply_tfx (switch+3 mult+clamp) por pixel no sprite dominante.
// a_force>=0: alfa forcado (tcc=0); -1: alfa do texel.
struct TfxId { bool id; int a_force; };
inline TfxId tfx_identity(uint8_t tfx, bool tcc, Rgba8 vc) {
  if (tfx == 1) return {true, tcc ? -1 : int(vc.a)};
  if (tfx == 0 && vc.r == 128 && vc.g == 128 && vc.b == 128) {
    if (!tcc) return {true, int(vc.a)};
    if (vc.a == 128) return {true, -1};
  }
  return {false, -1};
}
inline uint32_t apply_tfx_id(uint32_t texel, TfxId t) {
  return t.a_force >= 0 ? (texel & 0x00FFFFFFu) | (uint32_t(t.a_force) << 24) : texel;
}

}  // namespace ur::gs
