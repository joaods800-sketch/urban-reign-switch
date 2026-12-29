// src/gs/gpu_draw.hpp
// Plano de draw dos tiers GPU (gpu_classifier.hpp) + interface do
// sink que materializa o batch. Sem deko3d aqui: o sink do Switch
// (deko3d zlib, atras das flags gs_gpu_* default OFF) e o
// sink-modelo host (gpu_model.hpp, prova pixel a pixel) implementam
// a mesma interface. Contrato do sink (passo2 + RT residente):
// - submit() LEGADO devolve true SO se o batch foi materializado
//   de volta na VRAM unica (readback provado) antes de retornar;
//   false = core repete as prims no caminho CPU
//   (fallback explicito contado, nunca silencioso). Sink que so
//   sabe desenhar um tier (ex.: deko3d hoje so T1 opaco) TEM que
//   recusar batch de outro tier -- nunca desenhar ignorando
//   textura/blend/atest do plano.
// - submit_reason(batch, reason) + barrier(reason) = caminho RT
//   residente: true = batch ACEITO no RT (agregado, seed so em
//   epoch novo/expansao), materializado na proxima barreira real
//   (CpuPrim/Xfer/Materialize/FlagOff), que o core TEM que
//   entregar via barrier() MESMO com batch pendente vazio -- sem
//   isso o sink nao sabe que CPU/xfer tocou a VRAM e o RT viraria
//   segunda autoridade. StateChange/BatchFull NAO sao barreira
//   real: agregacao continua, sem seed/readback. Batch aceito e
//   perdido depois (fence timeout/watchdog na materializacao)
//   nao tem replay: sink conta lost_* e morre (fallback CPU
//   contado dali em diante), nunca finge sucesso.
// - Ordem: core so entrega batches em ordem de prim e faz flush
//   (barreira) antes de qualquer prim CPU/xfer/leitura de VRAM,
//   entao o sink nunca precisa reordenar contra o software.
//   HUD continua software: prim CPU (HUD) so roda apos a
//   barreira CpuPrim materializar+invalidar o RT.
// - HUD nunca chega aqui (classifier recusa FRAME CT24/Z16,
//   sprite indexado e blend real).
// - Fog/filtro: core CPU desenha FGE sem fog e amostra nearest
//   sem mip; sink tem que fazer o mesmo p/ ser pixel-identico
//   (fog/fogcol e TEX1 viajam no plano p/ o gate futuro).
#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <utility>
#include <vector>
#include "gs/raster.hpp"

namespace ur::gs {

// Vertice do plano GPU. x/y float sao EXATOS: coordenada GS e 12.4
// (inteiro/16), representavel sem erro em float; fx/fy guardam o
// 12.4 cru p/ replay CPU bit-identico se o sink recusar. u16/v16
// sao UV em 16.16 texel (mesma representacao do core; ST ja
// convertido com Q pelo core). fog = F do vertice (255 = sem fog).
struct GpuVertex {
  float x = 0, y = 0;    // pixels (12.4 / 16, exato)
  uint32_t rgba = 0;     // pack(Rgba8)
  uint32_t z = 0;        // Z cru do vertice (24/32 bits)
  int32_t fx = 0, fy = 0;  // 12.4 relativo ao XYOFFSET
  int32_t u16 = 0, v16 = 0;
  uint8_t fog = 255;
};
inline GpuVertex gpu_vertex(const Vertex& v) {
  return GpuVertex{float(v.x) / 16.0f, float(v.y) / 16.0f, pack(v.c),
                   v.z, v.x, v.y, 0, 0, 255};
}
inline GpuVertex gpu_vertex_uv(const Vertex& v, int32_t u16, int32_t v16,
                               uint8_t fog) {
  GpuVertex g = gpu_vertex(v);
  g.u16 = u16; g.v16 = v16; g.fog = fog;
  return g;
}
inline Vertex gpu_vertex_back(const GpuVertex& g) {
  return Vertex{g.fx, g.fy,
                Rgba8{uint8_t(g.rgba), uint8_t(g.rgba >> 8),
                      uint8_t(g.rgba >> 16), uint8_t(g.rgba >> 24)},
                g.z};
}

// Sprite do plano (T2): os 2 vertices crus (12.4 relativo, UV
// 16.16, cor/Z do 2o vertice mandam). Cobertura e mapeamento UV
// sao os do caminho CPU (centro de pixel + meio-pixel, passo
// truncado com clamp no intervalo) -- o sink/modelo replica a
// formula, nao aproxima com quad float.
struct GpuSprite {
  GpuVertex v[2];
};

// Estado completo do batch: tudo que o sink precisa p/ desenhar e
// tudo que o core precisa p/ replay CPU bit-identico se o sink
// recusar (registradores crus do contexto da prim).
struct GpuBatchState {
  int tier = 0;                 // 1/2/3 (gpu_classifier.hpp)
  uint32_t prim = 0;            // PRIM cru
  int ctx = 0;
  uint32_t fbp = 0, fbw = 1;    // FRAME (paginas)
  uint32_t frame_psm = 0;       // CT32/CT24/CT16/CT16S (rt7)
  uint32_t fbmsk = 0;           // replay restaura (classifier: 0)
  bool fba = false;             // idem (classifier recusa FBA)
  uint32_t zbp = 0, zpsm = 0x30;  // ZBUF (paginas, PSM completo)
  bool ztest = false, zwrite = false;
  uint32_t zfunc = 1;           // ztst efetivo
  uint64_t test_reg = 0, alpha_reg = 0;
  bool abe = false, pabe = false, colclamp = true;
  bool atest = false;           // atest ligado (fail=Keep nos tiers)
  uint32_t atest_func = 1, atest_ref = 0;
  bool fge = false;
  uint32_t fogcol = 0;
  bool tme = false, iip = false;
  uint32_t tex_psm = 0, tex_tbp0 = 0, tex_tbw = 1, tex_tw = 0, tex_th = 0;
  uint32_t tex_tfx = 0; bool tex_tcc = true;
  uint32_t tex_cbp = 0, tex_cpsm = 0, tex_csa = 0, tex_cld = 0;
  uint64_t clamp_reg = 0, tex1_reg = 0;
  uint32_t texa_ta0 = 0, texa_ta1 = 0x80; bool texa_aem = false;
  // CLUT assada no batch (indexado T3): snapshot do cache do core
  // na captura; CLUT recarregada depois nao muda este batch (a
  // chave de estado inclui a geracao de conteudo).
  bool clut_present = false;
  uint32_t clut[512] = {};
  Scissor scissor{0, 0, 0, 0};
};

// Estado por prim dentro do batch (segmento): campos que mudam
// quase toda prim no combate (log qhgu rt4: flush_state=514235
// p/ 701284 divertidos, batch ~1,3 prim -> refuse_small=515682
// e replay de 672297 prims) mas que o sink aplica como uniform/
// estado por draw. CLAMP (regiao do atlas por objeto), ALPHA
// identidade, TEST/atest, Z test/write/func, scissor e tfx/tcc
// viajam por prim; o batch so quebra em tier/FB/Z/textura/CLUT/
// texa/iip (state_key do classifier). Sink agrupa prims
// consecutivas de mesmo segmento num draw; replay CPU restaura
// o segmento de cada prim (bit-identico).
struct GpuSegState {
  uint64_t clamp_reg = 0, alpha_reg = 0, test_reg = 0, tex1_reg = 0;
  uint32_t fogcol = 0;
  Scissor scissor{0, 0, 0, 0};
  bool abe = false, fge = false;
  // rt11: PABE/COLCLAMP por prim (eram so do batch = 1a prim:
  // replay/blend de prim posterior usava o valor errado).
  bool pabe = false, colclamp = true;
  bool atest = false;
  uint32_t atest_func = 1, atest_ref = 0;
  bool ztest = false, zwrite = false;
  uint32_t zfunc = 1;
  uint32_t tex_tfx = 0;
  bool tex_tcc = true;
  // Sprite texturizado: formula UV exata da CPU por pixel
  // (rt7; antes so alinhado 1:1 desenhava, resto SpriteAlign).
  // u16(x) = clamp(spr_u_acc + (x-spr_x0)*spr_u_step, lo, hi-1)
  // v16(y): VSpanAcc fechado -- Q(y)=spr_v_q0+(y-spr_y0)*spr_v_q
  //   + (spr_v_r0+(y-spr_y0)*spr_v_r)/spr_v_fh, R(y)=resto,
  //   v16 = spr_v0 + Q(y) + (Q(y)<0 && R(y)!=0 ? 1 : 0),
  //   clamp [spr_v_lo, spr_v_hi-1]. Shader replica em int32
  //   (plano recusa SpriteAlign se passo estoura a faixa).
  bool spr_exact = false;
  int32_t spr_x0 = 0, spr_y0 = 0;
  int32_t spr_u_acc = 0, spr_u_step = 0, spr_u_lo = 0, spr_u_hi = 0;
  int32_t spr_v0 = 0, spr_v_q0 = 0, spr_v_r0 = 0, spr_v_q = 0;
  int32_t spr_v_r = 0, spr_v_fh = 1, spr_v_lo = 0, spr_v_hi = 0;
  bool operator==(const GpuSegState& o) const {
    return clamp_reg == o.clamp_reg && alpha_reg == o.alpha_reg &&
           test_reg == o.test_reg && tex1_reg == o.tex1_reg &&
           fogcol == o.fogcol && scissor.x0 == o.scissor.x0 &&
           scissor.y0 == o.scissor.y0 && scissor.x1 == o.scissor.x1 &&
           scissor.y1 == o.scissor.y1 && abe == o.abe &&
           fge == o.fge && pabe == o.pabe &&
           colclamp == o.colclamp && atest == o.atest &&
           atest_func == o.atest_func && atest_ref == o.atest_ref &&
           ztest == o.ztest && zwrite == o.zwrite &&
           zfunc == o.zfunc && tex_tfx == o.tex_tfx &&
           tex_tcc == o.tex_tcc && spr_exact == o.spr_exact &&
           spr_x0 == o.spr_x0 && spr_y0 == o.spr_y0 &&
           spr_u_acc == o.spr_u_acc && spr_u_step == o.spr_u_step &&
           spr_u_lo == o.spr_u_lo && spr_u_hi == o.spr_u_hi &&
           spr_v0 == o.spr_v0 && spr_v_q0 == o.spr_v_q0 &&
           spr_v_r0 == o.spr_v_r0 && spr_v_q == o.spr_v_q &&
           spr_v_r == o.spr_v_r && spr_v_fh == o.spr_v_fh &&
           spr_v_lo == o.spr_v_lo && spr_v_hi == o.spr_v_hi;
  }
  bool operator!=(const GpuSegState& o) const { return !(*this == o); }
};

// Batch = prims consecutivas elegiveis de mesmo state_key (um so
// tier/kind por batch: a chave inclui o tier). Nome historico
// GpuTriBatch mantido (sink deko3d consome); sprites do T2 vao em
// `sprites`, tris T1/T3 em `tris`. tri_segs/sprite_segs sao
// paralelos a tris/sprites (vazio = batch legado, estado unico
// em st).
struct GpuTriBatch {
  uint64_t state_key = 0;
  // Todas as prims do batch tem o mesmo feedback (gate quebra na
  // mudanca, nao por prim: log 5dyj rt5 flushava a cada prim
  // feedback -> batch de 1 -> refuse_small em tudo, submit=0).
  bool feedback = false;
  GpuBatchState st;
  // Espelhos do estado p/ compatibilidade com o sink T1:
  uint32_t fbp = 0, fbw = 1;
  uint32_t zbp = 0, zpsm = 0x30;
  bool ztest = false, zwrite = false;
  uint32_t zfunc = 1;
  Scissor scissor{0, 0, 0, 0};
  int32_t bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;  // uniao bbox clipado
  std::vector<std::array<GpuVertex, 3>> tris;
  std::vector<GpuSprite> sprites;
  std::vector<GpuSegState> tri_segs, sprite_segs;
  size_t prims() const { return tris.size() + sprites.size(); }
  bool empty() const { return tris.empty() && sprites.empty(); }
  void clear() {
    feedback = false;
    state_key = 0;
    tris.clear(); sprites.clear();
    tri_segs.clear(); sprite_segs.clear();
    bx0 = by0 = bx1 = by1 = 0;
    st = GpuBatchState{};
    fbp = 0; fbw = 1; zbp = 0; zpsm = 0x30;  // espelhos (B6)
    ztest = zwrite = false; zfunc = 1;
    scissor = Scissor{0, 0, 0, 0};
  }
  // Sincroniza espelhos a partir de st (core chama na captura).
  void sync_mirrors() {
    fbp = st.fbp; fbw = st.fbw; zbp = st.zbp; zpsm = st.zpsm;
    ztest = st.ztest; zwrite = st.zwrite; zfunc = st.zfunc;
    scissor = st.scissor;
  }
};

enum class GpuFlushReason : uint8_t {
  StateChange = 0,  // proxima prim elegivel tem outro estado
  CpuPrim,          // prim CPU intercalada (ordem)
  Xfer,             // upload/local-local le ou escreve VRAM
  Materialize,      // present/scanout/CLUT/reset: VRAM vai ser lida
  BatchFull,        // teto de prims por submit
  FlagOff,          // flag desligada/sink trocado com batch pendente
  Count
};
inline constexpr int kGpuFlushReasons = int(GpuFlushReason::Count);
inline const char* gpu_flush_name(GpuFlushReason r) {
  switch (r) {
    case GpuFlushReason::StateChange: return "state";
    case GpuFlushReason::CpuPrim: return "cpuprim";
    case GpuFlushReason::Xfer: return "xfer";
    case GpuFlushReason::Materialize: return "materialize";
    case GpuFlushReason::BatchFull: return "full";
    case GpuFlushReason::FlagOff: return "flagoff";
    default: return "?";
  }
}

// Teto por submit: grande o bastante p/ amortizar, pequeno p/
// readback nao virar frame inteiro. Survey (runs) decide ajuste.
inline constexpr size_t kGpuBatchMaxTris = 4096;

// Barreira real = VRAM vai ser lida/escrita fora do sink (prim
// CPU incl. HUD, xfer, present/scanout/CLUT, flag off/troca de
// sink): readback diferido materializa aqui. StateChange e
// BatchFull sao so fronteira de batch do core: o RT residente
// segue valido e o batch agrega sem seed/readback.
inline bool gpu_flush_is_real_barrier(GpuFlushReason r) {
  return r == GpuFlushReason::CpuPrim || r == GpuFlushReason::Xfer ||
         r == GpuFlushReason::Materialize ||
         r == GpuFlushReason::FlagOff;
}
// Apos materializar: Materialize (present/scanout/CLUT leem, nao
// escrevem) mantem o epoch valido e limpo (VRAM == RT); CpuPrim/
// Xfer/FlagOff invalidam, pois o que vem depois escreve VRAM sem
// o sink ver regiao/valor (HUD software incluso).
inline bool gpu_barrier_invalidates(GpuFlushReason r) {
  return r == GpuFlushReason::CpuPrim || r == GpuFlushReason::Xfer ||
         r == GpuFlushReason::FlagOff;
}
// rt14: overlap de ranges de paginas VRAM com wrap fisico &511.
// Range com comprimento >=512 cobre a VRAM inteira. Usado pelo
// gate exato de CLUT: cbp+2 paginas x bbox FB/Z do batch
// pendente (ranges exatos por linha), sem a faixa inteira do FB
// que materializava ~12x/present no log ssnl.
inline bool gpu_page_ranges_overlap(
    const std::vector<std::pair<uint32_t, uint32_t>>& ranges,
    uint32_t lo, uint32_t hi) {
  if (hi <= lo) return false;
  if (hi - lo >= 512u) return !ranges.empty();
  for (const auto& rg : ranges) {
    if (rg.second <= rg.first) continue;
    if (rg.second - rg.first >= 512u) return true;
    for (uint32_t pg = lo; pg < hi; ++pg) {
      const uint32_t dist = ((pg & 511u) - (rg.first & 511u)) & 511u;
      if (dist < rg.second - rg.first) return true;
    }
  }
  return false;
}

// Retangulo [x0,x1)x[y0,y1) em coords do FB (pixel GS = pixel RT).
struct GpuRect {
  int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  bool empty() const { return x1 <= x0 || y1 <= y0; }
  int64_t area() const {
    return empty() ? 0 : int64_t(x1 - x0) * (y1 - y0);
  }
  bool contains(GpuRect o) const {
    return o.empty() || (!empty() && x0 <= o.x0 && y0 <= o.y0 &&
                         x1 >= o.x1 && y1 >= o.y1);
  }
  GpuRect united(GpuRect o) const {
    if (empty()) return o;
    if (o.empty()) return *this;
    return GpuRect{x0 < o.x0 ? x0 : o.x0, y0 < o.y0 ? y0 : o.y0,
                   x1 > o.x1 ? x1 : o.x1, y1 > o.y1 ? y1 : o.y1};
  }
  bool operator==(const GpuRect& o) const {
    return x0 == o.x0 && y0 == o.y0 && x1 == o.x1 && y1 == o.y1;
  }
};

// Faixas de `need` fora de `have` (seed de expansao: so o que o
// epoch ainda nao tem valido). Max 4 (esq/dir/topo/base).
struct GpuRectStrips {
  GpuRect r[4];
  int n = 0;
  int64_t area() const {
    int64_t a = 0;
    for (int i = 0; i < n; ++i) a += r[i].area();
    return a;
  }
};
inline GpuRectStrips gpu_rect_minus(GpuRect need, GpuRect have) {
  GpuRectStrips out;
  if (need.empty()) return out;
  if (have.empty() || need.x1 <= have.x0 || have.x1 <= need.x0 ||
      need.y1 <= have.y0 || have.y1 <= need.y0) {
    out.r[out.n++] = need;
    return out;
  }
  if (need.x0 < have.x0)
    out.r[out.n++] = GpuRect{need.x0, need.y0,
                             have.x0 < need.x1 ? have.x0 : need.x1,
                             need.y1};
  if (have.x1 < need.x1)
    out.r[out.n++] = GpuRect{have.x1 > need.x0 ? have.x1 : need.x0,
                             need.y0, need.x1, need.y1};
  const int32_t ix0 = need.x0 > have.x0 ? need.x0 : have.x0;
  const int32_t ix1 = need.x1 < have.x1 ? need.x1 : have.x1;
  if (need.y0 < have.y0 && ix1 > ix0)
    out.r[out.n++] = GpuRect{ix0, need.y0, ix1,
                             have.y0 < need.y1 ? have.y0 : need.y1};
  if (have.y1 < need.y1 && ix1 > ix0)
    out.r[out.n++] = GpuRect{ix0, have.y1 > need.y0 ? have.y1 : need.y0,
                             ix1, need.y1};
  return out;
}


// --- Listas de retangulos (seed/merge so onde ha draw) ----------
// Log 02rt: batch aceito tinha ~20 tris espalhados, bbox uniao
// fullscreen, e seed+readback+merge pagavam 640x448 cor+depth
// (2,3MB, merge 57ms) por batch. A regiao que precisa de seed
// (dst lido) e de merge (dirty) e a uniao das bboxes dos tris,
// nao o retangulo envolvente. Listas com teto: acima dele
// colapsa p/ uniao (correto, so maior). Overlap em seed/merge e
// idempotente (mesmo valor fonte/RT), entao lista nao precisa
// ser disjunta; coalesce so p/ nao explodir.
inline constexpr size_t kGpuRectListCap = 1024;  // rt8: era 128 (uniao inventava gap)
inline int64_t gpu_rects_area(const std::vector<GpuRect>& rs) {
  int64_t a = 0;
  for (const GpuRect& r : rs) a += r.area();
  return a;
}
inline GpuRect gpu_rects_union(const std::vector<GpuRect>& rs) {
  GpuRect u{};
  for (const GpuRect& r : rs) u = u.united(r);
  return u;
}
// Retorna true se colapsou p/ uniao (aproximacao: gaps dentro da
// uniao nao estao na lista; chamador residente marca approx e
// seed/direct tratam com seguranca -- rt8, hazard do cap 128).
inline bool gpu_rects_add(std::vector<GpuRect>& rs, GpuRect r,
                          size_t cap = kGpuRectListCap) {
  if (r.empty()) return false;
  for (const GpuRect& e : rs)
    if (e.contains(r)) return false;
  rs.erase(std::remove_if(rs.begin(), rs.end(),
                          [&](const GpuRect& e) {
                            return r.contains(e);
                          }),
           rs.end());
  // Merge exato de vizinhos alinhados (tiras/quad rows do HUD e
  // do sprite const): uniao == soma, sem gap inventado.
  bool merged = true;
  while (merged) {
    merged = false;
    for (size_t i = 0; i < rs.size(); ++i) {
      const GpuRect e = rs[i];
      const bool same_x = e.x0 == r.x0 && e.x1 == r.x1 &&
                          e.y0 <= r.y1 && r.y0 <= e.y1;
      const bool same_y = e.y0 == r.y0 && e.y1 == r.y1 &&
                          e.x0 <= r.x1 && r.x0 <= e.x1;
      if (same_x || same_y) {
        r = r.united(e);
        rs.erase(rs.begin() + int(i));
        merged = true;
        break;
      }
    }
  }
  rs.push_back(r);
  (void)cap;  // B1 rt8: NUNCA colapsa p/ uniao (gap vira lixo
              // no merge); lista exata, readback em chunks.
  return false;
}
// Subtrai `cut` de cada retangulo (valid apos escrita CPU/xfer
// nas paginas tocadas: epoch sobrevive, seed so do subtraido).
// rt18 (log q7yw): barrier 56ms/p, ~555 barriers/p; a versao
// antiga alocava `out` e reconstruia a lista mesmo com cut
// disjunto de tudo. Sem overlap = sem alocacao/sem troca.
inline bool gpu_rects_overlap(GpuRect a, GpuRect b) {
  return !a.empty() && !b.empty() && a.x0 < b.x1 && b.x0 < a.x1 &&
         a.y0 < b.y1 && b.y0 < a.y1;
}
inline void gpu_rects_subtract(std::vector<GpuRect>& rs, GpuRect cut) {
  if (cut.empty() || rs.empty()) return;
  bool any = false;
  for (const GpuRect& r : rs)
    if (gpu_rects_overlap(r, cut)) { any = true; break; }
  if (!any) return;
  std::vector<GpuRect> out;
  out.reserve(rs.size() + 4);
  for (const GpuRect& r : rs) {
    if (!gpu_rects_overlap(r, cut)) { out.push_back(r); continue; }
    const GpuRectStrips st = gpu_rect_minus(r, cut);
    for (int i = 0; i < st.n; ++i) out.push_back(st.r[i]);
  }
  rs.swap(out);
}
// Partes de `need` fora de todos os `have` (seed que falta).
// rt18: have disjunto nao aloca next nem varre cur de novo
// (seed_strips era 19ms/p com valid de ate 668 rects).
inline std::vector<GpuRect> gpu_rect_minus_list(
    GpuRect need, const std::vector<GpuRect>& have) {
  std::vector<GpuRect> cur;
  if (!need.empty()) cur.push_back(need);
  std::vector<GpuRect> next;
  for (const GpuRect& h : have) {
    if (cur.empty()) break;
    bool any = false;
    for (const GpuRect& r : cur)
      if (gpu_rects_overlap(r, h)) { any = true; break; }
    if (!any) continue;
    next.clear();
    next.reserve(cur.size() + 3);
    for (const GpuRect& r : cur) {
      if (!gpu_rects_overlap(r, h)) { next.push_back(r); continue; }
      const GpuRectStrips st = gpu_rect_minus(r, h);
      for (int i = 0; i < st.n; ++i) next.push_back(st.r[i]);
    }
    cur.swap(next);
  }
  // rt10b (bloqueio GPT): NUNCA colapsa p/ uniao. Uniao de
  // strips fragmentadas inclui gaps validos/dirty: seed da
  // uniao sobrescreve dirty GPU com VRAM velha e fallback
  // frame-uniao(valid) deixa gap velho no RT (tela errada).
  // Lista exata sempre; quem emite copies chunka por
  // contagem+bytes de cmd (gpu_cmd_rect_chunk_end). Strips
  // sao disjuntas, area total <= need (staging cabe).
  return cur;
}
// rt10: coalesce EXATO (vizinhos alinhados adjacentes/sobrepostos
// viram um rect; conjunto de pixels identico, sem gap). Usado
// p/ teto de comandos de seed/direct sem mudar semantica.
// rt18: ordena e funde faixas alinhadas em 2 passadas
// O(n log n); a versao via gpu_rects_add era O(n^2) com erase
// por merge (strips ate 434 no q7yw). So funde mesma faixa
// y0/y1 (depois x0/x1) com overlap/toque: uniao == soma, o
// conjunto de pixels nao muda (oraculo rt18).
inline std::vector<GpuRect> gpu_rects_coalesce(
    std::vector<GpuRect> rs) {
  rs.erase(std::remove_if(rs.begin(), rs.end(),
                          [](const GpuRect& r) { return r.empty(); }),
           rs.end());
  if (rs.size() < 2) return rs;
  auto merge_pass = [](std::vector<GpuRect>& v, bool horizontal) {
    std::sort(v.begin(), v.end(),
              [horizontal](const GpuRect& a, const GpuRect& b) {
                if (horizontal) {
                  if (a.y0 != b.y0) return a.y0 < b.y0;
                  if (a.y1 != b.y1) return a.y1 < b.y1;
                  return a.x0 < b.x0;
                }
                if (a.x0 != b.x0) return a.x0 < b.x0;
                if (a.x1 != b.x1) return a.x1 < b.x1;
                return a.y0 < b.y0;
              });
    std::vector<GpuRect> out;
    out.reserve(v.size());
    for (const GpuRect& r : v) {
      if (!out.empty()) {
        GpuRect& e = out.back();
        const bool same_band = horizontal
            ? (e.y0 == r.y0 && e.y1 == r.y1 && r.x0 <= e.x1)
            : (e.x0 == r.x0 && e.x1 == r.x1 && r.y0 <= e.y1);
        if (same_band) {
          if (horizontal) e.x1 = std::max(e.x1, r.x1);
          else e.y1 = std::max(e.y1, r.y1);
          continue;
        }
      }
      out.push_back(r);
    }
    v.swap(out);
  };
  merge_pass(rs, true);
  merge_pass(rs, false);
  merge_pass(rs, true);
  return rs;
}
inline bool gpu_rects_cover(const std::vector<GpuRect>& have,
                            GpuRect need) {
  return gpu_rect_minus_list(need, have).empty();
}
// rt10b: orcamento de BYTES do cmdbuf (bloqueio GPT: teto so
// por contagem nao prova caber no slot). Estimativa
// conservadora por comando deko3d; slot = 256KB, budget
// 192KB deixa margem p/ estado/barreiras/bind nao contados.
inline constexpr uint32_t kGpuCmdCopyBytes = 256;
inline constexpr uint32_t kGpuCmdDrawBytes = 1024;
inline constexpr uint32_t kGpuCmdOverheadBytes = 8192;
inline constexpr uint32_t kGpuCmdBudgetBytes = 192 * 1024;
inline constexpr uint32_t gpu_cmd_estimate_bytes(size_t copies,
                                                 size_t draws) {
  return kGpuCmdOverheadBytes +
         uint32_t(copies) * kGpuCmdCopyBytes +
         uint32_t(draws) * kGpuCmdDrawBytes;
}
// Fim exclusivo do chunk de rects/copy respeitando contagem
// E bytes estimados; sempre avanca >=1.
inline size_t gpu_cmd_rect_chunk_end(size_t total, size_t begin,
                                     size_t cap_count,
                                     uint32_t byte_budget) {
  size_t i = begin;
  while (i < total) {
    const size_t n = i - begin + 1;
    if (i > begin &&
        (n > cap_count ||
         gpu_cmd_estimate_bytes(n, 0) > byte_budget))
      break;
    ++i;
  }
  return i;
}

// rt16: escrita CPU/xfer/replay como retangulo EXATO por plano
// (bbox n scissor do prim, dst do xfer). base em paginas, fbw em
// unidades de 64px, psm do plano escrito. Subtract do valid usa
// o retangulo (gpu_rects_subtract) SO no epoch cujo plano casa
// (base+fbw+psm, familia CT32/CT24 = mesmo enderecamento); sem
// casamento mantem a subtracao por celula de pagina 64x32/64,
// que invalidava a pagina inteira por escrita de poucos px
// (log 57kd subpx=639k/p=2,23x frame, seed/readback em ciclo).
// Z24 nao casa CT24: zx=0x18 muda o mapa palavra<->pixel.
struct GpuWriteRect {
  uint32_t base = 0, fbw = 1, psm = 0;
  GpuRect rect{};
};
// rt68 A: classe da escrita seguinte (cobertura exata so
// xfer dir0/sprite/const-fill/clear retangular; bbox de
// triangulo NUNCA e cobertura).
enum class GpuRt68WriteKind : uint8_t {
  Unknown = 0, XferDir0, SpriteRect, ConstFillRect, ClearRect,
  TriangleBbox,
  // rt70: xfer local->local (dir2): dst retangular exato nao
  // e lido (leitura e o src, em read_ranges separado). Dst
  // subtrai dirty exato como write-only; src que cruza dirty
  // segue hazard de leitura real (materializa clip do src).
  XferLocalLocal,
};
inline bool gpu_write_rect_matches_plane(const GpuWriteRect& wr,
                                         uint32_t base, uint32_t fbw,
                                         uint32_t psm) {
  if (wr.rect.empty() || wr.base != base ||
      std::max<uint32_t>(1, wr.fbw) != std::max<uint32_t>(1, fbw))
    return false;
  if (wr.psm == psm) return true;
  const bool a32 = wr.psm == 0x00u || wr.psm == 0x01u;  // CT32/CT24
  const bool b32 = psm == 0x00u || psm == 0x01u;
  return a32 && b32;
}
// rt16b (bloqueador revisao): casar base/fbw/psm NAO basta p/
// exato. Pagina fisica e &511: rect fora do ciclo canonico do
// plano (col>=fbw ou row*fbw+col>=512) aliasa OUTRA celula do
// epoch (ex.: xfer dsay=1664 fbw=10 CT32 rect {0,1664,64,1696}
// = pagina 520&511=8 = celula epoch x512-576 y0-32; exato
// subtraia so o rect longe do valid e a celula ficava stale).
// Exato so dentro do ciclo sem alias: x em [0,fbw*64) e toda
// pagina row*fbw+col < 512 (base wrap nao importa: (base+p)
// &511 e bijecao p/ p em [0,512)). Fora disso o rect cai no
// caminho nao-casado: celula inteira &511 nos dois planos.
// T8/T4 (pagina 128 larga, stride fbw/2) nunca exato aqui.
inline bool gpu_write_rect_in_alias_free_cycle(
    const GpuWriteRect& wr, uint32_t fbw, uint32_t psm) {
  const GpuRect& r = wr.rect;
  if (r.empty() || r.x0 < 0 || r.y0 < 0) return false;
  if (wr.psm == 0x13u || wr.psm == 0x14u || psm == 0x13u ||
      psm == 0x14u)
    return false;
  const int64_t w = std::max<uint32_t>(1, fbw);
  if (int64_t(r.x1) > w * 64) return false;
  const int64_t ph = (psm == 0x02u || psm == 0x0Au ||
                      psm == 0x32u || psm == 0x3Au) ? 64 : 32;
  const int64_t row1 = int64_t(r.y1 - 1) / ph;
  const int64_t col1 = int64_t(r.x1 - 1) >> 6;
  return row1 * w + col1 < 512;
}
inline bool gpu_write_rect_exact_for_plane(const GpuWriteRect& wr,
                                           uint32_t base,
                                           uint32_t fbw,
                                           uint32_t psm) {
  return gpu_write_rect_matches_plane(wr, base, fbw, psm) &&
         gpu_write_rect_in_alias_free_cycle(wr, fbw, psm);
}

// Paginas fisicas (&511) de um GpuWriteRect na geometria do
// psm dele (T8 128x64/T4 128x128 stride fbw/2, CT16/Z16 64x64,
// resto 64x32; base alinhada a pagina, sem spill).
inline void gpu_write_rect_pages(const GpuWriteRect& wr,
                                 std::vector<uint32_t>& out) {
  if (wr.rect.empty()) return;
  uint32_t page_w = 64, page_h = 32, stride = std::max(1u, wr.fbw);
  if (wr.psm == 0x13u) { page_w = 128; page_h = 64; stride = std::max(1u, wr.fbw >> 1); }
  else if (wr.psm == 0x14u) { page_w = 128; page_h = 128; stride = std::max(1u, wr.fbw >> 1); }
  else if (wr.psm == 0x02u || wr.psm == 0x0Au || wr.psm == 0x32u ||
           wr.psm == 0x3Au) page_h = 64;
  const GpuRect& r = wr.rect;
  const uint32_t c0 = uint32_t(std::max(0, r.x0)) / page_w;
  const uint32_t c1 = uint32_t(std::max(1, r.x1) - 1) / page_w;
  const uint32_t r0 = uint32_t(std::max(0, r.y0)) / page_h;
  const uint32_t r1 = uint32_t(std::max(1, r.y1) - 1) / page_h;
  for (uint32_t row = r0; row <= r1; ++row)
    for (uint32_t col = c0; col <= c1; ++col)
      out.push_back((wr.base + row * stride + col) & 511u);
}

// Estado puro do RT residente (host-testavel; o sink deko3d e o
// dono dos pixels, isto e so a contabilidade de epoch/regiao).
// Chave COMPLETA do epoch: fbp/fbw/zbp/zpsm (FRAME e CT32 por
// contrato do classifier; fbw entra porque muda o swizzle e a
// largura do RT). Troca de chave com dirty pendente exige
// materializar o epoch velho antes (sink faz, contado).
// color_valid/depth_valid = regiao onde RT == VRAM (semeada ou
// escrita full-cover); dirty/dirty_z = regiao desenhada ainda
// nao materializada. Seed so acontece p/ need fora de *_valid.
struct GpuResidentState {
  bool key_valid = false;
  uint32_t fbp = 0, fbw = 1, zbp = 0, zpsm = 0x30;
  uint32_t frame_psm = 0;  // seed/merge do epoch (rt7)
  uint64_t epoch = 0;  // sobe a cada invalidacao/troca de chave
  GpuRect color_valid{}, depth_valid{};  // unioes (telemetria)
  GpuRect dirty{}, dirty_z{};
  // Listas autoritativas: seed/merge/hit usam estas, nao a uniao.
  std::vector<GpuRect> color_valid_rects, depth_valid_rects;
  std::vector<GpuRect> dirty_rects, dirty_z_rects;
  // Lista colapsou p/ uniao (cap): gaps nao sao valid/dirty de
  // verdade. Seed trata valid approx como vazio, direct cai p/
  // scanout se dirty approx, materialize semeia gaps do dirty.
  bool color_valid_approx = false, depth_valid_approx = false;
  bool dirty_approx = false, dirty_z_approx = false;

  bool key_matches(uint32_t f, uint32_t w, uint32_t z,
                   uint32_t zp, uint32_t fpsm = 0) const {
    return key_valid && fbp == f && fbw == w && zbp == z &&
           zpsm == zp && frame_psm == fpsm;
  }
  bool has_dirty() const { return !dirty.empty() || !dirty_z.empty(); }
  // rt10: maior lista (dirty/valid) -- teto no sink materializa
  // e limpa valid antes da explosao quadratica (crash kgtk:
  // listas sem teto, gpu_rects_add ignora cap de proposito).
  size_t max_rect_list() const {
    size_t m = color_valid_rects.size();
    m = std::max(m, depth_valid_rects.size());
    m = std::max(m, dirty_rects.size());
    m = std::max(m, dirty_z_rects.size());
    return m;
  }
  // Apos materializar tudo: valid limpo forca re-seed da VRAM
  // (autoridade) e zera o custo das listas. Dirty ja limpo.
  void clear_valid() {
    color_valid = depth_valid = GpuRect{};
    color_valid_rects.clear(); depth_valid_rects.clear();
    color_valid_approx = depth_valid_approx = false;
  }
  // Comeca epoch novo p/ a chave (chamador materializou o velho).
  void clear_rects() {
    color_valid = depth_valid = dirty = dirty_z = GpuRect{};
    color_valid_rects.clear(); depth_valid_rects.clear();
    dirty_rects.clear(); dirty_z_rects.clear();
    color_valid_approx = depth_valid_approx = false;
    dirty_approx = dirty_z_approx = false;
  }
  void begin_epoch(uint32_t f, uint32_t w, uint32_t z, uint32_t zp,
                   uint32_t fpsm = 0) {
    key_valid = true;
    fbp = f; fbw = w; zbp = z; zpsm = zp; frame_psm = fpsm;
    clear_rects();
    ++epoch;
  }
  void invalidate() {
    key_valid = false;
    clear_rects();
    ++epoch;
  }
  // Draw aceito sobre `region` (bbox n scissor n FB): cor fica
  // valida na regiao (seed garantido pelo sink ou full-cover) e
  // suja ate materializar; depth idem quando depth_ensured
  // (semeado/full-cover) e dirty_z so se zwrite.
  void note_draw(GpuRect region, bool depth_ensured, bool zwrite) {
    note_draw_rects(&region, 1, depth_ensured, zwrite);
  }
  // Sub-retangulos (bboxes dos tris): valid/dirty so neles. Pixel
  // fora deles no RT continua lixo e NUNCA volta p/ VRAM (merge
  // le dirty_rects) nem conta como hit p/ draw futuro.
  void note_draw_rects(const GpuRect* rs, size_t n,
                       bool depth_ensured, bool zwrite,
                       bool color_written = true) {
    for (size_t i = 0; i < n; ++i) {
      // rt71: seg color_mask=0 (ZbOnly/fbmsk) nao escreve cor:
      // marcar valid/dirty fazia seed pular e exact ler lixo.
      if (color_written) {
        color_valid = color_valid.united(rs[i]);
        dirty = dirty.united(rs[i]);
        color_valid_approx |= gpu_rects_add(color_valid_rects, rs[i]);
        dirty_approx |= gpu_rects_add(dirty_rects, rs[i]);
      }
      if (depth_ensured) {
        depth_valid = depth_valid.united(rs[i]);
        depth_valid_approx |=
            gpu_rects_add(depth_valid_rects, rs[i]);
      }
      if (zwrite) {
        dirty_z = dirty_z.united(rs[i]);
        dirty_z_approx |= gpu_rects_add(dirty_z_rects, rs[i]);
      }
    }
  }
  // Materializacao provada (readback+merge): dirty limpa; epoch
  // segue valido (keep) ou invalida conforme a barreira.
  void after_materialize(bool keep_epoch) {
    dirty = dirty_z = GpuRect{};
    dirty_rects.clear(); dirty_z_rects.clear();
    dirty_approx = dirty_z_approx = false;
    if (!keep_epoch) invalidate();
  }
  // Escrita CPU/xfer nas paginas [lo,hi): subtrai os retangulos
  // de pagina do valid (cor e/ou depth conforme a base). Epoch
  // e dirty sobrevivem; proximo seed repoe so o subtraido da
  // VRAM ja escrita (rt8: HUD/xfer nao matam mais a residencia).
  // Retorna px subtraidos (telemetria). Pagina CT16/Z16 = 64x64,
  // resto 64x32; pagina p da base = col p%fbw, row p/fbw.
  int64_t subtract_write_pages(
      const std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
    return subtract_write_exact(ranges, nullptr, 0, nullptr);
  }
  // rt16: page_ranges = paginas de escritas SEM rect exato
  // (celula inteira subtrai nos dois planos); rects = escritas
  // exatas por plano. Plano que casa um rect subtrai so o
  // retangulo dele; as paginas desse rect ainda subtraem
  // celula no OUTRO plano e em epoch que nao casa (alias FB/Z
  // e epoch vizinho nunca ficam stale). Quem chama particiona:
  // pagina de escrita sem rect nunca some da lista por cruzar
  // pagina de rect de outra fonte (refuse_fine particiona por
  // fonte; barreira deriva do touch de fonte unica do core).
  // rt16b: casado fora do ciclo sem alias (wrap &511) tambem
  // e nao-casado (celula); exato so em
  // gpu_write_rect_exact_for_plane. Vale p/ cpu-prim, refuse
  // e xfer: todos funilam aqui via subtract_valid_all.
  // exact_px_out = px subtraidos pelo caminho exato.
  int64_t subtract_write_exact(
      const std::vector<std::pair<uint32_t, uint32_t>>& page_ranges,
      const GpuWriteRect* rects, size_t n_rects,
      int64_t* exact_px_out) {
    if (exact_px_out) *exact_px_out = 0;
    if (!key_valid) return 0;
    // rt68: valid vazio nao paga paginas de rect (barreira
    // quente, log rt67 barrier_us54,76s cumulativo).
    if (color_valid_rects.empty() && depth_valid_rects.empty())
      return 0;
    bool written[512] = {};
    for (const auto& rg : page_ranges) {
      if (rg.second <= rg.first) continue;
      const uint32_t n = std::min<uint32_t>(rg.second - rg.first, 512u);
      for (uint32_t i = 0; i < n; ++i)
        written[(rg.first + i) & 511u] = true;
    }
    // Paginas de cada rect (geometria do psm do rect).
    std::vector<std::vector<uint32_t>> rect_pages(n_rects);
    for (size_t i = 0; i < n_rects; ++i)
      gpu_write_rect_pages(rects[i], rect_pages[i]);
    int64_t px = 0;
    const uint32_t w = std::max<uint32_t>(1, fbw);
    auto sub = [&](std::vector<GpuRect>& valid, bool& approx,
                   uint32_t base, uint32_t psm) {
      if (valid.empty()) return;
      const int32_t ph = (psm == 0x02u || psm == 0x0Au ||
                          psm == 0x32u || psm == 0x3Au) ? 64 : 32;
      // Celulas: escritas sem rect + rects que nao casam este
      // plano OU casam fora do ciclo sem alias (rt16b: alias
      // fisico &511 p/ outra celula do epoch). Rect exato entra
      // pelo retangulo; as paginas dele ainda subtraem celula
      // valid NAO-canonica (col>=fbw ou pagina>=512) que aliasa
      // a mesma pagina fisica -- a canonica e a do proprio rect.
      bool cell[512];
      std::memcpy(cell, written, sizeof(cell));
      bool alias_cell[512] = {};
      bool has_exact = false;
      for (size_t i = 0; i < n_rects; ++i) {
        if (gpu_write_rect_exact_for_plane(rects[i], base, w,
                                           psm)) {
          has_exact = true;
          for (uint32_t pg : rect_pages[i])
            alias_cell[pg & 511u] = true;
        } else {
          for (uint32_t pg : rect_pages[i]) cell[pg & 511u] = true;
        }
      }
      // rt18: prefixo de paginas escritas p/ pular rect valid
      // cujo intervalo de paginas nao cruza escrita (barrier
      // q7yw: 548 skips/p pagavam varredura celula a celula).
      // Intervalo e superconjunto (gaps de stride inclusos):
      // pular so quando nem o superconjunto cruza -- seguro.
      int cell_prefix[513] = {};
      int alias_prefix[513] = {};
      for (int i = 0; i < 512; ++i) {
        cell_prefix[i + 1] = cell_prefix[i] + (cell[i] ? 1 : 0);
        alias_prefix[i + 1] =
            alias_prefix[i] + (alias_cell[i] ? 1 : 0);
      }
      auto pages_hit = [&](const int* prefix, uint32_t lo,
                           uint32_t hi) {
        if (hi <= lo) return false;
        if (hi - lo >= 512u) return prefix[512] > 0;
        const uint32_t a = lo & 511u, b = a + (hi - lo);
        if (b <= 512u) return prefix[b] - prefix[a] > 0;
        return prefix[512] - prefix[a] + prefix[b - 512u] > 0;
      };
      // rt68: sem hit de celula/alias/exato, valid nao e
      // reconstruido (area 3x + out + coalesce eram custo
      // puro nas barreiras disjuntas). Scan usa o mesmo
      // superconjunto de paginas do loop abaixo: pular so
      // quando nem ele cruza -- resultado identico.
      {
        bool any_hit = false;
        for (const GpuRect& r : valid) {
          if (r.empty()) continue;
          const int32_t c0 = std::max(0, r.x0) >> 6;
          const int32_t c1 = (std::max(1, r.x1) - 1) >> 6;
          const int32_t r0 = std::max(0, r.y0) / ph;
          const int32_t r1 = (std::max(1, r.y1) - 1) / ph;
          const uint32_t plo =
              base + uint32_t(std::max(0, r0)) * w +
              uint32_t(std::max(0, c0));
          const uint32_t phi =
              base + uint32_t(std::max(0, r1)) * w +
              uint32_t(std::max(0, c1)) + 1u;
          const bool canonical_rect =
              c0 >= 0 && uint32_t(c1) < w &&
              base + uint32_t(std::max(0, r1)) * w +
                      uint32_t(c1) <
                  512u;
          if (pages_hit(cell_prefix, plo, phi) ||
              (!canonical_rect &&
               pages_hit(alias_prefix, plo, phi))) {
            any_hit = true;
            break;
          }
          if (has_exact)
            for (size_t i = 0; i < n_rects; ++i)
              if (gpu_write_rect_exact_for_plane(rects[i], base,
                                                 w, psm) &&
                  gpu_rects_overlap(r, rects[i].rect)) {
                any_hit = true;
                break;
              }
          if (any_hit) break;
        }
        if (!any_hit) return;
      }
      const int64_t before = gpu_rects_area(valid);
      std::vector<GpuRect> out;
      out.reserve(valid.size() + 4);
      for (const GpuRect& r : valid) {
        if (r.empty()) continue;
        const int32_t c0 = std::max(0, r.x0) >> 6;
        const int32_t c1 = (std::max(1, r.x1) - 1) >> 6;
        const int32_t r0 = std::max(0, r.y0) / ph;
        const int32_t r1 = (std::max(1, r.y1) - 1) / ph;
        const uint32_t plo =
            base + uint32_t(std::max(0, r0)) * w +
            uint32_t(std::max(0, c0));
        const uint32_t phi =
            base + uint32_t(std::max(0, r1)) * w +
            uint32_t(std::max(0, c1)) + 1u;
        const bool canonical_rect =
            c0 >= 0 && uint32_t(c1) < w &&
            base + uint32_t(std::max(0, r1)) * w +
                    uint32_t(c1) <
                512u;
        if (!pages_hit(cell_prefix, plo, phi) &&
            (canonical_rect ||
             !pages_hit(alias_prefix, plo, phi))) {
          out.push_back(r);
          continue;
        }
        std::vector<GpuRect> pieces{r};
        for (int32_t row = r0; row <= r1 && !pieces.empty(); ++row)
          for (int32_t col = c0; col <= c1 && !pieces.empty(); ++col) {
            const uint32_t pg =
                (base + uint32_t(row) * w + uint32_t(col)) & 511u;
            const bool canonical =
                uint32_t(col) < w &&
                uint32_t(row) * w + uint32_t(col) < 512u;
            if (!cell[pg] && (canonical || !alias_cell[pg]))
              continue;
            gpu_rects_subtract(
                pieces, GpuRect{col * 64, row * ph,
                                (col + 1) * 64, (row + 1) * ph});
          }
        out.insert(out.end(), pieces.begin(), pieces.end());
      }
      valid.swap(out);
      if (has_exact) {
        const int64_t before_exact = gpu_rects_area(valid);
        for (size_t i = 0; i < n_rects; ++i)
          if (gpu_write_rect_exact_for_plane(rects[i], base, w,
                                             psm))
            gpu_rects_subtract(valid, rects[i].rect);
        if (exact_px_out)
          *exact_px_out += before_exact - gpu_rects_area(valid);
      }
      // rt18: subtract fragmenta valid (q7yw max 668); coalesce
      // exato quando a lista cresce, p/ barrier/seed seguintes
      // nao pagarem O(n^2) sobre fragmentos alinhados.
      if (valid.size() > 96) valid = gpu_rects_coalesce(valid);
      px += before - gpu_rects_area(valid);
      if (valid.empty()) approx = false;
    };
    sub(color_valid_rects, color_valid_approx, fbp, frame_psm);
    sub(depth_valid_rects, depth_valid_approx, zbp, zpsm);
    return px;
  }
};

// rt23: modo do direct present. Live = RT vivo (fase completa
// ou sem held); SnapshotLive = RT vivo + copia p/ held GPU do
// frame completo; Held = held GPU do ultimo frame completo
// (fase de desenho: RT vivo e frame parcial, nunca vai a tela).
enum class GpuDirectPresentMode : int {
  Live = 0, SnapshotLive = 1, Held = 2
};

struct GpuDrawSink {
  virtual ~GpuDrawSink() = default;
  // Legado sincrono: true = materializado na VRAM ao retornar;
  // false = core faz replay CPU. Sem barrier() do core, o sink
  // TEM que invalidar o epoch aqui (CPU pode escrever entre
  // submits sem avisar).
  virtual bool submit(const GpuTriBatch& batch) = 0;
  // Caminho residente: batch agrega no RT; barreira real
  // materializa antes de retornar. Default = legado (sink-modelo
  // host materializa sempre, semantica identica).
  virtual bool submit_reason(const GpuTriBatch& batch,
                             GpuFlushReason /*reason*/) {
    return submit(batch);
  }
  // Barreira sem batch pendente (core chama mesmo com batch
  // vazio). false = materializacao falhou e trabalho aceito foi
  // perdido (contado no sink; nao ha replay possivel).
  virtual bool barrier(GpuFlushReason /*reason*/) { return true; }
  // Barreira com paginas tocadas pela prim CPU/xfer seguinte
  // (FB/Z bbox + footprint amostrado, paginas de 2048 palavras):
  // se disjuntas das paginas do epoch residente, o sink NAO
  // materializa (readback zero no combate; RT segue residente).
  // Hint consumido pela proxima barrier/submit_reason real.
  virtual void set_barrier_touch(
      const std::vector<std::pair<uint32_t, uint32_t>>& /*ranges*/) {}
  // Epoch residente com dirty pendente: so entao o hint de touch
  // importa (core pula o calculo/alocacao por prim CPU sem isso).
  virtual bool resident_dirty() const { return false; }
  // Paginas VRAM [lo,hi) cruzam o dirty residente (FB/Z)?
  // Load de CLUT le VRAM: se cruza, core materializa antes
  // (senao paleta velha; rt7). Default: sem residente.
  virtual bool resident_overlaps(uint32_t /*lo*/,
                                 uint32_t /*hi*/) const {
    return false;
  }
  // Present direto RT->swapchain: prepara (flush agregado,
  // cobertura, fence) e devolve a view opaca (DkImageView no
  // sink deko3d) em view_out. false = fallback materialize+
  // scanout CPU. Nao materializa nem limpa dirty/epoch.
  virtual bool direct_present_prepare(uint32_t /*fbp*/,
                                      uint32_t /*fbw*/, int /*w*/,
                                      int /*h*/, void* /*view_out*/) {
    return false;
  }
  // Telemetria GS-GPU-SINK (0 = sem linha; sink deko3d implementa).
  virtual int format_stats(char*, int) const { return 0; }
  // rt8 (append-only, ABI): barreira com paginas de ESCRITA e de
  // LEITURA separadas. Escrita disjunta do dirty subtrai valid e
  // mantem epoch; leitura disjunta nao materializa. Default:
  // junta tudo no hint antigo (sink legado materializa igual).
  virtual void set_barrier_touch2(
      const std::vector<std::pair<uint32_t, uint32_t>>& write_ranges,
      const std::vector<std::pair<uint32_t, uint32_t>>& read_ranges) {
    std::vector<std::pair<uint32_t, uint32_t>> all = write_ranges;
    all.insert(all.end(), read_ranges.begin(), read_ranges.end());
    set_barrier_touch(all);
  }
  // rt8 (append-only): direct present com PSM do DISPFB (epoch
  // CT16/CT16S do HUD/copy tambem apresenta direto se o epoch e
  // o buffer exibido; CT32 de outro buffer NUNCA substitui o
  // CT16S exibido -- HUD/copy ficaria de fora). Default: so CT32.
  virtual bool direct_present_prepare2(uint32_t fbp, uint32_t fbw,
                                       uint32_t psm, int w, int h,
                                       void* view_out) {
    if (psm != 0u) return false;
    return direct_present_prepare(fbp, fbw, w, h, view_out);
  }
  // rt14 (append-only): sonda dual-source C>128 do sink.
  // -1 sem sonda (core desvia e o sink decide/recusa contado),
  // 0 sonda provou clamp (core NAO desvia dual: prim vai CPU
  // direto, sem montar plano/refuse_fine p/ recusa conhecida),
  // 1 sonda ok (desvia). Pixel identico nos tres: CPU exata.
  virtual int dual_c128_ok() const { return -1; }
  // rt15 (append-only, ABI): epoch valido mesmo limpo
  // (pos-materialize). Prim CPU sem touch invalidava os dois
  // epochs (dn1d inval 0,64/p, direct noepoch): com valid,
  // core calcula touch e a barreira parcial so subtrai o que
  // a CPU escreveu.
  virtual bool resident_valid() const { return false; }
  // rt16 (append-only, ABI): touch com escritas exatas por
  // plano (GpuWriteRect). Default: ignora os rects e cai no
  // touch2 (subtract por pagina, semantica antiga intacta).
  virtual void set_barrier_touch3(
      const std::vector<std::pair<uint32_t, uint32_t>>& write_ranges,
      const std::vector<std::pair<uint32_t, uint32_t>>& read_ranges,
      const std::vector<GpuWriteRect>& /*write_rects*/) {
    set_barrier_touch2(write_ranges, read_ranges);
  }
  // rt22 (append-only, fim da vtable): janela agregada de
  // log completo (delta+cumulativo+estado+erros).
  virtual int format_window(char*, int, uint64_t) { return 0; }
  // rt23 (append-only, fim da vtable): direct present com
  // held GPU do frame completo. Default: sem held (Held
  // recusa -> fallback; SnapshotLive vira Live).
  virtual bool direct_present_prepare3(
      uint32_t fbp, uint32_t fbw, uint32_t psm, int w, int h,
      void* view_out, GpuDirectPresentMode mode) {
    if (mode == GpuDirectPresentMode::Held) return false;
    return direct_present_prepare2(fbp, fbw, psm, w, h, view_out);
  }
  // rt23b (append-only, fim da vtable; bloqueio GPT): reporta
  // se o snapshot foi REALMENTE copiado p/ held. Backend so
  // arma o gate com snapshot_valid=true; skip (alloc) nunca
  // vira held valido apontando p/ copia velha/inexistente.
  virtual bool direct_present_prepare4(
      uint32_t fbp, uint32_t fbw, uint32_t psm, int w, int h,
      void* view_out, GpuDirectPresentMode mode,
      bool* snapshot_valid_out) {
    if (snapshot_valid_out) *snapshot_valid_out = false;
    return direct_present_prepare3(fbp, fbw, psm, w, h, view_out,
                                   mode);
  }
  // rt27 (append-only): snap_state 0=sem snapshot, 1=copiado,
  // 2=rejeitado preto (held velho segue, idade NAO renova --
  // backend mantem o gate como esta, teto de idade limita).
  virtual bool direct_present_prepare5(
      uint32_t fbp, uint32_t fbw, uint32_t psm, int w, int h,
      void* view_out, GpuDirectPresentMode mode,
      int* snap_state_out) {
    bool valid = false;
    const bool ok = direct_present_prepare4(
        fbp, fbw, psm, w, h, view_out, mode, &valid);
    if (snap_state_out) *snap_state_out = valid ? 1 : 0;
    return ok;
  }
  // rt47b (append-only, fim da vtable): core reporta o
  // desfecho do replay CPU de batch blend real recusado
  // (ok = todas as prims replayadas). Sink conta p/ o gate
  // janela recusa+replay; default ignora (host/modelo).
  virtual void note_rt47b_blend_replay(bool /*ok*/) {}
  // rt68 (append-only, fim da vtable): touch A/B -- rects de
  // LEITURA exatos + classe/exatidao da escrita. Default cai
  // no touch3 (pagina, semantica antiga).
  virtual void set_barrier_touch4(
      const std::vector<std::pair<uint32_t, uint32_t>>& write_ranges,
      const std::vector<std::pair<uint32_t, uint32_t>>& read_ranges,
      const std::vector<GpuWriteRect>& write_rects,
      const std::vector<GpuWriteRect>& /*read_rects*/,
      GpuRt68WriteKind /*kind*/, bool /*write_exact*/,
      bool /*read_rects_complete*/) {
    set_barrier_touch3(write_ranges, read_ranges, write_rects);
  }
  // rt70 (append-only, fim da vtable): feedback exato de blend
  // disponivel no sink (rt68). 1 sim, 0 nao (sem alloc), -1
  // desconhecido (core desvia e o sink decide/recusa contado).
  // Com exact, dual C>128 desvia mesmo com sonda clamp=0.
  virtual int blend_exact_ok() const { return -1; }
  // rt73 (append-only, fim da vtable): motivo do ultimo
  // prepare_fail (enum Rt73PrepareFail em gpu_sink_plan.hpp,
  // int aqui p/ nao acoplar); backend conta por candidato.
  virtual int last_prepare_fail_reason() const { return 0; }
  // rt76 (append-only, fim da vtable): serial de present p/
  // quarentena fence+3 presents do atlas (GT4 MIT). Default
  // ignora (host/modelo sem present real).
  virtual void note_present(uint64_t /*presents_total*/) {}
};

}  // namespace ur::gs
