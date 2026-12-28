// src/gs/pixel_pipe.hpp
#pragma once
#include <algorithm>
#include <cstdint>
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#elif defined(__SSE4_1__)
#include <smmintrin.h>
#endif

#include "gs/alpha.hpp"
#include "gs/alpha_test.hpp"
#include "gs/depth.hpp"

namespace ur::gs {

// Blend com COLCLAMP e PABE. Alfa de saída = As (o hardware escreve As no FB).
inline uint32_t gs_alpha_blend_eq(uint32_t, uint32_t, const AlphaEquation&, bool, bool);
inline uint32_t gs_alpha_blend_cc(uint32_t src, uint32_t dst, uint64_t alpha_reg, bool colclamp, bool pabe) {
  return gs_alpha_blend_eq(src, dst, decode_alpha(alpha_reg), colclamp, pabe);
}
inline uint32_t gs_alpha_blend_eq(uint32_t src, uint32_t dst, const AlphaEquation& e, bool colclamp, bool pabe) {
  const uint8_t sa = static_cast<uint8_t>(src >> 24), da = static_cast<uint8_t>(dst >> 24);
  if (pabe && !(sa & 0x80u)) return (uint32_t(sa) << 24) | (src & 0xFFFFFFu);
  // Opt 21/12/2026 (meta Eden >=10fps): combate usa ALPHA=0xa (A=B=Zero,
  // D=Src) = identidade; 800k blend px/present pagavam divisao a toa.
  if (e.a == e.b) {
    if (e.d == AlphaColorSel::Source) return src;
    if (e.d == AlphaColorSel::Destination)
      return (uint32_t(sa) << 24) | (dst & 0xFFFFFFu);
    return uint32_t(sa) << 24;
  }
  // Blend SIMD (p95 23/12: tri_blend 102-214k/present combate +
  // sprite blend; SWAR 64-bit abaixo segue fallback). Lanes s32:
  // v=((A-B)*cv>>7)+D aritmetico (floor), clamp ou &0xFF, alfa=sa.
  // Bit-identico a formula por canal (test_blend_swar cobre eqs).
#if defined(__ARM_NEON) || defined(__ARM_NEON__) || defined(__SSE4_1__)
  {
    const uint32_t cv = e.c == AlphaFactorSel::SourceAlpha ? sa
                      : e.c == AlphaFactorSel::DestinationAlpha ? da : e.fix;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
    const int32x4_t S = vreinterpretq_s32_u32(
        vmovl_u16(vget_low_u16(vmovl_u8(vcreate_u8(src)))));
    const int32x4_t D = vreinterpretq_s32_u32(
        vmovl_u16(vget_low_u16(vmovl_u8(vcreate_u8(dst)))));
    const int32x4_t Z = vdupq_n_s32(0);
    const int32x4_t A = e.a == AlphaColorSel::Source ? S
                      : e.a == AlphaColorSel::Destination ? D : Z;
    const int32x4_t B = e.b == AlphaColorSel::Source ? S
                      : e.b == AlphaColorSel::Destination ? D : Z;
    const int32x4_t Dd = e.d == AlphaColorSel::Source ? S
                       : e.d == AlphaColorSel::Destination ? D : Z;
    int32x4_t v = vaddq_s32(
        vshrq_n_s32(vmulq_s32(vsubq_s32(A, B), vdupq_n_s32(int32_t(cv))), 7),
        Dd);
    if (colclamp)
      v = vminq_s32(vmaxq_s32(v, Z), vdupq_n_s32(255));
    else
      v = vandq_s32(v, vdupq_n_s32(0xFF));
    const uint32_t out = vget_lane_u32(
        vreinterpret_u32_u8(vmovn_u16(vcombine_u16(
            vmovn_u32(vreinterpretq_u32_s32(v)), vdup_n_u16(0)))), 0);
    return (uint32_t(sa) << 24) | (out & 0xFFFFFFu);
#else
    const __m128i S = _mm_unpacklo_epi16(
        _mm_unpacklo_epi8(_mm_cvtsi32_si128(int(src)), _mm_setzero_si128()),
        _mm_setzero_si128());
    const __m128i D = _mm_unpacklo_epi16(
        _mm_unpacklo_epi8(_mm_cvtsi32_si128(int(dst)), _mm_setzero_si128()),
        _mm_setzero_si128());
    const __m128i Z = _mm_setzero_si128();
    const __m128i A = e.a == AlphaColorSel::Source ? S
                    : e.a == AlphaColorSel::Destination ? D : Z;
    const __m128i B = e.b == AlphaColorSel::Source ? S
                    : e.b == AlphaColorSel::Destination ? D : Z;
    const __m128i Dd = e.d == AlphaColorSel::Source ? S
                     : e.d == AlphaColorSel::Destination ? D : Z;
    __m128i v = _mm_add_epi32(
        _mm_srai_epi32(_mm_mullo_epi32(_mm_sub_epi32(A, B),
                                       _mm_set1_epi32(int(cv))), 7),
        Dd);
    if (colclamp) {
      v = _mm_max_epi32(v, Z);
      // min s32 sem SSE4.1: v>255 ? 255 : v via cmp+and/or
      const __m128i gt = _mm_cmpgt_epi32(v, _mm_set1_epi32(255));
      v = _mm_or_si128(_mm_and_si128(gt, _mm_set1_epi32(255)),
                       _mm_andnot_si128(gt, v));
    } else {
      v = _mm_and_si128(v, _mm_set1_epi32(0xFF));
    }
    const __m128i pk = _mm_packus_epi16(_mm_packs_epi32(v, v),
                                        _mm_packs_epi32(v, v));
    return (uint32_t(sa) << 24) |
           (uint32_t(_mm_cvtsi128_si32(pk)) & 0xFFFFFFu);
#endif
  }
#endif
  // SWAR 3 canais em lanes de 21 bits (meta <=33ms; GS-FINE
  // combate blend 143k/present): era 3x (3 switches de cor +
  // switch de fator + mult + clamp) por pixel. Bit-identico a
  // formula por canal ((A-B)*C>>7 floor)+D com clamp/&0xFF:
  // diff+256 em [1,511] (sem borrow entre lanes), *cv<=130305
  // (<2^17, sem overlap), >>7 mascarado desfaz o bias exato
  // (256*cv/128=2*cv), u=v+512 em [2,1784]; clamp por guard bit
  // (bit20 apos subtrair 767/512 broadcast) sem borrow cruzado;
  // sem colclamp, u&0xFF == v&0xFF (512 mod 256 = 0).
  const uint32_t cv = e.c == AlphaFactorSel::SourceAlpha ? sa
                    : e.c == AlphaFactorSel::DestinationAlpha ? da : e.fix;
  const auto exp3 = [](uint32_t x) -> uint64_t {
    return uint64_t(x & 0xFFu) | (uint64_t(x & 0xFF00u) << 13) |
           (uint64_t(x & 0xFF0000u) << 26);
  };
  const uint64_t S = exp3(src), D = exp3(dst);
  const uint64_t A = e.a == AlphaColorSel::Source ? S
                   : e.a == AlphaColorSel::Destination ? D : 0;
  const uint64_t B = e.b == AlphaColorSel::Source ? S
                   : e.b == AlphaColorSel::Destination ? D : 0;
  const uint64_t Dd = e.d == AlphaColorSel::Source ? S
                    : e.d == AlphaColorSel::Destination ? D : 0;
  constexpr uint64_t LANE = 1ull | (1ull << 21) | (1ull << 42);
  const uint64_t diff = A + 256ull * LANE - B;
  const uint64_t scaled = (diff * cv >> 7) & (0x3FFull * LANE);
  const uint64_t u = scaled + 512ull * LANE - 2ull * cv * LANE + Dd;
  uint64_t cl;
  if (!colclamp) {
    cl = u & (0xFFull * LANE);
  } else {
    constexpr uint64_t GUARD = (1ull << 20) | (1ull << 41) | (1ull << 62);
    const uint64_t ug = u | GUARD;
    const uint64_t m_hi = (((ug - 767ull * LANE) & GUARD) >> 20) * 0xFFull;
    const uint64_t m_lo = (((ug - 512ull * LANE) & GUARD) >> 20) * 0xFFull;
    const uint64_t val = (ug - 512ull * LANE) & (0x7FFull * LANE);
    cl = (val & m_lo & ~m_hi) | ((0xFFull * LANE) & m_hi);
  }
  return (uint32_t(sa) << 24) | uint32_t(cl & 0xFFu) |
         (uint32_t((cl >> 21) & 0xFFu) << 8) |
         (uint32_t((cl >> 42) & 0xFFu) << 16);
}

// ColorSink: get(x,y)/put(x,y,rgba). DepthStore: get(x,y)/put(x,y,z).
struct PipeCounters {
  uint64_t writes=0, writes_rgb_nz=0, atest_reject=0, z_reject=0, fbmsk_px=0, blend_px=0, fast_writes=0, fast_rgb_nz=0;
  uint64_t zero_skip=0, copy140_skip=0;
  uint64_t rt72_copy140_exec=0;  // copia p/ 140 executada (sem direct provado)
  uint64_t wr_fbp[4]={}; // 0,140,210,outro
};
template <class ColorSink, class DepthStore>
struct GsPixelPipe {
  ColorSink& color;
  DepthStore& depth;
  AlphaTestConfig atest{};
  bool abe = false;               // PRIM.ABE
  uint64_t alpha_reg = 0;
  bool pabe = false;              // PABE
  bool colclamp = true;           // COLCLAMP
  bool ztest = false;             // ZTE
  bool zwrite = false;            // !ZMSK
  DepthFunc zfunc = DepthFunc::Gequal;
  uint32_t fbmsk = 0;             // FRAME.FBMSK
  uint32_t zmax = 0xFFFFFFFFu;
  PipeCounters* cnt=nullptr; uint32_t cnt_fbp=0;
  AlphaEquation eq_{}; bool eq_ready_ = false;    // 0xFFFFFF p/ Z24, 0xFFFF p/ Z16

  uint32_t get(int x, int y) const { return color.get(x, y); }
  void put(int x, int y, uint32_t rgba) { run(x, y, rgba, 0, false); }
  void put(int x, int y, uint32_t rgba, uint32_t z) { run(x, y, rgba, z, true); }

  bool z_passes(uint32_t in, uint32_t st) const {
    switch (zfunc) {
      case DepthFunc::Never: return false;
      case DepthFunc::Always: return true;
      case DepthFunc::Gequal: return in >= st;
      case DepthFunc::Greater: return in > st;
    }
    return false;
  }

  void run(int x, int y, uint32_t rgba, uint32_t z, bool has_z) {
    bool wr_fb = true, wr_z = true, rgb_only = false;
    const uint8_t alpha = static_cast<uint8_t>(rgba >> 24);
    if (atest.enabled && !alpha_test_passes(atest.func, alpha, atest.ref)) {
      if(cnt) ++cnt->atest_reject;
      switch (atest.fail_action) {
        case AlphaFailAction::Keep: return;
        case AlphaFailAction::FbOnly: wr_z = false; break;
        case AlphaFailAction::ZbOnly: wr_fb = false; break;
        case AlphaFailAction::RgbOnly: wr_z = false; rgb_only = true; break;
      }
    }
    const bool use_z = has_z && (ztest || zwrite);
    const uint32_t zold = use_z ? depth.get(x, y) : 0;
    if (use_z && ztest && !z_passes(z & zmax, zold & zmax)) { if(cnt) ++cnt->z_reject; return; }
    if (wr_fb) {
      if(cnt) ++cnt->writes;  // diag por pixel removido (opt fps); writes basta
      const uint32_t keep = fbmsk | (rgb_only ? 0xFF000000u : 0u);
      // 20/12/2026: sem blend e sem mascara, readback do destino e
      // desperdicio puro (swizzle por pixel) — semantica identica.
      if (!abe && keep == 0) {
        color.put(x, y, rgba);
      } else {
        const uint32_t dst = color.get(x, y);
        if (abe && !eq_ready_) { eq_ = decode_alpha(alpha_reg); eq_ready_ = true; }
        const uint32_t out = abe ? gs_alpha_blend_eq(rgba, dst, eq_, colclamp, pabe) : rgba;
        color.put(x, y, (out & ~keep) | (dst & keep));
      }
    }
    if (use_z && wr_z && zwrite) depth.put(x, y, (zold & ~zmax) | (z & zmax));
  }
};

}  // namespace ur::gs
