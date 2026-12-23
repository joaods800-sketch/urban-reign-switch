// src/gs/alpha.hpp
// GS ALPHA blending: ((A - B) * C) / 128 + D.
// RGB is blended; the destination alpha byte is replaced by source alpha.
// This first slice deliberately excludes PABE, alpha test, FBA and COLCLAMP=0.
#pragma once
#include <algorithm>
#include <cstdint>

namespace ur::gs {

enum class AlphaColorSel : uint8_t { Source = 0, Destination = 1, Zero = 2 };
enum class AlphaFactorSel : uint8_t { SourceAlpha = 0, DestinationAlpha = 1, Fix = 2 };

struct AlphaEquation {
  AlphaColorSel a;
  AlphaColorSel b;
  AlphaFactorSel c;
  AlphaColorSel d;
  uint8_t fix;
};

constexpr bool valid_alpha_equation(uint64_t reg) {
  return (reg & 3u) <= 2u && ((reg >> 2) & 3u) <= 2u &&
         ((reg >> 4) & 3u) <= 2u && ((reg >> 6) & 3u) <= 2u;
}

constexpr AlphaEquation decode_alpha(uint64_t reg) {
  return AlphaEquation{
      static_cast<AlphaColorSel>(reg & 3u),
      static_cast<AlphaColorSel>((reg >> 2) & 3u),
      static_cast<AlphaFactorSel>((reg >> 4) & 3u),
      static_cast<AlphaColorSel>((reg >> 6) & 3u),
      static_cast<uint8_t>((reg >> 32) & 0xFFu)};
}

constexpr uint8_t alpha_color(AlphaColorSel s, uint8_t src, uint8_t dst) {
  switch (s) {
    case AlphaColorSel::Source: return src;
    case AlphaColorSel::Destination: return dst;
    default: return 0;
  }
}

constexpr uint8_t alpha_factor(AlphaFactorSel s, uint8_t src_a, uint8_t dst_a, uint8_t fix) {
  switch (s) {
    case AlphaFactorSel::SourceAlpha: return src_a;
    case AlphaFactorSel::DestinationAlpha: return dst_a;
    case AlphaFactorSel::Fix: return fix;
    default: return 0;
  }
}

// Input/output word: A<<24 | B<<16 | G<<8 | R.
// Alpha byte follows the GS source alpha; ALPHA equation applies to RGB.
inline uint32_t gs_alpha_blend(uint32_t src, uint32_t dst, uint64_t alpha_reg) {
  const AlphaEquation e = decode_alpha(alpha_reg);
  const uint8_t sr = static_cast<uint8_t>(src);
  const uint8_t sg = static_cast<uint8_t>(src >> 8);
  const uint8_t sb = static_cast<uint8_t>(src >> 16);
  const uint8_t sa = static_cast<uint8_t>(src >> 24);
  const uint8_t dr = static_cast<uint8_t>(dst);
  const uint8_t dg = static_cast<uint8_t>(dst >> 8);
  const uint8_t db = static_cast<uint8_t>(dst >> 16);
  const uint8_t da = static_cast<uint8_t>(dst >> 24);

  const auto channel = [&](uint8_t s, uint8_t d) -> uint8_t {
    const int32_t av = alpha_color(e.a, s, d);
    const int32_t bv = alpha_color(e.b, s, d);
    const int32_t cv = alpha_factor(e.c, sa, da, e.fix);
    const int32_t dv = alpha_color(e.d, s, d);
    const int32_t product = (av - bv) * cv;
    // GS fixed-point shift is arithmetic: negative products round toward -infinity.
    const int32_t scaled = product >= 0 ? product / 128 : -((-product + 127) / 128);
    const int32_t value = scaled + dv;
    return static_cast<uint8_t>(std::clamp(value, 0, 255));
  };

  return (static_cast<uint32_t>(sa) << 24) |
         (static_cast<uint32_t>(channel(sb, db)) << 16) |
         (static_cast<uint32_t>(channel(sg, dg)) << 8) |
         static_cast<uint32_t>(channel(sr, dr));
}

template <class Sink>
struct GsAlphaSink {
  Sink& target;
  bool enabled;
  uint64_t alpha_reg;

  uint32_t get(int x, int y) const { return target.get(x, y); }
  void put(int x, int y, uint32_t src) {
    target.put(x, y, enabled ? gs_alpha_blend(src, target.get(x, y), alpha_reg) : src);
  }

  // Preserve interpolated Z when alpha is layered over a depth-tested sink.
  void put(int x, int y, uint32_t src, uint32_t z) {
    target.put(x, y, enabled ? gs_alpha_blend(src, target.get(x, y), alpha_reg) : src, z);
  }
};

}  // namespace ur::gs
