// src/gs/gpu_model.hpp
// Sink-modelo HOST dos tiers GPU (prova pixel a pixel): simula o
// contrato do sink deko3d do Switch sem GPU -- semeia buffers
// lineares cor/Z a partir da VRAM (upload), desenha o batch fora
// da VRAM, e materializa de volta so os pixels sujos
// (readback/merge). VRAM continua unica autoridade: pixel nao
// tocado pelo batch nao e reescrito, e o resultado tem que ser
// palavra a palavra identico ao caminho CPU (teste).
//
// Semantica replicada por tier (a mesma formula inteira do core,
// nao aproximacao float):
// - T1/T3 tri sem TME: fill_triangle + pipe (blend identidade,
//   atest Keep, z). Fog nao aplicado (core ignora FGE).
// - T3 tri TME indexado T4/T8: cobertura edge/top-left,
//   gradientes fixed-point com divisao truncada (u/v/z/cor),
//   wrap CLAMP (repeat/clamp/region clamp/region repeat),
//   paleta crua do snapshot do batch + apply_tfx por pixel
//   (flat = cor replicada nos vertices, gradiente zero: mesmo
//   resultado da paleta modulada cacheada da CPU), atest Keep,
//   blend identidade, z clamp 24 bits como o caminho direto.
// - T2 sprite const/texop CT32: cobertura centro+meio-pixel,
//   mapeamento UV com passo truncado + clamp no intervalo dos
//   vertices + wrap, apply_tfx, atest Keep, blend identidade,
//   z constante do 2o vertice.
// Textura e lida da VRAM no submit: feedback amostrado e recusado
// pelo classifier e nenhuma prim CPU/xfer cruza o batch sem
// flush, entao a leitura e a mesma que a CPU faria na prim.
//
// Limite honesto da prova: isto prova classificacao, conversao,
// batching, ordem/barreiras, seed/merge e a formula inteira do
// plano -- NAO prova o rasterizador do Tegra (cobertura subpixel,
// interpolacao float de UV/Z/cor, blend fixed-function). Isso e
// o gate A no Switch (CRC VRAM A/B por flag), antes de ligar
// qualquer tier fora de teste.
#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>
#include "gs/alpha_test.hpp"
#include "gs/depth.hpp"
#include "gs/gpu_draw.hpp"
#include "gs/clut.hpp"
#include "gs/gpu_sink_plan.hpp"
#include "gs/pixel_pipe.hpp"
#include "gs/psm_sink.hpp"
#include "gs/swizzle.hpp"
#include "gs/tfx.hpp"
#include "gs/vram.hpp"
#include "gs/zplane.hpp"

namespace ur::gs {

class GpuModelSink final : public GpuDrawSink {
 public:
  explicit GpuModelSink(Vram& vram) : vram_(vram) {}
  // Injecao de falha p/ provar fallback explicito (replay CPU).
  void set_fail_next(bool f) { fail_next_ = f; }
  // rt14: sonda dual C>128 simulada (-1/0/1, ver GpuDrawSink).
  void set_dual_c128_ok(int v) { dual_c128_ok_ = v; }
  int dual_c128_ok() const override { return dual_c128_ok_; }
  // rt70: modelo desenha blend pela pipe CPU exata = exact.
  void set_blend_exact_ok(int v) { blend_exact_ok_ = v; }
  int blend_exact_ok() const override { return blend_exact_ok_; }
  uint64_t submits = 0, submit_tris = 0, merged_px = 0, refused = 0;
  uint64_t submit_prims_by_tier[4] = {};

  bool submit(const GpuTriBatch& b) override {
    if (fail_next_) { fail_next_ = false; ++refused; return false; }
    // Feedback auto-cruzado: decode snapshot != amostra CPU
    // prim a prim; recusa p/ replay (mesma regra do sink).
    if (b.st.tme && (!b.tris.empty() || !b.sprites.empty())) {
      // Footprint do crop amostrado (plano gated), nao textura
      // inteira; paginas do bbox com altura do PSM dono (rt8:
      // CT16/Z16 pagina 64x64, o >>5 antigo errava a pagina).
      GpuDrawPlan plan;
      if (gpu_plan_from_batch_gated(b, plan) != GpuSinkRefusal::None &&
          !plan.texture.present) {
        ++refused;
        return false;
      }
      uint32_t lo, hi;
      gpu_tex_footprint_pages(plan.texture, lo, hi);
      const uint32_t fbw = std::max<uint32_t>(1, b.fbw);
      auto page_of = [&](uint32_t base, uint32_t psm, int32_t x,
                         int32_t y) {
        const int ph = (psm == sw::PSMCT16 || psm == sw::PSMCT16S ||
                        psm == sw::PSMZ16 || psm == sw::PSMZ16S)
                           ? 64 : 32;
        return base + uint32_t(std::max(0, y) / ph) * fbw +
               uint32_t(std::max(0, x) >> 6);
      };
      const uint32_t fb_lo = page_of(b.fbp, b.st.frame_psm, b.bx0, b.by0);
      const uint32_t fb_hi =
          page_of(b.fbp, b.st.frame_psm, b.bx1 - 1, b.by1 - 1) + 1;
      const uint32_t z_lo = page_of(b.zbp, b.zpsm, b.bx0, b.by0);
      const uint32_t z_hi =
          page_of(b.zbp, b.zpsm, b.bx1 - 1, b.by1 - 1) + 1;
      if ((lo < fb_hi && fb_lo < hi) || (lo < z_hi && z_lo < hi)) {
        ++refused;
        return false;
      }
    }
    ++submits;
    submit_tris += b.tris.size();
    if (b.st.tier >= 0 && b.st.tier < 4)
      submit_prims_by_tier[b.st.tier] += b.prims();
    const int x0 = std::max(0, b.bx0), y0 = std::max(0, b.by0);
    const int x1 = std::min(int(b.fbw) * 64, b.bx1);
    const int y1 = b.by1;
    if (x1 <= x0 || y1 <= y0) return true;  // fora do FB: nada a fazer
    const int w = x1 - x0, h = y1 - y0;
    std::vector<uint32_t> color(size_t(w) * h);
    DepthPlane depth(w, h, 0);
    const uint32_t fbw = std::max<uint32_t>(1, b.fbw);
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        const uint32_t raw = sw::read_px(
            vram_.data(), b.st.frame_psm, b.fbp * 32u, fbw,
            uint32_t(x0 + x), uint32_t(y0 + y));
        color[size_t(y) * w + x] =
            (b.st.frame_psm == sw::PSMCT16 ||
             b.st.frame_psm == sw::PSMCT16S)
                ? expand16(raw, Texa{})
            : b.st.frame_psm == sw::PSMCT24 ? (raw | 0x80000000u)
                                            : raw;
        depth.put(x, y, sw::read_px(vram_.data(), b.zpsm, b.zbp * 32u,
                                    fbw, uint32_t(x0 + x),
                                    uint32_t(y0 + y)));
      }
    struct DirtySink {
      std::vector<uint32_t>* px; std::vector<uint8_t>* dirty;
      int w, h, ox, oy;
      uint32_t get(int x, int y) const {
        x -= ox; y -= oy;
        return (x < 0 || y < 0 || x >= w || y >= h) ? 0
                                                    : (*px)[size_t(y) * w + x];
      }
      void put(int x, int y, uint32_t c) {
        x -= ox; y -= oy;
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        (*px)[size_t(y) * w + x] = c;
        (*dirty)[size_t(y) * w + x] = 1;
      }
    };
    struct OffsetDepth {
      DepthPlane* d; int ox, oy;
      uint32_t get(int x, int y) const { return d->get(x - ox, y - oy); }
      void put(int x, int y, uint32_t z) { d->put(x - ox, y - oy, z); }
    };
    std::vector<uint8_t> dirty(size_t(w) * h, 0);
    DirtySink sink{&color, &dirty, w, h, x0, y0};
    OffsetDepth dep{&depth, x0, y0};
    // Pipe por segmento (clamp/alpha/atest/z/scissor por prim,
    // log qhgu): batch legado sem segs usa o estado unico de st.
    auto seg_at = [&](const std::vector<GpuSegState>& v, size_t i) {
      if (i < v.size()) return v[i];
      GpuSegState g;
      g.clamp_reg = b.st.clamp_reg; g.alpha_reg = b.st.alpha_reg;
      g.test_reg = b.st.test_reg; g.scissor = b.scissor;
      g.abe = b.st.abe; g.pabe = b.st.pabe;
      g.colclamp = b.st.colclamp; g.atest = b.st.atest;
      g.atest_func = b.st.atest_func; g.atest_ref = b.st.atest_ref;
      g.ztest = b.ztest; g.zwrite = b.zwrite; g.zfunc = b.zfunc;
      g.tex_tfx = b.st.tex_tfx; g.tex_tcc = b.st.tex_tcc;
      return g;
    };
    auto pipe_for = [&](const GpuSegState& g) {
      AlphaTestConfig atest{};
      if (g.atest) {
        atest.enabled = true;
        atest.func = static_cast<AlphaTestFunc>(g.atest_func & 7u);
        atest.ref = uint8_t(g.atest_ref);
        atest.fail_action = static_cast<AlphaFailAction>(
            (g.test_reg >> 12) & 3u);  // dual-pass no sink (rt8)
      }
      return GsPixelPipe<DirtySink, OffsetDepth>{
          sink, dep, atest, g.abe, g.alpha_reg, g.pabe,
          g.colclamp, g.ztest, g.zwrite,
          static_cast<DepthFunc>(g.zfunc & 3u), b.st.fbmsk,
          zmax_for_zpsm(b.zpsm)};
    };
    bool any_zwrite = b.zwrite;
    for (size_t i = 0; i < b.tris.size(); ++i) {
      const GpuSegState g = seg_at(b.tri_segs, i);
      any_zwrite |= g.zwrite;
      auto pipe = pipe_for(g);
      if (b.st.tme) draw_tex_tri(pipe, b, b.tris[i], g);
      else
        fill_triangle(pipe, gpu_vertex_back(b.tris[i][0]),
                      gpu_vertex_back(b.tris[i][1]),
                      gpu_vertex_back(b.tris[i][2]), g.scissor);
    }
    for (size_t i = 0; i < b.sprites.size(); ++i) {
      const GpuSegState g = seg_at(b.sprite_segs, i);
      any_zwrite |= g.zwrite;
      auto pipe = pipe_for(g);
      draw_sprite(pipe, b, b.sprites[i], g);
    }
    // Merge: so pixel sujo volta p/ VRAM (cor CT32; Z com mascara
    // do zpsm via write_px, byte alto do Z24 preservado no destino).
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        if (!dirty[size_t(y) * w + x]) continue;
        ++merged_px;
        const uint32_t cval = color[size_t(y) * w + x];
        sw::write_px(vram_.data(), b.st.frame_psm, b.fbp * 32u, fbw,
                     uint32_t(x0 + x), uint32_t(y0 + y),
                     (b.st.frame_psm == sw::PSMCT16 ||
                      b.st.frame_psm == sw::PSMCT16S)
                         ? pack16(cval)
                         : cval);
        if (any_zwrite)
          sw::write_px(vram_.data(), b.zpsm, b.zbp * 32u, fbw,
                       uint32_t(x0 + x), uint32_t(y0 + y),
                       depth.get(x, y));
      }
    return true;
  }

 private:
  static int wrap_axis(uint64_t clamp, int v, int size, bool is_v) {
    const int mode = int((clamp >> (is_v ? 2 : 0)) & 3u);
    const int mn = int((clamp >> (is_v ? 24 : 4)) & 0x3FFu);
    const int mx = int((clamp >> (is_v ? 34 : 14)) & 0x3FFu);
    switch (mode) {
      case 1: return std::max(0, std::min(size - 1, v));
      case 2: return std::max(mn, std::min(mx, v));
      case 3: return (v & mn) | mx;
      default: return v & (size - 1);  // size = 1<<TW/TH, pow2
    }
  }
  static Rgba8 rgba_of(uint32_t p) {
    return Rgba8{uint8_t(p), uint8_t(p >> 8), uint8_t(p >> 16),
                 uint8_t(p >> 24)};
  }

  // Tri TME indexado: mesma aritmetica do draw_textured_tri direto
  // do core (gradientes truncados, origem no centro de (minx,miny)).
  template <class Pipe>
  void draw_tex_tri(Pipe& pipe, const GpuTriBatch& b,
                    const std::array<GpuVertex, 3>& t,
                    const GpuSegState& g) {
    const int64_t ax = t[0].fx, ay = t[0].fy, bx = t[1].fx, by = t[1].fy,
                  dx = t[2].fx, dy = t[2].fy;
    const int64_t denom = (by - dy) * (ax - dx) + (dx - bx) * (ay - dy);
    if (denom == 0) return;
    const Scissor sc = g.scissor;
    const int minx = std::max(sc.x0, int(std::min({ax, bx, dx}) >> 4));
    const int maxx = std::min(sc.x1 - 1, int((std::max({ax, bx, dx}) + 15) >> 4));
    const int miny = std::max(sc.y0, int(std::min({ay, by, dy}) >> 4));
    const int maxy = std::min(sc.y1 - 1, int((std::max({ay, by, dy}) + 15) >> 4));
    if (minx > maxx || miny > maxy) return;
    const int64_t gx1 = by - dy, gx2 = dy - ay, gy1 = dx - bx, gy2 = ax - dx;
    auto grad16 = [&](int64_t va, int64_t vb, int64_t vd) {
      return (gx1 * (va - vd) + gx2 * (vb - vd)) * 16 / denom; };
    auto grad16y = [&](int64_t va, int64_t vb, int64_t vd) {
      return (gy1 * (va - vd) + gy2 * (vb - vd)) * 16 / denom; };
    const int64_t gu_x = grad16(t[0].u16, t[1].u16, t[2].u16);
    const int64_t gu_y = grad16y(t[0].u16, t[1].u16, t[2].u16);
    const int64_t gv_x = grad16(t[0].v16, t[1].v16, t[2].v16);
    const int64_t gv_y = grad16y(t[0].v16, t[1].v16, t[2].v16);
    const int64_t za16 = int64_t(std::min(t[0].z, 0xFFFFFFu)) << 16;
    const int64_t zb16 = int64_t(std::min(t[1].z, 0xFFFFFFu)) << 16;
    const int64_t zd16 = int64_t(std::min(t[2].z, 0xFFFFFFu)) << 16;
    const bool need_z = pipe.ztest || pipe.zwrite;
    const int64_t gz_x = need_z ? grad16(za16, zb16, zd16) : 0;
    const int64_t gz_y = need_z ? grad16y(za16, zb16, zd16) : 0;
    const Rgba8 ca = rgba_of(t[0].rgba), cb = rgba_of(t[1].rgba),
                cd = rgba_of(t[2].rgba);
    const int64_t c0[4] = {int64_t(ca.r) << 16, int64_t(ca.g) << 16,
                           int64_t(ca.b) << 16, int64_t(ca.a) << 16};
    int64_t gc_x[4] = {}, gc_y[4] = {};
    if (b.st.iip) {
      const int64_t c1[4] = {int64_t(cb.r) << 16, int64_t(cb.g) << 16,
                             int64_t(cb.b) << 16, int64_t(cb.a) << 16};
      const int64_t c2[4] = {int64_t(cd.r) << 16, int64_t(cd.g) << 16,
                             int64_t(cd.b) << 16, int64_t(cd.a) << 16};
      for (int i = 0; i < 4; ++i) {
        gc_x[i] = grad16(c0[i], c1[i], c2[i]);
        gc_y[i] = grad16y(c0[i], c1[i], c2[i]);
      }
    }
    // Cobertura edge/top-left (conjunto exato do span analitico).
    Vertex v0 = gpu_vertex_back(t[0]), v1 = gpu_vertex_back(t[1]),
           v2 = gpu_vertex_back(t[2]);
    auto edge = [](const Vertex& p, const Vertex& q, int64_t px, int64_t py) {
      return int64_t(q.x - p.x) * (py - p.y) - int64_t(q.y - p.y) * (px - p.x);
    };
    int64_t area = edge(v0, v1, v2.x, v2.y);
    if (!area) return;
    if (area < 0) std::swap(v1, v2);
    auto tl = [](const Vertex& p, const Vertex& q) {
      const int32_t ddx = q.x - p.x, ddy = q.y - p.y;
      return (ddy == 0 && ddx > 0) || ddy < 0;
    };
    const bool t0 = tl(v1, v2), t1 = tl(v2, v0), t2 = tl(v0, v1);
    const int tex_w = 1 << std::min<uint32_t>(b.st.tex_tw, 10);
    const int tex_h = 1 << std::min<uint32_t>(b.st.tex_th, 10);
    const int64_t ox = int64_t(minx) * 16 + 8 - ax;
    const int64_t oy = int64_t(miny) * 16 + 8 - ay;
    auto at = [&](int64_t va, int64_t gx, int64_t gy) {
      return va + (gx * ox + gy * oy) / 16; };
    const int64_t u_row0 = at(t[0].u16, gu_x, gu_y);
    const int64_t v_row0 = at(t[0].v16, gv_x, gv_y);
    const int64_t z_row0 = at(za16, gz_x, gz_y);
    int64_t col_row0[4];
    for (int i = 0; i < 4; ++i)
      col_row0[i] = b.st.iip ? at(c0[i], gc_x[i], gc_y[i]) : c0[i];
    Clut clut_snap;
    for (int i = 0; i < 512; ++i) clut_snap.e[i] = b.st.clut[i];
    const Texa texa_snap{uint8_t(b.st.texa_ta0),
                         uint8_t(b.st.texa_ta1), b.st.texa_aem};
    const uint32_t tbw = std::max<uint32_t>(1, b.st.tex_tbw);
    for (int y = miny; y <= maxy; ++y) {
      const int ry = y - miny;
      const int64_t py = int64_t(y) * 16 + 8;
      int64_t u = u_row0 + gu_y * ry, v = v_row0 + gv_y * ry,
              z = z_row0 + gz_y * ry;
      int64_t col[4];
      for (int i = 0; i < 4; ++i) col[i] = col_row0[i] + gc_y[i] * ry;
      for (int x = minx; x <= maxx; ++x, u += gu_x, v += gv_x, z += gz_x,
           col[0] += gc_x[0], col[1] += gc_x[1], col[2] += gc_x[2],
           col[3] += gc_x[3]) {
        const int64_t px = int64_t(x) * 16 + 8;
        const int64_t w0 = edge(v1, v2, px, py), w1 = edge(v2, v0, px, py),
                      w2 = edge(v0, v1, px, py);
        if (!((w0 > 0 || (w0 == 0 && t0)) && (w1 > 0 || (w1 == 0 && t1)) &&
              (w2 > 0 || (w2 == 0 && t2))))
          continue;
        const uint32_t zz = z <= 0 ? 0u
                            : z >= (int64_t(0xFFFFFFu) << 16) ? 0xFFFFFFu
                                                              : uint32_t(z >> 16);
        const int iu = wrap_axis(g.clamp_reg, int(u >> 16), tex_w, false);
        const int iv = wrap_axis(g.clamp_reg, int(v >> 16), tex_h, true);
        const uint32_t pal = texel_rgba(
            vram_.data(), b.st.tex_psm, b.st.tex_tbp0, tbw,
            uint32_t(iu), uint32_t(iv), clut_snap, b.st.tex_csa,
            b.st.tex_cpsm, texa_snap);
        auto cl = [](int64_t vv) {
          const int32_t xx = int32_t(vv >> 16);
          return uint8_t(xx < 0 ? 0 : xx > 255 ? 255 : xx);
        };
        const Rgba8 vc{cl(col[0]), cl(col[1]), cl(col[2]), cl(col[3])};
        const uint32_t rgba =
            apply_tfx(pal, vc, uint8_t(g.tex_tfx), g.tex_tcc);
        pipe.put(x, y, rgba, zz);
      }
    }
  }

  // Sprite T2: mesma cobertura/mapeamento dos caminhos CPU
  // (fast/direto/generico concordam no subconjunto do tier).
  template <class Pipe>
  void draw_sprite(Pipe& pipe, const GpuTriBatch& b, const GpuSprite& sp,
                   const GpuSegState& g) {
    const int32_t ax = sp.v[0].fx, bx = sp.v[1].fx;
    const int32_t ay = sp.v[0].fy, by = sp.v[1].fy;
    const int32_t x0 = std::min(ax, bx), x1 = std::max(ax, bx);
    const int32_t y0 = std::min(ay, by), y1 = std::max(ay, by);
    auto cov_lo = [](int32_t v) { return int((v - 8 + 15) >> 4); };
    auto cov_hi = [](int32_t v) { return int((v + 8) >> 4); };
    const Scissor sc = g.scissor;
    const int cx0 = std::max(cov_lo(x0), sc.x0);
    const int cx1 = std::min(cov_hi(x1), sc.x1);
    const int cy0 = std::max(cov_lo(y0), sc.y0);
    const int cy1 = std::min(cov_hi(y1), sc.y1);
    if (cx0 >= cx1 || cy0 >= cy1) return;
    const uint32_t zval = sp.v[1].z;
    if (!b.st.tme) {
      for (int y = cy0; y < cy1; ++y)
        for (int x = cx0; x < cx1; ++x) pipe.put(x, y, sp.v[1].rgba, zval);
      return;
    }
    const int tex_w = 1 << std::min<uint32_t>(b.st.tex_tw, 10);
    const int tex_h = 1 << std::min<uint32_t>(b.st.tex_th, 10);
    const uint32_t tbw = std::max<uint32_t>(1, b.st.tex_tbw);
    // u por coluna: passo truncado acumulado (formula do core).
    const int64_t fw_u = std::max<int64_t>(1, int64_t(x1) - x0);
    const int64_t du_u =
        int64_t(sp.v[ax < bx ? 1 : 0].u16) - sp.v[ax < bx ? 0 : 1].u16;
    const int64_t step_u = du_u * 16 / fw_u;
    int64_t tu_acc = int64_t(sp.v[ax < bx ? 0 : 1].u16) +
        du_u * (int64_t(cx0) * 16 + 8 - (ax < bx ? ax : bx)) / fw_u;
    std::vector<uint32_t> u_table(size_t(cx1 - cx0));
    const int64_t u_lo = std::min(sp.v[0].u16, sp.v[1].u16);
    const int64_t u_hi = std::max(sp.v[0].u16, sp.v[1].u16);
    for (int x = cx0; x < cx1; ++x, tu_acc += step_u) {
      int64_t tu16 = tu_acc;
      if (u_hi > u_lo) tu16 = std::max<int64_t>(u_lo, std::min<int64_t>(u_hi - 1, tu16));
      u_table[size_t(x - cx0)] =
          uint32_t(wrap_axis(g.clamp_reg, int(tu16 >> 16), tex_w, false));
    }
    Clut clut_snap;
    for (int i = 0; i < 512; ++i) clut_snap.e[i] = b.st.clut[i];
    const Texa texa_snap{uint8_t(b.st.texa_ta0),
                         uint8_t(b.st.texa_ta1), b.st.texa_aem};
    const int64_t v_lo = std::min(sp.v[0].v16, sp.v[1].v16);
    const int64_t v_hi = std::max(sp.v[0].v16, sp.v[1].v16);
    const int64_t fh = std::max<int64_t>(1, int64_t(y1) - y0);
    const int64_t dv = int64_t(sp.v[ay < by ? 1 : 0].v16) -
                       sp.v[ay < by ? 0 : 1].v16;
    const int64_t v_start = sp.v[ay < by ? 0 : 1].v16;
    const int32_t y_top = ay < by ? ay : by;
    for (int y = cy0; y < cy1; ++y) {
      // tv16 = v_start + trunc(dv*fy/fh), fy = centro - topo (12.4):
      // forma fechada do VSpanAcc do core.
      int64_t tv16 = v_start + dv * (int64_t(y) * 16 + 8 - y_top) / fh;
      if (v_hi > v_lo) tv16 = std::max<int64_t>(v_lo, std::min<int64_t>(v_hi - 1, tv16));
      const uint32_t vv =
          uint32_t(wrap_axis(g.clamp_reg, int(tv16 >> 16), tex_h, true));
      for (int x = cx0; x < cx1; ++x) {
        const uint32_t uu = u_table[size_t(x - cx0)];
        uint32_t texel = texel_rgba(
            vram_.data(), b.st.tex_psm, b.st.tex_tbp0, tbw, uu, vv,
            clut_snap, b.st.tex_csa, b.st.tex_cpsm, texa_snap);
        if (b.st.tex_psm == sw::PSMCT24)  // sprite CPU: alfa FF
          texel = (texel & 0x00FFFFFFu) | 0xFF000000u;
        const uint32_t rgba = apply_tfx(texel, rgba_of(sp.v[1].rgba),
                                        uint8_t(g.tex_tfx), g.tex_tcc);
        pipe.put(x, y, rgba, zval);
      }
    }
  }

  Vram& vram_;
  bool fail_next_ = false;
  int dual_c128_ok_ = -1;
  int blend_exact_ok_ = 1;
};

}  // namespace ur::gs
