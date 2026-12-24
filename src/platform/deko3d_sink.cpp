// src/platform/deko3d_sink.cpp -- ver deko3d_sink.hpp.
#include "platform/deko3d_sink.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include "gs/psm_sink.hpp"
#include "gs/swizzle.hpp"
#include "platform/deko3d_sink_shaders.hpp"

namespace ur::platform {
namespace {

using namespace ur::gs;
using Clock = std::chrono::steady_clock;

uint64_t us_since(Clock::time_point t0) {
  return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                      Clock::now() - t0)
                      .count());
}
constexpr uint32_t align_up(uint32_t v, uint32_t a) {
  return (v + a - 1) & ~(a - 1);
}

// Layout do staging por slot (CpuUncached|GpuCached). Seed e
// readback compartilham o buffer: comandos na fila sao ordenados
// (copy in -> draw -> copy out), reuso intra-submit e seguro.
constexpr uint32_t kVertexBytes =
    uint32_t(kGpuPlanMaxTris) * 3 * 28;  // stride 28 (ver Vertex)
// Agregado: ate kAggMaxSegs draws num submit, uniform por draw
// em stride 256 (alinhamento UBO Tegra).
constexpr uint32_t kAggMaxSegs = 64;
constexpr uint32_t kUniformBytes = kAggMaxSegs * 256;
constexpr uint32_t kRegionBytes = kGpuRtMaxW * kGpuRtMaxH * 4;
constexpr uint32_t kTexBytes = kGpuTexMaxW * kGpuTexMaxH * 4;
constexpr uint32_t kOffVertex = 0;
constexpr uint32_t kOffUniform = align_up(kOffVertex + kVertexBytes, 256);
constexpr uint32_t kOffColor = align_up(kOffUniform + kUniformBytes, 256);
constexpr uint32_t kOffDepth = align_up(kOffColor + kRegionBytes, 256);
constexpr uint32_t kOffTex = align_up(kOffDepth + kRegionBytes, 256);
constexpr uint32_t kStagingBytes = align_up(kOffTex + kTexBytes, 0x1000);
constexpr uint32_t kCmdSlotBytes = 64 * 1024;

struct Vertex {
  float x, y;
  uint32_t rgba;
  float z01, u, v, fog;
};
static_assert(sizeof(Vertex) == 28, "stride do vertice do sink");

struct Params {
  float transform[4];
  float tex[4];
  uint32_t state[4];
  float pad[4];        // atest, clamp_v, crop_x, crop_y
  int32_t spr_u[4];    // acc, step, lo, hi (sprite exato rt7)
  int32_t spr_v0[4];   // v0, q0, r0, q
  int32_t spr_v1[4];   // r, fh, lo, hi
  int32_t spr_org[4];  // x0, y0, exact, 0
};
static_assert(sizeof(Params) == 128, "uniform std140 do sink");

bool make_image(DkDevice device, DkImageFormat format, uint32_t w,
                uint32_t h, uint32_t flags, DkMemBlock& mem,
                DkImage& image) {
  DkImageLayoutMaker maker;
  dkImageLayoutMakerDefaults(&maker, device);
  maker.flags = flags;
  maker.format = format;
  maker.dimensions[0] = w;
  maker.dimensions[1] = h;
  DkImageLayout layout;
  dkImageLayoutInitialize(&layout, &maker);
  const uint32_t size = align_up(uint32_t(dkImageLayoutGetSize(&layout)),
                                 dkImageLayoutGetAlignment(&layout));
  DkMemBlockMaker mem_maker;
  dkMemBlockMakerDefaults(&mem_maker, device,
                          align_up(size, DK_MEMBLOCK_ALIGNMENT));
  mem_maker.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
  mem = dkMemBlockCreate(&mem_maker);
  if (!mem) return false;
  dkImageInitialize(&image, &layout, mem, 0);
  return true;
}

DkMemBlock make_mem(DkDevice device, uint32_t size, uint32_t flags) {
  DkMemBlockMaker maker;
  dkMemBlockMakerDefaults(&maker, device,
                          align_up(size, DK_MEMBLOCK_ALIGNMENT));
  maker.flags = flags;
  return dkMemBlockCreate(&maker);
}

}  // namespace

struct Deko3dSink::Impl {
  DkDevice device;
  DkQueue queue;
  Vram& vram;
  std::mutex* submit_mutex;
  Config config;
  Deko3dSinkStats stats;
  const char* error = "not initialized";
  uint64_t seq = 0;

  DkMemBlock rt_color_mem = nullptr, rt_depth_mem = nullptr;
  DkMemBlock tex_mem = nullptr, desc_mem = nullptr;
  DkMemBlock code_mem = nullptr, cmd_mem = nullptr;
  DkMemBlock staging[3] = {};
  DkImage rt_color{}, rt_depth{}, tex_image{};
  DkShader vsh{}, fsh{}, fsh_single{};
  DkCmdBuf cmdbuf = nullptr;
  DkFence fences[3]{};
  bool fence_used[3] = {};
  bool own_queue_created = false;  // queue e nossa: destruir no fim
  bool own_device_created = false;

  // --- RT residente + batch agregado + readback diferido ---
  // pend_*: batches aceitos ainda nao submetidos a GPU (um so
  // submit agregado no flush: caps de tris/segmentos, troca de
  // textura, barreira real ou troca de chave). rt: epoch/regioes
  // (gpu_draw.hpp). dirty_*: aceito e ainda nao materializado
  // (pend + ja submetido); e o que se perde se o fence morrer.
  struct Seg {
    Params params{};
    uint32_t vtx_first = 0, vtx_count = 0;
    GpuRect region{};                 // scissor do draw
    std::vector<GpuRect> subrects;    // bboxes tris: seed/dirty
    bool abe = false, use_z = false, zwrite = false, dual = false;
    bool seed_color = true, seed_depth = false;
    bool depth_ensured = false;  // RT depth == VRAM nos subrects
    GpuBlendState blend{};
    uint32_t zfunc = 1;
  };
  GpuResidentState rt;
  std::vector<Vertex> pend_verts;
  std::vector<Seg> pend_segs;
  uint64_t pend_tris = 0;
  uint64_t dirty_batches = 0, dirty_tris = 0;
  // Textura do agregado (uma por submit; troca forca flush) e
  // cache de decode/upload entre flushes. Cache invalida em
  // barreira CpuPrim/Xfer/FlagOff e no caminho legado: conteudo
  // da VRAM pode ter mudado sem o sink ver. Feedback FB->tex e
  // recusado pelo classifier, entao decode com RT dirty e seguro.
  bool pend_tex_present = false;
  uint64_t pend_tex_key = 0;
  int pend_tex_w = 1, pend_tex_h = 1;
  // Cache LRU de decode (8): texturas alternadas A/B/A nao
  // redecodificam a cada troca de segmento (decode CPU de
  // 128x128 indexado custa mais que o upload). Invalida inteiro
  // em barreira que escreve VRAM (CpuPrim/Xfer/FlagOff/recusa).
  struct TexEntry {
    uint64_t key = 0;
    std::vector<uint32_t> pixels;
    uint64_t last_use = 0;
  };
  std::vector<TexEntry> tex_cache;
  uint64_t tex_clock = 0;
  uint64_t tex_uploaded_key = 0;
  bool tex_uploaded = false;  // tex_image == tex_uploaded_key
  uint64_t tex_cache_hits = 0;
  void tex_cache_clear() {
    tex_cache.clear();
    tex_uploaded = false;
  }
  TexEntry* tex_find(uint64_t key) {
    for (TexEntry& e : tex_cache)
      if (e.key == key) return &e;
    return nullptr;
  }

  std::vector<uint32_t> scratch;  // seed/merge fora do staging uncached
  std::vector<std::pair<uint32_t, uint32_t>> touch_hint;
  bool touch_hint_set = false;
  bool flush_aggregate();          // submit GPU do pend (sem fence wait)
  bool materialize(bool keep_epoch);  // flush + readback + merge
  void account_lost();             // fence morreu: dirty vira lost_*
  void kill(const char* why);      // dead + lost + invalida + on_dead
  GpuSinkRefusal add_plan(const GpuDrawPlan& plan, const Clut* clut);

  Impl(DkDevice d, DkQueue q, Vram& v, std::mutex* m, Config c)
      : device(d), queue(q), vram(v), submit_mutex(m), config(c) {}

  bool refuse(GpuSinkRefusal r, uint64_t prims = 0) {
    ++stats.refusals[int(r)];
    stats.refusal_prims[int(r)] += prims;
    return false;
  }

  bool wait_fence(uint32_t slot, int64_t timeout_ns = -1) {
    if (!fence_used[slot]) return true;
    if (timeout_ns < 0) timeout_ns = config.fence_timeout_ns;
    const auto t0 = Clock::now();
    const DkResult r = dkFenceWait(&fences[slot], timeout_ns);
    const uint64_t us = us_since(t0);
    stats.wait_us += us;
    ++stats.wait_n;
    stats.wait_max_us = std::max(stats.wait_max_us, us);
    if (r == DkResult_Success && us > uint64_t(timeout_ns / 1000)) {
      // Watchdog pos-travamento (23/12/2026): fence que demora
      // > timeout desliga o sink (replay CPU) em vez de repetir o
      // stall no GS worker a cada batch.
      stats.dead = true;
      error = "fence slow watchdog";
      if (config.on_dead) config.on_dead("deko3d sink fence slow watchdog");
      return false;
    }
    if (r != DkResult_Success) {
      // GPU pode ainda escrever staging/RT: sink morre, slot nunca
      // reusado, nada materializado (core faz replay CPU).
      stats.dead = true;
      error = "fence timeout";
      if (config.on_dead) config.on_dead("deko3d sink fence timeout");
      return false;
    }
    return true;
  }
};

void Deko3dSink::Impl::account_lost() {
  stats.lost_batches += dirty_batches;
  stats.lost_tris += dirty_tris;
  dirty_batches = dirty_tris = 0;
  pend_verts.clear();
  pend_segs.clear();
  pend_tris = 0;
  pend_tex_present = false;
  tex_cache_clear();
  rt.invalidate();
  ++stats.invalidations;
}

void Deko3dSink::Impl::kill(const char* why) {
  if (!stats.dead) {
    stats.dead = true;
    error = why;
    if (config.on_dead) config.on_dead(why);
  }
  account_lost();
}

Deko3dSink::Deko3dSink(DkDevice device, DkQueue queue, gs::Vram& vram,
                       std::mutex* submit_mutex, Config config)
    : impl_(new Impl(device, queue, vram, submit_mutex, config)) {}

Deko3dSink::~Deko3dSink() {
  Impl& im = *impl_;
  if (!im.stats.ready) return;
  if (im.stats.dead) return;  // vaza de proposito: GPU pode usar
  // Readback diferido pendente materializa antes de destruir:
  // VRAM e a autoridade, RT nao pode levar pixel embora.
  if (im.dirty_batches > 0) (void)im.materialize(false);
  if (im.stats.dead) return;
  for (int i = 0; i < 3; ++i) im.wait_fence(uint32_t(i));
  if (im.stats.dead) return;
  if (im.own_queue_created && im.queue) dkQueueDestroy(im.queue);
  if (im.own_device_created && im.device) dkDeviceDestroy(im.device);
  if (im.cmdbuf) dkCmdBufDestroy(im.cmdbuf);
  for (auto m : im.staging) if (m) dkMemBlockDestroy(m);
  if (im.cmd_mem) dkMemBlockDestroy(im.cmd_mem);
  if (im.code_mem) dkMemBlockDestroy(im.code_mem);
  if (im.desc_mem) dkMemBlockDestroy(im.desc_mem);
  if (im.tex_mem) dkMemBlockDestroy(im.tex_mem);
  if (im.rt_depth_mem) dkMemBlockDestroy(im.rt_depth_mem);
  if (im.rt_color_mem) dkMemBlockDestroy(im.rt_color_mem);
}

bool Deko3dSink::init() {
  Impl& im = *impl_;
  if (im.stats.ready) return true;
  if (im.config.own_device && !im.own_device_created) {
    // Log z721: stage2b copy-only timeout na fila do present;
    // copy pendurado ficou na frente dos presents -> staging
    // fence timeout, fallback FAILED, tela preta tiers OFF.
    // Device proprio isola qualquer fault do sink/bringup.
    DkDeviceMaker dm; dkDeviceMakerDefaults(&dm);
    im.device = dkDeviceCreate(&dm);
    if (!im.device) { im.error = "own device create failed"; return false; }
    DkQueueMaker qm; dkQueueMakerDefaults(&qm, im.device);
    qm.flags = DkQueueFlags_Graphics | DkQueueFlags_Compute;
    qm.commandMemorySize = 1024u * 1024u;
    im.queue = dkQueueCreate(&qm);
    if (!im.queue) { im.error = "own device queue failed"; return false; }
    im.own_device_created = true;
    im.own_queue_created = true;
    im.submit_mutex = nullptr;
  }
  if (!im.device) { im.error = "no device"; return false; }
  if (im.config.own_queue && !im.own_queue_created) {
    // Fila propria no device do present (padrao card/present:
    // Graphics|Compute, 1MB de command memory). Isola o sink:
    // fence morto aqui nao envenena o present (log xull). Falha
    // = init false e CPU segue; nunca cair p/ fila compartilhada.
    DkQueueMaker queue_maker;
    dkQueueMakerDefaults(&queue_maker, im.device);
    queue_maker.flags = DkQueueFlags_Graphics | DkQueueFlags_Compute;
    queue_maker.commandMemorySize = 1024u * 1024u;
    im.queue = dkQueueCreate(&queue_maker);
    if (!im.queue) { im.error = "own queue create failed"; return false; }
    im.own_queue_created = true;
  }
  if (!im.queue) { im.error = "no queue"; return false; }
  const uint32_t rt_flags =
      DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine;
  if (!make_image(im.device, DkImageFormat_RGBA8_Unorm, kGpuRtMaxW,
                  kGpuRtMaxH, rt_flags, im.rt_color_mem, im.rt_color) ||
      !make_image(im.device, DkImageFormat_ZF32, kGpuRtMaxW, kGpuRtMaxH,
                  rt_flags, im.rt_depth_mem, im.rt_depth) ||
      !make_image(im.device, DkImageFormat_RGBA8_Unorm, kGpuTexMaxW,
                  kGpuTexMaxH, DkImageFlags_Usage2DEngine, im.tex_mem,
                  im.tex_image)) {
    im.error = "rt/tex alloc failed";
    return false;
  }
  // Descritores: 1 imagem (textura) + 1 sampler nearest/clamp
  // (wrap repeat/clamp e manual no shader via texelFetch).
  im.desc_mem = make_mem(im.device, 0x1000,
                         DkMemBlockFlags_CpuUncached |
                             DkMemBlockFlags_GpuCached);
  im.code_mem = make_mem(im.device, 64 * 1024,
                         DkMemBlockFlags_CpuUncached |
                             DkMemBlockFlags_GpuCached |
                             DkMemBlockFlags_Code);
  im.cmd_mem = make_mem(im.device, 3 * kCmdSlotBytes,
                        DkMemBlockFlags_CpuUncached |
                            DkMemBlockFlags_GpuCached);
  for (int i = 0; i < 3; ++i)
    im.staging[i] = make_mem(im.device, kStagingBytes,
                             DkMemBlockFlags_CpuUncached |
                                 DkMemBlockFlags_GpuCached);
  if (!im.desc_mem || !im.code_mem || !im.cmd_mem || !im.staging[0] ||
      !im.staging[1] || !im.staging[2]) {
    im.error = "staging alloc failed";
    return false;
  }
  uint8_t* desc = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(im.desc_mem));
  std::memset(desc, 0, 0x1000);  // card zera descritores
  DkImageView tex_view;
  dkImageViewDefaults(&tex_view, &im.tex_image);
  dkImageDescriptorInitialize(
      reinterpret_cast<DkImageDescriptor*>(desc), &tex_view, false, false);
  DkSampler sampler;
  dkSamplerDefaults(&sampler);
  sampler.minFilter = DkFilter_Nearest;
  sampler.magFilter = DkFilter_Nearest;
  sampler.wrapMode[0] = DkWrapMode_ClampToEdge;
  sampler.wrapMode[1] = DkWrapMode_ClampToEdge;
  sampler.wrapMode[2] = DkWrapMode_ClampToEdge;
  dkSamplerDescriptorInitialize(
      reinterpret_cast<DkSamplerDescriptor*>(desc + 0x100), &sampler);
  // Shaders embutidos (uam): copia p/ code mem alinhado 0x100.
  uint8_t* code = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(im.code_mem));
  using namespace deko3d_sink_shaders;
  std::memcpy(code, k_gs_sink_vsh, k_gs_sink_vsh_size);
  const uint32_t fsh_off = align_up(k_gs_sink_vsh_size, DK_SHADER_CODE_ALIGNMENT);
  std::memcpy(code + fsh_off, k_gs_sink_fsh, k_gs_sink_fsh_size);
  const uint32_t fsh1_off =
      align_up(fsh_off + k_gs_sink_fsh_size, DK_SHADER_CODE_ALIGNMENT);
  std::memcpy(code + fsh1_off, k_gs_sink_fsh_single,
              k_gs_sink_fsh_single_size);
  DkShaderMaker shader_maker;
  dkShaderMakerDefaults(&shader_maker, im.code_mem, 0);
  dkShaderInitialize(&im.vsh, &shader_maker);
  dkShaderMakerDefaults(&shader_maker, im.code_mem, fsh_off);
  dkShaderInitialize(&im.fsh, &shader_maker);
  dkShaderMakerDefaults(&shader_maker, im.code_mem, fsh1_off);
  dkShaderInitialize(&im.fsh_single, &shader_maker);
  if (!dkShaderIsValid(&im.vsh) || !dkShaderIsValid(&im.fsh) ||
      !dkShaderIsValid(&im.fsh_single)) {
    im.error = "shader invalid";
    return false;
  }
  DkCmdBufMaker cmd_maker;
  dkCmdBufMakerDefaults(&cmd_maker, im.device);
  im.cmdbuf = dkCmdBufCreate(&cmd_maker);
  if (!im.cmdbuf) { im.error = "cmdbuf create failed"; return false; }

  // Bring-up em estagios (log zemb gpu5: 1o submit morreu e o
  // fault envenenou a fila do present, jogo fechou). Prova antes
  // de qualquer tier: 1 fence vazio, 2 clear+readback, 3 draw
  // single-FS+readback verificado. Falha = init false, tiers OFF,
  // CPU segue; estagio fica em stats.bringup p/ o log nomear.
  {
    // Log 8tkg (gpu6): bringup2 clear deu fence timeout na fila
    // PROPRIA (2a fila Graphics|Compute no device do present) e o
    // fault envenenou o device: present staging fence timeout,
    // fallback framebuffer FAILED, presents skipped, tela preta.
    // Correcao: fila COMPARTILHADA do present sob submit_mutex
    // (padrao provado do card), slot de comando e fence proprios
    // por estagio (nada de reuso imediato cmd_mem/fence), timeout
    // de bring-up 1s (boot, clock baixo) -- watchdog de batch
    // segue 100ms. GPU so liga por padrao apos bringup=3 provado
    // no Switch (default OFF, opt-in gs_gpu_on no recomp).
    auto stage_submit = [&](DkCmdList list, uint32_t slot) {
      {
        std::unique_lock<std::mutex> lock;
        if (!im.own_queue_created && im.submit_mutex)
          lock = std::unique_lock<std::mutex>(*im.submit_mutex);
        dkQueueSubmitCommands(im.queue, list);
        dkQueueSignalFence(im.queue, &im.fences[slot], true);
        im.fence_used[slot] = true;
        dkQueueFlush(im.queue);
      }
      return im.wait_fence(slot, 1000000000ll) &&
             !dkQueueIsInErrorState(im.queue);
    };
    uint8_t* staging =
        static_cast<uint8_t*>(dkMemBlockGetCpuAddr(im.staging[0]));
    const DkGpuAddr staging_gpu = dkMemBlockGetGpuAddr(im.staging[0]);
    DkImageView color_view;
    dkImageViewDefaults(&color_view, &im.rt_color);
    const DkImageRect rect{0, 0, 0, 640, 448, 1};
    // Copy dst na BASE do staging (padrao provado present/card;
    // auditoria 8tkg: offset 256-aligned fora da base e desvio).
    const DkCopyBuf buf{staging_gpu, 0, 0};  // tight: padrao present
    uint32_t* px = reinterpret_cast<uint32_t*>(staging);
    // Estagio 1: fence vazio.
    dkCmdBufClear(im.cmdbuf);
    dkCmdBufAddMemory(im.cmdbuf, im.cmd_mem, 0, kCmdSlotBytes);
    if (!stage_submit(dkCmdBufFinishList(im.cmdbuf), 0)) {
      im.error = "bringup1 fence"; return false;
    }
    im.stats.bringup = 1;
    // Estagio 2: clear magenta + readback.
    px[0] = 0;
    dkCmdBufClear(im.cmdbuf);
    dkCmdBufAddMemory(im.cmdbuf, im.cmd_mem, kCmdSlotBytes, kCmdSlotBytes);
    dkCmdBufBindRenderTarget(im.cmdbuf, &color_view, nullptr);
    const DkScissor sc{0, 0, 640, 448};
    const DkViewport vp0{0, 0, 640, 448, 0, 1};
    dkCmdBufSetViewports(im.cmdbuf, 0, &vp0, 1);
    dkCmdBufSetScissors(im.cmdbuf, 0, &sc, 1);
    // State completo bound antes do clear (card nunca da clear
    // sem state; auditoria 8tkg suspeito 2).
    DkRasterizerState raster0; dkRasterizerStateDefaults(&raster0);
    raster0.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(im.cmdbuf, &raster0);
    DkColorState cs0; dkColorStateDefaults(&cs0);
    dkCmdBufBindColorState(im.cmdbuf, &cs0);
    DkColorWriteState cw0; dkColorWriteStateDefaults(&cw0);
    dkCmdBufBindColorWriteState(im.cmdbuf, &cw0);
    DkDepthStencilState ds0; dkDepthStencilStateDefaults(&ds0);
    ds0.depthTestEnable = false; ds0.depthWriteEnable = false;
    dkCmdBufBindDepthStencilState(im.cmdbuf, &ds0);
    dkCmdBufClearColorFloat(im.cmdbuf, 0, DkColorMask_RGBA, 1, 0, 1, 1);
    dkCmdBufBarrier(im.cmdbuf, DkBarrier_Full,
                    DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader |
                        DkInvalidateFlags_Image |
                        DkInvalidateFlags_Descriptors |
                        DkInvalidateFlags_Zcull);
    dkCmdBufCopyImageToBuffer(im.cmdbuf, &color_view, &rect, &buf, 0);
    if (!stage_submit(dkCmdBufFinishList(im.cmdbuf), 1) ||
        px[0] != 0xFFFF00FFu) {
      im.error = "bringup2 clear"; return false;
    }
    im.stats.bringup = 2;
    // Estagio 3: draw quad verde single-FS + readback.
    Vertex* verts = reinterpret_cast<Vertex*>(staging + kOffVertex);
    const Vertex quad[6] = {
        {0, 0, 0xFF00FF00u, 0, 0, 0, 0}, {640, 0, 0xFF00FF00u, 0, 0, 0, 0},
        {0, 448, 0xFF00FF00u, 0, 0, 0, 0}, {640, 0, 0xFF00FF00u, 0, 0, 0, 0},
        {640, 448, 0xFF00FF00u, 0, 0, 0, 0}, {0, 448, 0xFF00FF00u, 0, 0, 0, 0}};
    std::memcpy(verts, quad, sizeof(quad));
    Params params{};
    params.transform[0] = 2.0f / 640; params.transform[1] = -2.0f / 448;
    params.transform[2] = -1; params.transform[3] = 1;
    params.tex[0] = 1; params.tex[1] = 1;
    params.state[2] = 2 | (1u << 8);  // base=1 k=0
    std::memcpy(staging + kOffUniform, &params, sizeof(params));
    px[0] = 0;
    dkCmdBufClear(im.cmdbuf);
    dkCmdBufAddMemory(im.cmdbuf, im.cmd_mem, 2 * kCmdSlotBytes,
                      kCmdSlotBytes);
    dkCmdBufBarrier(im.cmdbuf, DkBarrier_Full,
                    DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader |
                        DkInvalidateFlags_Image |
                        DkInvalidateFlags_Descriptors |
                        DkInvalidateFlags_Zcull);
    dkCmdBufBindRenderTarget(im.cmdbuf, &color_view, nullptr);
    const DkViewport vp{0, 0, 640, 448, 0, 1};
    dkCmdBufSetViewports(im.cmdbuf, 0, &vp, 1);
    dkCmdBufSetScissors(im.cmdbuf, 0, &sc, 1);
    DkRasterizerState raster; dkRasterizerStateDefaults(&raster);
    raster.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(im.cmdbuf, &raster);
    DkColorState cs; dkColorStateDefaults(&cs);
    dkCmdBufBindColorState(im.cmdbuf, &cs);
    DkColorWriteState cw; dkColorWriteStateDefaults(&cw);
    dkCmdBufBindColorWriteState(im.cmdbuf, &cw);
    DkDepthStencilState ds; dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = false; ds.depthWriteEnable = false;
    dkCmdBufBindDepthStencilState(im.cmdbuf, &ds);
    const DkShader* shaders[] = {&im.vsh, &im.fsh_single};
    dkCmdBufBindShaders(im.cmdbuf, DkStageFlag_GraphicsMask, shaders, 2);
    const DkBufExtents uniform{staging_gpu + kOffUniform, 256};
    dkCmdBufBindUniformBuffers(im.cmdbuf, DkStage_Vertex, 0, &uniform, 1);
    dkCmdBufBindUniformBuffers(im.cmdbuf, DkStage_Fragment, 0, &uniform, 1);
    const DkGpuAddr desc_gpu = dkMemBlockGetGpuAddr(im.desc_mem);
    dkCmdBufBindImageDescriptorSet(im.cmdbuf, desc_gpu, 1);
    dkCmdBufBindSamplerDescriptorSet(im.cmdbuf, desc_gpu + 0x100, 1);
    dkCmdBufBindTexture(im.cmdbuf, DkStage_Fragment, 0,
                        dkMakeTextureHandle(0, 0));
    const DkVtxAttribState attribs[3] = {
        {0, 0, 0, DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
        {0, 0, 8, DkVtxAttribSize_1x32, DkVtxAttribType_Uint, 0},
        {0, 0, 12, DkVtxAttribSize_4x32, DkVtxAttribType_Float, 0}};
    dkCmdBufBindVtxAttribState(im.cmdbuf, attribs, 3);
    const DkVtxBufferState vtx_state{sizeof(Vertex), 0};
    dkCmdBufBindVtxBufferState(im.cmdbuf, &vtx_state, 1);
    dkCmdBufBindVtxBuffer(im.cmdbuf, 0, staging_gpu + kOffVertex, 256);
    dkCmdBufDraw(im.cmdbuf, DkPrimitive_Triangles, 6, 1, 0, 0);
    dkCmdBufBarrier(im.cmdbuf, DkBarrier_Full,
                    DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader |
                        DkInvalidateFlags_Image |
                        DkInvalidateFlags_Descriptors |
                        DkInvalidateFlags_Zcull);
    dkCmdBufCopyImageToBuffer(im.cmdbuf, &color_view, &rect, &buf, 0);
    if (!stage_submit(dkCmdBufFinishList(im.cmdbuf), 2) ||
        px[0] != 0xFF00FF00u) {
      im.error = "bringup3 draw"; return false;
    }
    // Estagio 4 (Texture First, GPT RT4): upload de textura +
    // fence + bind + quad amostrado verificado, nos recursos
    // REAIS do sink (tex_image/descritor/shader single). O
    // caminho texturizado nunca executou no Switch (tex_kb=0
    // em rt2/rt3: recusas antes do upload); sem esta prova o
    // 1o T3 seria o teste. Falha = init false, tiers OFF, CPU.
    {
      uint32_t* tex_px =
          reinterpret_cast<uint32_t*>(staging + kOffTex);
      for (int i = 0; i < 64 * 64; ++i) tex_px[i] = 0xFF00FFFFu;
      DkImageView tex_view;
      dkImageViewDefaults(&tex_view, &im.tex_image);
      const DkImageRect tex_rect{0, 0, 0, 64, 64, 1};
      const DkCopyBuf tex_buf{staging_gpu + kOffTex, 0, 0};
      dkCmdBufClear(im.cmdbuf);
      dkCmdBufAddMemory(im.cmdbuf, im.cmd_mem, 0, kCmdSlotBytes);
      dkCmdBufBarrier(im.cmdbuf, DkBarrier_Full,
                      DkInvalidateFlags_L2Cache |
                          DkInvalidateFlags_Shader |
                          DkInvalidateFlags_Image |
                          DkInvalidateFlags_Descriptors |
                          DkInvalidateFlags_Zcull);
      dkCmdBufCopyBufferToImage(im.cmdbuf, &tex_buf, &tex_view,
                                &tex_rect, 0);
      if (!stage_submit(dkCmdBufFinishList(im.cmdbuf), 0)) {
        im.error = "bringup4 tex upload fence"; return false;
      }
      // Quad amostrado: DECAL+tcc, UV 0..64, cor vertice branca.
      const Vertex tquad[6] = {
          {0, 0, 0xFFFFFFFFu, 0, 0, 0, 0},
          {640, 0, 0xFFFFFFFFu, 0, 64, 0, 0},
          {0, 448, 0xFFFFFFFFu, 0, 0, 64, 0},
          {640, 0, 0xFFFFFFFFu, 0, 64, 0, 0},
          {640, 448, 0xFFFFFFFFu, 0, 64, 64, 0},
          {0, 448, 0xFFFFFFFFu, 0, 0, 64, 0}};
      std::memcpy(verts, tquad, sizeof(tquad));
      Params tparams{};
      tparams.transform[0] = 2.0f / 640;
      tparams.transform[1] = -2.0f / 448;
      tparams.transform[2] = -1; tparams.transform[3] = 1;
      tparams.tex[0] = 64; tparams.tex[1] = 64;
      tparams.state[0] = 1u | (1u << 8) | (1u << 16);  // DECAL tcc tex
      tparams.state[2] = 2 | (1u << 8);
      std::memcpy(staging + kOffUniform, &tparams, sizeof(tparams));
      px[0] = 0;
      dkCmdBufClear(im.cmdbuf);
      dkCmdBufAddMemory(im.cmdbuf, im.cmd_mem, kCmdSlotBytes,
                        kCmdSlotBytes);
      dkCmdBufBarrier(im.cmdbuf, DkBarrier_Full,
                      DkInvalidateFlags_L2Cache |
                          DkInvalidateFlags_Shader |
                          DkInvalidateFlags_Image |
                          DkInvalidateFlags_Descriptors |
                          DkInvalidateFlags_Zcull);
      dkCmdBufBindRenderTarget(im.cmdbuf, &color_view, nullptr);
      dkCmdBufSetViewports(im.cmdbuf, 0, &vp, 1);
      dkCmdBufSetScissors(im.cmdbuf, 0, &sc, 1);
      dkCmdBufBindRasterizerState(im.cmdbuf, &raster);
      dkCmdBufBindColorState(im.cmdbuf, &cs);
      dkCmdBufBindColorWriteState(im.cmdbuf, &cw);
      dkCmdBufBindDepthStencilState(im.cmdbuf, &ds);
      dkCmdBufBindShaders(im.cmdbuf, DkStageFlag_GraphicsMask,
                          shaders, 2);
      dkCmdBufBindUniformBuffers(im.cmdbuf, DkStage_Vertex, 0,
                                 &uniform, 1);
      dkCmdBufBindUniformBuffers(im.cmdbuf, DkStage_Fragment, 0,
                                 &uniform, 1);
      dkCmdBufBindImageDescriptorSet(im.cmdbuf, desc_gpu, 1);
      dkCmdBufBindSamplerDescriptorSet(im.cmdbuf, desc_gpu + 0x100, 1);
      dkCmdBufBindTexture(im.cmdbuf, DkStage_Fragment, 0,
                          dkMakeTextureHandle(0, 0));
      dkCmdBufBindVtxAttribState(im.cmdbuf, attribs, 3);
      dkCmdBufBindVtxBufferState(im.cmdbuf, &vtx_state, 1);
      dkCmdBufBindVtxBuffer(im.cmdbuf, 0, staging_gpu + kOffVertex,
                            256);
      dkCmdBufDraw(im.cmdbuf, DkPrimitive_Triangles, 6, 1, 0, 0);
      dkCmdBufBarrier(im.cmdbuf, DkBarrier_Full,
                      DkInvalidateFlags_L2Cache |
                          DkInvalidateFlags_Shader |
                          DkInvalidateFlags_Image |
                          DkInvalidateFlags_Descriptors |
                          DkInvalidateFlags_Zcull);
      dkCmdBufCopyImageToBuffer(im.cmdbuf, &color_view, &rect, &buf, 0);
      if (!stage_submit(dkCmdBufFinishList(im.cmdbuf), 1) ||
          px[0] != 0xFF00FFFFu) {
        im.error = "bringup4 tex bind quad"; return false;
      }
    }
    im.stats.bringup = 3;
  }
  im.stats.ready = true;
  im.error = "ok";
  return true;
}

const char* Deko3dSink::last_error() const { return impl_->error; }
bool Deko3dSink::ready() const { return impl_->stats.ready; }
const Deko3dSinkStats& Deko3dSink::stats() const { return impl_->stats; }

int Deko3dSink::format_stats(char* buf, int size) const {
  const Deko3dSinkStats& s = impl_->stats;
  return std::snprintf(
      buf, size_t(size),
      "GS-GPU-SINK ready=%d dead=%d ownq=%d bringup=%d submits=%llu tris=%llu "
      "seed_kb=%llu seed_skip=%llu readback_kb=%llu tex_kb=%llu submit_us=%llu "
      "wait_us=%llu wait_max_us=%llu refuse_small=%llu refuse_z32=%llu refuse_blend=%llu "
      "refuse_tex=%llu refuse_textoobig=%llu/%llu refuse_texpsm=%llu/%llu "
      "refuse_dead=%llu refuse_notready=%llu refuse_tier=%llu "
      "refuse_tiergate=%llu/%llu refuse_clamp=%llu/%llu "
      "refuse_spritealign=%llu/%llu refuse_blendreal=%llu/%llu "
      "refuse_small_prims=%llu refuse_alias=%llu/%llu "
      "batches=%llu agg=%llu segs=%llu epoch_seed=%llu strips=%llu hits=%llu "
      "mat=%llu def_batches=%llu inval=%llu keychg=%llu lost=%llu/%llu "
      "seed_us=%llu rb_us=%llu merge_us=%llu mat_max_us=%llu tex_hit=%llu "
      "tex_dec=%llu tex_up=%llu wait_n=%llu mat_us=%llu epoch=%llu "
      "barrier_skip=%llu direct=%llu/%llu refuse_feedback=%llu/%llu",
      s.ready ? 1 : 0, s.dead ? 1 : 0,
      impl_->own_queue_created ? 1 : 0, s.bringup,
      (unsigned long long)s.submits, (unsigned long long)s.submit_tris,
      (unsigned long long)(s.seed_bytes / 1024),
      (unsigned long long)s.seed_skipped,
      (unsigned long long)(s.readback_bytes / 1024),
      (unsigned long long)(s.tex_upload_bytes / 1024),
      (unsigned long long)s.submit_us, (unsigned long long)s.wait_us,
      (unsigned long long)s.wait_max_us,
      (unsigned long long)s.refusals[int(GpuSinkRefusal::SmallBatch)],
      (unsigned long long)s.refusals[int(GpuSinkRefusal::Z32)],
      (unsigned long long)(s.refusals[int(GpuSinkRefusal::BlendEquation)] +
                           s.refusals[int(GpuSinkRefusal::BlendPabe)] +
                           s.refusals[int(GpuSinkRefusal::BlendWrap)]),
      (unsigned long long)(s.refusals[int(GpuSinkRefusal::TexTooBig)] +
                           s.refusals[int(GpuSinkRefusal::TexPsm)]),
      (unsigned long long)s.refusals[int(GpuSinkRefusal::TexTooBig)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::TexTooBig)],
      (unsigned long long)s.refusals[int(GpuSinkRefusal::TexPsm)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::TexPsm)],
      (unsigned long long)s.refusals[int(GpuSinkRefusal::Dead)],
      (unsigned long long)s.refusals[int(GpuSinkRefusal::NotReady)],
      (unsigned long long)(s.refusals[int(GpuSinkRefusal::TierGate)] +
                           s.refusals[int(GpuSinkRefusal::ClampMode)] +
                           s.refusals[int(GpuSinkRefusal::SpriteAlign)] +
                           s.refusals[int(GpuSinkRefusal::BlendReal)]),
      (unsigned long long)s.refusals[int(GpuSinkRefusal::TierGate)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::TierGate)],
      (unsigned long long)s.refusals[int(GpuSinkRefusal::ClampMode)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::ClampMode)],
      (unsigned long long)s.refusals[int(GpuSinkRefusal::SpriteAlign)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::SpriteAlign)],
      (unsigned long long)s.refusals[int(GpuSinkRefusal::BlendReal)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::BlendReal)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::SmallBatch)],
      (unsigned long long)s.refusals[int(GpuSinkRefusal::FbZAlias)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::FbZAlias)],
      (unsigned long long)s.batches_accepted,
      (unsigned long long)s.agg_flushes,
      (unsigned long long)s.agg_segments,
      (unsigned long long)s.epoch_seeds,
      (unsigned long long)s.seed_strips,
      (unsigned long long)s.resident_hits,
      (unsigned long long)s.materializes,
      (unsigned long long)s.deferred_batches,
      (unsigned long long)s.invalidations,
      (unsigned long long)s.key_changes,
      (unsigned long long)s.lost_batches,
      (unsigned long long)s.lost_tris,
      (unsigned long long)s.seed_us,
      (unsigned long long)s.readback_us,
      (unsigned long long)s.merge_us,
      (unsigned long long)s.materialize_max_us,
      (unsigned long long)impl_->tex_cache_hits,
      (unsigned long long)s.tex_decodes,
      (unsigned long long)s.tex_uploads,
      (unsigned long long)s.wait_n,
      (unsigned long long)s.materialize_us,
      (unsigned long long)impl_->rt.epoch,
      (unsigned long long)s.barrier_skips,
      (unsigned long long)s.direct_presents,
      (unsigned long long)s.direct_fallbacks,
      (unsigned long long)s.refusals[int(GpuSinkRefusal::Feedback)],
      (unsigned long long)s.refusal_prims[int(GpuSinkRefusal::Feedback)]);
}

// Chave da textura p/ agregado/cache: campos que mudam o texel
// decodificado + hash da CLUT quando indexada. Conteudo da VRAM
// sob a mesma chave so muda via barreira CpuPrim/Xfer (que
// invalida o cache) ou caminho legado (idem).
static uint64_t tex_key_of(const GpuDrawPlan& plan, const Clut* clut,
                           const uint32_t* vram_words) {
  const auto& t = plan.texture;
  uint64_t h = 1469598103934665603ull;
  auto mix = [&h](uint64_t v) {
    h ^= v;
    h *= 1099511628211ull;
  };
  mix(t.tex0.tbp0); mix(t.tex0.tbw); mix(t.tex0.psm);
  mix(t.tex0.tw); mix(t.tex0.th);
  // tfx/tcc/clamp sao por segmento (shader); cbp nao muda o
  // texel com snapshot CLUT: fora da chave (falso miss rt6).
  mix(t.tex0.cpsm); mix(t.tex0.csa);
  mix(uint32_t(t.crop_x)); mix(uint32_t(t.crop_y));
  mix(uint32_t(t.upload_w())); mix(uint32_t(t.upload_h()));
  mix(t.texa.ta0); mix(t.texa.ta1); mix(t.texa.aem ? 1 : 0);
  mix(t.alpha_ff ? 1 : 0);
  if (clut) {
    // So entradas usadas: T4/T4H 16 do CSA, T8/T8H 256.
    // Hash das 512 invalidava por paleta vizinha (log 4hrq
    // tex_dec=754 p/ 776 submits).
    const uint32_t psm = t.tex0.psm;
    if (psm == sw::PSMT4 || psm == sw::PSMT4HL || psm == sw::PSMT4HH) {
      const uint32_t csa_eff =
          (t.tex0.cpsm == 0) ? (t.tex0.csa & 15u) : (t.tex0.csa & 31u);
      for (uint32_t i = 0; i < 16; ++i)
        mix(clut->e[(csa_eff * 16u + i) & 511u]);
    } else {
      for (int i = 0; i < 256; ++i) mix(clut->e[i]);
    }
  }
  // Conteudo da fonte: cache sobrevive a barreira/replay/epoch
  // (log qhgu tex_hit=0, upload 4MB/submit); conteudo mudou =
  // chave mudou = re-decode. Nunca hit velho.
  mix(gpu_tex_content_hash(vram_words, t));
  return h;
}

// Aceita o plano no agregado do RT residente. None = aceito
// (materializa na barreira real); outro = recusa contada pelo
// chamador e replay CPU deste batch (dirty anterior ja foi
// materializado se a recusa exigiu troca de chave/flush).
GpuSinkRefusal Deko3dSink::Impl::add_plan(const GpuDrawPlan& plan,
                                          const Clut* clut) {
  if (!stats.ready) return GpuSinkRefusal::NotReady;
  if (stats.dead) return GpuSinkRefusal::Dead;
  const GpuSinkRefusal valid = gpu_plan_validate(plan);
  if (valid != GpuSinkRefusal::None) return valid;
  const bool indexed = plan.texture.present &&
      (plan.texture.tex0.psm == sw::PSMT8 ||
       plan.texture.tex0.psm == sw::PSMT8H ||
       plan.texture.tex0.psm == sw::PSMT4 ||
       plan.texture.tex0.psm == sw::PSMT4HL ||
       plan.texture.tex0.psm == sw::PSMT4HH);
  if (indexed && !clut) return GpuSinkRefusal::TexPsm;

  const int fb_w = int(std::max<uint32_t>(1, plan.fbw)) * 64;
  const int rx0 = std::max({plan.bx0, plan.scissor.x0, 0});
  const int ry0 = std::max({plan.by0, plan.scissor.y0, 0});
  const int rx1 = std::min({plan.bx1, plan.scissor.x1, fb_w});
  const int ry1 = std::min(plan.by1, plan.scissor.y1);
  if (rx1 <= rx0 || ry1 <= ry0) {
    ++stats.empty_scissor;
    return GpuSinkRefusal::BboxOutsideFb;  // nada a desenhar
  }
  // RT em coords do FB (pixel GS = pixel RT): FB maior que o RT
  // alocado recusa contado, nunca desenha clipado errado.
  if (fb_w > kGpuRtMaxW || ry1 > kGpuRtMaxH)
    return GpuSinkRefusal::BboxTooBig;
  const GpuRect region{rx0, ry0, rx1, ry1};
  const bool use_z = gpu_plan_depth_needed(plan);
  const bool seed_color =
      gpu_plan_seed_color_needed(plan, rx0, ry0, rx1, ry1);
  // zwrite exige seed de depth nos subrects: merge devolve a
  // bbox inteira e pixel nao coberto pelo tri tem que voltar
  // com o Z da VRAM, nao com lixo do RT (ALWAYS+escrita sem
  // seed corrompia Z fora da cobertura). Full-cover dispensa.
  const bool full_cover =
      gpu_plan_full_cover_quad(plan, rx0, ry0, rx1, ry1);
  const bool seed_depth =
      gpu_plan_seed_depth_needed(plan, rx0, ry0, rx1, ry1) ||
      (plan.zwrite && !full_cover);
  const bool depth_ensured = seed_depth || (plan.zwrite && full_cover);
  if (!seed_color) ++stats.seed_skipped;
  // Sub-retangulos = bboxes dos tris n regiao. Seed/merge/hit
  // so neles (log 02rt: uniao fullscreen p/ ~20 tris). Muitos
  // tris ou soma >= regiao: um retangulo so (mesmo custo).
  std::vector<GpuRect> subrects;
  if (plan.tris.size() > 256) {
    subrects.push_back(region);
  } else {
    for (const auto& tri : plan.tris) {
      float mnx = tri[0].x, mxx = tri[0].x;
      float mny = tri[0].y, mxy = tri[0].y;
      for (int i = 1; i < 3; ++i) {
        mnx = std::min(mnx, tri[i].x); mxx = std::max(mxx, tri[i].x);
        mny = std::min(mny, tri[i].y); mxy = std::max(mxy, tri[i].y);
      }
      const GpuRect r{std::max(rx0, int(std::floor(mnx))),
                      std::max(ry0, int(std::floor(mny))),
                      std::min(rx1, int(std::ceil(mxx))),
                      std::min(ry1, int(std::ceil(mxy)))};
      gpu_rects_add(subrects, r, 64);
    }
    if (subrects.empty() ||
        gpu_rects_area(subrects) >= region.area()) {
      subrects.clear();
      subrects.push_back(region);
    }
  }
  const int64_t useful_px =
      std::min(region.area(), gpu_rects_area(subrects));

  // Feedback: footprint da textura x dirty do RT (incl. pend)
  // e x bbox do proprio batch. Cruzou = decode snapshot !=
  // amostra CPU prim a prim: recusa contado, core materializa
  // e replaya CPU. Nao cruzou = decode da VRAM e o texel certo
  // (log qhgu rej_feedback=530226 era recusa dura no classifier).
  if (plan.texture.present) {
    uint32_t flo, fhi;
    gpu_tex_footprint_pages(plan.texture, flo, fhi);
    // Paginas com stride/altura do dono do retangulo (rt6 usava
    // rt.fbw stale p/ o plano e altura 32 p/ todo PSM).
    auto rect_pages_hit = [&](const std::vector<GpuRect>& rects,
                              uint32_t base, uint32_t fbw,
                              uint32_t psm) {
      const int ph = (psm == sw::PSMCT16 || psm == sw::PSMCT16S ||
                      psm == sw::PSMZ16 || psm == sw::PSMZ16S)
                         ? 64 : 32;
      for (const GpuRect& r : rects) {
        const uint32_t lo = base +
            uint32_t(std::max(0, r.y0) / ph) *
                std::max<uint32_t>(1, fbw) +
            uint32_t(std::max(0, r.x0) >> 6);
        const uint32_t hi = base +
            uint32_t(std::max(0, r.y1 - 1) / ph) *
                std::max<uint32_t>(1, fbw) +
            uint32_t(std::max(0, r.x1 - 1) >> 6) + 1;
        if (flo < hi && lo < fhi) return true;
      }
      return false;
    };
    bool fb_hit = rect_pages_hit(subrects, plan.fbp, plan.fbw,
                                 plan.frame_psm) ||
                  rect_pages_hit(subrects, plan.zbp, plan.fbw,
                                 plan.zpsm);
    if (!fb_hit && rt.key_valid)
      fb_hit = rect_pages_hit(rt.dirty_rects, rt.fbp, rt.fbw,
                              rt.frame_psm) ||
               rect_pages_hit(rt.dirty_z_rects, rt.zbp, rt.fbw,
                              rt.zpsm);
    if (!fb_hit && rt.key_valid)
      for (const Seg& sg : pend_segs)
        if (rect_pages_hit(sg.subrects, rt.fbp, rt.fbw,
                           rt.frame_psm) ||
            rect_pages_hit(sg.subrects, rt.zbp, rt.fbw, rt.zpsm)) {
          fb_hit = true; break;
        }
    if (fb_hit) return GpuSinkRefusal::Feedback;
  }
  // Hit residente: chave igual e subrects ja validos (epoch +
  // agregado pendente, que semeia/cobre ao flushar). Hit nao paga
  // seed/readback/fence: limiar de batch pequeno nao se aplica.
  const bool key_ok = rt.key_matches(plan.fbp, plan.fbw, plan.zbp,
                                     plan.zpsm, plan.frame_psm);
  bool hit = key_ok;
  if (hit && (seed_color || seed_depth)) {
    std::vector<GpuRect> eff_color = rt.color_valid_rects;
    std::vector<GpuRect> eff_depth = rt.depth_valid_rects;
    for (const Seg& sg : pend_segs)
      for (const GpuRect& r : sg.subrects) {
        gpu_rects_add(eff_color, r, 256);
        if (sg.depth_ensured) gpu_rects_add(eff_depth, r, 256);
      }
    for (const GpuRect& r : subrects) {
      if (seed_color && !gpu_rects_cover(eff_color, r)) hit = false;
      if (seed_depth && !gpu_rects_cover(eff_depth, r)) hit = false;
    }
  }
  // Batch pequeno dentro de epoch vivo com dirty pendente tambem
  // agrega: o readback ja e devido e recusar forcaria
  // materializar+invalidar antes do replay CPU (ordem de prim).
  // Limiar sobre a area util (subrects), nao a uniao fullscreen:
  // seed/merge agora custam a soma das bboxes.
  // rt7: com dirty residente, recusar custa materializar+
  // invalidar+replay (ordem) e mata a residencia seguinte;
  // aceitar batch pequeno no agregado e mais barato mesmo com
  // troca de chave (materializa o velho do mesmo jeito).
  // Log 4hrq: refuse_small=19531, replay=40445 prims.
  if (!hit && dirty_batches == 0 && !key_ok &&
      !gpu_plan_worth_gpu(plan, useful_px))
    return GpuSinkRefusal::SmallBatch;

  // Troca de chave completa do epoch: materializa o epoch velho
  // (readback diferido) antes de comecar o novo. Falha = sink
  // morto, batch novo recusa e replaya; velho conta lost_*.
  if (!key_ok) {
    if (rt.key_valid) {
      ++stats.key_changes;
      if (!materialize(false)) return GpuSinkRefusal::Dead;
      // Cache de textura fica: chave tem hash de conteudo da
      // fonte, merge/feedback que escreveu a regiao muda a
      // chave do proximo plano (nunca hit velho).
    }
    rt.begin_epoch(plan.fbp, plan.fbw, plan.zbp, plan.zpsm,
                   plan.frame_psm);
  }

  // Caps do agregado: tris (staging de vertices), segmentos
  // (uniforms) e textura unica por submit. Flush nao espera
  // fence nem materializa: so submete o draw agregado.
  const uint64_t tkey =
      plan.texture.present ? tex_key_of(plan, clut, vram.data()) : 0;
  if (!pend_segs.empty() &&
      (pend_segs.size() >= kAggMaxSegs ||
       pend_tris + plan.tris.size() > kGpuPlanMaxTris ||
       (pend_tex_present && plan.texture.present &&
        pend_tex_key != tkey))) {
    if (!flush_aggregate()) return GpuSinkRefusal::Dead;
  }

  // Textura: decode com cache (mesma chave = mesmo texel ate a
  // proxima barreira que invalida). Upload no flush, idem cache.
  int tex_w = 1, tex_h = 1;
  if (plan.texture.present) {
    tex_w = plan.texture.width();
    tex_h = plan.texture.height();
    if (TexEntry* e = tex_find(tkey)) {
      ++tex_cache_hits;
      e->last_use = ++tex_clock;
    } else {
      static const Clut kEmptyClut{};
      ++stats.tex_decodes;
      TexEntry ne;
      ne.key = tkey;
      ne.pixels = gpu_decode_texture(vram, plan.texture,
                                     clut ? *clut : kEmptyClut);
      ne.last_use = ++tex_clock;
      tex_cache.push_back(std::move(ne));
      // Teto entradas E bytes: atlas 512x1024 decodificado = 2MB,
      // 8 entradas sem teto de bytes = ate 32MB de cache.
      auto cache_px = [&] {
        size_t n = 0;
        for (const TexEntry& e : tex_cache) n += e.pixels.size();
        return n;
      };
      // LRU respeita fence/epoch: nunca evicta a textura do
      // agregado pendente nem a ja subida p/ tex_image (bind
      // futuro sem re-upload depende dela; evictar forcaria
      // re-decode ou, pior, bind de textura recusada/velha).
      // Pin e no maximo 2 entradas: teto pode estourar so por
      // elas, nunca sem limite.
      while (tex_cache.size() > 1 &&
             (tex_cache.size() > 24 || cache_px() > 4u * 1024 * 1024)) {
        size_t lru = tex_cache.size();
        for (size_t i = 0; i < tex_cache.size(); ++i) {
          const uint64_t k = tex_cache[i].key;
          if (k == tkey) continue;
          if (pend_tex_present && k == pend_tex_key) continue;
          if (tex_uploaded && k == tex_uploaded_key) continue;
          if (lru == tex_cache.size() ||
              tex_cache[i].last_use < tex_cache[lru].last_use)
            lru = i;
        }
        if (lru == tex_cache.size()) break;  // so pins restam
        tex_cache.erase(tex_cache.begin() + int(lru));
      }
    }
    pend_tex_present = true;
    pend_tex_key = tkey;
    pend_tex_w = plan.texture.upload_w();
    pend_tex_h = plan.texture.upload_h();
  }

  // Runs de mesmo segmento viram draws com uniform proprio
  // (clamp/alpha/atest/z/scissor/tfx por prim, log qhgu: batch
  // nao quebra mais nesses campos). Plano legado sem tri_segs =
  // segmento unico sintetizado dos campos do plano.
  auto plan_seg = [&](size_t i) {
    if (i < plan.tri_segs.size()) return plan.tri_segs[i];
    GpuSegState g;
    const auto& t = plan.texture;
    g.clamp_reg = uint64_t(t.wrap_u) | (uint64_t(t.wrap_v) << 2) |
                  (uint64_t(t.clamp_min_u) << 4) |
                  (uint64_t(t.clamp_max_u) << 14) |
                  (uint64_t(t.clamp_min_v) << 24) |
                  (uint64_t(t.clamp_max_v) << 34);
    g.alpha_reg = plan.alpha_reg; g.fogcol = plan.fogcol;
    g.scissor = plan.scissor; g.abe = plan.abe;
    g.atest = plan.atest_keep; g.atest_func = plan.atest_func;
    g.atest_ref = plan.atest_ref;
    g.ztest = plan.ztest; g.zwrite = plan.zwrite;
    g.zfunc = plan.zfunc;
    g.tex_tfx = t.tex0.tfx; g.tex_tcc = t.tex0.tcc;
    return g;
  };
  for (size_t i0 = 0; i0 < plan.tris.size();) {
    const GpuSegState g = plan_seg(i0);
    size_t i1 = i0 + 1;
    while (i1 < plan.tris.size() && plan_seg(i1) == g) ++i1;
    // Caps do agregado no meio do plano segmentado: flush e
    // continua (textura re-apontada; upload cacheado nao repete).
    if (!pend_segs.empty() &&
        (pend_segs.size() >= kAggMaxSegs ||
         pend_tris + (i1 - i0) > kGpuPlanMaxTris)) {
      if (!flush_aggregate()) return GpuSinkRefusal::Dead;
      if (plan.texture.present) {
        pend_tex_present = true;
        pend_tex_key = tkey;
        pend_tex_w = plan.texture.upload_w();
        pend_tex_h = plan.texture.upload_h();
      }
    }
    // Regiao/subrects do run: bbox dos tris do run n scissor do
    // segmento n FB (seed/merge so onde este draw toca).
    int32_t ubx0 = rx1, uby0 = ry1, ubx1 = rx0, uby1 = ry0;
    std::vector<GpuRect> run_subs;
    for (size_t i = i0; i < i1; ++i) {
      float mnx = plan.tris[i][0].x, mxx = mnx;
      float mny = plan.tris[i][0].y, mxy = mny;
      for (int k = 1; k < 3; ++k) {
        mnx = std::min(mnx, plan.tris[i][k].x);
        mxx = std::max(mxx, plan.tris[i][k].x);
        mny = std::min(mny, plan.tris[i][k].y);
        mxy = std::max(mxy, plan.tris[i][k].y);
      }
      const GpuRect r{std::max({rx0, g.scissor.x0, int(std::floor(mnx))}),
                      std::max({ry0, g.scissor.y0, int(std::floor(mny))}),
                      std::min({rx1, g.scissor.x1, int(std::ceil(mxx))}),
                      std::min({ry1, g.scissor.y1, int(std::ceil(mxy))})};
      if (!r.empty()) {
        gpu_rects_add(run_subs, r, 64);
        ubx0 = std::min(ubx0, r.x0); uby0 = std::min(uby0, r.y0);
        ubx1 = std::max(ubx1, r.x1); uby1 = std::max(uby1, r.y1);
      }
    }
    if (run_subs.empty()) { i0 = i1; continue; }  // fora do scissor
    const GpuRect run_region{ubx0, uby0, ubx1, uby1};
    if (gpu_rects_area(run_subs) >= run_region.area()) {
      run_subs.clear();
      run_subs.push_back(run_region);
    }
    // Blend identidade desenha Src (gate provou); blend real so
    // chega pelo plano legado. Atest Keep = discard no shader.
    const bool blend_identity =
        g.abe && (g.alpha_reg & 3u) == ((g.alpha_reg >> 2) & 3u) &&
        ((g.alpha_reg >> 6) & 3u) == 0u;
    const bool draw_abe = g.abe && !blend_identity;
    Seg seg;
    seg.region = run_region;
    seg.subrects = std::move(run_subs);
    seg.abe = draw_abe;
    seg.use_z = g.zwrite || (g.ztest && g.zfunc != 1u);
    seg.zwrite = g.zwrite;
    seg.zfunc = g.zfunc;
    seg.seed_color = draw_abe || g.atest || !full_cover;
    seg.seed_depth = (seg.use_z &&
                      ((g.ztest && g.zfunc != 1u) || g.atest ||
                       !full_cover)) ||
                     (g.zwrite && !full_cover);
    seg.depth_ensured = seg.seed_depth || (g.zwrite && full_cover);
    seg.blend = draw_abe ? gpu_blend_state(g.alpha_reg)
                         : GpuBlendState{};
    seg.dual = draw_abe &&
        (seg.blend.dst_factor == GpuBlendFactor::Src1Alpha ||
         seg.blend.dst_factor == GpuBlendFactor::InvSrc1Alpha);
    seg.vtx_first = uint32_t(pend_verts.size());
    for (size_t i = i0; i < i1; ++i)
      for (const auto& v : plan.tris[i])
        pend_verts.push_back(Vertex{v.x, v.y, v.rgba,
                                    float(v.z & 0xFFFFFFu) / 16777216.0f,
                                    v.u, v.v, float(v.fog) / 255.0f});
    seg.vtx_count = uint32_t(pend_verts.size()) - seg.vtx_first;
    GpuTextureUpload clamp_tmp;
    gpu_clamp_decode(g.clamp_reg, clamp_tmp);
    Params params{};
    const float sx = 2.0f / float(fb_w);
    const float sy = 2.0f / float(kGpuRtMaxH);
    params.transform[0] = sx;
    params.transform[1] = config.origin_upper_left ? -sy : sy;
    params.transform[2] = -1.0f;
    params.transform[3] = config.origin_upper_left ? 1.0f : -1.0f;
    params.tex[0] = float(tex_w);
    params.tex[1] = float(tex_h);
    params.tex[2] = float(clamp_tmp.wrap_u);
    params.tex[3] = float(clamp_tmp.wrap_v);
    params.state[0] = uint32_t(g.tex_tfx & 3u) |
                      (g.tex_tcc ? 1u << 8 : 0u) |
                      (plan.texture.present ? 1u << 16 : 0u) |
                      (plan.fog_enable ? 1u << 24 : 0u);
    params.state[1] = g.fogcol;
    const int base = draw_abe ? seg.blend.src_coef_base : 1;
    const int kk = draw_abe ? seg.blend.src_coef_k : 0;
    params.state[2] = uint32_t(base + 1) | (uint32_t(kk + 1) << 8) |
                      (seg.blend.c_is_src_alpha ? 1u << 16 : 0u) |
                      (uint32_t(seg.blend.fix) << 24);
    params.state[3] = clamp_tmp.clamp_min_u |
                      (clamp_tmp.clamp_max_u << 10);
    params.pad[1] = float(clamp_tmp.clamp_min_v |
                          (clamp_tmp.clamp_max_v << 10));
    params.pad[0] = g.atest
        ? float((g.atest_func & 7u) | ((g.atest_ref & 0xFFu) << 8) |
                (1u << 16))
        : 0.0f;
    params.pad[2] = float(plan.texture.crop_x);
    params.pad[3] = float(plan.texture.crop_y);
    params.spr_u[0] = g.spr_u_acc; params.spr_u[1] = g.spr_u_step;
    params.spr_u[2] = g.spr_u_lo; params.spr_u[3] = g.spr_u_hi;
    params.spr_v0[0] = g.spr_v0; params.spr_v0[1] = g.spr_v_q0;
    params.spr_v0[2] = g.spr_v_r0; params.spr_v0[3] = g.spr_v_q;
    params.spr_v1[0] = g.spr_v_r; params.spr_v1[1] = g.spr_v_fh;
    params.spr_v1[2] = g.spr_v_lo; params.spr_v1[3] = g.spr_v_hi;
    params.spr_org[0] = g.spr_x0; params.spr_org[1] = g.spr_y0;
    params.spr_org[2] = g.spr_exact ? 1 : 0; params.spr_org[3] = 0;
    seg.params = params;
    pend_segs.push_back(std::move(seg));
    pend_tris += i1 - i0;
    i0 = i1;
  }
  ++dirty_batches;
  dirty_tris += plan.tris.size();
  ++stats.batches_accepted;
  if (hit) ++stats.resident_hits;
  return GpuSinkRefusal::None;
}

// Um submit GPU p/ todo o agregado: seed das faixas que faltam
// no epoch + upload de textura (cache) + N draws. NAO espera o
// fence proprio (fila ordena; materializacao/reciclagem de slot
// esperam com watchdog). false = sink morto, dirty vira lost_*.
bool Deko3dSink::Impl::flush_aggregate() {
  if (pend_segs.empty()) return !stats.dead;
  if (stats.dead) { account_lost(); return false; }
  const GpuFenceRingStep step = gpu_fence_ring_step(seq);
  const uint32_t slot = step.slot;
  // Fence ANTES de reciclar slot (staging/cmd): nunca reescrever
  // memoria que a GPU ainda pode ler.
  if (step.wait_fence && !wait_fence(slot)) {
    kill("deko3d sink fence timeout (slot recycle)");
    return false;
  }
  if (dkQueueIsInErrorState(queue)) {
    kill("deko3d sink queue error");
    return false;
  }
  const auto t_submit = Clock::now();
  uint8_t* staging =
      static_cast<uint8_t*>(dkMemBlockGetCpuAddr(this->staging[slot]));
  const DkGpuAddr staging_gpu = dkMemBlockGetGpuAddr(this->staging[slot]);
  // Seed: so subrects fora do valido do epoch (lista, nao uniao:
  // epoch novo semeia as bboxes dos tris, nao fullscreen).
  // Copies vem antes de todos os draws do submit, entao seed de
  // segmento posterior sobre area de draw anterior e refeito
  // pelo draw na ordem -- blend le o resultado certo.
  // Seed sequencial por segmento: copies vem antes de todos os
  // draws, entao o seed de um segmento posterior NAO pode cobrir
  // subrect de draw anterior do mesmo agregado (apagaria o draw
  // fora da cobertura do posterior -- artefato com batch
  // segmentado, log qhgu). Valido efetivo cresce com cada seg.
  auto seed_strips = [](const std::vector<Seg>& segs, bool color,
                        const std::vector<GpuRect>& valid0) {
    std::vector<GpuRect> strips;
    std::vector<GpuRect> valid = valid0;
    GpuRect need{};
    for (const Seg& sg : segs) {
      if (color ? sg.seed_color : sg.seed_depth)
        for (const GpuRect& r : sg.subrects) {
          need = need.united(r);
          // Strips disjuntas: soma <= area do RT (staging).
          for (const GpuRect& st : gpu_rect_minus_list(r, valid))
            for (const GpuRect& d : gpu_rect_minus_list(st, strips))
              strips.push_back(d);
        }
      for (const GpuRect& r : sg.subrects)
        if (color || sg.depth_ensured) gpu_rects_add(valid, r, 256);
    }
    // Staging de regiao tem teto: soma acima dele cai p/ uniao
    // (<=1024x512, cabe) menos o valido inicial... mas uniao
    // cobriria draw anterior: nesse caso mantem as strips
    // sequenciais (soma <= area RT por construcao do minus).
    (void)need;
    return strips;
  };
  const std::vector<GpuRect> strips_color =
      seed_strips(pend_segs, true, rt.color_valid_rects);
  const std::vector<GpuRect> strips_depth =
      seed_strips(pend_segs, false, rt.depth_valid_rects);
  const bool epoch_seed =
      rt.color_valid_rects.empty() && !strips_color.empty();
  const uint32_t fbw = std::max<uint32_t>(1, rt.fbw);
  const auto t_seed = Clock::now();
  uint32_t color_off = 0, depth_off = 0;
  std::vector<uint32_t> color_strip_off, depth_strip_off;
  const uint32_t* vram_words = vram.data();
  // Seed monta em scratch cacheado e copia sequencial p/ o
  // staging uncached (escrita espalhada la custava ~87ns/px).
  scratch.assign(size_t(kRegionBytes) / 4 * 2, 0);
  uint32_t* seed_color = scratch.data();
  float* seed_depth =
      reinterpret_cast<float*>(scratch.data() + kRegionBytes / 4);
  for (const GpuRect& r : strips_color) {
    color_strip_off.push_back(color_off);
    for (int y = r.y0; y < r.y1; ++y)
      for (int x = r.x0; x < r.x1; ++x) {
        const uint32_t raw = sw::read_px(vram_words, rt.frame_psm,
            rt.fbp * 32u, fbw, uint32_t(x), uint32_t(y));
        seed_color[color_off++] =
            (rt.frame_psm == sw::PSMCT16 ||
             rt.frame_psm == sw::PSMCT16S)
                ? expand16(raw, Texa{})
            : rt.frame_psm == sw::PSMCT24 ? (raw | 0x80000000u)
                                          : raw;
      }
  }
  for (const GpuRect& r : strips_depth) {
    depth_strip_off.push_back(depth_off);
    for (int y = r.y0; y < r.y1; ++y)
      for (int x = r.x0; x < r.x1; ++x)
        seed_depth[depth_off++] =
            float(vram_words[sw::ct32_word(rt.zbp * 32u, fbw,
                                           uint32_t(x), uint32_t(y),
                                           0x18u)] & 0xFFFFFFu) /
            16777216.0f;
  }
  std::memcpy(staging + kOffColor, seed_color, color_off * 4);
  std::memcpy(staging + kOffDepth, seed_depth, depth_off * 4);
  stats.seed_us += us_since(t_seed);
  stats.seed_bytes += uint64_t(color_off + depth_off) * 4;
  stats.seed_strips += strips_color.size() + strips_depth.size();
  if (epoch_seed) ++stats.epoch_seeds;
  // Vertices + uniforms do agregado no staging do slot.
  std::memcpy(staging + kOffVertex, pend_verts.data(),
              pend_verts.size() * sizeof(Vertex));
  for (size_t i = 0; i < pend_segs.size(); ++i)
    std::memcpy(staging + kOffUniform + i * 256, &pend_segs[i].params,
                sizeof(Params));
  TexEntry* pend_tex = pend_tex_present ? tex_find(pend_tex_key)
                                        : nullptr;
  // Nunca bind de textura recusada/perdida: segmento com
  // has_tex so existe se o decode aceitou e a entrada esta
  // pinada no LRU. Se sumiu, e bug de contabilidade -- mata o
  // sink contado (lost_*) em vez de amostrar tex_image velha.
  if (pend_tex_present && !pend_tex) {
    kill("deko3d sink tex cache lost (bind recusado)");
    return false;
  }
  const bool tex_upload = pend_tex_present && pend_tex &&
      (!tex_uploaded || tex_uploaded_key != pend_tex_key);
  if (tex_upload && pend_tex) {
    std::memcpy(staging + kOffTex, pend_tex->pixels.data(),
                pend_tex->pixels.size() * sizeof(uint32_t));
    stats.tex_upload_bytes +=
        pend_tex->pixels.size() * sizeof(uint32_t);
    ++stats.tex_uploads;
  }

  DkCmdBuf cb = cmdbuf;
  dkCmdBufClear(cb);
  dkCmdBufAddMemory(cb, cmd_mem, slot * kCmdSlotBytes, kCmdSlotBytes);
  DkImageView color_view, depth_view, tex_view;
  dkImageViewDefaults(&color_view, &rt_color);
  dkImageViewDefaults(&depth_view, &rt_depth);
  dkImageViewDefaults(&tex_view, &tex_image);
  auto copy_in = [&](const std::vector<GpuRect>& strips,
                     const std::vector<uint32_t>& offs,
                     uint32_t base_off, DkImageView* view) {
    for (size_t i = 0; i < strips.size(); ++i) {
      const GpuRect r = strips[i];
      const DkImageRect rect{uint32_t(r.x0), uint32_t(r.y0), 0,
                             uint32_t(r.x1 - r.x0),
                             uint32_t(r.y1 - r.y0), 1};
      const DkCopyBuf buf{staging_gpu + base_off + offs[i] * 4, 0, 0};
      dkCmdBufCopyBufferToImage(cb, &buf, view, &rect, 0);
    }
  };
  copy_in(strips_color, color_strip_off, kOffColor, &color_view);
  copy_in(strips_depth, depth_strip_off, kOffDepth, &depth_view);
  if (tex_upload) {
    const DkImageRect tex_rect{0, 0, 0, uint32_t(pend_tex_w),
                               uint32_t(pend_tex_h), 1};
    const DkCopyBuf tex_buf{staging_gpu + kOffTex, 0, 0};
    dkCmdBufCopyBufferToImage(cb, &tex_buf, &tex_view, &tex_rect, 0);
  }
  // Copy 2D -> draw: barreira cheia + invalidate (padrao card).
  dkCmdBufBarrier(cb, DkBarrier_Full,
                  DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader |
                      DkInvalidateFlags_Image |
                      DkInvalidateFlags_Descriptors |
                      DkInvalidateFlags_Zcull);
  bool any_depth = false;
  for (const Seg& s : pend_segs) any_depth |= s.use_z || s.zwrite;
  // Depth so anexa se algum draw usa (suspeito do hang gpu5).
  dkCmdBufBindRenderTarget(cb, &color_view,
                           any_depth ? &depth_view : nullptr);
  const DkViewport viewport{0, 0, float(fbw * 64), float(kGpuRtMaxH),
                            0, 1};
  dkCmdBufSetViewports(cb, 0, &viewport, 1);
  DkRasterizerState raster;
  dkRasterizerStateDefaults(&raster);
  raster.cullMode = DkFace_None;
  dkCmdBufBindRasterizerState(cb, &raster);
  DkColorWriteState write_state;
  dkColorWriteStateDefaults(&write_state);
  dkCmdBufBindColorWriteState(cb, &write_state);
  const DkGpuAddr desc_gpu = dkMemBlockGetGpuAddr(desc_mem);
  dkCmdBufBindImageDescriptorSet(cb, desc_gpu, 1);
  dkCmdBufBindSamplerDescriptorSet(cb, desc_gpu + 0x100, 1);
  dkCmdBufBindTexture(cb, DkStage_Fragment, 0, dkMakeTextureHandle(0, 0));
  const DkVtxAttribState attribs[3] = {
      {0, 0, 0, DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
      {0, 0, 8, DkVtxAttribSize_1x32, DkVtxAttribType_Uint, 0},
      {0, 0, 12, DkVtxAttribSize_4x32, DkVtxAttribType_Float, 0},
  };
  dkCmdBufBindVtxAttribState(cb, attribs, 3);
  const DkVtxBufferState vtx_state{sizeof(Vertex), 0};
  dkCmdBufBindVtxBufferState(cb, &vtx_state, 1);
  for (size_t i = 0; i < pend_segs.size(); ++i) {
    const Seg& s = pend_segs[i];
    const DkScissor scissor{uint32_t(s.region.x0),
                            uint32_t(s.region.y0),
                            uint32_t(s.region.x1 - s.region.x0),
                            uint32_t(s.region.y1 - s.region.y0)};
    dkCmdBufSetScissors(cb, 0, &scissor, 1);
    DkColorState color_state;
    dkColorStateDefaults(&color_state);
    dkColorStateSetBlendEnable(&color_state, 0, s.abe);
    dkCmdBufBindColorState(cb, &color_state);
    if (s.abe) {
      DkBlendState blend_state;
      dkBlendStateDefaults(&blend_state);
      dkBlendStateSetOps(&blend_state, DkBlendOp(s.blend.op),
                         DkBlendOp_Add);
      dkBlendStateSetFactors(&blend_state, DkBlendFactor_One,
                             DkBlendFactor(s.blend.dst_factor),
                             DkBlendFactor_One, DkBlendFactor_Zero);
      dkCmdBufBindBlendState(cb, 0, &blend_state);
    }
    DkDepthStencilState depth_state;
    dkDepthStencilStateDefaults(&depth_state);
    depth_state.depthTestEnable = s.use_z;
    depth_state.depthWriteEnable = s.zwrite;
    depth_state.depthCompareOp = s.zfunc == 2 ? DkCompareOp_Gequal
                                 : s.zfunc == 3 ? DkCompareOp_Greater
                                                : DkCompareOp_Always;
    depth_state.stencilTestEnable = false;
    dkCmdBufBindDepthStencilState(cb, &depth_state);
    const DkShader* shaders[] = {&vsh, s.dual ? &fsh : &fsh_single};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, shaders, 2);
    const DkBufExtents uniform{staging_gpu + kOffUniform +
                                   uint32_t(i) * 256,
                               256};
    dkCmdBufBindUniformBuffers(cb, DkStage_Vertex, 0, &uniform, 1);
    dkCmdBufBindUniformBuffers(cb, DkStage_Fragment, 0, &uniform, 1);
    dkCmdBufBindVtxBuffer(
        cb, 0, staging_gpu + kOffVertex + s.vtx_first * sizeof(Vertex),
        std::max<uint32_t>(256, s.vtx_count * sizeof(Vertex)));
    dkCmdBufDraw(cb, DkPrimitive_Triangles, s.vtx_count, 1, 0, 0);
  }
  const DkCmdList list = dkCmdBufFinishList(cb);
  {
    std::unique_lock<std::mutex> lock;
    if (!own_queue_created && submit_mutex)
      lock = std::unique_lock<std::mutex>(*submit_mutex);
    dkQueueSubmitCommands(queue, list);
    dkQueueSignalFence(queue, &fences[slot], true);
    fence_used[slot] = true;
    dkQueueFlush(queue);  // kickoff: licacao do log xull
  }
  ++seq;
  ++stats.submits;
  ++stats.agg_flushes;
  stats.agg_segments += pend_segs.size();
  stats.submit_tris += pend_tris;
  stats.submit_us += us_since(t_submit);
  if (tex_upload) {
    tex_uploaded = true;
    tex_uploaded_key = pend_tex_key;
  }
  // Epoch: regioes desenhadas ficam validas e sujas ate a
  // barreira real materializar (readback diferido).
  for (const Seg& s : pend_segs)
    rt.note_draw_rects(s.subrects.data(), s.subrects.size(),
                       s.depth_ensured, s.zwrite);
  pend_verts.clear();
  pend_segs.clear();
  pend_tris = 0;
  pend_tex_present = false;
  return true;
}

// Barreira real: flush do agregado + readback da regiao suja +
// merge na VRAM unica. keep_epoch (Materialize/present: leitura
// nao escreve) mantem RT valido e limpo; senao invalida.
// false = fence/watchdog: dirty perdido contado, sink morto.
bool Deko3dSink::Impl::materialize(bool keep_epoch) {
  if (!flush_aggregate()) return false;
  if (!rt.has_dirty()) {
    if (!keep_epoch && rt.key_valid) {
      rt.invalidate();
      ++stats.invalidations;
    }
    dirty_batches = dirty_tris = 0;
    return !stats.dead;
  }
  const auto t_mat = Clock::now();
  const GpuFenceRingStep step = gpu_fence_ring_step(seq);
  const uint32_t slot = step.slot;
  if (step.wait_fence && !wait_fence(slot)) {
    kill("deko3d sink fence timeout (readback slot)");
    return false;
  }
  if (dkQueueIsInErrorState(queue)) {
    kill("deko3d sink queue error (materialize)");
    return false;
  }
  uint8_t* staging =
      static_cast<uint8_t*>(dkMemBlockGetCpuAddr(this->staging[slot]));
  const DkGpuAddr staging_gpu = dkMemBlockGetGpuAddr(this->staging[slot]);
  DkCmdBuf cb = cmdbuf;
  dkCmdBufClear(cb);
  dkCmdBufAddMemory(cb, cmd_mem, slot * kCmdSlotBytes, kCmdSlotBytes);
  dkCmdBufBarrier(cb, DkBarrier_Full,
                  DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader |
                      DkInvalidateFlags_Image |
                      DkInvalidateFlags_Descriptors |
                      DkInvalidateFlags_Zcull);
  DkImageView color_view, depth_view;
  dkImageViewDefaults(&color_view, &rt_color);
  dkImageViewDefaults(&depth_view, &rt_depth);
  // Readback/merge so nos dirty_rects (bboxes), nao na uniao;
  // soma maior que a uniao (overlap pesado) ou acima do staging
  // cai p/ retangulo unico. Overlap e idempotente no merge.
  auto pick_rects = [](const std::vector<GpuRect>& rs) {
    if (rs.empty()) return rs;
    const GpuRect u = gpu_rects_union(rs);
    if (gpu_rects_area(rs) > u.area() ||
        gpu_rects_area(rs) > int64_t(kRegionBytes) / 4)
      return std::vector<GpuRect>{u};
    return rs;
  };
  const std::vector<GpuRect> rects_c = pick_rects(rt.dirty_rects);
  const std::vector<GpuRect> rects_z = pick_rects(rt.dirty_z_rects);
  std::vector<uint32_t> offs_c, offs_z;
  uint32_t run_c = 0, run_z = 0;
  for (const GpuRect& r : rects_c) {
    offs_c.push_back(run_c);
    run_c += uint32_t(r.area());
    const DkImageRect rect{uint32_t(r.x0), uint32_t(r.y0), 0,
                           uint32_t(r.x1 - r.x0),
                           uint32_t(r.y1 - r.y0), 1};
    const DkCopyBuf buf{staging_gpu + kOffColor +
                            offs_c.back() * 4, 0, 0};
    dkCmdBufCopyImageToBuffer(cb, &color_view, &rect, &buf, 0);
  }
  for (const GpuRect& r : rects_z) {
    offs_z.push_back(run_z);
    run_z += uint32_t(r.area());
    const DkImageRect rect{uint32_t(r.x0), uint32_t(r.y0), 0,
                           uint32_t(r.x1 - r.x0),
                           uint32_t(r.y1 - r.y0), 1};
    const DkCopyBuf buf{staging_gpu + kOffDepth +
                            offs_z.back() * 4, 0, 0};
    dkCmdBufCopyImageToBuffer(cb, &depth_view, &rect, &buf, 0);
  }
  const DkCmdList list = dkCmdBufFinishList(cb);
  {
    std::unique_lock<std::mutex> lock;
    if (!own_queue_created && submit_mutex)
      lock = std::unique_lock<std::mutex>(*submit_mutex);
    dkQueueSubmitCommands(queue, list);
    dkQueueSignalFence(queue, &fences[slot], true);
    fence_used[slot] = true;
    dkQueueFlush(queue);
  }
  ++seq;
  // Watchdog: fence do readback tem fence_timeout_ns (100ms).
  if (!wait_fence(slot)) {
    kill("deko3d sink fence timeout (materialize)");
    return false;
  }
  stats.readback_us += us_since(t_mat);
  stats.readback_bytes += uint64_t(run_c + run_z) * 4;
  const auto t_merge = Clock::now();
  const uint32_t fbw = std::max<uint32_t>(1, rt.fbw);
  // Readback uncached -> scratch cacheado (memcpy sequencial),
  // merge espalhado le do scratch (log 4hrq merge 87ns/px).
  scratch.assign(size_t(kRegionBytes) / 4 * 2, 0);
  std::memcpy(scratch.data(), staging + kOffColor, run_c * 4);
  std::memcpy(scratch.data() + kRegionBytes / 4,
              staging + kOffDepth, run_z * 4);
  const uint32_t* out_color = scratch.data();
  const float* out_depth =
      reinterpret_cast<const float*>(scratch.data() +
                                     kRegionBytes / 4);
  uint32_t* vram_words = vram.data();
  for (size_t i = 0; i < rects_c.size(); ++i) {
    const GpuRect& r = rects_c[i];
    const uint32_t* src = out_color + offs_c[i];
    const int w = r.x1 - r.x0;
    for (int y = r.y0; y < r.y1; ++y)
      for (int x = r.x0; x < r.x1; ++x) {
        const uint32_t cval = src[size_t(y - r.y0) * w + (x - r.x0)];
        sw::write_px(vram_words, rt.frame_psm, rt.fbp * 32u, fbw,
                     uint32_t(x), uint32_t(y),
                     (rt.frame_psm == sw::PSMCT16 ||
                      rt.frame_psm == sw::PSMCT16S)
                         ? pack16(cval)
                         : cval);
      }
  }
  for (size_t i = 0; i < rects_z.size(); ++i) {
    const GpuRect& r = rects_z[i];
    const float* src = out_depth + offs_z[i];
    const int w = r.x1 - r.x0;
    for (int y = r.y0; y < r.y1; ++y)
      for (int x = r.x0; x < r.x1; ++x) {
        const float f = std::clamp(
            src[size_t(y - r.y0) * w + (x - r.x0)], 0.0f, 1.0f);
        const uint32_t z =
            uint32_t(std::lround(f * 16777216.0f)) & 0xFFFFFFu;
        if (rt.zpsm == sw::PSMZ24) {
          uint32_t& word = vram_words[sw::ct32_word(
              rt.zbp * 32u, fbw, uint32_t(x), uint32_t(y), 0x18u)];
          word = (word & 0xFF000000u) | z;  // byte alto preservado
        } else {
          sw::write_px(vram_words, rt.zpsm, rt.zbp * 32u, fbw,
                       uint32_t(x), uint32_t(y), z);
        }
      }
  }
  stats.merge_us += us_since(t_merge);
  ++stats.materializes;
  stats.deferred_batches += dirty_batches;
  stats.materialize_us += us_since(t_mat);
  stats.materialize_max_us =
      std::max(stats.materialize_max_us, us_since(t_mat));
  dirty_batches = dirty_tris = 0;
  rt.after_materialize(keep_epoch);
  if (!keep_epoch) ++stats.invalidations;
  return true;
}

bool Deko3dSink::submit(const gs::GpuTriBatch& batch) {
  return submit_reason(batch, gs::GpuFlushReason::FlagOff);
}

bool Deko3dSink::submit_reason(const gs::GpuTriBatch& batch,
                               gs::GpuFlushReason reason) {
  Impl& im = *impl_;
  const bool real = gs::gpu_flush_is_real_barrier(reason);
  gs::GpuDrawPlan plan;
  const gs::GpuSinkRefusal gate =
      gs::gpu_plan_from_batch_gated(batch, plan);
  if (gate == gs::GpuSinkRefusal::BboxOutsideFb ||
      gate == gs::GpuSinkRefusal::Empty) {
    // Nada deste batch, mas barreira real ainda materializa o
    // diferido antes de CPU/xfer/present tocar a VRAM.
    return real ? barrier(reason) : true;
  }
  if (gate != gs::GpuSinkRefusal::None) {
    // Replay CPU escreve nas paginas do epoch: materializa o
    // diferido SEMPRE antes (rt7: barrier com touch disjunto
    // pulava o materialize e o merge posterior sobrescrevia
    // o replay = bug visual/ordem do log 4hrq).
    im.touch_hint_set = false;
    im.touch_hint.clear();
    if (im.dirty_batches > 0) (void)im.materialize(false);
    return im.refuse(gate, batch.prims());
  }
  gs::Clut snapshot;
  const gs::Clut* clut = nullptr;
  if (plan.clut_present) {
    for (int i = 0; i < 512; ++i) snapshot.e[i] = plan.clut[i];
    clut = &snapshot;
  }
  const gs::GpuSinkRefusal r = im.add_plan(plan, clut);
  if (r == gs::GpuSinkRefusal::BboxOutsideFb)
    return real ? barrier(reason) : true;
  if (r != gs::GpuSinkRefusal::None) {
    // Idem gate: replay apos materializar, sem touch-skip.
    im.touch_hint_set = false;
    im.touch_hint.clear();
    if (im.dirty_batches > 0) (void)im.materialize(false);
    return im.refuse(r, batch.prims());
  }
  if (!real) return true;  // agregado: seed/readback diferidos
  if (barrier(reason)) return true;
  // Materializacao morreu: core replaya ESTE batch (false);
  // lost_* fica so com os diferidos anteriores.
  if (im.stats.lost_batches > 0) --im.stats.lost_batches;
  im.stats.lost_tris -=
      std::min<uint64_t>(im.stats.lost_tris, plan.tris.size());
  return im.refuse(gs::GpuSinkRefusal::Dead, batch.prims());
}

void Deko3dSink::set_barrier_touch(
    const std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
  impl_->touch_hint = ranges;
  impl_->touch_hint_set = true;
}

bool Deko3dSink::resident_dirty() const {
  return impl_ && (impl_->dirty_batches > 0 || !impl_->pend_segs.empty());
}

bool Deko3dSink::resident_overlaps(uint32_t lo, uint32_t hi) const {
  const Impl& im = *impl_;
  if (!im.rt.key_valid) return false;
  auto hit = [&](const std::vector<GpuRect>& rects, uint32_t base,
                 uint32_t psm) {
    const int ph = (psm == sw::PSMCT16 || psm == sw::PSMCT16S ||
                    psm == sw::PSMZ16 || psm == sw::PSMZ16S)
                       ? 64 : 32;
    for (const GpuRect& r : rects) {
      const uint32_t rlo = base +
          uint32_t(std::max(0, r.y0) / ph) *
              std::max<uint32_t>(1, im.rt.fbw) +
          uint32_t(std::max(0, r.x0) >> 6);
      const uint32_t rhi = base +
          uint32_t(std::max(0, r.y1 - 1) / ph) *
              std::max<uint32_t>(1, im.rt.fbw) +
          uint32_t(std::max(0, r.x1 - 1) >> 6) + 1;
      if (lo < rhi && rlo < hi) return true;
    }
    return false;
  };
  if (hit(im.rt.dirty_rects, im.rt.fbp, im.rt.frame_psm) ||
      hit(im.rt.dirty_z_rects, im.rt.zbp, im.rt.zpsm))
    return true;
  for (const Impl::Seg& sg : im.pend_segs)
    if (hit(sg.subrects, im.rt.fbp, im.rt.frame_psm) ||
        hit(sg.subrects, im.rt.zbp, im.rt.zpsm))
      return true;
  return false;
}

bool Deko3dSink::barrier(gs::GpuFlushReason reason) {
  Impl& im = *impl_;
  if (!im.stats.ready) return true;  // nada aceito, nada a materializar
  if (!gs::gpu_flush_is_real_barrier(reason))
    return !im.stats.dead;  // StateChange/BatchFull: agrega segue
  // Barreira disjunta do epoch (prim CPU/xfer em outras paginas
  // FB/Z/textura): RT segue residente, readback zero. Hint e
  // consumido aqui; sem hint = barreira cheia (materializa).
  if (im.touch_hint_set &&
      (reason == gs::GpuFlushReason::CpuPrim ||
       reason == gs::GpuFlushReason::Xfer)) {
    const auto hint = im.touch_hint;
    im.touch_hint_set = false;
    im.touch_hint.clear();
    if (!im.rt.key_valid) { ++im.stats.barrier_skips; return true; }
    const uint32_t fb_lo = im.rt.fbp;
    const uint32_t fb_rows =
        (im.rt.frame_psm == sw::PSMCT16 ||
         im.rt.frame_psm == sw::PSMCT16S) ? 8u : 16u;
    const uint32_t fb_hi =
        im.rt.fbp + std::max<uint32_t>(1, im.rt.fbw) * fb_rows;
    const uint32_t z_lo = im.rt.zbp;
    const uint32_t z_hi = im.rt.zbp + std::max<uint32_t>(1, im.rt.fbw) * 16u;
    bool hit = false;
    for (const auto& r : hint)
      if ((r.first < fb_hi && fb_lo < r.second) ||
          (r.first < z_hi && z_lo < r.second)) hit = true;
    if (!hit) { ++im.stats.barrier_skips; return true; }
  } else {
    im.touch_hint_set = false;
    im.touch_hint.clear();
  }
  const bool keep = !gs::gpu_barrier_invalidates(reason);
  // Cache de textura sobrevive a barreira: chave = parametros +
  // CLUT + hash de conteudo da fonte na VRAM (gpu_tex_content_
  // hash); CPU/xfer que escreveu a textura muda a chave.
  return im.materialize(keep);
}

bool Deko3dSink::direct_present_prepare(uint32_t fbp, uint32_t fbw,
                                        int w, int h, void* view_out) {
  Impl& im = *impl_;
  auto fallback = [&]() { ++im.stats.direct_fallbacks; return false; };
  if (!im.stats.ready || im.stats.dead || !view_out) return fallback();
  // RT em device proprio nao blita na swapchain do present.
  if (im.own_device_created) return fallback();
  // Gate: epoch e o frame apresentado, cobertura dirty+valida
  // cobre o frame inteiro (HUD CPU no frame teria materializado
  // e limpado dirty -> fallback scanout com HUD, nunca sem).
  if (!im.rt.key_valid || im.rt.fbp != fbp || im.rt.fbw != fbw ||
      im.rt.frame_psm != sw::PSMCT32)
    return fallback();  // display CT16S/CT24: scanout CPU (HUD)
  if (w <= 0 || h <= 0 || w > kGpuRtMaxW || h > kGpuRtMaxH)
    return fallback();
  if (im.dirty_batches == 0) return fallback();  // sem draw GPU
  if (!im.flush_aggregate()) return fallback();
  // Regiao do frame fora do valido semeia da VRAM agora: escrita
  // CPU/xfer no frame teria materializado+invalidado o epoch,
  // entao a VRAM fora do dirty e o pixel vigente (clear/HUD
  // pre-epoch incluso). HUD CPU pos-epoch = epoch morto =
  // fallback scanout, nunca frame sem HUD.
  {
    std::vector<GpuRect> strips =
        gpu_rect_minus_list(GpuRect{0, 0, w, h}, im.rt.color_valid_rects);
    if (!strips.empty()) {
      const uint32_t slot = uint32_t(im.seq % 3);
      if (im.seq >= 3 && !im.wait_fence(slot)) {
        im.kill("deko3d sink fence timeout (direct seed)");
        return fallback();
      }
      uint8_t* staging =
          static_cast<uint8_t*>(dkMemBlockGetCpuAddr(im.staging[slot]));
      const DkGpuAddr staging_gpu = dkMemBlockGetGpuAddr(im.staging[slot]);
      uint32_t* seed = reinterpret_cast<uint32_t*>(staging + kOffColor);
      const uint32_t fbw2 = std::max<uint32_t>(1, im.rt.fbw);
      const uint32_t* vram_words = im.vram.data();
      std::vector<uint32_t> offs;
      uint32_t off = 0;
      for (const GpuRect& r : strips) {
        offs.push_back(off);
        for (int y = r.y0; y < r.y1; ++y)
          for (int x = r.x0; x < r.x1; ++x)
            seed[off++] = vram_words[sw::ct32_word(
                im.rt.fbp * 32u, fbw2, uint32_t(x), uint32_t(y))];
      }
      im.stats.seed_bytes += uint64_t(off) * 4;
      DkCmdBuf cb = im.cmdbuf;
      dkCmdBufClear(cb);
      dkCmdBufAddMemory(cb, im.cmd_mem, slot * kCmdSlotBytes,
                        kCmdSlotBytes);
      DkImageView color_view;
      dkImageViewDefaults(&color_view, &im.rt_color);
      for (size_t i = 0; i < strips.size(); ++i) {
        const GpuRect r = strips[i];
        const DkImageRect rect{uint32_t(r.x0), uint32_t(r.y0), 0,
                               uint32_t(r.x1 - r.x0),
                               uint32_t(r.y1 - r.y0), 1};
        const DkCopyBuf buf{staging_gpu + kOffColor + offs[i] * 4, 0, 0};
        dkCmdBufCopyBufferToImage(cb, &buf, &color_view, &rect, 0);
      }
      dkCmdBufBarrier(cb, DkBarrier_Full,
                      DkInvalidateFlags_L2Cache |
                          DkInvalidateFlags_Shader |
                          DkInvalidateFlags_Image |
                          DkInvalidateFlags_Descriptors |
                          DkInvalidateFlags_Zcull);
      const DkCmdList list = dkCmdBufFinishList(cb);
      {
        std::unique_lock<std::mutex> lock;
        if (!im.own_queue_created && im.submit_mutex)
          lock = std::unique_lock<std::mutex>(*im.submit_mutex);
        dkQueueSubmitCommands(im.queue, list);
        dkQueueSignalFence(im.queue, &im.fences[slot], true);
        im.fence_used[slot] = true;
        dkQueueFlush(im.queue);
      }
      ++im.seq;
      for (const GpuRect& r : strips)
        gpu_rects_add(im.rt.color_valid_rects, r, 256);
    }
  }
  // Fence do ultimo submit (watchdog): blit do present le o RT
  // na fila do present; espera limitada, timeout mata o sink
  // contado e o fallback scanout segue (nunca trava o jogo).
  if (im.seq > 0 && !im.wait_fence(uint32_t((im.seq - 1) % 3))) {
    im.kill("deko3d sink fence timeout (direct present)");
    return fallback();
  }
  DkImageView view;
  dkImageViewDefaults(&view, &im.rt_color);
  *static_cast<DkImageView*>(view_out) = view;
  ++im.stats.direct_presents;
  return true;
}

bool Deko3dSink::submit_plan(const gs::GpuDrawPlan& plan,
                             const gs::Clut* clut) {
  // Legado sincrono: aceita, materializa e invalida epoch/cache
  // (chamador sem barrier() pode escrever VRAM entre planos).
  Impl& im = *impl_;
  const gs::GpuSinkRefusal r = im.add_plan(plan, clut);
  if (r == gs::GpuSinkRefusal::BboxOutsideFb) return true;
  if (r != gs::GpuSinkRefusal::None) {
    if (im.dirty_batches > 0) (void)im.materialize(false);
    return im.refuse(r, plan.tris.size());
  }
  const bool ok = im.materialize(false);
  if (ok) return true;
  if (im.stats.lost_batches > 0) --im.stats.lost_batches;
  im.stats.lost_tris -=
      std::min<uint64_t>(im.stats.lost_tris, plan.tris.size());
  return im.refuse(gs::GpuSinkRefusal::Dead, plan.tris.size());
}

}  // namespace ur::platform

namespace ur::platform {
int run_isolated_gpu_bringup(DkDevice device, DkQueue queue,
                             std::mutex* submit_mutex,
                             const std::function<void(const char*)>& log,
                             char* buf, int buf_size) {
  auto say = [&](const char* s) { if (log) log(s); };
  auto finish = [&](int stage, const char* why, uint64_t wait_us) {
    std::snprintf(buf, size_t(buf_size),
                  "GS-GPU-BRINGUP isolado stage=%d/3 %s wait_us=%llu "
                  "queue_error=%d tiers=OFF jogo=CPU present=intacto",
                  stage, why, (unsigned long long)wait_us,
                  (queue && dkQueueIsInErrorState(queue)) ? 1 : 0);
    return stage;
  };
  (void)device; (void)queue; (void)submit_mutex;
  // Log z721: copy na fila do present pendurou e envenenou os
  // presents seguintes (tela preta, tiers OFF). Bringup roda em
  // device+queue PROPRIOS: fault morre aqui, present intacto.
  DkDeviceMaker dm; dkDeviceMakerDefaults(&dm);
  device = dkDeviceCreate(&dm);
  if (!device) return finish(0, "own device create falhou", 0);
  DkQueueMaker qm; dkQueueMakerDefaults(&qm, device);
  qm.flags = DkQueueFlags_Graphics | DkQueueFlags_Compute;
  qm.commandMemorySize = 1024u * 1024u;
  queue = dkQueueCreate(&qm);
  if (!queue) return finish(0, "own queue create falhou", 0);
  submit_mutex = nullptr;
  say("GS-GPU-BRINGUP isolado inicio (device proprio, target 640x448, sem VRAM/tiers)");

  // Recursos minimos proprios: RT 64x64, desc, code, cmd, staging.
  DkMemBlock rt_mem = nullptr, desc_mem = nullptr, code_mem = nullptr;
  DkMemBlock cmd_mem = nullptr, staging_mem = nullptr;
  DkImage rt{};
  const uint32_t rt_flags =
      DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine;
  if (!make_image(device, DkImageFormat_RGBA8_Unorm, 640, 448, rt_flags,
                  rt_mem, rt))
    return finish(0, "rt alloc falhou", 0);
  desc_mem = make_mem(device, 0x1000, DkMemBlockFlags_CpuUncached |
                                          DkMemBlockFlags_GpuCached);
  code_mem = make_mem(device, 64 * 1024,
                      DkMemBlockFlags_CpuUncached |
                          DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code);
  cmd_mem = make_mem(device, 3 * kCmdSlotBytes,
                     DkMemBlockFlags_CpuUncached |
                         DkMemBlockFlags_GpuCached);
  staging_mem = make_mem(device, 2 * 1024 * 1024,
                         DkMemBlockFlags_CpuUncached |
                             DkMemBlockFlags_GpuCached);
  if (!desc_mem || !code_mem || !cmd_mem || !staging_mem)
    return finish(0, "alloc falhou", 0);
  uint8_t* desc = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(desc_mem));
  std::memset(desc, 0, 0x1000);
  DkSampler sampler;
  dkSamplerDefaults(&sampler);
  sampler.minFilter = DkFilter_Nearest;
  sampler.magFilter = DkFilter_Nearest;
  sampler.wrapMode[0] = DkWrapMode_ClampToEdge;
  sampler.wrapMode[1] = DkWrapMode_ClampToEdge;
  sampler.wrapMode[2] = DkWrapMode_ClampToEdge;
  dkSamplerDescriptorInitialize(
      reinterpret_cast<DkSamplerDescriptor*>(desc + 0x100), &sampler);
  uint8_t* code = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(code_mem));
  using namespace deko3d_sink_shaders;
  std::memcpy(code, k_gs_sink_vsh, k_gs_sink_vsh_size);
  const uint32_t fsh_off =
      align_up(k_gs_sink_vsh_size, DK_SHADER_CODE_ALIGNMENT);
  std::memcpy(code + fsh_off, k_gs_sink_fsh_single,
              k_gs_sink_fsh_single_size);
  DkShader vsh{}, fsh{};
  DkShaderMaker sm;
  dkShaderMakerDefaults(&sm, code_mem, 0);
  dkShaderInitialize(&vsh, &sm);
  dkShaderMakerDefaults(&sm, code_mem, fsh_off);
  dkShaderInitialize(&fsh, &sm);
  if (!dkShaderIsValid(&vsh) || !dkShaderIsValid(&fsh))
    return finish(0, "shader invalido", 0);
  DkCmdBufMaker cm;
  dkCmdBufMakerDefaults(&cm, device);
  DkCmdBuf cmdbuf = dkCmdBufCreate(&cm);
  if (!cmdbuf) return finish(0, "cmdbuf falhou", 0);

  uint8_t* staging = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(staging_mem));
  const DkGpuAddr staging_gpu = dkMemBlockGetGpuAddr(staging_mem);
  uint32_t* px = reinterpret_cast<uint32_t*>(staging);
  DkImageView view;
  dkImageViewDefaults(&view, &rt);
  const DkImageRect rect{0, 0, 0, 640, 448, 1};
  const DkCopyBuf copy{staging_gpu, 0, 0};  // tight: padrao present
  DkFence fences[3]{};
  uint64_t total_wait_us = 0;
  auto submit_wait = [&](DkCmdList list, uint32_t slot) {
    {
      std::unique_lock<std::mutex> lock;
      if (submit_mutex) lock = std::unique_lock<std::mutex>(*submit_mutex);
      dkQueueSubmitCommands(queue, list);
      dkQueueSignalFence(queue, &fences[slot], true);
      dkQueueFlush(queue);
    }
    const auto t0 = Clock::now();
    const DkResult r = dkFenceWait(&fences[slot], 500000000ll);
    total_wait_us += us_since(t0);
    return r == DkResult_Success && !dkQueueIsInErrorState(queue);
  };
  auto bind_state = [&]() {
    dkCmdBufBindRenderTarget(cmdbuf, &view, nullptr);
    const DkViewport vp{0, 0, 640, 448, 0, 1};
    const DkScissor sc{0, 0, 640, 448};
    dkCmdBufSetViewports(cmdbuf, 0, &vp, 1);
    dkCmdBufSetScissors(cmdbuf, 0, &sc, 1);
    DkRasterizerState raster; dkRasterizerStateDefaults(&raster);
    raster.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(cmdbuf, &raster);
    DkColorState cs; dkColorStateDefaults(&cs);
    dkCmdBufBindColorState(cmdbuf, &cs);
    DkColorWriteState cw; dkColorWriteStateDefaults(&cw);
    dkCmdBufBindColorWriteState(cmdbuf, &cw);
    DkDepthStencilState ds; dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = false; ds.depthWriteEnable = false;
    dkCmdBufBindDepthStencilState(cmdbuf, &ds);
  };
  auto barrier = [&]() {
    dkCmdBufBarrier(cmdbuf, DkBarrier_Full,
                    DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader |
                        DkInvalidateFlags_Image |
                        DkInvalidateFlags_Descriptors |
                        DkInvalidateFlags_Zcull);
  };

  // Estagio 1: fence vazio.
  say("GS-GPU-BRINGUP stage1 fence vazio submit");
  dkCmdBufClear(cmdbuf);
  dkCmdBufAddMemory(cmdbuf, cmd_mem, 0, kCmdSlotBytes);
  if (!submit_wait(dkCmdBufFinishList(cmdbuf), 0))
    return finish(0, "stage1 fence timeout/erro (recursos vazados de proposito)",
                  total_wait_us);
  say("GS-GPU-BRINGUP stage1 ok");
  // Estagio 2a: clear magenta SO (padrao present provado: bind +
  // scissor + clear, sem viewport/raster/color/depth extras; RT
  // 640x448 como card/sink -- 64x64 travou no log lqsr stage2).
  say("GS-GPU-BRINGUP stage2a clear-only submit");
  dkCmdBufClear(cmdbuf);
  dkCmdBufAddMemory(cmdbuf, cmd_mem, kCmdSlotBytes, kCmdSlotBytes);
  dkCmdBufBindRenderTarget(cmdbuf, &view, nullptr);
  const DkScissor full{0, 0, 640, 448};
  dkCmdBufSetScissors(cmdbuf, 0, &full, 1);
  dkCmdBufClearColorFloat(cmdbuf, 0, DkColorMask_RGBA, 1, 0, 1, 1);
  if (!submit_wait(dkCmdBufFinishList(cmdbuf), 1))
    return finish(1, "stage2a clear-only falhou/timeout", total_wait_us);
  say("GS-GPU-BRINGUP stage2a ok clear");
  // Gate revisado (GPT reprovou gate2: device proprio NAO isola
  // hardware; copy layout revisar). Copias em degraus minimos,
  // cada um submit+fence+telemetria, present CPU intacto: falha
  // em qualquer degrau = tiers OFF, sem retry, recursos vazados.
  // 2B buffer->buffer 64KB.
  auto tele = [&](const char* stage, uint64_t bytes, uint64_t wait0) {
    char line[192];
    std::snprintf(line, sizeof(line),
                  "GS-GPU-BRINGUP %s ok bytes=%llu wait_us=%llu "
                  "queue_error=%d",
                  stage, (unsigned long long)bytes,
                  (unsigned long long)(total_wait_us - wait0),
                  dkQueueIsInErrorState(queue) ? 1 : 0);
    say(line);
  };
  uint32_t* src_px = reinterpret_cast<uint32_t*>(staging + 0x100000);
  uint32_t* dst_px = reinterpret_cast<uint32_t*>(staging + 0x110000);
  const DkImageRect small{0, 0, 0, 64, 64, 1};
  const DkCopyBuf small_src{staging_gpu + 0x100000, 0, 0};  // tight
  auto stage2b = [&]() {
    for (int i = 0; i < 16384; i++) src_px[i] = 0xA5000000u + uint32_t(i);
    dst_px[0] = dst_px[16383] = 0;
    dkCmdBufClear(cmdbuf);
    dkCmdBufAddMemory(cmdbuf, cmd_mem, kCmdSlotBytes, kCmdSlotBytes);
    barrier();
    dkCmdBufCopyBuffer(cmdbuf, staging_gpu + 0x100000,
                       staging_gpu + 0x110000, 65536);
    return submit_wait(dkCmdBufFinishList(cmdbuf), 1) &&
           dst_px[0] == 0xA5000000u && dst_px[16383] == 0xA5003FFFu;
  };
  auto stage2c = [&]() {  // buffer->imagem tight minimo 64x64
    for (int i = 0; i < 4096; i++) src_px[i] = 0xFF00FFFFu;
    dkCmdBufClear(cmdbuf);
    dkCmdBufAddMemory(cmdbuf, cmd_mem, kCmdSlotBytes, kCmdSlotBytes);
    barrier();
    dkCmdBufCopyBufferToImage(cmdbuf, &small_src, &view, &small, 0);
    return submit_wait(dkCmdBufFinishList(cmdbuf), 1);
  };
  auto stage2d = [&]() {  // imagem->buffer 64x64, verifica pixel
    px[0] = px[4095] = 0;
    dkCmdBufClear(cmdbuf);
    dkCmdBufAddMemory(cmdbuf, cmd_mem, kCmdSlotBytes, kCmdSlotBytes);
    barrier();
    dkCmdBufCopyImageToBuffer(cmdbuf, &view, &small, &copy, 0);
    return submit_wait(dkCmdBufFinishList(cmdbuf), 1) &&
           px[0] == 0xFF00FFFFu && px[4095] == 0xFF00FFFFu;
  };
  uint64_t w0 = total_wait_us;
  say("GS-GPU-BRINGUP stage2B buffer-buffer 64KB submit");
  if (!stage2b()) return finish(1, "stage2B buffer-buffer falhou/timeout/pixel", total_wait_us);
  tele("stage2B", 65536, w0);
  w0 = total_wait_us;
  say("GS-GPU-BRINGUP stage2C buffer-imagem tight 64x64 submit");
  if (!stage2c()) return finish(1, "stage2C buffer-imagem falhou/timeout", total_wait_us);
  tele("stage2C", 16384, w0);
  w0 = total_wait_us;
  say("GS-GPU-BRINGUP stage2D imagem-buffer 64x64 submit");
  if (!stage2d()) return finish(1, "stage2D imagem-buffer falhou/timeout/pixel", total_wait_us);
  tele("stage2D", 16384, w0);
  w0 = total_wait_us;
  say("GS-GPU-BRINGUP stage2E repeticao 8x 2B+2C+2D submit");
  for (int rep = 0; rep < 8; rep++) {
    if (!stage2b() || !stage2c() || !stage2d()) {
      char why[96];
      std::snprintf(why, sizeof(why), "stage2E rep=%d falhou/timeout/pixel", rep);
      return finish(1, why, total_wait_us);
    }
  }
  tele("stage2E reps=8", 8ull * (65536 + 16384 + 16384), w0);
  // Estagio 3: draw quad verde + readback.
  say("GS-GPU-BRINGUP stage3 draw submit");
  Vertex* verts = reinterpret_cast<Vertex*>(staging + 0x120000);
  const Vertex quad[6] = {
      {0, 0, 0xFF00FF00u, 0, 0, 0, 0}, {640, 0, 0xFF00FF00u, 0, 0, 0, 0},
      {0, 448, 0xFF00FF00u, 0, 0, 0, 0}, {640, 0, 0xFF00FF00u, 0, 0, 0, 0},
      {640, 448, 0xFF00FF00u, 0, 0, 0, 0}, {0, 448, 0xFF00FF00u, 0, 0, 0, 0}};
  std::memcpy(verts, quad, sizeof(quad));
  Params params{};
  params.transform[0] = 2.0f / 640; params.transform[1] = -2.0f / 448;
  params.transform[2] = -1; params.transform[3] = 1;
  params.tex[0] = 1; params.tex[1] = 1;
  params.state[2] = 2 | (1u << 8);
  std::memcpy(staging + 0x121000, &params, sizeof(params));
  px[0] = 0;
  dkCmdBufClear(cmdbuf);
  dkCmdBufAddMemory(cmdbuf, cmd_mem, 2 * kCmdSlotBytes, kCmdSlotBytes);
  barrier();
  bind_state();
  const DkShader* shaders[] = {&vsh, &fsh};
  dkCmdBufBindShaders(cmdbuf, DkStageFlag_GraphicsMask, shaders, 2);
  const DkBufExtents uniform{staging_gpu + 0x121000, kUniformBytes};
  dkCmdBufBindUniformBuffers(cmdbuf, DkStage_Vertex, 0, &uniform, 1);
  dkCmdBufBindUniformBuffers(cmdbuf, DkStage_Fragment, 0, &uniform, 1);
  const DkGpuAddr desc_gpu = dkMemBlockGetGpuAddr(desc_mem);
  dkCmdBufBindImageDescriptorSet(cmdbuf, desc_gpu, 1);
  dkCmdBufBindSamplerDescriptorSet(cmdbuf, desc_gpu + 0x100, 1);
  dkCmdBufBindTexture(cmdbuf, DkStage_Fragment, 0,
                      dkMakeTextureHandle(0, 0));
  const DkVtxAttribState attribs[3] = {
      {0, 0, 0, DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
      {0, 0, 8, DkVtxAttribSize_1x32, DkVtxAttribType_Uint, 0},
      {0, 0, 12, DkVtxAttribSize_4x32, DkVtxAttribType_Float, 0}};
  dkCmdBufBindVtxAttribState(cmdbuf, attribs, 3);
  const DkVtxBufferState vtx_state{sizeof(Vertex), 0};
  dkCmdBufBindVtxBufferState(cmdbuf, &vtx_state, 1);
  dkCmdBufBindVtxBuffer(cmdbuf, 0, staging_gpu + 0x120000, 256);
  dkCmdBufDraw(cmdbuf, DkPrimitive_Triangles, 6, 1, 0, 0);
  barrier();
  dkCmdBufCopyImageToBuffer(cmdbuf, &view, &rect, &copy, 0);
  if (!submit_wait(dkCmdBufFinishList(cmdbuf), 2) || px[0] != 0xFF00FF00u)
    return finish(2, "stage3 draw falhou/timeout", total_wait_us);
  say("GS-GPU-BRINGUP stage3 ok pixel=verde GPU DESENHA isolado");
  // Estagio 4 (Texture First, GPT RT4): upload textura 64x64 +
  // fence, depois bind + quad amostrado + readback verificado.
  // Texturizado nunca executou no Switch (tex_kb=0 rt2/rt3);
  // tiers so ligam (retorno 3) com este gate provado. Falha =
  // retorno 2, tiers OFF, CPU intacto, recursos vazados.
  say("GS-GPU-BRINGUP stage4a tex upload fence submit");
  {
    DkMemBlock tex_mem = nullptr;
    DkImage tex{};
    if (!make_image(device, DkImageFormat_RGBA8_Unorm, 64, 64,
                    DkImageFlags_Usage2DEngine, tex_mem, tex))
      return finish(2, "stage4 tex alloc falhou", total_wait_us);
    DkImageView tex_view;
    dkImageViewDefaults(&tex_view, &tex);
    dkImageDescriptorInitialize(
        reinterpret_cast<DkImageDescriptor*>(desc), &tex_view,
        false, false);
    uint32_t* tex_px =
        reinterpret_cast<uint32_t*>(staging + 0x122000);
    for (int i = 0; i < 64 * 64; ++i) tex_px[i] = 0xFF00FFFFu;
    const DkImageRect tex_rect{0, 0, 0, 64, 64, 1};
    const DkCopyBuf tex_buf{staging_gpu + 0x122000, 0, 0};
    dkCmdBufClear(cmdbuf);
    dkCmdBufAddMemory(cmdbuf, cmd_mem, 0, kCmdSlotBytes);
    barrier();
    dkCmdBufCopyBufferToImage(cmdbuf, &tex_buf, &tex_view,
                              &tex_rect, 0);
    if (!submit_wait(dkCmdBufFinishList(cmdbuf), 0))
      return finish(2, "stage4a tex upload fence falhou/timeout",
                    total_wait_us);
    say("GS-GPU-BRINGUP stage4a ok tex upload fence");
    say("GS-GPU-BRINGUP stage4b tex bind quad submit");
    const Vertex tquad[6] = {
        {0, 0, 0xFFFFFFFFu, 0, 0, 0, 0},
        {640, 0, 0xFFFFFFFFu, 0, 64, 0, 0},
        {0, 448, 0xFFFFFFFFu, 0, 0, 64, 0},
        {640, 0, 0xFFFFFFFFu, 0, 64, 0, 0},
        {640, 448, 0xFFFFFFFFu, 0, 64, 64, 0},
        {0, 448, 0xFFFFFFFFu, 0, 0, 64, 0}};
    std::memcpy(verts, tquad, sizeof(tquad));
    Params tparams{};
    tparams.transform[0] = 2.0f / 640;
    tparams.transform[1] = -2.0f / 448;
    tparams.transform[2] = -1; tparams.transform[3] = 1;
    tparams.tex[0] = 64; tparams.tex[1] = 64;
    tparams.state[0] = 1u | (1u << 8) | (1u << 16);
    tparams.state[2] = 2 | (1u << 8);
    std::memcpy(staging + 0x121000, &tparams, sizeof(tparams));
    px[0] = 0;
    dkCmdBufClear(cmdbuf);
    dkCmdBufAddMemory(cmdbuf, cmd_mem, kCmdSlotBytes, kCmdSlotBytes);
    barrier();
    bind_state();
    dkCmdBufBindShaders(cmdbuf, DkStageFlag_GraphicsMask, shaders, 2);
    dkCmdBufBindUniformBuffers(cmdbuf, DkStage_Vertex, 0, &uniform, 1);
    dkCmdBufBindUniformBuffers(cmdbuf, DkStage_Fragment, 0, &uniform,
                               1);
    dkCmdBufBindImageDescriptorSet(cmdbuf, desc_gpu, 1);
    dkCmdBufBindSamplerDescriptorSet(cmdbuf, desc_gpu + 0x100, 1);
    dkCmdBufBindTexture(cmdbuf, DkStage_Fragment, 0,
                        dkMakeTextureHandle(0, 0));
    dkCmdBufBindVtxAttribState(cmdbuf, attribs, 3);
    dkCmdBufBindVtxBufferState(cmdbuf, &vtx_state, 1);
    dkCmdBufBindVtxBuffer(cmdbuf, 0, staging_gpu + 0x120000, 256);
    dkCmdBufDraw(cmdbuf, DkPrimitive_Triangles, 6, 1, 0, 0);
    barrier();
    dkCmdBufCopyImageToBuffer(cmdbuf, &view, &rect, &copy, 0);
    if (!submit_wait(dkCmdBufFinishList(cmdbuf), 1) ||
        px[0] != 0xFF00FFFFu)
      return finish(2, "stage4b tex bind quad falhou/timeout/pixel",
                    total_wait_us);
    say("GS-GPU-BRINGUP stage4b ok tex bind quad pixel=amarelo");
    dkMemBlockDestroy(tex_mem);
  }
  dkCmdBufDestroy(cmdbuf);
  dkQueueDestroy(queue);
  dkMemBlockDestroy(staging_mem);
  dkMemBlockDestroy(cmd_mem);
  dkMemBlockDestroy(code_mem);
  dkMemBlockDestroy(desc_mem);
  dkMemBlockDestroy(rt_mem);
  dkDeviceDestroy(device);
  return finish(3, "GPU desenha+textura isolado provado device proprio", total_wait_us);
}
}  // namespace ur::platform
