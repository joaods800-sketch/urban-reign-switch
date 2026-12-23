#include <cassert>
#include <cstdint>
#include <iostream>
#include "gs/texture.hpp"
using namespace ur::gs;
int main(){
  Vram v;
  // TEX0 field decode golden.
  const uint64_t raw=uint64_t(0x123)<<0 | uint64_t(2)<<14 | uint64_t(0x13)<<20 |
    uint64_t(5)<<26 | uint64_t(4)<<30 | uint64_t(1)<<34 | uint64_t(1)<<35 |
    uint64_t(0x234)<<37 | uint64_t(0)<<51 | uint64_t(1)<<55 | uint64_t(3)<<56 | uint64_t(5)<<61;
  const Tex0 t=Tex0::decode(raw);
  assert(t.tbp0==0x123 && t.tbw==2 && t.psm==0x13 && t.width()==32 && t.height()==16);
  assert(t.tcc && t.tfx==1 && t.cbp==0x234 && t.csm && t.csa==3 && t.cld==5);
  // Address golden and uniqueness for one 16x16 microtile footprint.
  assert(addr_psmt8_byte(64,1,0,0)==64u*2048u*4u+0u);
  bool seen[1024]={};
  for(uint32_t y=0;y<16;++y) for(uint32_t x=0;x<16;++x){
    uint32_t a=addr_psmt8_byte(64,1,x,y)-64u*2048u*4u;
    assert(a<1024); assert(!seen[a]); seen[a]=true;
  }
  // Same-VRAM texture index -> CLUT -> RGBA, plus alpha override.
  Tex0 s; s.tbp0=8; s.tbw=1; s.tw=2; s.th=2; s.cbp=16; s.tcc=true;
  vram_write_byte(v,addr_psmt8_byte(8,1,2,1),7);
  v.data()[addr_clut32(16,7)]=0x80402010u;
  assert(sample_psmt8(v,s,2,1)==0x80402010u);
  s.tcc=false; assert(sample_psmt8(v,s,2,1)==0xFF402010u);
  // UV 10.4 is nearest texel for this first sampler slice.
  s.tcc=true; assert(sample_psmt8_uv(v,s,0x20,0x10)==0x80402010u);
  // Clamp edges.
  assert(sample_psmt8(v,s,999,999)==sample_psmt8(v,s,3,3));
  std::cout<<"texture host golden 6/6 PASS\n";
}
