#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>
#include "demo/texture_scene.hpp"
#include "gs/raster.hpp"
#include "gs/sinks.hpp"
#include "util/crc32.hpp"
using namespace ur::gs;
int main(){
  static_assert(sizeof(Vertex)==16,"Vertex ABI");
  Vram v;
  const uint64_t raw=uint64_t(0x123)|(uint64_t(2)<<14)|(uint64_t(0x13)<<20)|(uint64_t(5)<<26)|(uint64_t(4)<<30)|(uint64_t(1)<<34)|(uint64_t(1)<<35)|(uint64_t(0x234)<<37)|(uint64_t(3)<<56)|(uint64_t(5)<<61);
  Tex0 decoded=Tex0::decode(raw); assert(decoded.tbp0==0x123&&decoded.tbw==2&&decoded.psm==0x13&&decoded.width()==32&&decoded.height()==16); // 1
  assert(decoded.tcc&&decoded.tfx==1&&decoded.cbp==0x234&&decoded.csa==3&&decoded.cld==5); // 2
  bool seen[1024]={};for(uint32_t y=0;y<16;++y)for(uint32_t x=0;x<16;++x){uint32_t a=addr_psmt8_byte(64,1,x,y)-64u*2048u*4u;assert(a<1024&&!seen[a]);seen[a]=true;} // 3
  Tex0 t;t.tbp0=8;t.tbw=1;t.tw=2;t.th=2;t.cbp=16;t.tcc=true;vram_write_byte(v,addr_psmt8_byte(8,1,2,1),7);v.data()[addr_clut32(16,7)]=0x80402010u;assert(sample_psmt8(v,t,2,1)==0x80402010u); // 4
  t.tcc=false;assert(sample_psmt8(v,t,2,1)==0xFF402010u); // 5
  t.tcc=true;assert(sample_psmt8_uv(v,t,0x20,0x10)==0x80402010u); // 6
  assert(sample_psmt8(v,t,999,999)==sample_psmt8(v,t,3,3)); // 7
  Vram scene;ur::demo::draw_texture_scene(scene,0,10);assert(scene.data()[addr_ct32(0,10,8,8)]!=0); // 8, real GsCore TME packet rendered
  Vram st_scene;ur::demo::draw_texture_scene(st_scene,0,10,true);assert(st_scene.data()[addr_ct32(0,10,8,8)]!=0); // ST/Q register route also renders
  std::vector<uint32_t> region(128u*128u);for(int y=0;y<128;++y)for(int x=0;x<128;++x)region[size_t(y)*128+x]=scene.data()[addr_ct32(0,10,x,y)];
  const uint32_t got=ur::util::crc32_words_le(region.data(),region.size(),0xFF000000u);
  std::cout<<"TME host checks 8/8 PASS\n"<<"texture CRC obtained="<<std::hex<<got<<" expected=856459EB"<<(got==0x856459EBu?" MATCH":" MISMATCH")<<"\n";
  assert(got==0x856459EBu); // golden provado: integrado == prototipo pixel a pixel (GPT), Claude revisa depois
  return 0;
}
