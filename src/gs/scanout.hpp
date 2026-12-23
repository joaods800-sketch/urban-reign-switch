// E10C scanout: DISPFB base, FBW stride, DBX/DBY, DISPLAY extent and PSM.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <array>
#include "gs/vram.hpp"
#include "gs/swizzle.hpp"
#include "gs/clut.hpp"

namespace ur::gs {

struct DisplayExtent {
  uint32_t width=0, height=0, magh=1, magv=1;
};

// DISPLAY.DW/DH are inclusive extents in magnified units.
inline DisplayExtent decode_display_extent(uint64_t display, uint32_t fallback_w, uint32_t fallback_h) {
  if (!display) return {std::max(1u,fallback_w),std::max(1u,fallback_h),1u,1u};
  const uint32_t dw=uint32_t((display>>32)&0xFFFu);
  const uint32_t dh=uint32_t((display>>44)&0x7FFu);
  const uint32_t magh=uint32_t((display>>23)&0xFu)+1u;
  const uint32_t magv=uint32_t((display>>27)&3u)+1u;
  return {std::max(1u,(dw+1u)/magh),std::max(1u,(dh+1u)/magv),magh,magv};
}

inline constexpr bool scanout_psm_supported(uint32_t psm) {
  return psm==sw::PSMCT32 || psm==sw::PSMCT24 || psm==sw::PSMCT16 || psm==sw::PSMCT16S;
}

// FBW=0 is not a usable physical stride. FBP=0, in contrast, is a valid
// address and must never trigger fallback by itself.
inline constexpr bool scanout_requires_ct32_fallback(uint32_t raw_fbw,uint32_t psm) {
  return raw_fbw==0u || !scanout_psm_supported(psm);
}

struct DispFb {
  uint32_t dbp=0;       // paginas de 2048 palavras
  uint32_t dbw=1;       // unidades de 64 pixels, stride físico
  int w=0, h=0;
  uint32_t psm=sw::PSMCT32;
  uint32_t dbx=0, dby=0;
};

struct ScanoutResolution {
  DispFb source{};
  bool reused_last_valid=false;
  bool forced_ct32=false;
  bool used_preferred=false;
};

// DISPFB may be transiently absent in an intermediate/stale VSync snapshot.
// Keep the last *valid* source rather than alternating to a fabricated CT32
// source at FBP=0. FBP=0 remains a valid source when FBW/PSM are valid.
class ScanoutLatch {
 public:
  void reset() { have_valid_=false; last_={}; }
  ScanoutResolution resolve(const DispFb& candidate, uint32_t raw_fbw,
                            bool preferred_valid=false, const DispFb& preferred={}) {
    if (raw_fbw!=0u && scanout_psm_supported(candidate.psm)) {
      last_=candidate; have_valid_=true;
      return {candidate,false,false,false};
    }
    if (have_valid_) return {last_,true,false,false};
    if (preferred_valid && preferred.dbw!=0u && scanout_psm_supported(preferred.psm)) {
      last_=preferred; have_valid_=true;
      return {preferred,true,false,true};
    }
    DispFb fallback=candidate;
    fallback.dbw=std::max(1u,fallback.dbw);
    fallback.psm=sw::PSMCT32;
    fallback.dbx=0; fallback.dby=0;
    return {fallback,false,true,false};
  }
 private:
  bool have_valid_=false;
  DispFb last_{};
};

inline uint32_t scanout_pixel(const Vram& v,const DispFb& d,uint32_t x,uint32_t y) {
  const uint32_t bp=d.dbp*32u; // DISPFB.FBP é página; swizzle recebe BP de 64 palavras.
  const uint32_t p=sw::read_px(v.data(),d.psm,bp,std::max(1u,d.dbw),d.dbx+x,d.dby+y);
  switch(d.psm) {
    case sw::PSMCT32: return p;
    case sw::PSMCT24: return 0xFF000000u|(p&0xFFFFFFu);
    case sw::PSMCT16: case sw::PSMCT16S: return expand16(p,Texa{0,0x80,false});
    default: return 0xFF000000u;
  }
}

// Width is bounded by the actual framebuffer stride after DBX. This prevents
// scanout from interpreting the next physical row/page as extra visible pixels.
inline uint32_t scanout_max_width(const DispFb& d) {
  const uint32_t pitch=std::max(1u,d.dbw)*64u;
  return d.dbx < pitch ? pitch-d.dbx : 0u;
}

// CT16S hot path: hoist row/page work and use compact lookup tables for the
// GS block and column permutations. This is still the same E9 swizzle formula.
inline void scanout_ct16s_rows(const Vram& v,const DispFb& d,uint32_t* dst,size_t stride,uint32_t y0,uint32_t y1) {
  constexpr uint32_t kHalfMask=(kVramWords<<1)-1u;
  static constexpr uint8_t block[8][4] = {
    {0,2,16,18}, {1,3,17,19}, {8,10,24,26}, {9,11,25,27},
    {4,6,20,22}, {5,7,21,23}, {12,14,28,30}, {13,15,29,31}
  };
  static constexpr uint8_t col[8][16] = {
    {0,2,8,10,16,18,24,26,1,3,9,11,17,19,25,27},
    {4,6,12,14,20,22,28,30,5,7,13,15,21,23,29,31},
    {32,34,40,42,48,50,56,58,33,35,41,43,49,51,57,59},
    {36,38,44,46,52,54,60,62,37,39,45,47,53,55,61,63},
    {64,66,72,74,80,82,88,90,65,67,73,75,81,83,89,91},
    {68,70,76,78,84,86,92,94,69,71,77,79,85,87,93,95},
    {96,98,104,106,112,114,120,122,97,99,105,107,113,115,121,123},
    {100,102,108,110,116,118,124,126,101,103,109,111,117,119,125,127}
  };
  const uint32_t* mem=v.data();
  const uint32_t bp=d.dbp*32u;
  const uint32_t bw=std::max(1u,d.dbw);
  const uint32_t width=std::min<uint32_t>(uint32_t(d.w),scanout_max_width(d));
  for (uint32_t y=y0;y<y1;++y) {
    const uint32_t yy=d.dby+y;
    const uint32_t row_page=(bp*128u+(yy>>6)*bw*4096u)&kHalfMask;
    const uint32_t by=(yy>>3)&7u;
    const uint32_t ry=yy&7u;
    uint32_t* out=dst+size_t(y)*stride;
    for (uint32_t x=0;x<width;++x) {
      const uint32_t xx=d.dbx+x;
      const uint32_t half=(row_page+(xx>>6)*4096u+uint32_t(block[by][(xx>>4)&3u])*128u+col[ry][xx&15u])&kHalfMask;
      const uint32_t c=(mem[half>>1]>>((half&1u)*16u))&0xFFFFu;
      const uint32_t r=(c&0x001Fu)<<3;
      const uint32_t g=(c&0x03E0u)<<6;
      const uint32_t b=(c&0x7C00u)<<9;
      out[x]=0xFF000000u|b|g|r;
    }
    for (uint32_t x=width;x<uint32_t(d.w);++x) out[x]=0xFF000000u;
  }
}

// Diagnostico por buffer (GS-NZ-BUF): separa "nada escrito", "escrito preto
// com alfa" e "RGB presente" no buffer candidato, lendo o alfa CRU guardado
// na VRAM (CT32/CT24: byte alto da palavra, que o scanout CT24 mascara;
// CT16/CT16S: bit 15). max_rgb = maior canal RGB (0..255) encontrado.
struct ScanoutBufferStats {
  uint32_t nz_rgb = 0;    // pixels com algum canal RGB != 0
  uint32_t nz_alpha = 0;  // pixels com alfa cru != 0
  uint32_t max_rgb = 0;   // maior canal RGB (0..255)
};

inline ScanoutBufferStats scanout_buffer_stats(const Vram& v, const DispFb& d) {
  ScanoutBufferStats s{};
  if (d.w <= 0 || d.h <= 0 || !scanout_psm_supported(d.psm)) return s;
  const uint32_t bp = d.dbp * 32u;
  const uint32_t bw = std::max(1u, d.dbw);
  const uint32_t w = std::min<uint32_t>(uint32_t(d.w), scanout_max_width(d));
  // CT24 preserva o byte de alfa na palavra; ler como CT32 expoe esse byte.
  const uint32_t raw_psm = (d.psm == sw::PSMCT24) ? sw::PSMCT32 : d.psm;
  for (int y = 0; y < d.h; ++y) {
    for (uint32_t x = 0; x < w; ++x) {
      const uint32_t p = sw::read_px(v.data(), raw_psm, bp, bw, d.dbx + x, d.dby + uint32_t(y));
      uint32_t r, g, b, a;
      if (d.psm == sw::PSMCT16 || d.psm == sw::PSMCT16S) {
        r = (p & 0x1Fu) << 3; g = ((p >> 5) & 0x1Fu) << 3; b = ((p >> 10) & 0x1Fu) << 3;
        a = (p >> 15) & 1u;
      } else {
        r = p & 0xFFu; g = (p >> 8) & 0xFFu; b = (p >> 16) & 0xFFu; a = p >> 24;
      }
      if (r | g | b) ++s.nz_rgb;
      if (a) ++s.nz_alpha;
      const uint32_t m = std::max(r, std::max(g, b));
      if (m > s.max_rgb) s.max_rgb = m;
    }
  }
  return s;
}

// CT32/CT24: LUT de offset dentro da pagina (64x32), mesma formula E9.
inline void scanout_ct32_rows(const Vram& v,const DispFb& d,uint32_t* dst,size_t stride,uint32_t y0,uint32_t y1) {
  struct Lut{ uint16_t o[32*64]; Lut(){ for(int y=0;y<32;++y)for(int x=0;x<64;++x)o[y*64+x]=uint16_t(sw::off_ct32(1,x,y)); } };
  static const Lut lut;
  const uint32_t* mem=v.data(); const uint32_t bw=std::max(1u,d.dbw);
  const uint32_t width=std::min<uint32_t>(uint32_t(d.w),scanout_max_width(d));
  const uint32_t base=d.dbp*2048u;
  for (uint32_t y=y0;y<y1;++y) {
    const uint32_t yy=d.dby+y;
    const uint32_t row=base+(yy>>5)*bw*2048u;
    const uint16_t* lr=&lut.o[(yy&31u)*64u];
    uint32_t* out=dst+size_t(y)*stride;
    for (uint32_t x=0;x<width;++x) {
      const uint32_t xx=d.dbx+x;
      out[x]=mem[(row+(xx>>6)*2048u+lr[xx&63u])&(kVramWords-1u)]|0xFF000000u;
    }
    for (uint32_t x=width;x<uint32_t(d.w);++x) out[x]=0xFF000000u;
  }
}

// Faixa de linhas [y0,y1) do scanout (fila 8/8, meta <=33ms): o
// Present bandava raster mas o scanout de 286k px era serial no GS
// worker, fora do tfeed. Linhas disjuntas => bandas bit-exatas.
inline void scanout_rgba_rows(const Vram& v,const DispFb& d,uint32_t* dst,size_t stride,
                              uint32_t y0,uint32_t y1) {
  if (!dst || d.w<=0 || d.h<=0 || stride<size_t(d.w)) return;
  y1=std::min(y1,uint32_t(d.h));
  if (y0>=y1) return;
  if (d.psm==sw::PSMCT16S) { scanout_ct16s_rows(v,d,dst,stride,y0,y1); return; }
  if (d.psm==sw::PSMCT32 || d.psm==sw::PSMCT24) { scanout_ct32_rows(v,d,dst,stride,y0,y1); return; }
  const uint32_t maxw=scanout_max_width(d);
  const uint32_t w=std::min<uint32_t>(uint32_t(d.w),maxw);
  for(uint32_t y=y0;y<y1;++y) {
    uint32_t* row=dst+size_t(y)*stride;
    for(uint32_t x=0;x<w;++x) row[x]=scanout_pixel(v,d,x,y)|0xFF000000u;
    for(uint32_t x=w;x<uint32_t(d.w);++x) row[x]=0xFF000000u;
  }
}

inline void scanout_rgba(const Vram& v,const DispFb& d,uint32_t* dst,size_t stride) {
  if (d.h<=0) return;
  scanout_rgba_rows(v,d,dst,stride,0,uint32_t(d.h));
}

} // namespace ur::gs
