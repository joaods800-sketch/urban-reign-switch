#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include "gs/vram.hpp"
namespace ur::gs {
struct VramSink{Vram*vram;uint32_t fbp,fbw;uint32_t get(int x,int y)const{return vram->data()[addr_ct32(fbp,fbw,uint32_t(x),uint32_t(y))];}void put(int x,int y,uint32_t c){vram->data()[addr_ct32(fbp,fbw,uint32_t(x),uint32_t(y))]=c;}void put(int x,int y,uint32_t c,uint32_t){put(x,y,c);}};
struct LinearSink{int w,h;std::vector<uint32_t>px;LinearSink(int a,int b):w(a),h(b),px(size_t(a)*size_t(b),0){}uint32_t get(int x,int y)const{return px[size_t(y)*size_t(w)+size_t(x)];}void put(int x,int y,uint32_t c){px[size_t(y)*size_t(w)+size_t(x)]=c;}void put(int x,int y,uint32_t c,uint32_t){put(x,y,c);}};
}
