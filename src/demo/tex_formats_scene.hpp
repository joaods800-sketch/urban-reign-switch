#pragma once
#include <cstdint>
#include <vector>
#include "gs/gs_core.hpp"
#include "gs/texture.hpp"
namespace ur::demo {
inline constexpr int kTexFormatsW=128, kTexFormatsH=64;
inline void seed_psmt4_and_ct16_textures(gs::Vram& vram){
  constexpr uint32_t psm4_bp=96,clut4_bp=112,ct16_bp=128;
  for(uint32_t i=0;i<16;++i){
    uint8_t r=uint8_t(16u+i*15u),g=uint8_t(220u-i*10u),b=uint8_t(40u+i*12u);
    vram.data()[gs::addr_clut32(clut4_bp,i)]=0xFF000000u|(uint32_t(b)<<16)|(uint32_t(g)<<8)|r;
  }
  for(uint32_t y=0;y<8;++y)for(uint32_t x=0;x<8;++x)
    gs::vram_write_nibble(vram,gs::addr_psmt4_nibble(psm4_bp,1,x,y),uint8_t((x+y*2u)&0x0Fu));
  for(uint32_t y=0;y<8;++y)for(uint32_t x=0;x<8;++x){
    uint16_t px=uint16_t((1u<<15)|(uint16_t((x+y)*2u)<<10)|(uint16_t(8u+y*3u)<<5)|uint16_t(31u-x*3u));
    gs::vram_write_u16(vram,gs::addr_psmct16_halfword(ct16_bp,1,x,y),px);
  }
}
inline uint32_t draw_tex_formats_scene(gs::Vram& vram,uint32_t fbp,uint32_t fbw){
  seed_psmt4_and_ct16_textures(vram);
  auto tex0=[](uint32_t tbp,uint32_t psm,uint32_t cbp){
    return uint64_t(tbp)|(1ull<<14)|(uint64_t(psm)<<20)|(3ull<<26)|(3ull<<30)|(1ull<<34)|(1ull<<35)|(uint64_t(cbp)<<37);
  };
  uint64_t frame1=uint64_t(fbp)|(uint64_t(fbw)<<16);
  uint64_t scissor1=(uint64_t(kTexFormatsW-1)<<16)|(uint64_t(kTexFormatsH-1)<<48);
  uint64_t prim_spr=6|(1u<<4)|(1u<<8);
  uint64_t uv_end=uint64_t(8*16)|(uint64_t(8*16)<<16);
  std::vector<uint64_t> q;
  q.push_back(uint64_t(14)|(uint64_t(1)<<60)); q.push_back(0xE);
  auto ad=[&](uint64_t v,uint8_t r){q.push_back(v);q.push_back(r);};
  ad(frame1,gs::R_FRAME_1); ad(scissor1,gs::R_SCISSOR_1);
  ad(tex0(96,gs::kPsmT4,112),gs::R_TEX0_1); ad(prim_spr,gs::R_PRIM);
  ad(0,gs::R_UV); ad(0,gs::R_XYZ2); ad(uv_end,gs::R_UV);
  ad(uint64_t(64*16)|(uint64_t(64*16)<<16),gs::R_XYZ2);
  ad(tex0(128,gs::kPsmCt16,0),gs::R_TEX0_1); ad(prim_spr,gs::R_PRIM);
  ad(0,gs::R_UV); ad(uint64_t(64*16),gs::R_XYZ2); ad(uv_end,gs::R_UV);
  ad(uint64_t(128*16)|(uint64_t(64*16)<<16),gs::R_XYZ2);
  gs::GsCore core(vram); core.feed(q.data(),q.size()/2);
  return 0;
}
} // namespace ur::demo
