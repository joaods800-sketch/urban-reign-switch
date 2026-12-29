// src/gs/gpu_sink_plan.hpp
// Tarefa B (23/12/2026): plano de draw estendido do sink deko3d
// (texturizado + blend GS + fog + sprite) como logica PURA host,
// sem deko3d e sem tocar no classificador. Quem alimenta este
// plano hoje e so o batch tier1 opaco (gpu_draw.hpp, via
// gpu_plan_from_batch); tri texturizado/blend/fog e sprite so
// chegam quando o classificador ganhar essas familias atras das
// flags gs_gpu_* (default OFF) -- o sink ja sabe desenhar, a
// decisao de desviar continua sendo do classificador/core.
//
// Invariantes (docs/PASSO2-SINK-DEKO3D.md):
// - VRAM unica autoridade: plano descreve draw sobre regiao
//   (fbp/fbw/zbp) semeada da VRAM e materializada de volta nela
//   na barreira (submit sincrono do sink); nada aqui e dono de
//   pixel.
// - Recusa explicita contada: gpu_plan_validate devolve o motivo
//   (nunca desvio silencioso); sink devolve false e o core faz
//   replay CPU bit-identico.
// - Exatidao honesta: blend fixed-function dual-source e a
//   equacao GS a +-1 LSB (arredondamento float/UNORM vs
//   ((A-B)*C>>7) inteiro); C=DstAlpha, PABE e COLCLAMP=0 (wrap)
//   nao tem forma fixed-function exata e sao recusados. Fog: o
//   core hoje desenha prim FGE SEM fog; o lerp daqui e a forma
//   padrao (F/255) ainda nao provada contra o GS -- ligar fog
//   muda a imagem vs CPU atual e exige gate proprio.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include "gs/alpha.hpp"
#include "gs/clut.hpp"
#include "gs/gpu_draw.hpp"
#include "gs/rt_authority.hpp"
#include "gs/texture.hpp"

namespace ur::gs {

// Tetos do sink (RT/textura/staging alocados uma vez). Acima
// disso: recusa contada + replay CPU, nunca alocacao no submit.
inline constexpr int kGpuRtMaxW = 1024;
inline constexpr int kGpuRtMaxH = 512;
// Log z1hu (rt2): atlas de combate T4 512x1024 (tex0_2 tw=9
// th=10) recusado TexTooBig 416464 batches, tex_kb=0 -- GPU so
// pegou sprite const. TW/TH GS <=10 (Tex0::width capa em 10),
// teto 1024x1024 cobre toda textura GS; staging tex 4MB/slot.
inline constexpr int kGpuTexMaxW = 1024;
inline constexpr int kGpuTexMaxH = 1024;
// rt9: atlas residente maior que uma textura GS maxima: o
// working set de combate (crops ~256x256, dezenas de chaves)
// nao cabia em 1024x1024 e cada reset re-subia tudo (log tf5o:
// tex_up=42366, atlas resets=294, tex_kb=9,9GB).
// rt16 (log 57kd): 2048x1024 tambem nao cabia o WS ciclico de
// combate (~1,85Mpx/present re-subidos, tex_up 41,8/p, evict~
// upload, multi 32,6 vitimas/p): LRU em loop ciclico maior que
// o atlas e a pior politica (toda chave evicta antes do reuso).
// 2048x2048 RGBA8 = 16MiB de imagem (+8MiB vs rt15). Staging
// NAO acompanha: regiao tex do staging fica no teto rt15 de
// 8MiB/slot e o sink chunka o upload do pend (flush antes de
// estourar; crop maximo 1024x1024=4MiB sempre cabe sozinho).
// Total novo = +8MiB (imagem), nao +32/+48MiB de staging.
// Falha de alloc da imagem = init false contado, CPU intacto.
inline constexpr int kGpuAtlasW = 2048;
inline constexpr int kGpuAtlasH = 2048;
// rt22 (log yx0g): WS ciclico > atlas 2048x2048 mesmo com a
// politica pre-rt21b (alloc_fail475 retry_fail440 reupload1637
// reupload_kb1048880, live 222 slots/4,08Mpx de 4,19M, maior
// livre 49kpx): ~6 texturas grandes (~640KB) evictadas e
// re-subidas por present na fase direct estavel. Atlas tenta
// 4096x2048 (32MiB imagem, +16MiB) e cai p/ 2048x2048 se a
// alocacao falhar (contado no log, nunca init morto por isso).
// Staging tex segue 8MiB/slot chunkado; shader usa texelFetch
// inteiro (coord do slot no uniform), tamanho nao entra nele.
inline constexpr int kGpuAtlasBigW = 4096;
inline constexpr int kGpuAtlasBigH = 2048;
inline constexpr size_t kGpuPlanMaxTris = kGpuBatchMaxTris;

// Vertice do plano estendido. x/y em pixels GS (12.4/16 exato em
// float), u/v em texels (float; nearest = floor no shader),
// fog = fator F do vertice (255 = sem fog no lerp daqui).
struct GpuPlanVertex {
  float x = 0, y = 0;
  uint32_t rgba = 0;  // pack(Rgba8)
  uint32_t z = 0;     // Z cru (so Z24 e desenhado; ver validate)
  float u = 0, v = 0;
  uint8_t fog = 255;
};

// Textura a subir: decode da VRAM (CLUT/TEXA assados) p/ RGBA8
// linear via texel_rgba, o mesmo fetch do core -- upload e
// identico ao texel que a CPU amostaria. Sem cache entre submits
// (sem epoch de VRAM nao ha invalidacao provavel; cache e o
// degrau seguinte, com epoch de xfer/write do core).
struct GpuTextureUpload {
  bool present = false;
  Tex0 tex0{};        // tbp0/tbw/psm/tw/th/tcc/tfx/cbp/cpsm/csa
  Texa texa{};
  uint32_t wrap_u = 0, wrap_v = 0;  // CLAMP WMS/WMT: 0=REPEAT
                                    // 1=CLAMP 2=REGION_CLAMP
                                    // 3=REGION_REPEAT (gpu_wrap_axis)
  // MINU/MAXU/MINV/MAXV do CLAMP (10 bits cada). REGION_CLAMP:
  // retangulo [MIN,MAX]; REGION_REPEAT: MIN=mascara, MAX=origem
  // do sub-retangulo no atlas: coord=(v&MIN)|MAX.
  uint32_t clamp_min_u = 0, clamp_max_u = 0;
  uint32_t clamp_min_v = 0, clamp_max_v = 0;
  // Crop decodificado/subido (rt7): uniao amostrada do batch
  // quantizada. Log 4hrq: decode+upload 1024x1024 (4MB) por
  // submit, tex_kb=3,1GB/778 uploads, tex_hit=292. Shader faz
  // wrap na textura inteira e subtrai (crop_x,crop_y).
  // crop_w=0 = textura inteira.
  int crop_x = 0, crop_y = 0, crop_w = 0, crop_h = 0;
  // rt72: retangulo EXATO amostrado (pre-margem/quantizacao do
  // crop). Footprint de feedback/materialize usa ele: o crop
  // quantizado 704x512 do boot (amostrado 640x448, tbw10) criava
  // paginas 140..160 de padding e recusava feedback todo batch
  // (log rt71 refuse_feedback 490, submits=0 ate present60,
  // epoch nunca nascia -> prepare_fail nokey). Shader e
  // texelFetch nearest; UV interpolado fica no intervalo dos
  // vertices (+1 texel do note_uv cobre epsilon rt53).
  // sample_x1<=sample_x0 = sem info (usa crop).
  int sample_x0 = 0, sample_y0 = 0, sample_x1 = 0, sample_y1 = 0;
  // Sprite CT24: caminhos CPU forcum alfa 0xFF (fast/direto/
  // sample_via_e9); tri CT24 usa TEXA (expand24). Decode segue
  // o caminho que a prim tomaria na CPU.
  bool alpha_ff = false;
  int width() const { return int(tex0.width()); }
  int height() const { return int(tex0.height()); }
  int upload_w() const { return crop_w > 0 ? crop_w : width(); }
  int upload_h() const { return crop_h > 0 ? crop_h : height(); }
};

// Decodifica a textura inteira da VRAM p/ RGBA8 linear (row-major,
// palavra 0xAABBGGRR = bytes R,G,B,A). clut = cache do core ja
// carregado (clut_loaded); indexado sem CLUT nao deve chegar aqui.
inline std::vector<uint32_t> gpu_decode_texture(const Vram& vram,
                                                const GpuTextureUpload& t,
                                                const Clut& clut) {
  const int w = t.upload_w(), h = t.upload_h();
  std::vector<uint32_t> out(size_t(w) * size_t(h));
  const uint32_t tbw = std::max<uint16_t>(1, t.tex0.tbw);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      uint32_t px = texel_rgba(vram.data(), t.tex0.psm, t.tex0.tbp0,
                               tbw, uint32_t(t.crop_x + x),
                               uint32_t(t.crop_y + y), clut,
                               t.tex0.csa, t.tex0.cpsm, t.texa);
      if (t.alpha_ff) px = (px & 0x00FFFFFFu) | 0xFF000000u;
      out[size_t(y) * w + x] = px;
    }
  return out;
}

// Geometria de pagina da fonte (pagina 8KiB) por PSM.
inline void gpu_tex_page_geom(uint32_t psm, uint32_t tbw,
                              uint32_t& page_w, uint32_t& page_h,
                              uint32_t& stride) {
  page_w = 64; page_h = 32; stride = std::max<uint32_t>(1, tbw);
  if (psm == sw::PSMT8) { page_w = 128; page_h = 64; stride = std::max<uint32_t>(1, tbw >> 1); }
  else if (psm == sw::PSMT4) { page_w = 128; page_h = 128; stride = std::max<uint32_t>(1, tbw >> 1); }
  else if (psm == sw::PSMCT16 || psm == sw::PSMCT16S) page_h = 64;
  if (stride == 0) stride = 1;
}

// Hash de conteudo da fonte da textura na VRAM (palavras do
// footprint de paginas do decode inteiro). Chave do cache de
// decode/upload do sink: barreira CpuPrim/Xfer nao limpa mais o
// cache -- se o conteudo nao mudou, o decode cacheado e o
// mesmo texel que a CPU amostaria; se mudou, o hash muda e
// redecodifica. Log qhgu: cache limpo a cada barreira/replay
// dava tex_hit=0 e upload de 4MB (atlas 1024x1024) em cada um
// dos 255 submits. Footprint pode incluir palavra de vizinho
// (stride de pagina): falso miss, nunca hit velho.
inline uint64_t gpu_tex_content_hash(const uint32_t* vram_words,
                                     const GpuTextureUpload& t) {
  // So as paginas do crop: conteudo fora do amostrado nao
  // invalida o decode (falso miss do log 4hrq: hash da textura
  // inteira com FB/HUD escrevendo paginas vizinhas do span).
  uint32_t page_w, page_h, stride;
  gpu_tex_page_geom(t.tex0.psm, t.tex0.tbw, page_w, page_h, stride);
  const uint32_t cx0 = uint32_t(std::max(0, t.crop_x));
  const uint32_t cy0 = uint32_t(std::max(0, t.crop_y));
  const uint32_t cx1 = cx0 + uint32_t(t.upload_w());
  const uint32_t cy1 = cy0 + uint32_t(t.upload_h());
  const uint32_t col0 = cx0 / page_w, col1 = (cx1 - 1) / page_w;
  const uint32_t row0 = cy0 / page_h, row1 = (cy1 - 1) / page_h;
  const uint32_t base = uint32_t(t.tex0.tbp0) * 64u;
  uint64_t h = 1469598103934665603ull;
  for (uint32_t row = row0; row <= row1; ++row)
    for (uint32_t col = col0; col <= col1; ++col) {
      const uint32_t page = (row * stride + col) * 2048u;
      for (uint32_t i = 0; i < 2048u; ++i) {
        h ^= vram_words[(base + page + i) & (kVramWords - 1u)];
        h *= 1099511628211ull;
      }
    }
  return h;
}

// Paginas VRAM (2048 palavras) do footprint de decode da
// textura: [lo,hi) conservador (stride de pagina incluso).
inline void gpu_tex_footprint_pages(const GpuTextureUpload& t,
                                    uint32_t& lo, uint32_t& hi) {
  // Paginas do crop amostrado (feedback decide sobre o que o
  // batch le de verdade, nao a textura inteira: log 4hrq
  // rej_feedback=49193 com footprint 1024x1024).
  // rt72: retangulo amostrado exato quando presente (padding
  // do crop quantizado nao e lido pelo shader).
  uint32_t page_w, page_h, stride;
  gpu_tex_page_geom(t.tex0.psm, t.tex0.tbw, page_w, page_h, stride);
  const bool exact72 = t.sample_x1 > t.sample_x0 &&
                       t.sample_y1 > t.sample_y0;
  const uint32_t cx0 = uint32_t(std::max(
      0, exact72 ? t.sample_x0 : t.crop_x));
  const uint32_t cy0 = uint32_t(std::max(
      0, exact72 ? t.sample_y0 : t.crop_y));
  const uint32_t cx1 = exact72 ? uint32_t(t.sample_x1)
                               : cx0 + uint32_t(t.upload_w());
  const uint32_t cy1 = exact72 ? uint32_t(t.sample_y1)
                               : cy0 + uint32_t(t.upload_h());
  // rt11: tbp0 e em blocos de 64 palavras; tbp0%32!=0 comeca no
  // meio da pagina e a ultima celula vaza p/ a pagina seguinte.
  // Intervalo pelo endereco de palavra real (pode passar de 512:
  // quem compara parte no wrap, gpu_split_page_ranges).
  const uint32_t base_word = uint32_t(t.tex0.tbp0) * 64u;
  const uint32_t first_cell =
      (cy0 / page_h) * stride + cx0 / page_w;
  const uint32_t last_cell =
      ((cy1 - 1) / page_h) * stride + (cx1 - 1) / page_w;
  lo = (base_word + first_cell * 2048u) / 2048u;
  hi = (base_word + (last_cell + 1u) * 2048u + 2047u) / 2048u;
}

// --- Paginas EXATAS (rt9) --------------------------------------
// O teste de feedback/barreira rt8 comparava INTERVALOS de
// paginas [lo,hi): um dirty fullscreen vira [fbp,fbp+140) e o
// footprint da textura idem, entao quase tudo "cruzava" e
// materializava (log tf5o: fbmat=2431 de mat=2473, readback
// 5,4GB, merge+rb ~64s). Pagina GS = 64 x page_h texels; o
// conjunto exato de um retangulo e por linha de paginas, sem
// os gaps de stride que o intervalo inventava.
inline int gpu_page_h(uint32_t psm) {
  return (psm == sw::PSMCT16 || psm == sw::PSMCT16S ||
          psm == sw::PSMZ16 || psm == sw::PSMZ16S) ? 64 : 32;
}
// Anexa as paginas exatas de `r` (base=fbp/zbp em paginas).
inline void gpu_rect_pages(GpuRect r, uint32_t base, uint32_t fbw,
                           uint32_t psm,
                           std::vector<uint32_t>& out) {
  if (r.empty()) return;
  const int ph = gpu_page_h(psm);
  const uint32_t w = std::max<uint32_t>(1, fbw);
  const int x0 = std::max(0, r.x0), y0 = std::max(0, r.y0);
  const int c0 = x0 >> 6, c1 = (std::max(x0 + 1, r.x1) - 1) >> 6;
  const int r0 = y0 / ph, r1 = (std::max(y0 + 1, r.y1) - 1) / ph;
  for (int row = r0; row <= r1; ++row)
    for (int col = c0; col <= c1; ++col)
      // rt10: VRAM tem 512 paginas; pagina fisica = &511.
      out.push_back((base + uint32_t(row) * w + uint32_t(col)) &
                    511u);
}
// P2: mesmo conjunto de gpu_rect_pages, acumulado em bitset de
// 512 paginas (VRAM inteira) sem alocacao/duplicatas; a lista
// ordenada unica sai por iteracao de bits, identica a
// sort+unique do vetor. Materialize chamava vetor+sort a cada
// merge (~13,5/present no dg6p). Oraculo: test_p2_pages_bitset.
struct GpuPageBitset {
  uint64_t bits[8] = {};
  void add_rect(GpuRect r, uint32_t base, uint32_t fbw,
                uint32_t psm) {
    if (r.empty()) return;
    const int ph = gpu_page_h(psm);
    const uint32_t w = std::max<uint32_t>(1, fbw);
    const int x0 = std::max(0, r.x0), y0 = std::max(0, r.y0);
    const int c0 = x0 >> 6, c1 = (std::max(x0 + 1, r.x1) - 1) >> 6;
    const int r0 = y0 / ph, r1 = (std::max(y0 + 1, r.y1) - 1) / ph;
    for (int row = r0; row <= r1; ++row)
      for (int col = c0; col <= c1; ++col) {
        const uint32_t pg =
            (base + uint32_t(row) * w + uint32_t(col)) & 511u;
        bits[pg >> 6] |= 1ull << (pg & 63u);
      }
  }
  std::vector<uint32_t> to_sorted() const {
    std::vector<uint32_t> out;
    for (int i = 0; i < 8; ++i) {
      uint64_t b = bits[i];
      while (b) {
        const int k = __builtin_ctzll(b);
        out.push_back(uint32_t(i * 64 + k));
        b &= b - 1;
      }
    }
    return out;
  }
};
// `pages` ordenado sem duplicatas (footprint): r cruza alguma?
inline bool gpu_rect_hits_pages(GpuRect r, uint32_t base,
                                uint32_t fbw, uint32_t psm,
                                const std::vector<uint32_t>& pages) {
  if (r.empty() || pages.empty()) return false;
  const int ph = gpu_page_h(psm);
  const uint32_t w = std::max<uint32_t>(1, fbw);
  const int x0 = std::max(0, r.x0), y0 = std::max(0, r.y0);
  const int c0 = x0 >> 6, c1 = (std::max(x0 + 1, r.x1) - 1) >> 6;
  const int r0 = y0 / ph, r1 = (std::max(y0 + 1, r.y1) - 1) / ph;
  for (int row = r0; row <= r1; ++row)
    for (int col = c0; col <= c1; ++col)
      if (std::binary_search(
              pages.begin(), pages.end(),
              (base + uint32_t(row) * w + uint32_t(col)) & 511u))
        return true;
  return false;
}
// Footprint exato do crop (ordenado, unico): por linha de
// paginas so as colunas amostradas, sem gap de stride.
inline void gpu_tex_footprint_page_list(
    const GpuTextureUpload& t, std::vector<uint32_t>& out) {
  out.clear();
  uint32_t page_w, page_h, stride;
  gpu_tex_page_geom(t.tex0.psm, t.tex0.tbw, page_w, page_h, stride);
  const bool exact72 = t.sample_x1 > t.sample_x0 &&
                       t.sample_y1 > t.sample_y0;
  const uint32_t cx0 = uint32_t(std::max(
      0, exact72 ? t.sample_x0 : t.crop_x));
  const uint32_t cy0 = uint32_t(std::max(
      0, exact72 ? t.sample_y0 : t.crop_y));
  const uint32_t cx1 = exact72 ? uint32_t(t.sample_x1)
                               : cx0 + uint32_t(t.upload_w());
  const uint32_t cy1 = exact72 ? uint32_t(t.sample_y1)
                               : cy0 + uint32_t(t.upload_h());
  if (cx1 <= cx0 || cy1 <= cy0) return;
  // rt11 spill: celula logica = 2048 palavras a partir de
  // tbp0*64; com tbp0%32!=0 ela cobre 2 paginas fisicas (&511).
  const uint32_t base_word = uint32_t(t.tex0.tbp0) * 64u;
  const uint32_t spill = (base_word & 2047u) ? 1u : 0u;
  for (uint32_t row = cy0 / page_h; row <= (cy1 - 1) / page_h; ++row)
    for (uint32_t col = cx0 / page_w; col <= (cx1 - 1) / page_w; ++col) {
      const uint32_t pg =
          (base_word + (row * stride + col) * 2048u) / 2048u;
      out.push_back(pg & 511u);
      if (spill) out.push_back((pg + 1u) & 511u);
    }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
}

// --- rt11: ranges de pagina com wrap 511 -----------------------
// Intervalo [lo,hi) de paginas pode cruzar 512 (VRAM circular):
// parte em pedacos dentro de [0,512) p/ comparar com pagina
// fisica &511 (refuse_fine/overlaps/subtract/touch). Comprimento
// >=512 = VRAM inteira.
inline std::vector<std::pair<uint32_t, uint32_t>>
gpu_split_page_ranges(
    const std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
  std::vector<std::pair<uint32_t, uint32_t>> out;
  for (const auto& rg : ranges) {
    if (rg.second <= rg.first) continue;
    uint32_t len = rg.second - rg.first;
    if (len >= 512u) { out.push_back({0u, 512u}); continue; }
    const uint32_t lo = rg.first & 511u;
    if (lo + len <= 512u) {
      out.push_back({lo, lo + len});
    } else {
      out.push_back({lo, 512u});
      out.push_back({0u, lo + len - 512u});
    }
  }
  return out;
}
inline bool gpu_page_in_ranges(
    uint32_t pg,
    const std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
  for (const auto& rg : ranges)
    if ((pg & 511u) >= rg.first && (pg & 511u) < rg.second)
      return true;
  return false;
}
// Ordem de materializacao dos 2 epochs: dirty mais antigo
// primeiro (merge do novo sobrescreve o velho onde cruzam;
// ordem de slot invertia a cronologia). seq=0 = sem dirty.
inline void gpu_materialize_order(uint64_t seq0, uint64_t seq1,
                                  int epochs, int& first,
                                  int& second) {
  first = 0; second = epochs > 1 ? 1 : 0;
  if (epochs > 1 && seq1 != 0 && (seq0 == 0 || seq1 < seq0)) {
    first = 1; second = 0;
  }
}
// --- rt12c: refuse_fine fundindo o touch da barreira seguinte --
// Bug (auditoria ALTA): refuse_fine limpava touch_hint/touch_
// write/touch_read sem usar. A recusa comum (replay CPU do
// batch) nao materializava dirty que cruza a LEITURA do prim
// CPU/xfer seguinte (lia VRAM velha), a escrita seguinte nao
// subtraia do valid nem registrava no memo de textura, e o
// merge posterior sobrescrevia o prim CPU. Correcao pura:
// materializacao parcial = footprint u bbox u touch_read u
// touch_write (paginas fisicas &511, teto 512); subtract =
// bbox_wr u touch_write (subtract_valid_all tambem registra a
// escrita no memo por pagina). Sem touch: conjunto antigo.
struct GpuRefuseTouchPlan {
  std::vector<uint32_t> mat_pages;  // ordenado, unico, <=512
  std::vector<std::pair<uint32_t, uint32_t>> subtract_ranges;
  bool had_touch = false;
};
inline GpuRefuseTouchPlan gpu_refuse_touch_plan(
    const std::vector<uint32_t>& footprint_pages,
    const std::vector<std::pair<uint32_t, uint32_t>>& bbox_wr,
    bool touch_set,
    const std::vector<std::pair<uint32_t, uint32_t>>& touch_read,
    const std::vector<std::pair<uint32_t, uint32_t>>& touch_write) {
  GpuRefuseTouchPlan out;
  out.had_touch = touch_set;
  out.mat_pages = footprint_pages;
  auto add_ranges = [&](const std::vector<
                        std::pair<uint32_t, uint32_t>>& ranges) {
    for (const auto& rg : gpu_split_page_ranges(ranges))
      for (uint32_t pg = rg.first; pg < rg.second; ++pg)
        out.mat_pages.push_back(pg & 511u);
  };
  add_ranges(bbox_wr);
  if (touch_set) {
    add_ranges(touch_read);
    add_ranges(touch_write);
  }
  std::sort(out.mat_pages.begin(), out.mat_pages.end());
  out.mat_pages.erase(
      std::unique(out.mat_pages.begin(), out.mat_pages.end()),
      out.mat_pages.end());
  if (out.mat_pages.size() > 512u) out.mat_pages.resize(512u);
  out.subtract_ranges = bbox_wr;
  if (touch_set)
    out.subtract_ranges.insert(out.subtract_ranges.end(),
                               touch_write.begin(),
                               touch_write.end());
  return out;
}
// --- rt12c: direct com dirty do OUTRO epoch cruzando o frame --
// O epoch escolhido pode estar fresco, mas o outro epoch tem
// dirty nao materializado cujas paginas (cor ou Z) cruzam o
// frame exibido: seed da VRAM leria pixel velho nas strips
// invalidas e o merge posterior do outro sobrescreveria fora
// de ordem. Predicado puro por paginas exatas; o sink, se
// cruza, materializa os dois em ordem cronologica ANTES do
// seed e forca re-seed do frame (ou fallback scanout se a
// materializacao falhar).
inline bool gpu_direct_other_dirty_crosses(
    const std::vector<GpuRect>& other_dirty,
    const std::vector<GpuRect>& other_dirty_z, uint32_t other_fbp,
    uint32_t other_zbp, uint32_t other_fbw, uint32_t other_frame_psm,
    uint32_t other_zpsm, uint32_t disp_fbp, uint32_t disp_fbw,
    uint32_t disp_psm, int w, int h) {
  if (w <= 0 || h <= 0) return false;
  if (other_dirty.empty() && other_dirty_z.empty()) return false;
  std::vector<uint32_t> disp_pages;
  gpu_rect_pages(GpuRect{0, 0, w, h}, disp_fbp, disp_fbw, disp_psm,
                 disp_pages);
  std::sort(disp_pages.begin(), disp_pages.end());
  disp_pages.erase(
      std::unique(disp_pages.begin(), disp_pages.end()),
      disp_pages.end());
  for (const GpuRect& r : other_dirty)
    if (gpu_rect_hits_pages(r, other_fbp, other_fbw,
                            other_frame_psm, disp_pages))
      return true;
  for (const GpuRect& r : other_dirty_z)
    if (gpu_rect_hits_pages(r, other_zbp, other_fbw, other_zpsm,
                            disp_pages))
      return true;
  return false;
}
// Z do vertice p/ GPU: satura em 0xFFFFFF (CPU/modelo clampam);
// &0xFFFFFF enrolava z>=2^24 p/ perto de 0 e o pixel vencia o
// depth test que a CPU rejeitaria.
inline uint32_t gpu_z_saturate(uint32_t z) {
  return z > 0xFFFFFFu ? 0xFFFFFFu : z;
}
// --- Direct present: alvo correto (rt9) ------------------------
// Log tf5o (rt8): DISPFB=140/CT16S == ZBP ativo (depth alias,
// nunca exibivel) e o direct apresentava o epoch 140 = tela
// branca; o FRAME real 0/210 CT24 nem era aceito (gate sem
// CT24). Regra: disp 16-bit == ZBP ativo NUNCA apresenta;
// apresenta o FRAME ctx (fbp/fbw/psm, nao-zbp, CT32/CT24/
// CT16/CT16S) ou nada (fallback scanout CPU, imagem correta).
inline bool gpu_direct_psm_ok(uint32_t psm) {
  return psm == sw::PSMCT32 || psm == sw::PSMCT24 ||
         psm == sw::PSMCT16 || psm == sw::PSMCT16S;
}
inline bool gpu_is_z_alias(uint32_t fbp, uint32_t psm,
                           uint32_t zbp0, uint32_t zbp1) {
  return (psm == sw::PSMCT16 || psm == sw::PSMCT16S) &&
         (fbp == zbp0 || fbp == zbp1);
}
struct GpuDirectCand { uint32_t fbp = 0, fbw = 0, psm = 0; };
struct GpuDirectChoice {
  bool ok = false;        // ha alvo direct
  bool disp_is_z = false; // DISPFB e depth alias (skip_z se !ok)
  int cand = -2;          // -1 = DISPFB, 0/1 = FRAME ctx
  uint32_t fbp = 0, fbw = 0, psm = 0;
};
inline GpuDirectChoice gpu_direct_choose(
    uint32_t disp_fbp, uint32_t disp_fbw, uint32_t disp_psm,
    uint32_t zbp0, uint32_t zbp1, GpuDirectCand c0,
    GpuDirectCand c1, GpuDirectCand c2 = GpuDirectCand{0, 0, 0}) {
  GpuDirectChoice ch;
  ch.disp_is_z = gpu_is_z_alias(disp_fbp, disp_psm, zbp0, zbp1);
  const GpuDirectCand cands[3] = {c0, c1, c2};
  auto cand_ok = [&](int i) {
    const GpuDirectCand c = cands[i];
    return c.fbw > 0 && gpu_direct_psm_ok(c.psm) &&
           !gpu_is_z_alias(c.fbp, c.psm, zbp0, zbp1) &&
           !(c.fbp == disp_fbp && c.psm == disp_psm);
  };
  // rt11 (log 77lx): DISPFB 140/CT16S e copia/depth, nunca a
  // cena. Com zbp=210 (fase cena FRAME 0/CT24) o rt10 apresentava
  // o epoch 140 velho (cand=-1, direct_frame=0, lixo na tela);
  // com zbp=140 os FRAME ctx sao o proprio 140 e nada sobrava.
  // Paridade com o scanout CPU (presented_fbp=0/CT32): DISPFB
  // 16-bit com FRAME CT32/CT24 vivo apresenta o FRAME; sem FRAME
  // vivo, candidato fixo 0/CT32 (c2, so quando disp e alias) ou
  // fallback contado. Nunca fbp do alias 16-bit.
  const bool disp16 =
      disp_psm == sw::PSMCT16 || disp_psm == sw::PSMCT16S;
  // rt11b (auditoria): DISPFB 16-bit apresenta FRAME ctx so
  // com epoch fresco (prepare exige ativo ou dirty novo --
  // HUD so no epoch 140 = FRAME stale = fallback scanout).
  if (disp16) {
    for (int i = 0; i < 2; ++i) {
      if (!cand_ok(i)) continue;
      if (cands[i].psm == sw::PSMCT16 ||
          cands[i].psm == sw::PSMCT16S)
        continue;  // outro 16-bit nao prova cena
      ch.ok = true; ch.cand = i;
      ch.fbp = cands[i].fbp; ch.fbw = cands[i].fbw;
      ch.psm = cands[i].psm;
      ch.disp_is_z = true;  // disp era alias/copia (skip_z se falhar)
      return ch;
    }
    if (ch.disp_is_z && cand_ok(2)) {
      ch.ok = true; ch.cand = 2;
      ch.fbp = cands[2].fbp; ch.fbw = cands[2].fbw;
      ch.psm = cands[2].psm;
      return ch;
    }
    if (ch.disp_is_z) return ch;  // fallback scanout (skip_z)
  }
  if (disp_fbw > 0 && gpu_direct_psm_ok(disp_psm)) {
    ch.ok = true; ch.cand = -1;
    ch.fbp = disp_fbp; ch.fbw = disp_fbw; ch.psm = disp_psm;
  }
  return ch;
}


// rt12 direct psmflex (log tpv6: direct 117/1230, nokey=1113):
// choice FRAME 0/CT32, epoch cena 0/CT24 -- chave fbp+fbw+psm
// nunca casava. CT32/CT24 tem o MESMO enderecamento (ct32_word;
// read_px CT24 so mascara o alfa, e o seed do direct forca alfa
// FF) e o RT e RGBA8 nos dois: apresentar epoch CT24 como CT32
// (e vice-versa) e o mesmo RGB. CT16/CT16S NAO sao familia
// (swizzle diferente: blk16 vs blk16s). fbw divergente segue
// recusando: stride diferente = layout diferente do scanout.
inline bool gpu_direct_psm_compat(uint32_t choice_psm,
                                  uint32_t epoch_psm) {
  if (choice_psm == epoch_psm) return gpu_direct_psm_ok(choice_psm);
  const bool c32 = choice_psm == sw::PSMCT32 ||
                   choice_psm == sw::PSMCT24;
  const bool e32 = epoch_psm == sw::PSMCT32 ||
                   epoch_psm == sw::PSMCT24;
  return c32 && e32;
}
// rt12b (bloqueio revisao rt12): a busca em 2 passadas (psm
// exato primeiro, flex depois) apresentava epoch exato STALE
// no mesmo fbp por cima do epoch flex (CT24) mais novo --
// pixel velho silencioso, sem fallback. Escolha unica entre
// TODOS os candidatos (fbp+fbw, exato ou familia CT32/CT24;
// CT16/CT16S so exato, nunca flex; alias Z 16-bit fbp==zbp
// nunca) pelo MAIS FRESCO: dirty_seq (seq da ultima escrita
// no epoch) maior vence; empate: ativo, depois exato.
// Frescor rt11b mantido como filtro ANTES da escolha:
// nao-ativo sem dirty novo = stale fora; sem dirty e sem
// valid = vazio fora. Sem candidato fresco: slot=-1
// (fallback scanout CPU). O sink passa em dirty_seq o
// last_draw_seq_ (NAO dirty_seq_ cru: esse zera no
// materialize, e epoch ativo materializado -- conteudo mais
// novo ja mergeado, valid mantido -- perderia p/ dirty velho
// do outro epoch). Entre epochs dirty os dois seqs ordenam
// igual (dirty_seq_ = ultima escrita enquanto dirty).
struct GpuDirectEpochCand {
  bool key_valid = false;
  uint32_t fbp = 0, fbw = 0, frame_psm = 0, zbp = 0;
  bool active = false;
  uint64_t dirty_batches = 0;  // dirty nao materializado
  uint64_t dirty_seq = 0;      // seq da ultima escrita
  bool color_valid_empty = true;
  // rt22 (log yx0g: empty=73 na fase de alternancia): epoch
  // que JA desenhou, materializou keep (VRAM autoridade) e
  // depois teve o valid esvaziado (subtract CPU/clear_valid)
  // nao e stale: seed integral da VRAM repoe o frame exato
  // que o scanout CPU mostraria. Epoch novo sem desenho ou
  // invalidado NAO e recuperavel (stale segue fora).
  bool recoverable_empty = false;
};
struct GpuDirectEpochPick {
  int slot = -1;          // -1 = fallback scanout CPU
  bool psmflex = false;   // escolhido e familia, nao exato
  bool key_found = false; // houve fbp+fbw+compat (mesmo stale/Z)
  bool z_blocked = false; // candidato alias Z recusado
  bool stale_blocked = false;  // candidato stale/vazio recusado
  int nofbw = 0;          // fbp casa, fbw diverge
  // Escolha difere da busca antiga (exato-primeiro, ativo
  // primeiro dentro da passada): telemetria do conserto.
  bool overrode_exact_first = false;
  bool empty_recovered = false;  // rt22: escolhido era vazio recuperavel
};
inline GpuDirectEpochPick gpu_direct_epoch_pick(
    uint32_t fbp, uint32_t fbw, uint32_t psm,
    const GpuDirectEpochCand* cands, int n) {
  GpuDirectEpochPick pick;
  int old_exact = -1, old_flex = -1;
  // Ordem da busca antiga p/ telemetria: ativo primeiro.
  int order[2] = {0, 1};
  if (n > 1 && cands[1].active && !cands[0].active) {
    order[0] = 1; order[1] = 0;
  }
  for (int oi = 0; oi < n; ++oi) {
    const int i = order[oi];
    const GpuDirectEpochCand& c = cands[i];
    if (!c.key_valid || c.fbp != fbp) continue;
    if (c.fbw != fbw) { ++pick.nofbw; continue; }
    if (!gpu_direct_psm_compat(psm, c.frame_psm)) continue;
    pick.key_found = true;
    const bool exact = c.frame_psm == psm;
    if (exact && old_exact < 0) old_exact = i;
    if (!exact && old_flex < 0) old_flex = i;
    // Alias depth/copia 16-bit (fbp==zbp, ex. 140): nunca
    // apresenta, e nao bloqueia candidato fresco do outro slot.
    if ((c.frame_psm == sw::PSMCT16 ||
         c.frame_psm == sw::PSMCT16S) && c.fbp == c.zbp) {
      pick.z_blocked = true;
      continue;
    }
    // rt20 (log 03b0: direct 48%, empty/stale +556): epoch
    // nao-ativo sem dirty mas COM valid nao e stale -- o
    // conteudo ja foi materializado na VRAM, escrita CPU
    // posterior subtrai valid na barreira fina, e o seed do
    // direct repoe os gaps da VRAM vigente. Bloquear esse
    // epoch (filtro rt11b) derrubava metade dos presents p/
    // fallback scanout no meio do desenho = cenario some/
    // volta. Frescor continua ordenando por dirty_seq: epoch
    // dirty mais novo no mesmo fbp vence este. So vazio
    // (sem dirty e sem valid) continua fora.
    if (c.dirty_batches == 0 && c.color_valid_empty &&
        !c.recoverable_empty) {
      pick.stale_blocked = true;
      continue;
    }
    if (pick.slot >= 0) {
      const GpuDirectEpochCand& b = cands[pick.slot];
      const bool b_exact = b.frame_psm == psm;
      const bool better =
          c.dirty_seq > b.dirty_seq ||
          (c.dirty_seq == b.dirty_seq && c.active && !b.active) ||
          (c.dirty_seq == b.dirty_seq && c.active == b.active &&
           exact && !b_exact);
      if (!better) continue;
    }
    pick.slot = i;
    pick.psmflex = !exact;
    pick.empty_recovered =
        c.dirty_batches == 0 && c.color_valid_empty &&
        c.recoverable_empty;
  }
  const int old_pick = old_exact >= 0 ? old_exact : old_flex;
  pick.overrode_exact_first =
      pick.slot >= 0 && old_pick >= 0 && old_pick != pick.slot;
  return pick;
}
// rt13: classe do nokey (log tbb2: 872 nokey, 796 pre-GPU
// sem epoch -- contador global diluia o gameplay 322/404).
// 0=noepoch (nenhum slot valido) 1=wrongkey (epoch valido,
// fbp alvo ausente) 2=wrongpsm (fbp casa, psm incompativel).
inline int gpu_direct_nokey_class(uint32_t fbp, uint32_t psm,
                                  const GpuDirectEpochCand* cands,
                                  int n) {
  bool any_valid = false, fbp_hit = false;
  for (int i = 0; i < n; ++i) {
    if (!cands[i].key_valid) continue;
    any_valid = true;
    if (cands[i].fbp == fbp) fbp_hit = true;
  }
  if (!any_valid) return 0;
  return fbp_hit ? 2 : 1;
}
// rt12 fence GPU%: delta submit->fence so conta com ts valido e
// capado no timeout do fence (slot sem submit somava desde a
// epoch do Clock: 1,4e16 us no log tpv6).
inline uint64_t gpu_fence_busy_us(uint64_t delta_us, bool ts_valid,
                                  int64_t timeout_ns) {
  if (!ts_valid) return 0;
  const uint64_t cap =
      timeout_ns > 0 ? uint64_t(timeout_ns / 1000) : delta_us;
  return delta_us < cap ? delta_us : cap;
}
// rt12 feedback snapshot exato: footprint x bbox em PAGINAS
// cruza, mas o retangulo amostrado (crop, coords FB quando a
// textura E o frame: tbp0=fbp*32, tbw=fbw, psm familia CT32/24
// ou igual) pode ser disjunto do retangulo escrito. Disjunto =
// snapshot decode (apos materializar dirty do footprint) le o
// mesmo texel que a CPU leria, sem auto-feedback dentro do draw.
// Cruzou de verdade: recusa contada (ordem in-place != snapshot).
inline bool gpu_feedback_snapshot_disjoint(
    uint32_t tex_tbp0, uint32_t tex_tbw, uint32_t tex_psm,
    int crop_x, int crop_y, int crop_w, int crop_h,
    uint32_t fbp, uint32_t fbw, uint32_t frame_psm,
    int rx0, int ry0, int rx1, int ry1) {
  if (tex_tbp0 != fbp * 32u || tex_tbw != fbw) return false;
  if (!gpu_direct_psm_compat(tex_psm, frame_psm) &&
      tex_psm != frame_psm)
    return false;
  if (crop_w <= 0 || crop_h <= 0) return false;
  return crop_x + crop_w <= rx0 || rx1 <= crop_x ||
         crop_y + crop_h <= ry0 || ry1 <= crop_y;
}

// Intervalo amostrado de um eixo UV apos wrap (mesma logica do
// core: sampled_interval em gs_core.hpp). [lo,hi) texels.
inline void gpu_sampled_interval(int lo, int hi, int mode, int mn,
                                 int mx, int size, int& s_lo,
                                 int& s_hi) {
  if (mode == 3) {
    if (lo >= 0 && hi > lo && (mn & (mn + 1)) == 0 && (mx & mn) == 0 &&
        (lo & ~mn) == ((hi - 1) & ~mn)) {
      s_lo = mx | (lo & mn); s_hi = (mx | ((hi - 1) & mn)) + 1; return;
    }
    s_lo = mx; s_hi = (mx | mn) + 1; return;
  }
  if (mode == 2) {
    s_lo = std::max(mn, std::min(mx, lo));
    s_hi = std::max(mn, std::min(mx, hi - 1)) + 1; return;
  }
  if (mode == 1) {
    s_lo = std::max(0, std::min(size - 1, lo));
    s_hi = std::max(0, std::min(size - 1, hi - 1)) + 1; return;
  }
  if (hi - lo >= size) { s_lo = 0; s_hi = size; return; }
  s_lo = lo & (size - 1); s_hi = s_lo + (hi - lo);
  if (s_hi > size) { s_lo = 0; s_hi = size; }
}

// UV exato do sprite num pixel (transcricao host da formula do
// shader; teste confere contra o modelo/CPU).
inline void gpu_sprite_uv_at(const GpuSegState& g, int x, int y,
                             int32_t& u16, int32_t& v16) {
  int64_t u = int64_t(g.spr_u_acc) +
              int64_t(x - g.spr_x0) * g.spr_u_step;
  if (g.spr_u_hi > g.spr_u_lo)
    u = std::max<int64_t>(g.spr_u_lo, std::min<int64_t>(g.spr_u_hi - 1, u));
  const int64_t dy = int64_t(y - g.spr_y0);
  const int64_t num = int64_t(g.spr_v_r0) + dy * g.spr_v_r;
  const int64_t qq = int64_t(g.spr_v_q0) + dy * g.spr_v_q +
                     num / g.spr_v_fh;
  const int64_t rr = num % g.spr_v_fh;
  int64_t v = int64_t(g.spr_v0) + qq + ((qq < 0 && rr != 0) ? 1 : 0);
  if (g.spr_v_hi > g.spr_v_lo)
    v = std::max<int64_t>(g.spr_v_lo, std::min<int64_t>(g.spr_v_hi - 1, v));
  u16 = int32_t(u); v16 = int32_t(v);
}

// Wrap de um eixo UV: MESMA formula do WrapAxis/wrap_coord do
// core CPU (gs_core.hpp) e do shader do sink (gs_sink_fsh*.glsl).
// v em texels inteiros (floor do UV interpolado), size=1<<TW/TH.
inline int gpu_wrap_axis(uint32_t mode, int v, uint32_t mn,
                         uint32_t mx, int size) {
  switch (mode) {
    case 1: return std::max(0, std::min(size - 1, v));
    case 2: return std::max(int(mn), std::min(int(mx), v));
    case 3: return (v & int(mn)) | int(mx);
    default: return v & (size - 1);  // size pow2
  }
}
// Região amostrável dentro da textura decodificada (texelFetch
// fora da imagem nao e o texel da VRAM que a CPU leria): mode2
// resultado em [mn, max(mn,mx)]; mode3 maximo = mn|mx. Fora
// disso recusa ClampMode contada, nunca aproxima.
inline bool gpu_clamp_axis_ok(uint32_t mode, uint32_t mn, uint32_t mx,
                              int size) {
  if (mode == 2) return int(std::max(mn, mx)) < size;
  if (mode == 3) return int(mn | mx) < size;
  return true;
}
// Decode do CLAMP cru (bits: WMS0 WMT2 MINU4 MAXU14 MINV24 MAXV34).
inline void gpu_clamp_decode(uint64_t reg, GpuTextureUpload& t) {
  t.wrap_u = uint32_t(reg & 3u);
  t.wrap_v = uint32_t((reg >> 2) & 3u);
  t.clamp_min_u = uint32_t((reg >> 4) & 0x3FFu);
  t.clamp_max_u = uint32_t((reg >> 14) & 0x3FFu);
  t.clamp_min_v = uint32_t((reg >> 24) & 0x3FFu);
  t.clamp_max_v = uint32_t((reg >> 34) & 0x3FFu);
}

struct GpuDrawPlan {
  int tier = 0;                       // tier do batch (gate abaixo)
  uint32_t fbp = 0, fbw = 1;          // FRAME (paginas)
  uint32_t frame_psm = 0;             // CT32/CT24/CT16/CT16S
  uint32_t zbp = 0, zpsm = 0x31;      // ZBUF (paginas, PSM completo)
  bool ztest = false, zwrite = false;
  uint32_t zfunc = 1;                 // 1 ALWAYS 2 GEQUAL 3 GREATER
  Scissor scissor{0, 0, 0, 0};
  int32_t bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;  // bbox clipado [x0,x1)
  std::vector<std::array<GpuPlanVertex, 3>> tris;
  // Segmento por tri (paralelo a tris; vazio = estado unico do
  // plano, caminho legado submit_plan). Sink agrupa runs de
  // mesmo segmento num draw com uniform proprio (clamp etc).
  std::vector<GpuSegState> tri_segs;
  GpuTextureUpload texture{};
  // Blend GS (PRIM.ABE + ALPHA + COLCLAMP + PABE).
  bool abe = false;
  uint64_t alpha_reg = 0;
  bool colclamp = true;
  bool pabe = false;
  // Fog (PRIM.FGE + FOGCOL). Default OFF: core ignora fog hoje.
  bool fog_enable = false;
  uint32_t fogcol = 0;  // 0x00BBGGRR
  // Atest (tiers T2/T3): fail=Keep discard; FbOnly/ZbOnly/
  // RgbOnly dual-pass por prim no sink (rt8, ordem preservada).
  bool atest_keep = false;  // algum segmento com atest ligado
  uint32_t atest_func = 1, atest_ref = 0;
  uint32_t atest_fail = 0;  // afail do 1o segmento com atest
  bool sprite_quads = false;  // subrects = cobertura exata (seed-skip)
  // CLUT snapshot do batch (T3 indexado): decode usa esta, nao a
  // CLUT vigente do core (que pode ter recarregado apos a captura).
  bool clut_present = false;
  uint32_t clut[512] = {};
  // Estado que o sink recusa (contado), nunca aproxima:
  bool atest_enable = false;
  uint32_t fbmsk = 0;
  bool empty() const { return tris.empty(); }
};

// --- Gate de tier + conversao batch -> plano --------------------
// O sink so desenha o que esta provado por tier; qualquer outra
// forma recusa com motivo contado e o core faz replay CPU
// bit-identico. Nunca desenhar ignorando textura/blend/atest:
// - T1 tri sem TME/ABE/atest: conversao exata.
// - T3 tri (TME indexado T4/T8 MODULATE/DECAL ou sem TME), ABE
//   ausente ou identidade (desenha Src, exato), atest off/Keep
//   (discard), fog NAO aplicado (core ignora FGE), textura com
//   CLUT snapshot do batch, wrap 0..3 (REGION_CLAMP/REPEAT no
//   shader com MIN/MAX; regiao fora da textura recusa).
// - T2 sprite const: quad nos cantos de cobertura CPU (centro+
//   meio-pixel), exato p/ qualquer alinhamento. Sprite texop
//   CT32: so alinhado a pixel e UV 1:1 inteiro (a formula CPU de
//   passo truncado+clamp nao e interpolacao linear geral; fora
//   disso recusa SpriteAlign contada, replay CPU).
// Blend real, tier 0/4+, sprite em batch de tri e vice-versa:
// recusa TierGate/BlendReal. HUD nunca chega (classifier).
enum class GpuSinkRefusal : uint8_t;  // definido abaixo
inline GpuSinkRefusal gpu_plan_from_batch_gated(const GpuTriBatch& b,
                                                GpuDrawPlan& p);

inline GpuDrawPlan gpu_plan_from_batch(const GpuTriBatch& b) {
  GpuDrawPlan p;
  // Compat: chamador antigo so tinha T1 (st.tier nem existia);
  // gate completo e o caminho do sink (submit usa gated e conta).
  if (b.st.tier == 0 && !b.tris.empty() && b.sprites.empty()) {
    GpuTriBatch t1 = b;
    t1.st.tier = 1;
    (void)gpu_plan_from_batch_gated(t1, p);
    return p;
  }
  (void)gpu_plan_from_batch_gated(b, p);
  return p;
}

// Sprite GS -> quad de 2 tris. (x0,y0)-(x1,y1) em pixels GS
// (cantos ja resolvidos pelo chamador a partir dos 2 vertices;
// cor/Z do sprite sao os do 2o vertice no GS), UV em texels nos
// cantos correspondentes. Ordem de winding nao importa (sem cull).
inline void gpu_sprite_quad(GpuDrawPlan& p, float x0, float y0,
                            float x1, float y1, float u0, float v0,
                            float u1, float v1, uint32_t rgba,
                            uint32_t z, uint8_t fog = 255) {
  const GpuPlanVertex a{x0, y0, rgba, z, u0, v0, fog};
  const GpuPlanVertex b{x1, y0, rgba, z, u1, v0, fog};
  const GpuPlanVertex c{x1, y1, rgba, z, u1, v1, fog};
  const GpuPlanVertex d{x0, y1, rgba, z, u0, v1, fog};
  p.tris.push_back({a, b, c});
  p.tris.push_back({a, c, d});
  const int ix0 = int(std::floor(std::min(x0, x1)));
  const int iy0 = int(std::floor(std::min(y0, y1)));
  const int ix1 = int(std::ceil(std::max(x0, x1)));
  const int iy1 = int(std::ceil(std::max(y0, y1)));
  if (p.tris.size() == 2) {
    p.bx0 = ix0; p.by0 = iy0; p.bx1 = ix1; p.by1 = iy1;
  } else {
    p.bx0 = std::min(p.bx0, ix0); p.by0 = std::min(p.by0, iy0);
    p.bx1 = std::max(p.bx1, ix1); p.by1 = std::max(p.by1, iy1);
  }
}

// --- Blend GS -> fixed-function dual-source ---------------------
// Equacao GS: out_rgb = ((A-B)*C>>7)+D, out_a = As, com
// A/B/D em {Src,Dst,0} e C em {As,Ad,FIX}. Como nao ha termo
// constante, out = alfa(C)*Src + beta(C)*Dst com coeficientes em
// {0,1,C/128,1-C/128,-C/128,1+C/128}. O shader pre-multiplica
// alfa(C) em out0 e escreve out1.a=C/128 p/ o fator de beta
// (dual-source; C=As ou FIX, C=Ad nao esta disponivel no shader
// -> recusa). Alfa: One/Zero/Add = As.
// Valores numericos = DkBlendOp/DkBlendFactor do deko3d (zlib),
// duplicados p/ o plano ser puro; o sink faz cast direto e o
// teste host confere a algebra contra gs_alpha_blend_eq.
enum class GpuBlendOp : uint32_t { Add = 1, Sub = 2, RevSub = 3 };
enum class GpuBlendFactor : uint32_t {
  Zero = 1, One = 2, Src1Alpha = 18, InvSrc1Alpha = 19,
};
struct GpuBlendState {
  bool supported = false;
  GpuBlendOp op = GpuBlendOp::Add;
  GpuBlendFactor dst_factor = GpuBlendFactor::Zero;
  // Shader pre-multiplica: out0.rgb = Src*(base + k*C/128)
  // (sinal ajustado ao op), src_factor fixo One. Cobre alfa(C)
  // qualquer, inclusive 1+C/128; so beta(C)=1+C/128 (A=Dst,
  // B!=Dst, D=Dst) nao tem fator e e recusado.
  int src_coef_base = 1, src_coef_k = 0;
  // C = As (src_alpha) ou FIX (fix); out1.a = C/128 p/ o fator.
  bool c_is_src_alpha = true;
  uint8_t fix = 0;
  // rt12c: premul fora de [0,1] com termo dst de sinal oposto
  // (gs_alpha_premul_unsafe): clamp UNORM de out0 quebraria o
  // pixel em silencio. supported=false, recusa PremulClamp.
  bool premul_unsafe = false;
};

namespace gpu_plan_detail {
// Coeficiente simbolico de Src/Dst: valor = base + k*(C/128).
struct Coef { int base; int k; };  // base,k em {-1,0,1}
inline Coef coef_of(AlphaColorSel a, AlphaColorSel b, AlphaColorSel d,
                    AlphaColorSel which) {
  Coef c{0, 0};
  if (a == which) c.k += 1;
  if (b == which) c.k -= 1;
  if (d == which) c.base += 1;
  return c;
}
// Fator fixed-function p/ beta (sinal vai p/ o op). beta=1+C/128
// nao existe como fator -> false (recusa contada).
inline bool dst_factor_for(Coef c, GpuBlendFactor& f, int& sign) {
  if (c.base == 0 && c.k == 0) { f = GpuBlendFactor::Zero; sign = 0; return true; }
  if (c.base == 1 && c.k == 0) { f = GpuBlendFactor::One; sign = 1; return true; }
  if (c.base == 0 && c.k == 1) { f = GpuBlendFactor::Src1Alpha; sign = 1; return true; }
  if (c.base == 0 && c.k == -1) { f = GpuBlendFactor::Src1Alpha; sign = -1; return true; }
  if (c.base == 1 && c.k == -1) { f = GpuBlendFactor::InvSrc1Alpha; sign = 1; return true; }
  return false;
}
}  // namespace gpu_plan_detail

inline GpuBlendState gpu_blend_state(uint64_t alpha_reg) {
  GpuBlendState s;
  if (!valid_alpha_equation(alpha_reg)) return s;
  const AlphaEquation e = decode_alpha(alpha_reg);
  if (e.c == AlphaFactorSel::DestinationAlpha) return s;  // sem Ad
  using namespace gpu_plan_detail;
  const Coef cs = coef_of(e.a, e.b, e.d, AlphaColorSel::Source);
  const Coef cd = coef_of(e.a, e.b, e.d, AlphaColorSel::Destination);
  s.premul_unsafe = gs_alpha_premul_unsafe(alpha_reg);
  int sign = 0;
  if (!dst_factor_for(cd, s.dst_factor, sign)) return s;
  // Add: out0+fd*dst; Sub: out0-fd*dst (beta negativo).
  s.op = sign < 0 ? GpuBlendOp::Sub : GpuBlendOp::Add;
  s.src_coef_base = cs.base;
  s.src_coef_k = cs.k;
  s.c_is_src_alpha = e.c == AlphaFactorSel::SourceAlpha;
  s.fix = e.fix;
  s.supported = !s.premul_unsafe;
  return s;
}

// Modelo float do blend fixed-function (o que o Tegra calcula,
// antes do arredondamento UNORM): p/ prova host da algebra.
inline uint32_t gpu_blend_model(uint32_t src, uint32_t dst,
                                const GpuBlendState& s) {
  const float sa = float(src >> 24);
  const float c = (s.c_is_src_alpha ? sa : float(s.fix)) / 128.0f;
  const float premul = float(s.src_coef_base) + float(s.src_coef_k) * c;
  const auto factor = [c](GpuBlendFactor f) {
    switch (f) {
      case GpuBlendFactor::Zero: return 0.0f;
      case GpuBlendFactor::One: return 1.0f;
      case GpuBlendFactor::Src1Alpha: return c;
      case GpuBlendFactor::InvSrc1Alpha: return 1.0f - c;
    }
    return 0.0f;
  };
  const float fd = factor(s.dst_factor);
  uint32_t out = (src & 0xFF000000u);  // alfa = As
  for (int ch = 0; ch < 3; ++ch) {
    const float sv = float((src >> (8 * ch)) & 0xFFu) * premul;
    const float dv = float((dst >> (8 * ch)) & 0xFFu);
    const float v = s.op == GpuBlendOp::Sub ? sv - fd * dv
                                            : sv + fd * dv;
    const int iv = int(std::lround(std::clamp(v, 0.0f, 255.0f)));
    out |= uint32_t(iv) << (8 * ch);
  }
  return out;
}

// rt12c modelo COM clamp UNORM de out0.rgb e out1.a em [0,1]
// antes do blend (pior caso do hardware): prova host exaustiva
// de que o conjunto suportado (fora do dominio dual C>128 da
// sonda) sai a +-1 LSB mesmo se o Tegra clampar a saida do
// fragmento. Dentro do dominio dual, so C<=128 e provado aqui;
// C>128 depende da sonda estagio5 (pixel logado) ou recusa.
inline uint32_t gpu_blend_model_clamped(uint32_t src, uint32_t dst,
                                        const GpuBlendState& s) {
  const float sa = float(src >> 24);
  const float c = (s.c_is_src_alpha ? sa : float(s.fix)) / 128.0f;
  const float c_clamped = std::clamp(c, 0.0f, 1.0f);  // out1.a
  const float premul = float(s.src_coef_base) + float(s.src_coef_k) * c;
  const auto factor = [c_clamped](GpuBlendFactor f) {
    switch (f) {
      case GpuBlendFactor::Zero: return 0.0f;
      case GpuBlendFactor::One: return 1.0f;
      case GpuBlendFactor::Src1Alpha: return c_clamped;
      case GpuBlendFactor::InvSrc1Alpha: return 1.0f - c_clamped;
    }
    return 0.0f;
  };
  const float fd = factor(s.dst_factor);
  uint32_t out = (src & 0xFF000000u);
  for (int ch = 0; ch < 3; ++ch) {
    const float sv = std::clamp(
        float((src >> (8 * ch)) & 0xFFu) * premul, 0.0f, 255.0f);
    const float dv = float((dst >> (8 * ch)) & 0xFFu);
    const float v = s.op == GpuBlendOp::Sub ? sv - fd * dv
                                            : sv + fd * dv;
    const int iv = int(std::lround(std::clamp(v, 0.0f, 255.0f)));
    out |= uint32_t(iv) << (8 * ch);
  }
  return out;
}

// Blend dual-source com C>128 possivel (As>128 ou FIX>128): o
// fator Src1Alpha/InvSrc1Alpha do Tegra com alfa>1 nao era
// provado; sonda de bringup decide (falhou = recusa contada,
// nunca massa recusada sem prova -- alpha 0x44 e a maioria).
inline bool gpu_blend_c_over_128(const GpuBlendState& s) {
  return s.supported && (s.c_is_src_alpha || s.fix > 128u) &&
         (s.dst_factor == GpuBlendFactor::Src1Alpha ||
          s.dst_factor == GpuBlendFactor::InvSrc1Alpha);
}

// Fog (forma padrao, NAO provada contra GS; core ignora fog):
// rgb = (src*F + fogcol*(255-F))/255, alfa intacto.
inline uint32_t gpu_fog_apply(uint32_t rgba, uint32_t fogcol, uint8_t f) {
  uint32_t out = rgba & 0xFF000000u;
  for (int ch = 0; ch < 3; ++ch) {
    const uint32_t sv = (rgba >> (8 * ch)) & 0xFFu;
    const uint32_t fv = (fogcol >> (8 * ch)) & 0xFFu;
    out |= ((sv * f + fv * (255u - f)) / 255u) << (8 * ch);
  }
  return out;
}

// --- Recusas do sink (contadas, nunca silenciosas) --------------
enum class GpuSinkRefusal : uint8_t {
  None = 0,
  Empty,
  TooManyTris,
  BboxTooBig,      // bbox fora do teto do RT
  BboxOutsideFb,   // bbox nao intersecta o FB (nada a desenhar:
                   // sink trata como sucesso vazio, nao recusa)
  Z32,             // Z32 nao cabe exato em float (so Z24)
  ZFunc,           // zfunc fora de ALWAYS/GEQUAL/GREATER
  Atest,           // alpha test (fail actions) fora do sink
  Fbmsk,           // mascara parcial de FB
  BlendEquation,   // ALPHA invalido ou C=DstAlpha
  BlendPabe,       // PABE condicional por pixel
  BlendWrap,       // COLCLAMP=0 (wrap &0xFF, sem forma fixed)
  TexTooBig,
  TexPsm,          // PSM de textura nao decodificavel via texel_rgba
  Dead,            // fence timeout anterior: sink morto, replay CPU
  NotReady,        // init falhou/nao rodou (alocacao/shader)
  TierGate,        // tier fora de T1/T2/T3 ou forma nao provada
  ClampMode,       // regiao CLAMP (mode 2/3) fora da textura
  SpriteAlign,     // sprite tex nao alinhado 1:1 (formula CPU trunc)
  BlendReal,       // ABE nao-identidade num tier (classificador barra)
  SmallBatch,      // batch pequeno: seed/readback/fence custam mais
                   // que o raster CPU (truque ports: limiar)
  Feedback,        // footprint da textura cruza dirty do RT ou
                   // bbox do batch: decode snapshot != amostra CPU
  FbZAlias,        // FB e Z nas mesmas paginas com zwrite: merge de
                   // depth sobrescreveria o merge de cor (log bqtd)
  PremulClamp,     // rt12c: premul fora de [0,1] c/ dst oposto
  Count
};
inline constexpr int kGpuSinkRefusals = int(GpuSinkRefusal::Count);
inline const char* gpu_sink_refusal_name(GpuSinkRefusal r) {
  switch (r) {
    case GpuSinkRefusal::None: return "none";
    case GpuSinkRefusal::Empty: return "empty";
    case GpuSinkRefusal::TooManyTris: return "too_many_tris";
    case GpuSinkRefusal::BboxTooBig: return "bbox_too_big";
    case GpuSinkRefusal::BboxOutsideFb: return "bbox_outside_fb";
    case GpuSinkRefusal::Z32: return "z32";
    case GpuSinkRefusal::ZFunc: return "zfunc";
    case GpuSinkRefusal::Atest: return "atest";
    case GpuSinkRefusal::Fbmsk: return "fbmsk";
    case GpuSinkRefusal::BlendEquation: return "blend_eq";
    case GpuSinkRefusal::BlendPabe: return "blend_pabe";
    case GpuSinkRefusal::BlendWrap: return "blend_wrap";
    case GpuSinkRefusal::TexTooBig: return "tex_too_big";
    case GpuSinkRefusal::TexPsm: return "tex_psm";
    case GpuSinkRefusal::Dead: return "dead";
    case GpuSinkRefusal::NotReady: return "not_ready";
    case GpuSinkRefusal::TierGate: return "tier_gate";
    case GpuSinkRefusal::ClampMode: return "clamp_mode";
    case GpuSinkRefusal::SpriteAlign: return "sprite_align";
    case GpuSinkRefusal::BlendReal: return "blend_real";
    case GpuSinkRefusal::SmallBatch: return "small_batch";
    case GpuSinkRefusal::Feedback: return "feedback";
    case GpuSinkRefusal::FbZAlias: return "fb_z_alias";
    case GpuSinkRefusal::PremulClamp: return "premul_clamp";
    default: return "?";
  }
}

// Depth so importa se escreve ou se testa com func != ALWAYS.
// ZTE=ALWAYS + ZMSK (sem escrita) e o clear fullscreen do present2
// (log xull: sprite const 2/524288px, zpsm Z32 recusado): o pixel
// passa sempre e o Z nao muda, entao o sink desenha sem depth --
// sem seed/copy ZF32 e sem exigir Z24. Idem sem teste e sem escrita.
inline bool gpu_plan_depth_needed(const GpuDrawPlan& p) {
  return p.zwrite || (p.ztest && p.zfunc != 1u);
}

// --- Truques P0/P1 dos ports >30fps (23/12/2026) ----------------
// RT residente de verdade (sem seed/readback entre batches) exige
// invalidacao do core quando CPU prim/xfer escreve a VRAM -- sem
// epoch provado, RT velho viraria segunda autoridade. Minimo
// seguro agora, sem mudar semantica:
// 1) So desvia o que a CPU faz caro E em batch que amortiza.
//    Log bqtd (rt3, present=300): o unico desvio era sprite
//    const (tiras 64x448 de clear, 5474 prims/551 submits ~20
//    tris) -- familia que a CPU ja resolve com const_fill por
//    pagina em bandas (quase gratis) e que na GPU pagou seed
//    1,22GB + readback 1,23GB + merge pixel-a-pixel swizzle
//    27,4s (~50ms/materialize, hits=0, mat=inval=551: barreira
//    xfer/cpuprim invalida o epoch a cada batch, residency
//    nunca amortiza). Present piorou 50/75/100 -> 50/150/251.
//    Merge ~87ns/px + seed ~16ns/px > raster CPU medido
//    (tri direto ~52ns/px, sprite ~26ns/px): area grande NAO
//    salva o ratio, so batch com muitos tris por seed/merge
//    (continuacao residente hit/dirty, no sink) tem ganho
//    plausivel. Sprite const (T2 sem textura) nunca desvia:
//    const_fill CPU e o caminho provado (core nem captura).
//    Recusa SmallBatch contada -> replay CPU.
// 2) Quad unico cobrindo a regiao inteira, sem blend e sem
//    atest-discard: todo pixel da regiao e escrito pelo draw,
//    seed de cor e lixo -- pula seed (clear fullscreen do xull
//    era exatamente isso). Depth idem se ALWAYS+escrita ou
//    depth irrelevante. Readback/merge continua (VRAM unica).
inline constexpr int64_t kGpuMinRegionPxManyTris = 8192;
inline constexpr size_t kGpuManyTris = 64;
// Recalibracao log qhgu (rt4): com segmento por prim o batch
// nao quebra mais em clamp/alpha/test (era ~1,3 prim/batch,
// refuse_small=515682) e o epoch/cache sobrevivem entre
// batches -- seed/merge amortizam na residencia e o custo que
// a GPU evita e o setup+raster CPU por tri. Batch denso de
// tris pequenos (combate) vale mesmo com area util menor;
// area grande com poucos tris segue fora (merge/px > raster).
inline bool gpu_plan_worth_gpu(const GpuDrawPlan& p, int64_t region_px) {
  // Sprite const: CPU const_fill quando epoch frio (core nem
  // desvia); com epoch vivo o sink aceita pelo hit/dirty, e
  // tira grande vale mesmo fria (quad sem seed, rt8).
  if (p.tier == 2 && !p.texture.present)
    return region_px >= 32768;
  const size_t n = p.tris.size();
  // B5: copia fullscreen de poucos sprites (decode+upload do
  // crop) perde p/ linear/defer CPU; lote de sprites vale.
  if (p.tier == 2 && p.texture.present && n < 16 &&
      region_px > 32768)
    return false;
  // rt7 (log 4hrq refuse_small=19531 batches ~2 prims): com
  // crop de textura o submit nao paga mais 4MB; batch denso
  // pequeno e sprite grande unico valem. Recusa so o batch
  // frio pequeno sem residencia (sink bypassa com dirty/hit).
  // rt12 (log tpv6 refuse_small=471901 batches/585040 prims,
  // tier2 submit=22): limiar frio menor -- aceitar cria o epoch
  // e os batches seguintes batem residente/direct; recusar frio
  // repetia a recusa a cada troca de chave sem nunca residir.
  return (region_px >= kGpuMinRegionPxManyTris && n >= 8) ||
         (region_px >= 4096 && n >= 16) ||
         (region_px >= 16384 && n >= 4) ||
         (region_px >= 32768 && n >= 8) || n >= 128 ||
         region_px >= 65536;
}

// Quad = 2 tris cujos 6 vertices sao os 4 cantos da regiao
// (sprite const/texop do T2 e o caso real). Cobertura de
// retangulo alinhado a pixel e exata no Tegra e na CPU.
inline bool gpu_plan_full_cover_quad(const GpuDrawPlan& p, int rx0,
                                     int ry0, int rx1, int ry1) {
  if (p.tris.size() != 2) return false;
  int corners = 0;
  for (const auto& tri : p.tris)
    for (const auto& v : tri) {
      const bool cx = v.x == float(rx0) || v.x == float(rx1);
      const bool cy = v.y == float(ry0) || v.y == float(ry1);
      if (!cx || !cy) return false;
      corners |= 1 << ((v.x == float(rx1) ? 1 : 0) |
                       (v.y == float(ry1) ? 2 : 0));
    }
  return corners == 0xF;
}
inline bool gpu_plan_seed_color_needed(const GpuDrawPlan& p, int rx0,
                                       int ry0, int rx1, int ry1) {
  if (p.abe || p.atest_keep || p.fbmsk != 0) return true;
  // rt11: ztest!=ALWAYS rejeita pixel do sprite/full-cover e o
  // merge devolvia lixo do RT nesse pixel (seed_skip=13840 no
  // log 77lx com bug visual em massa). Cobertura geometrica nao
  // e cobertura escrita quando o depth decide.
  if (p.ztest && p.zfunc != 1u) return true;
  for (const GpuSegState& g : p.tri_segs)
    if (g.ztest && g.zfunc != 1u) return true;
  if (p.sprite_quads) return false;  // quad cobre o subrect todo
  return !gpu_plan_full_cover_quad(p, rx0, ry0, rx1, ry1);
}
// Mascara de escrita por canal do FBMSK byte-mask (bit=escreve).
inline uint32_t gpu_fbmsk_color_mask(uint32_t fbmsk) {
  uint32_t m = 0;
  for (int i = 0; i < 4; ++i)
    if (((fbmsk >> (8 * i)) & 0xFFu) == 0) m |= 1u << i;
  return m;
}
inline bool gpu_fbmsk_byte_mask(uint32_t fbmsk) {
  for (int i = 0; i < 4; ++i) {
    const uint32_t b = (fbmsk >> (8 * i)) & 0xFFu;
    if (b != 0 && b != 0xFFu) return false;
  }
  return true;
}
// Func de atest invertida (dual-pass fail rt8).
inline uint32_t gpu_atest_invert(uint32_t f) {
  switch (f & 7u) {
    case 0: return 1; case 1: return 0;
    case 2: return 5; case 5: return 2;
    case 3: return 6; case 6: return 3;
    default: return f ^ 3u;  // 4<->7
  }
}
inline bool gpu_plan_seed_depth_needed(const GpuDrawPlan& p, int rx0,
                                       int ry0, int rx1, int ry1) {
  if (!gpu_plan_depth_needed(p)) return false;
  if (p.ztest && p.zfunc != 1u) return true;  // compara com dst
  if (p.atest_keep) return true;              // discard preserva Z
  return !gpu_plan_full_cover_quad(p, rx0, ry0, rx1, ry1);
}

// Validacao pura do plano (host e Switch usam a mesma). Bbox e
// clipado ao FB/scissor pelo sink antes de semear; aqui so o teto.
inline GpuSinkRefusal gpu_plan_validate(const GpuDrawPlan& p) {
  if (p.tris.empty()) return GpuSinkRefusal::Empty;
  if (p.tris.size() > kGpuPlanMaxTris) return GpuSinkRefusal::TooManyTris;
  const int w = p.bx1 - p.bx0, h = p.by1 - p.by0;
  if (w <= 0 || h <= 0) return GpuSinkRefusal::BboxOutsideFb;
  if (w > kGpuRtMaxW || h > kGpuRtMaxH) return GpuSinkRefusal::BboxTooBig;
  if (p.atest_enable && !p.atest_keep) return GpuSinkRefusal::Atest;
  if (!gpu_fbmsk_byte_mask(p.fbmsk)) return GpuSinkRefusal::Fbmsk;
  if (gpu_plan_depth_needed(p)) {
    // ZF32 guarda z/2^24: exato p/ Z24 e Z16 (classifier exige
    // vertice <=0xFFFF p/ Z16), nao p/ Z32.
    if (p.zpsm != 0x31u && p.zpsm != 0x32u && p.zpsm != 0x3Au)
      return GpuSinkRefusal::Z32;
    if (p.zfunc < 1 || p.zfunc > 3) return GpuSinkRefusal::ZFunc;
  }
  // FB/Z alias com zwrite (log bqtd: tiras de clear fbp==zbp):
  // seed le as mesmas palavras como cor e depth, e o merge de
  // depth (depois do de cor) sobrescreve a cor com o Z nas
  // paginas que os dois merges tocam -- retangulo preto +
  // geometria seguinte rejeitada/translucida. Paginas tocadas
  // = bbox do plano (merge so nela); bases disjuntas nessa
  // bbox passam (layout real fbp0/zbp210). CPU pipe/const_fill
  // tratam alias por pixel; sink recusa contado e replaya.
  // Sem zwrite nao ha merge de depth e nao colide.
  if (p.frame_psm != sw::PSMCT32 && p.frame_psm != sw::PSMCT24 &&
      p.frame_psm != sw::PSMCT16 && p.frame_psm != sw::PSMCT16S)
    return GpuSinkRefusal::TierGate;
  if (p.zwrite) {
    // Paginas por PSM: CT16/Z16 pagina 64x64, resto 64x32.
    const int32_t ph_f = (p.frame_psm == sw::PSMCT16 ||
                          p.frame_psm == sw::PSMCT16S) ? 64 : 32;
    const int32_t ph_z = (p.zpsm == sw::PSMZ16 ||
                          p.zpsm == sw::PSMZ16S) ? 64 : 32;
    const uint32_t fbw = std::max<uint32_t>(1, p.fbw);
    auto range = [&](int32_t ph, uint32_t& lo, uint32_t& hi) {
      const int32_t cx0 = std::max<int32_t>(0, p.bx0) >> 6;
      const int32_t cx1 = (p.bx1 - 1) >> 6;
      const int32_t cy0 = std::max<int32_t>(0, p.by0) / ph;
      const int32_t cy1 = (p.by1 - 1) / ph;
      lo = uint32_t(cy0) * fbw + uint32_t(cx0);
      hi = uint32_t(cy1) * fbw + uint32_t(cx1) + 1u;
    };
    uint32_t flo, fhi, zlo, zhi;
    range(ph_f, flo, fhi);
    range(ph_z, zlo, zhi);
    if (p.fbp + flo < p.zbp + zhi && p.zbp + zlo < p.fbp + fhi)
      return GpuSinkRefusal::FbZAlias;
  }
  if (p.abe && !valid_alpha_equation(p.alpha_reg))
    return GpuSinkRefusal::BlendEquation;  // rt68: resto exato feedback
  if (p.texture.present) {
    if (p.texture.width() > kGpuTexMaxW ||
        p.texture.height() > kGpuTexMaxH)
      return GpuSinkRefusal::TexTooBig;
    if (!sw::psm_known(p.texture.tex0.psm) ||
        p.texture.tex0.psm >= 0x30u)  // Z nao e textura
      return GpuSinkRefusal::TexPsm;
    // rt12: T8/T4 tbw impar/<2 LIBERADO com prova (log tpv6
    // rej_texfmt=621893): o enderecamento GS (off_t8/off_t4) usa
    // stride tbw>>1 e footprint/hash usam o MESMO stride
    // (gpu_tex_page_geom, tbw=1 -> stride 1 = superconjunto das
    // paginas lidas, falso miss nunca hit velho). Decode e
    // texel_rgba, identico ao fetch CPU. Prova host rt12_pure:
    // toda pagina lida por read_px esta no footprint, tbw 1/3/5.
  }
  return GpuSinkRefusal::None;
}


// Corpo do gate (declarado acima, apos GpuSinkRefusal/validate).
inline GpuSinkRefusal gpu_plan_from_batch_gated(const GpuTriBatch& b,
                                                GpuDrawPlan& p) {
  p = GpuDrawPlan{};
  const GpuBatchState& st = b.st;
  p.tier = st.tier;
  if (st.tier < 1 || st.tier > 3) return GpuSinkRefusal::TierGate;
  if (b.empty()) return GpuSinkRefusal::Empty;
  // Forma por tier: sprite so T2, tri so T1/T3, nunca misturado.
  if (st.tier == 2 && !b.tris.empty()) return GpuSinkRefusal::TierGate;
  if (st.tier != 2 && !b.sprites.empty()) return GpuSinkRefusal::TierGate;
  if (st.tier == 1 && (st.tme || st.abe || st.atest || st.fge))
    return GpuSinkRefusal::TierGate;
  // Segmentos por prim (batch legado sem segs = estado unico).
  // Blend/atest/clamp validados POR SEGMENTO: batch segmentado
  // mistura clamp/alpha/test sem quebrar (log qhgu).
  auto seg_of_st = [&]() {
    GpuSegState g;
    g.clamp_reg = st.clamp_reg; g.alpha_reg = st.alpha_reg;
    g.test_reg = st.test_reg; g.tex1_reg = st.tex1_reg;
    g.fogcol = st.fogcol; g.scissor = st.scissor;
    g.abe = st.abe; g.fge = st.fge;
    g.pabe = st.pabe; g.colclamp = st.colclamp;
    g.atest = st.atest; g.atest_func = st.atest_func;
    g.atest_ref = st.atest_ref;
    g.ztest = b.ztest; g.zwrite = b.zwrite; g.zfunc = b.zfunc;
    g.tex_tfx = st.tex_tfx; g.tex_tcc = st.tex_tcc;
    return g;
  };
  const std::vector<GpuSegState>& prim_segs =
      st.tier == 2 ? b.sprite_segs : b.tri_segs;
  const size_t n_prims = st.tier == 2 ? b.sprites.size() : b.tris.size();
  std::vector<GpuSegState> segs;
  segs.reserve(n_prims);
  for (size_t i = 0; i < n_prims; ++i)
    segs.push_back(i < prim_segs.size() ? prim_segs[i] : seg_of_st());
  for (GpuSegState& g : segs) {
    // C=DstAlpha + FRAME CT24 == FIX 128 (dst alfa CPU = 0x80).
    if (g.abe && ((g.alpha_reg >> 4) & 3u) == 1u &&
        st.frame_psm == sw::PSMCT24)
      g.alpha_reg = (g.alpha_reg & ~0x30ull & ~(0xFFull << 32)) |
                    (2ull << 4) | (128ull << 32);
    // Blend: tiers so aceitam ABE ausente ou identidade (A==B,D=Src).
    const bool blend_identity =
        g.abe && (g.alpha_reg & 3u) == ((g.alpha_reg >> 2) & 3u) &&
        ((g.alpha_reg >> 6) & 3u) == 0u &&
        (g.alpha_reg & 3u) <= 2u && ((g.alpha_reg >> 4) & 3u) <= 2u;
    // rt68: blend real valido desenha exato via feedback
    // (0x44/premul/C=Ad/PABE/COLCLAMP inclusos); so equacao
    // invalida recusa contado p/ replay CPU.
    if (g.abe && !blend_identity &&
        !valid_alpha_equation(g.alpha_reg)) {
      p.alpha_reg = g.alpha_reg;
      return GpuSinkRefusal::BlendReal;
    }
    // Atest: fail qualquer (Keep discard; resto dual-pass).
    if (g.zfunc < 1 || g.zfunc > 3) return GpuSinkRefusal::ZFunc;
    // tfx qualquer: shader == apply_tfx (HIGHLIGHT incluso).
  }
  for (const GpuSegState& g : segs)
    if (g.atest) {
      p.atest_keep = true;
      p.atest_func = g.atest_func & 7u;
      p.atest_ref = g.atest_ref & 0xFFu;
      p.atest_fail = uint32_t((g.test_reg >> 12) & 3u);
    }
  p.fbmsk = st.fbmsk;
  if (!gpu_fbmsk_byte_mask(p.fbmsk)) return GpuSinkRefusal::Fbmsk;
  p.sprite_quads = st.tier == 2;
  p.fbp = b.fbp; p.fbw = b.fbw; p.zbp = b.zbp; p.zpsm = b.zpsm;
  p.frame_psm = st.frame_psm;
  p.ztest = false; p.zwrite = false; p.zfunc = b.zfunc;
  for (const GpuSegState& g : segs) {
    p.ztest |= g.ztest; p.zwrite |= g.zwrite;
  }
  // rt11: scissor do plano = UNIAO dos segmentos (era o da 1a
  // prim: clipava prim posterior com scissor maior no sink).
  // Cada draw segue clipado pelo scissor do seu segmento.
  p.scissor = b.scissor;
  for (const GpuSegState& g : segs) {
    p.scissor.x0 = std::min(p.scissor.x0, g.scissor.x0);
    p.scissor.y0 = std::min(p.scissor.y0, g.scissor.y0);
    p.scissor.x1 = std::max(p.scissor.x1, g.scissor.x1);
    p.scissor.y1 = std::max(p.scissor.y1, g.scissor.y1);
  }
  p.pabe = false; p.colclamp = true;
  for (const GpuSegState& g : segs)
    if (g.abe) { p.pabe |= g.pabe; p.colclamp &= g.colclamp; }
  p.bx0 = b.bx0; p.by0 = b.by0; p.bx1 = b.bx1; p.by1 = b.by1;
  p.abe = false;  // identidade/ausente: desenha Src exato
  for (const GpuSegState& g : segs)
    if (g.abe && !((g.alpha_reg & 3u) == ((g.alpha_reg >> 2) & 3u) &&
                   ((g.alpha_reg >> 6) & 3u) == 0u)) {
      p.abe = true; p.alpha_reg = g.alpha_reg;
    }
  p.fog_enable = false;  // core ignora FGE; sink idem (pixel igual)
  p.fogcol = st.fogcol;
  if (st.tme) {
    // Log 02rt: refuse_tier=1,17M batches e, pelos invariantes do
    // classifier (blend identidade, T3 so T4/T8 tfx<=1, T2 so
    // CT32), TierGate/BlendReal ~0 e SpriteAlign <= prims T2
    // (<=13,9k): >=98% era ClampMode (REGION_REPEAT do atlas).
    // Mode 2/3 agora desenha: shader aplica gpu_wrap_axis com
    // MIN/MAX do CLAMP, identico ao WrapAxis da CPU.
    // rt11: textura/crop preenchidos ANTES da recusa ClampMode
    // (refuse_fine usa o footprint p/ materializar o dirty que
    // o replay CPU vai ler; plano vazio lia textura velha).
    GpuTextureUpload clamp_tmp;
    gpu_clamp_decode(segs.empty() ? st.clamp_reg : segs[0].clamp_reg,
                     clamp_tmp);
    if (st.tex_psm >= 0x30u || !sw::psm_known(st.tex_psm))
      return GpuSinkRefusal::TierGate;  // formato decodificavel
    GpuTextureUpload& t = p.texture;
    t.present = true;
    t.tex0.tbp0 = uint16_t(st.tex_tbp0);
    t.tex0.tbw = uint16_t(std::max<uint32_t>(1, st.tex_tbw));
    t.tex0.psm = uint8_t(st.tex_psm);
    t.tex0.tw = uint8_t(st.tex_tw); t.tex0.th = uint8_t(st.tex_th);
    t.tex0.tcc = st.tex_tcc; t.tex0.tfx = uint8_t(st.tex_tfx);
    t.tex0.cbp = uint16_t(st.tex_cbp);
    t.tex0.cpsm = uint8_t(st.tex_cpsm);
    t.tex0.csa = uint8_t(st.tex_csa);
    t.tex0.cld = uint8_t(st.tex_cld);
    t.texa = Texa{uint8_t(st.texa_ta0), uint8_t(st.texa_ta1),
                  st.texa_aem};
    t.alpha_ff = st.tier == 2 && st.tex_psm == sw::PSMCT24;
    t.wrap_u = clamp_tmp.wrap_u; t.wrap_v = clamp_tmp.wrap_v;
    t.clamp_min_u = clamp_tmp.clamp_min_u;
    t.clamp_max_u = clamp_tmp.clamp_max_u;
    t.clamp_min_v = clamp_tmp.clamp_min_v;
    t.clamp_max_v = clamp_tmp.clamp_max_v;
    if (st.clut_present) {
      p.clut_present = true;
      for (int i = 0; i < 512; ++i) p.clut[i] = st.clut[i];
    } else if (st.tex_psm == 0x13u || st.tex_psm == 0x14u ||
               st.tex_psm == 0x1Bu || st.tex_psm == 0x24u ||
               st.tex_psm == 0x2Cu) {
      return GpuSinkRefusal::TexPsm;  // indexado sem snapshot CLUT
    }
    // Uniao amostrada (UV dos vertices + wrap por segmento):
    // crop do decode/upload e footprint de feedback. Quantiza
    // 64 texels p/ reuso de cache; >=3/4 da textura = inteira.
    {
      const int tw = 1 << int(st.tex_tw & 15u);
      const int th = 1 << int(st.tex_th & 15u);
      int ux0 = tw, uy0 = th, ux1 = 0, uy1 = 0;
      auto note_uv = [&](int u_lo, int u_hi, int v_lo, int v_hi,
                         const GpuSegState& g) {
        GpuTextureUpload ct;
        gpu_clamp_decode(g.clamp_reg, ct);
        int su0, su1, sv0, sv1;
        gpu_sampled_interval(u_lo, u_hi + 1, int(ct.wrap_u),
                             int(ct.clamp_min_u), int(ct.clamp_max_u),
                             tw, su0, su1);
        gpu_sampled_interval(v_lo, v_hi + 1, int(ct.wrap_v),
                             int(ct.clamp_min_v), int(ct.clamp_max_v),
                             th, sv0, sv1);
        ux0 = std::min(ux0, su0); uy0 = std::min(uy0, sv0);
        ux1 = std::max(ux1, su1); uy1 = std::max(uy1, sv1);
      };
      if (st.tier == 2) {
        for (size_t i = 0; i < b.sprites.size(); ++i) {
          const auto& sp = b.sprites[i];
          note_uv(std::min(sp.v[0].u16, sp.v[1].u16) >> 16,
                  std::max(sp.v[0].u16, sp.v[1].u16) >> 16,
                  std::min(sp.v[0].v16, sp.v[1].v16) >> 16,
                  std::max(sp.v[0].v16, sp.v[1].v16) >> 16, segs[i]);
        }
      } else {
        for (size_t i = 0; i < b.tris.size(); ++i) {
          int u_lo = b.tris[i][0].u16 >> 16, u_hi = u_lo;
          int v_lo = b.tris[i][0].v16 >> 16, v_hi = v_lo;
          for (int k = 1; k < 3; ++k) {
            u_lo = std::min(u_lo, b.tris[i][k].u16 >> 16);
            u_hi = std::max(u_hi, b.tris[i][k].u16 >> 16);
            v_lo = std::min(v_lo, b.tris[i][k].v16 >> 16);
            v_hi = std::max(v_hi, b.tris[i][k].v16 >> 16);
          }
          note_uv(u_lo, u_hi, v_lo, v_hi, segs[i]);
        }
      }
      // rt11: margem de 1 texel (clamp nos limites da textura):
      // interpolacao float/nearest na borda do crop amostravam
      // fora do slot do atlas (vizinho = lixo). Footprint e
      // hash incluem a margem via crop.
      // rt72: amostrado exato p/ footprint (sem margem).
      if (ux1 > ux0 && uy1 > uy0) {
        t.sample_x0 = std::max(0, std::min(tw, ux0));
        t.sample_y0 = std::max(0, std::min(th, uy0));
        t.sample_x1 = std::max(t.sample_x0, std::min(tw, ux1));
        t.sample_y1 = std::max(t.sample_y0, std::min(th, uy1));
      }
      ux0 = std::max(0, std::min(tw, ux0 - 4));  // rt54 crop margem
      uy0 = std::max(0, std::min(th, uy0 - 4));
      ux1 = std::max(ux0, std::min(tw, ux1 + 4));
      uy1 = std::max(uy0, std::min(th, uy1 + 4));
      if (ux1 > ux0 && uy1 > uy0 &&
          int64_t(ux1 - ux0) * (uy1 - uy0) * 4 <
              int64_t(tw) * th * 3) {
        t.crop_x = (ux0 / 64) * 64;
        t.crop_y = (uy0 / 64) * 64;
        t.crop_w = std::min(tw, ((ux1 + 63) / 64) * 64) - t.crop_x;
        t.crop_h = std::min(th, ((uy1 + 63) / 64) * 64) - t.crop_y;
      }
    }
    for (const GpuSegState& g : segs) {
      gpu_clamp_decode(g.clamp_reg, clamp_tmp);
      if (!gpu_clamp_axis_ok(clamp_tmp.wrap_u, clamp_tmp.clamp_min_u,
                             clamp_tmp.clamp_max_u,
                             1 << int(st.tex_tw & 15u)) ||
          !gpu_clamp_axis_ok(clamp_tmp.wrap_v, clamp_tmp.clamp_min_v,
                             clamp_tmp.clamp_max_v,
                             1 << int(st.tex_th & 15u)))
        return GpuSinkRefusal::ClampMode;
    }
  }
  if (st.tier == 2) {
    // Sprite -> quad de cobertura CPU exata.
    size_t spr_i = 0;
    for (const auto& sp : b.sprites) {
      const GpuSegState& sg = segs[spr_i++];
      const int32_t ax = sp.v[0].fx, bx = sp.v[1].fx;
      const int32_t ay = sp.v[0].fy, by = sp.v[1].fy;
      const int32_t x0 = std::min(ax, bx), x1 = std::max(ax, bx);
      const int32_t y0 = std::min(ay, by), y1 = std::max(ay, by);
      auto cov_lo = [](int32_t v) { return int((v - 8 + 15) >> 4); };
      auto cov_hi = [](int32_t v) { return int((v + 8) >> 4); };
      const int cx0 = cov_lo(x0), cx1 = cov_hi(x1);
      const int cy0 = cov_lo(y0), cy1 = cov_hi(y1);
      if (cx1 <= cx0 || cy1 <= cy0) continue;  // CPU tambem nao desenha
      float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
      GpuSegState seg = sg;
      if (st.tme) {
        // Formula UV exata da CPU no segmento (shader replica
        // em int32 por pixel; gpu_sprite_uv_at). Origem =
        // cobertura n scissor, onde a CPU comeca a tabela.
        const int ox = std::max(cx0, sg.scissor.x0);
        const int oy = std::max(cy0, sg.scissor.y0);
        const int64_t fw = std::max<int64_t>(1, int64_t(x1) - x0);
        const int64_t fh = std::max<int64_t>(1, int64_t(y1) - y0);
        const int64_t du = int64_t(sp.v[ax < bx ? 1 : 0].u16) -
                           sp.v[ax < bx ? 0 : 1].u16;
        const int64_t dv = int64_t(sp.v[ay < by ? 1 : 0].v16) -
                           sp.v[ay < by ? 0 : 1].v16;
        const int64_t step_u = du * 16 / fw;
        const int64_t acc_u = int64_t(sp.v[ax < bx ? 0 : 1].u16) +
            du * (int64_t(ox) * 16 + 8 - (ax < bx ? ax : bx)) / fw;
        const int64_t fy0 = int64_t(oy) * 16 + 8 - (ay < by ? ay : by);
        const int64_t P = dv * fy0;
        int64_t Q = P / fh, R = P - Q * fh;
        if (R < 0) { R += fh; --Q; }
        const int64_t dP = dv * 16;
        int64_t q = dP / fh, r = dP - q * fh;
        if (r < 0) { r += fh; --q; }
        auto fits = [](int64_t v) {
          return v >= -(1ll << 30) && v < (1ll << 30);
        };
        if (!fits(acc_u) || !fits(step_u) || (step_u < 0 ? -step_u : step_u) > (1ll << 18) ||
            !fits(Q) || !fits(q) || (q < 0 ? -q : q) > (1ll << 18) ||
            fh > 16384)  // divisao shader exata em float
          return GpuSinkRefusal::SpriteAlign;
        seg.spr_exact = true;
        seg.spr_x0 = ox; seg.spr_y0 = oy;
        seg.spr_u_acc = int32_t(acc_u);
        seg.spr_u_step = int32_t(step_u);
        seg.spr_u_lo = std::min(sp.v[0].u16, sp.v[1].u16);
        seg.spr_u_hi = std::max(sp.v[0].u16, sp.v[1].u16);
        seg.spr_v0 = sp.v[ay < by ? 0 : 1].v16;
        seg.spr_v_q0 = int32_t(Q); seg.spr_v_r0 = int32_t(R);
        seg.spr_v_q = int32_t(q); seg.spr_v_r = int32_t(r);
        seg.spr_v_fh = int32_t(fh);
        seg.spr_v_lo = std::min(sp.v[0].v16, sp.v[1].v16);
        seg.spr_v_hi = std::max(sp.v[0].v16, sp.v[1].v16);
      }
      // Quad nos cantos de cobertura (inteiros): raster Tegra de
      // retangulo alinhado cobre exatamente cx0..cx1-1.
      const GpuPlanVertex qa{float(cx0), float(cy0), sp.v[1].rgba,
                             sp.v[1].z, u0, v0, 255};
      const GpuPlanVertex qb{float(cx1), float(cy0), sp.v[1].rgba,
                             sp.v[1].z, u1, v0, 255};
      const GpuPlanVertex qc{float(cx1), float(cy1), sp.v[1].rgba,
                             sp.v[1].z, u1, v1, 255};
      const GpuPlanVertex qd{float(cx0), float(cy1), sp.v[1].rgba,
                             sp.v[1].z, u0, v1, 255};
      p.tris.push_back({qa, qb, qc});
      p.tris.push_back({qa, qc, qd});
      p.tri_segs.push_back(seg);
      p.tri_segs.push_back(seg);
    }
    if (p.tris.empty()) return GpuSinkRefusal::Empty;
    return gpu_plan_validate(p);
  }
  p.tris.reserve(b.tris.size());
  p.tri_segs = segs;
  for (const auto& t : b.tris) {
    std::array<GpuPlanVertex, 3> tri;
    for (int i = 0; i < 3; ++i)
      tri[i] = GpuPlanVertex{t[i].x, t[i].y, t[i].rgba, t[i].z,
                             float(t[i].u16) / 65536.0f,
                             float(t[i].v16) / 65536.0f, 255};
    p.tris.push_back(tri);
  }
  return gpu_plan_validate(p);
}

// rt10: chunk de copias (materialize/direct seed) limitado por
// AREA e por CONTAGEM. O chunk rt9 so limitava area: milhares
// de rects pequenos = milhares de dkCmdBufCopy* num cmdbuf de
// 64KB sem guarda (suspeito n.1 do crash rt9 ao entrar no
// combate, log kgtk). Retorna o fim exclusivo do chunk
// [begin,end); sempre avanca >=1 se begin < rects.size().
inline size_t gpu_rect_chunk_end(const std::vector<GpuRect>& rects,
                                 size_t begin, int64_t cap_px,
                                 size_t cap_count) {
  int64_t px = 0;
  size_t i = begin;
  while (i < rects.size()) {
    const int64_t a = rects[i].area();
    if (i > begin && (px + a > cap_px || i - begin >= cap_count))
      break;
    px += a;
    ++i;
  }
  return i;
}

// --- Atlas de texturas do agregado (rt8) -----------------------
// tex_image 1024x1024 vira atlas shelf: varias texturas do
// agregado residentes ao mesmo tempo (troca de textura nao
// flush mais o agregado nem re-sobe A/B/A). Slot por chave de
// conteudo; shelf rows de altura do crop; sem espaco = reset
// (sink flush o pend antes e re-sobe sob demanda, contado).
// Shader nao muda: offset do slot entra no uniform crop
// (pad = crop - slot_origem, tc cai dentro do slot).
template <int AW = kGpuAtlasW, int AH = kGpuAtlasH>
struct GpuTexAtlasT {
  static constexpr int kW = AW, kH = AH;
  // rt22: dimensao de runtime (4096x2048 tentado, 2048x2048
  // fallback de alloc). Testes antigos usam o default.
  int w_ = AW, h_ = AH;
  void set_dims(int w, int h) {
    w_ = w; h_ = h; slots.clear();
    shelf_x = shelf_y = shelf_h = 0;
  }
  struct Slot { uint64_t key = 0; int x = 0, y = 0, w = 0, h = 0;
                uint64_t last_use = 0; bool uploaded = false;
                // rt76 (CTTR MIT pools + GT4 MIT fence/presents):
                // kept = pool menu/HUD/persistente; transiente
                // nunca expulsa kept. use_serial/use_present =
                // ultimo submit que amostrou o slot; slot livre
                // em quarentena so reusa apos fence passar do
                // serial E 3 presents desde esse uso.
                bool kept = false;
                uint64_t use_serial = 0, use_present = 0;
                bool quarantined = false; };
  std::vector<Slot> slots;
  // rt17: shelf aposentada (campos mantidos p/ testes antigos;
  // nao decidem mais alocacao). Allocator guillotine/free-rect:
  // log rhv4 atlas 2048x2048 com 35% nao representado (vaos de
  // shelf) evictando vivo com free=0. Invariante em uso normal:
  // live_px + free_px == kW*kH (unrepresented == 0).
  int shelf_x = 0, shelf_y = 0, shelf_h = 0;
  // rt34 experimento isolado (Joao rt33 sink OFF: pisca
  // SUMIU, causa no caminho GPU/apresentacao; bisect rt17
  // guillotine). GPU LIGADA, alocador shelf/free-slot
  // pre-rt17: alloc em shelf + free-slot best-area com
  // split teto32, evict reusa slot da vitima NA ORIGEM
  // (sem liberar/coalescer/realocar best-fit). Veto quente
  // rt29 e telemetria mantidos (protecao, nao alocacao).
  // held/HUD/grace intocados. Correcao NAO declarada.
  bool shelf_mode = false;  // sink liga no bringup (rt34)
  uint64_t clock = 0;
  uint64_t evictions = 0;
  uint64_t splits = 0;
  uint64_t coalesces = 0, fail_protected = 0, fail_no_fit = 0;
  uint64_t multi_victims = 0, multi_max = 0, multi_calls = 0;
  uint64_t adj_victims = 0;  // rt18: vitima adjacente a free
  // rt22 log completo do atlas: alloc ok, px evictados e a
  // ultima vitima (chave curta/tamanho/idade em usos do LRU).
  uint64_t alloc_ok = 0, evict_px = 0;
  uint64_t last_victim_key = 0, last_victim_age = 0;
  int last_victim_w = 0, last_victim_h = 0;
  // rt26 (log h5cb): vitima quente/grande e o sinal do
  // ping-pong (576x576@age0 expulso a cada present). Conta
  // separado e guarda a menor idade p/ o gate do log nao
  // depender so da ultima vitima da janela.
  uint64_t victim_hot_large = 0;
  uint64_t victim_age_min = ~0ull;
  // rt29 (log dg6p rt28b): victimhot 60-94/janela tardia
  // com resetdefrag=refusethrash=0 -- a contencao rt26
  // nunca disparava porque alloc_evict (1o passo do multi)
  // e o multi rank0 expulsavam quente/grande sem o veto
  // que o assemble ja tinha. hot_blocked conta o veto:
  // so vitima quente resta = falha limpa p/ assemble/
  // contencao (reset defrag cooldown ou recusa CPU),
  // nunca ping-pong. Fora do rollback: o veto aconteceu.
  uint64_t hot_blocked = 0;
  uint64_t hot_last_resort = 0;  // rt74 tier final pos-flush
  uint64_t shelf_materialized_px = 0;  // rt75 unrep->free
  uint64_t shelf_materialize_calls = 0;
  // rt76 frente A: pools kept x transiente (CTTR MIT: kept =
  // upload persistente/menu/HUD, transiente = combate/feedback;
  // combate nunca expulsa kept), protecao do batch corrente
  // (CTTR: nunca expulsa entrada do batch), guarda de serial
  // na expulsao (CTTR) + quarentena fence+3 presents (GT4 MIT:
  // reuso de buffer so apos fence e 3 presents; fence 3D nao
  // cobre copy engine). Adaptacao limpa das ideias MIT, sem
  // copiar codigo. Quarentena conta do ultimo USO submetido
  // (hazard real = GPU ainda amostrando), nao da expulsao:
  // vitima fria LRU ja passou fence+3p e reusa na hora; vitima
  // quente fica bloqueada contado. Escape so na contencao
  // pos-flush/fence do sink, contado (rt76_quar_escape).
  uint64_t submit_serial = 0, present_serial = 0;
  uint64_t gpu_done_serial = 0;
  bool next_alloc_kept = false;
  bool quar_escape = false;
  std::vector<uint64_t> batch_keys;  // batch corrente (pend)
  uint64_t rt76_kept_blocked = 0, rt76_batch_blocked = 0;
  uint64_t rt76_quar_blocked = 0, rt76_quar_reused = 0;
  uint64_t rt76_quar_escape = 0, rt76_kept_promoted = 0;
  uint64_t kept_px() const {
    uint64_t px = 0;
    for (const Slot& sl : slots)
      if (sl.key != 0 && sl.kept)
        px += uint64_t(sl.w) * uint64_t(sl.h);
    return px;
  }
  // Teto do pool kept: 1/4 do atlas. Menu/HUD cabe; combate
  // mantem 3/4 transiente (kept ilimitado viraria o atlas
  // inteiro e todo alloc novo cairia em textoobig).
  uint64_t kept_cap_px() const {
    return uint64_t(w_) * uint64_t(h_) / 4;
  }
  bool mark_kept(uint64_t key) {
    if (key == 0) return false;
    for (Slot& sl : slots) {
      if (sl.key != key) continue;
      if (sl.kept) return true;
      if (kept_px() + uint64_t(sl.w) * uint64_t(sl.h) >
          kept_cap_px())
        return false;
      sl.kept = true;
      ++rt76_kept_promoted;
      return true;
    }
    return false;
  }
  void note_batch_key(uint64_t key) {
    if (key == 0) return;
    for (uint64_t k : batch_keys) if (k == key) return;
    batch_keys.push_back(key);
  }
  void clear_batch() { batch_keys.clear(); }
  bool batch_protected(uint64_t key) const {
    for (uint64_t k : batch_keys) if (k == key) return true;
    return false;
  }
  void note_present(uint64_t p) {
    if (p > present_serial) present_serial = p;
  }
  void note_submit(const std::vector<uint64_t>& keys,
                   uint64_t serial) {
    if (serial > submit_serial) submit_serial = serial;
    for (uint64_t k : keys)
      for (Slot& sl : slots)
        if (sl.key == k) {
          sl.use_serial = serial;
          sl.use_present = present_serial;
        }
  }
  void note_fence_done(uint64_t serial) {
    if (serial > gpu_done_serial) gpu_done_serial = serial;
  }
  bool slot_reusable(const Slot& sl) const {
    // Nunca amostrado por submit (use_serial=0): sem hazard.
    if (!sl.quarantined || quar_escape || sl.use_serial == 0)
      return true;
    return gpu_done_serial >= sl.use_serial &&
           present_serial >= sl.use_present + 3;
  }
  // Vitima pode sair? Kept so sai p/ alloc kept (pool interno,
  // custo prefere transiente); batch corrente nunca sai.
  bool evictable(const Slot& sl) {
    if (batch_protected(sl.key)) {
      ++rt76_batch_blocked;
      return false;
    }
    if (sl.kept && !next_alloc_kept) {
      ++rt76_kept_blocked;
      return false;
    }
    return true;
  }
  void quarantine_victim(Slot& sl) {
    sl.key = 0; sl.uploaded = false; sl.kept = false;
    sl.quarantined = true;
  }
  Slot* claim(Slot& sl, uint64_t key) {
    if (sl.quarantined) {
      const bool eligible = sl.use_serial == 0 ||
          (gpu_done_serial >= sl.use_serial &&
           present_serial >= sl.use_present + 3);
      if (!eligible) ++rt76_quar_escape;  // so via escape
      else if (sl.use_serial != 0) ++rt76_quar_reused;
    }
    sl.key = key; sl.uploaded = false;
    sl.kept = next_alloc_kept;
    next_alloc_kept = false;
    sl.quarantined = false;
    sl.use_serial = 0;
    sl.use_present = present_serial;
    sl.last_use = ++clock; ++alloc_ok;
    return &sl;
  }
  // Contencao rt76: reset preservando pool kept (menu/HUD nao
  // cai no defrag do combate); transiente vira free em
  // quarentena com use_* preservado. Shelf cheia forca o
  // materialize exato rt75 do nao-representado.
  void reset_keep_kept() {
    std::vector<Slot> out;
    for (Slot sl : slots) {
      if (sl.key != 0 && sl.kept) { out.push_back(sl); continue; }
      if (sl.key != 0) quarantine_victim(sl);
      out.push_back(sl);
    }
    slots.swap(out);
    shelf_x = w_; shelf_y = h_; shelf_h = 0;
    clear_batch();
    next_alloc_kept = false;
  }
  Slot* alloc_escape_quarantine(uint64_t key, int w, int h) {
    quar_escape = true;
    Slot* sl = alloc(key, w, h);
    quar_escape = false;
    return sl;
  }
  bool is_hot_large(const Slot& sl) const {
    const uint64_t age = clock >= sl.last_use
        ? clock - sl.last_use : 0;
    return age <= kHotVictimAge &&
           int64_t(sl.w) * int64_t(sl.h) >= kHotVictimMinPx;
  }
  uint64_t assemble_calls = 0, assemble_ok = 0;
  uint64_t assemble_victims = 0;
  static constexpr uint64_t kHotVictimAge = 192;
  static constexpr int64_t kHotVictimMinPx = 65536;
  void note_victim(const Slot& sl) {
    last_victim_key = sl.key;
    last_victim_w = sl.w; last_victim_h = sl.h;
    last_victim_age = clock >= sl.last_use
        ? clock - sl.last_use : 0;
    const int64_t px = int64_t(sl.w) * int64_t(sl.h);
    evict_px += uint64_t(px);
    victim_age_min = std::min(victim_age_min, last_victim_age);
    if (last_victim_age <= kHotVictimAge &&
        px >= kHotVictimMinPx)
      ++victim_hot_large;
  }
  Slot* find(uint64_t key) {
    if (key == 0) return nullptr;
    for (Slot& sl : slots)
      if (sl.key == key) { sl.last_use = ++clock; return &sl; }
    return nullptr;
  }
  // rt19: leitura sem bump de LRU. Os loops de chunk/flush so
  // conferem o slot ja gravado nos Params; bump ali marcava
  // TODA textura do pend como recem-usada a cada flush e
  // distorcia a ordem de eviction (quente de verdade e quem o
  // add_plan pediu, find() na alocacao/uso).
  Slot* find_peek(uint64_t key) {
    if (key == 0) return nullptr;
    for (Slot& sl : slots)
      if (sl.key == key) return &sl;
    return nullptr;
  }
  // rt26: eviction dirigida (variante velha do mesmo params)
  // respeitando protecao. Nao conta como vitima LRU: quem
  // chama conta o motivo; aqui so libera/coalesce.
  bool evict_key(uint64_t key,
                 const std::vector<uint64_t>& protect) {
    if (key == 0) return false;
    for (uint64_t k : protect)
      if (k == key) return false;
    for (Slot& sl : slots) {
      if (sl.key != key) continue;
      // rt76: variante velha nunca expulsa kept/batch, nem
      // a servico de alloc kept (pool interno e do alloc).
      if (sl.kept || batch_protected(sl.key)) {
        if (sl.kept) ++rt76_kept_blocked;
        else ++rt76_batch_blocked;
        return false;
      }
      quarantine_victim(sl);
      ++evictions;
      coalesce_free();
      return true;
    }
    return false;
  }
  // Split guillotine exato: resto SEMPRE representado (sem
  // teto 32px que descartava area). Orientacao preserva o
  // maior retangulo livre: sobra larga -> faixa direita alta;
  // sobra alta -> faixa de baixo larga.
  void split_rest(Slot& sl, int w, int h) {
    const size_t idx = size_t(&sl - slots.data());
    const int ox = sl.x, oy = sl.y, ow = sl.w, oh = sl.h;
    const int rw = ow - w, bh = oh - h;
    std::vector<Slot> rests;
    if (rw > 0 && bh > 0) {
      if (rw >= bh) {
        rests.push_back(Slot{0, ox + w, oy, rw, oh, 0, false});
        rests.push_back(Slot{0, ox, oy + h, w, bh, 0, false});
      } else {
        rests.push_back(Slot{0, ox, oy + h, ow, bh, 0, false});
        rests.push_back(Slot{0, ox + w, oy, rw, h, 0, false});
      }
    } else if (rw > 0) {
      rests.push_back(Slot{0, ox + w, oy, rw, oh, 0, false});
    } else if (bh > 0) {
      rests.push_back(Slot{0, ox, oy + h, ow, bh, 0, false});
    }
    slots[idx].w = w; slots[idx].h = h;
    for (Slot f : rests) {
      f.quarantined = slots[idx].quarantined;
      f.use_serial = slots[idx].use_serial;
      f.use_present = slots[idx].use_present;
      slots.push_back(f); ++splits;
    }
  }
  void coalesce_free() {
    // rt18: O(n log n) via coalesce exato de faixas; a versao
    // O(S^2) com restart+erase rodava por vitima do multi.
    std::vector<GpuRect> free_rects;
    size_t live_n = 0;
    for (const Slot& sl : slots) {
      if (sl.key != 0) ++live_n;
      else free_rects.push_back(
          GpuRect{sl.x, sl.y, sl.x + sl.w, sl.y + sl.h});
    }
    if (free_rects.size() < 2) return;
    std::vector<GpuRect> merged = gpu_rects_coalesce(free_rects);
    if (merged.size() == free_rects.size()) return;
    coalesces += free_rects.size() - merged.size();
    std::vector<Slot> out;
    out.reserve(live_n + merged.size());
    for (const Slot& sl : slots)
      if (sl.key != 0) out.push_back(sl);
    for (const GpuRect& r : merged) {
      Slot m{0, r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0, 0, false};
      for (const Slot& sl : slots) {
        if (sl.key != 0) continue;
        const bool inside = sl.x >= r.x0 && sl.y >= r.y0 &&
            sl.x + sl.w <= r.x1 && sl.y + sl.h <= r.y1;
        if (!inside) continue;
        m.quarantined = m.quarantined || sl.quarantined;
        m.use_serial = std::max(m.use_serial, sl.use_serial);
        m.use_present = std::max(m.use_present, sl.use_present);
      }
      out.push_back(m);
    }
    slots.swap(out);
  }
  void split_rest_shelf(Slot& sl, int w, int h) {
    // rt74 (log 1qd2 menu occ83-86 free0 frag0): o teto32
    // descartava os restos <32 e o atlas "lotava" com ~17%
    // nao representado -- alloc_fail/textoobig com espaco
    // real sobrando. Resto exato sempre representado (mesma
    // origem shelf rt34, so o resto vira free reutilizavel;
    // colocacao shelf nao muda).
    const size_t idx = size_t(&sl - slots.data());
    const int rx = sl.x + w, rw = sl.w - w;
    const int by = sl.y + h, bh = sl.h - h;
    const int ox = sl.x, oy = sl.y, ow = sl.w;
    if (rw > 0 && h > 0) {
      Slot f{0, rx, oy, rw, h, 0, false};
      f.quarantined = slots[idx].quarantined;
      f.use_serial = slots[idx].use_serial;
      f.use_present = slots[idx].use_present;
      slots.push_back(f);
      ++splits;
    }
    if (bh > 0 && ow > 0) {
      Slot f{0, ox, by, ow, bh, 0, false};
      f.quarantined = slots[idx].quarantined;
      f.use_serial = slots[idx].use_serial;
      f.use_present = slots[idx].use_present;
      slots.push_back(f);
      ++splits;
    }
    slots[idx].w = w; slots[idx].h = h;
  }
  Slot* alloc_shelf(uint64_t key, int w, int h) {
    size_t best = slots.size();
    bool quar_skip = false;
    for (size_t i = 0; i < slots.size(); ++i) {
      const Slot& sl = slots[i];
      if (sl.key != 0 || sl.w < w || sl.h < h) continue;
      if (!slot_reusable(sl)) { quar_skip = true; continue; }
      if (best == slots.size() ||
          int64_t(sl.w) * sl.h <
              int64_t(slots[best].w) * slots[best].h)
        best = i;
    }
    if (best != slots.size()) {
      split_rest_shelf(slots[best], w, h);
      return claim(slots[best], key);
    }
    if (quar_skip) ++rt76_quar_blocked;
    int x = shelf_x, y = shelf_y, sh = shelf_h;
    if (x + w > w_) { y += sh; x = 0; sh = 0; }
    if (y + h > h_) {
      // rt75 (log 4csu occ23 free_px=0 largest_free=0,
      // evict=miss=varevict): a shelf lotava por altura de
      // linha com 77% do atlas NAO representado (cauda,
      // fundo e vaos sob slot curto) e o materializa rt74
      // desistia no 1o clash (candidato inteiro ou nada).
      // Agora materializa o nao-representado EXATO: atlas
      // menos todos os slots (gpu_rect_minus_list, disjunto
      // por construcao, sem double-alloc), vira free real
      // p/ best-fit antes de qualquer eviction. Invariante
      // pos-materialize: live_px + free_px == w_*h_.
      std::vector<GpuRect> have;
      have.reserve(slots.size());
      for (const Slot& sl : slots)
        have.push_back(GpuRect{sl.x, sl.y, sl.x + sl.w,
                               sl.y + sl.h});
      const std::vector<GpuRect> pieces = gpu_rect_minus_list(
          GpuRect{0, 0, w_, h_}, have);
      if (pieces.empty()) return nullptr;
      ++shelf_materialize_calls;
      for (const GpuRect& c : pieces) {
        slots.push_back(Slot{0, c.x0, c.y0, c.x1 - c.x0,
                             c.y1 - c.y0, 0, false});
        shelf_materialized_px += uint64_t(c.area());
      }
      shelf_x = w_; shelf_y = h_; shelf_h = 0;
      size_t b2 = slots.size();
      for (size_t i = 0; i < slots.size(); ++i) {
        const Slot& sl = slots[i];
        if (sl.key != 0 || sl.w < w || sl.h < h) continue;
        if (!slot_reusable(sl)) continue;
        if (b2 == slots.size() ||
            int64_t(sl.w) * sl.h <
                int64_t(slots[b2].w) * slots[b2].h)
          b2 = i;
      }
      if (b2 == slots.size()) return nullptr;
      split_rest_shelf(slots[b2], w, h);
      return claim(slots[b2], key);
    }
    slots.push_back(Slot{0, x, y, w, h, 0, false});
    shelf_x = x + w; shelf_y = y;
    shelf_h = std::max(sh, h);
    return claim(slots.back(), key);
  }
  Slot* alloc(uint64_t key, int w, int h) {
    if (w <= 0 || h <= 0 || w > w_ || h > h_) return nullptr;
    if (shelf_mode) return alloc_shelf(key, w, h);
    if (slots.empty())
      slots.push_back(Slot{0, 0, 0, w_, h_, 0, false});
    // Best-fit: menor desperdicio; desempate encaixe exato de
    // dimensao (preserva retangulos grandes p/ crops grandes).
    size_t best = slots.size();
    int64_t best_score = INT64_MAX;
    bool quar_skip = false;
    for (size_t i = 0; i < slots.size(); ++i) {
      const Slot& sl = slots[i];
      if (sl.key != 0 || sl.w < w || sl.h < h) continue;
      if (!slot_reusable(sl)) { quar_skip = true; continue; }
      int64_t score = int64_t(sl.w) * sl.h - int64_t(w) * h;
      if (sl.w == w) score -= int64_t(h);
      if (sl.h == h) score -= int64_t(w);
      if (score < best_score) {
        best_score = score; best = i;
      }
    }
    if (best == slots.size()) {
      if (quar_skip) ++rt76_quar_blocked;
      return nullptr;
    }
    split_rest(slots[best], w, h);
    return claim(slots[best], key);
  }
  Slot* alloc_evict(uint64_t key, int w, int h,
                    const std::vector<uint64_t>& protect) {
    if (w <= 0 || h <= 0 || w > w_ || h > h_) return nullptr;
    if (Slot* sl = alloc(key, w, h)) return sl;
    coalesce_free();
    if (Slot* sl = alloc(key, w, h)) return sl;
    const int64_t need = int64_t(w) * h;
    Slot* best = nullptr; Slot* lru = nullptr;
    bool any_fit = false, saw_hot = false;
    for (Slot& sl : slots) {
      if (sl.key == 0 || sl.w < w || sl.h < h) continue;
      any_fit = true;
      bool prot = sl.key == key;
      for (uint64_t k : protect) prot = prot || sl.key == k;
      if (prot) continue;
      if (!evictable(sl)) continue;  // rt76 kept/batch
      // rt29: quente/grande nunca e vitima aqui (veto do
      // assemble valia so no retry; o 1o passo expulsava o
      // 320x320@age105 do dg6p e a contencao nunca via).
      if (is_hot_large(sl)) { saw_hot = true; continue; }
      // rt76: alloc kept prefere vitima transiente (pool
      // interno kept so como ultimo recurso).
      auto older = [](const Slot& a, const Slot* b) {
        return !b || (a.kept != b->kept ? !a.kept
                                        : a.last_use < b->last_use);
      };
      if (older(sl, lru)) lru = &sl;
      if (int64_t(sl.w) * sl.h <= 2 * need && older(sl, best))
        best = &sl;
    }
    if (!best) best = lru;
    if (!best) {
      if (saw_hot) ++hot_blocked;
      if (any_fit) ++fail_protected; else ++fail_no_fit;
      return nullptr;
    }
    note_victim(*best);
    ++evictions;
    if (shelf_mode) {
      // rt76: origem da vitima so reusa se quarentena
      // (fence+3 presents desde o uso) ja passou; senao a
      // vitima fica em quarentena e o alloc procura livre
      // elegivel (falha limpa contada, nunca reuso cedo).
      const size_t idx = size_t(best - slots.data());
      const bool eligible = slots[idx].use_serial == 0 ||
          (gpu_done_serial >= slots[idx].use_serial &&
           present_serial >= slots[idx].use_present + 3);
      quarantine_victim(slots[idx]);
      if (eligible) {
        split_rest_shelf(slots[idx], w, h);
        return claim(slots[idx], key);
      }
      ++rt76_quar_blocked;
      return alloc(key, w, h);
    }
    quarantine_victim(*best);
    coalesce_free();
    return alloc(key, w, h);
  }
  Slot* alloc_evict_multi(uint64_t key, int w, int h,
                          const std::vector<uint64_t>& protect,
                          uint64_t victim_budget = ~0ull) {
    if (w <= 0 || h <= 0 || w > w_ || h > h_) return nullptr;
    // rt18 transacional: falhar nao pode deixar vitimas mortas
    // (q7yw: 4,03 vitimas/retry queimadas, textura viva caia e
    // re-subia no present seguinte -- piscando). Snapshot
    // ANTES da primeira eviction (bloqueio GPT rt18): o
    // alloc_evict inicial ja pode evictar/coalescer e mexer
    // em fail_*/splits/clock; snapshot depois dele deixava
    // esse pedaco fora do rollback. Barato (~60 slots).
    // multi_calls fica fora: a chamada aconteceu de verdade.
    const std::vector<Slot> snap_slots = slots;
    const uint64_t snap_ev = evictions, snap_mv = multi_victims;
    const uint64_t snap_adj = adj_victims, snap_co = coalesces;
    const uint64_t snap_sp = splits, snap_clock = clock;
    const uint64_t snap_fp = fail_protected;
    const uint64_t snap_fn = fail_no_fit;
    const uint64_t snap_mm = multi_max;
    const uint64_t snap_ao = alloc_ok, snap_ep = evict_px;
    const uint64_t snap_vk = last_victim_key;
    const uint64_t snap_va = last_victim_age;
    const uint64_t snap_vhl = victim_hot_large;
    const uint64_t snap_vam = victim_age_min;
    const int snap_vw = last_victim_w, snap_vh = last_victim_h;
    const int snap_sx = shelf_x, snap_sy = shelf_y;
    const int snap_sh = shelf_h;
    if (Slot* sl = alloc_evict(key, w, h, protect)) return sl;
    ++multi_calls;
    uint64_t victims = 0;
    for (;;) {
      coalesce_free();
      if (Slot* sl = alloc(key, w, h)) {
        multi_max = std::max(multi_max, victims);
        return sl;
      }
      // rt18: vitima adjacente a free rect primeiro (LRU entre
      // as que, ao liberar, criam retangulo que CABE; depois
      // adjacente qualquer; depois LRU global). LRU puro
      // gastava o budget de 4 com slots isolados e forcava
      // flush-retry (q7yw retry 1,7/p, evict 9,3/p).
      Slot* victim = nullptr;
      int victim_rank = 3;
      bool saw_hot = false;
      for (Slot& sl : slots) {
        if (sl.key == 0 || sl.key == key) continue;
        bool prot = false;
        for (uint64_t k : protect) prot = prot || sl.key == k;
        if (prot) continue;
        if (!evictable(sl)) continue;  // rt76 kept/batch
        // rt29: mesmo veto do assemble (quente/grande nao
        // sai pelo multi rank0; contencao decide).
        if (is_hot_large(sl)) { saw_hot = true; continue; }
        int rank = 2;
        for (const Slot& f : slots) {
          if (f.key != 0) continue;
          const bool side = f.y == sl.y && f.h == sl.h &&
              (f.x + f.w == sl.x || sl.x + sl.w == f.x);
          const bool stack = f.x == sl.x && f.w == sl.w &&
              (f.y + f.h == sl.y || sl.y + sl.h == f.y);
          if (!side && !stack) continue;
          const int mw = side ? f.w + sl.w : sl.w;
          const int mh = stack ? f.h + sl.h : sl.h;
          rank = std::min(rank, (mw >= w && mh >= h) ? 0 : 1);
          if (rank == 0) break;
        }
        if (sl.kept) rank += 3;  // rt76 prefere transiente
        if (!victim || rank < victim_rank ||
            (rank == victim_rank &&
             sl.last_use < victim->last_use)) {
          victim = &sl; victim_rank = rank;
        }
      }
      if (!victim && saw_hot) ++hot_blocked;
      if (!victim || victims >= victim_budget) break;
      // rt18 flicker/thrash: com pend vivo (budget finito), so
      // evicta vitima que cria retangulo que CABE. Evictar
      // isolado queimava 4 vitimas, falhava, flush-retry --
      // textura viva caia e re-subia no frame seguinte
      // (piscando). Sem rank0: falha limpa, chamador flush+a
      // e retry sem protecao preservando o resto.
      // rt21c isolamento (GPT, log 02ba pisca persiste):
      // any_rank da rt21b REVERTIDO -- budget finito so
      // evicta rank0, como pre-rt21b.
      if (victim_budget != ~0ull && victim_rank > 0) break;
      if (victim_rank < 2) ++adj_victims;
      note_victim(*victim);
      quarantine_victim(*victim);
      ++victims; ++multi_victims; ++evictions;
    }
    // Rollback completo: nenhuma vitima morre num alloc que
    // falhou, e nenhum contador da tentativa sobrevive
    // (multi_max incluso; so multi_calls registra a chamada).
    slots = snap_slots;
    evictions = snap_ev; multi_victims = snap_mv;
    adj_victims = snap_adj; coalesces = snap_co;
    splits = snap_sp; clock = snap_clock;
    fail_protected = snap_fp; fail_no_fit = snap_fn;
    multi_max = snap_mm;
    alloc_ok = snap_ao; evict_px = snap_ep;
    last_victim_key = snap_vk; last_victim_age = snap_va;
    victim_hot_large = snap_vhl; victim_age_min = snap_vam;
    last_victim_w = snap_vw; last_victim_h = snap_vh;
    shelf_x = snap_sx; shelf_y = snap_sy; shelf_h = snap_sh;
    bool any_live = false;
    for (const Slot& sl : slots) any_live = any_live || sl.key != 0;
    if (!any_live) { reset(); return alloc(key, w, h); }
    return nullptr;
  }
  // rt26 (log h5cb, crash combate + atlas thrash): assemble
  // pos-flush com custo. O retry antigo sem protecao escolhia
  // por adjacencia e expulsava o outro 576x576@age0 a cada
  // present (alloc_fail=retry=unprot, reupload 60-66/30p,
  // tex_kb 74-81MB). Aqui: protecao continua valendo, vitima
  // quente/grande nunca vence alternativa fria (mesmo rank
  // pior / mais vitimas), e falha faz rollback completo.
  // Quem chama contem (reset defrag com cooldown ou recusa
  // CPU) se nem assemble couber -- nunca thrash ilimitado.
  Slot* alloc_evict_assemble(
      uint64_t key, int w, int h,
      const std::vector<uint64_t>& protect,
      uint64_t victim_budget = 128,
      bool allow_hot_last_resort = false) {
    if (w <= 0 || h <= 0 || w > w_ || h > h_) return nullptr;
    ++assemble_calls;
    if (Slot* sl = alloc(key, w, h)) { ++assemble_ok; return sl; }
    coalesce_free();
    if (Slot* sl = alloc(key, w, h)) { ++assemble_ok; return sl; }
    const std::vector<Slot> snap_slots = slots;
    const uint64_t snap_ev = evictions, snap_co = coalesces;
    const uint64_t snap_mv = multi_victims;
    const uint64_t snap_adj = adj_victims;
    const uint64_t snap_sp = splits, snap_clock = clock;
    const uint64_t snap_ao = alloc_ok, snap_ep = evict_px;
    const uint64_t snap_vk = last_victim_key;
    const uint64_t snap_va = last_victim_age;
    const uint64_t snap_vhl = victim_hot_large;
    const uint64_t snap_vam = victim_age_min;
    const int snap_vw = last_victim_w, snap_vh = last_victim_h;
    const uint64_t snap_hlr = hot_last_resort;
    uint64_t victims = 0;
    for (;;) {
      coalesce_free();
      if (Slot* sl = alloc(key, w, h)) {
        assemble_victims += victims;
        multi_max = std::max(multi_max, victims);
        ++assemble_ok;
        return sl;
      }
      if (victims >= victim_budget) break;
      Slot* victim = nullptr;
      int victim_rank = 3;
      bool victim_hot = true;
      int64_t victim_cost = INT64_MAX;
      for (Slot& sl : slots) {
        if (sl.key == 0 || sl.key == key) continue;
        bool prot = false;
        for (uint64_t k : protect) prot = prot || sl.key == k;
        if (prot) continue;
        if (!evictable(sl)) continue;  // rt76 kept/batch
        int rank = 2;
        for (const Slot& f : slots) {
          if (f.key != 0) continue;
          const bool side = f.y == sl.y && f.h == sl.h &&
              (f.x + f.w == sl.x || sl.x + sl.w == f.x);
          const bool stack = f.x == sl.x && f.w == sl.w &&
              (f.y + f.h == sl.y || sl.y + sl.h == f.y);
          if (!side && !stack) continue;
          const int mw = side ? f.w + sl.w : sl.w;
          const int mh = stack ? f.h + sl.h : sl.h;
          rank = std::min(rank, (mw >= w && mh >= h) ? 0 : 1);
          if (rank == 0) break;
        }
        // Slot que ja cabe sozinho: liberar resolve, mesmo
        // sem adjacencia (rank 0 geometrico).
        if (sl.w >= w && sl.h >= h) rank = 0;
        const uint64_t age = clock >= sl.last_use
            ? clock - sl.last_use : 0;
        const int64_t px = int64_t(sl.w) * int64_t(sl.h);
        const bool hot = age <= kHotVictimAge &&
                         px >= kHotVictimMinPx;
        // Custo: area grande e recencia pesam; idade amortece.
        int64_t cost = px * 256 /
            int64_t(std::min<uint64_t>(age, 65536) + 256);
        if (sl.kept) cost *= 16;  // rt76 pool interno ultimo
        const bool better = !victim ||
            (hot != victim_hot ? !hot :
             rank != victim_rank ? rank < victim_rank :
             cost != victim_cost ? cost < victim_cost :
             sl.last_use < victim->last_use);
        if (better) {
          victim = &sl; victim_rank = rank;
          victim_hot = hot; victim_cost = cost;
        }
      }
      if (!victim) break;
      // rt26: so vitima quente/grande resta = contem
      // (rollback -> reset defrag/recusa), nunca ping-pong.
      // rt74 tier final: chamador pos-flush protegendo SO o
      // pend (bind real) pode liberar o veto -- recusar
      // textoobig (replay CPU = bloco menu/HUD/Capcom no
      // 1qd2, 33751 recusas) e pior que re-upload futuro da
      // vitima quente; custo segue preferindo fria/barata.
      if (victim_hot && !allow_hot_last_resort) break;
      if (victim_hot) ++hot_last_resort;
      if (victim_rank < 2) ++adj_victims;
      note_victim(*victim);
      quarantine_victim(*victim);
      ++victims; ++multi_victims; ++evictions;
    }
    slots = snap_slots;
    evictions = snap_ev; coalesces = snap_co;
    multi_victims = snap_mv; adj_victims = snap_adj;
    splits = snap_sp; clock = snap_clock;
    alloc_ok = snap_ao; evict_px = snap_ep;
    last_victim_key = snap_vk; last_victim_age = snap_va;
    victim_hot_large = snap_vhl; victim_age_min = snap_vam;
    last_victim_w = snap_vw; last_victim_h = snap_vh;
    hot_last_resort = snap_hlr;
    return nullptr;
  }
  void reset() {
    slots.clear(); shelf_x = shelf_y = shelf_h = 0;
    clear_batch(); next_alloc_kept = false;
  }
  bool empty() const {
    for (const Slot& sl : slots) if (sl.key != 0) return false;
    return true;
  }
  struct Occupancy {
    uint64_t live_slots = 0, live_px = 0, free_px = 0;
    uint64_t largest_free_px = 0, unrepresented_px = 0;
    uint64_t free_slots = 0;  // rt22
    uint64_t kept_slots = 0, kept_px = 0, quar_slots = 0;  // rt76
  };
  Occupancy occupancy() const {
    Occupancy o;
    for (const Slot& sl : slots) {
      const uint64_t px = uint64_t(sl.w) * uint64_t(sl.h);
      if (sl.key != 0) {
        ++o.live_slots; o.live_px += px;
        if (sl.kept) { ++o.kept_slots; o.kept_px += px; }
      } else {
        if (sl.quarantined && !slot_reusable(sl)) ++o.quar_slots;
        ++o.free_slots;
        o.free_px += px;
        o.largest_free_px = std::max(o.largest_free_px, px);
      }
    }
    const uint64_t total = uint64_t(w_) * uint64_t(h_);
    o.unrepresented_px =
        total > o.live_px + o.free_px
            ? total - o.live_px - o.free_px : 0;
    return o;
  }
};
using GpuTexAtlas = GpuTexAtlasT<>;

// --- rt19 anti-flicker (log rt18b: textura piscando) ----------
// Furo 1 DIRECT x HELD STALE: Present direct com sucesso
// retornava cedo sem invalidar held_frame_/cache do scanout
// CPU; o fallback seguinte exibia held velho (ate held_age>6,
// cinza sem teto) ou cache hit (!dirty_ apos direct) com frame
// CPU pre-direct. Alternancia direct atual x held/cache velho
// = textura piscando. Gate puro: direct sucesso invalida os
// dois (contado); caminho CPU puro nao muda (guards anti-cinza/
// preto seguem valendo sobre held nascido de scanout CPU).
struct GpuPresentStaleGate {
  bool cached_valid = false;
  bool held_valid = false;
  // rt20 (log 03b0 + video cenario some/volta): apagar o held
  // no direct deixou o fallback sem guard -- scanout amostrado
  // no meio do desenho (pos-clear, pre-cenario) ia pra tela.
  // Held pos-direct vira guard de geracao stale: serve SO p/
  // segurar frame incompleto (cinza/preto/conteudo caindo),
  // nunca como frame normal nem cache. held_valid = held
  // fresco de scanout CPU; held_guard = held stale utilizavel
  // como guard. Renovar held no CPU limpa o stale.
  bool held_guard = false;
  uint64_t held_invalidated = 0, cache_invalidated = 0;
  void note_cpu_cache() { cached_valid = true; }
  void note_cpu_held() { held_valid = true; held_guard = false; }
  void invalidate_cache() { cached_valid = false; }
  void reset() {
    cached_valid = false; held_valid = false; held_guard = false;
    held_invalidated = cache_invalidated = 0;
  }
  // Direct exibiu o frame atual na GPU: cache CPU anterior
  // nunca volta; held vira guard stale (nao apaga). Retorna
  // true se algo caiu/mudou de geracao.
  bool note_direct_success() {
    const bool dropped = cached_valid || held_valid;
    if (held_valid) { ++held_invalidated; held_guard = true; }
    if (cached_valid) ++cache_invalidated;
    cached_valid = false;
    held_valid = false;
    return dropped;
  }
  bool cache_hit(bool dirty) const {
    return !dirty && cached_valid;
  }
  bool held_usable() const { return held_valid; }
  bool held_guard_usable() const { return held_valid || held_guard; }
  // rt21: held stale pos-direct (guard, nunca frame normal).
  bool held_stale_guard() const { return held_guard && !held_valid; }
};

// rt20c (bloqueio GPT rt20b): content_collapsed era calculado
// inline no backend sem exigir held utilizavel e sem teste de
// expiracao -- cena nova legitima esparsa (nz cai >50% vs held
// da cena anterior) nao pode ficar presa no held velho alem do
// teto, e held invalido nunca segura frame. Funcao pura: guard
// so com held_ok, held com conteudo, queda >50% e idade <=12;
// idade avanca a cada present (direct ou fallback, rt20b), logo
// expira sozinho e o backend renova (held_age>6).
inline constexpr unsigned kGpuHeldGuardMaxAge = 12;
inline bool gpu_held_content_collapsed(bool held_ok,
                                       bool held_has_content,
                                       size_t held_nz, size_t rgba_nz,
                                       unsigned held_age) {
  return held_ok && held_has_content && rgba_nz * 2 < held_nz &&
         held_age <= kGpuHeldGuardMaxAge;
}

// --- rt21 anti-flicker (Joao: rt20d pisca persiste) ----------
// Auditoria direct/fallback achou 5 furos: (1) direct sem gate
// de fase/completude bypassava os guards do fallback; (2)
// fallback DISPFB 140/CT16S parcial (zbp!=140, max>200) sem
// guard e cacheado -- direct mostrava FRAME, fallback a copia
// 140, alternancia = pisca; (3) held expirava no teto 12 e o
// frame incompleto seguinte virava held/cache (envenenamento:
// guard passava a comparar contra o incompleto); (4) sem
// histerese/contador de troca de fonte; (5) epoch nao-ativo
// valid-only (rt20) semeava gaps da VRAM no meio do desenho e
// promovia o seed a valid permanente (camada que chegava
// depois nunca repoe). Pilha minima segura, tudo puro:
// paridade fallback FRAME p/ disp16, nunca adotar suspeito em
// held/cache, histerese de 1 present p/ direct em fase de
// desenho apos fallback (direct sustentado nao cai), seed
// nao-ativo sem promocao a valid, contadores de alternancia.

// Fonte do present exibido (telemetria/histerese).
enum class GpuPresentSource : int {
  None = 0, Direct = 1, Fallback = 2, Held = 3, Cache = 4
};
struct GpuPresentSourceTracker {
  GpuPresentSource last = GpuPresentSource::None;
  uint64_t switches = 0;        // troca de fonte qualquer
  uint64_t to_direct = 0;       // nao-direct -> direct
  uint64_t to_non_direct = 0;   // direct -> fallback/held/cache
  uint64_t held_shown = 0, cache_shown = 0;
  void reset() { *this = GpuPresentSourceTracker{}; }
  void note(GpuPresentSource src) {
    if (src == GpuPresentSource::Held) ++held_shown;
    if (src == GpuPresentSource::Cache) ++cache_shown;
    if (last != GpuPresentSource::None && src != last) {
      ++switches;
      if (src == GpuPresentSource::Direct) ++to_direct;
      else if (last == GpuPresentSource::Direct) ++to_non_direct;
    }
    last = src;
  }
};

// Frame suspeito de incompleto (meio-desenho). collapsed e
// relativo ao held e NAO expira p/ adocao: expira so p/
// exibicao do guard (gpu_held_content_collapsed, teto 12) --
// cena nova legitima esparsa aparece na tela apos o teto, mas
// nunca vira held/cache (held segue o ultimo completo; o
// custo e recomputar scanout, nao congelar nem envenenar).
struct GpuFrameSuspect {
  bool gray = false, black = false, collapsed = false,
       empty = false;
  bool any() const { return gray || black || collapsed || empty; }
};
inline GpuFrameSuspect gpu_frame_suspect(bool gray_uniform,
                                         bool black_uniform,
                                         bool held_has_content,
                                         size_t held_nz,
                                         size_t rgba_nz,
                                         bool empty_disp) {
  GpuFrameSuspect s;
  s.gray = gray_uniform;
  s.black = black_uniform;
  s.collapsed = held_has_content && rgba_nz * 2 < held_nz;
  s.empty = empty_disp;
  return s;
}
// Adocao held: so frame nao-suspeito, e so na fase completa
// (copy_phase/boot/troca de tamanho/held velho >6, regra
// antiga). Suspeito nunca adota, nem apos expirar o guard.
inline bool gpu_held_adopt_ok(bool suspect, bool copy_phase,
                              uint64_t present_count,
                              bool size_mismatch,
                              unsigned held_age) {
  return !suspect && (copy_phase || present_count <= 3 ||
                      size_mismatch || held_age > 6u);
}
inline bool gpu_cache_adopt_ok(bool suspect) { return !suspect; }

// Paridade fallback FRAME (furo 2): DISPFB 16-bit e copia/
// alias, nunca a cena -- mesmo criterio do direct rt11
// (disp16 apresenta FRAME CT32/CT24). Fallback procura o
// FRAME sempre que disp e 16-bit, nao so quando disp_is_z.
inline bool gpu_fallback_disp16_parity(uint32_t disp_psm) {
  return disp_psm == sw::PSMCT16 || disp_psm == sw::PSMCT16S;
}

// Histerese direct (furo 1+4): em fase de desenho (guest
// desenhando no FRAME alvo enquanto DISPFB e a copia), direct
// logo apos fallback/held espera 1 present de confirmacao --
// direct disponivel de forma sustentada entra no 2o present e
// fica (prev=direct libera sempre); direct que alterna
// disponivel/indisponivel nao arranca a tela do held a cada
// present. Fase completa (copy/disp=FRAME) e boot: imediato.
struct GpuDirectHysteresis {
  int drawing_streak = 0;
  uint64_t gated = 0;
  void reset() { drawing_streak = 0; gated = 0; }
  bool allow(bool drawing_phase, GpuPresentSource prev) {
    if (!drawing_phase) { drawing_streak = 0; return true; }
    ++drawing_streak;
    if (prev == GpuPresentSource::Direct ||
        prev == GpuPresentSource::None || drawing_streak >= 2)
      return true;
    ++gated;
    return false;
  }
  // Prepare falhou: confirmacao recomeca (nada foi exibido
  // pelo direct; fallback/held segue estavel).
  void note_prepare_fail() { drawing_streak = 0; }
};

// rt23 (log rasp: direct 30/30 switches0 gated0 e pisca fica;
// empty_rec 15/janela seed integral 1120KB = metade dos
// presents, feedback refuse 16/janela x560 prims, frame/zbp
// alternando 0/210 x 140/140 nas janelas): a alternancia nao
// e de FONTE, e de FASE. Present em fase de desenho (guest
// desenhando no FRAME alvo, DISPFB=copia 140) mostrava o RT
// vivo parcial; present em fase de copia mostrava o frame
// completo semeado da VRAM (empty_rec). A histerese rt21 so
// gateava a REENTRADA apos fallback -- direct sustentado
// (prev=direct) liberava o parcial sempre. Correcao: frame
// completo vira snapshot held GPU; fase de desenho apresenta
// o held (ultimo completo), nunca o parcial. Held so vale
// mesma chave (fbp/psm/w/h), idade <=3 presents e sem
// fallback no meio (fallback invalida: cena pode ter mudado);
// fora disso Live contado (stale_live no backend), nunca
// congela alem do teto.
struct GpuHeldFrameGate {
  bool valid = false;
  uint64_t snap_present = 0;
  uint32_t fbp = 0, fbw = 0, psm = 0;  // rt23b: fbw na chave
  int w = 0, h = 0;
  // rt28: 3->6 (stale 1-13/janela no 390v em rajada de
  // desenho; ver gpu_held_stale_reason). Idade contada,
  // snapshot novo e a unica renovacao.
  static constexpr uint64_t kMaxAgePresents = 12;  // rt54 telemetria
  // rt56d (GPT): expiracao LIMITADA configuravel, nunca
  // infinita (rt56) nem 12 (liveexp30 camada inteira).
  // rt57: default 180 (log rt56d blocked7/janela = troca
  // held->fallback CPU, resíduo do pisca); clamp [12,600].
  static constexpr uint64_t kDefaultMaxAgePresents = 180;  // rt63: held180 rt60 (GPT bloqueou 240: repete rt58 preto)
  static constexpr uint64_t kMinMaxAgePresents = 12;
  static constexpr uint64_t kMaxMaxAgePresents = 600;
  uint64_t max_age_presents = kDefaultMaxAgePresents;
  void configure_max_age(uint64_t v) {
    max_age_presents = v < kMinMaxAgePresents
        ? kMinMaxAgePresents
        : (v > kMaxMaxAgePresents ? kMaxMaxAgePresents : v);
  }
  // rt31 pisca (log z5ml rt30: stale nosnap 9-13/30 nas
  // janelas pesadas de transicao, prepare_fail 6-8 nelas):
  // UM present nao-direct (fallback/gated/prepare_fail)
  // invalidava o held e os presents seguintes em fase de
  // desenho mostravam o RT parcial (areas piscando) ate o
  // proximo snapshot completo. Graca de 1 present: held
  // sobrevive a um nao-direct isolado (chave+idade<=6 seguem
  // gateando); 2o nao-direct consecutivo invalida (cena pode
  // ter mudado de verdade; fallback preservado).
  static constexpr int kNonDirectGrace = 3;  // rt63: grace3 rt60 (GPT bloqueou 4)
  int nondirect_streak = 0;
  void reset() { valid = false; snap_present = 0; nondirect_streak = 0; }
  void invalidate() { valid = false; nondirect_streak = 0; }
  // true = graca usada (held mantido); false = invalidado
  // ou ja nao havia held.
  bool note_nondirect() {
    if (!valid) { nondirect_streak = 0; return false; }
    if (++nondirect_streak <= kNonDirectGrace) return true;
    invalidate();
    return false;
  }
  GpuDirectPresentMode decide(bool drawing_phase,
                              uint64_t present, uint32_t f,
                              uint32_t fw, uint32_t p, int ww,
                              int hh) const {
    if (!drawing_phase) return GpuDirectPresentMode::SnapshotLive;
    // rt56d: held mesma chave vale ate max_age_presents
    // (limitado configuravel); expirado vira Live, que o
    // backend BLOQUEIA (parcial nunca exibe) e cai fallback
    // CPU contado. Renovacao so snapshot completo aceito
    // (note_snapshot) ou recaptura protegida existente.
    if (valid && fbp == f && fbw == fw && psm == p &&
        w == ww && h == hh && present >= snap_present &&
        present - snap_present <= max_age_presents)
      return GpuDirectPresentMode::Held;
    return GpuDirectPresentMode::Live;
  }
  void note_snapshot(uint64_t present, uint32_t f, uint32_t fw,
                     uint32_t p, int ww, int hh) {
    valid = true; snap_present = present; nondirect_streak = 0;
    fbp = f; fbw = fw; psm = p; w = ww; h = hh;
  }
};

// rt24 (log sepu rt23c: present para ~1170, heartbeat para
// 67,57s gsQueue 7/8, EE spin 95% frame_last congelado; HUD de
// dano ao corpo esquisito com pisca quase zero): toda espera
// do caminho snapshot/held/fence/acquire tem teto e fallback
// nomeado, e o held recebe refresh SO das strips CPU (HUD
// small/refuse escrito na VRAM depois do snapshot, valid
// subtraido) sem tocar a cena held. Helpers puros abaixo sao
// a decisao; sink/present so executam e contam.
enum class GpuFenceWaitDecision : int {
  Ok = 0, TimeoutKill = 1, SlowKill = 2
};
inline constexpr GpuFenceWaitDecision gpu_fence_wait_decision(
    bool success, uint64_t elapsed_us, int64_t timeout_ns) {
  if (!success) return GpuFenceWaitDecision::TimeoutKill;
  if (timeout_ns > 0 &&
      elapsed_us > uint64_t(timeout_ns / 1000))
    return GpuFenceWaitDecision::SlowKill;
  return GpuFenceWaitDecision::Ok;
}
// Refresh HUD no held: strips = frame - valid do epoch (area
// que a CPU escreveu depois do snapshot). So area pequena
// (HUD), nunca cena: strip grande = subtract/feedback da cena
// inteira, semear VRAM velha sobre o held reintroduziria o
// pisca/artefato. Teto 1/4 do frame e 64 strips (1 chunk).
inline constexpr int64_t kGpuHeldHudRefreshMaxFracDen = 4;
inline constexpr size_t kGpuHeldHudRefreshMaxStrips = 64;
inline constexpr bool gpu_held_hud_refresh_ok(
    int64_t strip_px, int64_t frame_px, size_t strip_count) {
  return strip_px > 0 && frame_px > 0 &&
         strip_count > 0 &&
         strip_count <= kGpuHeldHudRefreshMaxStrips &&
         strip_px * kGpuHeldHudRefreshMaxFracDen <= frame_px;
}
// Acquire da swapchain nao tem API de timeout (deko3d): so
// adquire com o fence do ULTIMO present ja sinalizado dentro
// do teto curto; fence estourado = fila morta declarada e
// fallback framebuffer, nunca acquire numa fila travada
// (worker preso no acquire = fila GS cheia 7/8, main presa no
// publish, EE girando -- assinatura do log sepu).
enum class GpuPresentAcquireDecision : int {
  Acquire = 0, SkipDead = 1, SkipFenceTimeout = 2
};
inline constexpr GpuPresentAcquireDecision
gpu_present_acquire_decision(bool queue_dead,
                             bool last_fence_done) {
  if (queue_dead) return GpuPresentAcquireDecision::SkipDead;
  if (!last_fence_done)
    return GpuPresentAcquireDecision::SkipFenceTimeout;
  return GpuPresentAcquireDecision::Acquire;
}
// Idade do held em presents (telemetria rt24; gate segue
// kMaxAgePresents). present < snap = relogio quebrado, idade
// saturada no teto+1 p/ o log nomear, nunca underflow.
inline constexpr uint64_t gpu_held_age_presents(
    uint64_t present, uint64_t snap_present) {
  return present >= snap_present
             ? present - snap_present
             : GpuHeldFrameGate::kMaxAgePresents + 1;
}

// rt24b (bloqueios GPT rt24): acquire/watchdog com
// RECUPERACAO, nao so diagnostico. Acquire roda em thread
// dedicada; estourou o teto = fila morta + fallback, thread
// vazada e resultado tardio descartado (nunca present do slot
// tardio). Watchdog publish/drain: sem progresso do worker
// pelo teto = stream GS declarado morto, pendentes
// descartados contados e publish/drain devolvem o controle
// (EE segue; tela congela no ultimo frame/fallback, nunca o
// processo inteiro preso). Progresso reseta o relogio.
inline constexpr uint64_t kGpuAcquireTimeoutMs = 250;
inline constexpr uint64_t kGpuWatchdogDeadMs = 5000;
enum class GpuAcquireResult : int {
  Ok = 0, TimeoutDead = 1, LateDiscarded = 2, SkipDead = 3
};
inline constexpr GpuAcquireResult gpu_acquire_result(
    bool queue_dead, bool acquired, uint64_t elapsed_ms,
    uint64_t timeout_ms) {
  if (queue_dead) return GpuAcquireResult::SkipDead;
  if (acquired && elapsed_ms <= timeout_ms)
    return GpuAcquireResult::Ok;
  if (acquired) return GpuAcquireResult::LateDiscarded;
  return elapsed_ms >= timeout_ms
             ? GpuAcquireResult::TimeoutDead
             : GpuAcquireResult::Ok;
}
enum class GpuWatchdogDecision : int {
  Wait = 0, Log = 1, DeclareDeadDrop = 2
};
inline constexpr GpuWatchdogDecision gpu_watchdog_decision(
    uint64_t no_progress_ms, uint64_t dead_ms) {
  if (dead_ms > 0 && no_progress_ms >= dead_ms)
    return GpuWatchdogDecision::DeclareDeadDrop;
  return no_progress_ms >= 1000 ? GpuWatchdogDecision::Log
                                 : GpuWatchdogDecision::Wait;
}
// rt24c (crash de boot rt24b, log urban__40): excecao em
// caminho acessorio (present/acquire) ou na sincronizacao do
// watchdog (cv.wait_for) NUNCA derruba boot/EE. Present e
// acessorio com fallback framebuffer: fila morta nomeada e
// segue. Watchdog sem cv confiavel nao pode esperar: stream
// morto declarado, pendentes descartados contados (mesma
// recuperacao do timeout rt24b). Ja morto = noop (sem
// re-logar nem re-descartar).
enum class GpuFaultRecovery : int {
  MarkQueueDeadFallback = 0,
  DeclareStreamDeadDrop = 1,
  AlreadyDeadNoop = 2
};
inline constexpr GpuFaultRecovery gpu_fault_recovery(
    bool present_path, bool already_dead) {
  if (already_dead) return GpuFaultRecovery::AlreadyDeadNoop;
  return present_path
             ? GpuFaultRecovery::MarkQueueDeadFallback
             : GpuFaultRecovery::DeclareStreamDeadDrop;
}
// rt25 (log urban__41 7oua, "tudo preto"): a excecao
// "Function not implemented" (ENOSYS) do primeiro acquire
// era std::thread::detach() -- o libnx nao registra
// __syscall_thread_detach (newlib.o so tem create/exit/
// join/self), pthread_detach do libsysbase retorna ENOSYS
// e o libstdc++ lanca system_error. A thread de acquire
// nasce via pthread_create sem detach (padrao da poll
// thread de input v18.3, que ja tinha morrido de detach).
// E o fallback framebuffer nao apresentava porque a
// swapchain deko3d e dona do NWindow: framebufferCreate
// falha enquanto ela existe. Recuperacao: fila morta +
// framebufferCreate falhou + thread de acquire FORA do
// dkSwapchainAcquireImage = destruir a swapchain (imagens
// vazadas, nunca liberadas) e tentar de novo. Thread
// dentro do acquire = compositor travado de verdade:
// destruir em uso e pior que tela preta, bloqueia nomeado.
enum class GpuFallbackRecovery : int {
  AlreadyReady = 0,
  TryFramebuffer = 1,
  DestroySwapchainRetry = 2,
  BlockedAcquireInflight = 3,
  NoSwapchainGiveUp = 4
};
inline constexpr GpuFallbackRecovery gpu_fallback_recovery(
    bool fb_ready, bool first_try_failed, bool swapchain_present,
    bool acquire_inflight) {
  if (fb_ready) return GpuFallbackRecovery::AlreadyReady;
  if (!first_try_failed) return GpuFallbackRecovery::TryFramebuffer;
  if (!swapchain_present)
    return GpuFallbackRecovery::NoSwapchainGiveUp;
  if (acquire_inflight)
    return GpuFallbackRecovery::BlockedAcquireInflight;
  return GpuFallbackRecovery::DestroySwapchainRetry;
}
// HUD GPU no pend (rt24b): area valid NOVA desde o snapshot
// (draws GPU aceitos depois, incl. HUD de dano desenhado na
// GPU) refresca o held com o MESMO gate de tamanho das
// strips CPU; crescimento grande = cena parcial, pula
// contado (copiar reintroduziria o pisca).
inline constexpr bool gpu_held_hud_gpu_refresh_ok(
    int64_t new_valid_px, int64_t frame_px, size_t rect_count) {
  return gpu_held_hud_refresh_ok(new_valid_px, frame_px,
                                 rect_count);
}

// Seed direct epoch nao-ativo valid-only (furo 5): gaps
// semeados da VRAM nao viram valid permanente (camada que
// chega depois repoe no proximo direct); gap >=7/8 do frame
// = epoch oco, direct seria scanout sem guard -- fallback
// CPU com guards. Epoch ativo/dirty e o pos-materialize
// cross-epoch (autoridade mergeada) seguem como antes.
enum class GpuDirectSeedGate : int {
  AllowPromote = 0, AllowNoPromote = 1, Fallback = 2
};
inline GpuDirectSeedGate gpu_direct_seed_gate(
    bool epoch_active, uint64_t dirty_batches, int64_t gap_px,
    int64_t frame_px, bool recoverable_empty = false) {
  // rt22: vazio recuperavel semeia integral da VRAM autoridade
  // e promove (valid fullscreen; subtract futuro volta a
  // esvaziar e o ciclo se repete contado, sem fallback).
  if (epoch_active || dirty_batches > 0 || gap_px <= 0 ||
      recoverable_empty)
    return GpuDirectSeedGate::AllowPromote;
  if (frame_px > 0 && gap_px * 8 >= frame_px * 7)
    return GpuDirectSeedGate::Fallback;
  return GpuDirectSeedGate::AllowNoPromote;
}

// Furo 2 ATLAS FRAME-SET: prev_texes era sobrescrito a cada
// flush (so o ultimo agregado) e a 1a alocacao protegia so o
// pend; alloc_evict single evictava textura quente do frame
// (present A/B alternando) que re-subia no present seguinte.
// prev vira uniao acumulada dos frames recentes com teto FIFO
// (re-uso move p/ o fim: sai quem nao volta ha mais tempo).
// rt20 (log 03b0): teto 128 saturava na 1a janela e 99,9%
// dos retries caiam desprotegidos (proteger pend+128 fazia o
// alloc falhar e o retry sem protecao evictava quente).
// Working set ~38/present; prev recente de 32 + pend do frame
// cabe no atlas sem auto-derrotar a protecao.
// rt21c isolamento (GPT, log 02ba: pisca persiste, direct
// 10,4%, anyrank_ok 1/164, retry_unprot 163): cap64 +
// protect_trimmed por area da rt21b REVERTIDOS p/ a politica
// pre-rt21b (cap32, uniao pend+prev sem corte por area).
// Epoch mat-sub / seed-run / batch-vazio da rt21b FICAM --
// so a politica do atlas volta, p/ isolar a variavel.
inline constexpr size_t kGpuTexProtectCap = 32;
inline void gpu_tex_protect_accumulate(
    std::vector<uint64_t>& set,
    const std::vector<uint64_t>& frame,
    size_t cap = kGpuTexProtectCap) {
  for (uint64_t k : frame) {
    if (k == 0) continue;
    for (size_t i = 0; i < set.size(); ++i)
      if (set[i] == k) {
        set.erase(set.begin() + int(i));
        break;
      }
    set.push_back(k);
    while (set.size() > cap) set.erase(set.begin());
  }
}
inline std::vector<uint64_t> gpu_tex_protect_union(
    const std::vector<uint64_t>& a,
    const std::vector<uint64_t>& b) {
  std::vector<uint64_t> out = a;
  for (uint64_t k : b) {
    bool seen = false;
    for (uint64_t x : out) seen = seen || x == k;
    if (!seen) out.push_back(k);
  }
  return out;
}
inline bool gpu_tex_protect_contains(
    const std::vector<uint64_t>& set, uint64_t k) {
  for (uint64_t x : set)
    if (x == k) return true;
  return false;
}

// rt26 prevencao (pedido do Joao: plano p/ erro nao repetir).
// Pin de textura grande recente: prev FIFO de 32 por flush
// expirava dentro do frame (log h5cb protect_max=58, pend_max
// 27, ~76 texturizadas/present) e os dois 576x576 se
// expulsavam. Pin separado, teto por contagem E area (nunca
// o working set inteiro: cap64/128 ja auto-derrotou), entra
// em TODA tentativa incl. assemble. Sai o grande nao reusado
// ha mais tempo.
// rt29: 131072 nao pinava o 320x320 (102400px) que o log
// dg6p expulsava quente (victimhot conta >=65536px): pin
// alinha com a classe contada, tetos cap12/area intactos.
inline constexpr int64_t kGpuTexHotMinPx = 65536;
inline constexpr size_t kGpuTexHotCap = 12;
inline constexpr int64_t kGpuTexHotMaxPx = 2097152;
struct GpuTexHotSet {
  std::vector<std::pair<uint64_t, int64_t>> items;  // LRU->MRU
  int64_t total_px = 0;
  void clear() { items.clear(); total_px = 0; }
  bool contains(uint64_t key) const {
    for (const auto& it : items)
      if (it.first == key) return true;
    return false;
  }
  std::vector<uint64_t> keys() const {
    std::vector<uint64_t> out;
    out.reserve(items.size());
    for (const auto& it : items) out.push_back(it.first);
    return out;
  }
  void note(uint64_t key, int64_t px) {
    if (key == 0 || px < kGpuTexHotMinPx) return;
    for (size_t i = 0; i < items.size(); ++i)
      if (items[i].first == key) {
        total_px -= items[i].second;
        items.erase(items.begin() + int(i));
        break;
      }
    items.push_back({key, px});
    total_px += px;
    while (items.size() > 1 &&
           (items.size() > kGpuTexHotCap ||
            total_px > kGpuTexHotMaxPx)) {
      total_px -= items.front().second;
      items.erase(items.begin());
    }
  }
};
// Contencao do atlas: assemble falhou = reset defrag UMA vez
// por cooldown (re-upload do WS uma vez, nao 76MB/30p); dentro
// do cooldown recusa p/ replay CPU contado. Nunca retry sem
// protecao, nunca reset em loop, nunca crash por thrash.
enum class GpuAtlasContainment : int {
  AssembleOk = 0, ResetDefrag = 1, RefuseCpu = 2
};
inline constexpr uint64_t kGpuAtlasResetCooldownSubmits = 1024;
inline constexpr GpuAtlasContainment gpu_atlas_containment(
    bool assemble_ok, uint64_t submits_since_reset,
    uint64_t cooldown = kGpuAtlasResetCooldownSubmits) {
  if (assemble_ok) return GpuAtlasContainment::AssembleOk;
  return submits_since_reset >= cooldown
      ? GpuAtlasContainment::ResetDefrag
      : GpuAtlasContainment::RefuseCpu;
}
// Variantes por params (crop/conteudo) sem teto acumulavam
// live 113->441 no log h5cb com so 239 params: slot velho so
// saia sob pressao do proprio tamanho. Teto por params;
// note() devolve as variantes velhas p/ eviction dirigida
// (protecao decide no sink). Tracker com teto proprio.
struct GpuTexVariantTracker {
  static constexpr size_t kMaxParams = 1024;
  static constexpr size_t kMaxVariants = 4;
  std::vector<std::pair<uint64_t, std::vector<uint64_t>>> by_params;
  uint64_t resets = 0;
  void clear() { by_params.clear(); }
  std::vector<uint64_t> note(uint64_t params, uint64_t key) {
    std::vector<uint64_t> evict;
    if (params == 0 || key == 0) return evict;
    size_t idx = by_params.size();
    for (size_t i = 0; i < by_params.size(); ++i)
      if (by_params[i].first == params) { idx = i; break; }
    if (idx == by_params.size()) {
      if (by_params.size() >= kMaxParams) {
        by_params.clear();
        ++resets;
      }
      by_params.push_back({params, {}});
      idx = by_params.size() - 1;
    }
    auto& keys = by_params[idx].second;
    for (size_t i = 0; i < keys.size(); ++i)
      if (keys[i] == key) {
        keys.erase(keys.begin() + int(i));
        break;
      }
    keys.push_back(key);
    while (keys.size() > kMaxVariants) {
      evict.push_back(keys.front());
      keys.erase(keys.begin());
    }
    return evict;
  }
};
// rt74 negative-cache do atlas (log 1qd2: alloc_fail10703 e
// textoobig33751 numa janela, miss33755): o cooldown rt26 era
// de UMA chave; com dezenas de chaves recusadas alternando,
// cada draw refazia multi+assemble O(slots^2) antes de
// recusar -- CPU queimada no thrash, unique 2-8 e zero.
// Anel das ultimas recusas com cooldown por chave: recusa
// recente da MESMA chave nao refaz a busca; chave nova ou
// cooldown vencido tenta de verdade (atlas pode ter liberado).
struct GpuAtlasRefuseCache {
  static constexpr size_t kCap = 64;
  static constexpr uint64_t kCooldownSubmits = 64;
  struct Entry { uint64_t key = 0, seq = 0; };
  Entry entries[kCap] = {};
  size_t next = 0;
  uint64_t hits = 0;
  void clear() { for (Entry& e : entries) e = Entry{}; next = 0; }
  bool refused_recently(uint64_t key, uint64_t seq) {
    if (key == 0) return false;
    for (const Entry& e : entries)
      if (e.key == key && seq >= e.seq &&
          seq - e.seq < kCooldownSubmits) {
        ++hits;
        return true;
      }
    return false;
  }
  void note_refused(uint64_t key, uint64_t seq) {
    if (key == 0) return;
    for (Entry& e : entries)
      if (e.key == key) { e.seq = seq; return; }
    entries[next] = Entry{key, seq};
    next = (next + 1) % kCap;
  }
};

// HUD held rt26: fresh = valid novo UNION redraw desde o
// snapshot. So valid novo era cego por construcao (snapshot
// nasce valid fullscreen via seed; HUD de dano redesenhado
// dentro da area valid nao gerava diff, hudgpu=0 no log
// h5cb). Clipado ao frame e coalescido; gate de tamanho do
// chamador segue decidindo HUD vs cena parcial.
inline std::vector<GpuRect> gpu_held_fresh_rects(
    const std::vector<GpuRect>& valid,
    const std::vector<GpuRect>& snap_valid,
    const std::vector<GpuRect>& redraw,
    const GpuRect& frame) {
  std::vector<GpuRect> out;
  for (const GpuRect& r : valid) {
    std::vector<GpuRect> d = gpu_rect_minus_list(r, snap_valid);
    out.insert(out.end(), d.begin(), d.end());
  }
  for (const GpuRect& r : redraw) {
    const GpuRect c{std::max(r.x0, frame.x0),
                    std::max(r.y0, frame.y0),
                    std::min(r.x1, frame.x1),
                    std::min(r.y1, frame.y1)};
    if (!c.empty()) out.push_back(c);
  }
  return gpu_rects_coalesce(out);
}
// Gate rt26 mais estrito que o rt24 (1/4): refresh sobre held
// mistura fases; so HUD pequeno (<=1/8 do frame, <=32 rects)
// entra. Cena parcial em partes era o sintoma do Joao.
inline constexpr bool gpu_held_hud_refresh_ok_rt26(
    int64_t px, int64_t frame_px, size_t rect_count) {
  return px > 0 && frame_px > 0 && rect_count > 0 &&
         rect_count <= 32 && px * 8 <= frame_px;
}
// rt27 (log w1g6: direct 30/30, stale0, mas HUD meio
// piscando, cenario preto que volta, hudgpu refresh=0
// skip=119 seen=3,55Mpx): o redraw desde o snapshot coleta
// TODOS os subrects de cor do flush -- cena inteira, nao so
// HUD. O gate <=1/8 + <=32 rects reprovava o lote todo em
// todo present held, entao o HUD novo nunca chegava ao held
// e a tela alternava live (HUD novo) x held (HUD velho).
// Correcao: rect grande de cena nao envenena o lote; so
// rect pequeno (<=1/16 do frame: barra de vida larga/
// segmentada cabem, bbox de cenario nao) entra no refresh,
// com o mesmo teto total <=1/8. Rect de cena e contado
// nomeado (scene_px), nunca copiado sobre o held.
inline constexpr int64_t kGpuHeldHudRectMaxFracDen = 16;
struct GpuHeldHudFresh {
  std::vector<GpuRect> rects;  // pequenos, coalescidos
  int64_t px = 0;              // soma dos pequenos
  int64_t scene_px = 0;        // soma dos grandes (cena)
  uint64_t scene_rects = 0;
};
inline GpuHeldHudFresh gpu_held_hud_fresh_filter(
    const std::vector<GpuRect>& fresh, int64_t frame_px) {
  GpuHeldHudFresh out;
  const int64_t rect_cap =
      frame_px > 0 ? frame_px / kGpuHeldHudRectMaxFracDen : 0;
  for (const GpuRect& r : fresh) {
    if (r.empty()) continue;
    if (rect_cap > 0 && r.area() <= rect_cap)
      out.rects.push_back(r);
    else {
      out.scene_px += r.area();
      ++out.scene_rects;
    }
  }
  out.rects = gpu_rects_coalesce(out.rects);
  for (const GpuRect& r : out.rects) out.px += r.area();
  return out;
}
// Motivo nomeado do skip do refresh HUD (gate do proximo
// log distingue overflow/px/rects/so-cena; skip sem motivo
// era o furo do w1g6).
enum class GpuHudSkipReason : int {
  None = 0, Overflow = 1, PxGate = 2, RectGate = 3,
  SceneOnly = 4
};
inline constexpr GpuHudSkipReason gpu_hud_skip_reason(
    bool overflow, int64_t small_px, int64_t scene_px,
    int64_t frame_px, size_t rect_count) {
  if (overflow) return GpuHudSkipReason::Overflow;
  if (small_px <= 0)
    return scene_px > 0 ? GpuHudSkipReason::SceneOnly
                        : GpuHudSkipReason::None;
  if (rect_count > 32) return GpuHudSkipReason::RectGate;
  if (frame_px <= 0 || small_px * 8 > frame_px)
    return GpuHudSkipReason::PxGate;
  return GpuHudSkipReason::None;
}
// Snapshot anti-preto (cenario preto que volta com direct
// 30/30 e stale0): snapshot tirado na fase "completa" pode
// copiar RT semeado de VRAM ainda preta/parcial (seed_full
// ~13/janela no w1g6) e o held alterna preto x cena. A copia
// RT->staging->held passa pela CPU: amostra nz do staging
// (RGB!=0) decide. Snapshot colapsado (<1/16 nz) com held
// anterior com conteudo (>1/4 nz) e REJEITADO contado --
// held velho segue (idade teto 3 ja limita), nunca preto
// novo sobre cena boa. Fade/cena preta legitima: sem held
// com conteudo, aceita; com held, rejeita no maximo ate o
// teto de idade cair p/ Live.
inline constexpr bool gpu_snapshot_black_reject(
    uint64_t nz, uint64_t sampled, uint64_t prev_nz,
    uint64_t prev_sampled) {
  if (sampled == 0 || prev_sampled == 0) return false;
  return nz * 16 < sampled && prev_nz * 4 > prev_sampled;
}
// Clip do readback parcial as paginas tocadas (vai-e-volta
// CPU<->GPU, maior custo do w1g6: mat 449/janela, rb
// 65-71MB, merge 231-252ms, seed ~52MB): materialize
// parcial lia o dirty rect INTEIRO se ele cruzasse uma
// pagina tocada. So as celulas de pagina tocadas precisam
// mergear agora; o resto segue dirty residente (autoridade
// RT) p/ a barreira real. Particao exata: clip U resto =
// rect, disjuntos (resto via gpu_rect_minus_list no sink).
inline std::vector<GpuRect> gpu_rect_clip_to_pages(
    GpuRect r, uint32_t base, uint32_t fbw, uint32_t psm,
    const bool page_hit[512]) {
  std::vector<GpuRect> out;
  if (r.empty()) return out;
  const int ph = gpu_page_h(psm);
  const uint32_t w = std::max<uint32_t>(1, fbw);
  const int x0 = std::max(0, r.x0), y0 = std::max(0, r.y0);
  const int c0 = x0 >> 6, c1 = (std::max(x0 + 1, r.x1) - 1) >> 6;
  const int r0 = y0 / ph, r1 = (std::max(y0 + 1, r.y1) - 1) / ph;
  for (int row = r0; row <= r1; ++row)
    for (int col = c0; col <= c1; ++col) {
      const uint32_t pg =
          (base + uint32_t(row) * w + uint32_t(col)) & 511u;
      if (!page_hit[pg]) continue;
      const GpuRect cell{std::max(r.x0, col << 6),
                         std::max(r.y0, row * ph),
                         std::min(r.x1, (col + 1) << 6),
                         std::min(r.y1, (row + 1) * ph)};
      if (!cell.empty()) out.push_back(cell);
    }
  return gpu_rects_coalesce(out);
}
// Watchdog independente rt27 (crash silencioso w1g6:
// present para em 1140/66,96s, heartbeat para 67,82s, EE
// gira 94% ate 73,32s sem excecao/watchdog/stream): o
// watchdog rt24b so avaliava em publish/drain do EE -- EE
// girando sem publicar nunca avaliava. Thread propria
// avalia progresso do worker com pendente: sem progresso
// pelo teto = stall nomeado + stream morto (mesma
// recuperacao, sem enfraquecer). Sem pendente = ocioso
// legitimo (menu/cutscene), nunca declara.
inline constexpr bool gpu_watchdog_stall_declare(
    bool stream_dead, uint64_t pending_chunks,
    uint64_t no_progress_ms, uint64_t dead_ms) {
  return !stream_dead && pending_chunks > 0 &&
         dead_ms > 0 && no_progress_ms >= dead_ms;
}
// rt27b (bloqueios GPT rt27): o stall rt27 so declarava com
// pending>0 -- EE travado ANTES de publicar (fila vazia) era
// invisivel, e try_to_lock falhando pulava o ciclo em
// silencio. Tres stalls SEPARADOS, decisao pura:
// - worker_stall: pendente>0 sem completed avancar OU um
//   unico Execute aberto alem do teto (chunk preso mesmo com
//   fila vazia). Warn 1s, dead no teto (5s).
// - producer_stall: heartbeat do produtor (seq de Enqueue de
//   trabalho GS, sem Present) congelado. Espera legitima
//   (loading/menu/filme) mantem o latch de present chamando
//   Present/Sync: produtor congelado com present vivo so
//   AVISA (warn tardio 10s), nunca declara morto. Dead so
//   com produtor E present congelados alem do teto --
//   assinatura w1g6 (present/heartbeat param, EE gira).
//   So armado depois de produtor+present+publish reais
//   (boot nao declara). Tick do watchdog com gap grande
//   (suspend/clock jump) reseta baselines: nao e stall.
// - queue_lock_stall: try_to_lock do mutex da fila falhando
//   continuo. Warn 1s, dead no teto; no dead o stream e
//   marcado morto por atomico SEM tocar a fila (quem segura
//   o mutex pode estar dentro dela) -- quarentena, nunca
//   reuso de chunk/buffer acessivel por thread antiga.
// Reuso de buffer (spare) so com stream vivo E mesma epoch
// de quando o chunk saiu da fila; pos-morte = quarentena.
inline constexpr uint64_t kGpuProducerWarnSlowMs = 10000;
inline constexpr uint64_t kGpuWatchdogTickGapResetMs = 2000;
struct GpuStallInput {
  bool stream_dead = false;
  bool armed = false;  // produtor+present+publish ja reais
  uint64_t pending_chunks = 0;
  uint64_t worker_no_progress_ms = 0;  // completed congelado
  uint64_t worker_exec_age_ms = 0;     // Execute aberto
  uint64_t producer_no_progress_ms = 0;
  uint64_t present_no_progress_ms = 0;
  uint64_t queue_lock_held_ms = 0;  // try_to_lock falhando
  uint64_t tick_gap_ms = 0;         // gap entre ticks
  uint64_t dead_ms = kGpuWatchdogDeadMs;
};
struct GpuStallDecision {
  bool reset_baseline = false;
  bool worker_warn = false, worker_dead = false;
  bool producer_warn = false, producer_dead = false;
  bool queue_lock_warn = false, queue_lock_dead = false;
};
inline constexpr GpuStallDecision gpu_stall_decision(
    const GpuStallInput& in) {
  GpuStallDecision d;
  if (in.tick_gap_ms > kGpuWatchdogTickGapResetMs) {
    d.reset_baseline = true;
    return d;
  }
  if (in.stream_dead || in.dead_ms == 0) return d;
  const uint64_t worker_ms =
      in.pending_chunks > 0
          ? (in.worker_no_progress_ms > in.worker_exec_age_ms
                 ? in.worker_no_progress_ms
                 : in.worker_exec_age_ms)
          : in.worker_exec_age_ms;
  d.worker_warn = worker_ms >= 1000;
  d.worker_dead = worker_ms >= in.dead_ms;
  if (in.armed) {
    d.producer_warn =
        (in.producer_no_progress_ms >= 1000 &&
         in.present_no_progress_ms >= 1000) ||
        in.producer_no_progress_ms >= kGpuProducerWarnSlowMs;
    d.producer_dead =
        in.producer_no_progress_ms >= in.dead_ms &&
        in.present_no_progress_ms >= in.dead_ms;
  }
  d.queue_lock_warn = in.queue_lock_held_ms >= 1000;
  d.queue_lock_dead = in.queue_lock_held_ms >= in.dead_ms;
  return d;
}
// Buffer so volta ao pool de reuso com stream vivo e epoch
// intacta; qualquer morte no meio = quarentena contada.
inline constexpr bool gpu_chunk_reuse_ok(bool stream_dead,
                                         uint64_t chunk_epoch,
                                         uint64_t stream_epoch) {
  return !stream_dead && chunk_epoch == stream_epoch;
}
// rt28 (log 390v rt27b: hudrefresh_win=0 em TODA janela,
// hudskip_ovf cumulativo 161, hudredraw 6-16/janela): a
// coleta cap128 sem coalescer durante o flush enchia com
// subrect pequeno de cena e o overflow LIMPAVA o lote
// inteiro -- HUD pequeno no meio da cena nunca chegava ao
// held. Acumulador limitado que NUNCA limpa tudo: cap 128,
// prioridade HUD (barra larga/fina vida/especial, depois
// rect pequeno, resto por area), despejo do pior contado
// (dropped/evicted nomeados, cena fora do lote contada no
// chamador). Refresh fatia p/ <=32 rects e <=1/8 do frame
// na mesma prioridade: lote estourado refresca a fatia HUD
// e adia o resto contado, nunca descarta tudo.
inline constexpr int gpu_hud_rect_priority_class(GpuRect r) {
  const int64_t w = int64_t(r.x1) - r.x0;
  const int64_t h = int64_t(r.y1) - r.y0;
  if (w >= 64 && h > 0 && h <= 64 && w >= 3 * h) return 0;
  if (r.area() <= 4096) return 1;
  return 2;
}
// true se a e PIOR que b (despeja primeiro).
inline constexpr bool gpu_hud_rect_worse(GpuRect a, GpuRect b) {
  const int ca = gpu_hud_rect_priority_class(a);
  const int cb = gpu_hud_rect_priority_class(b);
  if (ca != cb) return ca > cb;
  return a.area() > b.area();
}
struct GpuHudRedrawAccum {
  static constexpr size_t kCap = 128;
  // rt29 (log dg6p: huddrop 11k/janela, hudpend=128 sempre,
  // huddefer/restore 2,8-3,6k): coleta sem coalescer
  // enchia o cap com subrect repetido/sobreposto de cena e
  // o despejo nao tinha nome por classe -- nao dava p/
  // provar que vida/especial (classe0) nunca caiam. Agora:
  // coalesce na coleta (contido/contendo/sobreposto/
  // adjacente com uniao sem desperdicio; classe0 mesma
  // faixa funde segmentos da barra mesmo com gap pequeno,
  // gap copia do frame vivo = fundo da barra), classe0
  // nunca despejada nem expulsa (so funde; se nem fundir
  // couber, drop classe0 contado p/ o gate falhar nomeado),
  // despejo contado por classe.
  std::vector<GpuRect> rects;
  uint64_t dropped_rects = 0, dropped_px = 0;
  uint64_t evicted_rects = 0, contained_rects = 0;
  uint64_t coalesced_rects = 0;
  uint64_t dropped_class[3] = {};
  uint64_t evicted_class[3] = {};
  void clear() { rects.clear(); }
  static bool mergeable(GpuRect a, GpuRect b, GpuRect& u) {
    u = a.united(b);
    // Teto 1/16 do frame 640x448: uniao maior viraria
    // "cena" no filtro do refresh e nunca refrescaria --
    // pior que os rects pequenos separados. Classe0 (barra
    // larga) funde acima do teto: slice aceita 1o ate 1/4.
    if (u.area() <= a.area() + b.area() &&
        (u.area() <= 17920 ||
         gpu_hud_rect_priority_class(u) == 0)) return true;
    // Barra segmentada: mesma faixa vertical, gap <=32px.
    const bool same_band = a.y0 == b.y0 && a.y1 == b.y1;
    const int gap = a.x1 <= b.x0 ? b.x0 - a.x1
                    : b.x1 <= a.x0 ? a.x0 - b.x1 : 0;
    const int64_t uw = int64_t(u.x1) - u.x0;
    const int64_t uh = int64_t(u.y1) - u.y0;
    return same_band && gap <= 32 && uh > 0 && uh <= 64 &&
           uw >= 3 * uh;  // faixa de barra (segmentos fundem)
  }
  void add(GpuRect r) {
    if (r.empty()) return;
    for (;;) {
      bool merged = false;
      for (size_t i = 0; i < rects.size(); ++i) {
        if (rects[i].contains(r)) { ++contained_rects; return; }
        GpuRect u;
        if (mergeable(rects[i], r, u)) {
          r = u;
          rects.erase(rects.begin() + int(i));
          ++coalesced_rects;
          merged = true;
          break;
        }
      }
      if (!merged) break;
    }
    if (rects.size() < kCap) { rects.push_back(r); return; }
    // Pior despejavel: classe0 nunca sai.
    size_t worst = rects.size();
    for (size_t i = 0; i < rects.size(); ++i) {
      if (gpu_hud_rect_priority_class(rects[i]) == 0) continue;
      if (worst == rects.size() ||
          gpu_hud_rect_worse(rects[i], rects[worst])) worst = i;
    }
    const int rc = gpu_hud_rect_priority_class(r);
    if (worst == rects.size() ||
        gpu_hud_rect_worse(r, rects[worst]) ||
        (rc != 0 && r.area() == rects[worst].area())) {
      ++dropped_rects;
      dropped_px += uint64_t(r.area());
      ++dropped_class[rc];
      return;
    }
    ++evicted_rects;
    ++dropped_rects;
    dropped_px += uint64_t(rects[worst].area());
    ++evicted_class[gpu_hud_rect_priority_class(rects[worst])];
    ++dropped_class[gpu_hud_rect_priority_class(rects[worst])];
    rects[worst] = r;
  }
};
struct GpuHudRefreshSlice {
  std::vector<GpuRect> rects;
  int64_t px = 0;
  uint64_t deferred_rects = 0;
  int64_t deferred_px = 0;
  // rt28 tela: adiado NAO pode sumir no clear do refresh
  // (parte do HUD velha no held = pisca continua); chamador
  // re-adiciona ao acumulador p/ o proximo held.
  std::vector<GpuRect> deferred;
};
// Fatia do refresh: prioridade HUD primeiro, teto 32 rects
// e 1/8 do frame (mesmo gate rt26). Rect que nao cabe e
// adiado contado; com qualquer rect <=1/8 a fatia e >0.
inline GpuHudRefreshSlice gpu_hud_refresh_slice(
    std::vector<GpuRect> rects, int64_t frame_px) {
  GpuHudRefreshSlice out;
  std::sort(rects.begin(), rects.end(),
            [](GpuRect a, GpuRect b) {
              return gpu_hud_rect_worse(b, a);
            });
  const int64_t budget = frame_px > 0 ? frame_px / 8 : 0;
  for (const GpuRect& r : rects) {
    if (r.empty()) continue;
    // Coalescido pode passar de 1/8: o primeiro (prioridade
    // HUD) entra sozinho ate 1/4, senao refresh volta a 0.
    if (out.rects.size() < 32 && budget > 0 &&
        (out.px + r.area() <= budget ||
         (out.rects.empty() && r.area() <= frame_px / 4))) {
      out.rects.push_back(r);
      out.px += r.area();
    } else {
      ++out.deferred_rects;
      out.deferred_px += r.area();
      out.deferred.push_back(r);
    }
  }
  return out;
}
// rt44 experimento desenho residual/HUD pendente: log rt43f
// huddefer 696-2071/janela hudpend ate 83 -- refresh fatiado
// 32 rects/1-8 frame atualiza HUD/menu parcial por present,
// resto adiado = parte velha alternando (pisca). Refresh
// inteiro num present: cap128 (cap do acumulador), orcamento
// frame inteiro; adiado so alem disso, contado igual.
inline GpuHudRefreshSlice gpu_rt44_hud_refresh_full(
    std::vector<GpuRect> rects, int64_t frame_px) {
  GpuHudRefreshSlice out;
  std::sort(rects.begin(), rects.end(),
            [](GpuRect a, GpuRect b) {
              return gpu_hud_rect_worse(b, a);
            });
  for (const GpuRect& r : rects) {
    if (r.empty()) continue;
    if (out.rects.size() < 128 && frame_px > 0 &&
        out.px + r.area() <= frame_px) {
      out.rects.push_back(r); out.px += r.area();
    } else {
      ++out.deferred_rects; out.deferred_px += r.area();
      out.deferred.push_back(r);
    }
  }
  return out;
}
// rt47 experimento alpha/blend camada transparente, base
// rt44 (melhor tela, ~30% artefatos; rt45b sem cap e rt46b
// cena refresh pioraram). Blend real GPU (dual-source,
// premul shader + fator Src1Alpha) sai do sink: batch com
// ABE nao-identidade recusa contado e replay CPU bit-exato.
// Identidade/sem ABE segue GPU. Se artefato cair, blend
// GPU participava; igual = alpha morto, foco Z/formato.
inline constexpr bool gpu_rt47_blend_refuse(bool abe,
                                            uint64_t alpha_reg) {
  return abe && !gs_alpha_identity(alpha_reg);
}
// rt63 quadro residente/blend GPU (diretiva Joao: blend pra
// GPU, culpado do quit e outro): subset AMPLO exato desenha
// no RT residente; fallback CPU so nao-seguro. Amplo =
// equacao com forma dual-source provada (gpu_blend_state
// supported, sem premul_unsafe) E fora do dominio dual
// C>128 (sonda bringup reprovada no Tegra: probe px
// 0xff7f7f7f/0xffffffff, fator Src1Alpha clampa em 1 --
// alpha 0x44 com As>128 NAO e exato via dual e segue
// replay CPU contado; FIX<=128 dual e dst Zero/One entram).
// Recusa = blend real fora do amplo.
inline bool gpu_rt63_blend_gpu_amplo(bool abe,
                                     uint64_t alpha_reg) {
  if (!abe || gs_alpha_identity(alpha_reg)) return false;
  const GpuBlendState s = gpu_blend_state(alpha_reg);
  if (!s.supported || s.premul_unsafe) return false;
  if (gpu_blend_c_over_128(s)) return false;
  return true;
}
// Subset estreito rt61b (dst Zero/One, coef src [0,1]):
// subconjunto do amplo, mantido p/ prova host comparativa.
inline bool gpu_rt63_blend_gpu_safe(bool abe,
                                    uint64_t alpha_reg) {
  if (!gpu_rt63_blend_gpu_amplo(abe, alpha_reg)) return false;
  const GpuBlendState s = gpu_blend_state(alpha_reg);
  if (s.op != GpuBlendOp::Add) return false;
  if (s.dst_factor != GpuBlendFactor::Zero &&
      s.dst_factor != GpuBlendFactor::One) return false;
  const double cmax = s.c_is_src_alpha ? 255.0 / 128.0
                                       : s.fix / 128.0;
  const double p0 = s.src_coef_base;
  const double p1 = s.src_coef_base + s.src_coef_k * cmax;
  return p0 >= 0.0 && p0 <= 1.0 && p1 >= 0.0 && p1 <= 1.0;
}
inline constexpr bool gpu_rt63_blend_refuse(bool abe,
                                            uint64_t alpha_reg) {
  return abe && !gs_alpha_identity(alpha_reg) &&
         !gpu_rt63_blend_gpu_amplo(abe, alpha_reg);
}
// rt68 residente COMPLETO (ordem Joao): alpha exato GPU
// inclusive 0x44 (As>128), premul_unsafe, C=DstAlpha,
// beta=1+C/128, PABE e COLCLAMP=0. Mecanismo: feedback
// GPU -- antes do seg, copia GPU da regiao do RT residente
// p/ imagem feedback (sem CPU, sem seed/readback) e o
// shader le dst texelFetch e calcula a equacao GS inteira
// ((A-B)*C>>7)+D com shift aritmetico (floor), clamp ou
// wrap &0xFF, PABE (blend so se As&0x80, senao Src) e
// alfa=As: bit-identico a gs_alpha_blend_eq (prova host
// exaustiva equacoes x amostras). Blend fixed-function
// fica DESLIGADO no seg exato (shader escreve o resultado
// final; dual-source C>128 clampado nao participa).
// Recusa rt68: so equacao invalida (CPU tambem nao blend).
inline constexpr bool gpu_rt68_blend_exact(bool abe,
                                           uint64_t alpha_reg) {
  return abe && valid_alpha_equation(alpha_reg) &&
         !gs_alpha_identity(alpha_reg);
}
inline constexpr bool gpu_rt68_blend_refuse(bool abe,
                                            uint64_t alpha_reg) {
  return abe && !gs_alpha_identity(alpha_reg) &&
         !gpu_rt68_blend_exact(abe, alpha_reg);
}
// Pack p/ Params.spr_org[3] (livre): bit16 enable, bits
// 0-1 A, 2-3 B, 4-5 C, 6-7 D, 8-15 FIX, bit17 PABE,
// bit18 COLCLAMP. Shader decodifica igual (host confere).
inline constexpr uint32_t gpu_rt68_blend_pack(
    uint64_t alpha_reg, bool pabe, bool colclamp) {
  const AlphaEquation e = decode_alpha(alpha_reg);
  return (1u << 16) | uint32_t(e.a) | (uint32_t(e.b) << 2) |
         (uint32_t(e.c) << 4) | (uint32_t(e.d) << 6) |
         (uint32_t(e.fix) << 8) | (pabe ? 1u << 17 : 0u) |
         (colclamp ? 1u << 18 : 0u);
}
// Modelo host do shader exato (inteiro, sem float): tem que
// ser bit-identico a gs_alpha_blend_eq p/ toda equacao.
inline uint32_t gpu_rt68_blend_exact_model(uint32_t src,
                                           uint32_t dst,
                                           uint32_t pack) {
  const uint32_t sa = src >> 24, da = dst >> 24;
  if ((pack & (1u << 17)) && !(sa & 0x80u)) return src;
  const auto sel = [](uint32_t s, uint32_t sv, uint32_t dv) {
    return s == 0u ? int32_t(sv) : s == 1u ? int32_t(dv) : 0;
  };
  const uint32_t csel = (pack >> 4) & 3u;
  const int32_t cv = csel == 0u ? int32_t(sa)
                     : csel == 1u ? int32_t(da)
                                  : int32_t((pack >> 8) & 0xFFu);
  uint32_t out = sa << 24;
  for (int ch = 0; ch < 3; ++ch) {
    const uint32_t sv = (src >> (8 * ch)) & 0xFFu;
    const uint32_t dv = (dst >> (8 * ch)) & 0xFFu;
    const int32_t av = sel(pack & 3u, sv, dv);
    const int32_t bv = sel((pack >> 2) & 3u, sv, dv);
    const int32_t dd = sel((pack >> 6) & 3u, sv, dv);
    const int32_t prod = (av - bv) * cv;
    const int32_t scaled =
        prod >= 0 ? prod / 128 : -((-prod + 127) / 128);
    int32_t v = scaled + dd;
    v = (pack & (1u << 18))
            ? std::clamp(v, 0, 255)
            : int32_t(uint32_t(v) & 0xFFu);
    out |= uint32_t(v) << (8 * ch);
  }
  return out;
}
// rt68 (log l8ad rt64: pacing med117/max160 vs rt63 med25,
// exact445 copy_kb10035/janela, icone HUD verde solido):
// feedback exato p/ TODO blend custou copia+barreira por seg
// e quebrou o icone pequeno do HUD. Amplo (dual provado
// rt63, fluidez+HUD ok) volta ao dual fixed-function sem
// copia; exact feedback SO onde dual nao e exato (0x44
// C>128/premul/Ad/PABE/COLCLAMP). Barra de vida intocada:
// mesmo caminho amplo da rt63.
inline bool gpu_rt68_blend_exact_needed(bool abe,
                                        uint64_t alpha_reg) {
  return gpu_rt68_blend_exact(abe, alpha_reg) &&
         !gpu_rt63_blend_gpu_amplo(abe, alpha_reg);
}
inline bool gpu_rt68_blend_amplo_dual(bool abe,
                                      uint64_t alpha_reg) {
  return gpu_rt63_blend_gpu_amplo(abe, alpha_reg);
}
// Gate janela rt68: gpu (amplo+exact)>0, unsafe=0, recusado
// replayado na mesma janela (equacao invalida), seed/rb
// reportados por janela (queda vs rt63 = tela/log decide).
inline constexpr bool gpu_rt68_blend_window_ok(
    uint64_t gpu_win, uint64_t unsafe_win,
    uint64_t refused_win, uint64_t replay_ok_win) {
  return gpu_win > 0 && unsafe_win == 0 &&
         replay_ok_win >= refused_win;
}
// rt68 decoder shadow (auditoria): medicao full-frame SO,
// present intocado, SERVE proibido, native segue OFF padrao
// (suspeito quit/missao2 desde rt54). Shadow opt-in com
// kill-switch; fila com cap (estouro desliga shadow contado,
// nunca bloqueia guest); diff amostrado (1 a cada N MBs).
inline constexpr uint64_t kRt65ShadowQueueCapBytes = 4u<<20;
inline constexpr uint64_t kRt65ShadowDiffSample = 64;
inline constexpr bool gpu_rt68_shadow_feed_ok(
    bool opt_in, bool kill, uint64_t queued_bytes,
    uint64_t add_bytes) {
  return opt_in && !kill &&
         queued_bytes + add_bytes <= kRt65ShadowQueueCapBytes;
}
inline constexpr bool gpu_rt68_shadow_serve_allowed() {
  return false;  // SERVE OFF sempre no shadow rt68
}
inline constexpr bool gpu_rt68_shadow_diff_sample(
    uint64_t mb_index) {
  return mb_index % kRt65ShadowDiffSample == 0;
}
// rt68 quit/title: titulo alcancado (foto Joao) mas guest
// parou de submeter, gif congelado 65s, wake/vsint 64 sem
// efeito, CD avancando. Watchdog novo so observa/re-dispara
// nivel CD/CRI + present da fonte titulo; nunca escreve ABA.
inline constexpr bool gpu_rt68_quit_watchdog_due(
    uint64_t gif_age_s, uint64_t since_last_s) {
  return gif_age_s >= 1 && since_last_s >= 1;
}
// rt47b gate janela (GPT): recusa e replay CPU na MESMA
// janela de log. refused/segs/replay/drawn sao deltas da
// janela; replay_ok>=refused prova todo batch recusado
// replayado (replay extra de outra recusa nao mascara),
// fail=0 e drawn_win=0 (GPU nunca desenhou blend real).
inline constexpr bool gpu_rt47b_blend_window_ok(
    uint64_t refused_win, uint64_t segs_win,
    uint64_t replay_ok_win, uint64_t replay_fail_win,
    uint64_t drawn_win) {
  return refused_win > 0 && segs_win >= refused_win &&
         replay_ok_win >= refused_win && replay_fail_win == 0 &&
         drawn_win == 0;
}
// rt48 experimento ordem camadas cena, base rt47b (melhora
// consideravel, pisca residual em certas areas). Fato: runs/
// segmentos/pend desenham na ordem do guest e materialize_all
// mergeia epoch velho antes do novo; mas na fronteira cena GPU
// x camada transparente CPU (replay blend rt47) o refuse_fine
// so materializa PARCIAL clipado as paginas do batch -- dirty
// anterior restante segue residente e mergeia DEPOIS do replay
// (keep rects/clip/subtract exato decidem o que cruza). Hipotese:
// esse resto reordena camada em certas areas. Experimento unico:
// batch BlendReal recusado cujo bbox/footprint/touch cruza dirty
// residente (pend incluso) faz flush ordenado COMPLETO
// (materialize_all keep, cronologia dos epochs) ANTES do replay
// CPU; sem cruzamento mantem parcial. Blend replay/HUD/atlas/
// ABA/captura intactos. Gate janela: refused>0 exige cross>0 e
// flush>=cross (mecanismo rodou na janela); refused=0 isenta
// (janela menu rt47b). Igual/pior = ordem nessa fronteira morta.
inline constexpr bool gpu_rt48_order_flush_needed(
    bool blend_real_refusal, bool crosses_dirty) {
  return blend_real_refusal && crosses_dirty;
}
inline constexpr bool gpu_rt48_order_window_ok(
    uint64_t refused_win, uint64_t cross_win,
    uint64_t flush_win) {
  return refused_win == 0 ||
         (cross_win > 0 && flush_win >= cross_win);
}
// rt49 experimento profundidade Z, base rt48 (alguma melhora,
// ainda pisca em preto). Fato de codigo: seg.use_z liga
// depthTestEnable tambem p/ zwrite sem ztest (ZTE off) e
// seg.zfunc herdava o ZTST cru (GEQUAL/GREATER residual):
// GPU rejeitava pixel que a CPU aceita (pipe: ztest off nunca
// rejeita, so escreve) = buraco preto onde a cena redesenha.
// Experimento unico: func efetiva = ztest ? ZTST : ALWAYS;
// ztest ligado inalterado. HUD/blend/ordem/atlas/ABA intactos.
// Gate janela: fixed>0 (mecanismo rodou; fixed=0 = hipotese
// nao exercitada, gate falha nomeado).
inline constexpr uint32_t gpu_rt49_z_effective_func(
    bool ztest, uint32_t zfunc) {
  return ztest ? zfunc : 1u;  // 1 ALWAYS
}
inline constexpr bool gpu_rt49_z_fixed(bool ztest, bool zwrite,
                                       uint32_t zfunc) {
  return !ztest && zwrite && zfunc != 1u;
}
inline constexpr bool gpu_rt49_z_window_ok(uint64_t fixed_win) {
  return fixed_win > 0;
}
// rt52 mapa novo, base rt49 (menu start 99%, cenario/HUD
// pisca preto; rt50 nearest e rt51 alpha frame mortos).
// Causa nova: igualdade/precisao do depth test REAL. Survey
// antigo: ZTST so ALWAYS/GEQUAL (GREATER=0). CPU interpola Z
// inteiro afim e GEQUAL passa no igual; GPU interpola z01
// float no rasterizador -- superficie coplanar/redesenhada
// pode cair 1 ulp abaixo do Z guardado e GEQUAL rejeita =
// buraco preto intermitente onde a cena/HUD redesenha.
// Experimento unico: depth bias constante positivo (maior =
// mais perto no GS) so em seg com ztest GEQUAL real; ALWAYS/
// zwrite-sem-teste intactos. HUD cap128/blend replay/flush
// ordenado/Z efetivo rt49/atlas/ABA/captura intactos.
// Gate janela: bias_win>0 e bias_win>=gequal_win (mecanismo
// rodou em todo seg GEQUAL da janela).
inline constexpr bool gpu_rt52_depth_bias(bool ztest,
                                          uint32_t zfunc) {
  return ztest && zfunc == 2u;  // 2 GEQUAL real
}
inline constexpr float gpu_rt52_bias_constant = 32.0f;
inline constexpr bool gpu_rt52_bias_window_ok(
    uint64_t gequal_win, uint64_t bias_win) {
  return gequal_win > 0 && bias_win >= gequal_win;
}
// rt53 combinada (ordem do Joao: TODAS as causas 2-8 de uma
// vez, base rt52 bias melhora minima gate OK). Identificador
// no log: id=rt53-all-causes-2-8. Frentes:
// 2 fill-rule/subpixel: tri nao-sprite expande 1/64px do
//   centroide (fecha seam de 1 ulp do transform NDC float;
//   sprite exato fora, borda inteira nao cruza centro).
// 3 atest x early-Z: batch com atest recusa p/ replay CPU
//   bit-exato (discard GPU fora; log rt52 atest=0, contado).
// 4 atlas: memo de chave desligado, hash de conteudo inteiro
//   toda vez (nunca hit velho por memo).
// 5 seed/merge: seed cor+depth e subrect = bbox inteiro do
//   run (sem gap nao-semeado marcado valido).
// 6 refresh defer: coalesce rects fresh (uniao<=soma) antes
//   da fatia cap128 (menos rects, mesmo px).
// 7 interpolacao: UV +1/512 texel (floor nao cai no texel
//   anterior por erro float na borda inteira).
// 8 feedback/textoobig ordem: TODA recusa cruzando dirty
//   faz flush ordenado completo antes do replay CPU
//   (rt48 era so BlendReal; cross=0 no log rt52).
inline constexpr float gpu_rt53_fill_expand_px = 1.0f/16.0f;  // rt54 forte
inline constexpr float gpu_rt53_uv_epsilon = 1.0f/128.0f;    // rt54 forte
// rt54 resíduo combinado (base rt53 melhorou, nao resolveu):
// 1 depth bias forte+slope GEQUAL/GREATER; 2 fill 1/16 toda
// prim incl sprite; 3 UV 1/128; 4 held idade 12 (liveexp/
// snapblack parcial); 5 ordem total com dirty residente;
// 6 crop textura margem 4; 7 seed subrect margem 1px.
inline constexpr bool gpu_rt54_depth_bias(bool ztest, uint32_t zfunc) {
  return ztest && zfunc >= 2u;
}
inline constexpr float gpu_rt54_bias_constant = 128.0f;
inline constexpr float gpu_rt54_bias_slope = 1.0f;
inline constexpr int gpu_rt54_crop_margin = 4;
inline GpuRect gpu_rt54_expand_rect(GpuRect r, int w, int h) {
  return GpuRect{std::max(0, r.x0 - 1), std::max(0, r.y0 - 1),
                 std::min(w, r.x1 + 1), std::min(h, r.y1 + 1)};
}
inline constexpr bool gpu_rt54_residual_window_ok(
    uint64_t depth, uint64_t fill, uint64_t uv,
    uint64_t order_flush, uint64_t order_cross) {
  return depth > 0 && fill > 0 && uv > 0 &&
         order_flush >= order_cross;
}
inline constexpr bool gpu_rt53_atest_refuse(bool atest) {
  return atest;
}
inline std::vector<GpuRect> gpu_rt53_coalesce_rects(
    std::vector<GpuRect> rects, uint64_t* merged_out) {
  uint64_t merged = 0;
  for (bool again = true; again;) {
    again = false;
    for (size_t i = 0; i < rects.size() && !again; ++i)
      for (size_t j = i + 1; j < rects.size(); ++j) {
        const GpuRect u = rects[i].united(rects[j]);
        if (u.area() <= rects[i].area() + rects[j].area()) {
          rects[i] = u;
          rects.erase(rects.begin() + int(j));
          ++merged; again = true; break;
        }
      }
  }
  if (merged_out) *merged_out = merged;
  return rects;
}
inline constexpr bool gpu_rt53_all_window_ok(
    uint64_t fill, uint64_t atest_seen, uint64_t atest_refused,
    uint64_t atlas_rehash, uint64_t seed_full,
    uint64_t refresh_merged, uint64_t refresh_deferred,
    uint64_t interp, uint64_t order_cross,
    uint64_t order_flush) {
  return fill > 0 && atest_refused == atest_seen &&
         atlas_rehash > 0 && seed_full > 0 && interp > 0 &&
         order_flush >= order_cross &&
         (refresh_merged > 0 || refresh_deferred == 0);
}
// rt28b (bloqueio GPT rt28, defeito provado por leitura):
// o caminho skip_reason != None do refresh HUD executava
// held_redraw.clear() SEM recolocar hud_deferred -- refresh
// recusado descartava a atualizacao adiada e a parte velha
// ficava no held (pisca residual). Regra: o acumulador so e
// consumido apos aplicacao efetiva confirmada (refresh
// aplicado ou snapshot novo aceito). Skip/falha/fallback
// RETEM tudo e recolocam o adiado explicitamente (origem
// valid-diff nao depende de recomputar). Descarte legitimo
// (epoch mismatch, sink morto) so via outcome nomeado, com
// a contagem devolvida p/ o contador do chamador -- nunca
// perda silenciosa. Unico ponto de clear do acumulador HUD.
enum class GpuHudRefreshOutcome : int {
  Applied = 0,         // refresh copiado e fence confirmada
  Skipped = 1,         // skip_reason != None: retem tudo
  Failed = 2,          // flush/fence/snapshot falhou: retem
  Fallback = 3,        // present caiu p/ fallback: retem
  EpochMismatch = 4,   // epoch reciclado/errado: descarte nomeado
  SnapshotApplied = 5, // snapshot novo aceito: consumido
  SinkDead = 6         // kill/account_lost: descarte nomeado
};
struct GpuHudAccumSettle {
  uint64_t retained = 0;   // rects que seguem pendentes
  uint64_t restored = 0;   // adiados recolocados no acumulador
  uint64_t consumed = 0;   // consumidos por aplicacao confirmada
  uint64_t discarded = 0;  // descarte legitimo nomeado
};
inline GpuHudAccumSettle gpu_hud_accum_settle(
    GpuHudRedrawAccum& acc, GpuHudRefreshOutcome outcome,
    const std::vector<GpuRect>& deferred) {
  GpuHudAccumSettle out;
  switch (outcome) {
    case GpuHudRefreshOutcome::Applied:
      out.consumed = acc.rects.size();
      acc.clear();
      for (const GpuRect& r : deferred) acc.add(r);
      out.restored = deferred.size();
      out.retained = acc.rects.size();
      break;
    case GpuHudRefreshOutcome::Skipped:
    case GpuHudRefreshOutcome::Failed:
    case GpuHudRefreshOutcome::Fallback:
      for (const GpuRect& r : deferred) acc.add(r);
      out.restored = deferred.size();
      out.retained = acc.rects.size();
      break;
    case GpuHudRefreshOutcome::SnapshotApplied:
      out.consumed = acc.rects.size();
      acc.clear();
      break;
    case GpuHudRefreshOutcome::EpochMismatch:
    case GpuHudRefreshOutcome::SinkDead:
      out.discarded = acc.rects.size();
      acc.clear();
      break;
  }
  return out;
}
// rt29 decode sob demanda (log dg6p: tex_dec 1100-1500/
// janela tardia x tex_up 42-156, tex_hit colapsa, gsw99%,
// gsQueue 8/8, pacing 156-176ms, draw26/complete4): o
// add_plan decodificava ANTES de olhar o atlas; textura
// residente e ja subida nao precisa de pixel nenhum (o
// flush so le o cache p/ slot nao-subido), mas o miss do
// cache de decode (cap128/4Mpx, inundado de variantes)
// pagava decode CPU e ainda expulsava o WS do cache.
// Decisao pura: pixel so p/ slot ausente (vai alocar/subir)
// ou residente nao-subido. Residente subido = bind direto.
inline constexpr bool gpu_tex_decode_needed(bool slot_present,
                                            bool slot_uploaded) {
  return !slot_present || !slot_uploaded;
}
// rt28 epochmis (390v: epochmis=2 CUMULATIVO, 1 evento na
// transicao p/ combate e outro, depois estavel): motivo
// nomeado distingue epoch reciclado (last_draw_seq zera no
// begin_epoch do slot reusado, mesma chave -- refresh
// pulado e contencao correta, benigno provado) de chave
// errada/invalido (mismatch real). Chamador limpa o
// tracking no mismatch: conta 1x por reciclagem, nunca
// reconta por present, nunca copia de epoch errado.
enum class GpuHeldEpochMismatch : int {
  None = 0, InvalidEpoch = 1, KeyMismatch = 2,
  SeqRegressed = 3
};
inline constexpr GpuHeldEpochMismatch
gpu_held_epoch_mismatch_reason(bool epoch_in_range,
                               bool key_valid, bool key_match,
                               bool seq_ok) {
  if (!epoch_in_range || !key_valid)
    return GpuHeldEpochMismatch::InvalidEpoch;
  if (!key_match) return GpuHeldEpochMismatch::KeyMismatch;
  if (!seq_ok) return GpuHeldEpochMismatch::SeqRegressed;
  return GpuHeldEpochMismatch::None;
}
// rt28 stale (390v: stale 1-13/janela de combate, draw>
// complete em rajada): held expirava no teto 3 presents e
// o desenho parcial ia pra tela (stale_live). Teto 6 = 2
// frames do guest: cena completa estavel com HUD
// refrescado (fatia rt28) em vez de parcial piscando;
// idade segue contada (rt24_held_age), nunca renovada sem
// snapshot novo. Motivo do stale nomeado p/ o gate.
enum class GpuHeldStaleReason : int {
  None = 0, NoSnapshot = 1, KeyMismatch = 2, Expired = 3
};
inline constexpr GpuHeldStaleReason gpu_held_stale_reason(
    bool valid, bool key_match, uint64_t present,
    uint64_t snap_present, uint64_t max_age) {
  if (!valid) return GpuHeldStaleReason::NoSnapshot;
  if (!key_match) return GpuHeldStaleReason::KeyMismatch;
  if (present < snap_present ||
      present - snap_present > max_age)
    return GpuHeldStaleReason::Expired;
  return GpuHeldStaleReason::None;
}
// rt28 clip worth (390v x w1g6 mesmo clock: rb/ktri caiu
// ~20% e merge_ms caiu, mas mat/janela 3,1x e seed_kb/ktri
// subiu ~11% -- parcial com economia pequena paga custo
// fixo flush/fence/subtract-outro/reseed e o resto volta
// no proximo parcial). Clip so com economia >= metade do
// dirty E >=16Kpx; senao merge full limpa o dirty de uma
// vez. Contadores clip/full/px no log provam a razao.
inline constexpr bool gpu_mat_clip_worth(int64_t clip_px,
                                         int64_t total_px) {
  return clip_px > 0 && total_px > clip_px &&
         (total_px - clip_px) >= clip_px &&
         (total_px - clip_px) >= 16384;
}
// rt28 morte instantanea (390v: crash no combate sem
// stall/excecao/[crash], heartbeat presente): excecao no
// worker nomeada por tipo; bad_alloc repetido declara
// stream morto (estado pos-OOM nao e confiavel), excecao
// isolada segue contada (v17.1). Quarentena com teto:
// pos-morte buffer nunca reusa, despejar o mais velho
// contado nao mascara nada e limita OOM pos-morte.
enum class GpuExceptionKind : int {
  Other = 0, BadAlloc = 1, LengthError = 2
};
inline constexpr bool gpu_exception_declare_dead(
    GpuExceptionKind kind, uint64_t count_same_kind) {
  return kind != GpuExceptionKind::Other &&
         count_same_kind > 8;
}
inline constexpr size_t kGpuQuarantineCapChunks = 64;
inline constexpr bool gpu_quarantine_drop_oldest(
    size_t quarantined_chunks) {
  return quarantined_chunks >= kGpuQuarantineCapChunks;
}
// rt28 tela do Joao (rt27b: cenario preto que volta com
// snapblack_win=0): preto PARCIAL nao passa no nz global
// (HUD/ceu nz escondem regiao preta; amostra stride64).
// Celula 4x4: rejeita se celula colapsa (<1/16 nz) tendo
// conteudo (>1/2 nz) no held anterior. Fade/letterbox
// legitimo: sem conteudo anterior na celula, aceita;
// com conteudo, segura no maximo ate o teto de idade.
inline constexpr bool gpu_snapshot_cell_black_reject(
    uint64_t nz, uint64_t sampled, uint64_t prev_nz,
    uint64_t prev_sampled) {
  if (sampled == 0 || prev_sampled == 0) return false;
  return nz * 16 < sampled && prev_nz * 2 > prev_sampled;
}
// rt32 pisca (log 0en4 rt31, tela do Joao: areas piscando;
// snapblack 1@930, 1@1350, 1@1380, 5@1410 com stale exp
// 2@1380 e 9@1410): a rejeicao anti-preto protegia o held
// mas o present snapblack exibia o RT vivo preto/parcial
// (deko3d_sink devolvia rt_color) = flash preto provado por
// codigo+log, e o snapshot nao renovado expirava o held
// (idade>6) p/ stale exp/Live parcial nos presents de
// desenho seguintes. UNICA mudanca rt32: present snapblack
// mostra o HELD (mesma chave fbp/fbw/psm/w/h) em vez do RT
// preto, teto de 6 snapblack seguidos desde o ultimo
// snapshot aceito (fade/cena preta legitima aparece depois
// do teto; idade do held NAO renova, gate de desenho segue
// kMaxAgePresents=6; HUD intocado, fallback preservado).
// Chave divergente/sem held/teto estourado = Live contado
// (rt32snap=held/live no log), nunca held de outra cena.
inline constexpr int kGpuSnapblackHeldMaxStreak = 6;
inline constexpr bool gpu_snapblack_show_held(
    bool held_valid, bool key_match, int streak) {
  return held_valid && key_match && streak >= 0 &&
         streak < kGpuSnapblackHeldMaxStreak;
}
// rt36 pisca (Joao: rt33 GPU off sumiu, rt34 GPU shelf
// voltou, rt35 GPU desenha direct off melhorou menor
// quantidade): interacao apresentacao direct x desenho/
// materialize. SnapshotLive copiava o frame completo p/
// held mas exibia o RT VIVO (seed/parcial/preto possivel);
// held exibido so no desenho/snapblack = alternancia
// live/held. Correcao isolada: snapshot aceito exibe a
// imagem HELD copiada (fence ja confirmada), nunca o RT
// vivo nesse present. GPU+direct mantidos, HUD/atlas
// intocados. Sem held valido/mesma chave = Live contado.
inline constexpr bool gpu_snapshot_show_held(
    bool snapshot_accepted, bool held_valid, bool key_match) {
  return snapshot_accepted && held_valid && key_match;
}
// rt37 pisca residual (Joao: rt33 GPU off sumiu, rt35 direct
// off melhorou menor quantidade com suspect/guard 8-12/janela
// no scanout CPU, rt36 held-view GPU+direct pisca VOLTOU gate
// OK): desenho/materialize sob suspeita. Experimento isolado:
// materialize_all(keep_epoch) ANTES de todo direct nao-Held
// (Live/SnapshotLive), sincronizando RT->VRAM autoridade e
// seed dos gaps da VRAM ja mergeada; Held intocado (sem tocar
// epoch vivo/HUD/atlas). GPU+direct mantidos. Leitura: pisca
// sumir/menor = divergencia RT x VRAM/materialize participava;
// igual = desenho/materialize absolvido, foco volta selecao/
// blit/held. Pacing pior esperado (readback/merge), nao e fps.
// rt69 Frente A autoridade unica: materialize antes do direct
// ELIMINADO. Era readback+merge por present p/ sincronizar
// RT->VRAM (autoridade dupla); present le o RT residente, VRAM
// CPU e sombra. Quem precisa da VRAM pede Materialize explicito
// (teto contado rt69_full_mat_*), nunca o present.
inline constexpr bool gpu_rt37_materialize_before_direct(
    GpuDirectPresentMode) {
  return false;
}
// rt38 pisca (mortos guillotine rt34, held-view rt36,
// materialize rt37 pisca voltou gate OK; rt33 GPU off sumiu,
// rt35 direct off melhorou menor): restante selecao/blit/
// alternancia de fontes. Combate rt37 alterna Held/Snapshot
// ~19/11 por janela e o blit direct lia a imagem SEM barrier
// no mesmo cmdbuf (artifactBarrierBeforeBlit so com flag
// opt-in gs_present_barrier, nunca ligada nos testes).
// Experimento isolado: barrier full incondicional antes do
// blit direct (GPU+direct ON, HUD/atlas intocados) +
// contadores de transicao fonte/chave por present.
// Leitura: sumir/menor = cache/blit participava; igual =
// barrier absolvido, foco volta selecao de fonte/epoch.
inline constexpr bool gpu_rt38_blit_barrier() { return true; }
// rt39: fonte unica SnapshotLive (ver backend). Barrier
// rt38: log so a cada 900 e direct cum=679 no log Joao --
// gate falhou por limiar, execucao nao provada nem negada;
// rt39 loga 1a e cada 300 p/ provar.
inline constexpr GpuDirectPresentMode
gpu_rt39_single_source_mode(GpuDirectPresentMode) {
  return GpuDirectPresentMode::SnapshotLive;
}
// rt42 (ideia Freekstyle, GPL so ideia): captura a meio
// desenho = snapshot parcial/preto (log rt41 combate:
// draw30/complete0, snapblack_win30). Snapshot SO na fase
// completa (swap do guest: DISPFB ja aponta o frame pronto);
// em desenho mostra o held do ultimo completo (gate decide
// Held/Live por validade/idade, sem capturar parcial).
inline constexpr GpuDirectPresentMode gpu_rt42_capture_mode(
    bool drawing_phase, GpuDirectPresentMode gate_mode) {
  if (!drawing_phase) return GpuDirectPresentMode::SnapshotLive;
  return gate_mode == GpuDirectPresentMode::SnapshotLive
             ? GpuDirectPresentMode::Held
             : gate_mode;
}
// rt43 (log rt42d Joao): DISPFB nunca transiciona no combate
// (disp0 log inteiro, disp=140/10 copia, frame=0/0) e no menu
// do combate a fase completa nunca vem (draw30/complete0,
// snapc/newc=0, agemax625): held expira e o Live parcial vai
// pra tela 30/30. O swap do guest nao e transicao de DISPFB;
// o sinal de frame pronto disponivel e vsync do guest com
// DISPFB estavel e NENHUM GIF novo desde o snapshot (guest
// parou de desenhar = frame completo parado). Nesse caso
// recaptura SnapshotLive (renova held) em vez de Live
// expirado. Com GIF novo (combate desenhando) nada muda:
// rt42 segue, captura so fase completa, nunca parcial.
inline constexpr bool gpu_rt43_recapture_ok(
    bool drawing_phase, GpuDirectPresentMode gate_mode,
    bool held_valid_same_key, bool content_same_since_snap,
    bool vsync_advanced_since_snap, bool disp_same_since_snap) {
  return drawing_phase &&
         gate_mode == GpuDirectPresentMode::Live &&
         held_valid_same_key && content_same_since_snap &&
         vsync_advanced_since_snap && disp_same_since_snap;
}
// rt43d (GPT): tentativa de recaptura NAO e recaptura.
// recap_ok so depois do present confirmado (cb_ok) com
// snap_state27==1 (copia aceita; preto=2/invalido=0 recusam,
// falha de materializacao cai em prepare/snap recusado) e
// note_snapshot renovando o held. Gate exige recap_ok na
// janela congelada e mat_fail=0 a parte.
// rt43d (GPT): gatilho de menu sem desenho do guest. Nao
// espera o held expirar (Live parcial na tela): em desenho
// com gate Held idade>=4 ou Live, held mesma chave, NENHUM
// GIF novo desde o snapshot (guest parou de desenhar),
// vsync guest avancou e DISPFB estavel, recaptura e renova
// o held antes do teto de 6. Com GIF novo nada muda.
inline constexpr bool gpu_rt43d_menu_recapture_ok(
    bool drawing_phase, GpuDirectPresentMode gate_mode,
    bool held_valid_same_key, bool content_same_since_snap,
    bool vsync_advanced_since_snap, bool disp_same_since_snap,
    uint64_t held_age_presents) {
  return drawing_phase &&
         (gate_mode == GpuDirectPresentMode::Live ||
          (gate_mode == GpuDirectPresentMode::Held &&
           held_age_presents >= 4)) &&
         held_valid_same_key && content_same_since_snap &&
         vsync_advanced_since_snap && disp_same_since_snap;
}
// rt43e (GPT): menu sem desenho nos DOIS estados.
// drawing=false: fase completa, snapshot normal seguro
// (nao e recaptura, nao libera parcial).
// drawing=true: so recaptura com TODAS protecoes: held
// valido mesma chave, nenhum GIF novo, vsync avancou,
// DISPFB inalterado, Held idade>=4 ou Live. Qualquer
// protecao falha = sem captura, parcial nunca liberado.
inline constexpr bool gpu_rt43e_menu_capture_ok(
    bool drawing_phase, GpuDirectPresentMode gate_mode,
    bool held_valid_same_key, bool content_same_since_snap,
    bool vsync_advanced_since_snap, bool disp_same_since_snap,
    uint64_t held_age_presents) {
  if (!drawing_phase) return true;
  return gpu_rt43d_menu_recapture_ok(
      drawing_phase, gate_mode, held_valid_same_key,
      content_same_since_snap, vsync_advanced_since_snap,
      disp_same_since_snap, held_age_presents);
}
// rt44 (GPT): chamador completo, sem drawing_phase &&
// externo escondendo o estado false. A decisao pura devolve
// modo + tipo de captura; backend so aplica/conta.
// false: NormalSnapshot (snapshot normal fase completa).
// true: Recapture SO com todas protecoes; protecao falha =
// None com modo Held/Live do gate, parcial nunca liberado.
enum class GpuRt43fCaptureKind { None, NormalSnapshot, Recapture };
struct GpuRt43fCallerDecision {
  GpuDirectPresentMode mode;
  GpuRt43fCaptureKind kind;
  bool live_expired;
};
inline constexpr GpuRt43fCallerDecision gpu_rt44_caller_decide(
    bool drawing_phase, GpuDirectPresentMode gate_mode,
    bool held_valid_same_key, bool content_same_since_snap,
    bool vsync_advanced_since_snap, bool disp_same_since_snap,
    uint64_t held_age_presents) {
  if (!drawing_phase)
    return {GpuDirectPresentMode::SnapshotLive,
            GpuRt43fCaptureKind::NormalSnapshot, false};
  if (gpu_rt43e_menu_capture_ok(
          drawing_phase, gate_mode, held_valid_same_key,
          content_same_since_snap, vsync_advanced_since_snap,
          disp_same_since_snap, held_age_presents))
    return {GpuDirectPresentMode::SnapshotLive,
            GpuRt43fCaptureKind::Recapture, false};
  const GpuDirectPresentMode mode =
      gpu_rt42_capture_mode(drawing_phase, gate_mode);
  return {mode, GpuRt43fCaptureKind::None,
          mode == GpuDirectPresentMode::Live};
}
// false_ok/true_ok SO com captura aceita: present confirmado
// (cb_ok) + copia aceita snap_state27==1 (preto=2/invalido=0
// e cb falho recusam nos dois estados; None nunca conta).
struct GpuRt43fAccepted { bool false_ok; bool true_ok; };
inline constexpr GpuRt43fAccepted gpu_rt44_capture_accepted(
    GpuRt43fCaptureKind kind, bool present_cb_ok, int snap_state27) {
  const bool accepted = present_cb_ok && snap_state27 == 1;
  return {accepted &&
              kind == GpuRt43fCaptureKind::NormalSnapshot,
          accepted && kind == GpuRt43fCaptureKind::Recapture};
}
// rt56d present parcial: em desenho, Live = RT incompleto,
// nunca exibir. Com held mesma chave gate devolve Held sem
// expiracao; sem held/chave errada bloqueia direct e cai no
// fallback materialize+scanout CPU (autoridade VRAM).
inline constexpr bool gpu_rt56d_block_partial(
    bool drawing_phase, GpuDirectPresentMode mode) {
  return drawing_phase && mode == GpuDirectPresentMode::Live;
}
// rt56d (GPT): cpu_ok SO quando a materializacao+scanout CPU
// entregou frame valido (tamanho exato, pixels completos).
// Cache hit NAO e cpu_ok: contador separado cpu_cache.
// Frame vazio/tamanho errado = cpu_fail.
inline constexpr bool gpu_rt56d_cpu_delivery_ok(
    uint64_t out_px, uint64_t w, uint64_t h,
    uint64_t pixels_bytes) {
  return w != 0 && h != 0 && out_px == w * h &&
         pixels_bytes == w * h * 4u;
}
// rt56d (GPT): janela de prova valida = blocked>0 gerou
// tentativa CPU na MESMA janela (attempt>=blocked), toda
// tentativa resolveu na janela (attempt==ok+cache+fail),
// cpu_ok>0 materializado, fail=0, live=0. Cache NUNCA
// substitui cpu_ok: janela so cache (ok=0) reprova.
inline constexpr bool gpu_rt56d_cpu_window_ok(
    uint64_t blocked, uint64_t attempt, uint64_t ok,
    uint64_t cache, uint64_t fail, uint64_t live) {
  return live == 0 && fail == 0 && attempt >= blocked &&
         attempt == ok + cache + fail &&
         (blocked == 0 || (attempt > 0 && ok > 0));
}
// rt57 tudo combinada (base rt56d: pisca quase sumiu,
// missao2 trava, pacing med88). Pisca residuo numerado:
// 1) held expira 90 -> troca held GPU x fallback CPU
//    (blocked7/janela log rt56d): default 180 limitado.
// 2) grace nondirect 1: 2 fallbacks invalidavam held e o
//    seguinte caia Live bloqueado/CPU: grace 3.
// 3) snapshot/HUD pendente e refresh cap128 mantidos
//    (huddefer med0 log rt56d, nao e o residuo medido).
// Ms numerado: rb med327ms + merge med208ms/janela combate
// dominam; materialize full nao coalescia dirty rects
// (parcial ja coalescia exato): coalesce exato tambem no
// full, saved_px contado. Seed/submit/wait mantidos.
inline constexpr uint64_t gpu_rt57_coalesce_saved_px(
    uint64_t before_px, uint64_t after_px) {
  return before_px > after_px ? before_px - after_px : 0u;
}
inline constexpr bool gpu_rt57_window_ok(
    uint64_t blocked, uint64_t attempt, uint64_t ok,
    uint64_t cache, uint64_t fail, uint64_t live,
    uint64_t max_age) {
  return gpu_rt56d_cpu_window_ok(blocked, attempt, ok,
                                 cache, fail, live) &&
         max_age >= 180u && max_age <= 600u;
}
// rt63: fbp=0 e endereco LEGITIMO (testes held usam fbp0;
// guard rt63 invalidava held todo present: held desenho=0,
// pisca voltou, overlay alternava fonte). So fbw=0 invalida.
inline constexpr bool gpu_rt63_held_black_guard(uint32_t fbp,uint32_t fbw){(void)fbp;return fbw==0u;}
// rt63 tudo combinada (base rt57: menu pause estavel nos
// videos, quit travou de novo, missao2 nao confirmado,
// gate rt57 falhou janela menu sem desenho 930-990).
// Pisca: held180/grace3 rt60 intocados (240/4 bloqueados).
// Janela elegivel p/ protecoes de desenho: submits/tris>0;
// menu/loading sem desenho nao reprova (blend replay segue
// exigido em qualquer janela com refused>0).
inline constexpr bool gpu_rt63_window_ok(
    uint64_t blocked, uint64_t attempt, uint64_t ok,
    uint64_t cache, uint64_t fail, uint64_t live,
    uint64_t max_age) {
  return gpu_rt56d_cpu_window_ok(blocked, attempt, ok,
                                 cache, fail, live) &&
         max_age == 180u;  // rt63 prova held180, 240 reprova
}
// rt63 overlay estavel: chave quantizada em fps inteiro
// (decimos mudavam a cada present -> re-upload/pisca do
// contador; texto V/N inteiro igual CPU e direct).
inline constexpr uint32_t gpu_rt63_overlay_key(
    uint32_t vsync_rate10, uint32_t new_rate10) {
  return ((vsync_rate10 / 10u) << 16) |
         ((new_rate10 / 10u) & 0xFFFFu);
}
// rt68 contador honesto (Joao tela combate 10-15, rt65
// presented 45-47 inflava held repetido): overlay = FPS
// UNICO, primeiro present bem-sucedido de composicao
// completa com conteudo ainda nao contado. Presented segue
// logado p/ provar fator repeticao. Repetido fecha janela
// (unique decai p/ 0 em menu parado apresentando held).
struct GpuPresentedFpsMeter {
  static constexpr uint64_t kWindowUs = 500000u;
  uint64_t window_start_us = 0;
  uint64_t total = 0;
  uint64_t unique_total = 0;
  uint32_t frames = 0;
  uint32_t unique_frames = 0;
  uint32_t fps = 0;
  uint32_t unique_fps = 0;
  bool started = false;
  // rt76c census unique por janela (vcs/celosia ideia: clock
  // junto do fps, pior intervalo; CTTR census): so quadro
  // novo conta, repeat nomeado a parte, sem interpolacao.
  uint32_t win_presented = 0, win_unique = 0, win_repeat = 0;
  uint64_t last_unique_us = 0, win_max_unique_gap_us = 0;
  uint64_t win_unique_gap_sum_us = 0;
  uint32_t win_unique_gaps = 0;
  // Snapshot da janela fechada (log le depois do retorno).
  uint64_t snap_max_unique_gap_us = 0, snap_mean_unique_gap_us = 0;
  constexpr bool note_present(uint64_t now_us, bool new_frame) {
    ++total;
    if (new_frame) {
      ++unique_total;
      if (last_unique_us != 0 && now_us > last_unique_us) {
        const uint64_t gap = now_us - last_unique_us;
        if (gap > win_max_unique_gap_us)
          win_max_unique_gap_us = gap;
        win_unique_gap_sum_us += gap;
        ++win_unique_gaps;
      }
      last_unique_us = now_us;
    }
    if (!started) {
      started = true;
      window_start_us = now_us;
      frames = 1;
      unique_frames = new_frame ? 1u : 0u;
      return false;
    }
    ++frames;
    if (new_frame) ++unique_frames;
    const uint64_t elapsed = now_us >= window_start_us
        ? now_us - window_start_us : 0u;
    if (elapsed < kWindowUs) return false;
    fps = static_cast<uint32_t>(
        (static_cast<uint64_t>(frames) * 1000000u + elapsed / 2u) /
        elapsed);
    unique_fps = static_cast<uint32_t>(
        (static_cast<uint64_t>(unique_frames) * 1000000u +
         elapsed / 2u) / elapsed);
    snap_max_unique_gap_us = win_max_unique_gap_us;
    snap_mean_unique_gap_us = win_unique_gaps
        ? win_unique_gap_sum_us / win_unique_gaps : 0;
    win_presented = frames;
    win_unique = unique_frames;
    win_repeat = frames >= unique_frames
        ? frames - unique_frames : 0;
    window_start_us = now_us;
    frames = 0;
    unique_frames = 0;
    win_max_unique_gap_us = 0;
    win_unique_gap_sum_us = 0;
    win_unique_gaps = 0;
    return true;
  }
};
// Candidato quadro novo direct: so snapshot normal aceito em
// fase completa com conteudo mudado. Held/recaptura/preto/
// invalido/live parcial nunca contam. Commit so apos cb_ok
// (backend grava last_counted; cb falho pode contar no CPU).
inline constexpr bool gpu_rt68_unique_direct_candidate(
    bool drawing_phase, GpuDirectPresentMode mode,
    GpuRt43fCaptureKind kind, int snap_state27,
    bool content_changed) {
  return !drawing_phase &&
         mode == GpuDirectPresentMode::SnapshotLive &&
         kind == GpuRt43fCaptureKind::NormalSnapshot &&
         snap_state27 == 1 && content_changed;
}
// Software: scanout fresco (nao held guard/cache), nao
// suspeito, conteudo mudado desde ultimo contado.
inline constexpr bool gpu_rt68_unique_software_candidate(
    bool fresh_scanout, bool frame_suspect,
    bool content_changed) {
  return fresh_scanout && !frame_suspect && content_changed;
}
inline constexpr uint32_t gpu_rt68_overlay_key(uint32_t fps) {
  return fps + 1u;  // 0 FPS tambem sobe textura; 0 = sem overlay
}
inline constexpr bool gpu_rt63_draw_window_eligible(
    uint64_t submits, uint64_t tris) {
  return submits > 0u || tris > 0u;
}
// rt63 ms: rb_ms exclui merge (antes rb incluia merge,
// conta dupla no log: rb med269 ja continha merge med181).
inline constexpr uint64_t gpu_rt63_rb_excl_merge_us(
    uint64_t total_us, uint64_t merge_us) {
  return total_us > merge_us ? total_us - merge_us : 0u;
}
inline constexpr bool gpu_rt43d_recap_ok(
    bool recap_attempt, bool present_cb_ok, int snap_state27) {
  return recap_attempt && present_cb_ok && snap_state27 == 1;
}
inline constexpr int gpu_rt38_source_transition(
    int prev_mode, int cur_mode) {
  if (prev_mode < 0 || prev_mode == cur_mode) return 0;
  return prev_mode * 3 + cur_mode + 1;  // 1..9 nomeado no log
}
// Bounds de copy GPU (auditoria rt25): rect fora da imagem ou
// dims divergentes = kill contado/fallback, nunca copy fora
// do slot/atlas (GPU fault sem nome no log).
inline constexpr bool gpu_copy_rect_ok(int x, int y, int w, int h,
                                       int img_w, int img_h) {
  return x >= 0 && y >= 0 && w > 0 && h > 0 &&
         img_w > 0 && img_h > 0 && x <= img_w - w &&
         y <= img_h - h;
}

// rt21c instrumentacao (GPT): reupload = mesma chave subindo
// de novo SEM invalidacao de conteudo no meio -- prova churn
// do atlas (evict/reset matou quente), nao troca de cena.
// clear() na invalidacao (tex_cache_clear): re-subida depois
// dela e conteudo novo, nao churn. Teto de chaves: estourar
// limpa e conta (subconta declarada, nunca cresce sem fim).
struct GpuTexUploadTracker {
  static constexpr size_t kCap = 8192;
  std::vector<uint64_t> keys;  // ordenado p/ busca binaria
  // rt22: contagem/px por chave (paralelos a keys) p/ top
  // texturas quentes da janela sem spam por upload.
  std::vector<uint32_t> counts;
  std::vector<uint64_t> pxs;
  uint64_t uploads = 0, reuploads = 0, reupload_px = 0;
  uint64_t resets = 0;
  // true se foi reupload.
  bool note_upload(uint64_t key, uint64_t px) {
    ++uploads;
    const auto it = std::lower_bound(keys.begin(), keys.end(), key);
    if (it != keys.end() && *it == key) {
      const size_t i = size_t(it - keys.begin());
      ++counts[i]; pxs[i] += px;
      ++reuploads;
      reupload_px += px;
      return true;
    }
    if (keys.size() >= kCap) {
      keys.clear(); counts.clear(); pxs.clear(); ++resets;
    }
    const size_t i = size_t(
        std::lower_bound(keys.begin(), keys.end(), key) -
        keys.begin());
    keys.insert(keys.begin() + int(i), key);
    counts.insert(counts.begin() + int(i), 1u);
    pxs.insert(pxs.begin() + int(i), px);
    return false;
  }
  void clear() { keys.clear(); counts.clear(); pxs.clear(); }
  struct Hot { uint64_t key = 0; uint32_t count = 0;
               uint64_t px = 0; };
  // Top-N por uploads (desempate px). O(n) por janela de log.
  int top_hot(Hot* out, int n) const {
    int got = 0;
    for (size_t i = 0; i < keys.size(); ++i) {
      Hot h{keys[i], counts[i], pxs[i]};
      int pos = got;
      while (pos > 0 && (out[pos - 1].count < h.count ||
             (out[pos - 1].count == h.count &&
              out[pos - 1].px < h.px))) {
        if (pos < n) out[pos] = out[pos - 1];
        --pos;
      }
      if (pos < n) {
        out[pos] = h;
        if (got < n) ++got;
      }
    }
    return got;
  }
};

// --- rt22 log completo (Joao: mostrar TUDO, sem spam) -------
// Helpers puros da janela agregada (30 presents): percentuais
// inteiros, fragmentacao do atlas, proxy de ocupacao GPU e
// anel dos ultimos erros. % GPU real nao e acessivel via
// deko3d/libnx: o proxy e fence-busy estimado / janela de
// parede, capado em 100, declarado como proxy no log.
inline uint64_t gpu_pct_of(uint64_t part, uint64_t total) {
  if (total == 0) return 0;
  const uint64_t pct = part * 100u / total;
  return pct > 100u ? 100u : pct;
}
inline uint64_t gpu_atlas_frag_pct(uint64_t free_px,
                                   uint64_t largest_free_px) {
  if (free_px == 0) return 0;
  if (largest_free_px >= free_px) return 0;
  return 100u - largest_free_px * 100u / free_px;
}
// Working set estimado da janela: residente agora + o que
// precisou re-subir na janela (churn prova WS > atlas).
inline uint64_t gpu_working_set_px(uint64_t live_px,
                                   uint64_t reupload_px_window) {
  return live_px + reupload_px_window;
}
struct GpuErrorRing {
  static constexpr int kCap = 8;
  struct Entry { uint32_t code = 0; uint64_t count = 0;
                 uint64_t last_seq = 0; };
  Entry entries[kCap]{};
  int n = 0;
  uint64_t seq = 0;
  void note(uint32_t code) {
    ++seq;
    for (int i = 0; i < n; ++i)
      if (entries[i].code == code) {
        ++entries[i].count;
        entries[i].last_seq = seq;
        return;
      }
    if (n < kCap) {
      entries[n++] = Entry{code, 1, seq};
      return;
    }
    int oldest = 0;
    for (int i = 1; i < kCap; ++i)
      if (entries[i].last_seq < entries[oldest].last_seq)
        oldest = i;
    entries[oldest] = Entry{code, 1, seq};
  }
};

// Furo 3 VALID STALE CROSS-EPOCH: draw GPU no epoch ativo nao
// subtraia o valid do OUTRO epoch nem materializava o dirty
// dele cruzando o dst (so escrita CPU/xfer subtrai os dois, e
// o guard A-B-A so olhava dirty x dirty com os dois sujos).
// Outro limpo-mas-valido sobre paginas que o ativo escreve:
// valid vira stale e o seed seguinte pula a reposicao (pixel
// pre-escrita volta). Outro dirty cruzando o dst: seed/blend
// le VRAM velha e o merge dele pode reverter gap do ativo.
// Gate conservador contado no sink: dirty cruzado materializa
// o outro ANTES do draw; valid cruzado subtrai as paginas do
// dst do valid do outro (resto da residencia sobrevive).
enum class GpuCrossEpochAction : int {
  None = 0,
  SubtractValid = 1,
  MaterializeThenSubtract = 2,
};
inline GpuCrossEpochAction gpu_cross_epoch_action(
    bool other_dirty_cross, bool other_valid_cross) {
  if (other_dirty_cross)
    return GpuCrossEpochAction::MaterializeThenSubtract;
  if (other_valid_cross)
    return GpuCrossEpochAction::SubtractValid;
  return GpuCrossEpochAction::None;
}

// --- rt21b epoch (auditorias restantes) ----------------------
// (a) Materialize escreve VRAM: valid do OUTRO epoch sobre as
// paginas mergeadas vira stale igual a escrita CPU/xfer --
// subtrai (dirty do outro sobrevive; ordem de merge e do
// materialize_partial_ordered/materialize_all).
inline bool gpu_materialize_subtract_other(int epochs,
                                           bool other_key_valid,
                                           size_t written_pages) {
  return epochs > 1 && other_key_valid && written_pages > 0;
}
// Paginas a subtrair: valid do outro MENOS o dirty dele --
// valid n dirty e conteudo RT mais novo que o merge (seed
// pulando esta certo); subtrair ali faria o proximo seed
// copiar VRAM sobre dirty nao-mergeado e perder o desenho.
inline std::vector<uint32_t> gpu_materialize_subtract_pages(
    const std::vector<uint32_t>& written,
    const std::vector<uint32_t>& other_dirty_pages) {
  std::vector<uint32_t> out;
  for (uint32_t pg : written) {
    bool dirty = false;
    for (uint32_t d : other_dirty_pages)
      dirty = dirty || d == pg;
    if (!dirty) out.push_back(pg);
  }
  return out;
}
// (b) Seed so dispensa com cobertura EXATA do RUN: full-cover
// e do plano inteiro; run parcial (seg-state cortou o quad)
// tem gap dentro do bbox e merge devolveria lixo do RT sem
// seed. Sprite quad cobre o proprio bbox em qualquer run;
// run colapsado p/ regiao envolvente nunca dispensa.
inline bool gpu_run_seed_exempt(bool full_cover_plan,
                                bool sprite_quads,
                                bool run_is_whole_plan,
                                bool run_collapsed) {
  return !run_collapsed &&
         ((full_cover_plan && run_is_whole_plan) ||
          sprite_quads);
}
// (c) Batch que nao adicionou segmento (runs fora do scissor)
// nao suja seq/dirty nem conta como aceito: dirty fantasma
// forcava materialize/direct-fresh sem escrita nenhuma.
inline bool gpu_batch_marks_dirty(size_t segs_added) {
  return segs_added > 0;
}

// rt15: quantizacao Z24 do merge sem lround por pixel
// (merge_us=80% do mat_us no dn1d). f clampado [0,1]:
// uint32(f*2^24+0.5) == lround(f*2^24) p/ f>=0 (round half
// up; lround e half away from zero, igual p/ nao-negativo),
// teto 0xFFFFFF (f=1 nao vira Z=0, licao rt11b).
inline uint32_t gpu_z24_quantize(float f) {
  const float c = f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
  // double: em float, +0.5 some acima de 2^23 (spacing 1).
  const uint32_t z = uint32_t(double(c) * 16777216.0 + 0.5);
  return z > 0xFFFFFFu ? 0xFFFFFFu : z;
}

// --- rt16: seed/merge CT32/CT24/Z24 por pares e bloco 8x8 -----
// col32(x,r) bit0 = x0: par horizontal (x par, x+1) = palavras
// consecutivas (col, col+1), col par. Bloco 8x8: 4 pares por
// linha nos offsets col32(0/2/4/6, r). Merge/seed pixel a pixel
// pagava ct32_word + load/store escalar por px (log 57kd merge
// 12,1ms/p, seed 6,2ms/p); aqui 1 load/store u64 por par e o
// bloco inteiro sem recalcular swizzle por pixel. Oraculo host
// bit a bit vs loop ct32_word (rects impares, wrap 511, CT24
// preserva byte alto, Z24 quantize+preserva). bp em blocos de
// 64 palavras (fbp*32), zx=0x18 p/ Z. Rect fora de [0,..) nao
// chega (sink clipa); w/h <=0 = no-op.
namespace gpu_ct32_detail {
inline uint64_t load64(const uint32_t* m, uint32_t word) {
  uint64_t v;
  std::memcpy(&v, m + word, 8);
  return v;
}
inline void store64(uint32_t* m, uint32_t word, uint64_t v) {
  std::memcpy(m + word, &v, 8);
}
// MODE: 0 cru, 1 CT24 seed (mascara|0x80 no alfa), 2 alfa FF
// (direct), 3 preserva byte alto do destino (merge CT24/Z24,
// src ja mascarado pelo chamador no par).
template <int MODE>
inline uint64_t xform_pair(uint64_t src, uint64_t dst) {
  if (MODE == 0) return src;
  if (MODE == 1)
    return (src & 0x00FFFFFF00FFFFFFull) | 0x8000000080000000ull;
  if (MODE == 2) return src | 0xFF000000FF000000ull;
  return (dst & 0xFF000000FF000000ull) |
         (src & 0x00FFFFFF00FFFFFFull);
}
template <int MODE>
inline uint32_t xform_one(uint32_t src, uint32_t dst) {
  if (MODE == 0) return src;
  if (MODE == 1) return (src & 0xFFFFFFu) | 0x80000000u;
  if (MODE == 2) return src | 0xFF000000u;
  return (dst & 0xFF000000u) | (src & 0xFFFFFFu);
}
// Copia rect linear <-> VRAM swizzle. TO_VRAM: src linear ->
// vram; senao vram -> dst linear. Stride linear = largura rect.
template <int MODE, bool TO_VRAM>
inline void copy_rect(uint32_t* vram, uint32_t* lin, uint32_t bp,
                      uint32_t bw, GpuRect r, uint32_t zx) {
  const int w = r.x1 - r.x0;
  if (w <= 0 || r.y1 <= r.y0) return;
  for (int y = r.y0; y < r.y1; ++y) {
    uint32_t* row = lin + size_t(y - r.y0) * size_t(w);
    int x = r.x0;
    auto one = [&](int xx) {
      const uint32_t word =
          sw::ct32_word(bp, bw, uint32_t(xx), uint32_t(y), zx);
      if (TO_VRAM)
        vram[word] = xform_one<MODE>(row[xx - r.x0], vram[word]);
      else
        row[xx - r.x0] = xform_one<MODE>(vram[word], 0);
    };
    auto pair_at = [&](int xx, uint32_t word) {
      uint64_t lin64;
      std::memcpy(&lin64, row + (xx - r.x0), 8);
      if (TO_VRAM) {
        store64(vram, word,
                xform_pair<MODE>(lin64, load64(vram, word)));
      } else {
        const uint64_t v = xform_pair<MODE>(load64(vram, word), 0);
        std::memcpy(row + (xx - r.x0), &v, 8);
      }
    };
    if (x & 1) { one(x); ++x; }
    while (x + 8 <= r.x1 && (x & 7) == 0) {
      // Bloco 8x8 inteiro: base 64-alinhada, 4 pares da linha.
      const uint32_t base =
          sw::ct32_word(bp, bw, uint32_t(x), uint32_t(y), zx) &
          ~63u;
      const uint32_t rr = uint32_t(y) & 7u;
      pair_at(x, base + sw::col32(0, rr));
      pair_at(x + 2, base + sw::col32(2, rr));
      pair_at(x + 4, base + sw::col32(4, rr));
      pair_at(x + 6, base + sw::col32(6, rr));
      x += 8;
    }
    while (x + 2 <= r.x1) {
      pair_at(x, sw::ct32_word(bp, bw, uint32_t(x), uint32_t(y),
                               zx));
      x += 2;
    }
    if (x < r.x1) one(x);
  }
}
}  // namespace gpu_ct32_detail
// Seed cor CT32 (cru) / CT24 (alfa 0x80) / direct (alfa FF).
inline void gpu_seed_ct32_rect(const uint32_t* vram, uint32_t bp,
                               uint32_t bw, GpuRect r,
                               uint32_t* dst) {
  gpu_ct32_detail::copy_rect<0, false>(
      const_cast<uint32_t*>(vram), dst, bp, bw, r, 0);
}
inline void gpu_seed_ct24_rect(const uint32_t* vram, uint32_t bp,
                               uint32_t bw, GpuRect r,
                               uint32_t* dst) {
  gpu_ct32_detail::copy_rect<1, false>(
      const_cast<uint32_t*>(vram), dst, bp, bw, r, 0);
}
inline void gpu_seed_ct32_alpha_ff_rect(const uint32_t* vram,
                                        uint32_t bp, uint32_t bw,
                                        GpuRect r, uint32_t* dst) {
  gpu_ct32_detail::copy_rect<2, false>(
      const_cast<uint32_t*>(vram), dst, bp, bw, r, 0);
}
// Merge cor CT32 cru / CT24 preservando byte alto da VRAM.
inline void gpu_merge_ct32_rect(const uint32_t* src, uint32_t* vram,
                                uint32_t bp, uint32_t bw, GpuRect r) {
  gpu_ct32_detail::copy_rect<0, true>(
      vram, const_cast<uint32_t*>(src), bp, bw, r, 0);
}
inline void gpu_merge_ct24_rect(const uint32_t* src, uint32_t* vram,
                                uint32_t bp, uint32_t bw, GpuRect r) {
  gpu_ct32_detail::copy_rect<3, true>(
      vram, const_cast<uint32_t*>(src), bp, bw, r, 0);
}
// Seed depth Z24: float(z24)/2^24 por par (zx=0x18).
inline void gpu_seed_z24_rect(const uint32_t* vram, uint32_t bp,
                              uint32_t bw, GpuRect r, float* dst) {
  const int w = r.x1 - r.x0;
  if (w <= 0 || r.y1 <= r.y0) return;
  for (int y = r.y0; y < r.y1; ++y) {
    float* row = dst + size_t(y - r.y0) * size_t(w);
    int x = r.x0;
    auto put = [&](int xx, uint32_t word) {
      row[xx - r.x0] =
          float(vram[word] & 0xFFFFFFu) / 16777216.0f;
    };
    auto put_pair = [&](int xx, uint32_t word) {
      const uint64_t v = gpu_ct32_detail::load64(vram, word);
      row[xx - r.x0] =
          float(uint32_t(v) & 0xFFFFFFu) / 16777216.0f;
      row[xx - r.x0 + 1] =
          float(uint32_t(v >> 32) & 0xFFFFFFu) / 16777216.0f;
    };
    if (x & 1) {
      put(x, sw::ct32_word(bp, bw, uint32_t(x), uint32_t(y),
                           0x18u));
      ++x;
    }
    while (x + 8 <= r.x1 && (x & 7) == 0) {
      const uint32_t base =
          sw::ct32_word(bp, bw, uint32_t(x), uint32_t(y), 0x18u) &
          ~63u;
      const uint32_t rr = uint32_t(y) & 7u;
      put_pair(x, base + sw::col32(0, rr));
      put_pair(x + 2, base + sw::col32(2, rr));
      put_pair(x + 4, base + sw::col32(4, rr));
      put_pair(x + 6, base + sw::col32(6, rr));
      x += 8;
    }
    while (x + 2 <= r.x1) {
      put_pair(x, sw::ct32_word(bp, bw, uint32_t(x), uint32_t(y),
                                0x18u));
      x += 2;
    }
    if (x < r.x1)
      put(x, sw::ct32_word(bp, bw, uint32_t(x), uint32_t(y),
                           0x18u));
  }
}
// Merge depth Z24: quantize por par, byte alto preservado.
inline void gpu_merge_z24_rect(const float* src, uint32_t* vram,
                               uint32_t bp, uint32_t bw, GpuRect r) {
  const int w = r.x1 - r.x0;
  if (w <= 0 || r.y1 <= r.y0) return;
  for (int y = r.y0; y < r.y1; ++y) {
    const float* row = src + size_t(y - r.y0) * size_t(w);
    int x = r.x0;
    auto put = [&](int xx, uint32_t word) {
      uint32_t& dst = vram[word];
      dst = (dst & 0xFF000000u) |
            gpu_z24_quantize(row[xx - r.x0]);
    };
    auto put_pair = [&](int xx, uint32_t word) {
      const uint64_t z =
          uint64_t(gpu_z24_quantize(row[xx - r.x0])) |
          (uint64_t(gpu_z24_quantize(row[xx - r.x0 + 1])) << 32);
      const uint64_t dst = gpu_ct32_detail::load64(vram, word);
      gpu_ct32_detail::store64(
          vram, word,
          (dst & 0xFF000000FF000000ull) |
              (z & 0x00FFFFFF00FFFFFFull));
    };
    if (x & 1) {
      put(x, sw::ct32_word(bp, bw, uint32_t(x), uint32_t(y),
                           0x18u));
      ++x;
    }
    while (x + 8 <= r.x1 && (x & 7) == 0) {
      const uint32_t base =
          sw::ct32_word(bp, bw, uint32_t(x), uint32_t(y), 0x18u) &
          ~63u;
      const uint32_t rr = uint32_t(y) & 7u;
      put_pair(x, base + sw::col32(0, rr));
      put_pair(x + 2, base + sw::col32(2, rr));
      put_pair(x + 4, base + sw::col32(4, rr));
      put_pair(x + 6, base + sw::col32(6, rr));
      x += 8;
    }
    while (x + 2 <= r.x1) {
      put_pair(x, sw::ct32_word(bp, bw, uint32_t(x), uint32_t(y),
                                0x18u));
      x += 2;
    }
    if (x < r.x1)
      put(x, sw::ct32_word(bp, bw, uint32_t(x), uint32_t(y),
                           0x18u));
  }
}

// --- rt16: feedback plano-consciente ----------------------------
// Recusa antiga: footprint x bbox em paginas cruzando FB *ou* Z
// recusava o batch inteiro (sprite feedback ~338 prims/p no
// combate do 57kd). Prova: decode/upload e snapshot da VRAM
// apos materializar o dirty que cruza o footprint (add_plan,
// ordem do programa) e ANTES do draw; a CPU le o texel
// intercalado com a escrita da prim. Se o batch nao escreve o
// plano cujas paginas cruzam o footprint, a fonte nao muda
// durante o batch e snapshot == leitura CPU, bit a bit. Hit
// FB so recusa se escreve cor; hit Z so se escreve Z. Escrita
// derivada dos segmentos espelhando a construcao de Seg do
// sink (fbmsk byte-mask, dual-pass atest FbOnly/ZbOnly/RgbOnly,
// func NEVER/ALWAYS anulam o passe). Snapshot disjunto rt12
// segue valendo p/ hit FB com escrita de cor.
struct GpuWritePlanes { bool color = false, depth = false; };
inline GpuWritePlanes gpu_plan_write_planes(const GpuDrawPlan& p) {
  GpuWritePlanes w;
  const uint32_t mask0 = gpu_fbmsk_color_mask(p.fbmsk);
  auto note_pass = [&](uint32_t mask, bool zwrite) {
    if (mask != 0) w.color = true;
    if (zwrite) w.depth = true;
  };
  if (p.tri_segs.empty()) {
    // Plano legado: campos do plano (atest_keep/fail/func).
    const uint32_t afail = p.atest_keep ? (p.atest_fail & 3u) : 0u;
    const bool pass0 = !p.atest_keep || (p.atest_func & 7u) != 0u;
    if (pass0) note_pass(mask0, p.zwrite);
    if (afail != 0 && (p.atest_func & 7u) != 1u &&
        !(afail == 2 && !p.zwrite)) {
      uint32_t mask = mask0;
      bool zw = p.zwrite;
      if (afail == 1) zw = false;
      else if (afail == 3) { zw = false; mask &= 0x7u; }
      else if (afail == 2) mask = 0;
      note_pass(mask, zw);
    }
    return w;
  }
  for (const GpuSegState& g : p.tri_segs) {
    const uint32_t afail =
        g.atest ? uint32_t((g.test_reg >> 12) & 3u) : 0u;
    const bool pass0 = !g.atest || (g.atest_func & 7u) != 0u;
    if (pass0) note_pass(mask0, g.zwrite);
    if (afail != 0 && (g.atest_func & 7u) != 1u &&
        !(afail == 2 && !g.zwrite)) {
      uint32_t mask = mask0;
      bool zw = g.zwrite;
      if (afail == 1) zw = false;             // FbOnly
      else if (afail == 3) { zw = false; mask &= 0x7u; }  // RgbOnly
      else if (afail == 2) mask = 0;          // ZbOnly
      note_pass(mask, zw);
    }
  }
  return w;
}
struct GpuFeedbackDecision {
  bool refuse = false;
  bool plane_skip = false;  // hit em plano nao escrito: aceita
};
inline GpuFeedbackDecision gpu_feedback_plane_decision(
    bool fb_hit, bool z_hit, GpuWritePlanes writes,
    bool snapshot_disjoint) {
  GpuFeedbackDecision d;
  const bool fb_bad = fb_hit && writes.color && !snapshot_disjoint;
  const bool z_bad = z_hit && writes.depth;
  d.refuse = fb_bad || z_bad;
  d.plane_skip = !d.refuse &&
      ((fb_hit && !writes.color) || (z_hit && !writes.depth));
  return d;
}

// --- rt73 frente A (log rt72 6qiw, 14,9s transicao) -----------
// Conta fechada do log real: matpartial cum398 =
// rt8_fbmat417 - rt14_cross_full19 em TODA janela; rt14_
// barrier_partial=0 e rt70haz read/writeonly/kind=0. Ou seja
// 100% do matpartial era a chamada DIRETA de feedback de
// textura em add_plan (materialize_partial_ordered do
// footprint), fora do caminho barreira nomeado na rt70 --
// nao era barreira CpuPrim/Xfer/Materialize nem refuse_fine
// (rt11_refuse_mat43 = materialize_all cross da rt53, full).
// rt12_feedback_snapshot=0 e rt16_fbskip=0: nem era auto-
// feedback (dst x footprint); era footprint x dirty anterior
// com dst disjunto, ~1/present no boot com textoobig=0 e
// tex_dec=2/decskip residente depois (materializa, hasheia,
// atlas hit subido, decode pula: readback sem consumidor).
// Causa nomeada por chamador p/ TODA chamada parcial direta;
// a soma das causas tem que fechar com rt27_mat_partial_calls
// (gate rt73 confere; divergencia = ponto cego novo).
enum class Rt73MatPartialCause : int {
  FeedbackTex = 0,   // add_plan footprint textura x dirty
  RefuseFine = 1,    // recusa fina sem cross (parcial rt14)
  BarrierTouch = 2,  // barreira fina touch leitura/escrita
  BarrierWoAlias = 3,// fallback alias do write-only exato
  Count = 4,
};
inline constexpr int kRt73MatPartialCauses =
    int(Rt73MatPartialCause::Count);
// Subclasse do feedback que pagou mat: hit dst (snapshot/
// plane_skip) x sem hit (footprint x dirty, dst disjunto).
enum class Rt73FbHit : int {
  NoHit = 0, Snapshot = 1, PlaneSkip = 2, Count = 3,
};
// Motivo do prepare_fail (cand=-1 DISPFB no 6qiw: indice0 do
// rt72_prepfail_cand, +13 na janela300; nokey cum +17 =
// noepoch12+wrongkey5+wrongpsm0, parte recuperada pelo held
// retry). Nomeado no sink, contado no backend por cand.
enum class Rt73PrepareFail : int {
  None = 0,
  NotReadyDead = 1,   // sink nao pronto/morto/sem view
  PsmNotOk = 2,       // psm fora de gpu_direct_psm_ok
  HeldKey = 3,        // Held sem held ou chave/dimensao difere
  Dims = 4,           // w/h fora do RT
  FlushDead = 5,      // flush agregado/materialize morreu
  NoEpoch = 6,        // nenhum epoch key_valid (troca chave)
  WrongKey = 7,       // epoch existe, fbp alvo ausente
  WrongPsm = 8,       // fbp casa, psm incompativel
  NoFbw = 9,          // fbp casa, fbw diverge
  ZAlias = 10,        // epoch 16-bit fbp==zbp (nunca apresenta)
  StaleEmpty = 11,    // epoch chave certa vazio nao-recuperavel
  SeedFallback = 12,  // seed gate hollow epoch (rt21)
  FenceDead = 13,     // fence timeout no prepare/snapshot
  Count = 14,
};
inline constexpr int kRt73PrepareFails =
    int(Rt73PrepareFail::Count);
// Bootstrap rt73 da troca de chave: DISPFB novo (0/210 CT24,
// zbp210) sem epoch (wrongkey) ou epoch esvaziado por
// subtract de xfer (stale_empty) ou epochs invalidados
// (noepoch) caia p/ materialize+scanout CPU todo present,
// mesmo com a VRAM sendo a autoridade exata do frame (xfer/
// CPU escreveu, GPU dirty materializado antes do seed).
// Semear o RT integral da VRAM e a MESMA imagem do scanout
// CPU (seed CT24 alfa FF), sem Live parcial e sem fabricar
// conteudo: so troca a fonte do present p/ direct+snapshot.
// Nunca p/ alias Z, psm incompativel, fbw divergente, Held
// ou sink morto -- esses seguem fallback contado.
inline constexpr bool rt73_bootstrap_seed_ok(
    Rt73PrepareFail reason, bool snapshot_live, bool psm_ok,
    bool dims_ok) {
  if (!snapshot_live || !psm_ok || !dims_ok) return false;
  return reason == Rt73PrepareFail::NoEpoch ||
         reason == Rt73PrepareFail::WrongKey ||
         reason == Rt73PrepareFail::StaleEmpty;
}
// Feedback exact-disjoint: footprint em PAGINAS cruzando
// dirty nao prova texel sujo. Quando a textura E o plano do
// epoch (tbp0==fbp*32, tbw==fbw, psm mesma familia CT32/CT24
// ou CT16/CT16S identico), o retangulo amostrado exato
// (rt72 sample_*) e os dirty rects vivem nas mesmas coords:
// disjunto = nenhum texel amostrado esta sujo, materializar
// e readback sem consumidor (hash/decode leem a VRAM ja
// vigente nos texels amostrados; padding do crop fora do
// amostrado nao e lido pelo shader nearest). Qualquer outra
// geometria (tbp/tbw/psm diferente, T8/T4, sample ausente)
// nao prova nada: materializa como antes, contado.
inline bool rt73_fb_exact_disjoint(
    uint32_t tex_psm, uint32_t tex_tbp0, uint32_t tex_tbw,
    GpuRect sampled, uint32_t epoch_fbp, uint32_t epoch_fbw,
    uint32_t epoch_psm, const GpuRect* dirty, size_t n_dirty) {
  if (sampled.empty() || tex_tbp0 != epoch_fbp * 32u ||
      tex_tbw != epoch_fbw || epoch_fbw == 0)
    return false;
  const bool fam32 =
      (tex_psm == sw::PSMCT32 || tex_psm == sw::PSMCT24) &&
      (epoch_psm == sw::PSMCT32 || epoch_psm == sw::PSMCT24);
  const bool same16 =
      tex_psm == epoch_psm &&
      (tex_psm == sw::PSMCT16 || tex_psm == sw::PSMCT16S);
  if (!fam32 && !same16) return false;
  for (size_t i = 0; i < n_dirty; ++i) {
    const GpuRect& r = dirty[i];
    if (r.empty()) continue;
    if (sampled.x0 < r.x1 && r.x0 < sampled.x1 &&
        sampled.y0 < r.y1 && r.y0 < sampled.y1)
      return false;  // texel amostrado sujo de verdade
  }
  return true;
}

// --- rt74 frente A (log rt73 1qd2) ------------------------------
// Menu/HUD/Capcom em bloco + atlas thrash + matpartial combate
// med236 (fb131/barrier89/wo16 na janela960) + exact42639/
// copy212MB + unique2-8/zero + prepare_fail161. Contencao sem
// replay CPU pesado e sem tocar pisca rt69 (held180/grace3/
// Live bloqueado/black guard fbw/HUD vida/contador unique).
//
// Feedback dois planos: a rt73 so provava o plano de cor e
// qualquer dirty_z cruzando o footprint bloqueava o skip.
// Textura na geometria do plano Z (tbp==zbp*32, tbw==fbw,
// familia palavra-cheia CT32/CT24 ou Z32/Z24 -- zx=0x18
// permuta blocos dentro da pagina, familia cruzada NAO
// prova) com amostrado
// disjunto do dirty_z prova o lado depth igual ao de cor.
// CT16/Z16 identico idem. Qualquer outra geometria nao prova.
inline bool rt74_fb_plane_disjoint(
    uint32_t tex_psm, uint32_t tex_tbp0, uint32_t tex_tbw,
    GpuRect sampled, uint32_t plane_base, uint32_t plane_fbw,
    uint32_t plane_psm, const GpuRect* dirty, size_t n_dirty) {
  if (sampled.empty() || tex_tbp0 != plane_base * 32u ||
      tex_tbw != plane_fbw || plane_fbw == 0)
    return false;
  const auto fam_ct = [](uint32_t psm) {
    return psm == sw::PSMCT32 || psm == sw::PSMCT24;
  };
  const auto fam_z = [](uint32_t psm) {
    return psm == sw::PSMZ32 || psm == sw::PSMZ24;
  };
  const bool ok = (fam_ct(tex_psm) && fam_ct(plane_psm)) ||
      (fam_z(tex_psm) && fam_z(plane_psm)) ||
      (tex_psm == plane_psm &&
       (tex_psm == sw::PSMCT16 || tex_psm == sw::PSMCT16S ||
        tex_psm == sw::PSMZ16 || tex_psm == sw::PSMZ16S));
  if (!ok) return false;
  for (size_t i = 0; i < n_dirty; ++i) {
    const GpuRect& r = dirty[i];
    if (r.empty()) continue;
    if (sampled.x0 < r.x1 && r.x0 < sampled.x1 &&
        sampled.y0 < r.y1 && r.y0 < sampled.y1)
      return false;
  }
  return true;
}
// Barreira de leitura exata disjunta: touch de leitura com
// rects completos, todo rect casando exato um plano do epoch
// (cor e/ou depth, ciclo sem alias) e disjunto dos dirty
// rects DESSE plano = CPU nao le nenhum texel sujo; o
// matpartial por pagina era falso positivo. Rect que nao
// casa nenhum plano (alias/T8/outra base) nao prova nada.
// dirty_c/dirty_z incluem o pend do epoch ativo (chamador).
inline bool rt74_read_disjoint_dirty(
    const GpuWriteRect* reads, size_t n_reads, bool complete,
    uint32_t fbp, uint32_t zbp, uint32_t fbw,
    uint32_t frame_psm, uint32_t zpsm,
    const GpuRect* dirty_c, size_t n_dirty_c,
    const GpuRect* dirty_z, size_t n_dirty_z) {
  if (!complete || n_reads == 0) return false;
  const auto disjoint = [](GpuRect r, const GpuRect* d,
                           size_t n) {
    for (size_t i = 0; i < n; ++i)
      if (!d[i].empty() && r.x0 < d[i].x1 && d[i].x0 < r.x1 &&
          r.y0 < d[i].y1 && d[i].y0 < r.y1)
        return false;
    return true;
  };
  for (size_t i = 0; i < n_reads; ++i) {
    const GpuWriteRect& wr = reads[i];
    if (wr.rect.empty()) continue;
    const bool mc = gpu_write_rect_exact_for_plane(
        wr, fbp, fbw, frame_psm);
    const bool mz = gpu_write_rect_exact_for_plane(
        wr, zbp, fbw, zpsm);
    if (!mc && !mz) return false;
    if (mc && !disjoint(wr.rect, dirty_c, n_dirty_c))
      return false;
    if (mz && !disjoint(wr.rect, dirty_z, n_dirty_z))
      return false;
  }
  return true;
}

// --- Anel de fence de 3 frames ----------------------------------
// Slot s=seq%3 (staging+cmd+fence) so e reescrito depois do fence
// do submit seq-3, ultimo uso do slot (mesma quarentena do
// present, present_ring.hpp). No sink sincrono o fence do submit
// corrente tambem e esperado antes de materializar (readback),
// entao a quarentena e defesa p/ o materialize assincrono futuro
// e p/ timeout: slot de submit que estourou nunca e reusado
// (sink marca dead e recusa tudo, contado).
inline constexpr uint32_t kGpuFenceRingSlots = 3;
struct GpuFenceRingStep {
  uint32_t slot;
  bool wait_fence;
  uint64_t wait_seq;
};
constexpr GpuFenceRingStep gpu_fence_ring_step(uint64_t seq) {
  return GpuFenceRingStep{uint32_t(seq % kGpuFenceRingSlots),
                          seq >= kGpuFenceRingSlots,
                          seq >= kGpuFenceRingSlots
                              ? seq - kGpuFenceRingSlots : 0};
}
// rt14: slot sinalizado (used) com ts invalido = ja esperado
// com sucesso desde o ultimo signal (todo site de signal seta
// ts_valid, sucesso limpa, timeout mata o sink). Esperar de
// novo e dkFenceWait redundante (ssnl: ~22/present).
constexpr bool gpu_fence_already_waited(bool used, bool ts_valid) {
  return used && !ts_valid;
}
// rt14 (revisao): parcial cross-epoch A-B-A. Se o epoch NOVO
// materializa parcial e as paginas dirty dos dois epochs
// cruzam, o epoch VELHO tem que materializar FULL antes:
// senao rect velho restante (stale) mergeia depois, por cima
// do merge novo, fora da ordem do programa. Conjuntos
// ordenados/unicos (epoch_dirty_pages).
inline bool gpu_partial_cross_guard(
    const std::vector<uint32_t>& old_pages,
    const std::vector<uint32_t>& new_pages, bool new_overlaps) {
  if (!new_overlaps) return false;
  size_t i = 0, j = 0;
  while (i < old_pages.size() && j < new_pages.size()) {
    if (old_pages[i] == new_pages[j]) return true;
    if (old_pages[i] < new_pages[j]) ++i; else ++j;
  }
  return false;
}
// rt14: ranges de paginas -> paginas fisicas ordenadas/unicas
// (barreira parcial: materializa so dirty que cruza o touch).
inline std::vector<uint32_t> gpu_page_ranges_to_pages(
    const std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
  std::vector<uint32_t> out;
  for (const auto& rg : gpu_split_page_ranges(ranges))
    for (uint32_t pg = rg.first; pg < rg.second; ++pg)
      out.push_back(pg & 511u);
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}


// --- rt68 quadro novo producao real (log rt67
// urban__24__0_z40v: unique combate2-6 med4 pior que rt66
// 4-9, pacing avg99-127ms, GS worker95-101%, rt17
// barrier_us54,76s cumulativo maior custo nomeado,
// add15,79s mat14,65s submit7,47s seed5,72s rb6,59s
// merge8,05s wait4,05s). Gargalo provado: A wo mediana
// 698 barreiras/janela30 presents com wo_px=0 em TODAS as
// janelas cum>=900 e wo_fb med120 -- flush_aggregate
// incondicional fragmentava o agregado (submits med291/
// janela, segs/submit5,85) sem subtrair 1px; B clip exato
// med206+clip_fb264, matpartial med1166/janela, clip exato
// furava o clip-worth rt28 (keep volta no proximo parcial)
// e a telemetria coalescia dirty 2x por clip. Solucao rt68
// so exata: wo sem overlap dirty/pend/alias NAO flusha
// (agregado segue, como barreira disjunta rt66; subtract_
// valid_all intacto repoe seed da VRAM escrita), clip
// exato passa pelo mesmo gpu_mat_clip_worth do clip de
// pagina, subtract sem overlap nao coalesce. Correcao
// NAO declarada sem tela/log do Joao mesmo clock/cena.
// A write-only: cobertura retangular EXATA conhecida e sem
// leitura do dst. Triangle bbox NUNCA (gap nao escrito).
inline constexpr bool gpu_rt68_writeonly_exact(
    GpuRt68WriteKind kind, bool dst_read, bool exact_rect,
    bool full_mask) {
  if (dst_read || !exact_rect || !full_mask) return false;
  return kind == GpuRt68WriteKind::XferDir0 ||
         kind == GpuRt68WriteKind::XferLocalLocal ||
         kind == GpuRt68WriteKind::SpriteRect ||
         kind == GpuRt68WriteKind::ConstFillRect ||
         kind == GpuRt68WriteKind::ClearRect;
}
// Subtract dirty∩rect (A): resto exato, area removida.
// rt68: sem overlap nao coalesce (log rt67 wo_px=0 sempre:
// coalesce 2x por rect era custo puro na barreira).
inline int64_t gpu_rt68_subtract_dirty_rect(
    std::vector<GpuRect>& dirty, GpuRect rect) {
  bool any = false;
  for (const GpuRect& r : dirty)
    if (gpu_rects_overlap(r, rect)) { any = true; break; }
  if (!any) return 0;
  const int64_t before = gpu_rects_area(
      gpu_rects_coalesce(dirty));
  gpu_rects_subtract(dirty, rect);
  dirty = gpu_rects_coalesce(dirty);
  const int64_t after = gpu_rects_area(dirty);
  return before > after ? before - after : 0;
}
// rt68 A: flush do agregado na barreira write-only so se a
// escrita CPU cruza trabalho GPU anterior a ela: dirty de
// plano casado (subtract), dirty alias por pagina
// (fallback materialize), cobertura pend de plano casado
// (draw posterior nao pode sobrescrever a escrita) ou
// paginas do pend alias. Tudo disjunto: nada a subtrair/
// materializar e o draw futuro nao toca a area escrita
// (seed repoe via subtract_valid_all) -- agregado segue
// sem fragmentar submit/seed-strips/fence.
inline constexpr bool gpu_rt68_wo_needs_flush(
    bool dirty_match_overlap, bool alias_dirty_overlap,
    bool pend_match_overlap, bool pend_alias_page_overlap) {
  return dirty_match_overlap || alias_dirty_overlap ||
         pend_match_overlap || pend_alias_page_overlap;
}
// B clip materialize: dirty∩rects de leitura exatos (nunca
// celula de pagina quando o plano casa; fallback pagina no
// sink p/ plano que nao casa/alias).
inline std::vector<GpuRect> gpu_rt68_clip_dirty_to_read(
    const std::vector<GpuRect>& dirty,
    const std::vector<GpuRect>& read_rects,
    std::vector<GpuRect>* keep_out) {
  std::vector<GpuRect> clip, keep;
  for (const GpuRect& r : dirty) {
    std::vector<GpuRect> rest{r};
    for (const GpuRect& q : read_rects) {
      if (!gpu_rects_overlap(r, q)) continue;
      clip.push_back(GpuRect{std::max(r.x0, q.x0),
                             std::max(r.y0, q.y0),
                             std::min(r.x1, q.x1),
                             std::min(r.y1, q.y1)});
      gpu_rects_subtract(rest, q);
    }
    keep.insert(keep.end(), rest.begin(), rest.end());
  }
  if (keep_out) *keep_out = gpu_rects_coalesce(keep);
  return gpu_rects_coalesce(clip);
}
// C seed-need truth table: seed so dst lido ou gap de merge
// (dirty maior que cobertura escrita) ou rejeicao que
// preserva dst (ztest/atest/fbmsk parcial). Opaco full-cover
// exato sem nenhum desses = sem seed, dirty=cobertura.
inline constexpr bool gpu_rt68_seed_need(
    bool dst_read, bool gap_merge, bool z_reject,
    bool atest_keep, bool fbmsk_partial,
    bool exact_opaque_full_cover) {
  if (dst_read || gap_merge || z_reject || atest_keep ||
      fbmsk_partial)
    return true;
  return !exact_opaque_full_cover;
}
// D snapshot CopyImage GPU->GPU: so formato/dims/flags
// identicos RT==held (ambos RGBA8_Unorm kGpuRtMaxW/H
// rt_flags no sink; CopyImage RT->feedback ja roda).
inline constexpr bool gpu_rt68_snapshot_copyimage_ok(
    uint32_t rt_format, uint32_t held_format, int rt_w,
    int rt_h, int held_w, int held_h, uint32_t rt_flags,
    uint32_t held_flags, bool held_alloc_ok) {
  return held_alloc_ok && rt_format == held_format &&
         rt_w == held_w && rt_h == held_h &&
         rt_flags == held_flags && rt_w > 0 && rt_h > 0;
}
// Pisca8: classe de px da recusa (0..4).
inline constexpr uint32_t gpu_rt68_refusal_px_class(
    int64_t px) {
  if (px <= 0) return 0u;
  if (px < 4096) return 1u;
  if (px < 65536) return 2u;
  if (px < 286720) return 3u;
  return 4u;
}
// Quit1: anel de trace puro (ultimos N eventos, ordem de
// chegada; kind/arg/pc/gs6a/sem/wake nomeados no sink).
struct GpuRt68TraceEvent {
  uint32_t kind = 0, arg = 0, pc = 0, gs6a = 0, sem = 0,
           wake = 0;
  uint64_t seq = 0;
};
struct GpuRt68TraceRing {
  static constexpr size_t kCap = 32;
  GpuRt68TraceEvent ev[kCap]{};
  uint64_t total = 0;
  constexpr void push(uint32_t kind, uint32_t arg, uint32_t pc,
                      uint32_t gs6a, uint32_t sem,
                      uint32_t wake) {
    ev[total % kCap] = GpuRt68TraceEvent{kind, arg, pc, gs6a,
                                         sem, wake, total};
    ++total;
  }
  constexpr size_t size() const {
    return total < kCap ? size_t(total) : kCap;
  }
  // i=0 mais antigo retido.
  constexpr const GpuRt68TraceEvent& at(size_t i) const {
    const uint64_t first = total > kCap ? total - kCap : 0;
    return ev[(first + i) % kCap];
  }
};
// Quit5: vsint so re-dispara desmascarado. rt68 corrige a
// mascara: IMR mascara CSR bits0-4 nos bits8-12 do IMR
// (EeScheduler::pendingGsInterruptEvents usa imr>>8); a rt67
// testava imr bit3 direto e com imr=0x7c00 (VSINT mascarado
// no bit11) acordava a EE a toa no watchdog. Quit6: sem
// signal/wait se fonte existir.
inline constexpr uint32_t gpu_rt68_gs_pending_unmasked(
    uint64_t csr, uint64_t imr) {
  return uint32_t(csr & ~(imr >> 8u) & 0x1Fu);
}
inline constexpr bool gpu_rt68_vsint_unmasked(
    uint64_t csr, uint64_t imr) {
  return (gpu_rt68_gs_pending_unmasked(csr, imr) & 0x8u) != 0u;
}
inline constexpr bool gpu_rt68_quit_wake_allowed(
    bool source_exists) {
  return source_exists;
}

// --- rt68 quit1-6 + pisca1-8 (base rt67 log z40v) ---
// Quit1 sinal perdido: re-disparo por nivel so dos bits
// SIGNAL/FINISH pendentes E desmascarados, fila vazia e
// handler livre; bit mascarado nunca bumpa serial (a rt67
// ignorava IMR no reassert). Retorna bits 0..3.
inline constexpr uint32_t gpu_rt68_reassert_bits(
    uint64_t csr, uint64_t imr, bool queue_empty,
    bool handler_busy) {
  if (!queue_empty || handler_busy) return 0u;
  return gpu_rt68_gs_pending_unmasked(csr, imr) & 0x3u;
}
// Quit2 produtor/flag: watchdog decide pela idade do GIF;
// DMA de outro canal (CD/SIF/VIF) avancando NAO mascara GIF
// congelado (a rt67 resetava a idade com gif OU dma).
inline constexpr bool gpu_rt68_quit_watchdog_gif_due(
    int64_t gif_age_s, int64_t dma_age_s) {
  (void)dma_age_s;
  return gif_age_s >= 1;
}
// Quit5 CD: wake so despausa stream inicializado+pausado;
// sem stream (z40v stream_init=0 sempre) e skip contado,
// nunca callback fabricado. 0=skip sem stream,
// 1=despausou, 2=skip nao pausado.
inline constexpr uint32_t gpu_rt68_cd_wake_state(
    bool stream_init, bool stream_paused) {
  if (!stream_init) return 0u;
  return stream_paused ? 1u : 2u;
}
// Pisca1-8 janela: parcial nunca exibido (live=0), alpha
// inseguro nunca desenhado (unsafe=0), held teto 180 e
// renovacao completa presente quando houve held; blocked/
// cpu_ok=0 com live=0 e mecanismo nao exercitado, nao
// falha (gate rt67 reprovava z40v so por isso).
inline constexpr bool gpu_rt68_pisca_window_ok(
    uint64_t live_partial, uint64_t unsafe_drawn,
    uint64_t max_age, uint64_t held_shown,
    uint64_t renew_complete) {
  if (live_partial != 0u || unsafe_drawn != 0u) return false;
  if (max_age != 180u) return false;
  if (held_shown != 0u && renew_complete == 0u) return false;
  return true;
}


// --- rt71 Frente A grafico (log rt70 urban__27__1_7u0o) ---
// Diagnostico: exact_segs med2067/janela pesada (max50248),
// copy_kb med52671 (max218893), submits med253, segs med2999,
// matpartial cum10117 = barrier_partial8037 (kind Unknown3421
// + XferDir0 4598 + ConstFill18) + fbmat2080; rt70haz
// read cpuprim1442/materialize1997, writeonly xfer4598,
// wexact xfer169756. Causa exact: CADA seg exact copiava a
// bbox inteira do run (region) + 2 barrier_full, mesmo com
// feedback ainda valido (seg anterior disjunto) e mesmo com
// cobertura real (bboxes dos tris) muito menor que a bbox.
// Planner puro: feedback valido = rects copiados e nao
// escritos desde a copia. Seg exact so copia cover-valid;
// qualquer draw que escreve cor invalida cover∩valid.
// Pixel identico: fragmento exact le dst so dentro do cover
// (bbox dos tris n scissor); texel valido nao mudou desde a
// copia porque toda escrita intermediaria invalidou o cruzamento.
// Teto de copias/seg: fragmentado demais volta p/ 1 copia da
// uniao do cover (feedback e scratch, gap nao e lido).
inline constexpr size_t kRt71ExactCopyCap = 8;
inline constexpr size_t kRt71FeedbackValidCap = 256;
struct GpuRt71FeedbackPlanner {
  std::vector<GpuRect> valid;  // feedback == RT nestes rects
  uint64_t copies = 0, copy_px = 0, skipped_segs = 0;
  uint64_t trimmed = 0;  // rt74 valid trim (sem clear total)
  // rt76 (CTTR MIT snapshot so da intersecao + Exact word-set):
  // copia so cover n frame menos valid (intersecao), e funde
  // copias da mesma faixa de palavras (mesmo y, gap<=64px =
  // celula de pagina) numa CopyImage so -- gap e scratch do
  // feedback, nao lido; pixel identico, menos comandos.
  uint64_t rt76_isect_saved_px = 0, rt76_word_merged = 0;
  // Copies necessarias p/ o seg exact ler dst em `cover`.
  // Marca cover como valido (a copia precede o draw no cmdbuf).
  std::vector<GpuRect> copies_for(
      const std::vector<GpuRect>& cover,
      const GpuRect& frame = GpuRect{0, 0, kGpuRtMaxW,
                                     kGpuRtMaxH}) {
    std::vector<GpuRect> clipped;
    uint64_t cover_px = 0, clipped_px = 0;
    for (const GpuRect& r : cover) {
      cover_px += uint64_t(r.area());
      const GpuRect c{std::max(r.x0, frame.x0),
                      std::max(r.y0, frame.y0),
                      std::min(r.x1, frame.x1),
                      std::min(r.y1, frame.y1)};
      if (!c.empty()) {
        clipped.push_back(c);
        clipped_px += uint64_t(c.area());
      }
    }
    std::vector<GpuRect> need;
    for (const GpuRect& r : clipped)
      for (const GpuRect& d : gpu_rect_minus_list(r, valid))
        need.push_back(d);
    need = gpu_rects_coalesce(need);
    uint64_t need_px = 0;
    for (const GpuRect& r : need) need_px += uint64_t(r.area());
    // Economia da intersecao: fora do frame + ja valido.
    rt76_isect_saved_px += (cover_px - clipped_px) +
        (clipped_px > need_px ? clipped_px - need_px : 0);
    // Word-set: funde mesma faixa y com gap <= 64px.
    std::sort(need.begin(), need.end(),
              [](const GpuRect& a, const GpuRect& b) {
                return a.y0 != b.y0 ? a.y0 < b.y0 : a.x0 < b.x0;
              });
    std::vector<GpuRect> merged;
    for (const GpuRect& r : need) {
      if (!merged.empty() && merged.back().y0 == r.y0 &&
          merged.back().y1 == r.y1 &&
          r.x0 - merged.back().x1 <= 64 &&
          r.x0 >= merged.back().x0) {
        merged.back().x1 = std::max(merged.back().x1, r.x1);
        ++rt76_word_merged;
      } else {
        merged.push_back(r);
      }
    }
    need.swap(merged);
    if (need.empty()) {
      ++skipped_segs;
    } else if (need.size() > kRt71ExactCopyCap) {
      const GpuRect u = gpu_rects_union(clipped);
      need.clear();
      if (!u.empty()) need.push_back(u);
    }
    for (const GpuRect& r : need) {
      ++copies;
      copy_px += uint64_t(r.area());
    }
    for (const GpuRect& r : clipped) gpu_rects_add(valid, r);
    valid = gpu_rects_coalesce(valid);
    if (valid.size() > kRt71FeedbackValidCap) {
      // rt74 (1qd2 exact42639 copy212MB/janela): limpar o
      // valid inteiro no cap forcava recopia de tudo no seg
      // seguinte. Trim mantem os maiores rects (area) ate o
      // cap; descartado so custa recopia dele, nunca errado
      // (valid menor = copia a mais, nunca dst velho lido).
      std::sort(valid.begin(), valid.end(),
                [](const GpuRect& a, const GpuRect& b) {
                  return a.area() > b.area();
                });
      trimmed += valid.size() - kRt71FeedbackValidCap;
      valid.resize(kRt71FeedbackValidCap);
    }
    return need;
  }
  // Draw (exact ou nao) escreveu cor em `cover`: feedback
  // nesses texels ficou velho.
  void note_color_write(const std::vector<GpuRect>& cover) {
    for (const GpuRect& r : cover) gpu_rects_subtract(valid, r);
  }
  void reset() { valid.clear(); }
};
// rt71 alias write-exact: xfer dir0/dir2 dst retangular que
// cobre a PAGINA FISICA INTEIRA (na geometria do psm dele)
// sobrescreve todos os bytes da pagina -- dirty do epoch sob
// essa pagina esta morto, materializar antes e readback p/
// valor que a escrita apaga no mesmo instante. So psm de
// palavra cheia: CT24/Z24 (byte alfa/top preservado) e
// T8H/T4H* (meia palavra) NUNCA entram. Retorna paginas
// fisicas (&511) totalmente cobertas pelo rect.
inline bool gpu_rt71_psm_full_word(uint32_t psm) {
  return psm == 0x00u ||  // CT32
         psm == 0x02u || psm == 0x0Au ||  // CT16/CT16S
         psm == 0x13u || psm == 0x14u ||  // T8/T4
         psm == 0x30u ||  // Z32
         psm == 0x32u || psm == 0x3Au;  // Z16/Z16S
}
inline std::vector<uint32_t> gpu_rt71_write_full_pages(
    const GpuWriteRect& wr) {
  std::vector<uint32_t> out;
  if (wr.rect.empty() || !gpu_rt71_psm_full_word(wr.psm))
    return out;
  uint32_t page_w = 64, page_h = 32;
  uint32_t stride = std::max(1u, wr.fbw);
  if (wr.psm == 0x13u) { page_w = 128; page_h = 64; stride = std::max(1u, wr.fbw >> 1); }
  else if (wr.psm == 0x14u) { page_w = 128; page_h = 128; stride = std::max(1u, wr.fbw >> 1); }
  else if (wr.psm == 0x02u || wr.psm == 0x0Au ||
           wr.psm == 0x32u || wr.psm == 0x3Au) page_h = 64;
  const GpuRect& r = wr.rect;
  if (r.x0 < 0 || r.y0 < 0) return out;
  const uint32_t c0 = (uint32_t(r.x0) + page_w - 1) / page_w;
  const uint32_t c1 = uint32_t(r.x1) / page_w;  // exclusivo
  const uint32_t r0 = (uint32_t(r.y0) + page_h - 1) / page_h;
  const uint32_t r1 = uint32_t(r.y1) / page_h;
  for (uint32_t row = r0; row < r1; ++row)
    for (uint32_t col = c0; col < c1; ++col)
      out.push_back((wr.base + row * stride + col) & 511u);
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}
// Celula do plano do epoch (cor ou depth) p/ uma pagina
// fisica: rect 64xph na posicao canonica, ou vazio se a
// pagina nao pertence ao ciclo do plano (base..base+fbw*rows
// com wrap &511 -- pagina fora do ciclo nao tem celula e o
// dirty dela nao existe neste epoch).
inline GpuRect gpu_rt71_epoch_page_cell(uint32_t page,
                                       uint32_t base,
                                       uint32_t fbw,
                                       uint32_t psm) {
  const uint32_t w = std::max(1u, fbw);
  const uint32_t rel = (page - base) & 511u;
  const uint32_t col = rel % w, row = rel / w;
  const int32_t ph = gpu_page_h(psm);
  // Ciclo canonico: linhas ate fechar 512 paginas; celula
  // alem do RT (1024x512) nao e dirty possivel.
  const GpuRect cell{int32_t(col * 64), int32_t(row) * ph,
                     int32_t(col * 64 + 64),
                     int32_t(row) * ph + ph};
  if (cell.x1 > kGpuRtMaxW || cell.y1 > kGpuRtMaxH)
    return GpuRect{};
  return cell;
}
// rt71 feedback snapshot fino: crop amostrado disjunto de
// TODOS os subrects de escrita (nao so da bbox uniao) no
// mesmo plano = snapshot exato, mesmo com paginas cruzando.
// Mesma prova do gpu_feedback_snapshot_disjoint, sem o falso
// positivo da bbox com gap.
inline bool gpu_rt71_snapshot_disjoint_subrects(
    uint32_t tex_tbp0, uint32_t tex_tbw, uint32_t tex_psm,
    int crop_x, int crop_y, int crop_w, int crop_h,
    uint32_t fbp, uint32_t fbw, uint32_t frame_psm,
    const std::vector<GpuRect>& write_subrects) {
  if (tex_tbp0 != fbp * 32u || tex_tbw != fbw) return false;
  if (!gpu_direct_psm_compat(tex_psm, frame_psm) &&
      tex_psm != frame_psm)
    return false;
  if (crop_w <= 0 || crop_h <= 0) return false;
  const GpuRect crop{crop_x, crop_y, crop_x + crop_w,
                     crop_y + crop_h};
  for (const GpuRect& r : write_subrects)
    if (gpu_rects_overlap(crop, r)) return false;
  return true;
}
// Gate rt71 janela combate (herda rt70 + exact coalescido):
// matpartial=0, writeonly=0, hud/live=0, seed+rb<5% base e
// copies exact <= segs exact (coalescing nunca copia mais
// que o caminho rt70 de 1 copia/seg) com copy_px reportado.
inline constexpr bool gpu_rt71_window_ok(
    uint64_t seed_kb, uint64_t rb_kb, uint64_t baseline_kb,
    uint64_t matpartial, uint64_t writeonly_mat,
    uint64_t hud_refresh, uint64_t live_partial,
    uint64_t exact_segs, uint64_t exact_copies) {
  return rt70_window_ok(seed_kb, rb_kb, baseline_kb,
                        matpartial, writeonly_mat, hud_refresh,
                        live_partial) &&
         exact_copies <= exact_segs;
}

}  // namespace ur::gs
