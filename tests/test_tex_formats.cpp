#include <cassert>
#include <cstdint>
#include <iostream>
#include <set>
#include <vector>
#include "demo/tex_formats_scene.hpp"
#include "gs/texture.hpp"
#include "gs/vram.hpp"
#include "util/crc32.hpp"
using namespace ur::gs;
int main(){
  std::set<uint32_t> seen4,seen16;
  for(uint32_t y=0;y<8;++y)for(uint32_t x=0;x<8;++x)assert(seen4.insert(addr_psmt4_nibble(96,1,x,y)).second);
  for(uint32_t y=0;y<8;++y)for(uint32_t x=0;x<8;++x)assert(seen16.insert(addr_psmct16_halfword(128,1,x,y)).second);
  assert(expand_ct16_to_rgba8(0x801Fu)==0xFF0000FFu);
  assert(expand_ct16_to_rgba8(0x001Fu)==0x000000FFu);
  Vram vram; ur::demo::draw_tex_formats_scene(vram,0,10);
  assert(vram.data()[addr_ct32(0,10,16,16)]!=0u);
  assert(vram.data()[addr_ct32(0,10,80,16)]!=0u);
  std::vector<uint32_t> region(size_t(ur::demo::kTexFormatsW)*ur::demo::kTexFormatsH);
  for(int y=0;y<ur::demo::kTexFormatsH;++y)for(int x=0;x<ur::demo::kTexFormatsW;++x)
    region[size_t(y)*ur::demo::kTexFormatsW+x]=vram.data()[addr_ct32(0,10,x,y)];
  uint32_t crc=ur::util::crc32_words_le(region.data(),region.size(),0xFF000000u);
  assert(crc==0x4E9EC702u);  // golden Entrega 7 (Gemini), Claude revisa depois
  std::cout<<"tex_formats host checks PASS crc="<<std::hex<<crc<<"\n";
  return 0;
}
