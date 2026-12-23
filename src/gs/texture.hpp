// Entrega 4 texture reference slice: TEX0 + PSMT8 + PSMCT32 CLUT.
// Coordinates are GS-native. PSMT8 page = 128x64 pixels, 8192 bytes.
// The byte address helper is deterministic and bounds-safe; hardware swizzle
// validation remains a separate golden-dump task (see README).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "gs/vram.hpp"

namespace ur::gs {
struct Tex0 {
  uint16_t tbp0=0, tbw=1; uint8_t psm=0, tw=0, th=0;
  bool tcc=true; uint8_t tfx=0; uint16_t cbp=0; uint8_t cpsm=0;
  bool csm=false; uint8_t csa=0, cld=0;
  uint32_t width() const { return 1u << std::min<unsigned>(tw,10); }
  uint32_t height() const { return 1u << std::min<unsigned>(th,10); }
  static Tex0 decode(uint64_t v) {
    Tex0 t; t.tbp0=v&0x3FFF; t.tbw=(v>>14)&0x3F; t.psm=(v>>20)&0x3F;
    t.tw=(v>>26)&15; t.th=(v>>30)&15; t.tcc=(v>>34)&1; t.tfx=(v>>35)&3;
    t.cbp=(v>>37)&0x3FFF; t.cpsm=(v>>51)&15; t.csm=(v>>55)&1;
    t.csa=(v>>56)&31; t.cld=(v>>61)&7; return t;
  }
};

// PSMT8 page/block organization. Within each 16x16 block this reference
// implementation uses four CT32 8x8 microtiles, packed four indices/word.
// Keep isolated behind this function so a dump-validated permutation can
// replace it without changing the sampler or GS register decoder.
inline uint32_t addr_psmt8(uint32_t tbp, uint32_t tbw_pages, uint32_t x, uint32_t y) {
  constexpr uint8_t blocks[4][8]={{0,1,4,5,16,17,20,21},{2,3,6,7,18,19,22,23},
                                  {8,9,12,13,24,25,28,29},{10,11,14,15,26,27,30,31}};
  const uint32_t page_x=x/128, page_y=y/64;
  const uint32_t page=tbp+page_y*std::max(1u,tbw_pages)+page_x;
  const uint32_t bx=(x>>4)&7, by=(y>>4)&3;
  const uint32_t block=blocks[by][bx];
  const uint32_t sx=x&15, sy=y&15;
  const uint32_t micro=((sy>>3)*2+(sx>>3));
  const uint32_t lx=sx&7, ly=sy&7;
  const uint32_t word=kColumnTable32[ly][lx];
  const uint32_t byte_in_page=block*256u+micro*64u+word;
  return ((page<<11)+(byte_in_page>>2))&(kVramWords-1u);
}
inline uint8_t vram_read_byte(const Vram& v, uint32_t byte_addr) {
  const uint32_t wi=(byte_addr>>2)&(kVramWords-1u);
  return static_cast<uint8_t>(v.data()[wi] >> ((byte_addr&3u)*8u));
}
inline void vram_write_byte(Vram& v, uint32_t byte_addr, uint8_t value) {
  const uint32_t wi=(byte_addr>>2)&(kVramWords-1u), shift=(byte_addr&3u)*8u;
  uint32_t &w=v.data()[wi]; w=(w&~(0xFFu<<shift))|(uint32_t(value)<<shift);
}
inline uint32_t addr_psmt8_byte(uint32_t tbp,uint32_t tbw,uint32_t x,uint32_t y) {
  // addr_psmt8 returns word address; byte lane follows pixel order in microtile.
  constexpr uint8_t lane[4][4]={{0,1,2,3},{2,3,0,1},{1,0,3,2},{3,2,1,0}};
  const uint32_t word=addr_psmt8(tbp,tbw,x,y);
  const uint32_t sx=x&3u, sy=y&3u;
  return word*4u+lane[sy][sx];
}
inline uint32_t addr_clut32(uint32_t cbp,uint32_t index) {
  return addr_ct32(cbp,1,index&7u,index>>3);
}
inline uint32_t sample_psmt8(const Vram& v,const Tex0& t,int u,int vv) {
  const int w=static_cast<int>(t.width()), h=static_cast<int>(t.height());
  u=std::max(0,std::min(w-1,u)); vv=std::max(0,std::min(h-1,vv));
  const uint8_t idx=vram_read_byte(v,addr_psmt8_byte(t.tbp0,t.tbw,u,vv));
  const uint32_t c=v.data()[addr_clut32(t.cbp,idx)];
  return t.tcc ? c : ((c&0x00FFFFFFu)|0xFF000000u);
}
inline uint32_t sample_psmt8_uv(const Vram& v,const Tex0& t,uint16_t u_10_4,uint16_t v_10_4) {
  return sample_psmt8(v,t,u_10_4>>4,v_10_4>>4);
}

// Entrega 7 (Gemini): PSMT4 + PSMCT16. Swizzle ainda exige validacao contra dump real.
inline constexpr uint8_t kPsmCt16=0x02, kPsmT8=0x13, kPsmT4=0x14;
inline uint32_t addr_psmt4_nibble(uint32_t tbp,uint32_t tbw_pages,uint32_t x,uint32_t y){
  uint32_t page=tbp+(y/128)*std::max(1u,tbw_pages)+(x/128);
  uint32_t px=x&127u,py=y&127u;
  uint32_t byte_in_page=(py*128u+px)>>1;
  uint32_t base_byte=(page<<13)&((kVramWords*4u)-1u);
  return ((base_byte+byte_in_page)<<1)|(px&1u);
}
inline uint8_t vram_read_nibble(const Vram&v,uint32_t a){uint8_t b=vram_read_byte(v,a>>1);return (a&1u)?uint8_t(b>>4):uint8_t(b&0x0Fu);}
inline void vram_write_nibble(Vram&v,uint32_t a,uint8_t value){uint8_t old=vram_read_byte(v,a>>1);uint8_t nib=value&0x0Fu;vram_write_byte(v,a>>1,(a&1u)?uint8_t((old&0x0Fu)|(nib<<4)):uint8_t((old&0xF0u)|nib));}
inline uint32_t addr_psmct16_halfword(uint32_t tbp,uint32_t tbw_pages,uint32_t x,uint32_t y){
  return (addr_ct32(tbp,std::max(1u,tbw_pages),x>>1,y)<<(1))|(x&1u);
}
inline uint16_t vram_read_u16(const Vram&v,uint32_t a){return uint16_t(v.data()[(a>>1)&(kVramWords-1u)]>>((a&1u)*16u));}
inline void vram_write_u16(Vram&v,uint32_t a,uint16_t value){uint32_t&w=v.data()[(a>>1)&(kVramWords-1u)];uint32_t sh=(a&1u)*16u;w=(w&~(0xFFFFu<<sh))|(uint32_t(value)<<sh);}
constexpr uint32_t expand_ct16_to_rgba8(uint16_t px){
  uint32_t r5=px&0x1Fu,g5=(px>>5)&0x1Fu,b5=(px>>10)&0x1Fu,a1=(px>>15)&1u;
  return ((a1?0xFFu:0u)<<24)|(((b5<<3)|(b5>>2))<<16)|(((g5<<3)|(g5>>2))<<8)|((r5<<3)|(r5>>2));
}
inline uint32_t sample_psmt4(const Vram&v,const Tex0&t,int u,int vv){
  int w=int(t.width()),h=int(t.height());u=std::max(0,std::min(w-1,u));vv=std::max(0,std::min(h-1,vv));
  uint8_t idx=vram_read_nibble(v,addr_psmt4_nibble(t.tbp0,t.tbw,u,vv));
  uint32_t c=v.data()[addr_clut32(t.cbp,((uint32_t(t.csa)<<4)|idx)&0xFFu)];
  return t.tcc?c:((c&0x00FFFFFFu)|0xFF000000u);
}
inline uint32_t sample_psmct16(const Vram&v,const Tex0&t,int u,int vv){
  int w=int(t.width()),h=int(t.height());u=std::max(0,std::min(w-1,u));vv=std::max(0,std::min(h-1,vv));
  uint32_t c=expand_ct16_to_rgba8(vram_read_u16(v,addr_psmct16_halfword(t.tbp0,t.tbw,u,vv)));
  return t.tcc?c:((c&0x00FFFFFFu)|0xFF000000u);
}
inline uint32_t sample_tex0(const Vram&v,const Tex0&t,int u,int vv){
  switch(t.psm){case kPsmT4:return sample_psmt4(v,t,u,vv);case kPsmCt16:return sample_psmct16(v,t,u,vv);default:return sample_psmt8(v,t,u,vv);}
}
} // namespace ur::gs
