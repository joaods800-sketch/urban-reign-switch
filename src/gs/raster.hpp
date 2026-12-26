#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "gs/texture.hpp"
namespace ur::gs {
struct Rgba8 { uint8_t r,g,b,a; };
constexpr uint32_t pack(Rgba8 c){return (uint32_t(c.a)<<24)|(uint32_t(c.b)<<16)|(uint32_t(c.g)<<8)|uint32_t(c.r);}
struct Vertex { int32_t x; int32_t y; Rgba8 c; uint32_t z=0; };
static_assert(sizeof(Vertex)==16,"layout de Vertex mudou: recompile TUDO");
struct Scissor { int32_t x0,y0,x1,y1; };
constexpr int32_t fx(int px){return int32_t(px)*16;}
namespace detail {
inline int64_t edge(const Vertex&a,const Vertex&b,int64_t px,int64_t py){return int64_t(b.x-a.x)*(py-a.y)-int64_t(b.y-a.y)*(px-a.x);}
inline bool top_left(const Vertex&a,const Vertex&b){int32_t dx=b.x-a.x,dy=b.y-a.y;return (dy==0&&dx>0)||dy<0;}
inline uint32_t interp_u32(int64_t w0,int64_t w1,int64_t w2,uint32_t a,uint32_t b,uint32_t c,int64_t area){uint64_t sum=uint64_t(w0)*a+uint64_t(w1)*b+uint64_t(w2)*c;return uint32_t((sum+uint64_t(area/2))/uint64_t(area));}
template<class Sink> auto put_with_z(Sink&s,int x,int y,uint32_t c,uint32_t z,int)->decltype(s.put(x,y,c,z),void()){s.put(x,y,c,z);}
template<class Sink> void put_with_z(Sink&s,int x,int y,uint32_t c,uint32_t,long){s.put(x,y,c);}
}
template<class Sink> void fill_triangle(Sink&s,Vertex v0,Vertex v1,Vertex v2,const Scissor&sc){using namespace detail;int64_t area=edge(v0,v1,v2.x,v2.y);if(!area)return;if(area<0){std::swap(v1,v2);area=-area;}const int minx=std::max(sc.x0,std::min({v0.x,v1.x,v2.x})>>4),maxx=std::min(sc.x1-1,(std::max({v0.x,v1.x,v2.x})+15)>>4);const int miny=std::max(sc.y0,std::min({v0.y,v1.y,v2.y})>>4),maxy=std::min(sc.y1-1,(std::max({v0.y,v1.y,v2.y})+15)>>4);const bool t0=top_left(v1,v2),t1=top_left(v2,v0),t2=top_left(v0,v1);
 // Incremental edge functions (exact integer, same coverage/results):
 // w(x+1)=w-16*dy_edge, w(y+1)=w+16*dx_edge. Flat color+z skips interp
 // divisions (exact: sum(w)=area, rounding term < area).
 const bool flat=pack(v0.c)==pack(v1.c)&&pack(v0.c)==pack(v2.c)&&v0.z==v1.z&&v0.z==v2.z;
 const uint32_t flat_c=pack(v0.c);
 int64_t px0=int64_t(minx)*16+8;
 // Span analitico por linha (meta <=33ms): era varredura do bbox
 // inteiro com 3 edge int64/pixel descoberto (sliver pagava
 // bbox/cov ~3,4x no combate). xs..xe = conjunto exato w>=lim
 // (top-left incluso) resolvido por desigualdade inteira
 // (<=3 div/linha); w em xs = w0+dw*lo, mesma aritmetica de
 // avancar lo passos -- cobertura e interpolacao identicas.
 const int64_t dw0=-16LL*(v2.y-v1.y),dw1=-16LL*(v0.y-v2.y),dw2=-16LL*(v1.y-v0.y);
 const int64_t dws[3]={dw0,dw1,dw2};
 const bool tls[3]={t0,t1,t2};
 for(int y=miny;y<=maxy;++y){int64_t py=int64_t(y)*16+8;
  int64_t ws[3]={edge(v1,v2,px0,py),edge(v2,v0,px0,py),edge(v0,v1,px0,py)};
  int64_t lo=0,hi=int64_t(maxx-minx);bool empty=false;
  for(int i=0;i<3;++i){const int64_t lim=tls[i]?0:1,dw=dws[i],w=ws[i];
   if(dw>0){const int64_t n=lim-w;const int64_t b=n>=0?(n+dw-1)/dw:n/dw;if(b>lo)lo=b;}
   else if(dw<0){const int64_t n=w-lim,d=-dw;const int64_t b=n>=0?n/d:-((-n+d-1)/d);if(b<hi)hi=b;}
   else if(w<lim)empty=true;}
  if(empty||lo>hi)continue;
  int64_t w0=ws[0]+dw0*lo,w1=ws[1]+dw1*lo,w2=ws[2]+dw2*lo;
  for(int x=minx+int(lo);x<=minx+int(hi);++x,w0+=dw0,w1+=dw1,w2+=dw2){
   if(flat){put_with_z(s,x,y,flat_c,v0.z,0);continue;}
   int64_t h=area/2;Rgba8 c{uint8_t((w0*v0.c.r+w1*v1.c.r+w2*v2.c.r+h)/area),uint8_t((w0*v0.c.g+w1*v1.c.g+w2*v2.c.g+h)/area),uint8_t((w0*v0.c.b+w1*v1.c.b+w2*v2.c.b+h)/area),uint8_t((w0*v0.c.a+w1*v1.c.a+w2*v2.c.a+h)/area)};uint32_t z=interp_u32(w0,w1,w2,v0.z,v1.z,v2.z,area);put_with_z(s,x,y,pack(c),z,0);}}}
// Texture coordinates are 16.16 texel units. This parallel payload deliberately
// leaves the public 16-byte Vertex ABI untouched.
struct TexVertex { Vertex v; int32_t u16,v16; };
template<class Sink> void fill_textured_triangle(Sink&s,TexVertex a,TexVertex b,TexVertex c,const Scissor&sc,const Vram&vram,const Tex0&t,bool modulate){
  using namespace detail;int64_t area=edge(a.v,b.v,c.v.x,c.v.y);if(!area)return;if(area<0){std::swap(b,c);area=-area;}
  int minx=std::max(sc.x0,std::min({a.v.x,b.v.x,c.v.x})>>4),maxx=std::min(sc.x1-1,(std::max({a.v.x,b.v.x,c.v.x})+15)>>4);
  int miny=std::max(sc.y0,std::min({a.v.y,b.v.y,c.v.y})>>4),maxy=std::min(sc.y1-1,(std::max({a.v.y,b.v.y,c.v.y})+15)>>4);
  bool tl0=top_left(b.v,c.v),tl1=top_left(c.v,a.v),tl2=top_left(a.v,b.v);
  for(int y=miny;y<=maxy;++y)for(int x=minx;x<=maxx;++x){int64_t px=int64_t(x)*16+8,py=int64_t(y)*16+8,w0=edge(b.v,c.v,px,py),w1=edge(c.v,a.v,px,py),w2=edge(a.v,b.v,px,py);if(!((w0>0||(w0==0&&tl0))&&(w1>0||(w1==0&&tl1))&&(w2>0||(w2==0&&tl2))))continue;
    int u=int((w0*a.u16+w1*b.u16+w2*c.u16)/area)>>16,v=int((w0*a.v16+w1*b.v16+w2*c.v16)/area)>>16;uint32_t tex=sample_tex0(vram,t,u,v);Rgba8 tc{uint8_t(tex),uint8_t(tex>>8),uint8_t(tex>>16),uint8_t(tex>>24)};
    if(modulate){Rgba8 vc{uint8_t((w0*a.v.c.r+w1*b.v.c.r+w2*c.v.c.r)/area),uint8_t((w0*a.v.c.g+w1*b.v.c.g+w2*c.v.c.g)/area),uint8_t((w0*a.v.c.b+w1*b.v.c.b+w2*c.v.c.b)/area),uint8_t((w0*a.v.c.a+w1*b.v.c.a+w2*c.v.c.a)/area)};tc.r=uint8_t(uint32_t(tc.r)*vc.r/128u);tc.g=uint8_t(uint32_t(tc.g)*vc.g/128u);tc.b=uint8_t(uint32_t(tc.b)*vc.b/128u);tc.a=uint8_t(uint32_t(tc.a)*vc.a/128u);}
    uint32_t z=interp_u32(w0,w1,w2,a.v.z,b.v.z,c.v.z,area);put_with_z(s,x,y,pack(tc),z,0);
  }
}

namespace detail {
inline uint8_t lerp_u8(uint8_t a,uint8_t b,int num,int den){if(den<=0)return b;int64_t v=int64_t(a)*(den-num)+int64_t(b)*num;return uint8_t((v+den/2)/den);}
inline uint32_t lerp_z(uint32_t a,uint32_t b,int num,int den){if(den<=0)return b;uint64_t v=uint64_t(a)*uint64_t(den-num)+uint64_t(b)*uint64_t(num);return uint32_t((v+uint64_t(den/2))/uint64_t(den));}
} // namespace detail
template<class Sink> void fill_point(Sink&s,Vertex v,const Scissor&sc){int x=v.x>>4,y=v.y>>4;if(x<sc.x0||x>=sc.x1||y<sc.y0||y>=sc.y1)return;detail::put_with_z(s,x,y,pack(v.c),v.z,0);}
template<class Sink> void fill_line(Sink&s,Vertex v0,Vertex v1,const Scissor&sc,bool iip=true){
  int x0=v0.x>>4,y0=v0.y>>4,x1=v1.x>>4,y1=v1.y>>4;
  int dx=std::abs(x1-x0),dy=std::abs(y1-y0),sx=x0<x1?1:-1,sy=y0<y1?1:-1,steps=std::max(dx,dy);
  Rgba8 c0=iip?v0.c:v1.c,c1=v1.c;int x=x0,y=y0,err=dx-dy;
  for(int i=0;i<=steps;++i){
    if(x>=sc.x0&&x<sc.x1&&y>=sc.y0&&y<sc.y1){
      Rgba8 c{detail::lerp_u8(c0.r,c1.r,i,steps),detail::lerp_u8(c0.g,c1.g,i,steps),detail::lerp_u8(c0.b,c1.b,i,steps),detail::lerp_u8(c0.a,c1.a,i,steps)};
      detail::put_with_z(s,x,y,pack(c),detail::lerp_z(v0.z,v1.z,i,steps),0);
    }
    if(x==x1&&y==y1)break;int e2=2*err;
    if(e2>-dy){err-=dy;x+=sx;} if(e2<dx){err+=dx;y+=sy;}
  }
}
template<class Sink> void fill_sprite(Sink&s,int x0,int y0,int x1,int y1,Rgba8 c,const Scissor&sc,uint32_t z=0){int ax=std::max(x0,sc.x0),ay=std::max(y0,sc.y0),bx=std::min(x1,sc.x1),by=std::min(y1,sc.y1);uint32_t p=pack(c);for(int y=ay;y<by;++y)for(int x=ax;x<bx;++x)detail::put_with_z(s,x,y,p,z,0);}
}
