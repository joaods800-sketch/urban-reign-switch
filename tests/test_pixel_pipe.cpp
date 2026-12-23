// tests/test_pixel_pipe.cpp — AFAIL com depth ligado, blend, COLCLAMP, PABE, FBMSK, Z24.
#include <vector>

#include "check.hpp"
#include "gs/pixel_pipe.hpp"

using namespace ur::gs;

struct Col {
  std::vector<uint32_t> p{std::vector<uint32_t>(4, 0)};
  uint32_t get(int x, int) const { return p[x]; }
  void put(int x, int, uint32_t c) { p[x] = c; }
};
struct Zb {
  std::vector<uint32_t> z{std::vector<uint32_t>(4, 0)};
  uint32_t get(int x, int) const { return z[x]; }
  void put(int x, int, uint32_t v) { z[x] = v; }
};

// ALPHA: A=Cs B=Cd C=As D=Cd  ->  (Cs-Cd)*As>>7 + Cd  (blend clássico)
static constexpr uint64_t kBlend = 0u | (1u << 2) | (0u << 4) | (1u << 6);
// ALPHA aditivo: A=Cs B=0 C=FIX D=Cd, FIX=0x80  ->  Cs + Cd
static constexpr uint64_t kAdd = 0u | (2u << 2) | (2u << 4) | (1u << 6) | (static_cast<uint64_t>(0x80) << 32);

static AlphaTestConfig at(AlphaTestFunc f, uint8_t ref, AlphaFailAction a) {
  return AlphaTestConfig{true, f, ref, a};
}

int main() {
  const uint32_t DST = 0xAA102030u;
  {  // FB_ONLY com depth Gequal: testa com o Z REAL, escreve cor, NÃO escreve Z
    Col c;
    Zb z;
    c.p[0] = DST;
    z.z[0] = 100;
    GsPixelPipe<Col, Zb> p{c, z};
    p.atest = at(AlphaTestFunc::Greater, 0x80, AlphaFailAction::FbOnly);
    p.ztest = true;
    p.zwrite = true;
    p.zfunc = DepthFunc::Gequal;
    p.put(0, 0, 0x10405060u, 200);  // alfa 0x10 falha no teste; Z 200 >= 100 passa
    CHECK(c.p[0] == 0x10405060u);
    CHECK(z.z[0] == 100);  // Z intacto
    c.p[1] = DST;
    z.z[1] = 500;
    p.put(1, 0, 0x10405060u, 200);  // Z 200 < 500 falha o depth test: nada é escrito
    CHECK(c.p[1] == DST);
    CHECK(z.z[1] == 500);
  }
  {  // ZB_ONLY: só Z; a cor NÃO passa pelo blend aditivo
    Col c;
    Zb z;
    c.p[0] = DST;
    z.z[0] = 1;
    GsPixelPipe<Col, Zb> p{c, z};
    p.atest = at(AlphaTestFunc::Greater, 0x80, AlphaFailAction::ZbOnly);
    p.abe = true;
    p.alpha_reg = kAdd;
    p.ztest = true;
    p.zwrite = true;
    p.zfunc = DepthFunc::Gequal;
    p.put(0, 0, 0x10405060u, 77);
    CHECK(c.p[0] == DST);
    CHECK(z.z[0] == 77);
  }
  {  // RGB_ONLY: alfa do destino preservado, Z intacto, blend usa o alfa da FONTE
    Col c;
    Zb z;
    c.p[0] = DST;
    z.z[0] = 9;
    GsPixelPipe<Col, Zb> p{c, z};
    p.atest = at(AlphaTestFunc::Greater, 0x80, AlphaFailAction::RgbOnly);
    p.abe = true;
    p.alpha_reg = kBlend;
    p.ztest = true;
    p.zwrite = true;
    p.zfunc = DepthFunc::Always;
    p.put(0, 0, 0x40C8C8C8u, 50);  // As=0x40, RGB=0xC8
    // R: (0xC8-0x30)*0x40>>7 + 0x30 = 124=0x7C ; G: (0xC8-0x20)*0x40>>7 + 0x20 = 116=0x74 ; B: 108=0x6C
    CHECK(c.p[0] == 0xAA6C747Cu);
    CHECK(z.z[0] == 9);
  }
  {  // COLCLAMP: aditivo estoura 8 bits. clamp=1 -> 255; clamp=0 -> wrap
    Col c;
    Zb z;
    c.p[0] = 0xFF000000u | 0x00F0F0F0u;
    GsPixelPipe<Col, Zb> p{c, z};
    p.abe = true;
    p.alpha_reg = kAdd;
    p.put(0, 0, 0x80000000u | 0x00200020u);
    CHECK((c.p[0] & 0x00FFFFFFu) == 0x00FFF0FFu);
    c.p[1] = 0xFF000000u | 0x00F0F0F0u;
    p.colclamp = false;
    p.put(1, 0, 0x80000000u | 0x00200020u);
    CHECK((c.p[1] & 0x00FFFFFFu) == 0x0010F010u);  // 0x110 & 0xFF = 0x10
  }
  {  // PABE: sem MSB do alfa da fonte, não faz blend
    Col c;
    Zb z;
    c.p[0] = DST;
    GsPixelPipe<Col, Zb> p{c, z};
    p.abe = true;
    p.alpha_reg = kBlend;
    p.pabe = true;
    p.put(0, 0, 0x40C8C8C8u);
    CHECK(c.p[0] == 0x40C8C8C8u);
    c.p[1] = DST;
    p.put(1, 0, 0xC0C8C8C8u);
    CHECK(c.p[1] != 0xC0C8C8C8u);  // alfa 0xC0 tem MSB: blend aplicado (fator 1,5)
    CHECK((c.p[1] >> 24) == 0xC0u);  // alfa de saída = alfa da fonte
  }
  {  // FBMSK preserva bits do destino; Z24 preserva o byte alto do depth
    Col c;
    Zb z;
    c.p[0] = 0x11223344u;
    z.z[0] = 0xAB000010u;
    GsPixelPipe<Col, Zb> p{c, z};
    p.fbmsk = 0xFF0000FFu;
    p.ztest = true;
    p.zwrite = true;
    p.zfunc = DepthFunc::Gequal;
    p.zmax = 0xFFFFFFu;
    p.put(0, 0, 0xAABBCCDDu, 0x20);
    CHECK(c.p[0] == 0x11BBCC44u);
    CHECK(z.z[0] == 0xAB000020u);
  }
  {  // 3 argumentos: sem Z (legado) não faz depth test nem escreve Z
    Col c;
    Zb z;
    z.z[0] = 5;
    GsPixelPipe<Col, Zb> p{c, z};
    p.ztest = true;
    p.zwrite = true;
    p.zfunc = DepthFunc::Greater;
    p.put(0, 0, 0x01020304u);
    CHECK(c.p[0] == 0x01020304u);
    CHECK(z.z[0] == 5);
  }
  return TEST_RESULT();
}
