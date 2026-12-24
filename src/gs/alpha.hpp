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

// --- rt12c: premul clamp + classe de blend ---------------------
// O shader do sink escreve out0.rgb = Src*(base+k*C/128)/255 e
// out1.a = C/128 num RT UNORM: se o hardware clampa a saida do
// fragmento em [0,1] ANTES do blend, coeficiente Src fora de
// [0,1] so sai errado quando o termo dst tem sinal oposto
// (premul<0 com beta>0, ou premul>1 com beta<0: o clamp
// intermediario nao e absorvido pelo clamp final do GS). Nos
// demais casos o clamp final absorve (premul>1/beta>=0 -> 255,
// premul<0/beta<=0 -> 0) e a equacao e segura.
// Coeficientes: alfa(C)=cs.base+cs.k*c, beta(C)=cd.base+cd.k*c,
// c=C/128, base em {0,1}, k em {-1,0,1}: sinais constantes em
// c em (0,1) e em (1,2), representantes c=1/2 e c=3/2 bastam.
// Faixa de C: FIX e valor exato; As varia 0..255. Dominio
// C>128 com fator dst dual-source (Src1Alpha/InvSrc1Alpha:
// cd=(0,+-1) ou (1,-1)) NAO entra aqui: e o dominio da sonda
// de bringup estagio5 (rt11/rt12c, prova clamp de out0 E de
// out1.a no hardware; sonda reprovada = recusa dual C>128
// contada no sink, nunca desenho silencioso). Fora desse
// dominio, premul nocivo = recusa contada (classificador +
// plano), replay CPU bit-identico.
namespace alpha_detail {
struct Coef { int base; int k; };
constexpr Coef coef_of(AlphaColorSel a, AlphaColorSel b,
                       AlphaColorSel d, AlphaColorSel which) {
  Coef c{0, 0};
  if (a == which) c.k += 1;
  if (b == which) c.k -= 1;
  if (d == which) c.base += 1;
  return c;
}
constexpr bool coef_is(Coef c, int base, int k) {
  return c.base == base && c.k == k;
}
// beta tem forma de fator dual-source (depende de out1.a).
constexpr bool beta_dual(Coef cd) {
  return coef_is(cd, 0, 1) || coef_is(cd, 0, -1) ||
         coef_is(cd, 1, -1);
}
constexpr bool premul_harmful_at(Coef cs, Coef cd, double c) {
  const double premul = cs.base + cs.k * c;
  const double beta = cd.base + cd.k * c;
  return (premul < 0.0 && beta > 0.0) ||
         (premul > 1.0 && beta < 0.0);
}
}  // namespace alpha_detail

constexpr bool gs_alpha_identity(uint64_t reg) {
  return valid_alpha_equation(reg) &&
         (reg & 3u) == ((reg >> 2) & 3u) && ((reg >> 6) & 3u) == 0u;
}
// C>128 possivel E fator dst dual-source: dominio da sonda.
constexpr bool gs_alpha_dual_c128(uint64_t reg) {
  if (!valid_alpha_equation(reg)) return false;
  const AlphaEquation e = decode_alpha(reg);
  if (e.c == AlphaFactorSel::DestinationAlpha) return false;
  const alpha_detail::Coef cd = alpha_detail::coef_of(
      e.a, e.b, e.d, AlphaColorSel::Destination);
  if (!alpha_detail::beta_dual(cd)) return false;
  return e.c == AlphaFactorSel::SourceAlpha || e.fix > 128u;
}
constexpr bool gs_alpha_premul_unsafe(uint64_t reg) {
  if (!valid_alpha_equation(reg)) return false;  // outra recusa
  const AlphaEquation e = decode_alpha(reg);
  if (e.c == AlphaFactorSel::DestinationAlpha)
    return false;  // sem Ad no shader: recusa BlendEquation
  const alpha_detail::Coef cs = alpha_detail::coef_of(
      e.a, e.b, e.d, AlphaColorSel::Source);
  const alpha_detail::Coef cd = alpha_detail::coef_of(
      e.a, e.b, e.d, AlphaColorSel::Destination);
  if (e.c == AlphaFactorSel::Fix) {
    if (e.fix > 128u && alpha_detail::beta_dual(cd))
      return false;  // dominio da sonda dual C>128
    return alpha_detail::premul_harmful_at(cs, cd, e.fix / 128.0);
  }
  // C=As: (0,128] sempre; (128,255] so fora do dominio dual.
  if (alpha_detail::premul_harmful_at(cs, cd, 0.5)) return true;
  if (!alpha_detail::beta_dual(cd) &&
      alpha_detail::premul_harmful_at(cs, cd, 1.5))
    return true;
  return false;
}
// Classe p/ state_key (rt12c): recusa dual C>128 nao arrasta
// prim sem/identidade nem outro blend real no mesmo batch.
// 0 = sem ABE/identidade, 1 = dual C>128 (sonda), 2 = outro
// real. frame_psm CT24 (0x01): C=DstAlpha vira FIX128 exato
// (dst alfa CPU=0x80), nao e dual C>128.
constexpr int gs_alpha_blend_class(bool abe, uint64_t reg,
                                   uint32_t frame_psm) {
  if (!abe || gs_alpha_identity(reg)) return 0;
  if (!valid_alpha_equation(reg)) return 2;
  const AlphaEquation e = decode_alpha(reg);
  if (e.c == AlphaFactorSel::DestinationAlpha && frame_psm == 0x01u)
    return 2;  // FIX128: fator dual, mas C nunca passa de 128
  return gs_alpha_dual_c128(reg) ? 1 : 2;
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
