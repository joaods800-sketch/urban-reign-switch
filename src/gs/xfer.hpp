// src/gs/xfer.hpp
// Transferências de imagem para QUALQUER PSM suportado, sobre a VRAM única.
// HOST->LOCAL: fluxo IMAGE (bytes em ordem raster, sub-palavra LSB primeiro).
// LOCAL->LOCAL: copia pixel a pixel (mesmo PSM nos dois lados).
// BP em blocos de 64 palavras (SBP/DBP do BITBLTBUF já são assim). BW em 64 px.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "gs/band_pool.hpp"
#include "gs/swizzle.hpp"

namespace ur::gs {

struct XferRect {
  uint32_t bp = 0, bw = 1, x = 0, y = 0, w = 0, h = 0, psm = sw::PSMCT32;
};

namespace detail {
// MODE: 1 CT32, 2 CT24, 3 CT16, 4 CT16S, 5 T8, 6 T4, 7 Z32, 8 Z24,
// 9 Z16, 10 Z16S, 11 T8H, 12 T4HL, 13 T4HH. (Z = mesmo layout do CT
// com bloco xor 0x18, via LUT própria; H = sub-campo da palavra CT32.)
template<int MODE> constexpr uint32_t mode_bpp() {
  return (MODE == 1 || MODE == 7) ? 32u
       : (MODE == 2 || MODE == 8) ? 24u
       : (MODE == 3 || MODE == 4 || MODE == 9 || MODE == 10) ? 16u
       : (MODE == 5 || MODE == 11) ? 8u : 4u;
}
// família de endereçamento: 0 palavra CT32, 1 metade CT16, 2 byte T8,
// 3 nibble T4. Página: 64/64/128/128 px de largura, stride em elementos
// 2048/4096/8192/16384, índice mascarado em (kVramWords<<fam)-1.
template<int MODE> constexpr int mode_fam() {
  return (MODE == 3 || MODE == 4 || MODE == 9 || MODE == 10) ? 1
       : (MODE == 5) ? 2 : (MODE == 6) ? 3 : 0;
}

// LUT de offset dentro da página por linha (x dentro da página).
struct XferLuts {
  uint16_t ct[32 * 64], ctz[32 * 64];
  uint16_t c16[64 * 64], c16s[64 * 64], c16z[64 * 64], c16sz[64 * 64];
  uint16_t t8[64 * 128], t4[128 * 128];
  XferLuts() {
    for (int yy = 0; yy < 32; ++yy)
      for (int xx = 0; xx < 64; ++xx) {
        ct[yy * 64 + xx] = uint16_t(sw::off_ct32(1, xx, yy));
        ctz[yy * 64 + xx] = uint16_t(sw::off_ct32(1, xx, yy, 0x18));
      }
    for (int yy = 0; yy < 64; ++yy)
      for (int xx = 0; xx < 64; ++xx) {
        c16[yy * 64 + xx] = uint16_t(sw::off_ct16(1, xx, yy));
        c16s[yy * 64 + xx] = uint16_t(sw::off_ct16(1, xx, yy, true));
        c16z[yy * 64 + xx] = uint16_t(sw::off_ct16(1, xx, yy, false, 0x18));
        c16sz[yy * 64 + xx] = uint16_t(sw::off_ct16(1, xx, yy, true, 0x18));
      }
    for (int yy = 0; yy < 64; ++yy)
      for (int xx = 0; xx < 128; ++xx) t8[yy * 128 + xx] = uint16_t(sw::off_t8(2, xx, yy));
    for (int yy = 0; yy < 128; ++yy)
      for (int xx = 0; xx < 128; ++xx) t4[yy * 128 + xx] = uint16_t(sw::off_t4(2, xx, yy));
  }
};
inline const XferLuts& xfer_luts() {
  static const XferLuts lut;
  return lut;
}

// Base da linha y (antes da coluna de página) + linha da LUT. O índice
// do elemento é (base + (x>>shift)*stride + lrow[x&(pw-1)]) & mask,
// idêntico às fórmulas de swizzle.hpp (wrap VRAM incluído).
struct RowAddr {
  uint32_t base;
  const uint16_t* lrow;
};
template<int MODE>
inline RowAddr row_addr(const XferRect& d, uint32_t y, const XferLuts& lut) {
  if constexpr (mode_fam<MODE>() == 0) {
    const uint16_t* l = (MODE == 7 || MODE == 8) ? lut.ctz : lut.ct;
    return {d.bp * 64u + (y >> 5) * d.bw * 2048u, l + (y & 31u) * 64u};
  } else if constexpr (mode_fam<MODE>() == 1) {
    const uint16_t* l = MODE == 3 ? lut.c16 : MODE == 4 ? lut.c16s : MODE == 9 ? lut.c16z : lut.c16sz;
    return {d.bp * 128u + (y >> 6) * d.bw * 4096u, l + (y & 63u) * 64u};
  } else if constexpr (mode_fam<MODE>() == 2) {
    return {d.bp * 256u + (y >> 6) * (d.bw >> 1) * 8192u, lut.t8 + (y & 63u) * 128u};
  } else {
    return {d.bp * 512u + (y >> 7) * (d.bw >> 1) * 16384u, lut.t4 + (y & 127u) * 128u};
  }
}

// Escrita/leitura do pixel no índice de elemento já mascarado,
// semântica idêntica a sw::write_px/read_px (RMW preserva o resto).
template<int MODE>
inline void store_px(uint32_t* m, uint32_t idx, uint32_t v) {
  if constexpr (MODE == 1 || MODE == 7) {
    m[idx] = v;
  } else if constexpr (MODE == 2 || MODE == 8) {
    m[idx] = (m[idx] & 0xFF000000u) | (v & 0xFFFFFFu);
  } else if constexpr (MODE == 11) {
    m[idx] = (m[idx] & 0x00FFFFFFu) | ((v & 0xFFu) << 24);
  } else if constexpr (MODE == 12) {
    m[idx] = (m[idx] & 0xF0FFFFFFu) | ((v & 0xFu) << 24);
  } else if constexpr (MODE == 13) {
    m[idx] = (m[idx] & 0x0FFFFFFFu) | ((v & 0xFu) << 28);
  } else if constexpr (mode_fam<MODE>() == 1) {
    const uint32_t sh = (idx & 1u) * 16u;
    m[idx >> 1] = (m[idx >> 1] & ~(0xFFFFu << sh)) | ((v & 0xFFFFu) << sh);
  } else if constexpr (MODE == 5) {
    const uint32_t sh = (idx & 3u) * 8u;
    m[idx >> 2] = (m[idx >> 2] & ~(0xFFu << sh)) | ((v & 0xFFu) << sh);
  } else {
    const uint32_t sh = (idx & 7u) * 4u;
    m[idx >> 3] = (m[idx >> 3] & ~(0xFu << sh)) | ((v & 0xFu) << sh);
  }
}
template<int MODE>
inline uint32_t load_px(const uint32_t* m, uint32_t idx) {
  if constexpr (MODE == 1 || MODE == 7) return m[idx];
  else if constexpr (MODE == 2 || MODE == 8) return m[idx] & 0xFFFFFFu;
  else if constexpr (MODE == 11) return m[idx] >> 24;
  else if constexpr (MODE == 12) return (m[idx] >> 24) & 0xFu;
  else if constexpr (MODE == 13) return (m[idx] >> 28) & 0xFu;
  else if constexpr (mode_fam<MODE>() == 1) return (m[idx >> 1] >> ((idx & 1u) * 16u)) & 0xFFFFu;
  else if constexpr (MODE == 5) return (m[idx >> 2] >> ((idx & 3u) * 8u)) & 0xFFu;
  else return (m[idx >> 3] >> ((idx & 7u) * 4u)) & 0xFu;
}

// f é um functor com template<int MODE> operator()() (C++17, sem
// lambda templada).
template<typename F>
inline void dispatch_mode(uint32_t psm, F& f) {
  switch (psm) {
    case sw::PSMCT32: f.template operator()<1>(); break;
    case sw::PSMCT24: f.template operator()<2>(); break;
    case sw::PSMCT16: f.template operator()<3>(); break;
    case sw::PSMCT16S: f.template operator()<4>(); break;
    case sw::PSMT8: f.template operator()<5>(); break;
    case sw::PSMT4: f.template operator()<6>(); break;
    case sw::PSMZ32: f.template operator()<7>(); break;
    case sw::PSMZ24: f.template operator()<8>(); break;
    case sw::PSMZ16: f.template operator()<9>(); break;
    case sw::PSMZ16S: f.template operator()<10>(); break;
    case sw::PSMT8H: f.template operator()<11>(); break;
    case sw::PSMT4HL: f.template operator()<12>(); break;
    case sw::PSMT4HH: f.template operator()<13>(); break;
    default: break;
  }
}
}  // namespace detail

class HostToLocal {
 public:
  // Upload grande em bandas de linhas (fila 8/8): timg ~5ms/present
  // serial no log w4j9, ~583k px/present. So familia palavra (idx
  // distinto por pixel, sem RMW de sub-palavra entre linhas), bw
  // cobrindo a largura e sem wrap VRAM: linhas disjuntas provadas.
  void set_bands(BandPool* b) { bands_ = b; }
  uint64_t banded_px() const { return banded_px_; }
  void reset_banded() { banded_px_ = 0; }
  // false se o PSM não é suportado (o chamador deve sinalizar unsupported)
  bool begin(uint32_t* vram, const XferRect& dst) {
    if (!sw::psm_known(dst.psm)) return false;
    m_ = vram;
    d_ = dst;
    cx_ = 0;
    cy_ = 0;
    left_ = uint64_t(dst.w) * dst.h;
    bpp_ = sw::psm_stream_bpp(dst.psm);
    acc_ = 0;
    acc_bits_ = 0;
    lut_ = &detail::xfer_luts();  // fora do loop: magic-static guard por pixel custava
    return true;
  }
  bool active() const { return left_ > 0; }
  uint64_t remaining() const { return left_; }

  void push_byte(uint8_t v) {
    if (left_ == 0) return;
    if (bpp_ == 4) {
      putd(v & 0xFu);
      if (left_) putd(v >> 4);
      return;
    }
    acc_ |= uint32_t(v) << acc_bits_;
    acc_bits_ += 8;
    if (acc_bits_ >= bpp_) {
      putd(acc_);
      acc_ = 0;
      acc_bits_ = 0;
    }
  }
  template<int MODE>
  void push_qw(uint64_t lo, uint64_t hi) {
    if (bpp_ == 32) {
      put<MODE>(uint32_t(lo));
      if (left_) put<MODE>(uint32_t(lo >> 32));
      if (left_) put<MODE>(uint32_t(hi));
      if (left_) put<MODE>(uint32_t(hi >> 32));
    } else if (bpp_ == 16) {
      for (int i = 0; i < 4 && left_; ++i) put<MODE>(uint32_t(lo >> (16 * i)) & 0xFFFFu);
      for (int i = 0; i < 4 && left_; ++i) put<MODE>(uint32_t(hi >> (16 * i)) & 0xFFFFu);
    } else if (bpp_ == 8) {
      for (int i = 0; i < 8 && left_; ++i) put<MODE>(uint32_t(lo >> (8 * i)) & 0xFFu);
      for (int i = 0; i < 8 && left_; ++i) put<MODE>(uint32_t(hi >> (8 * i)) & 0xFFu);
    } else if (bpp_ == 4) {
      for (int i = 0; i < 16 && left_; ++i) put<MODE>(uint32_t(lo >> (4 * i)) & 0xFu);
      for (int i = 0; i < 16 && left_; ++i) put<MODE>(uint32_t(hi >> (4 * i)) & 0xFu);
    }
  }
  void push_qword(uint64_t lo, uint64_t hi) {
    // Fast path por bpp+PSM (22/12): byte a byte + switch/pixel eram
    // custo alto x 171k qwords/present no combate.
    if (acc_bits_ == 0 && left_ && bpp_ != 24) {
      PushQwFn fn{this, lo, hi};
      detail::dispatch_mode(d_.psm, fn);
      return;
    }
    for (int i = 0; i < 8; ++i) push_byte(static_cast<uint8_t>(lo >> (8 * i)));
    for (int i = 0; i < 8; ++i) push_byte(static_cast<uint8_t>(hi >> (8 * i)));
  }
  // Bulk IMAGE em bloco por linha (todos os PSM): base de página +
  // linha da LUT pré-computadas por linha, fonte avançando direto, sem
  // cx/cy/left nem switch por pixel. Bit-idêntico a push_qword em
  // sequência, incl. CT24/Z24 24bpp (stream de 3B/px cruzando qwords,
  // resto de 1-2B guardado no acc p/ o próximo span), RMW sub-palavra,
  // wrap VRAM, offset x/y, span parcial no meio da linha e excesso
  // além do retângulo (ignorado, como no push_byte).
  void push_span(const uint64_t* qw, size_t nqw) {
    span_impl<true>(reinterpret_cast<const uint8_t*>(qw), nqw * 16);
  }
  // Idem, mas a fonte são bytes possivelmente desalinhados (payload da
  // fila GS): loads via memcpy, sem cópia intermediária. nqw em qwords.
  void push_span_bytes(const uint8_t* bytes, size_t nqw) {
    span_impl<false>(bytes, nqw * 16);
  }
  void cancel() { left_ = 0; }

 private:
  // Functors p/ detail::dispatch_mode (classe local não pode ter
  // member template em C++17).
  struct PushQwFn {
    HostToLocal* self; uint64_t lo, hi;
    template<int MODE> void operator()() const { self->push_qw<MODE>(lo, hi); }
  };
  struct PutFn {
    HostToLocal* self; uint32_t v;
    template<int MODE> void operator()() const { self->put<MODE>(v); }
  };
  template<bool ALIGNED>
  struct SpanFn {
    HostToLocal* self; const uint8_t* src; size_t nbytes;
    template<int MODE> void operator()() const { self->span_mode<MODE, ALIGNED>(src, nbytes); }
  };

  template<bool ALIGNED>
  void span_impl(const uint8_t* src, size_t nbytes) {
    if (!left_ || nbytes == 0) return;
    if (acc_bits_ != 0 && bpp_ != 24) {
      // Pixel parcial pendente fora do 24bpp (só via push_byte solto):
      // caminho antigo, byte a byte. No 24bpp o span_mode absorve o acc.
      for (size_t i = 0; i + 16 <= nbytes && left_; i += 16) {
        uint64_t lo, hi;
        std::memcpy(&lo, src + i, 8);
        std::memcpy(&hi, src + i + 8, 8);
        push_qword(lo, hi);
      }
      return;
    }
    SpanFn<ALIGNED> fn{this, src, nbytes};
    detail::dispatch_mode(d_.psm, fn);
  }

  template<int MODE, bool ALIGNED>
  static inline uint32_t load_src(const uint8_t* src, size_t pos) {
    constexpr uint32_t BPP = detail::mode_bpp<MODE>();
    if constexpr (BPP == 32) {
      if constexpr (ALIGNED) return reinterpret_cast<const uint32_t*>(src)[pos];
      uint32_t v; std::memcpy(&v, src + 4 * pos, 4); return v;
    } else if constexpr (BPP == 24) {
      const uint8_t* p = src + 3 * pos;
      return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16;
    } else if constexpr (BPP == 16) {
      if constexpr (ALIGNED) return reinterpret_cast<const uint16_t*>(src)[pos];
      uint16_t v; std::memcpy(&v, src + 2 * pos, 2); return v;
    } else if constexpr (BPP == 8) {
      return src[pos];
    } else {
      return (src[pos >> 1] >> ((pos & 1u) * 4u)) & 0xFu;
    }
  }

  template<int MODE, bool ALIGNED>
  void span_mode(const uint8_t* src, size_t nbytes) {
    constexpr uint32_t BPP = detail::mode_bpp<MODE>();
    constexpr int FAM = detail::mode_fam<MODE>();
    constexpr uint32_t PW = FAM < 2 ? 64u : 128u;          // px por página
    constexpr uint32_t PSTRIDE = 2048u << FAM;             // elementos por página
    constexpr uint32_t MASK = (kVramWords << FAM) - 1u;
    if constexpr (BPP == 24) {
      if (acc_bits_ != 0) {  // completa o pixel pendente do span anterior
        const uint32_t need = 3u - acc_bits_ / 8u;
        if (nbytes < need) {
          for (size_t i = 0; i < nbytes; ++i) acc_ |= uint32_t(src[i]) << (acc_bits_ + 8u * uint32_t(i));
          acc_bits_ += 8u * uint32_t(nbytes);
          return;
        }
        uint32_t v = acc_;
        for (uint32_t i = 0; i < need; ++i) v |= uint32_t(src[i]) << (acc_bits_ + 8u * i);
        acc_ = 0;
        acc_bits_ = 0;
        src += need;
        nbytes -= need;
        put<MODE>(v);
        if (!left_) return;  // resto do span é excesso: ignorado
      }
    }
    const size_t avail = BPP == 24 ? nbytes / 3 : nbytes * 8 / BPP;
    const size_t total = std::min<uint64_t>(avail, left_);
    // Resto de 1-2B do 24bpp só vira acc se o stream continua (se o
    // retângulo acabou, os bytes restantes são excesso ignorado).
    const bool keep_tail = BPP == 24 && total == avail && left_ > total;
    size_t pos = 0, rem = total;
    const detail::XferLuts& lut = *lut_;
    // Bandas de linhas inteiras a partir de cx==0; resto (<1 linha ou
    // span parcial) segue no loop serial abaixo com pos/cy avancados.
    if constexpr (FAM == 0) {
      if (bands_ && cx_ == 0 && d_.w >= 64 && total >= 16384) {
        const uint32_t rows = uint32_t(total / d_.w);
        const uint64_t end_word =
            uint64_t(d_.bp) * 64u +
            uint64_t((d_.y + cy_ + rows - 1) >> 5) * d_.bw * 2048u +
            uint64_t((d_.x + d_.w - 1) >> 6) * 2048u + 2048u;
        if (rows >= 6 && uint64_t(d_.bw) * 64u >= uint64_t(d_.x) + d_.w &&
            end_word <= kVramWords) {
          BandCtx ctx{this, src, cy_, rows, int(std::min<uint32_t>(6, rows))};
          bands_->run(ctx.nbands, &band_tramp<MODE, ALIGNED>, &ctx);
          pos = size_t(rows) * d_.w;
          cy_ += rows;
          left_ -= pos;
          rem = total - pos;
          banded_px_ += pos;
        }
      }
    }
    while (rem > 0) {
      const uint32_t y = d_.y + cy_;
      const size_t take = std::min<size_t>(d_.w - cx_, rem);
      const detail::RowAddr ra = detail::row_addr<MODE>(d_, y, lut);
      uint32_t x = d_.x + cx_;
      size_t row_rem = take;
      while (row_rem > 0) {
        const uint32_t xoff = x & (PW - 1u);
        const size_t seg = std::min<size_t>(PW - xoff, row_rem);
        const uint32_t seg_base = ra.base + (x / PW) * PSTRIDE;
        for (size_t k = 0; k < seg; ++k, ++pos) {
          const uint32_t idx = (seg_base + ra.lrow[xoff + k]) & MASK;
          detail::store_px<MODE>(m_, idx, load_src<MODE, ALIGNED>(src, pos));
        }
        x += uint32_t(seg);
        row_rem -= seg;
      }
      cx_ += uint32_t(take);
      if (cx_ >= d_.w) { cx_ = 0; ++cy_; }
      left_ -= take;
      rem -= take;
    }
    if (keep_tail) {
      const uint8_t* tail = src + total * 3;
      const size_t tn = nbytes - total * 3;  // 0..2
      acc_ = 0;
      for (size_t i = 0; i < tn; ++i) acc_ |= uint32_t(tail[i]) << (8u * uint32_t(i));
      acc_bits_ = 8u * uint32_t(tn);
    }
  }

  struct BandCtx {
    HostToLocal* self;
    const uint8_t* src;
    uint32_t row0, rows;
    int nbands;
  };
  template<int MODE, bool ALIGNED>
  static void band_tramp(void* c, int band) {
    BandCtx& ctx = *static_cast<BandCtx*>(c);
    HostToLocal& h = *ctx.self;
    const uint32_t r0 = ctx.rows * uint32_t(band) / uint32_t(ctx.nbands);
    const uint32_t r1 = ctx.rows * uint32_t(band + 1) / uint32_t(ctx.nbands);
    const detail::XferLuts& lut = *h.lut_;
    for (uint32_t r = r0; r < r1; ++r) {
      const detail::RowAddr ra =
          detail::row_addr<MODE>(h.d_, h.d_.y + ctx.row0 + r, lut);
      size_t pos = size_t(r) * h.d_.w;
      uint32_t x = h.d_.x, row_rem = h.d_.w;
      while (row_rem > 0) {
        const uint32_t xoff = x & 63u;
        const uint32_t seg = std::min(64u - xoff, row_rem);
        const uint32_t seg_base = ra.base + (x >> 6) * 2048u;
        for (uint32_t k = 0; k < seg; ++k, ++pos)
          detail::store_px<MODE>(h.m_, seg_base + ra.lrow[xoff + k],
                                 load_src<MODE, ALIGNED>(ctx.src, pos));
        x += seg;
        row_rem -= seg;
      }
    }
  }

  template<int MODE>
  void put(uint32_t v) {
    constexpr int FAM = detail::mode_fam<MODE>();
    constexpr uint32_t PW = FAM < 2 ? 64u : 128u;
    const uint32_t x = d_.x + cx_, y = d_.y + cy_;
    const detail::RowAddr ra = detail::row_addr<MODE>(d_, y, *lut_);
    const uint32_t idx = (ra.base + (x / PW) * (2048u << FAM) + ra.lrow[x & (PW - 1u)]) &
                         ((kVramWords << FAM) - 1u);
    detail::store_px<MODE>(m_, idx, v);
    if (++cx_ >= d_.w) { cx_ = 0; ++cy_; }
    --left_;
  }
  void putd(uint32_t v) {
    PutFn fn{this, v};
    detail::dispatch_mode(d_.psm, fn);
  }
  uint32_t* m_ = nullptr;
  XferRect d_{};
  uint32_t cx_ = 0, cy_ = 0, bpp_ = 32, acc_ = 0, acc_bits_ = 0;
  const detail::XferLuts* lut_ = nullptr;
  BandPool* bands_ = nullptr;
  uint64_t left_ = 0, banded_px_ = 0;
};

// LOCAL->LOCAL (UL->LR). Mesmo PSM nos dois lados; false caso contrário (o chamador
// sinaliza unsupported). Semântica de snapshot (lê tudo, depois escreve), como antes.
namespace detail {
template<int MODE>
inline void l2l_mode(uint32_t* m, const XferRect& src, const XferRect& dst) {
  constexpr int FAM = mode_fam<MODE>();
  constexpr uint32_t PW = FAM < 2 ? 64u : 128u;
  constexpr uint32_t PSTRIDE = 2048u << FAM;
  constexpr uint32_t MASK = (kVramWords << FAM) - 1u;
  const XferLuts& lut = xfer_luts();
  std::vector<uint32_t> tmp(size_t(dst.w) * dst.h);
  for (uint32_t j = 0; j < dst.h; ++j) {
    const RowAddr ra = row_addr<MODE>(src, src.y + j, lut);
    uint32_t x = src.x, done = 0;
    while (done < dst.w) {
      const uint32_t xoff = x & (PW - 1u);
      const uint32_t seg = std::min(PW - xoff, dst.w - done);
      const uint32_t seg_base = ra.base + (x / PW) * PSTRIDE;
      for (uint32_t k = 0; k < seg; ++k)
        tmp[size_t(j) * dst.w + done + k] =
            load_px<MODE>(m, (seg_base + ra.lrow[xoff + k]) & MASK);
      x += seg;
      done += seg;
    }
  }
  for (uint32_t j = 0; j < dst.h; ++j) {
    const RowAddr ra = row_addr<MODE>(dst, dst.y + j, lut);
    uint32_t x = dst.x, done = 0;
    while (done < dst.w) {
      const uint32_t xoff = x & (PW - 1u);
      const uint32_t seg = std::min(PW - xoff, dst.w - done);
      const uint32_t seg_base = ra.base + (x / PW) * PSTRIDE;
      for (uint32_t k = 0; k < seg; ++k)
        store_px<MODE>(m, (seg_base + ra.lrow[xoff + k]) & MASK,
                       tmp[size_t(j) * dst.w + done + k]);
      x += seg;
      done += seg;
    }
  }
}
struct L2lFn {
  uint32_t* m; const XferRect *src, *dst;
  template<int MODE> void operator()() const { l2l_mode<MODE>(m, *src, *dst); }
};
}  // namespace detail

inline bool local_to_local(uint32_t* m, const XferRect& src, const XferRect& dst) {
  if (!sw::psm_known(src.psm) || src.psm != dst.psm) return false;
  if (dst.w == 0 || dst.h == 0) return true;
  // Retângulo idêntico (src.w/h não entram na cópia): ler e reescrever
  // os mesmos valores nos mesmos endereços é no-op bit a bit.
  if (src.bp == dst.bp && src.bw == dst.bw && src.x == dst.x && src.y == dst.y)
    return true;
  // Palavra cheia (CT32/Z32) cobrindo páginas inteiras com o mesmo
  // layout dos dois lados: o offset de cada pixel dentro do bloco é o
  // mesmo em src e dst, então é cópia contígua de palavras; memmove
  // tem a mesma semântica de snapshot em overlap. Sem wrap nos blocos.
  if ((src.psm == sw::PSMCT32 || src.psm == sw::PSMZ32) && src.bw == dst.bw &&
      src.bw != 0 && src.x == 0 && dst.x == 0 && dst.w == src.bw * 64u &&
      (src.y & 31u) == 0 && (dst.y & 31u) == 0 && (dst.h & 31u) == 0) {
    const uint64_t len = uint64_t(dst.h >> 5) * src.bw * 2048u;
    const uint64_t sb = uint64_t(src.bp) * 64u + uint64_t(src.y >> 5) * src.bw * 2048u;
    const uint64_t db = uint64_t(dst.bp) * 64u + uint64_t(dst.y >> 5) * dst.bw * 2048u;
    if (sb + len <= kVramWords && db + len <= kVramWords) {
      std::memmove(m + db, m + sb, size_t(len) * 4u);
      return true;
    }
  }
  detail::L2lFn fn{m, &src, &dst};
  detail::dispatch_mode(dst.psm, fn);
  return true;
}

}  // namespace ur::gs
