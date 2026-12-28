#pragma once
#include <cstdint>
#include <vector>
#include "gs/gs_core.hpp"
#include "gs/texture.hpp"
namespace ur::demo {
inline void seed_psmt8_texture(gs::Vram& vram) {
  constexpr uint32_t texbp=64,clutbp=80;
  for(uint32_t i=0;i<256;++i){uint8_t r=uint8_t(i*37u),g=uint8_t(i*73u),b=uint8_t(i*19u);vram.data()[gs::addr_clut32(clutbp,i)]=0xFF000000u|(uint32_t(b)<<16)|(uint32_t(g)<<8)|r;}
  for(uint32_t y=0;y<16;++y)for(uint32_t x=0;x<16;++x){uint8_t idx=uint8_t((((x/4)+(y/4)*4)*16)+((x+y)&15));gs::vram_write_byte(vram,gs::addr_psmt8_byte(texbp,1,x,y),idx);}
}
inline uint32_t draw_texture_scene(gs::Vram& vram,uint32_t fbp,uint32_t fbw,bool use_st=false) {
  (void)fbp;(void)fbw; seed_psmt8_texture(vram);
  gs::Tex0 t; t.tbp0=64;t.tbw=1;t.psm=0x13;t.tw=4;t.th=4;t.tcc=true;t.tfx=1;t.cbp=80;t.cpsm=0;
  const uint64_t tex0=uint64_t(t.tbp0)|(uint64_t(t.tbw)<<14)|(uint64_t(t.psm)<<20)|(uint64_t(t.tw)<<26)|(uint64_t(t.th)<<30)|(uint64_t(t.tcc)<<34)|(uint64_t(t.tfx)<<35)|(uint64_t(t.cbp)<<37)|(uint64_t(t.cpsm)<<51);
  // GIF packed A+D packet: TEX0, PRIM(sprite+TME+FST), UV, XYZ2, UV, XYZ2.
  std::vector<uint64_t> q; q.reserve(14);
  q.push_back(uint64_t(6) | (uint64_t(1)<<60)); q.push_back(0xE);
  auto ad=[&](uint64_t value,uint8_t reg){q.push_back(value);q.push_back(reg);};
  ad(tex0,gs::R_TEX0_1); ad(uint64_t(6)|(uint64_t(1)<<4)|(uint64_t(use_st?0:1)<<8),gs::R_PRIM);
  ad(0,use_st?gs::R_ST:gs::R_UV); ad(uint64_t(0)|(uint64_t(0)<<16),gs::R_XYZ2);
  const uint64_t end_coord=use_st?(uint64_t(0x3F800000u)|(uint64_t(0x3F800000u)<<32)):(uint64_t(16*16)|(uint64_t(16*16)<<16));
  ad(end_coord,use_st?gs::R_ST:gs::R_UV);
  ad(uint64_t(128*16)|(uint64_t(128*16)<<16),gs::R_XYZ2);
  gs::GsCore core(vram); core.feed(q.data(),q.size()/2);
  return 0;
}
}
