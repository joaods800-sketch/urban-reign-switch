// Switch presentation (v9): the software GS produces plain RGBA frames
// (GSCpuBackend::Present -> UploadFrame scratch).
//
// v9 presents them through deko3d (GPU): the frame is copied into a
// CPU-mapped staging buffer, uploaded to a texture with
// CopyBufferToImage, and blitted to the swapchain image with BlitImage
// (aspect-fit, linear filter). The GS rasterizer STAYS software; only the
// present/blit moves off the CPU. The gain is the CPU blit cost (memset of
// 1280x720 + per-pixel nearest-neighbour upscale) plus the framebuffer
// sync — small next to the EE/GS cost, measured honestly, never 30 fps.
//
// If any deko3d step fails at init, v9 falls back to the v1-v8 libnx
// framebuffer blit (same code as before), so a deko3d problem can never
// make the game worse than v8. The active backend is logged.
//
// NOTE (spike, PROGRESS.md §8.32): Eden 0.2.1 ABORTS when a guest RECORDS
// deko3d commands (device/swapchain/queue/shader-load all work; the first
// cmdbuf recording call kills Eden with std::bad_alloc/length_error).
// So this path is validated on real hardware only, not in Eden.
#include "ps2_switch_present.h"

#include "runtime/latency_hist.h" // v20 frente D: press->present + ritmo
#include "ur_novo/present/present_ring.hpp" // passo1: anel upload 3 frames
#include "ur_novo/present/cutscene_ring.hpp" // rt69 frente C: ring filme
#include "ur_novo/platform/cutscene_shaders.hpp" // rt69: CSC YUV shader (uam)

// rt69 frente C: o modulo do filme (ps2_ipu_native.cpp) dona do
// ring/gate/relogio; o present so pergunta se ha frame p/ servir e
// desenha. 0 = nao servindo/starved: caminho guest intacto (L2).
extern "C" int ps2_movie_direct_poll(const uint8_t **y, const uint8_t **u,
                                     const uint8_t **v, uint32_t *w,
                                     uint32_t *h, int *is_new);
extern "C" void ps2_movie_direct_present_done(int ok);
#include "ur_novo/gs/gpu_sink_plan.hpp" // rt24 acquire gate puro
#include "ur_novo/gs/telemetria_rt76.hpp" // rt76 so telemetria
#include "urban/log.h" // v7: diagnostics go through urban::log::write (the one
                        // persistent FILE* that reaches urban.log).
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
#include "ps2_switch_tls.h" // rt24c: TLS da thread de acquire (idem GS worker)
#endif

#include <switch.h>
#include <deko3d.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <pthread.h> // rt26: acquire sem detach (ENOSYS libnx)
#include <thread>
#include <string>
#include <vector>

namespace ps2_switch_present
{
    namespace
    {
        constexpr uint32_t kScreenWidth = 1280u;
        constexpr uint32_t kScreenHeight = 720u;
        // Texture/staging are fixed at the screen max; frames are <= this
        // (the game latches 640x448). Oversize frames are skipped (logged once).
        constexpr uint32_t kTexWidth = 1280u;
        constexpr uint32_t kTexHeight = 720u;
        constexpr uint32_t kCmdSlots = 3u;
        constexpr uint32_t kCmdSlotSize = 16u * 1024u;

        bool g_firstFrameLogged = false;
        // v17.2: primeiro present DIRETO tem log próprio — antes a flag
        // compartilhada com o staging escondia se o caminho direto
        // tinha disparado (foi o que faltou no log da regressão v17.1).
        bool g_firstDirectLogged = false;
        bool g_oversizeLogged = false;

        // v10: FPS overlay (PROGRESS.md §8.43) — rate pushed by the host loop
        // (tenths of vsync/s, ~2s window). Drawn in present() before either
        // backend copies the frame, so it shows on deko3d and on the
        // framebuffer fallback.
        std::atomic<uint32_t> g_vsyncRate10{0u};
        // 19/12/2026 (Victor): overlay verde no canto, liga/desliga
        // apertando os dois analogicos juntos (L3+R3).
        std::atomic<bool> g_overlayVisible{true};
        bool pollOverlayToggle()
        {
            static PadState pad;
            static bool padReady = false;
            static bool comboWasDown = false;
            if (!padReady) { padInitializeDefault(&pad); padReady = true; }
            padUpdate(&pad);
            const uint64_t hid = padGetButtons(&pad);
            const bool combo = (hid & HidNpadButton_StickL) && (hid & HidNpadButton_StickR);
            if (combo && !comboWasDown)
                g_overlayVisible.store(!g_overlayVisible.load(std::memory_order_relaxed), std::memory_order_relaxed);
            comboWasDown = combo;
            return g_overlayVisible.load(std::memory_order_relaxed);
        }
        std::atomic<uint32_t> g_newFrameRate10{0u}; // v18.0: quadros novos/s
        // rt68: FPS apresentado (direct+software ok), janela
        // 500 ms. Meter tocado sob g_presentMutex nos dois
        // caminhos de sucesso; atomico so p/ desenho/upload.
        // rt76 SO telemetria: intervalos present/unique em
        // anel limitado (percentil exato sobre retido),
        // fase declarada por arquivo ou estimada, barreiras
        // dk do present contadas na chamada.
        ur::gs::rt76::IntervalRing<1024> g_rt76PresentRing;
        ur::gs::rt76::IntervalRing<1024> g_rt76UniqueRing;
        uint64_t g_rt76LastPresentUs = 0, g_rt76LastUniqueUs = 0;
        uint64_t g_rt76LastMovieUs = 0;
        std::atomic<uint64_t> g_rt76DkFull{0}, g_rt76DkFrag{0};
        void rt76PresentDkBarrier(DkCmdBuf cb, DkBarrier mode,
                                  uint32_t flags)
        {
            if (mode == DkBarrier_Fragments)
                g_rt76DkFrag.fetch_add(1, std::memory_order_relaxed);
            else
                g_rt76DkFull.fetch_add(1, std::memory_order_relaxed);
            dkCmdBufBarrier(cb, mode, flags);
        }
        ur::gs::rt76::Phase g_rt76DeclaredPhase =
            ur::gs::rt76::Phase::Unknown;
        void rt76ReadDeclaredPhase()
        {
            // Declaracao do pai/Joao: arquivo com uma palavra
            // (boot/logo/menu/filme/combate/pause/quit/missao).
            // Sem arquivo valido, fase e estimada/unknown --
            // combate nunca e inventado pelo codigo.
            if (FILE *f = std::fopen(
                    "sdmc:/switch/urban-reign/rt76_fase.txt", "rb"))
            {
                char buf[32] = {};
                const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
                std::fclose(f);
                buf[n] = '\0';
                g_rt76DeclaredPhase =
                    ur::gs::rt76::phase_from_text(buf);
            }
            else
                g_rt76DeclaredPhase = ur::gs::rt76::Phase::Unknown;
        }
        ur::gs::GpuPresentedFpsMeter g_presentedFpsMeter;
        std::atomic<uint32_t> g_presentedFps{0u};  // rt68 unico
        std::atomic<bool> g_latchedNewFrame{false};
        uint64_t g_presentedFpsLogUs = 0;
        void notePresentedFrame(bool newFrame)
        {
            const uint64_t nowUs = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count());
            if (g_rt76LastPresentUs != 0 && nowUs > g_rt76LastPresentUs)
                g_rt76PresentRing.push(static_cast<uint32_t>(
                    (nowUs - g_rt76LastPresentUs) / 1000u));
            g_rt76LastPresentUs = nowUs;
            if (newFrame)
            {
                if (g_rt76LastUniqueUs != 0 &&
                    nowUs > g_rt76LastUniqueUs)
                    g_rt76UniqueRing.push(static_cast<uint32_t>(
                        (nowUs - g_rt76LastUniqueUs) / 1000u));
                g_rt76LastUniqueUs = nowUs;
            }
            if (!g_presentedFpsMeter.note_present(nowUs, newFrame))
                return;
            g_presentedFps.store(g_presentedFpsMeter.unique_fps,
                                 std::memory_order_relaxed);
            if (g_presentedFpsLogUs == 0u ||
                nowUs - g_presentedFpsLogUs >= 1000000u)
            {
                g_presentedFpsLogUs = nowUs;
                rt76ReadDeclaredPhase();
                const bool movieRecent =
                    g_rt76LastMovieUs != 0 &&
                    nowUs >= g_rt76LastMovieUs &&
                    nowUs - g_rt76LastMovieUs <= 2000000u;
                const auto estimada = ur::gs::rt76::phase_estimated(
                    g_presentedFpsMeter.total, movieRecent);
                const bool declarada =
                    g_rt76DeclaredPhase !=
                    ur::gs::rt76::Phase::Unknown;
                const auto fase = declarada ? g_rt76DeclaredPhase
                                            : estimada;
                char buf[768];
                std::snprintf(
                    buf, sizeof(buf),
                    "GS-RT76 id=rt76-telemetria presented_fps=%u "
                    "unique_fps=%u presented_total=%llu "
                    "unique_total=%llu repeat_total=%llu window_ms=500 "
                    "fase=%s fase_fonte=%s fase_estimada=%s "
                    "present_int_p50_ms=%u present_int_p95_ms=%u "
                    "present_int_p99_ms=%u unique_int_p50_ms=%u "
                    "unique_int_p95_ms=%u unique_int_p99_ms=%u "
                    "present_n_retido=%d unique_n_retido=%d "
                    "dk_barrier_present_full_cum=%llu "
                    "dk_barrier_present_fragments_cum=%llu "
                    "breadcrumb=present%llu/unique%llu/repeat%llu/"
                    "fase_%s",
                    g_presentedFpsMeter.fps,
                    g_presentedFpsMeter.unique_fps,
                    (unsigned long long)g_presentedFpsMeter.total,
                    (unsigned long long)g_presentedFpsMeter.unique_total,
                    (unsigned long long)(g_presentedFpsMeter.total -
                                         g_presentedFpsMeter.unique_total),
                    ur::gs::rt76::phase_name(fase),
                    declarada ? "arquivo" : "estimada",
                    ur::gs::rt76::phase_name(estimada),
                    g_rt76PresentRing.percentile(50),
                    g_rt76PresentRing.percentile(95),
                    g_rt76PresentRing.percentile(99),
                    g_rt76UniqueRing.percentile(50),
                    g_rt76UniqueRing.percentile(95),
                    g_rt76UniqueRing.percentile(99),
                    g_rt76PresentRing.kept, g_rt76UniqueRing.kept,
                    (unsigned long long)g_rt76DkFull.load(
                        std::memory_order_relaxed),
                    (unsigned long long)g_rt76DkFrag.load(
                        std::memory_order_relaxed),
                    (unsigned long long)g_presentedFpsMeter.total,
                    (unsigned long long)g_presentedFpsMeter.unique_total,
                    (unsigned long long)(g_presentedFpsMeter.total -
                                         g_presentedFpsMeter.unique_total),
                    ur::gs::rt76::phase_name(fase));
                urban::log::write(urban::log::Category::Gs,
                                  urban::log::Level::Info, buf);
                // Breadcrumb bounded 1/s em stage.txt (fsync
                // do writeStageFile; nunca por evento/frame).
                char stage[256];
                std::snprintf(
                    stage, sizeof(stage),
                    "rt76-breadcrumb fase=%s fase_fonte=%s "
                    "presented=%llu unique=%llu repeat=%llu "
                    "dk_barrier_present_full=%llu "
                    "dk_barrier_present_fragments=%llu",
                    ur::gs::rt76::phase_name(fase),
                    declarada ? "arquivo" : "estimada",
                    (unsigned long long)g_presentedFpsMeter.total,
                    (unsigned long long)g_presentedFpsMeter.unique_total,
                    (unsigned long long)(g_presentedFpsMeter.total -
                                         g_presentedFpsMeter.unique_total),
                    (unsigned long long)g_rt76DkFull.load(
                        std::memory_order_relaxed),
                    (unsigned long long)g_rt76DkFrag.load(
                        std::memory_order_relaxed));
                urban::log::writeStageFile(stage);
            }
        }

        // v18.4 frente artefatos: flags opt-in (lidas em initialize())
        // + estado do hash por regiao. Ver o bloco no header. Todo o
        // estado e tocado sob g_presentMutex (present/presentImageView)
        // ou na main (initialize/shutdown), sem lock novo.
        bool g_artifactHash = false;
        bool g_artifactBarrier = false;
        bool g_artifactNearest = false;
        ArtifactStats g_artifactStats;
        uint32_t g_hashPrev[kArtifactGridCells] = {};
        uint32_t g_hashHistory[kArtifactHistoryFrames][kArtifactGridCells] = {};
        uint32_t g_hashHistoryCount = 0;
        uint32_t g_hashHistoryNewest = 0;
        uint32_t g_hashWidth = 0, g_hashHeight = 0;
        uint64_t g_hashSeq = 0;
        uint64_t g_hashLinesLogged = 0;
        constexpr uint64_t kHashMaxLogLines = 240u;
        uint32_t g_lastDstRect[4] = {0u, 0u, 0u, 0u};
        bool g_lastDstRectValid = false;

        bool artifactFlagFile(const char *name)
        {
            char path[128];
            std::snprintf(path, sizeof(path), "sdmc:/switch/urban-reign/%s", name);
            if (FILE *flag = std::fopen(path, "rb"))
            {
                std::fclose(flag);
                return true;
            }
            return false;
        }

        void noteDstRect(uint32_t x, uint32_t y, uint32_t w, uint32_t h)
        {
            if (g_lastDstRectValid && (g_lastDstRect[0] != x || g_lastDstRect[1] != y ||
                                       g_lastDstRect[2] != w || g_lastDstRect[3] != h))
                ++g_artifactStats.dstRectChanges;
            g_lastDstRect[0] = x;
            g_lastDstRect[1] = y;
            g_lastDstRect[2] = w;
            g_lastDstRect[3] = h;
            g_lastDstRectValid = true;
        }

        void logArtifactSummary(const char *why)
        {
            const ArtifactStats &s = g_artifactStats;
            char buf[512];
            std::snprintf(buf, sizeof(buf),
                          "artifact diag (%s): direct=%llu sw=%llu src_dim_changes=%llu "
                          "src_offset=%llu dst_rect_changes=%llu overlay_uploads=%llu "
                          "barrier=%llu hash_frames=%llu hash_changed=%llu hash_stale=%llu "
                          "regions_changed=%llu regions_reverted=%llu max_regions=%llu "
                          "copy_queued=%llu copy_skipped=%llu lines_suppressed=%llu "
                          "last_src=%ux%u last_disp=%ux%u",
                          why, (unsigned long long)s.directPresents,
                          (unsigned long long)s.softwarePresents,
                          (unsigned long long)s.srcDimChanges,
                          (unsigned long long)s.srcOffsetPresents,
                          (unsigned long long)s.dstRectChanges,
                          (unsigned long long)s.overlayUploads,
                          (unsigned long long)s.barrierPresents,
                          (unsigned long long)s.hashFrames, (unsigned long long)s.hashChanged,
                          (unsigned long long)s.hashStale,
                          (unsigned long long)s.hashRegionsChanged,
                          (unsigned long long)s.hashRegionsReverted,
                          (unsigned long long)s.hashMaxRegionsChanged,
                          (unsigned long long)s.hashCopyQueued,
                          (unsigned long long)s.hashCopySkipped,
                          (unsigned long long)s.hashLinesSuppressed, s.lastSrcWidth,
                          s.lastSrcHeight, s.lastDisplayWidth, s.lastDisplayHeight);
            urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, buf);
        }

        // Hasheia um quadro apresentado (flag gs_present_hash) e loga
        // a linha de regioes quando algo muda. Leitura do A/B: regiao
        // que REVERTE (volta a hash de quadros atras) enquanto as
        // vizinhas avancam = bloco stale no target/blit; sequencia de
        // quadros com poucas regioes mudando por vez e depois um
        // quadro que muda o resto = passe parcial apresentado;
        // hashes identicos ao painter (software/fullres, mesma
        // resolucao) com blocos na tela = problema depois do target
        // (blit/scale/swapchain), nao no desenho.
        void processHashFrame(const uint8_t *rgba, uint32_t width, uint32_t height,
                              uint32_t strideBytes, const char *source)
        {
            if (!rgba || width == 0u || height == 0u)
                return;
            uint32_t cur[kArtifactGridCells];
            artifactHashRegions(rgba, width, height, strideBytes, cur);
            const bool dimsChanged = width != g_hashWidth || height != g_hashHeight;
            if (dimsChanged)
            {
                g_hashWidth = width;
                g_hashHeight = height;
                g_hashHistoryCount = 0;
                std::memcpy(g_hashPrev, cur, sizeof(cur));
            }
            const ArtifactDiff diff =
                dimsChanged ? ArtifactDiff{kArtifactGridCells, 0u}
                            : artifactDiffRegions(cur, g_hashPrev, g_hashHistory,
                                                  g_hashHistoryCount, g_hashHistoryNewest);
            ++g_hashSeq;
            ++g_artifactStats.hashFrames;
            if (diff.changed > 0u)
            {
                ++g_artifactStats.hashChanged;
                g_artifactStats.hashRegionsChanged += diff.changed;
                g_artifactStats.hashRegionsReverted += diff.reverted;
                if (diff.changed > g_artifactStats.hashMaxRegionsChanged)
                    g_artifactStats.hashMaxRegionsChanged = diff.changed;
                if (g_hashLinesLogged < kHashMaxLogLines)
                {
                    ++g_hashLinesLogged;
                    std::string line;
                    line.reserve(1400u);
                    char head[192];
                    std::snprintf(head, sizeof(head),
                                  "artifact hash seq=%llu src=%s %ux%u changed=%u/%u "
                                  "reverted=%u regions=",
                                  (unsigned long long)g_hashSeq, source, width, height,
                                  diff.changed, kArtifactGridCells, diff.reverted);
                    line = head;
                    char cell[16];
                    for (uint32_t i = 0; i < kArtifactGridCells; ++i)
                    {
                        std::snprintf(cell, sizeof(cell), "%s%08x", i ? "," : "", cur[i]);
                        line += cell;
                    }
                    urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, line);
                }
                else
                    ++g_artifactStats.hashLinesSuppressed;
            }
            else
                ++g_artifactStats.hashStale;
            g_hashHistoryNewest =
                g_hashHistoryCount == 0u
                    ? 0u
                    : (g_hashHistoryNewest + 1u) % kArtifactHistoryFrames;
            std::memcpy(g_hashHistory[g_hashHistoryNewest], cur, sizeof(cur));
            if (g_hashHistoryCount < kArtifactHistoryFrames)
                ++g_hashHistoryCount;
            std::memcpy(g_hashPrev, cur, sizeof(cur));
            if (g_artifactStats.hashFrames % 60u == 0u)
                logArtifactSummary("periodic");
        }

        // Minimal 3x5 bitmap font for "0123456789.FPS " (index: 0-9 digits,
        // 10='.', 11='F', 12='P', 13='S', 14=space): one byte per row, bits
        // 2..0 = pixels left to right.
        static constexpr uint8_t kFpsFont[17][5] = {
            {0x7, 0x5, 0x5, 0x5, 0x7}, // 0
            {0x2, 0x6, 0x2, 0x2, 0x7}, // 1
            {0x7, 0x1, 0x7, 0x4, 0x7}, // 2
            {0x7, 0x1, 0x7, 0x1, 0x7}, // 3
            {0x5, 0x5, 0x7, 0x1, 0x1}, // 4
            {0x7, 0x4, 0x7, 0x1, 0x7}, // 5
            {0x7, 0x4, 0x7, 0x5, 0x7}, // 6
            {0x7, 0x1, 0x2, 0x2, 0x2}, // 7
            {0x7, 0x5, 0x7, 0x5, 0x7}, // 8
            {0x7, 0x5, 0x7, 0x1, 0x7}, // 9
            {0x0, 0x0, 0x0, 0x0, 0x2}, // .
            {0x7, 0x4, 0x6, 0x4, 0x4}, // F
            {0x7, 0x5, 0x7, 0x4, 0x4}, // P
            {0x3, 0x4, 0x2, 0x1, 0x6}, // S
            {0x0, 0x0, 0x0, 0x0, 0x0}, // space
            {0x5, 0x5, 0x5, 0x5, 0x2}, // V (v18.0)
            {0x5, 0x7, 0x7, 0x5, 0x5}, // N (v18.0)
        };

        int fpsGlyphIndex(char c)
        {
            if (c >= '0' && c <= '9')
                return c - '0';
            if (c == '.')
                return 10;
            if (c == 'F')
                return 11;
            if (c == 'P')
                return 12;
            if (c == 'S')
                return 13;
            if (c == 'V')
                return 15;
            if (c == 'N')
                return 16;
            return 14;
        }

        // rt68: desenha "<fps> FPS" verde a 3x em (2,2), com
        // sombra. FPS = presents bem-sucedidos/s medidos nesta
        // camada (direct + software), nao vsync guest.
        // BUG corrigido: o guard antigo exigia height>=40, mas a textura
        // do overlay do present direto tem 24px de altura — o contador
        // sumia justamente no present direto (v17.4). Agora o guard e
        // pelo tamanho real do texto.
        void drawFpsOverlay(uint8_t *frame, uint32_t width, uint32_t height)
        {
            if (!pollOverlayToggle() || frame == nullptr)
                return;
            char text[32];
            std::snprintf(text, sizeof(text), "%u FPS",
                          g_presentedFps.load(std::memory_order_relaxed));
            const uint32_t needW = 8u + static_cast<uint32_t>(std::strlen(text)) * 12u;
            if (width < needW || height < 24u)
                return;
            constexpr uint32_t kScale = 3u;
            constexpr uint32_t kOriginX = 2u;
            constexpr uint32_t kOriginY = 2u;
            for (uint32_t i = 0u; text[i] != '\0'; ++i)
            {
                const uint8_t *glyph = kFpsFont[fpsGlyphIndex(text[i])];
                const uint32_t baseX = kOriginX + i * 4u * kScale;
                for (uint32_t row = 0u; row < 5u; ++row)
                {
                    const uint8_t bits = glyph[row];
                    for (uint32_t col = 0u; col < 3u; ++col)
                    {
                        if ((bits & (1u << (2u - col))) == 0u)
                            continue;
                        for (uint32_t dy = 0u; dy < kScale; ++dy)
                        {
                            for (uint32_t dx = 0u; dx < kScale; ++dx)
                            {
                                const uint32_t px = baseX + col * kScale + dx;
                                const uint32_t py = kOriginY + row * kScale + dy;
                                if (px + 1u < width && py + 1u < height)
                                {
                                    uint8_t *sh = frame + (static_cast<size_t>(py + 1u) * width + px + 1u) * 4u;
                                    sh[0] = sh[1] = sh[2] = 0u;
                                    sh[3] = 255u;
                                }
                                if (px < width && py < height)
                                {
                                    uint8_t *pix = frame + (static_cast<size_t>(py) * width + px) * 4u;
                                    pix[0] = 0u; pix[1] = 255u; pix[2] = 0u; // verde (Victor)
                                    pix[3] = 255u;
                                }
                            }
                        }
                    }
                }
            }
        }

        // Aspect-fit a (w,h) frame into 1280x720, letterboxed.
        void aspectFitRect(uint32_t width, uint32_t height, uint32_t &dstX, uint32_t &dstY, uint32_t &dstWidth,
                           uint32_t &dstHeight)
        {
            const float srcAspect = static_cast<float>(width) / static_cast<float>(height);
            dstWidth = kScreenWidth;
            dstHeight = kScreenHeight;
            if (static_cast<float>(kScreenWidth) / static_cast<float>(kScreenHeight) > srcAspect)
                dstWidth = static_cast<uint32_t>(static_cast<float>(kScreenHeight) * srcAspect);
            else
                dstHeight = static_cast<uint32_t>(static_cast<float>(kScreenWidth) / srcAspect);
            dstX = (kScreenWidth - dstWidth) / 2u;
            dstY = (kScreenHeight - dstHeight) / 2u;
        }

        // ---------------- fallback: libnx framebuffer (v1-v8, unchanged) ----------------
        Framebuffer g_framebuffer{};
        bool g_fbReady = false;

        bool initFramebuffer()
        {
            if (g_fbReady)
                return true;
            const Result result = framebufferCreate(&g_framebuffer, nwindowGetDefault(), kScreenWidth,
                                                    kScreenHeight, PIXEL_FORMAT_RGBA_8888, 2);
            if (R_FAILED(result))
            {
                char buf[160];
                std::snprintf(buf, sizeof(buf),
                              "framebufferCreate FAILED result=0x%x (swapchain dona do NWindow?)",
                              unsigned(result));
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Error, buf);
                return false;
            }
            if (R_FAILED(framebufferMakeLinear(&g_framebuffer)))
            {
                framebufferClose(&g_framebuffer);
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                  "framebufferMakeLinear FAILED");
                return false;
            }
            g_fbReady = true;
            urban::log::write(urban::log::Category::Gs, urban::log::Level::Info,
                              "framebuffer initialized 1280x720");
            return true;
        }

        void shutdownFramebuffer()
        {
            if (!g_fbReady)
                return;
            framebufferClose(&g_framebuffer);
            g_fbReady = false;
        }

        // Shared blit: aspect-fit the RGBA frame into 1280x720, letterboxed.
        // Returns false when the framebuffer is not ready or has no buffer.
        bool blitFrame(const uint8_t *rgba, uint32_t width, uint32_t height)
        {
            if (!g_fbReady || !rgba || width == 0u || height == 0u)
                return false;
            uint32_t dstX = 0u, dstY = 0u, dstWidth = 0u, dstHeight = 0u;
            aspectFitRect(width, height, dstX, dstY, dstWidth, dstHeight);

            uint32_t strideBytes = 0u;
            uint8_t *fb = static_cast<uint8_t *>(framebufferBegin(&g_framebuffer, &strideBytes));
            if (!fb)
                return false;
            std::memset(fb, 0, static_cast<size_t>(strideBytes) * kScreenHeight);
            for (uint32_t y = 0u; y < dstHeight; ++y)
            {
                const uint32_t srcY = y * height / dstHeight;
                const uint8_t *srcRow = rgba + static_cast<size_t>(srcY) * width * 4u;
                uint8_t *dstRow = fb + static_cast<size_t>(dstY + y) * strideBytes + static_cast<size_t>(dstX) * 4u;
                for (uint32_t x = 0u; x < dstWidth; ++x)
                {
                    const uint32_t srcX = x * width / dstWidth;
                    std::memcpy(dstRow + static_cast<size_t>(x) * 4u, srcRow + static_cast<size_t>(srcX) * 4u, 4u);
                }
            }
            framebufferEnd(&g_framebuffer);
            return true;
        }

        // ---------------- deko3d backend (v9) ----------------
        DkDevice g_device = nullptr;
        DkMemBlock g_fbMemBlock = nullptr; // swapchain images backing
        DkImage g_swapImages[3];          // v19: 3 imagens (gs_present_double_off = 2)
        DkSwapchain g_swapchain = nullptr;
        DkQueue g_queue = nullptr;
        DkMemBlock g_stageMemBlock = nullptr; // staging buffer (CPU-mapped)
        void *g_stageCpu = nullptr;
        DkMemBlock g_texMemBlock = nullptr; // texture image backing
        DkImage g_texImage;                 // opaque struct
        // Passo 1 degraus GPU (23/12/2026, flag gs_deko_present,
        // default OFF = caminho atual intacto): anel de upload de 3
        // frames (staging+tex por slot) com quarentena por fence --
        // slot so reescrito apos o fence do submit de 3 atras
        // (ur::present::present_ring_step, prova host
        // test_present_ring). VRAM do GS segue unica autoridade; o
        // anel transporta o RGBA do scanout byte a byte. Falha de
        // alocacao do anel = ring off, present atual segue.
        bool g_dekoPresentRing = false;
        // Telemetria separada (GPT/Gemini 23/12): classify/submit/
        // present/wait nunca num tempo so. Passo1 classify=0 (sem
        // draw GPU); wait = fence quarentena, present = memcpy+record.
        uint64_t g_ringPresents = 0, g_ringWaitUs = 0, g_ringWaitMaxUs = 0;
        uint64_t g_ringPresentUs = 0;
        DkMemBlock g_ringStageMemBlock = nullptr;
        void *g_ringStageCpu = nullptr;
        uint32_t g_ringStageStride = 0;
        DkMemBlock g_ringTexMemBlock = nullptr;
        DkImage g_ringTexImages[3];
        // rt69 frente C: recursos do present do filme (init preguicoso
        // em initMoviePresent, destruidos em shutdownDeko3d).
        DkMemBlock g_movieStageMem = nullptr;
        void *g_movieStageCpu = nullptr;
        DkMemBlock g_movieImgMem = nullptr;
        DkImage g_movieImages[3];  // Y, U, V (R8)
        DkMemBlock g_movieDescMem = nullptr;
        DkMemBlock g_movieCodeMem = nullptr;
        DkShader g_movieVsh{}, g_movieFsh{};
        bool g_movieReady = false;
        bool g_movieInitFailed = false;
        DkFence g_movieFence{};
        bool g_movieFenceUsed = false;
        uint64_t g_moviePresents = 0;
        DkMemBlock g_cmdMemBlock = nullptr; // cmdbuf ring (3 x 16KB)
        DkCmdBuf g_cmdbuf = nullptr;
        uint32_t g_cmdSlot = 0u;
        bool g_dekoReady = false;
        bool g_queueErrorLogged = false;
        uint32_t g_overlayRate = 0xFFFFFFFFu; // v17.0 overlay tex state
        // v17.2 (regressão v17.1 — travou o Switch no boot): NENHUMA
        // espera sem timeout neste caminho. O fence abaixo é sinalizado
        // após cada submit do present (staging, direto, overlay) e
        // esperado COM timeout antes de adquirir a próxima imagem /
        // reusar staging+tex — substitui os dkQueueWaitIdle sem saída
        // que prendiam a main/worker numa fila travada. Timeout =
        // fila declarada morta: present deko3d para e o software tenta
        // o framebuffer libnx (objetos deko3d vazados de propósito —
        // destruir uma fila travada pode travar de novo).
        DkFence g_presentFence{};
        bool g_presentFenceUsed = false;
        // v19 present double-buffer 3 slots (gs_present_double_off
        // reverte p/ 2 imagens + espera do ultimo fence): swapchain
        // com 3 imagens e anel de 3 fences; o present direto espera
        // o fence de 2 presents atras (slot de cmd reusado e o de 3
        // atras, ja concluido na fila serial), nao o ultimo. Staging
        // (software/overlay/hash) segue esperando o ultimo fence.
        bool g_presentDouble = true;
        DkFence g_fenceRing[3]{};
        bool g_fenceRingUsed[3] = {};
        uint64_t g_presentSeq = 0;
        uint64_t g_presentEarlyWaits = 0;
        // v18.4: readback do hash por regiao (gs_present_hash). Um
        // buffer so: a copia do present N e hasheada no present N+1
        // apos waitPresentFence(), antes de qualquer reuso.
        DkMemBlock g_hashMemBlock = nullptr;
        uint8_t *g_hashCpu = nullptr;
        bool g_hashCopyPending = false;
        uint32_t g_hashPendingWidth = 0, g_hashPendingHeight = 0;
        // v17.3 (present direto ligado por padrão): o present direto
        // grava no MESMO cmdbuf/slots/staging do present staging, mas
        // roda no GS worker, enquanto o staging roda na main. Sem
        // serializar a GRAVAÇÃO inteira (só o submit era serializado),
        // um present direto do quadro N+1 podia gravar por cima do
        // staging do quadro N. Este mutex cobre gravação+submit dos
        // dois caminhos; a espera dentro dele é o fence de 2 s (o
        // acquire segue sem API de timeout — ver abaixo).
        std::mutex g_presentMutex;
        std::atomic<bool> g_queueDead{false};
        // rt24b: sub-stage do present p/ watchdog nomear
        // (0 idle 1 fence 2 acquire 3 record/submit) e
        // timeouts de fence consecutivos (pico legitimo pula
        // o present; so sem progresso ~3s mata a fila).
        std::atomic<uint32_t> g_presentStage{0};
        std::atomic<uint64_t> g_fenceTimeouts{0};
        uint64_t g_fenceTimeoutStreakMs = 0;
        bool g_fbFallbackTried = false;
        constexpr int64_t kPresentFenceTimeoutNs = 2000000000ll; // 2 s

        void markQueueDead(const char *where)
        {
            if (g_queueDead.exchange(true))
                return;
            urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                              std::string("deko3d: queue declared dead (") + where +
                                  ") — deko present off, software framebuffer fallback");
        }

        // rt24c (crash de boot rt24b, log urban__40): present e
        // acessorio com fallback framebuffer; excecao aqui
        // NUNCA pode derrubar o boot/EE (na rt24b ela subiu ate
        // o try/catch do PS2Runtime::initialize, cuja mensagem
        // ia so p/ std::cerr, invisivel no urban.log, e o boot
        // morreu sem nomear a causa). Toda excecao de present
        // e capturada, logada nomeada no arquivo (where +
        // e.what() + contador), a fila e declarada morta
        // (decisao pura gpu_fault_recovery) e o chamador segue
        // no fallback. Log pode alocar (std::string): se ate o
        // log lancar, engole -- nunca propagar daqui.
        std::atomic<uint64_t> g_presentExceptions{0};
        void logPresentException(const char *where, const char *what)
        {
            const uint64_t n =
                g_presentExceptions.fetch_add(1, std::memory_order_relaxed) + 1;
            g_presentStage.store(0, std::memory_order_relaxed);
            try
            {
                char buf[384];
                std::snprintf(buf, sizeof(buf),
                              "GS-WATCHDOG rt32 present_exception where=%s "
                              "what=%s count=%llu: fila morta, fallback "
                              "framebuffer, boot/jogo segue",
                              where, what ? what : "unknown",
                              (unsigned long long)n);
                urban::log::write(urban::log::Category::Gs,
                                  urban::log::Level::Error, buf);
            }
            catch (...)
            {
            }
            if (ur::gs::gpu_fault_recovery(true, g_queueDead.load()) ==
                ur::gs::GpuFaultRecovery::MarkQueueDeadFallback)
                markQueueDead(where);
        }

        // Espera o fence do último submit do present com timeout.
        // True = fila viva (ou nada submetido ainda). False = timeout,
        // fila morta marcada; o chamador NÃO adquire imagem nem espera
        // mais nada na fila.
        // rt24: teto curto configuravel; direct present espera o
        // fence do ULTIMO present (nao early seq-2) com 250ms --
        // acquire da swapchain nao tem timeout, so adquire com
        // a fila provada viva (log sepu: worker preso, fila GS
        // 7/8, main presa, EE girando). Estourou = fila morta
        // nomeada + fallback framebuffer, controle devolvido.
        constexpr int64_t kPresentFenceTimeoutShortNs = 250000000ll;
        bool waitPresentFence(const char *where, bool early = false,
                              int64_t timeoutNs = kPresentFenceTimeoutNs)
        {
            if (!g_presentFenceUsed)
                return true;
            DkFence *fence = &g_presentFence;
            if (early && g_presentDouble && g_presentSeq >= 2u &&
                g_fenceRingUsed[(g_presentSeq - 2u) % 3u])
            {
                fence = &g_fenceRing[(g_presentSeq - 2u) % 3u];
                ++g_presentEarlyWaits;
            }
            g_presentStage.store(1, std::memory_order_relaxed);
            const bool okWait =
                dkFenceWait(fence, timeoutNs) == DkResult_Success;
            g_presentStage.store(0, std::memory_order_relaxed);
            if (okWait)
            {
                g_fenceTimeoutStreakMs = 0;
                return true;
            }
            ++g_fenceTimeouts;
            if (timeoutNs <= kPresentFenceTimeoutShortNs)
            {
                // rt24b: pico >250ms nao mata a fila de vez;
                // pula este present (sem acquire) e so declara
                // morta apos ~3s consecutivos sem o fence andar.
                g_fenceTimeoutStreakMs += uint64_t(timeoutNs / 1000000ll);
                if (g_fenceTimeoutStreakMs < 3000u)
                    return false;
            }
            markQueueDead(where);
            return false;
        }

        // Sinaliza fence do present + anel (chamar sob queueSubmitMutex,
        // apos dkQueueSubmitCommands).
        void signalPresentFenceLocked()
        {
            dkQueueSignalFence(g_queue, &g_presentFence, true);
            g_presentFenceUsed = true;
            dkQueueSignalFence(g_queue, &g_fenceRing[g_presentSeq % 3u], true);
            g_fenceRingUsed[g_presentSeq % 3u] = true;
            ++g_presentSeq;
        }

        // rt24b (bloqueio GPT): acquire com RECUPERACAO. O
        // dkQueueAcquireImage/dkSwapchainAcquireImage pode
        // bloquear sem timeout (dequeue do compositor); na
        // rt24 ele rodava na thread do present sob
        // queueSubmitMutex -- travado, prendia worker+main e
        // todos os submits. Agora roda em thread dedicada SEM
        // o mutex de submit; o chamador espera no maximo
        // kGpuAcquireTimeoutMs. Estourou: fila declarada morta,
        // fallback framebuffer, thread vazada (nunca join) e
        // o slot tardio e descartado (nunca present dele).
        // Fence do acquire esperado com o mesmo teto no
        // chamador (imagem escrevivel provada, nao so slot).
        struct AcquireWorker
        {
            std::mutex mutex;
            std::condition_variable cv;
            // rt26 (log 7oua "tudo preto", ENOSYS no 1o
            // acquire): NUNCA std::thread::detach() no Switch
            // -- libnx nao registra __syscall_thread_detach,
            // pthread_detach retorna ENOSYS e o libstdc++
            // lanca system_error("Function not implemented"),
            // que matava a fila no test frame e o fallback
            // framebuffer nao apresentava (swapchain dona do
            // NWindow). Thread nasce via pthread_create com
            // stack explicito e handle guardado, sem detach
            // nem join (padrao poll thread de input v18.3).
            pthread_t thread{};
            // rt26: thread dentro do dkSwapchainAcquireImage
            // agora (fallback nao pode destruir a swapchain).
            std::atomic<bool> inAcquire{false};
            bool started = false;
            bool request = false;
            bool done = false;
            bool abandoned = false;
            // rt24c: worker falhou (TLS sem bloco, excecao no
            // acquire/wait) -- chamador declara fila morta e
            // nunca mais pede acquire (sem retry em loop).
            bool failed = false;
            int slot = -1;
            DkFence fence{};
        };
        AcquireWorker g_acquire;
        uint64_t g_acquireTimeouts = 0;
        // rt24c: corpo da thread de acquire. PRIMEIRA linha e
        // o init de TLS, igual a TODAS as outras threads
        // worker do projeto (GS worker, VU/GIF, IOP, card,
        // input): no libnx TPIDR_EL0 nasce 0 e o primeiro
        // acesso thread_local e data abort silencioso
        // (ps2_switch_tls.h). A rt24b nao inicializava aqui.
        // Se o aligned_alloc do bloco falhar, TPIDR segue 0:
        // detecta, marca failed/abandoned, loga nomeado e sai
        // SEM tocar deko3d/libnx (que nao tem garantia
        // documentada de nao usar TLS real nesta thread).
        // Nenhuma excecao escapa daqui (escapar = terminate =
        // processo morto sem log): catch-all marca failed,
        // acorda o chamador e a thread termina.
        void acquireWorkerMain()
        {
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
            ps2x::switch_tls::initWorkerThreadTls();
#if defined(__SWITCH__)
            {
                uintptr_t tpidr = 0;
                asm volatile("mrs %0, tpidr_el0" : "=r"(tpidr));
                if (tpidr == 0)
                {
                    {
                        std::lock_guard<std::mutex> lk(g_acquire.mutex);
                        g_acquire.failed = true;
                        g_acquire.abandoned = true;
                        g_acquire.done = true;
                        g_acquire.request = false;
                    }
                    g_acquire.cv.notify_all();
                    urban::log::write(
                        urban::log::Category::Gs, urban::log::Level::Error,
                        "GS-WATCHDOG rt32 acquire_tls_failed: TPIDR_EL0=0 "
                        "apos initWorkerThreadTls (aligned_alloc null?), "
                        "thread de acquire encerrada sem tocar deko3d, "
                        "fila morta, fallback framebuffer");
                    return;
                }
            }
#endif
#endif
            try
            {
                for (;;)
                {
                    DkSwapchain swapchain = nullptr;
                    {
                        std::unique_lock<std::mutex> lk(g_acquire.mutex);
                        g_acquire.cv.wait(lk, [] {
                            return g_acquire.request || g_acquire.abandoned;
                        });
                        if (g_acquire.abandoned)
                            return;
                        swapchain = g_swapchain;
                        if (!swapchain)
                            return;  // rt26 fallback destruiu
                        // rt26 race fechada: inAcquire nasce SOB
                        // o mutex. Fallback decide/destroi sob o
                        // mesmo mutex: ou ve inAcquire=true e
                        // bloqueia, ou marca abandoned antes e
                        // esta thread nunca entra no acquire.
                        g_acquire.inAcquire.store(
                            true, std::memory_order_release);
                    }
                    int slot = -1;
                    DkFence fence{};
                    dkSwapchainAcquireImage(swapchain, &slot, &fence);
                    {
                        std::lock_guard<std::mutex> lk(g_acquire.mutex);
                        g_acquire.inAcquire.store(
                            false, std::memory_order_release);
                        g_acquire.slot = slot;
                        g_acquire.fence = fence;
                        g_acquire.done = true;
                        g_acquire.request = false;
                    }
                    g_acquire.cv.notify_all();
                }
            }
            catch (const std::exception &e)
            {
                g_acquire.inAcquire.store(false, std::memory_order_release);
                {
                    std::lock_guard<std::mutex> lk(g_acquire.mutex);
                    g_acquire.failed = true;
                    g_acquire.abandoned = true;
                    g_acquire.done = true;
                    g_acquire.request = false;
                    g_acquire.slot = -1;
                }
                g_acquire.cv.notify_all();
                logPresentException("acquire worker thread rt26", e.what());
            }
            catch (...)
            {
                g_acquire.inAcquire.store(false, std::memory_order_release);
                {
                    std::lock_guard<std::mutex> lk(g_acquire.mutex);
                    g_acquire.failed = true;
                    g_acquire.abandoned = true;
                    g_acquire.done = true;
                    g_acquire.request = false;
                    g_acquire.slot = -1;
                }
                g_acquire.cv.notify_all();
                logPresentException("acquire worker thread rt26",
                                    "unknown exception");
            }
        }
        void *acquireWorkerEntry(void *)
        {
            acquireWorkerMain();
            return nullptr;
        }
        int acquireImageTimeout(const char *where)
        {
            if (g_queueDead.load() || !g_swapchain)
                return -1;
            // rt24c: std::thread ctor, cv.wait_for, steady_clock
            // e lock podem lancar (system_error/bad_alloc). Na
            // rt24b isso subia ate o boot e matava a
            // inicializacao sem log no arquivo. Aqui: captura,
            // abandona a thread de acquire (nunca retry em
            // loop), fila morta nomeada, retorna -1 e o
            // chamador cai no fallback framebuffer.
            try
            {
                std::unique_lock<std::mutex> lock(g_acquire.mutex);
                if (g_acquire.abandoned || g_acquire.failed)
                    return -1;
                if (!g_acquire.started)
                {
                    // rt26: pthread_create sem detach (detach =
                    // ENOSYS no libnx, log 7oua). Stack explicito
                    // 1MB igual poll thread de input. started so
                    // com rc=0; rc!=0 abandona nomeado, fila
                    // morta, fallback framebuffer apresenta.
                    pthread_attr_t attr{};
                    pthread_attr_init(&attr);
                    pthread_attr_setstacksize(&attr, 1024u * 1024u);
                    const int rc = pthread_create(&g_acquire.thread, &attr,
                                                  acquireWorkerEntry, nullptr);
                    pthread_attr_destroy(&attr);
                    if (rc != 0)
                    {
                        g_acquire.abandoned = true;
                        g_acquire.failed = true;
                        lock.unlock();
                        char buf[256];
                        std::snprintf(buf, sizeof(buf),
                                      "GS-WATCHDOG rt32 acquire_thread_create_failed rc=%d: "
                                      "fila morta, fallback framebuffer, boot/jogo segue",
                                      rc);
                        urban::log::write(urban::log::Category::Gs,
                                          urban::log::Level::Error, buf);
                        markQueueDead(where);
                        return -1;
                    }
                    g_acquire.started = true;
                    urban::log::write(urban::log::Category::Gs,
                                      urban::log::Level::Info,
                                      "GS-WATCHDOG rt32 acquire_thread_started pthread_create sem detach");
                }
                g_acquire.done = false;
                g_acquire.slot = -1;
                g_acquire.request = true;
                const auto t0 = std::chrono::steady_clock::now();
                g_acquire.cv.notify_all();
                const bool finished = g_acquire.cv.wait_for(
                    lock, std::chrono::milliseconds(ur::gs::kGpuAcquireTimeoutMs),
                    [] { return g_acquire.done; });
                const uint64_t elapsedMs = uint64_t(
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0).count());
                if (g_acquire.failed)
                {
                    g_acquire.abandoned = true;
                    lock.unlock();
                    logPresentException(where,
                                        "acquire worker failed (ver log rt26)");
                    return -1;
                }
                if (!finished ||
                    ur::gs::gpu_acquire_result(false, finished, elapsedMs,
                                               ur::gs::kGpuAcquireTimeoutMs) !=
                        ur::gs::GpuAcquireResult::Ok)
                {
                    g_acquire.abandoned = true;
                    g_acquire.request = false;
                    ++g_acquireTimeouts;
                    lock.unlock();
                    g_acquire.cv.notify_all();  // rt26
                    markQueueDead(where);
                    urban::log::write(urban::log::Category::Gs,
                                      urban::log::Level::Error,
                                      "GS-WATCHDOG rt32 acquire_timeout: fila morta, "
                                      "thread de acquire vazada, slot tardio descartado, "
                                      "fallback framebuffer");
                    return -1;
                }
                const int slot = g_acquire.slot;
                DkFence fence = g_acquire.fence;
                lock.unlock();
                if (slot < 0)
                    return -1;
                if (dkFenceWait(&fence, int64_t(ur::gs::kGpuAcquireTimeoutMs) * 1000000ll) !=
                    DkResult_Success)
                {
                    ++g_acquireTimeouts;
                    markQueueDead(where);
                    urban::log::write(urban::log::Category::Gs,
                                      urban::log::Level::Error,
                                      "GS-WATCHDOG rt32 acquire_fence_timeout: fila "
                                      "morta, slot descartado, fallback framebuffer");
                    return -1;
                }
                return slot;
            }
            catch (const std::exception &e)
            {
                // Mutex ja desenrolado pelo unique_lock. Abandona
                // p/ nunca reusar estado parcial nem tentar
                // nascer a thread de novo a cada present.
                try
                {
                    std::lock_guard<std::mutex> lk(g_acquire.mutex);
                    g_acquire.abandoned = true;
                    g_acquire.request = false;
                    // rt26: sem detach nunca (ENOSYS libnx);
                    // handle pthread vazado de proposito.
                }
                catch (...)
                {
                }
                g_acquire.cv.notify_all();
                logPresentException(where, e.what());
                return -1;
            }
            catch (...)
            {
                try
                {
                    std::lock_guard<std::mutex> lk(g_acquire.mutex);
                    g_acquire.abandoned = true;
                    g_acquire.request = false;
                    // rt26: sem detach nunca (ENOSYS libnx);
                    // handle pthread vazado de proposito.
                }
                catch (...)
                {
                }
                g_acquire.cv.notify_all();
                logPresentException(where, "unknown exception");
                return -1;
            }
        }

        // v18.4: aloca (1x, so com gs_present_hash) o buffer CPU do
        // readback do present direto. False = sem buffer (contador
        // copy_skipped; o present segue normal, sem hash).
        bool ensureHashBuffer()
        {
            if (g_hashMemBlock && g_hashCpu)
                return true;
            DkMemBlockMaker memBlockMaker;
            dkMemBlockMakerDefaults(&memBlockMaker, g_device, kTexWidth * kTexHeight * 4u);
            memBlockMaker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
            g_hashMemBlock = dkMemBlockCreate(&memBlockMaker);
            if (!g_hashMemBlock)
                return false;
            g_hashCpu = static_cast<uint8_t *>(dkMemBlockGetCpuAddr(g_hashMemBlock));
            if (!g_hashCpu)
            {
                dkMemBlockDestroy(g_hashMemBlock);
                g_hashMemBlock = nullptr;
                return false;
            }
            return true;
        }

        // v18.4 A/B opt-in: barrier total antes do blit do present
        // (gs_present_barrier) e filtro do blit principal
        // (gs_present_nearest). Sem flag, nada muda.
        void artifactBarrierBeforeBlit(bool forceDirect = false)
        {
            // rt38: barrier incondicional antes do blit direct
            // (antes so flag opt-in gs_present_barrier).
            // rt42 (experimento isolado, base rt40c): SO o modo da
            // barrier pre-blit DIRECT muda Full->Fragments,
            // mantendo as mesmas invalidate flags. Ideia (vcs_nx,
            // GPL, so ideia): transferencia pos-render pede
            // ordenacao de fragmentos (cache tiled Maxwell);
            // Full so idle. Caminho software opt-in
            // (gs_present_barrier) segue Full. Correcao NAO
            // declarada: gate e pisca zero na tela, mesma
            // cena/clock (docs/AUDITORIA-DEKO3D-VCSNX.md).
            if (!g_artifactBarrier && !forceDirect)
                return;
            rt76PresentDkBarrier(g_cmdbuf,
                            forceDirect ? DkBarrier_Fragments : DkBarrier_Full,
                            DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader |
                                DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors |
                                DkInvalidateFlags_Zcull);
            ++g_artifactStats.barrierPresents;
            if (forceDirect && (g_artifactStats.barrierPresents == 1u || (g_artifactStats.barrierPresents % 300u) == 0u))
            {
                char b41[128];
                std::snprintf(b41, sizeof(b41),
                              "GS-RT76 id=rt76-telemetria barrier_blit_cum=%llu mode=fragments",
                              (unsigned long long)g_artifactStats.barrierPresents);
                urban::log::write(urban::log::Category::Gs,
                                  urban::log::Level::Info, b41);
            }
        }

        uint32_t artifactBlitFilter()
        {
            return g_artifactNearest ? DkBlitFlag_FilterNearest : DkBlitFlag_FilterLinear;
        }

        // Saída do caminho antigo quando a fila morre: framebuffer
        // libnx (o present software da v1-v8 / force_sw_present).
        // Tentado uma vez; se o nwindow recusar (swapchain ainda dono
        // dele), os presents são pulados e o jogo segue sem imagem —
        // nunca uma espera sem saída. Só é chamado com a fila já
        // morta, ou seja, o pior caso é continuar como já estava.
        bool g_fbFallbackPresentedLogged = false;
        bool g_fbFallbackBlockedLogged = false;
        uint64_t g_fbFallbackPresents = 0;
        bool tryFramebufferFallback()
        {
            if (g_fbReady)
                return true;
            if (g_fbFallbackTried)
                return false;
            g_fbFallbackTried = true;
            urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                              "deko3d: trying libnx framebuffer fallback (deko objects leaked, queue not destroyed)");
            if (initFramebuffer())
            {
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Info,
                                  "present backend: framebuffer (fallback after dead deko queue)");
                return true;
            }
            // rt26 (log 7oua): framebufferCreate falha enquanto
            // a swapchain deko3d e dona do NWindow -- fallback
            // que nao apresenta = tela preta p/ sempre. Fila ja
            // morta e thread de acquire fora do
            // dkSwapchainAcquireImage: destroi a swapchain
            // (imagens/memblock vazados, nunca liberados) e
            // tenta de novo. Thread dentro do acquire:
            // compositor travado, destruir em uso e pior --
            // bloqueia nomeado, presents pulados.
            // rt26: decisao + abandoned + retirada do ponteiro
            // sob o mutex do acquire (worker marca inAcquire
            // sob o mesmo mutex). Destroy fora do mutex, mas
            // worker novo nao entra: abandoned/g_swapchain null.
            DkSwapchain doomed = nullptr;
            ur::gs::GpuFallbackRecovery recovery;
            {
                std::lock_guard<std::mutex> lk(g_acquire.mutex);
                recovery = ur::gs::gpu_fallback_recovery(
                    g_fbReady, true, g_swapchain != nullptr,
                    g_acquire.inAcquire.load(
                        std::memory_order_acquire));
                if (recovery ==
                    ur::gs::GpuFallbackRecovery::
                        DestroySwapchainRetry)
                {
                    doomed = g_swapchain;
                    g_swapchain = nullptr;
                    g_acquire.abandoned = true;
                    g_acquire.request = false;
                }
            }
            if (recovery == ur::gs::GpuFallbackRecovery::DestroySwapchainRetry)
            {
                g_acquire.cv.notify_all();
                dkSwapchainDestroy(doomed);
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                  "GS-WATCHDOG rt32 fallback_swapchain_destroyed: swapchain destruida p/ framebuffer assumir o NWindow, tentando de novo");
                if (initFramebuffer())
                {
                    urban::log::write(urban::log::Category::Gs, urban::log::Level::Info,
                                      "present backend: framebuffer (fallback rt28b apos destruir swapchain)");
                    return true;
                }
            }
            else if (recovery == ur::gs::GpuFallbackRecovery::BlockedAcquireInflight)
            {
                // Nao marca tried p/ sempre: se o acquire
                // tardio voltar, o proximo present tenta o
                // fallback de novo (log uma vez so).
                g_fbFallbackTried = false;
                if (!g_fbFallbackBlockedLogged)
                {
                    g_fbFallbackBlockedLogged = true;
                    urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                      "GS-WATCHDOG rt32 fallback_blocked_acquire_inflight: thread presa no dkSwapchainAcquireImage, swapchain NAO destruida, presents pulados ate o acquire voltar");
                }
                return false;
            }
            urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                              "deko3d: framebuffer fallback FAILED - presents skipped, game continues");
            return false;
        }

        void shutdownDeko3d()
        {
            // rt24b: thread de acquire pode estar no dequeue;
            // abandona e vaza a swapchain (destruir em uso pode
            // travar/crashar o shutdown).
            {
                std::lock_guard<std::mutex> lk(g_acquire.mutex);
                if (g_acquire.started)
                {
                    g_acquire.abandoned = true;
                    g_acquire.cv.notify_all();
                    g_dekoReady = false;
                    return;
                }
            }
            // v17.2: espera com timeout, nunca WaitIdle sem saída. Fila
            // morta/em erro ou fence que não sinaliza em 1 s: vaza os
            // objetos deko3d (processo saindo; destruir fila travada
            // pode travar o shutdown).
            if (g_queue && (g_queueDead.load() || dkQueueIsInErrorState(g_queue) ||
                            (g_presentFenceUsed &&
                             dkFenceWait(&g_presentFence, 1000000000ll) != DkResult_Success)))
            {
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                  "deko3d shutdown: queue not drained in 1s — leaking deko objects");
                g_dekoReady = false;
                return;
            }
            if (g_queue)
            {
                dkQueueDestroy(g_queue);
                g_queue = nullptr;
            }
            if (g_cmdbuf)
            {
                dkCmdBufDestroy(g_cmdbuf);
                g_cmdbuf = nullptr;
            }
            if (g_cmdMemBlock)
            {
                dkMemBlockDestroy(g_cmdMemBlock);
                g_cmdMemBlock = nullptr;
            }
            if (g_swapchain)
            {
                dkSwapchainDestroy(g_swapchain);
                g_swapchain = nullptr;
            }
            if (g_fbMemBlock)
            {
                dkMemBlockDestroy(g_fbMemBlock);
                g_fbMemBlock = nullptr;
            }
            if (g_texMemBlock)
            {
                dkMemBlockDestroy(g_texMemBlock);
                g_texMemBlock = nullptr;
            }
            if (g_ringTexMemBlock)
            {
                dkMemBlockDestroy(g_ringTexMemBlock);
                g_ringTexMemBlock = nullptr;
            }
            if (g_ringStageMemBlock)
            {
                dkMemBlockDestroy(g_ringStageMemBlock);
                g_ringStageMemBlock = nullptr;
                g_ringStageCpu = nullptr;
            }
            g_dekoPresentRing = false;
            if (g_stageMemBlock)
            {
                dkMemBlockDestroy(g_stageMemBlock);
                g_stageMemBlock = nullptr;
                g_stageCpu = nullptr;
            }
            if (g_hashMemBlock)
            {
                dkMemBlockDestroy(g_hashMemBlock);
                g_hashMemBlock = nullptr;
                g_hashCpu = nullptr;
                g_hashCopyPending = false;
            }
            // rt69 frente C: recursos do present do filme.
            if (g_movieStageMem) { dkMemBlockDestroy(g_movieStageMem); g_movieStageMem = nullptr; g_movieStageCpu = nullptr; }
            if (g_movieImgMem) { dkMemBlockDestroy(g_movieImgMem); g_movieImgMem = nullptr; }
            if (g_movieDescMem) { dkMemBlockDestroy(g_movieDescMem); g_movieDescMem = nullptr; }
            if (g_movieCodeMem) { dkMemBlockDestroy(g_movieCodeMem); g_movieCodeMem = nullptr; }
            g_movieReady = false;
            g_movieFenceUsed = false;
            if (g_device)
            {
                dkDeviceDestroy(g_device);
                g_device = nullptr;
            }
            g_dekoReady = false;
        }

        // Each step logs its own failure; on any failure the partial state is
        // destroyed so the framebuffer fallback starts clean.
        bool initDeko3d()
        {
            if (g_dekoReady)
                return true;

            DkDeviceMaker deviceMaker;
            dkDeviceMakerDefaults(&deviceMaker);
            g_device = dkDeviceCreate(&deviceMaker);
            if (!g_device)
            {
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                  "deko3d: dkDeviceCreate FAILED");
                return false;
            }

            // Swapchain images: render + present + 2D engine (blit target).
            DkImageLayoutMaker imageLayoutMaker;
            dkImageLayoutMakerDefaults(&imageLayoutMaker, g_device);
            imageLayoutMaker.flags = DkImageFlags_UsageRender | DkImageFlags_UsagePresent |
                                     DkImageFlags_Usage2DEngine | DkImageFlags_HwCompression;
            imageLayoutMaker.format = DkImageFormat_RGBA8_Unorm;
            imageLayoutMaker.dimensions[0] = kScreenWidth;
            imageLayoutMaker.dimensions[1] = kScreenHeight;
            DkImageLayout framebufferLayout;
            dkImageLayoutInitialize(&framebufferLayout, &imageLayoutMaker);
            uint32_t framebufferSize = dkImageLayoutGetSize(&framebufferLayout);
            const uint32_t framebufferAlign = dkImageLayoutGetAlignment(&framebufferLayout);
            framebufferSize = (framebufferSize + framebufferAlign - 1u) & ~(framebufferAlign - 1u);

            DkMemBlockMaker memBlockMaker;
            g_presentDouble = !artifactFlagFile("gs_present_double_off");
            const uint32_t swapCount = g_presentDouble ? 3u : 2u;
            dkMemBlockMakerDefaults(&memBlockMaker, g_device, swapCount * framebufferSize);
            memBlockMaker.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
            g_fbMemBlock = dkMemBlockCreate(&memBlockMaker);
            if (!g_fbMemBlock)
            {
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                  "deko3d: framebuffer memblock FAILED");
                shutdownDeko3d();
                return false;
            }
            DkImage const *swapchainImages[3];
            for (unsigned i = 0u; i < swapCount; ++i)
            {
                swapchainImages[i] = &g_swapImages[i];
                dkImageInitialize(&g_swapImages[i], &framebufferLayout, g_fbMemBlock, i * framebufferSize);
            }

            DkSwapchainMaker swapchainMaker;
            dkSwapchainMakerDefaults(&swapchainMaker, g_device, nwindowGetDefault(), swapchainImages, swapCount);
            g_swapchain = dkSwapchainCreate(&swapchainMaker);
            if (!g_swapchain)
            {
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                  "deko3d: dkSwapchainCreate FAILED");
                shutdownDeko3d();
                return false;
            }

            // Staging buffer: CPU writes the frame, GPU reads it. Tightly
            // packed (rowLength 0 in the copy), CpuUncached so the GPU sees
            // the writes without a flush.
            dkMemBlockMakerDefaults(&memBlockMaker, g_device, kTexWidth * kTexHeight * 4u);
            memBlockMaker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
            g_stageMemBlock = dkMemBlockCreate(&memBlockMaker);
            if (!g_stageMemBlock)
            {
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                  "deko3d: staging memblock FAILED");
                shutdownDeko3d();
                return false;
            }
            g_stageCpu = dkMemBlockGetCpuAddr(g_stageMemBlock);
            if (!g_stageCpu)
            {
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                  "deko3d: staging cpu addr NULL");
                shutdownDeko3d();
                return false;
            }

            // Frame texture: 2D engine source (blit) and copy destination.
            // Fixed at the screen max; only the frame rect is uploaded.
            dkImageLayoutMakerDefaults(&imageLayoutMaker, g_device);
            imageLayoutMaker.flags = DkImageFlags_Usage2DEngine;
            imageLayoutMaker.format = DkImageFormat_RGBA8_Unorm;
            imageLayoutMaker.dimensions[0] = kTexWidth;
            imageLayoutMaker.dimensions[1] = kTexHeight;
            DkImageLayout texLayout;
            dkImageLayoutInitialize(&texLayout, &imageLayoutMaker);
            uint32_t texSize = dkImageLayoutGetSize(&texLayout);
            const uint32_t texAlign = dkImageLayoutGetAlignment(&texLayout);
            texSize = (texSize + texAlign - 1u) & ~(texAlign - 1u);
            dkMemBlockMakerDefaults(&memBlockMaker, g_device, texSize);
            memBlockMaker.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
            g_texMemBlock = dkMemBlockCreate(&memBlockMaker);
            if (!g_texMemBlock)
            {
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                  "deko3d: texture memblock FAILED");
                shutdownDeko3d();
                return false;
            }
            dkImageInitialize(&g_texImage, &texLayout, g_texMemBlock, 0u);

            // Passo 1: anel de upload (so com gs_deko_present).
            // Qualquer falha desliga o anel e mantem o present atual.
            if (artifactFlagFile("gs_deko_present"))
            {
                const uint32_t stageBytes = kTexWidth * kTexHeight * 4u;
                g_ringStageStride = (stageBytes + 4095u) & ~4095u;
                dkMemBlockMakerDefaults(&memBlockMaker, g_device,
                                        ur::present::kPresentRingSlots * g_ringStageStride);
                memBlockMaker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
                g_ringStageMemBlock = dkMemBlockCreate(&memBlockMaker);
                if (g_ringStageMemBlock)
                    g_ringStageCpu = dkMemBlockGetCpuAddr(g_ringStageMemBlock);
                if (g_ringStageMemBlock && g_ringStageCpu)
                {
                    dkMemBlockMakerDefaults(&memBlockMaker, g_device,
                                            ur::present::kPresentRingSlots * texSize);
                    memBlockMaker.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
                    g_ringTexMemBlock = dkMemBlockCreate(&memBlockMaker);
                }
                if (g_ringTexMemBlock)
                {
                    for (unsigned i = 0u; i < ur::present::kPresentRingSlots; ++i)
                        dkImageInitialize(&g_ringTexImages[i], &texLayout, g_ringTexMemBlock,
                                          i * texSize);
                    g_dekoPresentRing = true;
                }
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Info,
                                  g_dekoPresentRing
                                      ? "gs_deko_present ON: upload ring 3 frames quarentena fence"
                                      : "gs_deko_present: ring alloc FAILED, present atual segue");
                if (!g_dekoPresentRing)
                {
                    if (g_ringTexMemBlock) { dkMemBlockDestroy(g_ringTexMemBlock); g_ringTexMemBlock = nullptr; }
                    if (g_ringStageMemBlock) { dkMemBlockDestroy(g_ringStageMemBlock); g_ringStageMemBlock = nullptr; g_ringStageCpu = nullptr; }
                }
            }
            else
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Info,
                                  "gs_deko_present OFF (sem flag): present atual staging unico");

            // Command buffer ring (3 x 16KB); one slot per present.
            dkMemBlockMakerDefaults(&memBlockMaker, g_device, kCmdSlots * kCmdSlotSize);
            memBlockMaker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
            g_cmdMemBlock = dkMemBlockCreate(&memBlockMaker);
            if (!g_cmdMemBlock)
            {
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                  "deko3d: cmdbuf memblock FAILED");
                shutdownDeko3d();
                return false;
            }
            DkCmdBufMaker cmdbufMaker;
            dkCmdBufMakerDefaults(&cmdbufMaker, g_device);
            g_cmdbuf = dkCmdBufCreate(&cmdbufMaker);
            if (!g_cmdbuf)
            {
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                  "deko3d: dkCmdBufCreate FAILED");
                shutdownDeko3d();
                return false;
            }

            DkQueueMaker queueMaker;
            dkQueueMakerDefaults(&queueMaker, g_device);
            // v17.0: Graphics|Compute — o card empresta esta fila e os
            // stores dele são compute (antes era Graphics-only, caveat
            // não provado do §8.97). 1 MB de command memory como a fila
            // própria do card.
            queueMaker.flags = DkQueueFlags_Graphics | DkQueueFlags_Compute;
            queueMaker.commandMemorySize = 1024u * 1024u;
            g_queue = dkQueueCreate(&queueMaker);
            if (!g_queue)
            {
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                  "deko3d: dkQueueCreate FAILED");
                shutdownDeko3d();
                return false;
            }

            g_dekoReady = true;
            urban::log::write(urban::log::Category::Gs, urban::log::Level::Info,
                              std::string("deko3d initialized: device+swapchain+queue OK; present_double ") +
                                  (g_presentDouble ? "ON 3 slots default v19 (off: gs_present_double_off)"
                                                   : "OFF 2 slots (gs_present_double_off)"));
            return true;
        }

        bool presentDeko3dInner(const uint8_t *rgba, uint32_t width, uint32_t height)
        {
            if (!g_dekoReady || !rgba || width == 0u || height == 0u)
                return false;
            if (width > kTexWidth || height > kTexHeight)
            {
                if (!g_oversizeLogged)
                {
                    g_oversizeLogged = true;
                    urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                      "deko3d: frame too big for texture, skipped");
                }
                return false;
            }

            // v17.2: o trabalho GPU anterior tem que terminar antes de a
            // CPU sobrescrever o staging único — espera no fence do
            // último present COM timeout (2 s), antes de adquirir. Era
            // dkQueueWaitIdle sem saída: numa fila travada prendia a
            // main para sempre (regressão v17.1). Timeout = fila morta,
            // present() cai no framebuffer.
            // Passo 1 (gs_deko_present): quarentena do anel -- espera
            // SO o fence do submit de 3 atras (ultimo uso do slot),
            // nao o ultimo present. Sem flag, espera atual intacta.
            const ur::present::PresentRingStep ringStep =
                ur::present::present_ring_step(g_presentSeq);
            if (g_dekoPresentRing)
            {
                if (g_queueDead.load())
                    return false;
                if (ringStep.wait_fence && g_fenceRingUsed[ringStep.slot])
                {
                    const auto w0 = std::chrono::steady_clock::now();
                    const bool okWait =
                        dkFenceWait(&g_fenceRing[ringStep.slot], kPresentFenceTimeoutNs) == DkResult_Success;
                    const uint64_t wus = uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - w0).count());
                    g_ringWaitUs += wus;
                    if (wus > g_ringWaitMaxUs) g_ringWaitMaxUs = wus;
                    if (!okWait)
                    {
                        markQueueDead("deko present ring fence timeout");
                        return false;
                    }
                }
            }
            else if (g_queueDead.load() || !waitPresentFence("staging present fence timeout rt24", false, kPresentFenceTimeoutShortNs))
                return false;
            // dkQueueAcquireImage não tem API de timeout (residual
            // declarado): mitigado esperando o fence do present
            // anterior com timeout antes, nunca com a fila morta, e
            // serializado com os submits do card (a fila deko3d não é
            // thread-safe; segurar o mutex não para a GPU).
            g_presentStage.store(2, std::memory_order_relaxed);
            const int slot = acquireImageTimeout("acquire timeout rt32 staging");
            g_presentStage.store(3, std::memory_order_relaxed);
            if (slot < 0)
                return false;
            if (dkQueueIsInErrorState(g_queue))
            {
                if (!g_queueErrorLogged)
                {
                    g_queueErrorLogged = true;
                    urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                      "deko3d: queue in error state, presents skipped");
                }
                markQueueDead("queue error state (staging present)");
                return false;
            }

            void *stageCpu = g_stageCpu;
            uint32_t stageOffset = 0u;
            if (g_dekoPresentRing)
            {
                stageOffset = ringStep.slot * g_ringStageStride;
                stageCpu = static_cast<uint8_t *>(g_ringStageCpu) + stageOffset;
            }
            const auto ringT0 = std::chrono::steady_clock::now();
            std::memcpy(stageCpu, rgba, static_cast<size_t>(width) * height * 4u);
            if (!g_dekoPresentRing) g_overlayRate = 0xFFFFFFFFu; // rt68: ring nao sobrescreve tex overlay; sem ring invalida

            g_cmdSlot = g_dekoPresentRing ? ringStep.slot : (g_cmdSlot + 1u) % kCmdSlots;
            dkCmdBufClear(g_cmdbuf);
            dkCmdBufAddMemory(g_cmdbuf, g_cmdMemBlock, g_cmdSlot * kCmdSlotSize, kCmdSlotSize);

            DkImageView swapView;
            dkImageViewDefaults(&swapView, &g_swapImages[slot]);
            DkImageView texView;
            dkImageViewDefaults(&texView,
                                g_dekoPresentRing ? &g_ringTexImages[ringStep.slot] : &g_texImage);

            // Black letterbox, then upload + blit. Scissor explícito da
            // imagem inteira (v17.1): bordas magenta na v17.0 = resíduo
            // do test frame fora do blit; o clear tem que cobrir os
            // 1280x720, não herdar scissor de gravação anterior.
            dkCmdBufBindRenderTarget(g_cmdbuf, &swapView, nullptr);
            const DkScissor fullScissor = {0u, 0u, kScreenWidth, kScreenHeight};
            dkCmdBufSetScissors(g_cmdbuf, 0u, &fullScissor, 1u);
            dkCmdBufClearColorFloat(g_cmdbuf, 0u, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 1.0f);

            DkCopyBuf copySrc{g_dekoPresentRing
                                  ? dkMemBlockGetGpuAddr(g_ringStageMemBlock) + stageOffset
                                  : dkMemBlockGetGpuAddr(g_stageMemBlock),
                              0u, 0u};
            const DkImageRect uploadRect{0u, 0u, 0u, width, height, 1u};
            dkCmdBufCopyBufferToImage(g_cmdbuf, &copySrc, &texView, &uploadRect, 0u);

            uint32_t dstX = 0u, dstY = 0u, dstWidth = 0u, dstHeight = 0u;
            aspectFitRect(width, height, dstX, dstY, dstWidth, dstHeight);
            noteDstRect(dstX, dstY, dstWidth, dstHeight);
            const DkImageRect srcRect{0u, 0u, 0u, width, height, 1u};
            const DkImageRect dstRect{dstX, dstY, 0u, dstWidth, dstHeight, 1u};
            artifactBarrierBeforeBlit();
            dkCmdBufBlitImage(g_cmdbuf, &texView, &srcRect, &swapView, &dstRect, artifactBlitFilter(), 0u);

            const DkCmdList list = dkCmdBufFinishList(g_cmdbuf);
            {
                // Fase 2 D3c (§8.90): o submit na fila é serializado com o
                // do card (mesma DkQueue, dois donos). v17.2: sinaliza o
                // fence do present ANTES do PresentImage (que dá flush
                // na fila) — é ele que a próxima espera com timeout lê.
                std::lock_guard<std::mutex> lock(queueSubmitMutex());
                dkQueueSubmitCommands(g_queue, list);
                signalPresentFenceLocked();
                dkQueuePresentImage(g_queue, g_swapchain, slot);
            }
            if (g_dekoPresentRing)
            {
                g_ringPresentUs += uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - ringT0).count());
                if (++g_ringPresents % 600u == 0u)
                {
                    char buf[256];
                    std::snprintf(buf, sizeof(buf),
                                  "deko-ring presents=%llu classify_us=0 submit=%llu present_us=%llu wait_us=%llu wait_max_us=%llu",
                                  (unsigned long long)g_ringPresents,
                                  (unsigned long long)g_ringPresents,
                                  (unsigned long long)g_ringPresentUs,
                                  (unsigned long long)g_ringWaitUs,
                                  (unsigned long long)g_ringWaitMaxUs);
                    urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, buf);
                }
            }
            return true;
        }

        // ---------------- rt69 frente C: present do filme ----------------
        // Ring 3 frames + CSC no shader + present direto, nivel L2:
        // guest segue BDEC/CSC (estado integro, fallback livre); so
        // o present do filme sai do ring. Recursos proprios criados
        // preguiçosamente no 1o frame servido (gate shadow provado +
        // default gated rt69, ver ps2_ipu_native.cpp); sem isso
        // este bloco nunca roda e o caminho atual fica intacto.
        // Staging unico protegido pelo fence do ultimo present do
        // filme (espera curta com timeout; estourou = fallback
        // nomeado no modulo do filme, guest apresenta).
        bool initMoviePresent()
        {
            if (g_movieReady)
                return true;
            if (g_movieInitFailed || !g_dekoReady)
                return false;
            auto fail = [](const char *what) {
                g_movieInitFailed = true;
                urban::log::write(urban::log::Category::Gs,
                                  urban::log::Level::Error,
                                  std::string("MOVIE-DIRECT init FAILED ") +
                                      what + ": fallback guest");
                return false;
            };
            const uint32_t yw = ur::present::kCutsceneMaxWidth;
            const uint32_t yh = ur::present::kCutsceneMaxHeight;
            const uint32_t cw = yw / 2, ch = yh / 2;
            DkMemBlockMaker memMaker;
            dkMemBlockMakerDefaults(&memMaker, g_device,
                                    yw * yh + 2u * cw * ch);
            memMaker.flags = DkMemBlockFlags_CpuUncached |
                             DkMemBlockFlags_GpuCached;
            g_movieStageMem = dkMemBlockCreate(&memMaker);
            if (!g_movieStageMem)
                return fail("staging");
            g_movieStageCpu = dkMemBlockGetCpuAddr(g_movieStageMem);
            if (!g_movieStageCpu)
                return fail("staging cpu addr");
            // 3 imagens R8 num memblock so, offsets alinhados.
            uint32_t offsets[3] = {};
            uint32_t total = 0;
            DkImageLayout layouts[3];
            const uint32_t dims[3][2] = {{yw, yh}, {cw, ch}, {cw, ch}};
            for (int i = 0; i < 3; ++i)
            {
                DkImageLayoutMaker lm;
                dkImageLayoutMakerDefaults(&lm, g_device);
                lm.flags = DkImageFlags_Usage2DEngine;
                lm.format = DkImageFormat_R8_Unorm;
                lm.dimensions[0] = dims[i][0];
                lm.dimensions[1] = dims[i][1];
                dkImageLayoutInitialize(&layouts[i], &lm);
                const uint32_t align = dkImageLayoutGetAlignment(&layouts[i]);
                total = (total + align - 1u) & ~(align - 1u);
                offsets[i] = total;
                total += dkImageLayoutGetSize(&layouts[i]);
            }
            dkMemBlockMakerDefaults(&memMaker, g_device, total);
            memMaker.flags = DkMemBlockFlags_GpuCached |
                             DkMemBlockFlags_Image;
            g_movieImgMem = dkMemBlockCreate(&memMaker);
            if (!g_movieImgMem)
                return fail("images");
            for (int i = 0; i < 3; ++i)
                dkImageInitialize(&g_movieImages[i], &layouts[i],
                                  g_movieImgMem, offsets[i]);
            dkMemBlockMakerDefaults(&memMaker, g_device, 0x1000);
            memMaker.flags = DkMemBlockFlags_CpuUncached |
                             DkMemBlockFlags_GpuCached;
            g_movieDescMem = dkMemBlockCreate(&memMaker);
            if (!g_movieDescMem)
                return fail("descriptors");
            uint8_t *desc =
                static_cast<uint8_t *>(dkMemBlockGetCpuAddr(g_movieDescMem));
            std::memset(desc, 0, 0x1000);
            for (int i = 0; i < 3; ++i)
            {
                DkImageView view;
                dkImageViewDefaults(&view, &g_movieImages[i]);
                dkImageDescriptorInitialize(
                    reinterpret_cast<DkImageDescriptor *>(
                        desc + i * sizeof(DkImageDescriptor)),
                    &view, false, false);
            }
            DkSampler sampler;
            dkSamplerDefaults(&sampler);
            sampler.minFilter = DkFilter_Linear;
            sampler.magFilter = DkFilter_Linear;
            sampler.wrapMode[0] = DkWrapMode_ClampToEdge;
            sampler.wrapMode[1] = DkWrapMode_ClampToEdge;
            sampler.wrapMode[2] = DkWrapMode_ClampToEdge;
            dkSamplerDescriptorInitialize(
                reinterpret_cast<DkSamplerDescriptor *>(desc + 0x100),
                &sampler);
            dkMemBlockMakerDefaults(&memMaker, g_device, 64u * 1024u);
            memMaker.flags = DkMemBlockFlags_CpuUncached |
                             DkMemBlockFlags_GpuCached |
                             DkMemBlockFlags_Code;
            g_movieCodeMem = dkMemBlockCreate(&memMaker);
            if (!g_movieCodeMem)
                return fail("code mem");
            uint8_t *code =
                static_cast<uint8_t *>(dkMemBlockGetCpuAddr(g_movieCodeMem));
            using namespace ur::platform::cutscene_shaders;
            std::memcpy(code, k_cutscene_yuv_vsh, k_cutscene_yuv_vsh_size);
            const uint32_t fshOff =
                (k_cutscene_yuv_vsh_size + DK_SHADER_CODE_ALIGNMENT - 1u) &
                ~(DK_SHADER_CODE_ALIGNMENT - 1u);
            std::memcpy(code + fshOff, k_cutscene_yuv_fsh,
                        k_cutscene_yuv_fsh_size);
            DkShaderMaker sm;
            dkShaderMakerDefaults(&sm, g_movieCodeMem, 0);
            dkShaderInitialize(&g_movieVsh, &sm);
            dkShaderMakerDefaults(&sm, g_movieCodeMem, fshOff);
            dkShaderInitialize(&g_movieFsh, &sm);
            if (!dkShaderIsValid(&g_movieVsh) ||
                !dkShaderIsValid(&g_movieFsh))
                return fail("shader invalid");
            g_movieReady = true;
            urban::log::write(urban::log::Category::Gs,
                              urban::log::Level::Info,
                              "MOVIE-DIRECT present ready: ring3 CSC shader "
                              "R8x3 aspect-fit (L2, fallback guest livre)");
            return true;
        }

        // Desenha um frame YUV420 do ring no swapchain. Chamado sob
        // g_presentMutex. False = fallback (guest apresenta este
        // vsync; modulo do filme latcha se for falha dura).
        bool presentMovieYuvInner(const uint8_t *y, const uint8_t *u,
                                  const uint8_t *v, uint32_t w, uint32_t h,
                                  bool isNew)
        {
            if (!g_dekoReady || g_queueDead.load() || !y || !u || !v ||
                !w || !h || w > ur::present::kCutsceneMaxWidth ||
                h > ur::present::kCutsceneMaxHeight)
                return false;
            if (!initMoviePresent())
                return false;
            // Staging unico: espera o fence do ultimo present do
            // filme (curto, com timeout; nunca WaitIdle).
            if (g_movieFenceUsed &&
                dkFenceWait(&g_movieFence, kPresentFenceTimeoutShortNs) !=
                    DkResult_Success)
            {
                urban::log::write(urban::log::Category::Gs,
                                  urban::log::Level::Error,
                                  "MOVIE-DIRECT fence timeout: fallback guest");
                return false;
            }
            g_presentStage.store(2, std::memory_order_relaxed);
            const int slot = acquireImageTimeout("acquire timeout rt70 movie");
            g_presentStage.store(3, std::memory_order_relaxed);
            if (slot < 0)
                return false;
            if (dkQueueIsInErrorState(g_queue))
            {
                markQueueDead("queue error state (movie present)");
                return false;
            }
            const uint32_t cw = (w + 1u) / 2u, ch = (h + 1u) / 2u;
            uint8_t *stage = static_cast<uint8_t *>(g_movieStageCpu);
            std::memcpy(stage, y, size_t(w) * h);
            std::memcpy(stage + size_t(w) * h, u, size_t(cw) * ch);
            std::memcpy(stage + size_t(w) * h + size_t(cw) * ch, v,
                        size_t(cw) * ch);
            const DkGpuAddr stageGpu = dkMemBlockGetGpuAddr(g_movieStageMem);

            g_cmdSlot = (g_cmdSlot + 1u) % kCmdSlots;
            dkCmdBufClear(g_cmdbuf);
            dkCmdBufAddMemory(g_cmdbuf, g_cmdMemBlock,
                              g_cmdSlot * kCmdSlotSize, kCmdSlotSize);
            // Upload fundido: copy staging->R8 x3, barrier, draw CSC.
            const uint32_t planeW[3] = {w, cw, cw};
            const uint32_t planeH[3] = {h, ch, ch};
            uint32_t planeOff[3] = {0u, w * h, w * h + cw * ch};
            for (int i = 0; i < 3; ++i)
            {
                DkImageView view;
                dkImageViewDefaults(&view, &g_movieImages[i]);
                const DkCopyBuf src{stageGpu + planeOff[i], 0u, 0u};
                const DkImageRect rect{0u, 0u, 0u, planeW[i], planeH[i], 1u};
                dkCmdBufCopyBufferToImage(g_cmdbuf, &src, &view, &rect, 0u);
            }
            rt76PresentDkBarrier(g_cmdbuf, DkBarrier_Full,
                            DkInvalidateFlags_L2Cache |
                                DkInvalidateFlags_Shader |
                                DkInvalidateFlags_Image |
                                DkInvalidateFlags_Descriptors);
            DkImageView swapView;
            dkImageViewDefaults(&swapView, &g_swapImages[slot]);
            dkCmdBufBindRenderTarget(g_cmdbuf, &swapView, nullptr);
            const DkScissor fullScissor = {0u, 0u, kScreenWidth,
                                           kScreenHeight};
            dkCmdBufSetScissors(g_cmdbuf, 0u, &fullScissor, 1u);
            dkCmdBufClearColorFloat(g_cmdbuf, 0u, DkColorMask_RGBA, 0.0f,
                                    0.0f, 0.0f, 1.0f);
            const auto fit = ur::present::cutscene_aspect_fit(
                w, h, kScreenWidth, kScreenHeight);
            const DkViewport vp{float(fit.x), float(fit.y), float(fit.w),
                                float(fit.h), 0.0f, 1.0f};
            dkCmdBufSetViewports(g_cmdbuf, 0u, &vp, 1u);
            const DkScissor sc{fit.x, fit.y, fit.w, fit.h};
            dkCmdBufSetScissors(g_cmdbuf, 0u, &sc, 1u);
            DkRasterizerState raster;
            dkRasterizerStateDefaults(&raster);
            raster.cullMode = DkFace_None;
            dkCmdBufBindRasterizerState(g_cmdbuf, &raster);
            DkColorState cs;
            dkColorStateDefaults(&cs);
            dkCmdBufBindColorState(g_cmdbuf, &cs);
            DkColorWriteState cwState;
            dkColorWriteStateDefaults(&cwState);
            dkCmdBufBindColorWriteState(g_cmdbuf, &cwState);
            DkDepthStencilState ds;
            dkDepthStencilStateDefaults(&ds);
            ds.depthTestEnable = false;
            ds.depthWriteEnable = false;
            dkCmdBufBindDepthStencilState(g_cmdbuf, &ds);
            const DkShader *shaders[] = {&g_movieVsh, &g_movieFsh};
            dkCmdBufBindShaders(g_cmdbuf, DkStageFlag_GraphicsMask,
                                shaders, 2);
            const DkGpuAddr descGpu = dkMemBlockGetGpuAddr(g_movieDescMem);
            dkCmdBufBindImageDescriptorSet(g_cmdbuf, descGpu, 3);
            dkCmdBufBindSamplerDescriptorSet(g_cmdbuf, descGpu + 0x100, 1);
            for (uint32_t i = 0; i < 3; ++i)
                dkCmdBufBindTexture(g_cmdbuf, DkStage_Fragment, i,
                                    dkMakeTextureHandle(i, 0));
            dkCmdBufDraw(g_cmdbuf, DkPrimitive_Triangles, 3, 1, 0, 0);
            const DkCmdList list = dkCmdBufFinishList(g_cmdbuf);
            {
                std::lock_guard<std::mutex> lock(queueSubmitMutex());
                dkQueueSubmitCommands(g_queue, list);
                signalPresentFenceLocked();
                dkQueueSignalFence(g_queue, &g_movieFence, true);
                g_movieFenceUsed = true;
                dkQueuePresentImage(g_queue, g_swapchain, slot);
            }
            ++g_moviePresents;
            g_rt76LastMovieUs = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now()
                        .time_since_epoch()).count());
            notePresentedFrame(isNew);
            latency_hist::inputPresentTracker().notePresentNow();
            return true;
        }

        // Hook dos presents: se o filme esta servindo e ha frame
        // due/repeat, apresenta do ring e o guest nao apresenta
        // neste vsync. Starved/falha = false, guest segue (L2).
        bool tryMoviePresentInner()
        {
            const uint8_t *y = nullptr, *u = nullptr, *v = nullptr;
            uint32_t w = 0, h = 0;
            int isNew = 0;
            if (!ps2_movie_direct_poll(&y, &u, &v, &w, &h, &isNew))
                return false;
            const bool ok = presentMovieYuvInner(y, u, v, w, h, isNew != 0);
            ps2_movie_direct_present_done(ok ? 1 : 0);
            return ok;
        }
    }


    namespace
    {
        // Overlay de FPS para o present direto: texto desenhado numa
        // textura transparente (reusa staging+tex do caminho staging),
        // composto com ModeAlphaBlend. Só re-upload quando a taxa muda
        // (~1x/s). v17.2: sem WaitIdle — quem chama (presentImageView)
        // já esperou o fence do present anterior com timeout, o que
        // protege staging/tex; o upload entra na mesma fila, antes do
        // blit que o lê.
        constexpr uint32_t kOverlayW = 192u;
        constexpr uint32_t kOverlayH = 32u; // v18.0: texto V/N cabe (antes 176x24 + guard 40 = invisivel)

        bool uploadOverlayIfNeeded()
        {
            // Chave combinada V+N: re-upload quando qualquer um muda.
            const uint32_t rate10 = ur::gs::gpu_rt68_overlay_key(
                g_presentedFps.load(std::memory_order_relaxed));
            if (rate10 == g_overlayRate)
                return true;
            uint8_t *stage = static_cast<uint8_t *>(g_stageCpu);
            std::memset(stage, 0, static_cast<size_t>(kOverlayW) * kOverlayH * 4u);
            // drawFpsOverlay desenha em frame width=kOverlayW com origem
            // (8,8); alpha 0 fora do texto = transparente no blend.
            drawFpsOverlay(stage, kOverlayW, kOverlayH);
            g_cmdSlot = (g_cmdSlot + 1u) % kCmdSlots;
            dkCmdBufClear(g_cmdbuf);
            dkCmdBufAddMemory(g_cmdbuf, g_cmdMemBlock, g_cmdSlot * kCmdSlotSize, kCmdSlotSize);
            DkImageView texView;
            dkImageViewDefaults(&texView, &g_texImage);
            DkCopyBuf copySrc{dkMemBlockGetGpuAddr(g_stageMemBlock), 0u, 0u};
            const DkImageRect uploadRect{0u, 0u, 0u, kOverlayW, kOverlayH, 1u};
            dkCmdBufCopyBufferToImage(g_cmdbuf, &copySrc, &texView, &uploadRect, 0u);
            const DkCmdList list = dkCmdBufFinishList(g_cmdbuf);
            {
                std::lock_guard<std::mutex> lock(queueSubmitMutex());
                dkQueueSubmitCommands(g_queue, list);
                signalPresentFenceLocked();
                dkQueueFlush(g_queue);
            }
            g_overlayRate = rate10;
            ++g_artifactStats.overlayUploads;
            return true;
        }
    }

    ArtifactStats artifactStats() { return g_artifactStats; }
    bool artifactHashEnabled() { return g_artifactHash; }

    bool gpuPresentReady() { return g_dekoReady && !g_queueDead.load(); }
    void noteQueueDead(const char *where) { markQueueDead(where); }
    bool queueDead() { return g_queueDead.load(); }
    uint32_t presentStage() { return g_presentStage.load(std::memory_order_relaxed); }
    void noteLatchedNewFrame(bool newFrame)
    {
        if (newFrame)
            g_latchedNewFrame.store(true, std::memory_order_release);
    }
    bool consumeLatchedNewFrame()
    {
        return g_latchedNewFrame.exchange(false, std::memory_order_acq_rel);
    }

    bool presentImageViewInner(const DkImageView &srcView, uint32_t srcX, uint32_t srcY, uint32_t srcWidth,
                               uint32_t srcHeight, uint32_t displayWidth, uint32_t displayHeight,
                               bool newFrame)
    {
        // Serializa com o present staging da main (mesmo cmdbuf).
        std::lock_guard<std::mutex> presentLock(g_presentMutex);
        if (!g_dekoReady || srcWidth == 0u || srcHeight == 0u || displayWidth == 0u || displayHeight == 0u)
            return false;
        // rt69 frente C: filme servindo do ring substitui o quad GS
        // neste vsync (guest segue BDEC/CSC; fallback livre).
        if (tryMoviePresentInner())
            return true;
        // v17.2: espera com timeout (2 s) no fence do present anterior
        // ANTES de adquirir — protege staging/tex do overlay e garante
        // saída se a fila travou (o chamador cai no present software,
        // que por sua vez cai no framebuffer). Antes não havia espera
        // nenhuma aqui e o overlay dava WaitIdle sem saída.
        {
            (void)ur::gs::gpu_rt68_overlay_key(
                g_presentedFps.load(std::memory_order_relaxed));
            const bool fenceDone = waitPresentFence(
                "direct present fence timeout rt24", false,
                kPresentFenceTimeoutShortNs);
            if (ur::gs::gpu_present_acquire_decision(
                    g_queueDead.load(), fenceDone) !=
                ur::gs::GpuPresentAcquireDecision::Acquire)
                return false;
        }
        // v18.4: a copia de hash do present anterior terminou (fence
        // acima) — hasheia agora, antes de reusar o buffer. Sem
        // espera nova; custo de CPU so com gs_present_hash.
        if (g_hashCopyPending)
        {
            g_hashCopyPending = false;
            processHashFrame(g_hashCpu, g_hashPendingWidth, g_hashPendingHeight,
                             g_hashPendingWidth * 4u, "gpu");
        }
        if (g_artifactStats.lastSrcWidth != 0u &&
            (g_artifactStats.lastSrcWidth != srcWidth ||
             g_artifactStats.lastSrcHeight != srcHeight ||
             g_artifactStats.lastDisplayWidth != displayWidth ||
             g_artifactStats.lastDisplayHeight != displayHeight))
            ++g_artifactStats.srcDimChanges;
        g_artifactStats.lastSrcWidth = srcWidth;
        g_artifactStats.lastSrcHeight = srcHeight;
        g_artifactStats.lastDisplayWidth = displayWidth;
        g_artifactStats.lastDisplayHeight = displayHeight;
        if (srcX != 0u || srcY != 0u)
            ++g_artifactStats.srcOffsetPresents;
        g_presentStage.store(2, std::memory_order_relaxed);
        const int slot = acquireImageTimeout("acquire timeout rt32 direct");
        g_presentStage.store(3, std::memory_order_relaxed);
        if (slot < 0)
            return false;
        if (dkQueueIsInErrorState(g_queue))
        {
            if (!g_queueErrorLogged)
            {
                g_queueErrorLogged = true;
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                  "deko3d: queue in error state, presents skipped");
            }
            markQueueDead("queue error state (direct present)");
            return false;
        }
        uploadOverlayIfNeeded();

        g_cmdSlot = (g_cmdSlot + 1u) % kCmdSlots;
        dkCmdBufClear(g_cmdbuf);
        dkCmdBufAddMemory(g_cmdbuf, g_cmdMemBlock, g_cmdSlot * kCmdSlotSize, kCmdSlotSize);
        DkImageView swapView;
        dkImageViewDefaults(&swapView, &g_swapImages[slot]);
        dkCmdBufBindRenderTarget(g_cmdbuf, &swapView, nullptr);
        const DkScissor fullScissor = {0u, 0u, kScreenWidth, kScreenHeight};
        dkCmdBufSetScissors(g_cmdbuf, 0u, &fullScissor, 1u);
        dkCmdBufClearColorFloat(g_cmdbuf, 0u, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 1.0f);

        uint32_t dstX = 0u, dstY = 0u, dstWidth = 0u, dstHeight = 0u;
        aspectFitRect(displayWidth, displayHeight, dstX, dstY, dstWidth, dstHeight);
        noteDstRect(dstX, dstY, dstWidth, dstHeight);
        const DkImageRect srcRect{srcX, srcY, 0u, srcWidth, srcHeight, 1u};
        const DkImageRect dstRect{dstX, dstY, 0u, dstWidth, dstHeight, 1u};
        artifactBarrierBeforeBlit(true); // rt42: Fragments pre-blit direct
        dkCmdBufBlitImage(g_cmdbuf, &srcView, &srcRect, &swapView, &dstRect, artifactBlitFilter(), 0u);

        if (g_overlayRate != 0u && pollOverlayToggle())
        {
            DkImageView texView;
            dkImageViewDefaults(&texView, &g_texImage);
            const DkImageRect ovSrc{0u, 0u, 0u, kOverlayW, kOverlayH, 1u};
            // rt68: overlay direct na mesma posicao/escala do CPU
            // (origem 2,2 no frame fonte, escalado p/ dst): sem salto
            // do contador ao alternar held direct <-> fallback CPU.
            const uint32_t ovW = srcWidth ? kOverlayW * dstWidth / srcWidth : kOverlayW;
            const uint32_t ovH = srcHeight ? kOverlayH * dstHeight / srcHeight : kOverlayH;
            const DkImageRect ovDst{dstX + (srcWidth ? 2u * dstWidth / srcWidth : 2u),
                                    dstY + (srcHeight ? 2u * dstHeight / srcHeight : 2u),
                                    0u, ovW, ovH, 1u};
            dkCmdBufBlitImage(g_cmdbuf, &texView, &ovSrc, &swapView, &ovDst,
                              DkBlitFlag_FilterNearest | DkBlitFlag_ModeAlphaBlend, 0u);
        }

        // v18.4: readback p/ hash por regiao no MESMO cmdbuf do blit
        // (le o target exatamente como apresentado, sem o overlay;
        // a copia entra depois do blit na fila e o hash roda no
        // present seguinte). So com gs_present_hash.
        if (g_artifactHash)
        {
            if (srcWidth <= kTexWidth && srcHeight <= kTexHeight && ensureHashBuffer())
            {
                const DkCopyBuf hashDst{dkMemBlockGetGpuAddr(g_hashMemBlock), srcWidth,
                                        srcHeight};
                dkCmdBufCopyImageToBuffer(g_cmdbuf, &srcView, &srcRect, &hashDst, 0u);
                g_hashCopyPending = true;
                g_hashPendingWidth = srcWidth;
                g_hashPendingHeight = srcHeight;
                ++g_artifactStats.hashCopyQueued;
            }
            else
                ++g_artifactStats.hashCopySkipped;
        }

        const DkCmdList list = dkCmdBufFinishList(g_cmdbuf);
        {
            std::lock_guard<std::mutex> lock(queueSubmitMutex());
            dkQueueSubmitCommands(g_queue, list);
            signalPresentFenceLocked();
            dkQueuePresentImage(g_queue, g_swapchain, slot);
        }
        ++g_artifactStats.directPresents;
        notePresentedFrame(newFrame); // rt68 unico direct
        latency_hist::inputPresentTracker().notePresentNow(); // v20 frente D
        if (!g_firstDirectLogged)
        {
            g_firstDirectLogged = true;
            g_firstFrameLogged = true;
            urban::log::write(urban::log::Category::Gs, urban::log::Level::Info,
                              "first frame presented (GPU direct)");
        }
        return true;
    }

    namespace
    {
        // rt24c: nenhum caminho de present propaga excecao
        // (boot rt24b morreu assim, sem log no arquivo).
        // Excecao = fila morta nomeada + false; chamador cai
        // no fallback framebuffer / present software. Os
        // lock_guard internos (g_presentMutex, queueSubmit)
        // desenrolam no unwind: nenhum mutex fica preso.
        bool presentDeko3d(const uint8_t *rgba, uint32_t width, uint32_t height)
        {
            try
            {
                return presentDeko3dInner(rgba, width, height);
            }
            catch (const std::exception &e)
            {
                logPresentException("presentDeko3d rt26", e.what());
                return false;
            }
            catch (...)
            {
                logPresentException("presentDeko3d rt26", "unknown exception");
                return false;
            }
        }
    }

    bool presentImageView(const DkImageView &srcView, uint32_t srcX, uint32_t srcY, uint32_t srcWidth,
                          uint32_t srcHeight, uint32_t displayWidth, uint32_t displayHeight,
                          bool newFrame)
    {
        try
        {
            return presentImageViewInner(srcView, srcX, srcY, srcWidth, srcHeight,
                                         displayWidth, displayHeight, newFrame);
        }
        catch (const std::exception &e)
        {
            logPresentException("presentImageView rt26", e.what());
            return false;
        }
        catch (...)
        {
            logPresentException("presentImageView rt26", "unknown exception");
            return false;
        }
    }

    bool presentImageView(const DkImageView &srcView, uint32_t srcX, uint32_t srcY, uint32_t srcWidth,
                          uint32_t srcHeight, uint32_t displayWidth, uint32_t displayHeight)
    {
        return presentImageView(srcView, srcX, srcY, srcWidth, srcHeight,
                                displayWidth, displayHeight, false);
    }

    // Fase 2 D3c (§8.90): acessores do DkDevice/DkQueue para o card.
    DkDevice device() { return g_device; }
    DkQueue queue() { return g_queue; }
    std::mutex &queueSubmitMutex()
    {
        static std::mutex mutex;
        return mutex;
    }

    bool initialize()
    {
        // v18.4 frente artefatos: flags opt-in lidas 1x aqui (trocar
        // flag = reiniciar o jogo, como as flags do card). O estado
        // vai p/ o log sempre, p/ o A/B do Victor ser legivel no log.
        g_artifactHash = artifactFlagFile("gs_present_hash");
        g_artifactBarrier = artifactFlagFile("gs_present_barrier");
        g_artifactNearest = artifactFlagFile("gs_present_nearest");
        {
            char buf[256];
            std::snprintf(buf, sizeof(buf),
                          "present diag flags: hash %s (gs_present_hash); barrier %s "
                          "(gs_present_barrier); nearest %s (gs_present_nearest)",
                          g_artifactHash ? "ON" : "off", g_artifactBarrier ? "ON" : "off",
                          g_artifactNearest ? "ON" : "off");
            urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, buf);
        }
        if (g_dekoReady || g_fbReady)
            return true;
        // v11: software present is the DEFAULT (PROGRESS.md §8.54) — the
        // decisive notebook measurement (same machine, same Eden, same
        // content) showed v10 in software 2.23x faster than the v8 Release
        // (8.83 vs 3.96 vsync/s), so the deko3d present path — not the new
        // code — is what slowed the v10 on the hardware by ~18%
        // (suspect: dkQueuePresentImage flushing the queue / swapchain
        // sync). deko3d is opt-in now: an empty file at
        // sdmc:/switch/urban-reign/force_deko3d enables it. The old
        // force_sw_present flag is kept for compatibility (software wins
        // if both exist). If deko3d init fails, fall back to framebuffer.
        bool forceSw = false;
        if (FILE *flag = std::fopen("sdmc:/switch/urban-reign/force_sw_present", "rb"))
        {
            std::fclose(flag);
            forceSw = true;
        }
        // v17.0: deko3d é o DEFAULT (present direto do target do card
        // precisa do swapchain; o fallback software continua existindo
        // dentro do caminho deko via staging). force_sw_present volta
        // ao framebuffer da v16.6 sem rebuild. force_deko3d é aceito
        // por compatibilidade (já é o default).
        const bool wantDeko = !forceSw;
        if (wantDeko && initDeko3d())
        {
            urban::log::write(urban::log::Category::Gs, urban::log::Level::Info,
                              "present backend: deko3d (v18.0 default; direct present ON default, "
                              "off: gs_gpu_present_off = staging, force_sw_present = framebuffer)");
            return true;
        }
        if (wantDeko)
        {
            urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                              "present backend: deko3d FAILED, falling back to framebuffer");
        }
        else
        {
            urban::log::write(urban::log::Category::Gs, urban::log::Level::Info,
                              "present backend: framebuffer (software, force_sw_present)");
        }
        if (initFramebuffer())
        {
            urban::log::write(urban::log::Category::Gs, urban::log::Level::Info,
                              "present backend: framebuffer");
            return true;
        }
        return false;
    }

    void shutdown()
    {
        if (g_artifactHash || g_artifactBarrier || g_artifactNearest)
            logArtifactSummary("shutdown");
        shutdownDeko3d();
        shutdownFramebuffer();
    }

    void present(const uint8_t *rgba, uint32_t width, uint32_t height, bool newFrame)
    {
      try
      {
        // Serializa com o present direto do GS worker (mesmo cmdbuf).
        std::lock_guard<std::mutex> presentLock(g_presentMutex);
        // rt69 frente C: idem present direto (filme do ring).
        if (g_dekoReady && !g_queueDead.load() && tryMoviePresentInner())
            return;
        // v18.4: hash por regiao do frame software ANTES do overlay
        // V/N (comparavel ao hash do target no present direto com a
        // mesma resolucao; so com gs_present_hash).
        if (g_artifactHash && rgba != nullptr)
            processHashFrame(rgba, width, height, width * 4u, "sw");
        // v10: FPS overlay — drawn into the caller's per-iteration upload
        // scratch (ps2_runtime.cpp:3280, s_uploadScratch, re-filled by
        // UploadFrame every loop), so mutating it here is safe and both
        // backends below show the same number.
        if (rgba != nullptr)
            drawFpsOverlay(const_cast<uint8_t *>(rgba), width, height);
        bool ok = false;
        // v17.2: fila deko morta (timeout de fence) = caminho antigo,
        // framebuffer libnx; nunca adquirir/esperar na fila travada.
        if (g_queueDead.load())
        {
            if (tryFramebufferFallback())
            {
                ok = blitFrame(rgba, width, height);
                if (ok)
                {
                    ++g_fbFallbackPresents;
                    if (!g_fbFallbackPresentedLogged)
                    {
                        g_fbFallbackPresentedLogged = true;
                        urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                          "GS-WATCHDOG rt32 fallback_presented: primeiro frame via framebuffer apos fila morta (imagem de volta)");
                    }
                }
            }
        }
        else if (g_dekoReady)
        {
            ok = presentDeko3d(rgba, width, height);
            if (!ok && g_queueDead.load() && tryFramebufferFallback())
                ok = blitFrame(rgba, width, height);
        }
        else if (g_fbReady)
            ok = blitFrame(rgba, width, height);
        if (!ok)
            return;
        ++g_artifactStats.softwarePresents;
        notePresentedFrame(newFrame); // rt68 unico software
        latency_hist::inputPresentTracker().notePresentNow(); // v20 frente D
        // v2: first blit means boot got past the EE/GS start and produced a frame.
        if (!g_firstFrameLogged)
        {
            g_firstFrameLogged = true;
            urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, "first frame presented");
        }
      }
      catch (const std::exception &e)
      {
          // rt24c: present software tambem nao propaga (hash/
          // overlay/blit alocam); log nomeado, frame pulado.
          logPresentException("present rt26", e.what());
      }
      catch (...)
      {
          logPresentException("present rt26", "unknown exception");
      }
    }

    void setVsyncRate(uint32_t tenthsPerSecond)
    {
        g_vsyncRate10.store(tenthsPerSecond, std::memory_order_relaxed);
    }

    void setNewFrameRate(uint32_t tenthsPerSecond)
    {
        g_newFrameRate10.store(tenthsPerSecond, std::memory_order_relaxed);
    }

    namespace
    {
        std::atomic<uint64_t> g_lastPadPressUs{0u};
        uint64_t nowUs()
        {
            return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                             std::chrono::steady_clock::now().time_since_epoch())
                                             .count());
        }
    }

    void notePadPress() { g_lastPadPressUs.store(nowUs(), std::memory_order_relaxed); }
    uint64_t lastPadPressUs() { return g_lastPadPressUs.load(std::memory_order_relaxed); }

    void presentTestFrame()
    {
        // rt24c: test frame e acessorio de boot; excecao aqui
        // (alloc do vetor preto, acquire, submit) NUNCA derruba
        // a inicializacao (log urban__40: boot morreu entre o
        // diag flags e o "test frame presented", sem causa no
        // arquivo). Captura, loga nomeado, tenta o fallback
        // framebuffer e retorna: syncCore/boot segue.
        try
        {
            // v6: solid frame, full screen (1280x720 matches the framebuffer).
            // v17.1: preto, não magenta — o magenta residual aparecia nas
            // bordas fora do blit aspect-fit (Victor, v17.0). O log continua
            // provando o caminho de present.
            static std::vector<uint8_t> black;
            if (black.empty())
            {
                black.assign(static_cast<size_t>(kScreenWidth) * kScreenHeight * 4u, 0u);
                for (size_t i = 3u; i < black.size(); i += 4u)
                    black[i] = 0xFFu; // A
            }
            bool ok = false;
            std::lock_guard<std::mutex> presentLock(g_presentMutex);
            if (g_dekoReady && !g_queueDead.load())
                ok = presentDeko3d(black.data(), kScreenWidth, kScreenHeight);
            if (!ok && g_queueDead.load() && tryFramebufferFallback())
                ok = blitFrame(black.data(), kScreenWidth, kScreenHeight);
            else if (!ok && !g_dekoReady && g_fbReady)
                ok = blitFrame(black.data(), kScreenWidth, kScreenHeight);
            if (ok)
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, "test frame presented");
            else
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Error,
                                  "GS-WATCHDOG rt32 test_frame_failed: boot segue "
                                  "sem test frame (ver present_exception/acquire acima)");
        }
        catch (const std::exception &e)
        {
            logPresentException("presentTestFrame rt26", e.what());
        }
        catch (...)
        {
            logPresentException("presentTestFrame rt26", "unknown exception");
        }
    }

    bool shouldClose()
    {
        return !appletMainLoop();
    }
}
