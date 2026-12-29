#include "runtime/ps2_async_vif.h"
#include "runtime/ps2_vu1.h" // v18.0: ps2xVuFmacLongDoubleFallbacks() no heartbeat
#include "ps2_runtime.h"
#include "runtime/ps2_save_state.h"
#include "runtime/ps2_pnach.h"
#include "runtime/ps2_game_menu.h"
#include "runtime/ps2_display_options.h"
#include "ps2_log.h"
#include "ur_novo/gs/produtor_rt70.hpp" // rt70 frente B rastreio produtor
#include "ur_novo/gs/produtor_rt76.hpp" // rt76 frente B CTTR/RECVX/un5-ideia
#include "ur_novo/platform/audio_out_pool.hpp" // rt71 saida audio
#include "ur_novo/present/cutscene_ring.hpp" // rt72 frente C: agenda census
#include "ps2_stubs.h"
#include "ps2_syscalls.h"
#include "game_overrides.h"
#include "ps2_runtime_macros.h"
#include "runtime/gs/gs_frontend.h"
#include "runtime/gs/gs_pcsx2_backend.h"
#include "runtime/gs/gs_shared_present.h"
#include "runtime/ee_scheduler.h"
#include "ThreadPriority.h"
#include "ThreadNaming.h"
#include "GuestKernelMemory.h"
#include "Kernel/Stubs/Audio.h"
#include "Kernel/Stubs/GS.h"
#include "Kernel/Stubs/MPEG.h"
#include "ps2_host_backend.h"
#if defined(PLATFORM_SWITCH)
#include "ps2_switch_present.h" // libnx framebuffer presentation (no raylib)
#include "urban/log.h"           // v7: Switch diagnostics via urban::log::write
#if defined(__SWITCH__)
#include "urban/switch_thread_place.h" // v17.0: EE no core 1
#include <switch.h> // v18.2 heartbeat: clkrst/applet
#endif
                                 // (the one persistent FILE* that reaches
                                 // urban.log); ps2_switch_present::logLine was
                                 // removed — its fopen("a") per call never wrote.
#include <pthread.h>             // v2: explicit 16 MB game thread stack (libnx default is 1 MB)
#endif
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
#include "ps2_switch_tls.h" // v5: TLS init for the game thread + PS2X_TLS_STORAGE
#endif
#include "ipu/ps2_ipu_compat.h" // v14 M0: ps2_ipu_census() for the movie-census line
#ifndef PS2X_TLS_STORAGE
#define PS2X_TLS_STORAGE thread_local
#endif
#include "ps2_iop_host.h"
#include "ps2_host_input.h"
void ps2xSetLocalToHostGs(GS *gs); // ps2_memory.cpp: VIF1 FIFO image downloads
void ps2xRequestVu1Trace(uint32_t fields); // vu/ps2_vu1_core.cpp: F8 debug capture
void ps2xGsHangDiag(char *out, size_t outSize);    // ps2_memory.cpp
void ps2xRt69FlushDeferredDmac(PS2Memory &memory); // rt69 produtor
void ps2xRt68TracePush(uint32_t, uint32_t, uint32_t, uint32_t,
                       uint32_t, uint32_t);  // rt68 quit ring
void ps2xRt68TraceDiag(char *out, size_t outSize);
void ps2xRt70TracePush(uint32_t, uint32_t, uint32_t, uint32_t,
                       uint32_t); // rt70 dual ring transicao
void ps2xRt70Diag(char *out, size_t outSize); // rt70 produtor
void ps2xRt71FreezeRing();      // rt71 snapshot freeze
void ps2xRt71ClearFreezeRing(); // rt71 fim do episodio
uint64_t ps2xRt73FreezeRingEarly(); // rt73 freeze >=1s
void ps2xRt73QuitDiag(char *out, size_t outSize); // rt73 causas
void ps2xRt74QuitDiag(char *out, size_t outSize); // rt74 causas
void ps2xRt75QuitDiag(char *out, size_t outSize); // rt75 causas
uint32_t ps2xRt76DeferPending(); // rt76 produtor esperado
namespace ps2x::iop { // rt70 SIF/IOP/ADX sem flush
uint64_t rt70IopRunAgeMs();
void rt70IopDiag(char *out, size_t outSize);
uint64_t rt76NoHandlerTotal(); // rt76 CTTR sem handler
uint64_t rt76IopQueueDepth();  // rt76 wait produtor
}
bool ps2xGsSignalQueuePending2();
uint32_t ps2xGsSignalSerial() noexcept;            // ps2_memory.cpp rt40b
uint32_t ps2xGsFinishSerial() noexcept;            // ps2_memory.cpp rt40b
void ps2xHangDiagIo(const PS2Memory &mem, char *out, size_t outSize); // ps2_memory.cpp
void ps2xGsStallDiag(char *out, size_t outSize);   // gs/gs_frontend.cpp
uint64_t ps2xGsReleaseQueuedIfUnblocked(struct GSRegisters &gs); // ps2_memory.cpp rt68 quit watchdog
uint64_t ps2xGsReassertPendingInterrupt(struct GSRegisters &gs); // ps2_memory.cpp rt68 re-disparo nivel
bool ps2xGsStallNeedsRelease();                    // gs/gs_frontend.cpp rt68
void ps2xGsReleaseStall();                         // gs/gs_frontend.cpp rt68
void ps2xSifDmaHangDiag(char *out, size_t outSize); // Kernel/Stubs/SIF.cpp
void ps2xCdHangDiag(char *out, size_t outSize);     // Kernel/Stubs/CD.cpp
extern "C" void ps2_movie_direct_note_audio_samples(uint64_t played,
    uint32_t rate_hz);  // rt76c relogio audio do filme (leitura)
uint64_t ps2xCdQuitWake();                          // Kernel/Stubs/CD.cpp rt68 quit/title
uint64_t ps2xCdQuitWakeState();                     // Kernel/Stubs/CD.cpp rt68 quit5 CD
void ps2xSyncHangDiag(char *out, size_t outSize);   // Kernel/Syscalls/Sync.cpp
void ps2xThreadHangDiag(char *out, size_t outSize); // Kernel/Syscalls/Thread.cpp
namespace ps2_stubs { void audioHangDiag(char *out, size_t outSize); } // Kernel/Stubs/Audio.cpp rt31
#include "ps2x/iop/iop_subsystem.h"

#include <iostream>
#include <stdexcept>
#include <fstream>
#include <functional>
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <chrono>
#include <atomic>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <sstream>
// rt69 frente B: blocos SIF/ADX e RPC IOP contados (ids de
// bloco ja vem no sifDma diag externo); idade separa "SIF
// vivo ciclando" de "bloco ping-pong perdido" (causa PC n.5).
namespace {
std::atomic<uint64_t> g_rt69SifNotify{0}, g_rt69Rpc{0},
    g_rt69RpcNowait{0}, g_rt69SifNotifyMs{0}, g_rt69RpcMs{0};
uint64_t rt69NowMs() {
    return static_cast<uint64_t>(std::chrono::duration_cast<
        std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

// rt76 frente B: ultimo produtor conhecido (quem deveria
// completar a chamada que seta flagB/ABA) + anel breadcrumb
// de transicao (crash pos-Capcom rt74 corta meio linha;
// ultimo ponto nomeado antes do corte). So observacao:
// nunca escreve ABA, nunca fabrica SIGNAL/FINISH/vsync.
std::atomic<uint32_t> g_rt76LastProducer{0};
std::atomic<uint64_t> g_rt76LastProducerMs{0};
std::mutex g_rt76CrumbMutex;
ur::gs::rt76::CrumbRing<16> g_rt76Crumbs;
void rt76NoteProducer(ur::gs::rt76::Producer p) {
    g_rt76LastProducer.store(static_cast<uint32_t>(p),
                             std::memory_order_relaxed);
    g_rt76LastProducerMs.store(rt69NowMs(),
                               std::memory_order_relaxed);
}
// Empurra breadcrumb; evento critico emite linha imediata
// (flush do log) p/ sobreviver ao corte abrupto.
void rt76Crumb(ur::gs::rt76::Crumb kind, uint32_t a,
               uint32_t b, bool gifFrozen) {
    const uint64_t now = rt69NowMs();
    uint64_t total = 0;
    {
        std::lock_guard<std::mutex> lock(g_rt76CrumbMutex);
        g_rt76Crumbs.push(kind, now, a, b);
        total = g_rt76Crumbs.total;
    }
    if (!ur::gs::rt76::crumb_is_critical(kind, gifFrozen))
        return;
    char line[256];
    std::snprintf(
        line, sizeof(line),
        "rt76crumb(event=%s a=0x%x b=%u total=%llu "
        "last_producer=%s)",
        ur::gs::rt76::crumb_name(kind), a, b,
        static_cast<unsigned long long>(total),
        ur::gs::rt76::producer_name(
            static_cast<ur::gs::rt76::Producer>(
                g_rt76LastProducer.load(
                    std::memory_order_relaxed))));
#if defined(PLATFORM_SWITCH)
    urban::log::write(urban::log::Category::Run,
                      urban::log::Level::Info, line);
#else
    std::fprintf(stderr, "%s\n", line);
    std::fflush(stderr);
#endif
}
// rt76 (un5 GPL so ideia): ordem de shutdown fechar GS
// antes de sair, breadcrumb por etapa com ordem conferida
// (etapa fora de ordem nomeada, nunca silenciosa).
void rt76ShutdownCrumb(ur::gs::rt76::ShutdownStep step) {
    static std::atomic<uint32_t> prev76{
        static_cast<uint32_t>(
            ur::gs::rt76::ShutdownStep::RequestStop)};
    const auto prev = static_cast<ur::gs::rt76::ShutdownStep>(
        prev76.load(std::memory_order_relaxed));
    const bool ok = step ==
                        ur::gs::rt76::ShutdownStep::RequestStop ||
                    ur::gs::rt76::shutdown_step_ok(prev, step);
    prev76.store(static_cast<uint32_t>(step),
                 std::memory_order_relaxed);
    char line[192];
    std::snprintf(line, sizeof(line),
                  "rt76shutdown(step=%s order_ok=%u)",
                  ur::gs::rt76::shutdown_step_name(step),
                  ok ? 1u : 0u);
#if defined(PLATFORM_SWITCH)
    urban::log::write(urban::log::Category::Run,
                      urban::log::Level::Info, line);
#else
    std::fprintf(stderr, "%s\n", line);
    std::fflush(stderr);
#endif
}

// rt71 frente B (audio mudo estrutural): saida de audio do
// Switch via audout (48 kHz stereo int16, formato SPU2).
// Antes: initialize() Switch fazia setAudioReady(false)
// ("no audren yet") e toda amostra do IOP caia em
// dropped_nostream (log rt70: sub==dropped=3453440,
// play_calls=0, ready=0). Agora: audoutInitialize+Start no
// initialize, submitAudio do IOP (interceptado no
// DeferringHost versionado) enche o pool puro e buffers
// cheios vao p/ audoutAppendAudioOutBuffer; liberados sao
// recolhidos no proprio submit (sem thread nova, sem
// bloquear o IOP: overflow conta e descarta). Falha de
// init nomeada por rc em rt71audio (ready=0 honesto).
struct Rt71AudioOut {
    std::mutex mutex;
    ur::platform::rt71::AudioOutPool<4, 4096> pool;
    bool ready = false;
    uint32_t init_rc = 0, start_rc = 0, append_rc = 0;
    uint64_t append_fail = 0;
    // rt72: coerencia de contadores (log rt71: legado
    // dropped_nostream=submitted e play_calls=0 ao lado de
    // rt71audio play101 -- mesmo submitAudio ia p/ audout E
    // p/ backend legado). dropped_notready nomeia frame sem
    // saida; release_unknown nomeia liberacao sem dono.
    uint64_t dropped_notready = 0, release_unknown = 0,
             play_order_overflow = 0;
    // rt73 audio: idade do ultimo submit + flush stale
    // padded + underrun observado no diag.
    uint64_t last_submit_ms = 0, stale_flush = 0,
             underrun_diag = 0, first_nonzero_ms = 0;
#if defined(__SWITCH__)
    // audout exige buffer alinhado 0x1000 e tamanho multiplo
    // de 0x1000: pool 4x4096 frames stereo int16 = 16 KiB.
    alignas(0x1000) int16_t staging[4][4096 * 2]{};
    AudioOutBuffer bufs[4]{};
    int play_order[4]{};  // FIFO de append p/ release exato
    size_t play_head = 0, play_count = 0;
#endif
    bool init() {
#if defined(__SWITCH__)
        std::lock_guard<std::mutex> lock(mutex);
        if (ready) return true;
        init_rc = audoutInitialize();
        if (init_rc != 0u) return false;
        start_rc = audoutStartAudioOut();
        if (start_rc != 0u) { audoutExit(); return false; }
        pool.reset();
        play_head = play_count = 0;
        ready = true;
        return true;
#else
        return false;
#endif
    }
    void shutdown() {
#if defined(__SWITCH__)
        std::lock_guard<std::mutex> lock(mutex);
        if (!ready) return;
        ready = false;
        audoutStopAudioOut();
        audoutExit();
        pool.reset();
#endif
    }
    uint64_t rt76NotedPlayed = 0;  // rt76c ultimo played avisado
    // rt76c: avisa o relogio do filme quando a saida liberou
    // frames tocados (mutex audio -> g_movie_mu; caminho do
    // filme nunca pega o mutex de audio: sem inversao).
    // Submit/append/pool intocados, so leitura do contador.
    void rt76NoteAudioClockLocked() {
#if defined(__SWITCH__)
        if (pool.played_frames != rt76NotedPlayed) {
            rt76NotedPlayed = pool.played_frames;
            ps2_movie_direct_note_audio_samples(pool.played_frames,
                                               48000u);
        }
#endif
    }
    // Entrega buffers prontos ao audout (mutex ja travado).
    void append_ready_locked() {
#if defined(__SWITCH__)
        int idx = -1;
        while ((idx = pool.take_ready()) >= 0) {
            std::memcpy(staging[idx], pool.samples[idx],
                        pool.fill_frames[idx] * 2u * sizeof(int16_t));
            bufs[idx] = AudioOutBuffer{};
            bufs[idx].buffer = staging[idx];
            bufs[idx].buffer_size = sizeof(staging[idx]);
            bufs[idx].data_size =
                pool.fill_frames[idx] * 2u * sizeof(int16_t);
            append_rc = audoutAppendAudioOutBuffer(&bufs[idx]);
            if (append_rc != 0u) {
                ++append_fail;
                pool.discard(idx);  // rt72: nao e released
            } else if (play_count < 4u) {
                play_order[(play_head + play_count) % 4u] = idx;
                ++play_count;
            } else {
                ++play_order_overflow;  // nao deveria: pool=4
                pool.discard(idx);
            }
        }
#endif
    }
    void collect_released_locked() {
#if defined(__SWITCH__)
        AudioOutBuffer *released = nullptr;
        uint32_t released_count = 0;
        if (audoutGetReleasedAudioOutBuffer(&released,
                                            &released_count) != 0u)
            return;
        // rt72: released = primeiro buffer liberado, cadeia
        // via next (libnx), nao array de ponteiros. Coleta os
        // indices antes de liberar/reusar; se a cadeia vier
        // curta, completa pela FIFO de append (ordem real de
        // reproducao) e conta release_unknown.
        int idxs[4];
        uint32_t found = 0;
        for (AudioOutBuffer *cur = released;
             cur && found < released_count && found < 4u;
             cur = cur->next) {
            int idx = -1;
            for (int j = 0; j < 4; ++j)
                if (&bufs[j] == cur) idx = j;
            if (idx < 0) { ++release_unknown; continue; }
            idxs[found++] = idx;
        }
        if (found < released_count)
            release_unknown += released_count - found;
        for (uint32_t i = 0; i < found; ++i) {
            if (!pool.release(idxs[i])) { ++release_unknown; continue; }
            for (size_t k = 0; k < play_count; ++k)
                if (play_order[(play_head + k) % 4u] == idxs[i]) {
                    for (size_t m = k; m + 1u < play_count; ++m)
                        play_order[(play_head + m) % 4u] =
                            play_order[(play_head + m + 1u) % 4u];
                    --play_count;
                    break;
                }
        }
        // Cadeia curta: nao vaza vaga do pool.
        for (uint32_t i = found; i < released_count && play_count != 0u;
             ++i) {
            pool.release(play_order[play_head]);
            play_head = (play_head + 1u) % 4u;
            --play_count;
        }
#endif
    }
    // true = host consumiu (audout pronto); false = legado
    // recebe (desktop/sem saida) e conta dropped honesto.
    bool submit(const int16_t *samples, size_t frames) {
#if defined(__SWITCH__)
        if (!samples || frames == 0u) return ready;
        std::lock_guard<std::mutex> lock(mutex);
        if (!ready) { dropped_notready += frames; return false; }
        collect_released_locked();
        rt76NoteAudioClockLocked();
        const bool hadNonzero = pool.ever_nonzero;
        pool.write(samples, frames);
        last_submit_ms = rt69NowMs();
        if (!hadNonzero && pool.ever_nonzero)
            first_nonzero_ms = last_submit_ms;
        append_ready_locked();
        return true;
#else
        (void)samples; (void)frames;
        return false;
#endif
    }
    // rt72: parcial final (resetAudio/fim de stream) sai em
    // vez de ficar preso no pool (flush_partial nunca era
    // chamado na rt71).
    void flush() {
#if defined(__SWITCH__)
        std::lock_guard<std::mutex> lock(mutex);
        if (!ready) return;
        collect_released_locked();
        rt76NoteAudioClockLocked();
        // rt73: padded (data_size multiplo de 0x1000).
        if (pool.flush_partial_padded()) append_ready_locked();
#endif
    }
    // rt73: stream parou (quit/transicao) com parcial preso
    // no pool: flush padded p/ o fim do som sair no audout.
    // Chamado do present loop (mutex proprio, sem bloquear
    // EE/IOP alem do append).
    void flush_if_stale() {
#if defined(__SWITCH__)
        std::lock_guard<std::mutex> lock(mutex);
        if (!ready || last_submit_ms == 0u) return;
        const uint64_t now = rt69NowMs();
        const uint64_t age = now >= last_submit_ms
            ? now - last_submit_ms : 0u;
        if (pool.partial_frames() != 0u && age >= 150u) {
            collect_released_locked();
        rt76NoteAudioClockLocked();
            if (pool.flush_partial_padded()) {
                ++stale_flush;
                append_ready_locked();
            }
        }
#endif
    }
};
Rt71AudioOut g_rt71AudioOut;
}  // namespace
// Chamado pelo DeferringHost (iop_subsystem.cpp versionado)
// a cada submitAudio do IOP, antes do backend legado.
extern "C" bool ps2xRt71AudioSubmit(const int16_t *samples,
                                    size_t frames) {
    return g_rt71AudioOut.submit(samples, frames);
}
extern "C" void ps2xRt71AudioFlush() { g_rt71AudioOut.flush(); }
extern "C" void ps2xRt73AudioFlushStale() {
    g_rt71AudioOut.flush_if_stale();
}
// rt72 heartbeat coerente: fonte unica quando audout pronto.
extern "C" bool ps2xRt72AudioCounters(uint64_t *submitted,
                                      uint64_t *dropped,
                                      uint64_t *play) {
    std::lock_guard<std::mutex> lock(g_rt71AudioOut.mutex);
    if (!g_rt71AudioOut.ready) return false;
    *submitted = g_rt71AudioOut.pool.submitted_frames;
    *dropped = g_rt71AudioOut.pool.dropped_overflow +
               g_rt71AudioOut.dropped_notready;
    *play = g_rt71AudioOut.pool.play_calls;
    return true;
}
extern "C" void ps2xRt71AudioDiag(char *out, size_t outSize) {
    std::lock_guard<std::mutex> lock(g_rt71AudioOut.mutex);
    // rt73 janela do heartbeat: abertura silenciosa x
    // stream mudo em regime; underrun = pronto, ja tocou,
    // nada tocando e parcial/submit velho.
    uint32_t peakWin73 = 0;
    uint64_t nonzeroWin73 = 0, silentWin73 = 0;
    g_rt71AudioOut.pool.take_window(&peakWin73, &nonzeroWin73,
                                    &silentWin73);
    const uint64_t now73 = rt69NowMs();
    const uint64_t submitAge73 =
        g_rt71AudioOut.last_submit_ms != 0u &&
                now73 >= g_rt71AudioOut.last_submit_ms
            ? now73 - g_rt71AudioOut.last_submit_ms : 0u;
    if (g_rt71AudioOut.ready &&
        g_rt71AudioOut.pool.play_calls != 0u &&
        g_rt71AudioOut.pool.playing_count() == 0u &&
        g_rt71AudioOut.pool.ever_nonzero)
        ++g_rt71AudioOut.underrun_diag;
    std::snprintf(out, outSize,
                  "rt71audio(out_ready=%d init_rc=0x%x start_rc=0x%x "
                  "append_rc=0x%x append_fail=%llu play_calls=%llu "
                  "released=%llu submitted=%llu dropped_overflow=%llu "
                  "playing=%zu) rt72audio(peak=%u nonzero=%llu "
                  "silent=%llu dropped_notready=%llu discarded=%llu "
                  "release_unknown=%llu play_order_overflow=%llu "
                  "coherent=1) rt73audio(peak_win=%u "
                  "nonzero_win=%llu silent_win=%llu padded=%llu "
                  "stale_flush=%llu partial=%zu "
                  "submit_age_ms=%llu first_nonzero_ms=%llu "
                  "underrun_diag=%llu)",
                  g_rt71AudioOut.ready ? 1 : 0, g_rt71AudioOut.init_rc,
                  g_rt71AudioOut.start_rc, g_rt71AudioOut.append_rc,
                  static_cast<unsigned long long>(g_rt71AudioOut.append_fail),
                  static_cast<unsigned long long>(g_rt71AudioOut.pool.play_calls),
                  static_cast<unsigned long long>(g_rt71AudioOut.pool.released),
                  static_cast<unsigned long long>(g_rt71AudioOut.pool.submitted_frames),
                  static_cast<unsigned long long>(g_rt71AudioOut.pool.dropped_overflow),
                  g_rt71AudioOut.pool.playing_count(),
                  g_rt71AudioOut.pool.peak_abs,
                  static_cast<unsigned long long>(g_rt71AudioOut.pool.nonzero_frames),
                  static_cast<unsigned long long>(g_rt71AudioOut.pool.silent_frames),
                  static_cast<unsigned long long>(g_rt71AudioOut.dropped_notready),
                  static_cast<unsigned long long>(g_rt71AudioOut.pool.discarded),
                  static_cast<unsigned long long>(g_rt71AudioOut.release_unknown),
                  static_cast<unsigned long long>(g_rt71AudioOut.play_order_overflow),
                  peakWin73,
                  static_cast<unsigned long long>(nonzeroWin73),
                  static_cast<unsigned long long>(silentWin73),
                  static_cast<unsigned long long>(
                      g_rt71AudioOut.pool.padded_frames),
                  static_cast<unsigned long long>(
                      g_rt71AudioOut.stale_flush),
                  g_rt71AudioOut.pool.partial_frames(),
                  static_cast<unsigned long long>(submitAge73),
                  static_cast<unsigned long long>(
                      g_rt71AudioOut.first_nonzero_ms),
                  static_cast<unsigned long long>(
                      g_rt71AudioOut.underrun_diag));
}
#if !defined(PLATFORM_SWITCH)
#include <rlgl.h> // raylib low-level GL (screenshots); no raylib on Switch
#endif

namespace ps2_stubs
{
    void resetSifState();
}

namespace ps2_host_display
{
    std::atomic<float> displayAspect{4.0f / 3.0f};
    std::atomic<float> windowAspect{4.0f / 3.0f};
    std::atomic<bool> fitWindow{false};
    bool startMaximized = false;
    bool startFullscreen = false;

    void setAspect(float aspect)
    {
        displayAspect.store(aspect, std::memory_order_relaxed);
    }

    float aspect()
    {
        return fitWindow.load(std::memory_order_relaxed)
                   ? windowAspect.load(std::memory_order_relaxed)
                   : displayAspect.load(std::memory_order_relaxed);
    }

    void setFitWindow(bool enabled)
    {
        fitWindow.store(enabled, std::memory_order_relaxed);
    }

    void updateWindowAspect()
    {
#if defined(PLATFORM_SWITCH)
        // Fixed 1280x720 framebuffer, no window to measure.
        windowAspect.store(1280.0f / 720.0f, std::memory_order_relaxed);
#else
        const int width = GetScreenWidth();
        const int height = GetScreenHeight();
        if (width > 0 && height > 0)
            windowAspect.store(static_cast<float>(width) / static_cast<float>(height), std::memory_order_relaxed);
#endif
    }

    void setStartMaximized(bool enabled)
    {
        startMaximized = enabled;
    }

    void setStartFullscreen(bool enabled)
    {
        startFullscreen = enabled;
    }

    bool vsyncEnabled()
    {
        static const bool enabled = [] { const char *v = std::getenv("PS2X_VSYNC"); return !v || *v != '0'; }();
        return enabled;
    }

    // PS2X_PRESENT_SYNC (on by default, =0 disables): present once per emulated field. The present loop waits (up to
    // 50 ms, so the window stays responsive while the game loads) for the vsync tick to move before uploading the
    // frame; with real vsync each emulated field then becomes exactly one monitor refresh. Without it the 59.94 Hz
    // emulation and the 60 Hz loop sat near the same phase and ~1 ms of jitter repeated one field and skipped the
    // next, so a steady 30 FPS game looked like ~20-24.
    bool presentSyncEnabled()
    {
        static const bool enabled = [] { const char *v = std::getenv("PS2X_PRESENT_SYNC"); return !v || *v != '0'; }();
        return enabled;
    }

    std::mutex overlayMutex;
    std::string overlayNote;
    std::string lastFpsLine;
    unsigned lastFpsSerial = 0u;
    // v5: PS2X_TLS_STORAGE — plain global on Switch (no TLS there); the
    // profiling overlay calls fpsLine() from one thread at a time, and on
    // Switch the only caller is the Windows-only F6 capture (never runs).
    PS2X_TLS_STORAGE std::string t_fpsLineCopy;

    void setOverlayNote(const char *text)
    {
        std::lock_guard<std::mutex> lock(overlayMutex);
        overlayNote = text ? text : "";
    }

    const char *fpsLine(unsigned &serial)
    {
        std::lock_guard<std::mutex> lock(overlayMutex);
        serial = lastFpsSerial;
        t_fpsLineCopy = lastFpsLine;
        return t_fpsLineCopy.c_str();
    }

    std::atomic<uint64_t> gameFrames{0u};

    std::mutex presentMutex;
    std::vector<PresentRecord> presentRing(65536u);
    uint64_t presentCount = 0u;

    void notePresent(uint64_t field, uint64_t imageSequence)
    {
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        std::lock_guard<std::mutex> lock(presentMutex);
        presentRing[presentCount % presentRing.size()] = PresentRecord{now, field, imageSequence, gameFrames.load(std::memory_order_relaxed)};
        ++presentCount;
    }

    void copyPresents(double sinceHostSeconds, std::vector<PresentRecord> &out)
    {
        std::lock_guard<std::mutex> lock(presentMutex);
        const uint64_t first = presentCount > presentRing.size() ? presentCount - presentRing.size() : 0u;
        for (uint64_t i = first; i < presentCount; ++i)
        {
            const PresentRecord &r = presentRing[i % presentRing.size()];
            if (r.hostSeconds >= sinceHostSeconds)
                out.push_back(r);
        }
    }
    std::atomic<int64_t> worstGameFrameUs{0}; // longest game-frame interval since the overlay last read it

    void noteGameFrame()
    {
        gameFrames.fetch_add(1u, std::memory_order_relaxed);
        static std::chrono::steady_clock::time_point last{};
        const auto now = std::chrono::steady_clock::now();
        if (last.time_since_epoch().count() != 0)
        {
            const int64_t us = std::chrono::duration_cast<std::chrono::microseconds>(now - last).count();
            int64_t worst = worstGameFrameUs.load(std::memory_order_relaxed);
            while (us > worst && !worstGameFrameUs.compare_exchange_weak(worst, us, std::memory_order_relaxed))
            {
            }
        }
        last = now;
    }

    // FPS overlay, toggled with F3 (PS2X_SHOW_FPS=1 starts with it on). Once per second:
    // - Game: game frames (main-loop iterations reported by the port);
    // - Screen: host presents (PCSX2's GS: its presents on the GS thread);
    // - Speed: emulated vsync fields per second vs 59.94 (NTSC);
    // - worst frame: the longest game-frame interval of the last second (hitches the averages hide).
    struct FpsOverlay
    {
        bool visible = [] { const char *v = std::getenv("PS2X_SHOW_FPS"); return v && *v == '1'; }();
        std::chrono::steady_clock::time_point windowStart = std::chrono::steady_clock::now();
        std::chrono::steady_clock::time_point lastPresent = windowStart;
        uint64_t startFrames = 0u;
        uint64_t startFields = 0u;
        uint32_t presents = 0u;
        uint64_t startGsPresents = 0u;
        double worstPresentMs = 0.0;
        std::string text = "FPS ...";

        void present(uint64_t field)
        {
            const auto now = std::chrono::steady_clock::now();
            lastPresent = now;
            ++presents;
            const double seconds = std::chrono::duration<double>(now - windowStart).count();
            if (seconds < 1.0)
                return;
            const uint64_t frames = gameFrames.load(std::memory_order_relaxed);
            worstPresentMs = static_cast<double>(worstGameFrameUs.exchange(0, std::memory_order_relaxed)) / 1000.0;
            const double fields = static_cast<double>(field - startFields) / seconds;
            // With PCSX2's GS the screen is its presents on the GS thread, not this loop's.
            if (GSPcsx2Backend::Active())
            {
                const uint64_t gsPresents = GSPcsx2Backend::Presents();
                presents = static_cast<uint32_t>(gsPresents - startGsPresents);
                startGsPresents = gsPresents;
            }
            char line[160];
            std::snprintf(line, sizeof(line), "Game %.0f FPS | Screen %.0f | Speed %.0f%% | worst frame %.0f ms",
                          static_cast<double>(frames - startFrames) / seconds, presents / seconds, 100.0 * fields / 59.94,
                          worstPresentMs);
            text = line;
            {
                std::lock_guard<std::mutex> lock(ps2_host_display::overlayMutex);
                lastFpsLine = line;
                ++lastFpsSerial;
            }
            windowStart = now;
            startFrames = frames;
            startFields = field;
            presents = 0u;
            worstPresentMs = 0.0;
        }

        void draw() const
        {
#if defined(PLATFORM_SWITCH)
            return; // no-op on Switch: no raylib text drawing
#else
            const int fontSize = std::max(16, GetScreenHeight() / 36);
            std::string note;
            {
                std::lock_guard<std::mutex> lock(ps2_host_display::overlayMutex);
                note = overlayNote;
            }
            if (!note.empty())
            {
                const int noteWidth = MeasureText(note.c_str(), fontSize);
                DrawRectangle(8, 8, noteWidth + 16, fontSize + 12, Fade(MAROON, 0.8f));
                DrawText(note.c_str(), 16, 14, fontSize, RAYWHITE);
            }
            if (!visible)
                return;
            const int width = MeasureText(text.c_str(), fontSize);
            const int y = GetScreenHeight() - fontSize - 20;
            DrawRectangle(8, y - 6, width + 16, fontSize + 12, Fade(BLACK, 0.6f));
            DrawText(text.c_str(), 16, y, fontSize, RAYWHITE);
#endif
        }
    };
}

#define ELF_MAGIC 0x464C457F // "\x7FELF" in little endian
#define ET_EXEC 2            // Executable file
#define EM_MIPS 8            // MIPS architecture
#define PT_LOAD 1            // Loadable segment

#if defined(PLATFORM_VITA)
static constexpr int HOST_WINDOW_WIDTH = 960;
static constexpr int HOST_WINDOW_HEIGHT = 544;
#else
static constexpr int HOST_WINDOW_WIDTH = 640;
static constexpr int HOST_WINDOW_HEIGHT = 480;
#endif
struct ElfHeader
{
    uint32_t magic;
    uint8_t elf_class;
    uint8_t endianness;
    uint8_t version;
    uint8_t os_abi;
    uint8_t abi_version;
    uint8_t padding[7];
    uint16_t type;
    uint16_t machine;
    uint32_t version2;
    uint32_t entry;
    uint32_t phoff;
    uint32_t shoff;
    uint32_t flags;
    uint16_t ehsize;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
};

struct ProgramHeader
{
    uint32_t type;
    uint32_t offset;
    uint32_t vaddr;
    uint32_t paddr;
    uint32_t filesz;
    uint32_t memsz;
    uint32_t flags;
    uint32_t align;
};

namespace
{
    constexpr uint32_t kGuestHeapDefaultBase = 0x00100000u;
    constexpr uint32_t kGuestHeapDefaultAlignment = 16u;
    constexpr uint32_t kGuestHeapSafetyPad = 0x1000u;
    constexpr uint32_t kGuestHeapHardLimit = 0x01F00000u;

    constexpr uint32_t COP0_CAUSE_EXCCODE_MASK = 0x0000007Cu;
    constexpr uint32_t COP0_CAUSE_BD = 0x80000000u;
    constexpr uint32_t COP0_STATUS_EXL = 0x00000002u;
    constexpr uint32_t COP0_STATUS_BEV = 0x00400000u;
    constexpr uint32_t EXCEPTION_VECTOR_GENERAL = 0x80000080u;
    constexpr uint32_t EXCEPTION_VECTOR_TLB_REFILL = 0x80000000u;
    constexpr uint32_t EXCEPTION_VECTOR_BOOT = 0xBFC00200u;

    struct DispatchHistory
    {
        std::array<uint32_t, 64> pcs{};
        uint32_t next = 0u;
        bool wrapped = false;
    };

    // v5: PS2X_TLS_STORAGE — plain globals on Switch (no TLS there). Safe:
    // only one thread touches them at a time (main thread at boot via
    // observeEntry/lookupFunction, game thread at run via dispatchGuestBranch).
    PS2X_TLS_STORAGE DispatchHistory g_dispatchHistory;
    PS2X_TLS_STORAGE uint64_t g_guestJumpSerial = 0u;

    // v14 M0: entry counts for the six movie-library functions, in the same
    // order as kMoviePcs in dispatchGuestBranch below. Atomics: the game
    // thread counts, the host present loop reads for the census line.
    std::atomic<uint64_t> g_movieCalls[6]{};

    struct BranchEvent
    {
        uint32_t kind;
        uint32_t source;
        uint32_t target;
        uint32_t sp;
        uint32_t ra;
        uint32_t extra;
    };

    struct BranchTrace
    {
        std::vector<BranchEvent> events;
        size_t next = 0u;
        bool wrapped = false;
    };

    const size_t g_branchTraceSize = []() -> size_t
    {
        const char *value = std::getenv("PS2X_BRANCH_TRACE");
        return value ? static_cast<size_t>(std::strtoul(value, nullptr, 10)) : 0u;
    }();

    BranchTrace *branchTrace()
    {
        const size_t size = g_branchTraceSize;
        if (size == 0u)
        {
            return nullptr;
        }
        // v5: PS2X_TLS_STORAGE — plain static on Switch (no TLS there);
        // only touched when PS2X_BRANCH_TRACE is set, on the game thread.
        // NOTE: the `static` is load-bearing — bare `thread_local` at block
        // scope implies static storage, but the macro expands to nothing on
        // Switch, so without it this would be a stack local and the `&trace`
        // return below would dangle (caught by -Wreturn-local-addr).
        static PS2X_TLS_STORAGE BranchTrace trace;
        if (trace.events.empty())
        {
            trace.events.resize(size);
        }
        return &trace;
    }

    void pushBranchEvent(uint32_t kind, uint32_t source, uint32_t target, R5900Context *ctx, uint32_t extra)
    {
        BranchTrace *trace = branchTrace();
        if (!trace)
        {
            return;
        }
        trace->events[trace->next] = {kind, source, target, static_cast<uint32_t>(_mm_extract_epi32(ctx->r[29], 0)),
                                      static_cast<uint32_t>(_mm_extract_epi32(ctx->r[31], 0)), extra};
        trace->next = (trace->next + 1u) % trace->events.size();
        if (trace->next == 0u)
        {
            trace->wrapped = true;
        }
    }

    void dumpBranchTrace()
    {
        BranchTrace *trace = branchTrace();
        if (!trace)
        {
            return;
        }
        const char *path = std::getenv("PS2X_BRANCH_TRACE_FILE");
        FILE *file = path ? std::fopen(path, "w") : nullptr;
        FILE *out = file ? file : stderr;
        const size_t count = trace->wrapped ? trace->events.size() : trace->next;
        static const char *const kKinds[] = {"call", "ret", "jump", "sched"};
        for (size_t i = 0; i < count; ++i)
        {
            const BranchEvent &e = trace->events[(trace->next + trace->events.size() - count + i) % trace->events.size()];
            std::fprintf(out, "%s src=%08x dst=%08x sp=%08x ra=%08x x=%08x\n", kKinds[e.kind & 3u], e.source, e.target, e.sp, e.ra, e.extra);
        }
        if (file)
        {
            std::fclose(file);
        }
    }

    bool computeFileCrc32(const std::string &path, uint32_t &crcOut)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
        {
            return false;
        }

        static const std::array<uint32_t, 256> table = []
        {
            std::array<uint32_t, 256> values{};
            for (uint32_t i = 0; i < values.size(); ++i)
            {
                uint32_t value = i;
                for (uint32_t bit = 0; bit < 8; ++bit)
                {
                    value = (value & 1u) ? (0xEDB88320u ^ (value >> 1u)) : (value >> 1u);
                }
                values[i] = value;
            }
            return values;
        }();

        uint32_t crc = 0xFFFFFFFFu;
        std::array<uint8_t, 16 * 1024> buffer{};
        while (file.good())
        {
            file.read(reinterpret_cast<char *>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
            const std::streamsize count = file.gcount();
            for (std::streamsize i = 0; i < count; ++i)
            {
                crc = table[(crc ^ buffer[static_cast<size_t>(i)]) & 0xFFu] ^ (crc >> 8u);
            }
        }
        if (file.bad())
        {
            return false;
        }
        crcOut = ~crc;
        return true;
    }

    void pushDispatchPc(uint32_t pc)
    {
        DispatchHistory &h = g_dispatchHistory;
        h.pcs[h.next] = pc;
        h.next = (h.next + 1u) % static_cast<uint32_t>(h.pcs.size());
        if (h.next == 0u)
        {
            h.wrapped = true;
        }
    }

    std::string formatDispatchHistory()
    {
        const DispatchHistory &h = g_dispatchHistory;
        const uint32_t count = h.wrapped ? static_cast<uint32_t>(h.pcs.size()) : h.next;
        if (count == 0u)
        {
            return "(empty)";
        }

        std::ostringstream oss;
        bool first = true;
        for (uint32_t i = 0u; i < count; ++i)
        {
            const uint32_t idx = (h.next + h.pcs.size() - count + i) % static_cast<uint32_t>(h.pcs.size());
            if (!first)
            {
                oss << " -> ";
            }
            first = false;
            oss << "0x" << std::hex << h.pcs[idx];
        }
        return oss.str();
    }

    uint32_t selectExceptionVector(const R5900Context *ctx, bool tlbRefill)
    {
        if (ctx->cop0_status & COP0_STATUS_BEV)
        {
            return EXCEPTION_VECTOR_BOOT;
        }
        return tlbRefill ? EXCEPTION_VECTOR_TLB_REFILL : EXCEPTION_VECTOR_GENERAL;
    }

    void seedVu0IdleSuccess(R5900Context *ctx)
    {
        if (!ctx)
        {
            return;
        }

        ctx->vu0_clip_flags = 0;
        ctx->vu0_clip_flags2 = 0;
        ctx->vu0_mac_flags = 0;
        ctx->vu0_status = 0;
        ctx->vu0_q = 1.0f;
        ctx->vu0_r = _mm_castsi128_ps(_mm_set1_epi32(0x3F800000));
        ctx->vu0_vpu_stat = 0;
        ctx->vu0_vpu_stat2 = 0;
    }

    void copyVu0ContextToState(const R5900Context *ctx, VU1State &state)
    {
        std::memset(&state, 0, sizeof(state));

        for (uint32_t i = 0; i < 32u; ++i)
        {
            _mm_storeu_ps(state.vf[i], ctx->vu0_vf[i]);
        }
        for (uint32_t i = 0; i < 16u; ++i)
        {
            state.vi[i] = static_cast<int16_t>(ctx->vi[i]);
        }

        _mm_storeu_ps(state.acc, ctx->vu0_acc);
        state.q = ctx->vu0_q;
        state.p = ctx->vu0_p;
        state.i = ctx->vu0_i;
        alignas(16) uint32_t rWords[4]{};
        _mm_storeu_si128(reinterpret_cast<__m128i *>(rWords), _mm_castps_si128(ctx->vu0_r));
        state.r = 0x3F800000u | (rWords[0] & 0x007FFFFFu);
        state.pc = ctx->vu0_pc;
        state.mac = ctx->vu0_mac_flags;
        state.clip = ctx->vu0_clip_flags;
        state.status = ctx->vu0_status;
        state.itop = ctx->vu0_itop;
        state.dBitEnabled = (ctx->vu0_fbrst & (1u << 2)) != 0u;
        state.tBitEnabled = (ctx->vu0_fbrst & (1u << 3)) != 0u;

        state.vf[0][0] = 0.0f;
        state.vf[0][1] = 0.0f;
        state.vf[0][2] = 0.0f;
        state.vf[0][3] = 1.0f;
        state.vi[0] = 0;
    }

    void copyVu0StateToContext(const VU1State &state, R5900Context *ctx)
    {
        for (uint32_t i = 0; i < 32u; ++i)
        {
            ctx->vu0_vf[i] = _mm_loadu_ps(state.vf[i]);
        }
        for (uint32_t i = 0; i < 16u; ++i)
        {
            ctx->vi[i] = static_cast<uint16_t>(state.vi[i]);
        }

        ctx->vu0_acc = _mm_loadu_ps(state.acc);
        ctx->vu0_q = state.q;
        ctx->vu0_p = state.p;
        ctx->vu0_i = state.i;
        ctx->vu0_r = _mm_castsi128_ps(_mm_set1_epi32(static_cast<int32_t>(state.r)));
        ctx->vu0_mac_flags = state.mac;
        ctx->vu0_clip_flags = state.clip;
        ctx->vu0_clip_flags2 = state.clip;
        ctx->vu0_status = static_cast<uint16_t>(state.status);
        ctx->vu0_itop = state.itop;
        ctx->vu0_pc = state.pc;
        ctx->vu0_tpc = state.pc;
        ctx->vu0_vpu_stat = (ctx->vu0_vpu_stat & 0xFF00u) | (state.stoppedByD ? (1u << 1) : 0u) | (state.stoppedByT ? (1u << 2) : 0u);
        ctx->vu0_vpu_stat2 = 0;

        ctx->vu0_vf[0] = _mm_set_ps(1.0f, 0.0f, 0.0f, 0.0f);
        ctx->vi[0] = 0;
    }

    void raiseCop0Exception(R5900Context *ctx, uint32_t exceptionCode, bool tlbRefill = false)
    {
        if (ctx->in_delay_slot)
        {
            ctx->cop0_epc = ctx->branch_pc;
            ctx->cop0_cause = (ctx->cop0_cause & ~COP0_CAUSE_EXCCODE_MASK) |
                              ((exceptionCode << 2) & COP0_CAUSE_EXCCODE_MASK) |
                              COP0_CAUSE_BD;
        }
        else
        {
            ctx->cop0_epc = ctx->pc;
            ctx->cop0_cause = (ctx->cop0_cause & ~(COP0_CAUSE_EXCCODE_MASK | COP0_CAUSE_BD)) |
                              ((exceptionCode << 2) & COP0_CAUSE_EXCCODE_MASK);
        }

        ctx->cop0_status |= COP0_STATUS_EXL;
        ctx->pc = selectExceptionVector(ctx, tlbRefill);
        ctx->in_delay_slot = false;
    }

    std::filesystem::path normalizeAbsolutePath(const std::filesystem::path &path)
    {
        if (path.empty())
        {
            return {};
        }

#if defined(PLATFORM_VITA) || defined(PLATFORM_SWITCH) || defined(__SWITCH__)
        // v8a: device-prefixed paths ("sdmc:/...", "ux0:/...") are absolute
        // on their platform even though std::filesystem::absolute() treats
        // them as relative (no leading '/') and prefixes the CWD, mangling
        // the path (PROGRESS.md §8.23: on Switch this doubled
        // "sdmc:/switch/urban-reign/..." and broke every sceCdRead, because
        // getCdImagePath() returned a path that does not exist). The Vita
        // already had this guard; the Switch has the same class of path.
        const std::string generic = path.generic_string();
        const std::size_t colon = generic.find(':');
        if (colon != std::string::npos && colon != 0u)
        {
            const std::size_t slash = generic.find_first_of("/\\");
            if (slash == std::string::npos || colon < slash)
            {
                return path.lexically_normal();
            }
        }
#endif

        std::error_code ec;
        const std::filesystem::path absolute = std::filesystem::absolute(path, ec);
        if (ec)
        {
            return path.lexically_normal();
        }
        return absolute.lexically_normal();
    }

    PS2Runtime::IoPaths &runtimeIoPaths()
    {
        static PS2Runtime::IoPaths paths = []()
        {
            PS2Runtime::IoPaths defaults;
            std::error_code ec;
            const std::filesystem::path cwd = std::filesystem::current_path(ec);
            defaults.elfDirectory = ec ? std::filesystem::path(".") : cwd.lexically_normal();
            defaults.hostRoot = defaults.elfDirectory;
            defaults.cdRoot = defaults.elfDirectory;
            defaults.mcRoot = defaults.elfDirectory / "mc0";
            return defaults;
        }();

        return paths;
    }

    std::string readGuestPrintableString(const uint8_t *rdram, uint32_t addr, size_t maxLen)
    {
        std::string out;
        if (!rdram || maxLen == 0)
        {
            return out;
        }

        out.reserve(std::min<size_t>(maxLen, 64));
        for (size_t i = 0; i < maxLen; ++i)
        {
            const char ch = static_cast<char>(rdram[(addr + static_cast<uint32_t>(i)) & PS2_RAM_MASK]);
            if (ch == '\0')
            {
                break;
            }
            if (ch >= 0x20 && ch < 0x7F)
            {
                out.push_back(ch);
            }
            else
            {
                out.push_back('.');
            }
        }
        return out;
    }
}

void ps2xHostVsyncSetWindow(void *window) noexcept; // Kernel/host_vsync.cpp
void ps2xEeFlushDeferredCycles() noexcept; // Kernel/EeScheduler.cpp

#if defined(PLATFORM_SWITCH)
// The latched RGBA frame lives here on Switch: no GL texture, the main loop
// blits it to the libnx framebuffer (ps2_switch_present).
static std::vector<uint8_t> s_uploadScratch;
#endif

static void UploadFrame(
#if !defined(PLATFORM_SWITCH)
    Texture2D &tex,
#endif
    PS2Runtime *rt, uint32_t &outWidth, uint32_t &outHeight,
    bool hashImages, GSSharedPresent::Frame &diagnostic)
{
    static uint64_t s_lastPresentationTick = std::numeric_limits<uint64_t>::max();
    static uint32_t s_lastWidth = 0u;
    static uint32_t s_lastHeight = 0u;
#if defined(PLATFORM_SWITCH)
    std::vector<uint8_t> &s_scratch = s_uploadScratch;
#else
    static std::vector<uint8_t> s_scratch;
#endif
    static uint64_t s_lastHash = 0u;
    diagnostic.contentHash = s_lastHash;
    diagnostic.hashValid = hashImages && s_lastWidth != 0u && s_lastHeight != 0u;

    const uint64_t currentTick = rt->eeScheduler().currentVSyncTick();
    if (currentTick == s_lastPresentationTick)
    {
        outWidth = s_lastWidth;
        outHeight = s_lastHeight;
        return;
    }
    s_lastPresentationTick = currentTick;
    rt->gs().latchHostPresentationFrame();
    if (GSSharedPresent::Active())
    {
        outWidth = outHeight = 0u;
        return;
    }

    uint32_t width = 0u;
    uint32_t height = 0u;
    bool gpuPresented = false;
    if (!rt->gs().copyLatchedHostPresentationFrame(s_scratch, width, height, nullptr, nullptr, nullptr,
                                                   &gpuPresented) ||
        width == 0u || height == 0u)
    {
        diagnostic.hashValid = false;
        outWidth = s_lastWidth = 0u;
        outHeight = s_lastHeight = 0u;
        return;
    }

    if (gpuPresented)
    {
        // v17.0: quadro já na tela (present direto do target do card);
        // scratch vazio sinaliza ao loop principal para não reapresentar.
        s_scratch.clear();
        diagnostic.hashValid = false;
        outWidth = s_lastWidth = width;
        outHeight = s_lastHeight = height;
        return;
    }
#if !defined(PLATFORM_SWITCH)
    if (tex.id == 0 || static_cast<uint32_t>(tex.width) != width || static_cast<uint32_t>(tex.height) != height)
    {
        if (tex.id != 0)
            UnloadTexture(tex);
        Image image = GenImageColor(static_cast<int>(width), static_cast<int>(height), BLACK);
        tex = LoadTextureFromImage(image);
        UnloadImage(image);
        SetTextureFilter(tex, TEXTURE_FILTER_BILINEAR);
    }
    UpdateTexture(tex, s_scratch.data());
#endif
    if (hashImages)
    {
        const auto mix = [](uint32_t value)
        {
            value ^= value >> 16u;
            value *= 0x7feb352du;
            value ^= value >> 15u;
            value *= 0x846ca68bu;
            return value ^ (value >> 16u);
        };
        uint32_t sum = 0u;
        uint32_t hashXor = 0u;
        for (uint32_t i = 0u; i < width * height; ++i)
        {
            uint32_t pixel;
            std::memcpy(&pixel, s_scratch.data() + static_cast<size_t>(i) * 4u, sizeof(pixel));
            const uint32_t value = mix(pixel ^ mix(i + 1u));
            sum += value;
            hashXor ^= mix(value ^ 0x9e3779b9u);
        }
        diagnostic.contentHash = s_lastHash = static_cast<uint64_t>(sum) | (static_cast<uint64_t>(hashXor) << 32u);
        diagnostic.width = width;
        diagnostic.height = height;
        diagnostic.hashValid = true;
    }
    outWidth = s_lastWidth = width;
    outHeight = s_lastHeight = height;
}

PS2Runtime::PS2Runtime()
{
    m_iopHost = std::make_unique<PS2IopHostAdapter>(*this);
    m_iopSubsystem = std::make_unique<ps2x::iop::IopSubsystem>(*m_iopHost);

    m_eeScheduler = std::make_unique<EeScheduler>(*this);

    // Assign rather than memset: R5900Context's constructor zeroes itself and
    // then applies the COP0 reset values, which a memset here would discard.
    m_cpuContext = R5900Context{};

    // R0 is always zero in MIPS
    m_cpuContext.r[0] = _mm_set1_epi32(0);
    m_cpuContext.vu0_vf[0] = _mm_set_ps(1.0f, 0.0f, 0.0f, 0.0f);
    m_cpuContext.vu0_q = 1.0f;
    m_cpuContext.vu0_r = _mm_castsi128_ps(_mm_set1_epi32(0x3F800000));

    // Stack pointer (SP) and global pointer (GP) will be set by the loaded ELF

    m_loadedModules.clear();
    m_guestHeapBlocks.clear();
    m_guestHeapBase = kGuestHeapDefaultBase;
    m_guestHeapEnd = kGuestHeapDefaultBase;
    m_guestHeapLimit = std::min(kGuestHeapHardLimit, PS2_RAM_SIZE);
    m_guestHeapSuggestedBase = kGuestHeapDefaultBase;
    m_guestHeapConfigured = false;
    m_asyncCallbackStackFloor = ps2x::kernel_memory::kCallbackStackFloor;
    m_asyncCallbackStackTop = ps2x::kernel_memory::kCallbackStackTop;
}

void PS2Runtime::setDebugUiCallbacks(DebugUiCallback initCallback,
                                     DebugUiCallback drawCallback,
                                     DebugUiCallback shutdownCallback,
                                     void *userData)
{
    if (m_debugUiInitialized && m_debugUiShutdownCallback)
    {
        m_debugUiShutdownCallback(*this, m_debugUiUserData);
        m_debugUiInitialized = false;
    }

    m_debugUiInitCallback = initCallback;
    m_debugUiDrawCallback = drawCallback;
    m_debugUiShutdownCallback = shutdownCallback;
    m_debugUiUserData = userData;
}

PS2Runtime::~PS2Runtime()
{
    try
    {
        // rt76 shutdown: IOP joinado/drenado primeiro, GS
        // fechado antes do present (breadcrumb por etapa).
        rt76ShutdownCrumb(
            ur::gs::rt76::ShutdownStep::RequestStop);
        requestStop();
        m_iopSubsystem.reset(); // join do worker no destrutor
        rt76ShutdownCrumb(ur::gs::rt76::ShutdownStep::IopJoin);
        m_iopHost.reset();
#if defined(PLATFORM_VITA) || defined(PLATFORM_SWITCH)
        g_rt71AudioOut.shutdown(); // rt71 audout
        m_audioBackend.stopAll();
        m_audioBackend.setAudioReady(false);
#else
        if (IsAudioDeviceReady())
        {
            m_audioBackend.stopAll();
            m_audioBackend.setAudioReady(false);
            CloseAudioDevice();
        }
#endif
        if (m_debugUiInitialized && m_debugUiShutdownCallback)
        {
            m_debugUiShutdownCallback(*this, m_debugUiUserData);
            m_debugUiInitialized = false;
        }

#if defined(PLATFORM_SWITCH)
        // Fase 2 D3c (§8.90): o backend de GS (e o card deko3d) morre ANTES
        // do present — o destrutor do card destrói objetos deko3d e precisa
        // do `DkDevice` vivo.
        m_gs.releaseRasterBackend();
        rt76ShutdownCrumb(ur::gs::rt76::ShutdownStep::GsClose);
        ps2_switch_present::shutdown();
        rt76ShutdownCrumb(
            ur::gs::rt76::ShutdownStep::PresentClose);
#else
        rt76ShutdownCrumb(ur::gs::rt76::ShutdownStep::GsClose);
        if (IsWindowReady())
        {
            CloseWindow();
        }
        rt76ShutdownCrumb(
            ur::gs::rt76::ShutdownStep::PresentClose);
#endif
        rt76ShutdownCrumb(ur::gs::rt76::ShutdownStep::Done);
        m_loadedModules.clear();
    }
    catch (const std::exception &e)
    {
        std::cerr << "[~PS2Runtime] cleanup exception: " << e.what() << std::endl;
    }
    catch (...)
    {
        std::cerr << "[~PS2Runtime] cleanup exception: unknown" << std::endl;
    }
}

ps2x::iop::ModuleLoadResult PS2Runtime::loadIopModule(std::string_view path, const void *arguments, uint32_t argumentSize)
{
    auto scope = m_iopHost->enterCall(nullptr, m_memory.getRDRAM());
    return m_iopSubsystem->loadModule(path, arguments, argumentSize);
}

ps2x::iop::ModuleLoadResult PS2Runtime::loadIopModuleBuffer(uint32_t guestAddress, const void *arguments, uint32_t argumentSize)
{
    auto scope = m_iopHost->enterCall(nullptr, m_memory.getRDRAM());
    return m_iopSubsystem->loadModuleBuffer(guestAddress, arguments, argumentSize);
}

bool PS2Runtime::stopIopModule(int32_t moduleId, int32_t *result)
{
    auto scope = m_iopHost->enterCall(nullptr, m_memory.getRDRAM());
    return m_iopSubsystem->stopModule(moduleId, result);
}

ps2x::iop::RpcAbi PS2Runtime::selectIopRpcAbi(const ps2x::iop::RpcAbiRequest &request) const
{
    return m_iopSubsystem->selectRpcAbi(request);
}

bool PS2Runtime::canBindIopRpc(uint32_t sid) const noexcept
{
    return m_iopSubsystem->canBindRpc(sid);
}

ps2x::iop::RpcResult PS2Runtime::handleIopRpc(uint8_t *rdram, R5900Context *ctx, ps2x::iop::RpcRequest request)
{
    auto scope = m_iopHost->enterCall(ctx, rdram);
    // SifCallRpc gives each call its own token and files a pending NOWAIT call under it; the IOP reports the end with
    // the token it was given. Overwriting it with the scope's lost every asynchronous completion (the client stayed
    // busy forever; PROGRESS §66).
    if (request.callToken == 0u)
        request.callToken = scope.token();
    else
        g_rt69RpcNowait.fetch_add(1u, std::memory_order_relaxed);
    g_rt69Rpc.fetch_add(1u, std::memory_order_relaxed);
    g_rt69RpcMs.store(rt69NowMs(), std::memory_order_relaxed);
    rt76NoteProducer(ur::gs::rt76::Producer::SifRpcIop);
    ps2xRt70TracePush(ur::gs::rt70::kRpc, request.callToken,
                      static_cast<uint32_t>(
                          g_rt69Rpc.load(std::memory_order_relaxed)),
                      0, 0); // rt70 bloco IOP
    return m_iopSubsystem->handleRpc(request);
}

void PS2Runtime::notifyIopSifTransfer(uint8_t *rdram, const ps2x::iop::SifTransfer &transfer)
{
    g_rt69SifNotify.fetch_add(1u, std::memory_order_relaxed);
    g_rt69SifNotifyMs.store(rt69NowMs(), std::memory_order_relaxed);
    rt76NoteProducer(ur::gs::rt76::Producer::SifRpcIop);
    ps2xRt70TracePush(ur::gs::rt70::kSifNotify,
                      static_cast<uint32_t>(g_rt69SifNotify.load(
                          std::memory_order_relaxed)),
                      0, 0, 0); // rt70 bloco SIF/ADX
    auto scope = m_iopHost->enterCall(nullptr, rdram);
    m_iopSubsystem->onSifTransfer(transfer);
}

void PS2Runtime::advanceIopEeCycles(uint64_t eeCycles) noexcept
{
    m_iopSubsystem->runEeCycles(eeCycles);
}

void PS2Runtime::resetIop()
{
    m_iopSubsystem->reset();
}

ps2x::iop::DebugSnapshot PS2Runtime::iopDebugSnapshot() const
{
    return m_iopSubsystem->debugSnapshot();
}

uint32_t PS2Runtime::allocateIopMemory(uint32_t size, uint32_t alignment)
{
    return m_iopSubsystem ? m_iopSubsystem->allocateMemory(size, alignment) : 0u;
}

bool PS2Runtime::freeIopMemory(uint32_t address)
{
    return m_iopSubsystem && m_iopSubsystem->freeMemory(address);
}

bool PS2Runtime::readIopMemory(uint32_t address, void *destination, size_t size) const
{
    return m_iopSubsystem && m_iopSubsystem->readMemory(address, destination, size);
}

bool PS2Runtime::writeIopMemory(uint32_t address, const void *source, size_t size)
{
    return m_iopSubsystem && m_iopSubsystem->writeMemory(address, source, size);
}

bool PS2Runtime::zeroIopMemory(uint32_t address, size_t size)
{
    return m_iopSubsystem && m_iopSubsystem->zeroMemory(address, size);
}

bool PS2Runtime::isIopMemoryRange(uint32_t address, size_t size) const
{
    return m_iopSubsystem && m_iopSubsystem->isMemoryRange(address, size);
}

bool PS2Runtime::syncCoreSubsystems()
{
    uint8_t *const rdram = m_memory.getRDRAM();
    uint8_t *const gsVram = m_memory.getGSVRAM();
    if (!rdram || !gsVram)
    {
        return false;
    }

    if (m_boundRdram == rdram && m_boundGSVram == gsVram)
    {
        return true;
    }

    m_gs.init(gsVram, static_cast<uint32_t>(PS2_GS_VRAM_SIZE), &m_memory.gs());
    ps2xSetLocalToHostGs(&m_gs);
    ps2x::asyncvif::setGifProcessor([this](const uint8_t *data, uint32_t size)
                                     { m_gs.processGIFPacket(data, size); });
    m_gifArbiter.setProcessPacketFn([this](const uint8_t *data, uint32_t size)
                                    {
                                        if (!ps2x::asyncvif::submitGif(data, size))
                                            m_gs.processGIFPacket(data, size); });
    m_memory.setGifArbiter(&m_gifArbiter);
    ps2x::asyncvif::setFbrstProvider([this]() -> uint32_t
                                     {
                                         R5900Context *context = m_eeScheduler ? m_eeScheduler->currentContext() : nullptr;
                                         return (context ? context : &m_cpuContext)->vu0_fbrst; });
    m_memory.setVu1MscalCallback([this](uint32_t startPC, uint32_t top, uint32_t itop)
                                 {
                                     const bool onVuThread = ps2x::asyncvif::onWorker();
                                     R5900Context *cpuContext = nullptr;
                                     if (!onVuThread)
                                     {
                                         cpuContext = m_eeScheduler ? m_eeScheduler->currentContext() : nullptr;
                                         if (!cpuContext)
                                             cpuContext = &m_cpuContext;
                                     }
                                     const uint32_t fbrst = onVuThread ? ps2x::asyncvif::currentFbrst() : cpuContext->vu0_fbrst;
                                     m_vu1.state().dBitEnabled = (fbrst & (1u << 10)) != 0u;
                                     m_vu1.state().tBitEnabled = (fbrst & (1u << 11)) != 0u;
                                     m_vu1.execute(m_memory.getVU1Code(), PS2_VU1_CODE_SIZE,
                                                   m_memory.getVU1Data(), PS2_VU1_DATA_SIZE,
                                                   m_gs, &m_memory, startPC, top, itop, 65536);
                                     if (cpuContext)
                                         cpuContext->vu0_vpu_stat =
                                             (cpuContext->vu0_vpu_stat & ~0x0600u) |
                                             (m_vu1.state().stoppedByD ? 0x0200u : 0u) |
                                             (m_vu1.state().stoppedByT ? 0x0400u : 0u); });
    ps2x::asyncvif::setVu1Timing({[this]() -> uint64_t
                                  { return m_eeScheduler ? m_eeScheduler->currentCycle() : 0u; },
                                  [this]() -> uint64_t
                                  { return m_vu1.state().cycles; },
                                  [this](uint64_t cycles) -> uint64_t
                                  { return m_eeScheduler ? m_eeScheduler->consumeCycles(cycles) : 0u; }});
    m_memory.setVu1MscntCallback([this](uint32_t top, uint32_t itop)
                                 {
                                     const bool onVuThread = ps2x::asyncvif::onWorker();
                                     R5900Context *cpuContext = nullptr;
                                     if (!onVuThread)
                                     {
                                         cpuContext = m_eeScheduler ? m_eeScheduler->currentContext() : nullptr;
                                         if (!cpuContext)
                                             cpuContext = &m_cpuContext;
                                     }
                                     const uint32_t fbrst = onVuThread ? ps2x::asyncvif::currentFbrst() : cpuContext->vu0_fbrst;
                                     m_vu1.state().dBitEnabled = (fbrst & (1u << 10)) != 0u;
                                     m_vu1.state().tBitEnabled = (fbrst & (1u << 11)) != 0u;
                                     m_vu1.resume(m_memory.getVU1Code(), PS2_VU1_CODE_SIZE,
                                                  m_memory.getVU1Data(), PS2_VU1_DATA_SIZE,
                                                  m_gs, &m_memory, top, itop, 65536);
                                     if (cpuContext)
                                         cpuContext->vu0_vpu_stat =
                                             (cpuContext->vu0_vpu_stat & ~0x0600u) |
                                             (m_vu1.state().stoppedByD ? 0x0200u : 0u) |
                                             (m_vu1.state().stoppedByT ? 0x0400u : 0u); });
    resetIop();
    m_vu0.reset();
    m_vu1.reset();

    m_boundRdram = rdram;
    m_boundGSVram = gsVram;
    return true;
}

bool PS2Runtime::initialize(const char *title)
{
    try
    {
        if (!m_memory.initialize())
        {
            std::cerr << "Failed to initialize PS2 memory" << std::endl;
            return false;
        }

#if defined(PLATFORM_VITA)
        InitWindow(HOST_WINDOW_WIDTH, HOST_WINDOW_HEIGHT, title); // raylib vita does not support audio
#elif defined(PLATFORM_SWITCH)
        // No raylib on Horizon: v9 presents through deko3d (GPU blit),
        // falling back to the 1280x720 libnx framebuffer (ps2_switch_present).
        // Audio: audout 48k stereo (rt71); the software GS draws into the
        // framebuffer via ps2_switch_present::present in the main loop.
        if (!ps2_switch_present::initialize())
        {
            std::cerr << "Failed to create the Switch framebuffer" << std::endl;
            return false;
        }
        // v6: solid magenta test frame right after the framebuffer exists —
        // proves the blit path end to end before any GS frame; the first real
        // frame overwrites it.
        ps2_switch_present::presentTestFrame();
        // rt71: saida audout real; ready=1 so se init+start OK
        // (rc nomeado em rt71audio no hang-diag/heartbeat).
        m_audioBackend.setAudioReady(g_rt71AudioOut.init());
#else
        // Real vsync (PS2X_VSYNC=0 goes back to the software 60 FPS limiter): the limiter was not aligned with the
        // monitor's refresh, so presents landed at a drifting phase and frames were shown for 1 or 3 refreshes.
        SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_WINDOW_ALWAYS_RUN | (ps2_host_display::vsyncEnabled() ? FLAG_VSYNC_HINT : 0u));
        InitWindow(HOST_WINDOW_WIDTH, HOST_WINDOW_HEIGHT, title);
        if (ps2_host_display::startMaximized)
            MaximizeWindow();
        if (ps2_host_display::startFullscreen)
            ToggleBorderlessWindowed();
        SetExitKey(KEY_NULL);
        InitAudioDevice();
        m_audioBackend.setAudioReady(IsAudioDeviceReady());
        GSSharedPresent::CaptureHostContext();
        ps2xHostVsyncSetWindow(GetWindowHandle()); // the vblank lock follows the window's monitor (Kernel/host_vsync.cpp)
        GSPcsx2Backend::AttachHostWindow(GetWindowHandle()); // PCSX2's GS: its child window over the game area
#endif
        const bool coreReady = syncCoreSubsystems();
        GSSharedPresent::RestoreHostContext();
        if (!coreReady)
        {
            std::cerr << "Failed to bind runtime core subsystems" << std::endl;
            return false;
        }
#if !defined(PLATFORM_SWITCH)
        SetTargetFPS(ps2_host_display::vsyncEnabled() ? 0 : 60);
#endif
        if (m_debugUiInitCallback)
        {
            m_debugUiInitCallback(*this, m_debugUiUserData);
            m_debugUiInitialized = true;
        }

        return true;
    }
    catch (const std::exception &e)
    {
        std::cerr << "Failed to initialize PS2 runtime: " << e.what() << std::endl;
    }
    catch (...)
    {
        std::cerr << "Failed to initialize PS2 runtime: unknown exception" << std::endl;
    }

    return false;
}

bool PS2Runtime::loadELF(const std::string &elfPath)
{
    configureIoPathsFromElf(elfPath);

    std::ifstream file(elfPath, std::ios::binary);
    if (!file)
    {
        std::cerr << "Failed to open ELF file: " << elfPath << std::endl;
        return false;
    }

    file.seekg(0, std::ios::end);
    const std::streamoff fileSize = file.tellg();
    if (fileSize < static_cast<std::streamoff>(sizeof(ElfHeader)))
    {
        std::cerr << "ELF file is too small: " << elfPath << std::endl;
        return false;
    }
    file.seekg(0, std::ios::beg);

    ElfHeader header{};
    if (!file.read(reinterpret_cast<char *>(&header), sizeof(header)))
    {
        std::cerr << "Failed to read ELF header from: " << elfPath << std::endl;
        return false;
    }

    if (header.magic != ELF_MAGIC)
    {
        std::cerr << "Invalid ELF magic number" << std::endl;
        return false;
    }

    if (header.elf_class != 1u || header.endianness != 1u)
    {
        std::cerr << "Unsupported ELF format (expected 32-bit little-endian)." << std::endl;
        return false;
    }

    if (header.machine != EM_MIPS || header.type != ET_EXEC)
    {
        std::cerr << "Not a MIPS executable ELF file" << std::endl;
        return false;
    }

    if (header.phnum != 0u && header.phentsize < sizeof(ProgramHeader))
    {
        std::cerr << "Unsupported ELF program-header entry size: " << header.phentsize << std::endl;
        return false;
    }

    const uint64_t programHeaderTableEnd =
        static_cast<uint64_t>(header.phoff) +
        static_cast<uint64_t>(header.phnum) * static_cast<uint64_t>(header.phentsize);
    if (programHeaderTableEnd > static_cast<uint64_t>(fileSize))
    {
        std::cerr << "ELF program-header table is out of range." << std::endl;
        return false;
    }

    m_cpuContext.pc = header.entry;
    m_debugPc.store(m_cpuContext.pc, std::memory_order_relaxed);

    uint32_t maxLoadedRdramEnd = kGuestHeapDefaultBase;
    uint32_t moduleBase = std::numeric_limits<uint32_t>::max();
    uint32_t moduleEnd = 0u;
    bool loadedAnySegment = false;

    for (uint16_t i = 0; i < header.phnum; i++)
    {
        const uint64_t phOffset =
            static_cast<uint64_t>(header.phoff) +
            static_cast<uint64_t>(i) * static_cast<uint64_t>(header.phentsize);
        if (phOffset + sizeof(ProgramHeader) > static_cast<uint64_t>(fileSize))
        {
            std::cerr << "ELF program header " << i << " is out of range." << std::endl;
            return false;
        }

        ProgramHeader ph{};
        file.seekg(static_cast<std::streamoff>(phOffset), std::ios::beg);
        if (!file.read(reinterpret_cast<char *>(&ph), sizeof(ph)))
        {
            std::cerr << "Failed to read ELF program header " << i << std::endl;
            return false;
        }

        if (ph.type != PT_LOAD || ph.memsz == 0u)
        {
            continue;
        }

        if (ph.filesz > ph.memsz)
        {
            std::cerr << "ELF segment " << i << " has filesz > memsz." << std::endl;
            return false;
        }

        const uint64_t segmentFileEnd = static_cast<uint64_t>(ph.offset) + static_cast<uint64_t>(ph.filesz);
        if (segmentFileEnd > static_cast<uint64_t>(fileSize))
        {
            std::cerr << "ELF segment " << i << " exceeds file bounds." << std::endl;
            return false;
        }

        const bool scratch =
            ph.vaddr >= PS2_SCRATCHPAD_BASE &&
            ph.vaddr < (PS2_SCRATCHPAD_BASE + PS2_SCRATCHPAD_SIZE);

        uint32_t physAddr = 0u;
        try
        {
            physAddr = m_memory.translateAddress(ph.vaddr);
        }
        catch (const std::exception &e)
        {
            std::cerr << "Failed to translate ELF segment " << i
                      << " virtual address 0x" << std::hex << ph.vaddr
                      << std::dec << ": " << e.what() << std::endl;
            return false;
        }
        const uint64_t regionSize = scratch ? static_cast<uint64_t>(PS2_SCRATCHPAD_SIZE)
                                            : static_cast<uint64_t>(PS2_RAM_SIZE);
        const uint64_t segmentMemEnd = static_cast<uint64_t>(physAddr) + static_cast<uint64_t>(ph.memsz);
        if (segmentMemEnd > regionSize)
        {
            std::cerr << "ELF segment " << i << " exceeds "
                      << (scratch ? "scratchpad" : "RDRAM")
                      << " bounds (vaddr=0x" << std::hex << ph.vaddr
                      << " memsz=0x" << ph.memsz << std::dec << ")." << std::endl;
            return false;
        }

        uint8_t *destBase = scratch ? m_memory.getScratchpad() : m_memory.getRDRAM();
        if (!destBase)
        {
            std::cerr << "ELF segment " << i << " has no destination memory backing." << std::endl;
            return false;
        }

        uint8_t *dest = destBase + physAddr;
        if (ph.filesz > 0u)
        {
            file.seekg(static_cast<std::streamoff>(ph.offset), std::ios::beg);
            if (!file.read(reinterpret_cast<char *>(dest), ph.filesz))
            {
                std::cerr << "Failed to read ELF segment " << i << " payload." << std::endl;
                return false;
            }
        }

        if (ph.memsz > ph.filesz)
        {
            std::memset(dest + ph.filesz, 0, ph.memsz - ph.filesz);
        }

        RUNTIME_LOG("Loading segment: 0x" << std::hex << ph.vaddr
                                          << " - 0x" << (static_cast<uint64_t>(ph.vaddr) + static_cast<uint64_t>(ph.memsz))
                                          << " (filesz: 0x" << ph.filesz
                                          << ", memsz: 0x" << ph.memsz << ")"
                                          << std::dec << std::endl);

        if (!scratch)
        {
            maxLoadedRdramEnd = std::max(maxLoadedRdramEnd, static_cast<uint32_t>(segmentMemEnd));
        }

        if (ph.flags & 0x1u) // PF_X
        {
            const uint64_t execEnd = static_cast<uint64_t>(ph.vaddr) + static_cast<uint64_t>(ph.filesz);
            if (execEnd <= std::numeric_limits<uint32_t>::max())
            {
                m_memory.registerCodeRegion(ph.vaddr, static_cast<uint32_t>(execEnd));
            }
        }

        loadedAnySegment = true;
        moduleBase = std::min(moduleBase, ph.vaddr);
        const uint64_t segmentVirtualEnd = static_cast<uint64_t>(ph.vaddr) + static_cast<uint64_t>(ph.memsz);
        const uint32_t clampedVirtualEnd =
            (segmentVirtualEnd > std::numeric_limits<uint32_t>::max())
                ? std::numeric_limits<uint32_t>::max()
                : static_cast<uint32_t>(segmentVirtualEnd);
        moduleEnd = std::max(moduleEnd, clampedVirtualEnd);
    }

    if (!loadedAnySegment)
    {
        std::cerr << "ELF contains no loadable PT_LOAD segments." << std::endl;
        return false;
    }

    if (maxLoadedRdramEnd > PS2_RAM_SIZE)
    {
        maxLoadedRdramEnd = PS2_RAM_SIZE;
    }

    const uint32_t paddedEnd = (maxLoadedRdramEnd > (PS2_RAM_SIZE - kGuestHeapSafetyPad))
                                   ? PS2_RAM_SIZE
                                   : (maxLoadedRdramEnd + kGuestHeapSafetyPad);
    const uint32_t suggestedHeapBase = alignGuestHeapValue(paddedEnd, kGuestHeapDefaultAlignment);
    {
        std::lock_guard<std::mutex> lock(m_guestHeapMutex);
        if (!m_guestHeapConfigured)
        {
            const uint32_t hardLimit = std::min(kGuestHeapHardLimit, PS2_RAM_SIZE);
            m_guestHeapSuggestedBase = std::min(suggestedHeapBase, hardLimit);
            m_guestHeapBase = m_guestHeapSuggestedBase;
            m_guestHeapEnd = m_guestHeapSuggestedBase;
            m_guestHeapLimit = hardLimit;
        }
    }
    {
        std::lock_guard<std::mutex> lock(m_asyncCallbackStackMutex);
        m_asyncCallbackStackFloor = ps2x::kernel_memory::kCallbackStackFloor;
        m_asyncCallbackStackTop = ps2x::kernel_memory::kCallbackStackTop;
    }

    LoadedModule module;
    module.name = elfPath.substr(elfPath.find_last_of("/\\") + 1);
    module.baseAddress = (moduleBase == std::numeric_limits<uint32_t>::max()) ? 0x00100000u : moduleBase;
    module.size = (moduleEnd > module.baseAddress) ? static_cast<size_t>(moduleEnd - module.baseAddress) : 0u;
    module.active = true;

    m_loadedModules.push_back(module);

    uint32_t elfCrc32 = 0u;
    const bool elfCrc32Valid = computeFileCrc32(elfPath, elfCrc32);
    if (!elfCrc32Valid)
    {
        std::cerr << "[ps2xIOP] failed to compute ELF CRC32 for '" << elfPath << "'" << std::endl;
    }
    ps2x::iop::GameIdentity identity;
    identity.elfName = module.name;
    identity.entryPoint = m_cpuContext.pc;
    identity.crc32 = elfCrc32;
    std::string romError;
    if (!m_romDevice.configure(identity, &romError))
    {
        std::cerr << "[ROM0] failed to configure profile: " << romError << std::endl;
        return false;
    }

    m_iopSubsystem->reset();

    ps2_game_overrides::applyMatching(*this,
                                      elfPath,
                                      m_cpuContext.pc,
                                      elfCrc32,
                                      elfCrc32Valid);

    RUNTIME_LOG("ELF file loaded successfully. Entry point: 0x" << std::hex << m_cpuContext.pc << std::dec);
    return true;
}

const PS2Runtime::IoPaths &PS2Runtime::getIoPaths()
{
    return runtimeIoPaths();
}

void PS2Runtime::setIoPaths(const IoPaths &paths)
{
    IoPaths normalized = paths;
    normalized.elfPath = normalizeAbsolutePath(normalized.elfPath);
    normalized.elfDirectory = normalizeAbsolutePath(normalized.elfDirectory);
    normalized.hostRoot = normalizeAbsolutePath(normalized.hostRoot);
    normalized.cdRoot = normalizeAbsolutePath(normalized.cdRoot);
    normalized.mcRoot = normalizeAbsolutePath(normalized.mcRoot);
    normalized.cdImage = normalizeAbsolutePath(normalized.cdImage);

    if (normalized.elfDirectory.empty() && !normalized.elfPath.empty())
    {
        normalized.elfDirectory = normalized.elfPath.parent_path();
    }

    if (normalized.hostRoot.empty())
    {
        normalized.hostRoot = normalized.elfDirectory;
    }
    if (normalized.cdRoot.empty())
    {
        normalized.cdRoot = normalized.elfDirectory;
    }
    if (normalized.mcRoot.empty())
    {
        normalized.mcRoot = normalized.elfDirectory / "mc0";
    }

    runtimeIoPaths() = normalized;
}

void PS2Runtime::configureIoPathsFromElf(const std::string &elfPath)
{
    IoPaths paths = runtimeIoPaths();
    paths.elfPath = normalizeAbsolutePath(std::filesystem::path(elfPath));
    if (!paths.elfPath.empty())
    {
        paths.elfDirectory = paths.elfPath.parent_path();
    }

    if (!paths.elfDirectory.empty())
    {
        paths.hostRoot = paths.elfDirectory;
        paths.cdRoot = paths.elfDirectory;
        paths.mcRoot = paths.elfDirectory / "mc0";
    }

    setIoPaths(paths);
}

namespace
{
    bool generatedFunctionTableSlot(uint32_t address, uint32_t &slot)
    {
        if ((address & 3u) != 0u || g_ps2RecompiledFunctionTableSlotCount == 0u)
        {
            return false;
        }

        if (address < g_ps2RecompiledFunctionTableBase || address >= g_ps2RecompiledFunctionTableEnd)
        {
            return false;
        }

        const uint32_t offset = address - g_ps2RecompiledFunctionTableBase;
        slot = offset >> 2;
        return slot < g_ps2RecompiledFunctionTableSlotCount;
    }
}

bool PS2Runtime::replaceFunction(uint32_t address, RecompiledFunction func)
{
    uint32_t slot = 0u;
    if (!generatedFunctionTableSlot(address, slot))
    {
        std::cerr << "[function-table] cannot replace guest PC 0x" << std::hex << address
                  << ": outside generated dense table [0x" << g_ps2RecompiledFunctionTableBase
                  << ", 0x" << g_ps2RecompiledFunctionTableEnd << ")"
                  << std::dec << std::endl;
        return false;
    }

    g_ps2RecompiledFunctionTable[slot] = func;
    return true;
}

bool PS2Runtime::registerFunction(uint32_t address, RecompiledFunction func)
{
    return replaceFunction(address, func);
}

bool PS2Runtime::hasFunction(uint32_t address) const
{
    uint32_t slot = 0u;
    return generatedFunctionTableSlot(address, slot) && g_ps2RecompiledFunctionTable[slot] != nullptr;
}

const char *describeGuestBranchKind(PS2Runtime::GuestBranchKind kind)
{
    switch (kind)
    {
    case PS2Runtime::GuestBranchKind::DirectJump:
        return "DirectJump";
    case PS2Runtime::GuestBranchKind::DirectCall:
        return "DirectCall";
    case PS2Runtime::GuestBranchKind::IndirectJump:
        return "IndirectJump";
    case PS2Runtime::GuestBranchKind::IndirectCall:
        return "IndirectCall";
    case PS2Runtime::GuestBranchKind::Return:
        return "Return";
    default:
        return "Unknown";
    }
}

void ps2xTraceSchedulerDispatch(R5900Context *ctx)
{
    pushBranchEvent(3u, 0u, ctx->pc, ctx, 0u);
}

PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t address)
{
    pushDispatchPc(address);

    uint32_t slot = 0u;
    if (generatedFunctionTableSlot(address, slot))
    {
        RecompiledFunction fn = g_ps2RecompiledFunctionTable[slot];
        if (fn != nullptr)
        {
            return fn;
        }
    }

    std::cerr << "Error: No exact recompiled function for guest PC 0x" << std::hex << address
              << " tableBase=0x" << g_ps2RecompiledFunctionTableBase
              << " tableEnd=0x" << g_ps2RecompiledFunctionTableEnd
              << " codeRegion=" << (m_memory.isCodeAddress(address) ? "yes" : "no")
              << " trace=" << formatDispatchHistory()
              << std::dec << std::endl;

    static RecompiledFunction missingFunction = [](uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t badPc = ctx->pc;
        runtime->reportMissingFunction(rdram,
                                       ctx,
                                       badPc,
                                       0u,
                                       PS2Runtime::GuestBranchKind::IndirectJump,
                                       "dispatch");
    };

    return missingFunction;
}

void PS2Runtime::setMissingFunctionPolicy(MissingFunctionPolicy policy)
{
    m_missingFunctionPolicy.store(static_cast<uint32_t>(policy), std::memory_order_release);
}

PS2Runtime::MissingFunctionPolicy PS2Runtime::missingFunctionPolicy() const
{
    return static_cast<MissingFunctionPolicy>(m_missingFunctionPolicy.load(std::memory_order_acquire));
}

void PS2Runtime::resetMissingFunctionReportOnce()
{
    m_missingFunctionReported.store(false, std::memory_order_release);
}

void PS2Runtime::reportMissingFunction(uint8_t *rdram,
                                       R5900Context *ctx,
                                       uint32_t targetPc,
                                       uint32_t sourcePc,
                                       GuestBranchKind kind,
                                       const char *debugName)
{
    const MissingFunctionPolicy policy = missingFunctionPolicy();
    const bool firstReport = !m_missingFunctionReported.exchange(true, std::memory_order_acq_rel);

    const uint32_t pc = ctx->pc;
    const uint32_t ra = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[31], 0));
    const uint32_t sp = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[29], 0));
    const uint32_t gp = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[28], 0));
    const uint32_t a0 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[4], 0));
    const uint32_t a1 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[5], 0));
    const uint32_t a2 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[6], 0));
    const uint32_t a3 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[7], 0));
    const uint32_t s0 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[16], 0));
    const uint32_t s1 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[17], 0));
    const uint32_t v0 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[2], 0));
    const uint32_t v1 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[3], 0));

    auto readGuestU32At = [rdram](uint32_t addr, uint32_t &out) -> bool
    {
        // TODO this !rdram exist only because of test fix those test later
        if (!rdram || addr > PS2_RAM_SIZE - sizeof(uint32_t))
        {
            out = 0u;
            return false;
        }

        std::memcpy(&out, rdram + addr, sizeof(uint32_t));
        return true;
    };

    auto readGuestU32Offset = [&readGuestU32At](uint32_t base, uint32_t offset, uint32_t &out) -> bool
    {
        if (base > PS2_RAM_SIZE - sizeof(uint32_t) || offset > PS2_RAM_SIZE - sizeof(uint32_t) - base)
        {
            out = 0u;
            return false;
        }

        return readGuestU32At(base + offset, out);
    };

    uint32_t a0Word0 = 0u;
    uint32_t a0Word4 = 0u;
    uint32_t a0Word8 = 0u;
    uint32_t a0WordC = 0u;
    const bool a0Readable =
        readGuestU32Offset(a0, 0x00u, a0Word0) &&
        readGuestU32Offset(a0, 0x04u, a0Word4) &&
        readGuestU32Offset(a0, 0x08u, a0Word8) &&
        readGuestU32Offset(a0, 0x0cu, a0WordC);

    uint32_t s0Word0 = 0u;
    uint32_t s0Word4 = 0u;
    uint32_t s0Word8 = 0u;
    uint32_t s0WordC = 0u;
    const bool s0Readable =
        readGuestU32Offset(s0, 0x00u, s0Word0) &&
        readGuestU32Offset(s0, 0x04u, s0Word4) &&
        readGuestU32Offset(s0, 0x08u, s0Word8) &&
        readGuestU32Offset(s0, 0x0cu, s0WordC);

    uint32_t recordWord0 = 0u;
    uint32_t recordWord4 = 0u;
    uint32_t recordWord8 = 0u;
    uint32_t recordWordC = 0u;
    const bool recordReadable =
        s0Readable && s0Word4 != 0u &&
        readGuestU32Offset(s0Word4, 0x00u, recordWord0) &&
        readGuestU32Offset(s0Word4, 0x04u, recordWord4) &&
        readGuestU32Offset(s0Word4, 0x08u, recordWord8) &&
        readGuestU32Offset(s0Word4, 0x0cu, recordWordC);

    uint32_t vtableSlot0 = 0u;
    uint32_t vtableSlot4 = 0u;
    uint32_t vtableSlot8 = 0u;
    uint32_t vtableSlotC = 0u;
    const bool vtableReadable =
        a0Readable && a0Word0 != 0u &&
        readGuestU32Offset(a0Word0, 0x00u, vtableSlot0) &&
        readGuestU32Offset(a0Word0, 0x04u, vtableSlot4) &&
        readGuestU32Offset(a0Word0, 0x08u, vtableSlot8) &&
        readGuestU32Offset(a0Word0, 0x0cu, vtableSlotC);

    if (firstReport)
    {
        std::ostringstream oss;
        oss << "[guest-branch:missing-target] kind=" << describeGuestBranchKind(kind)
            << " op=" << (debugName ? debugName : "<unknown>")
            << " source=0x" << std::hex << sourcePc
            << " target=0x" << targetPc
            << " pc=0x" << pc
            << " ra=0x" << ra
            << " sp=0x" << sp
            << " gp=0x" << gp
            << " a0=0x" << a0
            << " a1=0x" << a1
            << " a2=0x" << a2
            << " a3=0x" << a3
            << " s0=0x" << s0
            << " s1=0x" << s1
            << " v0=0x" << v0
            << " v1=0x" << v1
            << " a0Readable=" << (a0Readable ? "yes" : "no")
            << " a0[0]=0x" << a0Word0
            << " a0[4]=0x" << a0Word4
            << " a0[8]=0x" << a0Word8
            << " a0[c]=0x" << a0WordC
            << " s0Readable=" << (s0Readable ? "yes" : "no")
            << " s0[0]=0x" << s0Word0
            << " s0[4]=0x" << s0Word4
            << " s0[8]=0x" << s0Word8
            << " s0[c]=0x" << s0WordC
            << " recordReadable=" << (recordReadable ? "yes" : "no")
            << " record[0]=0x" << recordWord0
            << " record[4]=0x" << recordWord4
            << " record[8]=0x" << recordWord8
            << " record[c]=0x" << recordWordC
            << " vtableReadable=" << (vtableReadable ? "yes" : "no")
            << " vtbl[0]=0x" << vtableSlot0
            << " vtbl[4]=0x" << vtableSlot4
            << " vtbl[8]=0x" << vtableSlot8
            << " vtbl[c]=0x" << vtableSlotC
            << " codeRegion=" << (m_memory.isCodeAddress(targetPc) ? "yes" : "no")
            << " policy=" << static_cast<uint32_t>(policy)
            << " trace=" << formatDispatchHistory()
            << std::dec;

        static std::mutex s_missingFunctionLogMutex;
        {
            std::lock_guard<std::mutex> lock(s_missingFunctionLogMutex);
            std::cerr << oss.str() << std::endl;
        }
#if defined(PLATFORM_SWITCH)
        // v7: std::cerr is invisible on Switch; mirror the missing-function
        // report into urban.log (it is the only trace when the game calls a
        // function the ELF does not have).
        urban::log::write(urban::log::Category::Ee, urban::log::Level::Error, oss.str());
#endif
        dumpBranchTrace();
        if (const char *dumpPath = std::getenv("PS2X_DUMP_RAM_ON_MISSING"); dumpPath && *dumpPath && rdram)
        {
            if (FILE *file = std::fopen(dumpPath, "wb"))
            {
                std::fwrite(rdram, 1, PS2_RAM_SIZE, file);
                std::fclose(file);
            }
        }
    }

    if (firstReport && policy == MissingFunctionPolicy::BreakOnce)
    {
#if defined(_MSC_VER)
        __debugbreak();
#endif // TODO others breakpoints
    }

    if (ctx)
    {
        ctx->pc = targetPc;
    }

    if (policy == MissingFunctionPolicy::Stop)
    {
        requestStop();
    }
}

bool PS2Runtime::dispatchGuestBranch(uint8_t *rdram,
                                     R5900Context *ctx,
                                     uint32_t targetPc,
                                     uint32_t sourcePc,
                                     uint32_t fallthroughPc,
                                     GuestBranchKind kind,
                                     const char *debugName)
{
    ctx->pc = targetPc;
    const bool isCall = (kind == GuestBranchKind::DirectCall || kind == GuestBranchKind::IndirectCall);

    // v14 M0: movie-library census (observation only — no behaviour change).
    // The film library lives at 0x31B000-0x322FFF, plus two IPU helpers at
    // 0x144xxx; roles were read off the generated code (PROGRESS.md §8.72):
    // 0x320000 polls IPU_DATA/IPU_CTRL in a loop (wait-for-stream), 0x32204C
    // issues CSC 0x700003FF (convert frame to RGBA), 0x31B4A8 resets the IPU
    // (CTRL bit 30 + BCLR), 0x31B278 sets up toIPU DMA + an IPU command
    // (feed-stream), 0x144DD0 issues FDEC 0x40000020 and reads IPU_BP,
    // 0x144B98 writes IPU_CMD/IPU_CTRL. The picture-decode loop itself is
    // seen in the IPU command counts (IDEC = one picture, BDEC = one MB).
    if (isCall)
    {
        static const uint32_t kMoviePcs[6] = {0x00320000u, 0x0032204Cu, 0x0031B4A8u,
                                              0x0031B278u, 0x00144DD0u, 0x00144B98u};
        for (int i = 0; i < 6; i++)
            if (targetPc == kMoviePcs[i])
            {
                g_movieCalls[i].fetch_add(1u, std::memory_order_relaxed);
                break;
            }
    }

    // Every inter-function transfer is also a deterministic EE safe point.
    // Backward edges inside generated functions use eeCheckpointDue(), while
    // this charge bounds straight-line call chains that have no local loop.
    if (m_eeScheduler && m_eeScheduler->checkpointDue(EeScheduler::kGuestDispatchCycles))
    {
        return false;
    }

    if (!isCall)
    {
        pushBranchEvent(2u, sourcePc, targetPc, ctx, 0u);
        ++g_guestJumpSerial;
        if (!hasFunction(targetPc))
        {
            reportMissingFunction(rdram, ctx, targetPc, sourcePc, kind, debugName);
        }

        ctx->pc = targetPc;
        return false;
    }

    static int s_singleLookup = -1; // plain global, not a guarded static (checked on every call)
    if (s_singleLookup < 0)
    {
        const char *setting = std::getenv("PS2X_EE_SINGLE_LOOKUP");
        s_singleLookup = (!setting || std::string_view(setting) != "0") ? 1 : 0;
    }
    const bool singleLookup = s_singleLookup != 0;
    RecompiledFunction targetFn = nullptr;
    if (singleLookup)
    {
        uint32_t slot = 0u;
        if (generatedFunctionTableSlot(targetPc, slot))
            targetFn = g_ps2RecompiledFunctionTable[slot];
    }
    else if (hasFunction(targetPc))
        targetFn = lookupFunction(targetPc);
    if (!targetFn)
    {
        reportMissingFunction(rdram, ctx, targetPc, sourcePc, kind, debugName);

        const MissingFunctionPolicy policy = missingFunctionPolicy();

        if (policy == MissingFunctionPolicy::SkipCallDebug && isCall)
        {
            ctx->pc = fallthroughPc;
            return true;
        }

        if (policy == MissingFunctionPolicy::ContinueToTarget)
        {
            ctx->pc = targetPc;
            // if you need the app to keep open to open debug pannel change this to false
            return false;
        }

        return false;
    }

    if (singleLookup)
        pushDispatchPc(targetPc);
    const uint32_t entryPc = ctx->pc;
    const uint64_t jumpSerial = g_guestJumpSerial;
    pushBranchEvent(0u, sourcePc, targetPc, ctx, fallthroughPc);
    targetFn(rdram, ctx, this);
    pushBranchEvent(1u, targetPc, ctx->pc, ctx, fallthroughPc);

    if (m_eeScheduler->transferPending() || m_eeScheduler->unwinding() || isStopRequested() || ctx->pc == 0u)
    {
        return false;
    }

    if (ctx->pc == entryPc && jumpSerial == g_guestJumpSerial)
    {
        ctx->pc = fallthroughPc;
    }

    return ctx->pc == fallthroughPc;
}

void PS2Runtime::SignalException(R5900Context *ctx, PS2Exception exception)
{
    if (exception == EXCEPTION_INTEGER_OVERFLOW)
    {
        HandleIntegerOverflow(ctx);
        return;
    }

    raiseCop0Exception(ctx, static_cast<uint32_t>(exception),
                       exception == EXCEPTION_TLB_REFILL);
}

void ps2xVuResetStateForExecute(VU1Interpreter &vu); // vu/ps2_vu1_core.cpp
void ps2xVu0LoadRegisters(VU1Interpreter &vu, const __m128 *vf, __m128 acc);
void ps2xVu0ExecuteLean(VU1Interpreter &vu, uint8_t *vuCode, uint32_t codeSize, uint8_t *vuData, uint32_t dataSize, GS &gs,
                        PS2Memory *memory, uint32_t startPC, uint32_t itop, uint32_t maxCycles);

void PS2Runtime::executeVU0Microprogram(uint8_t *rdram, R5900Context *ctx, uint32_t address)
{
    (void)rdram;

    // v18.9 (EE 92% do core1 no log v18.8.1 urban__30; fatia do VU0
    // inline na thread EE nunca medida no Switch): contadores
    // agregados chamadas+ns OPT-IN pelo arquivo ee_vu0_prof (ou env
    // PS2X_EE_VU0_PROF=1 no host), desligado por padrao — sem o
    // arquivo, custo = 1 leitura de bool estatico por chamada e
    // semantica identica. Ligado: 2 steady_clock por chamada
    // (~4500/quadro: infla a fatia medida, ler como teto) e 1 linha
    // [ee-vu0] a cada ~2 s de parede (win_ms/calls/vu0_ms/pct da
    // janela/ns por chamada/max). So a thread EE chega aqui
    // (VCALLMS/VCALLMSR), sem atomicos. O guard cobre tambem o
    // retorno cedo de endereco invalido (conta como chamada).
    struct Vu0Prof
    {
        bool read = false;
        bool enabled = false;
        uint64_t calls = 0, totalNs = 0;
        uint64_t winStartNs = 0, winCalls = 0, winNs = 0, winMaxNs = 0;
    };
    static Vu0Prof prof;
    if (!prof.read)
    {
        prof.read = true;
        const char *env = std::getenv("PS2X_EE_VU0_PROF");
        prof.enabled = (env && *env && *env != '0');
        if (!prof.enabled)
        {
            std::FILE *flag = std::fopen("sdmc:/switch/urban-reign/ee_vu0_prof", "rb");
            if (flag)
            {
                std::fclose(flag);
                prof.enabled = true;
            }
        }
        if (prof.enabled)
        {
            prof.winStartNs = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                    .count());
#if defined(PLATFORM_SWITCH)
            urban::log::write(urban::log::Category::Ee, urban::log::Level::Info,
                              "[ee-vu0] prof ON (ee_vu0_prof; linha a cada ~2s; 2 relogios/chamada infla a fatia)");
#else
            std::fprintf(stderr, "[ee-vu0] prof ON (PS2X_EE_VU0_PROF; linha a cada ~2s)\n");
#endif
        }
    }
    struct Vu0ProfGuard
    {
        Vu0Prof *p;
        uint64_t startNs;
        ~Vu0ProfGuard()
        {
            if (!p)
                return;
            const uint64_t endNs = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                    .count());
            const uint64_t ns = endNs >= startNs ? endNs - startNs : 0;
            ++p->calls;
            p->totalNs += ns;
            ++p->winCalls;
            p->winNs += ns;
            if (ns > p->winMaxNs)
                p->winMaxNs = ns;
            const uint64_t winNs = endNs >= p->winStartNs ? endNs - p->winStartNs : 0;
            if (winNs < 2000000000ull)
                return;
            char line[256];
            std::snprintf(line, sizeof line,
                          "[ee-vu0] win_ms=%llu calls=%llu vu0_ms=%llu vu0_pct=%llu ns_per_call=%llu max_us=%llu "
                          "total_calls=%llu total_ms=%llu",
                          (unsigned long long)(winNs / 1000000ull), (unsigned long long)p->winCalls,
                          (unsigned long long)(p->winNs / 1000000ull),
                          (unsigned long long)(winNs ? p->winNs * 100ull / winNs : 0),
                          (unsigned long long)(p->winCalls ? p->winNs / p->winCalls : 0),
                          (unsigned long long)(p->winMaxNs / 1000ull), (unsigned long long)p->calls,
                          (unsigned long long)(p->totalNs / 1000000ull));
#if defined(PLATFORM_SWITCH)
            urban::log::write(urban::log::Category::Ee, urban::log::Level::Info, line);
#else
            std::fprintf(stderr, "%s\n", line);
#endif
            p->winStartNs = endNs;
            p->winCalls = 0;
            p->winNs = 0;
            p->winMaxNs = 0;
        }
    };
    Vu0ProfGuard profGuard{
        prof.enabled ? &prof : nullptr,
        prof.enabled ? static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                 std::chrono::steady_clock::now().time_since_epoch())
                                                 .count())
                     : 0};

    uint8_t *const vu0Code = m_memory.getVU0Code();
    uint8_t *const vu0Data = m_memory.getVU0Data();
    const uint32_t startPC = address & ~0x7u;

    if (!vu0Code || !vu0Data || startPC + 8u > PS2_VU0_CODE_SIZE)
    {
        seedVu0IdleSuccess(ctx);
        return;
    }

    // Settings, read on the first call. Plain statics (only the EE thread gets here): a function-local static const
    // costs a thread-safe initialization check on each of the ~4500 calls per frame.
    // PS2X_VU0_LOG=<n>: for the first n calls of each microprogram address, log its first code words and
    // VF1-VF8 before/after (diagnosing VU0 micro mode, e.g. Urban Reign's skinning).
    // PS2X_VU0_LEAN=0: the previous per-call preparation (see below).
    // PS2X_VU0_BACKING=0: run with the 4 KB sizes (see below).
    static bool settingsRead = false;
    static uint32_t vu0LogLimit = 0u;
    static bool leanCall = true;
    static uint32_t vu0RunSize = 0x4000u;
    if (!settingsRead)
    {
        const char *log = std::getenv("PS2X_VU0_LOG");
        vu0LogLimit = log ? static_cast<uint32_t>(std::strtoul(log, nullptr, 10)) : 0u;
        const char *lean = std::getenv("PS2X_VU0_LEAN");
        leanCall = !(lean && *lean == '0');
        const char *backing = std::getenv("PS2X_VU0_BACKING");
        vu0RunSize = (backing && *backing == '0') ? PS2_VU0_CODE_SIZE : 0x4000u;
        settingsRead = true;
    }
    bool logThis = false;
    if (vu0LogLimit != 0u)
    {
        static std::unordered_map<uint32_t, uint32_t> vu0LogCounts;
        uint32_t &count = vu0LogCounts[startPC];
        logThis = count++ < vu0LogLimit;
    }
    auto dumpVf = [&](const char *when)
    {
        std::fprintf(stderr, "[vu0] %s pc=0x%03x", when, startPC);
        for (int r = 1; r <= 8; ++r)
        {
            alignas(16) float f[4];
            _mm_store_ps(f, ctx->vu0_vf[r]);
            std::fprintf(stderr, " vf%d=(%g,%g,%g,%g)", r, f[0], f[1], f[2], f[3]);
        }
        std::fprintf(stderr, "\n");
    };
    if (logThis)
    {
        uint32_t words[4];
        std::memcpy(words, vu0Code + startPC, sizeof(words));
        std::fprintf(stderr, "[vu0] call pc=0x%03x from=0x%x code=%08x %08x %08x %08x\n", startPC, ctx->pc,
                     words[0], words[1], words[2], words[3]);
        dumpVf("in ");
    }

    // PS2X_VU0_LEAN=0: the previous per-call preparation. Lean (default): no clearing of the whole VU0 state, only the
    // VF/ACC registers the EE changed are reloaded and renormalized, and the interpreter's scheduler arrays are cleared
    // only when the interpreter used them. Urban Reign makes thousands of VCALLMS per frame to a ~174-pair program, so
    // this preparation cost more than the program itself (docs/PROGRESS.md §62).
    if (leanCall)
    {
        ps2xVu0LoadRegisters(m_vu0, ctx->vu0_vf, ctx->vu0_acc);
        VU1State &state = m_vu0.state();
        for (uint32_t i = 1; i < 16u; ++i)
            state.vi[i] = static_cast<int16_t>(ctx->vi[i]);
        state.vi[0] = 0;
        state.q = ctx->vu0_q;
        state.p = ctx->vu0_p;
        state.i = ctx->vu0_i;
        state.r = 0x3F800000u | (static_cast<uint32_t>(_mm_cvtsi128_si32(_mm_castps_si128(ctx->vu0_r))) & 0x007FFFFFu);
        state.mac = ctx->vu0_mac_flags;
        state.clip = ctx->vu0_clip_flags;
        state.status = ctx->vu0_status;
        state.cycles = 0u;
        state.dBitEnabled = (ctx->vu0_fbrst & (1u << 2)) != 0u;
        state.tBitEnabled = (ctx->vu0_fbrst & (1u << 3)) != 0u;
    }
    else
    {
        ps2xVuResetStateForExecute(m_vu0); // execute() below resets the scheduler; reset() did that a second time
        copyVu0ContextToState(ctx, m_vu0.state());
    }
    // The VU0 memories are backed by 16 KB (ps2_memory.cpp): run with the VU1 sizes so the ahead-of-time compiled
    // VU0 image (generated/vu1, found by hash) can be used. PS2X_VU0_BACKING=0 runs with the 4 KB sizes (interpreter).
    if (leanCall)
        ps2xVu0ExecuteLean(m_vu0, vu0Code, vu0RunSize, vu0Data, vu0RunSize, m_gs, &m_memory, startPC, ctx->vu0_itop, 4096);
    else
        m_vu0.execute(vu0Code, vu0RunSize,
                      vu0Data, vu0RunSize,
                      m_gs, &m_memory,
                      startPC, 0u, ctx->vu0_itop, 4096);
    copyVu0StateToContext(m_vu0.state(), ctx);
    if (logThis)
        dumpVf("out");
}

void PS2Runtime::vu0StartMicroProgram(uint8_t *rdram, R5900Context *ctx, uint32_t address)
{
    // VCALLMS and VCALLMSR both route here.
    executeVU0Microprogram(rdram, ctx, address);
}

bool PS2Runtime::handleSyscall(uint8_t *rdram, R5900Context *ctx)
{
    return handleSyscall(rdram, ctx, 0);
}

bool PS2Runtime::handleSyscall(uint8_t *rdram, R5900Context *ctx, uint32_t encodedSyscallId)
{
    ps2xEeFlushDeferredCycles(); // kernel calls see the exact EE cycle (EeScheduler::checkpointDue)
    if (ctx->in_delay_slot)
    {
        throw std::runtime_error("Attempted to execute a syscall inside a branch delay slot! "
                                 "This breaks the atomic basic block model and is structurally unsupported by the emulator.");
    }

    const uint32_t syscallId = (encodedSyscallId != 0u)
                                   ? encodedSyscallId
                                   : getRegU32(ctx, 3); // $v1 / $3 is the EE kernel syscall number

    EeScheduler::DeferredTransferScope deferTransfers(*m_eeScheduler);
    if (!ps2_syscalls::dispatchNumericSyscall(syscallId, rdram, ctx, this))
    {
        ps2_syscalls::TODO(rdram, ctx, this, encodedSyscallId);
    }
    return !m_eeScheduler->transferPending();
}

void PS2Runtime::handleBreak(uint8_t *rdram, R5900Context *ctx)
{
    raiseCop0Exception(ctx, EXCEPTION_BREAKPOINT);
}

bool ps2xDmacCausesPending(); // ps2_memory.cpp (v18.10 contador atomico)

namespace
{
    // v18.10 pacote secundario EE (reversao ee_scratch_fast_off /
    // PS2X_EE_SCRATCH_FAST=0, lido 1x; padrao ON): (a) scratchpad
    // direto em Load32/Store32/Store128 sem passar por
    // read32/write32/write128 (translate+branch+try/catch por acesso;
    // semantica identica p/ endereco scratch alinhado e dentro dos
    // 16 KB — fora disso cai no caminho antigo, que lanca/sinaliza
    // igual; trace de escrita mantido); (b) drain DMAC sem mutex
    // quando a fila esta vazia (contador atomico em ps2_memory.cpp).
    // So' este TU + ps2_memory.cpp: nenhum header/PCH tocado.
    bool eeScratchFastEnabled()
    {
        static bool read = false;
        static bool enabled = true;
        if (!read)
        {
            read = true;
            const char *env = std::getenv("PS2X_EE_SCRATCH_FAST");
            enabled = !(env && *env == '0');
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
            if (std::FILE *flag = std::fopen("sdmc:/switch/urban-reign/ee_scratch_fast_off", "rb"))
            {
                std::fclose(flag);
                enabled = false;
            }
#endif
            std::fprintf(stderr, "[ee-scratch] fast %s (off: ee_scratch_fast_off)\n", enabled ? "ON (padrao)" : "OFF");
            std::fflush(stderr);
        }
        return enabled;
    }

    // Ponteiro host do scratchpad p/ vaddr direto (0x70000000..+16 KB
    // ou alias bit31, mesmo ps2IsScratchpadAddress do caminho antigo),
    // ou nullptr p/ cair no caminho antigo.
    uint8_t *eeScratchFastPtr(PS2Memory &memory, uint32_t vaddr, uint32_t size)
    {
        if (!eeScratchFastEnabled() || !ps2IsScratchpadAddress(vaddr))
            return nullptr;
        const uint32_t offset = ps2ScratchpadOffset(vaddr);
        uint8_t *scratch = memory.getScratchpad();
        if (!scratch || offset > PS2_SCRATCHPAD_SIZE - size)
            return nullptr;
        return scratch + offset;
    }
} // namespace

void PS2Runtime::drainCompletedDmacHandlers(uint8_t *rdram)
{
    // v18.10: fila vazia (caso comum a cada Store32 especial) nao
    // pega mutex nem faz swap de vector.
    if (eeScratchFastEnabled() && !ps2xDmacCausesPending())
        return;
    for (uint32_t cause : m_memory.consumeCompletedDmacCauses())
    {
        ps2_syscalls::dispatchDmacHandlersForCause(rdram, this, cause);
    }
}

void PS2Runtime::handleTrap(uint8_t *rdram, R5900Context *ctx)
{
    raiseCop0Exception(ctx, EXCEPTION_TRAP);
}

void PS2Runtime::handleTLBR(uint8_t *rdram, R5900Context *ctx)
{
    uint32_t vpn = 0;
    uint32_t pfn = 0;
    uint32_t mask = 0;
    bool valid = false;

    const uint32_t index = ctx->cop0_index & 0x3Fu;
    if (!m_memory.tlbRead(index, vpn, pfn, mask, valid))
    {
        raiseCop0Exception(ctx, EXCEPTION_RESERVED_INSTRUCTION);
        return;
    }

    // Preserve low ASID bits in EntryHi.
    ctx->cop0_entryhi = (ctx->cop0_entryhi & 0x00000FFFu) | (vpn & 0xFFFFF000u);
    ctx->cop0_entrylo0 = (ctx->cop0_entrylo0 & ~0x03FFFFC2u) |
                         ((pfn & 0x000FFFFFu) << 6) |
                         (valid ? 0x2u : 0u);
    ctx->cop0_pagemask = mask & 0x01FFE000u;
}

void PS2Runtime::handleTLBWI(uint8_t *rdram, R5900Context *ctx)
{
    const uint32_t index = ctx->cop0_index & 0x3Fu;
    const uint32_t vpn = ctx->cop0_entryhi & 0xFFFFF000u;
    const uint32_t pfn = (ctx->cop0_entrylo0 >> 6) & 0x000FFFFFu;
    const uint32_t mask = ctx->cop0_pagemask & 0x01FFE000u;
    const bool valid = (ctx->cop0_entrylo0 & 0x2u) != 0u;

    if (!m_memory.tlbWrite(index, vpn, pfn, mask, valid))
    {
        raiseCop0Exception(ctx, EXCEPTION_RESERVED_INSTRUCTION);
    }
}

void PS2Runtime::handleTLBWR(uint8_t *rdram, R5900Context *ctx)
{
    const uint32_t entryCount = static_cast<uint32_t>(m_memory.tlbEntryCount());
    if (entryCount == 0)
    {
        raiseCop0Exception(ctx, EXCEPTION_RESERVED_INSTRUCTION);
        return;
    }

    const uint32_t wired = std::min(ctx->cop0_wired, entryCount - 1);
    uint32_t random = ctx->cop0_random % entryCount;
    if (random < wired)
    {
        random = wired;
    }

    const uint32_t vpn = ctx->cop0_entryhi & 0xFFFFF000u;
    const uint32_t pfn = (ctx->cop0_entrylo0 >> 6) & 0x000FFFFFu;
    const uint32_t mask = ctx->cop0_pagemask & 0x01FFE000u;
    const bool valid = (ctx->cop0_entrylo0 & 0x2u) != 0u;

    if (!m_memory.tlbWrite(random, vpn, pfn, mask, valid))
    {
        raiseCop0Exception(ctx, EXCEPTION_RESERVED_INSTRUCTION);
        return;
    }

    // Keep COP0 bookkeeping in sync with the selected slot.
    ctx->cop0_index = (ctx->cop0_index & ~0x3Fu) | (random & 0x3Fu);
    ctx->cop0_random = (random <= wired) ? (entryCount - 1) : (random - 1);
}

void PS2Runtime::handleTLBP(uint8_t *rdram, R5900Context *ctx)
{
    const int32_t index = m_memory.tlbProbe(ctx->cop0_entryhi & 0xFFFFF000u);
    if (index >= 0)
    {
        ctx->cop0_index = (ctx->cop0_index & ~0x8000003Fu) |
                          (static_cast<uint32_t>(index) & 0x3Fu);
    }
    else
    {
        // MIPS sets probe failure bit (P) in Index[31].
        ctx->cop0_index |= 0x80000000u;
    }
}

void PS2Runtime::clearLLBit(R5900Context *ctx)
{
    // LL/SC reservation is tracked separately from COP0 Status.
    ctx->llbit = 0;
    ctx->lladdr = 0;
}

uint32_t PS2Runtime::alignGuestHeapValue(uint32_t value, uint32_t alignment)
{
    if (alignment == 0)
    {
        return value;
    }

    const uint32_t mask = alignment - 1u;
    if (value > (std::numeric_limits<uint32_t>::max() - mask))
    {
        return std::numeric_limits<uint32_t>::max();
    }
    return (value + mask) & ~mask;
}

bool PS2Runtime::isGuestHeapAlignmentValid(uint32_t alignment)
{
    return alignment != 0u && (alignment & (alignment - 1u)) == 0u;
}

uint32_t PS2Runtime::normalizeGuestHeapAlignment(uint32_t alignment)
{
    if (!isGuestHeapAlignmentValid(alignment))
    {
        return kGuestHeapDefaultAlignment;
    }
    return std::max(alignment, kGuestHeapDefaultAlignment);
}

uint32_t PS2Runtime::clampGuestHeapBase(uint32_t guestBase) const
{
    uint32_t normalized = guestBase;
    if (normalized >= PS2_RAM_SIZE)
    {
        normalized &= PS2_RAM_MASK;
    }
    const uint32_t hardLimit = std::min(kGuestHeapHardLimit, PS2_RAM_SIZE);
    return std::min(normalized, hardLimit);
}

uint32_t PS2Runtime::clampGuestHeapLimit(uint32_t guestLimit) const
{
    // No limit given: the conservative default end. An explicit limit (SetupHeap up to the main thread stack) may go
    // up to the end of RAM.
    const uint32_t hardLimit = std::min(kGuestHeapHardLimit, PS2_RAM_SIZE);
    if (guestLimit == 0u)
    {
        return hardLimit;
    }
    return std::min(guestLimit, PS2_RAM_SIZE);
}

void PS2Runtime::resetGuestHeapLocked(uint32_t guestBase, uint32_t guestLimit)
{
    uint32_t base = alignGuestHeapValue(clampGuestHeapBase(guestBase), kGuestHeapDefaultAlignment);
    uint32_t limit = clampGuestHeapLimit(guestLimit);
    if (base == 0u)
    {
        const uint32_t fallbackBase = (m_guestHeapSuggestedBase != 0u) ? m_guestHeapSuggestedBase : kGuestHeapDefaultBase;
        base = alignGuestHeapValue(clampGuestHeapBase(fallbackBase), kGuestHeapDefaultAlignment);
    }

    if (limit <= base)
    {
        base = alignGuestHeapValue(clampGuestHeapBase(m_guestHeapSuggestedBase), kGuestHeapDefaultAlignment);
        limit = clampGuestHeapLimit(0u);
    }

    if (limit <= base)
    {
        base = 0u;
        limit = 0u;
    }

    m_guestHeapBlocks.clear();
    if (limit > base)
    {
        m_guestHeapBlocks.push_back({base, limit - base, true});
    }

    m_guestHeapBase = base;
    m_guestHeapEnd = base;
    m_guestHeapLimit = limit;
    m_guestHeapConfigured = true;
}

void PS2Runtime::ensureGuestHeapInitializedLocked()
{
    if (m_guestHeapConfigured)
    {
        return;
    }

    const uint32_t suggested = (m_guestHeapSuggestedBase == 0u) ? kGuestHeapDefaultBase : m_guestHeapSuggestedBase;
    resetGuestHeapLocked(suggested, clampGuestHeapLimit(0u));
}

int32_t PS2Runtime::findGuestHeapBlockIndexLocked(uint32_t guestAddr) const
{
    const uint32_t normalizedAddr = guestAddr & PS2_RAM_MASK;
    for (size_t i = 0; i < m_guestHeapBlocks.size(); ++i)
    {
        const GuestHeapBlock &block = m_guestHeapBlocks[i];
        if (!block.free && block.addr == normalizedAddr)
        {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

uint32_t PS2Runtime::allocateGuestBlockLocked(uint32_t size, uint32_t alignment)
{
    if (size == 0u)
    {
        return 0u;
    }

    const uint32_t normalizedAlignment = normalizeGuestHeapAlignment(alignment);
    if (size > (std::numeric_limits<uint32_t>::max() - (kGuestHeapDefaultAlignment - 1u)))
    {
        return 0u;
    }

    const uint32_t allocSize = alignGuestHeapValue(size, kGuestHeapDefaultAlignment);
    if (allocSize == 0u)
    {
        return 0u;
    }

    for (size_t i = 0; i < m_guestHeapBlocks.size(); ++i)
    {
        const GuestHeapBlock block = m_guestHeapBlocks[i];
        if (!block.free)
        {
            continue;
        }

        const uint64_t blockStart = block.addr;
        const uint64_t blockEnd = blockStart + static_cast<uint64_t>(block.size);
        const uint32_t alignedAddr = alignGuestHeapValue(block.addr, normalizedAlignment);
        if (alignedAddr < block.addr)
        {
            continue;
        }

        const uint64_t alignedStart = alignedAddr;
        if (alignedStart > blockEnd)
        {
            continue;
        }

        const uint64_t allocEnd = alignedStart + static_cast<uint64_t>(allocSize);
        if (allocEnd > blockEnd)
        {
            continue;
        }

        const uint32_t prefixSize = static_cast<uint32_t>(alignedStart - blockStart);
        const uint32_t suffixSize = static_cast<uint32_t>(blockEnd - allocEnd);

        std::vector<GuestHeapBlock> replacement;
        replacement.reserve(3);
        if (prefixSize > 0u)
        {
            replacement.push_back({block.addr, prefixSize, true});
        }
        replacement.push_back({alignedAddr, allocSize, false});
        if (suffixSize > 0u)
        {
            replacement.push_back({static_cast<uint32_t>(allocEnd), suffixSize, true});
        }

        m_guestHeapBlocks.erase(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(i));
        m_guestHeapBlocks.insert(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(i),
                                 replacement.begin(),
                                 replacement.end());

        m_guestHeapEnd = std::max(m_guestHeapEnd, static_cast<uint32_t>(allocEnd));
        return alignedAddr;
    }

    return 0u;
}

void PS2Runtime::coalesceGuestHeapLocked()
{
    if (m_guestHeapBlocks.empty())
    {
        return;
    }

    size_t i = 1;
    while (i < m_guestHeapBlocks.size())
    {
        GuestHeapBlock &prev = m_guestHeapBlocks[i - 1];
        GuestHeapBlock &curr = m_guestHeapBlocks[i];
        const uint64_t prevEnd = static_cast<uint64_t>(prev.addr) + static_cast<uint64_t>(prev.size);
        if (prev.free && curr.free && prevEnd == curr.addr)
        {
            prev.size += curr.size;
            m_guestHeapBlocks.erase(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        ++i;
    }
}

void PS2Runtime::freeGuestBlockLocked(uint32_t guestAddr)
{
    const int32_t index = findGuestHeapBlockIndexLocked(guestAddr);
    if (index < 0)
    {
        return;
    }

    m_guestHeapBlocks[static_cast<size_t>(index)].free = true;
    coalesceGuestHeapLocked();
}

void PS2Runtime::configureGuestHeap(uint32_t guestBase, uint32_t guestLimit)
{
    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    uint32_t normalizedBase = alignGuestHeapValue(clampGuestHeapBase(guestBase), kGuestHeapDefaultAlignment);
    if (normalizedBase == 0u)
    {
        normalizedBase = (m_guestHeapSuggestedBase != 0u) ? m_guestHeapSuggestedBase : kGuestHeapDefaultBase;
    }
    m_guestHeapSuggestedBase = normalizedBase;
    resetGuestHeapLocked(normalizedBase, guestLimit);
}

uint32_t PS2Runtime::guestMalloc(uint32_t size, uint32_t alignment)
{
    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    ensureGuestHeapInitializedLocked();
    return allocateGuestBlockLocked(size, alignment);
}

uint32_t PS2Runtime::guestCalloc(uint32_t count, uint32_t size, uint32_t alignment)
{
    if (count == 0u || size == 0u)
    {
        return 0u;
    }
    if (count > (std::numeric_limits<uint32_t>::max() / size))
    {
        return 0u;
    }

    const uint32_t totalSize = count * size;
    const uint32_t guestAddr = guestMalloc(totalSize, alignment);
    if (guestAddr != 0u)
    {
        uint8_t *rdram = m_memory.getRDRAM();
        if (rdram)
        {
            uint32_t physAddr = guestAddr & PS2_RAM_MASK;
            if (physAddr + totalSize <= PS2_RAM_SIZE)
                std::memset(rdram + physAddr, 0, totalSize);
        }
    }

    return guestAddr;
}

uint32_t PS2Runtime::guestRealloc(uint32_t guestAddr, uint32_t newSize, uint32_t alignment)
{
    if (guestAddr == 0u)
    {
        return guestMalloc(newSize, alignment);
    }
    if (newSize == 0u)
    {
        guestFree(guestAddr);
        return 0u;
    }

    if (newSize > (std::numeric_limits<uint32_t>::max() - (kGuestHeapDefaultAlignment - 1u)))
    {
        return 0u;
    }

    const uint32_t normalizedAlignment = normalizeGuestHeapAlignment(alignment);
    const uint32_t requestedSize = alignGuestHeapValue(newSize, kGuestHeapDefaultAlignment);

    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    ensureGuestHeapInitializedLocked();

    const int32_t index = findGuestHeapBlockIndexLocked(guestAddr);
    if (index < 0)
    {
        return 0u;
    }

    const size_t blockIndex = static_cast<size_t>(index);
    const uint32_t oldAddr = m_guestHeapBlocks[blockIndex].addr;
    const uint32_t oldSize = m_guestHeapBlocks[blockIndex].size;

    if (requestedSize <= oldSize)
    {
        if (requestedSize < oldSize)
        {
            const uint32_t tailAddr = oldAddr + requestedSize;
            const uint32_t tailSize = oldSize - requestedSize;
            m_guestHeapBlocks[blockIndex].size = requestedSize;
            m_guestHeapBlocks.insert(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(blockIndex + 1u),
                                     GuestHeapBlock{tailAddr, tailSize, true});
            coalesceGuestHeapLocked();
        }
        return oldAddr;
    }

    if (blockIndex + 1u < m_guestHeapBlocks.size())
    {
        GuestHeapBlock &next = m_guestHeapBlocks[blockIndex + 1u];
        const uint64_t blockEnd = static_cast<uint64_t>(m_guestHeapBlocks[blockIndex].addr) +
                                  static_cast<uint64_t>(m_guestHeapBlocks[blockIndex].size);
        if (next.free && blockEnd == next.addr)
        {
            const uint64_t combined = static_cast<uint64_t>(m_guestHeapBlocks[blockIndex].size) +
                                      static_cast<uint64_t>(next.size);
            if (combined >= requestedSize)
            {
                const uint32_t extraNeeded = requestedSize - m_guestHeapBlocks[blockIndex].size;
                m_guestHeapBlocks[blockIndex].size = requestedSize;
                if (next.size == extraNeeded)
                {
                    m_guestHeapBlocks.erase(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(blockIndex + 1u));
                }
                else
                {
                    next.addr += extraNeeded;
                    next.size -= extraNeeded;
                }
                m_guestHeapEnd = std::max(m_guestHeapEnd, oldAddr + requestedSize);
                return oldAddr;
            }
        }
    }

    const uint32_t newAddr = allocateGuestBlockLocked(newSize, normalizedAlignment);
    if (newAddr == 0u)
    {
        return 0u;
    }

    uint8_t *rdram = m_memory.getRDRAM();
    if (rdram)
    {
        const uint32_t copyBytes = std::min(oldSize, newSize);
        uint32_t dstPhys = newAddr & PS2_RAM_MASK;
        uint32_t srcPhys = oldAddr & PS2_RAM_MASK;
        if (dstPhys + copyBytes <= PS2_RAM_SIZE && srcPhys + copyBytes <= PS2_RAM_SIZE)
            std::memmove(rdram + dstPhys, rdram + srcPhys, copyBytes);
    }

    freeGuestBlockLocked(oldAddr);
    return newAddr;
}

void PS2Runtime::guestFree(uint32_t guestAddr)
{
    if (guestAddr == 0u)
    {
        return;
    }

    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    ensureGuestHeapInitializedLocked();
    freeGuestBlockLocked(guestAddr);
}

uint32_t PS2Runtime::guestHeapBase() const
{
    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    return m_guestHeapConfigured ? m_guestHeapBase : m_guestHeapSuggestedBase;
}

uint32_t PS2Runtime::guestHeapEnd() const
{
    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    return m_guestHeapConfigured ? m_guestHeapEnd : m_guestHeapSuggestedBase;
}

uint32_t PS2Runtime::guestHeapLimit() const
{
    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    return m_guestHeapConfigured ? m_guestHeapLimit : m_guestHeapSuggestedBase;
}

uint32_t PS2Runtime::reserveAsyncCallbackStack(uint32_t size, uint32_t alignment)
{
    if (size == 0u)
    {
        return 0u;
    }

    const uint32_t normalizedAlignment = normalizeGuestHeapAlignment(alignment);
    const uint32_t allocSize = alignGuestHeapValue(size, kGuestHeapDefaultAlignment);
    if (allocSize == 0u)
    {
        return 0u;
    }

    std::lock_guard<std::mutex> lock(m_asyncCallbackStackMutex);
    uint32_t top = m_asyncCallbackStackTop;
    if (top > PS2_RAM_SIZE)
    {
        top = PS2_RAM_SIZE;
    }
    top &= ~(kGuestHeapDefaultAlignment - 1u);

    if (top <= allocSize)
    {
        return 0u;
    }

    uint32_t base = top - allocSize;
    base &= ~(normalizedAlignment - 1u);
    if (base < m_asyncCallbackStackFloor || base >= top)
    {
        return 0u;
    }

    m_asyncCallbackStackTop = base;
    return top - 0x10u;
}

uint8_t PS2Runtime::Load8(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr)
{
    try
    {
        return m_memory.read8(vaddr);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_LOAD);
        return 0;
    }
}

uint16_t PS2Runtime::Load16(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr)
{
    try
    {
        return m_memory.read16(vaddr);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_LOAD);
        return 0;
    }
}

uint32_t PS2Runtime::Load32(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr)
{
    if (!(vaddr & 3u))
    {
        if (const uint8_t *scratch = eeScratchFastPtr(m_memory, vaddr, 4u)) // v18.10
        {
            uint32_t value;
            std::memcpy(&value, scratch, sizeof(value));
            return value;
        }
    }
    try
    {
        return m_memory.read32(vaddr);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_LOAD);
        return 0;
    }
}

uint64_t PS2Runtime::Load64(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr)
{
    try
    {
        return m_memory.read64(vaddr);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_LOAD);
        return 0;
    }
}

__m128i PS2Runtime::Load128(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr)
{
    try
    {
        return m_memory.read128(vaddr & ~0xFu);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_LOAD);
        return _mm_setzero_si128();
    }
}

void PS2Runtime::Store8(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr, uint8_t value)
{
    ps2TraceGuestWrite(rdram, vaddr, 1u, value, 0u, "WRITE8", ctx);
    try
    {
        m_memory.write8(vaddr, value);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_STORE);
    }
}

void PS2Runtime::Store16(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr, uint16_t value)
{
    ps2TraceGuestWrite(rdram, vaddr, 2u, value, 0u, "WRITE16", ctx);
    try
    {
        m_memory.write16(vaddr, value);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_STORE);
    }
}

void PS2Runtime::Store32(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr, uint32_t value)
{
    ps2TraceGuestWrite(rdram, vaddr, 4u, value, 0u, "WRITE32", ctx);
    if (!(vaddr & 3u))
    {
        if (uint8_t *scratch = eeScratchFastPtr(m_memory, vaddr, 4u)) // v18.10
        {
            std::memcpy(scratch, &value, sizeof(value));
            drainCompletedDmacHandlers(rdram); // timing igual: drena se houver causa
            return;
        }
    }
    try
    {
        m_memory.write32(vaddr, value);
        drainCompletedDmacHandlers(rdram);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_STORE);
    }
}

void PS2Runtime::Store64(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr, uint64_t value)
{
    ps2TraceGuestWrite(rdram, vaddr, 8u, value, 0u, "WRITE64", ctx);
    try
    {
        m_memory.write64(vaddr, value);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_STORE);
    }
}

void PS2Runtime::Store128(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr, __m128i value)
{
    alignas(16) uint64_t _parts[2];
    _mm_storeu_si128(reinterpret_cast<__m128i *>(_parts), value);
    ps2TraceGuestWrite(rdram, vaddr & ~0xFu, 16u, _parts[0], _parts[1], "WRITE128", ctx);
    if (uint8_t *scratch = eeScratchFastPtr(m_memory, vaddr & ~0xFu, 16u)) // v18.10
    {
        _mm_storeu_si128(reinterpret_cast<__m128i *>(scratch), value);
        return;
    }
    try
    {
        m_memory.write128(vaddr & ~0xFu, value);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_STORE);
    }
}

void PS2Runtime::kickGifDmaChainFromMMIO(uint8_t *rdram,
                                         R5900Context *ctx,
                                         uint32_t dPcrValue,
                                         uint32_t dStatValue,
                                         uint32_t tadr,
                                         uint32_t chcr)
{
    constexpr uint32_t D_PCR = 0x1000E020u;
    constexpr uint32_t D_STAT = 0x1000E010u;
    constexpr uint32_t GIF_TADR = 0x1000A030u;
    constexpr uint32_t GIF_CHCR = 0x1000A000u;

    ps2TraceGuestWrite(rdram, D_PCR, 4u, dPcrValue, 0u, "WRITE32", ctx);
    m_memory.writeIORegister(D_PCR, dPcrValue);
    ps2TraceGuestWrite(rdram, D_STAT, 4u, dStatValue, 0u, "WRITE32", ctx);
    m_memory.writeIORegister(D_STAT, dStatValue);
    ps2TraceGuestWrite(rdram, GIF_TADR, 4u, tadr, 0u, "WRITE32", ctx);
    m_memory.writeIORegister(GIF_TADR, tadr);
    ps2TraceGuestWrite(rdram, GIF_CHCR, 4u, chcr, 0u, "WRITE32", ctx);
    if (m_memory.tryProcessNativeGifImageUploadChain(m_gs, tadr, chcr))
    {
        drainCompletedDmacHandlers(rdram);
        return;
    }
    if (m_memory.tryProcessNativeGifPackedChain(m_gs, tadr, chcr))
    {
        drainCompletedDmacHandlers(rdram);
        return;
    }
    m_memory.writeIORegister(GIF_CHCR, chcr);
    m_memory.processPendingTransfers();
    drainCompletedDmacHandlers(rdram);
}

void PS2Runtime::requestStop()
{
    m_stopRequested.store(true, std::memory_order_relaxed);
    if (m_eeScheduler)
    {
        m_eeScheduler->requestStop();
    }
}

bool PS2Runtime::isStopRequested() const
{
    return m_stopRequested.load(std::memory_order_relaxed);
}

EeScheduler &PS2Runtime::eeScheduler()
{
    return *m_eeScheduler;
}

const EeScheduler &PS2Runtime::eeScheduler() const
{
    return *m_eeScheduler;
}

void PS2Runtime::postEeEvent(EeEvent event)
{
    m_eeScheduler->postEvent(event);
}

// Budget of the deferred EE checkpoints (Kernel/EeScheduler.cpp). Checked here, before the call into the scheduler:
// it was tried inline in the generated code (in ps2_runtime.h), and the extra code in tens of thousands of loops made
// the game thread ~4 points slower overall (PROGRESS §76).
extern uint64_t g_ps2xEeDeferred;
extern std::atomic<uint64_t> g_ps2xEeDeferBudget;
extern uint32_t g_ps2xEeLoopCycles;

bool PS2Runtime::eeCheckpointDue(uint32_t cycles) noexcept
{
    const uint64_t deferred = g_ps2xEeDeferred + (cycles == 32u ? g_ps2xEeLoopCycles : cycles);
    if (deferred < g_ps2xEeDeferBudget.load(std::memory_order_relaxed))
    {
        g_ps2xEeDeferred = deferred;
        return false;
    }
    // PS2X_EE_LOOP_CYCLES=<n>: EE cycles charged per backward branch of generated code (default 32). A plain global
    // read once: a function-local static costs a thread-local guard check on every backward branch.
    static uint32_t s_loopCycles = 0u;
    if (s_loopCycles == 0u)
    {
        const char *v = std::getenv("PS2X_EE_LOOP_CYCLES");
        s_loopCycles = v && *v ? static_cast<uint32_t>(std::max(1, std::atoi(v))) : 32u;
        g_ps2xEeLoopCycles = s_loopCycles; // the fast path above
    }
    if (cycles == 32u)
        cycles = s_loopCycles;
    return m_eeScheduler->checkpointDue(cycles);
}

[[noreturn]] void PS2Runtime::eeWaitVSyncTicks(uint32_t ticks, uint32_t resumePc)
{
    const uint64_t currentTick = m_eeScheduler->currentVSyncTick();
    const uint64_t waitTicks = std::max<uint64_t>(1u, ticks);
    m_eeScheduler->waitVSyncResume(currentTick + waitTicks - 1u, 0, resumePc);
}

void PS2Runtime::addEeExitHandler(int threadId, uint32_t function, uint32_t argument)
{
    std::lock_guard lock(m_eeKernelStateMutex);
    m_eeExitHandlers[threadId].push_back({function, argument});
}

std::vector<PS2Runtime::EeExitHandlerRegistration> PS2Runtime::takeEeExitHandlers(int threadId)
{
    std::lock_guard lock(m_eeKernelStateMutex);
    auto it = m_eeExitHandlers.find(threadId);
    if (it == m_eeExitHandlers.end())
    {
        return {};
    }
    auto handlers = std::move(it->second);
    m_eeExitHandlers.erase(it);
    return handlers;
}

void PS2Runtime::removeEeExitHandlers(int threadId)
{
    std::lock_guard lock(m_eeKernelStateMutex);
    m_eeExitHandlers.erase(threadId);
}

bool PS2Runtime::findEeSyscallOverride(uint32_t syscallNumber, uint32_t &handler) const
{
    const uint32_t presenceIndex = syscallNumber + 256u;
    if (presenceIndex < 512u)
    {
        if ((m_eeSyscallOverridePresence[presenceIndex >> 6u].load(std::memory_order_acquire) & (1ull << (presenceIndex & 63u))) == 0u)
        {
            return false;
        }
    }
    else if (m_eeSyscallOverridesOutOfRange.load(std::memory_order_acquire) == 0u)
    {
        return false;
    }
    std::lock_guard lock(m_eeKernelStateMutex);
    const auto it = m_eeSyscallOverrides.find(syscallNumber);
    if (it == m_eeSyscallOverrides.end())
    {
        return false;
    }
    handler = it->second;
    return true;
}

void PS2Runtime::setEeSyscallOverride(uint8_t *rdram, uint32_t syscallNumber, uint32_t handler)
{
    constexpr uint32_t kTableBase = 0x80011F80u & 0x1FFFFFFFu;
    constexpr uint32_t kMirrorLimit = 0x00080000u;
    const int64_t offset = static_cast<int64_t>(static_cast<int32_t>(syscallNumber)) * 4;
    const int64_t address = static_cast<int64_t>(kTableBase) + offset;

    std::lock_guard lock(m_eeKernelStateMutex);
    if (handler == 0u)
    {
        m_eeSyscallOverrides.erase(syscallNumber);
    }
    else
    {
        m_eeSyscallOverrides[syscallNumber] = handler;
    }
    const uint32_t presenceIndex = syscallNumber + 256u;
    if (presenceIndex < 512u)
    {
        const uint64_t bit = 1ull << (presenceIndex & 63u);
        if (handler == 0u)
            m_eeSyscallOverridePresence[presenceIndex >> 6u].fetch_and(~bit, std::memory_order_acq_rel);
        else
            m_eeSyscallOverridePresence[presenceIndex >> 6u].fetch_or(bit, std::memory_order_acq_rel);
    }
    else
    {
        uint32_t outOfRange = 0u;
        for (const auto &[number, value] : m_eeSyscallOverrides)
        {
            (void)value;
            if (number + 256u >= 512u)
                ++outOfRange;
        }
        m_eeSyscallOverridesOutOfRange.store(outOfRange, std::memory_order_release);
    }
    if (!rdram || address < 0 || address + 4 > kMirrorLimit)
    {
        return;
    }
    const uint32_t guestAddress = static_cast<uint32_t>(address);
    std::memcpy(rdram + guestAddress, &handler, sizeof(handler));
    if (handler == 0u)
    {
        m_eeSyscallMirrorAddresses.erase(guestAddress);
    }
    else
    {
        m_eeSyscallMirrorAddresses.insert(guestAddress);
    }
}

void PS2Runtime::initializeEeKernelState(uint8_t *rdram)
{
    if (!rdram)
    {
        return;
    }
    constexpr uint32_t kTableGuestBase = 0x80011F80u;
    constexpr uint32_t kTableBase = kTableGuestBase & 0x1FFFFFFFu;
    constexpr uint32_t kMirrorLimit = 0x00080000u;
    constexpr uint32_t kProbeBase = 0x000002F0u;

    std::lock_guard lock(m_eeKernelStateMutex);
    for (const uint32_t address : m_eeSyscallMirrorAddresses)
    {
        const uint32_t zero = 0u;
        std::memcpy(rdram + address, &zero, sizeof(zero));
    }
    m_eeSyscallMirrorAddresses.clear();
    const uint32_t high = kTableGuestBase >> 16;
    const uint32_t low = kTableGuestBase & 0xFFFFu;
    std::memcpy(rdram + kProbeBase, &high, sizeof(high));
    std::memcpy(rdram + kProbeBase + 8u, &low, sizeof(low));
    m_eeSyscallMirrorAddresses.insert(kProbeBase);
    m_eeSyscallMirrorAddresses.insert(kProbeBase + 8u);

    for (const auto &[syscallNumber, handler] : m_eeSyscallOverrides)
    {
        const int64_t offset = static_cast<int64_t>(static_cast<int32_t>(syscallNumber)) * 4;
        const int64_t address = static_cast<int64_t>(kTableBase) + offset;
        if (address < 0 || address + 4 > kMirrorLimit)
        {
            continue;
        }
        const uint32_t guestAddress = static_cast<uint32_t>(address);
        std::memcpy(rdram + guestAddress, &handler, sizeof(handler));
        m_eeSyscallMirrorAddresses.insert(guestAddress);
    }
}

void PS2Runtime::HandleIntegerOverflow(R5900Context *ctx)
{
    raiseCop0Exception(ctx, EXCEPTION_INTEGER_OVERFLOW);
}

#if defined(PLATFORM_SWITCH)
namespace
{
    // v2: pthread entry point for the game thread; runs the captured body and frees it.
    // v5: installs this thread's TLS block first (no TLS on Switch by default).
    void *gameThreadTrampoline(void *arg)
    {
        ps2x::switch_tls::initWorkerThreadTls();
        auto *body = static_cast<std::function<void()> *>(arg);
        (*body)();
        delete body;
        return nullptr;
    }
}
#endif

void PS2Runtime::run()
{
    m_stopRequested.store(false, std::memory_order_relaxed);
    ps2_stubs::resetSifState();
    resetIop();
    ps2_stubs::resetAudioStubState();
    ps2_stubs::resetMpegStubState();
    initializeEeKernelState(m_memory.getRDRAM());
    m_cpuContext.r[4] = _mm_setzero_si128();
    m_cpuContext.r[5] = _mm_setzero_si128();
    m_cpuContext.r[29] = _mm_set_epi64x(0, static_cast<int64_t>(PS2_RAM_SIZE - 0x10u));
    m_debugPc.store(m_cpuContext.pc, std::memory_order_relaxed);
    m_debugRa.store(static_cast<uint32_t>(_mm_extract_epi32(m_cpuContext.r[31], 0)), std::memory_order_relaxed);
    m_debugSp.store(static_cast<uint32_t>(_mm_extract_epi32(m_cpuContext.r[29], 0)), std::memory_order_relaxed);
    m_debugGp.store(static_cast<uint32_t>(_mm_extract_epi32(m_cpuContext.r[28], 0)), std::memory_order_relaxed);

    RUNTIME_LOG("Starting execution at address 0x" << std::hex << m_cpuContext.pc << std::dec);

#if !defined(PLATFORM_SWITCH)
    Texture2D frameTex{};
#endif
    ps2_host_display::updateWindowAspect();

    std::atomic<bool> gameThreadFinished{false};
    ps2_host_input::setFieldCounter(&m_memory.gs().vsyncTick);
    ps2_host_input::sample();

    // The game thread body, shared by both thread creations below.
    std::function<void()> gameThreadBody = [&]()
    {
        ThreadNaming::SetCurrentThreadName("GameThread");
        ThreadPriority::RaiseCurrentThread(ThreadPriority::Level::Highest);
#if defined(__SWITCH__)
        // v17.0 (itens 5/7): EE/game thread no core 1, prioridade alta.
        {
            const auto placed = urban::threadplace::placeCurrent(1, 0x2Au);
            char line[192];
            std::snprintf(line, sizeof(line),
                          "thread place: game/EE core%d pinned=%d maskUsed=0x%x rc=0x%x prio=0x%x fourCores=%d",
                          placed.actualCore, placed.pinned ? 1 : 0, placed.maskUsed, placed.coreMask,
                          placed.priority, placed.fourCores ? 1 : 0);
            urban::log::write(urban::log::Category::Boot, urban::log::Level::Info, line);
        }
#endif
        try
        {
            m_eeScheduler->reset(m_memory.getRDRAM(), m_cpuContext);
            m_eeScheduler->run();
            uint32_t pc = m_debugPc.load(std::memory_order_relaxed);
            RUNTIME_LOG("Game thread returned. PC=0x" << std::hex << pc
                      << " RA=0x" << static_cast<uint32_t>(_mm_extract_epi32(m_cpuContext.r[31], 0)) << std::dec << std::endl);
#if defined(PLATFORM_SWITCH)
            // v6: RUNTIME_LOG goes to stderr (invisible on Switch); mirror the
            // game thread's return into urban.log as well.
            // v7: via urban::log::write — the old logLine() never wrote.
            {
                char retLine[160];
                std::snprintf(retLine, sizeof(retLine), "game thread returned. PC=0x%x RA=0x%x", pc,
                              static_cast<uint32_t>(_mm_extract_epi32(m_cpuContext.r[31], 0)));
                urban::log::write(urban::log::Category::Boot, urban::log::Level::Info, retLine);
            }
#endif
        }
        catch (const std::exception &e)
        {
            std::cerr << "Error during program execution: " << e.what() << std::endl;
#if defined(PLATFORM_SWITCH)
            urban::log::write(urban::log::Category::Boot, urban::log::Level::Error,
                              "game thread: exception: " + std::string(e.what()));
#endif
        }
        catch (...)
        {
            std::cerr << "Error during program execution: unknown exception" << std::endl;
#if defined(PLATFORM_SWITCH)
            urban::log::write(urban::log::Category::Boot, urban::log::Level::Error, "game thread: unknown exception");
#endif
        }
        gameThreadFinished.store(true, std::memory_order_release);
    };

#if defined(PLATFORM_SWITCH)
    // v2: libnx gives new threads a 1 MB stack; the EE scheduler recursion can
    // exceed it and the .nro just closes (v1, first Switch test). Explicit 16 MB.
    pthread_t gameThreadHandle{};
    urban::log::write(urban::log::Category::Boot, urban::log::Level::Info, "game thread: creating with 16MB stack");
    auto *gameThreadFn = new std::function<void()>(std::move(gameThreadBody));
    pthread_attr_t gameThreadAttr{};
    pthread_attr_init(&gameThreadAttr);
    pthread_attr_setstacksize(&gameThreadAttr, 16u * 1024u * 1024u);
    const int gameThreadResult = pthread_create(&gameThreadHandle, &gameThreadAttr, &gameThreadTrampoline, gameThreadFn);
    pthread_attr_destroy(&gameThreadAttr);
    if (gameThreadResult != 0)
    {
        delete gameThreadFn;
        gameThreadHandle = {};
        std::cerr << "Error: failed to create game thread (" << gameThreadResult << ")" << std::endl;
        urban::log::write(urban::log::Category::Boot, urban::log::Level::Error, "game thread: pthread_create FAILED");
        gameThreadFinished.store(true, std::memory_order_release);
    }
    else
    {
        urban::log::write(urban::log::Category::Boot, urban::log::Level::Info, "game thread: created");
    }
#else
    std::thread gameThread(std::move(gameThreadBody));
#endif

    ThreadPriority::RaiseCurrentThread(ThreadPriority::Level::AboveNormal);
    bool restoreMaximized = false;
    uint64_t tick = 0;
    std::ofstream frameTimes;
    // With PCSX2's GS the presents happen on the GS thread: GSPcsx2Backend writes this file instead.
    if (const char *path = std::getenv("PS2X_FRAME_TIMES"); path && *path && !GSPcsx2Backend::Active())
    {
        frameTimes.open(path);
        if (frameTimes)
            frameTimes << "seconds,field,source_sequence,render_revision,new_source,interval_ms,submit_ms,swap_ms,shared,hash_valid,image_hash,image_changed\n";
        else
            std::cerr << "[gs-present] cannot write frame times: " << path << '\n';
    }
    using PresentClock = std::chrono::steady_clock;
    const auto presentStart = PresentClock::now();
    auto lastSwap = presentStart;
#if defined(PLATFORM_SWITCH)
    // v6: heartbeat diagnostics (PROGRESS.md §8.18) — one line in urban.log
    // every ~2s of wall time: tick, vsync, PC/RA/SP/GP, game thread state,
    // EE thread count, dma/gif/gsw/vif counters, display regs, GS queue.
    uint64_t heartbeatTick = 0u;
    auto lastHeartbeat = presentStart;
    // v17.3 (meta de fps por fase): vsync da janela do heartbeat
    // anterior p/ vsync_d/vsync_rate na linha (janela ~2 s separa
    // filme/menu/combate no log; sem promessa de fps).
    uint64_t heartbeatLastVsync = 0u;
    // v10 profiling: per-loop wall-time split (microseconds) between the
    // presentSync wait (host idle waiting for the EE — EE-bound when large),
    // UploadFrame (GS latch + drain + frame copy — GS-bound when large) and
    // present() (the blit). Averaged over each heartbeat window and printed
    // in the heartbeat line; gsw% is the GS worker's busy rate over the same
    // window (near 100% = GS worker saturated).
    uint64_t profWaitUs = 0u;
    uint64_t profUpUs = 0u;
    uint64_t profBlitUs = 0u;
    uint64_t profLoops = 0u;
    uint64_t profLastWorkerBusyUs = 0u;
    uint64_t profLastBandCoordUs = 0u;
    uint64_t profLastBandIdleUs = 0u;
    uint64_t profLastVuBusyUs = 0u;  // v17.4 heartbeat vu%/gif%
    uint64_t profLastGifBusyUs = 0u;
    uint64_t profLastEeSyncUs = 0u;
    // v18.4 (GIF/EE/contencao): deltas de janela das novas metricas.
    uint64_t profLastGifAgeUs = 0u, profLastGifChunks = 0u, profLastVuJobs = 0u;
    uint64_t profLastGifBlockUs = 0u, profLastEnqBlockUs = 0u;
    uint64_t profLastSyncVuUs = 0u, profLastSyncGifUs = 0u;
    uint64_t profLastEeTick = 0u, profLastGifTick = 0u;
    uint64_t profLastIdleTick[4] = {0u, 0u, 0u, 0u};
    uint64_t profLastIdleSampleUs[4] = {0u, 0u, 0u, 0u};
    // v10: FPS overlay rate (PROGRESS.md §8.43) — two-slot sliding window over
    // ~2s, pushed to present() 1x/s so the on-screen number updates without
    // the jitter of a 1s window at ~5 vsync/s.
    uint64_t rateVsyncPrev = 0u;
    uint64_t rateVsyncLast = 0u;
    auto rateTimePrev = presentStart;
    auto rateTimeLast = presentStart;
#endif
    const bool tracingFrames = frameTimes.is_open() && frameTimes.good();
    std::vector<uint64_t> screenshotFields;
    if (const char *fields = std::getenv("PS2X_SCREENSHOT_FIELDS"))
    {
        std::istringstream input(fields);
        std::string value;
        while (std::getline(input, value, ','))
            screenshotFields.push_back(std::strtoull(value.c_str(), nullptr, 10));
        std::sort(screenshotFields.rbegin(), screenshotFields.rend());
    }
    uint64_t lastSource = 0u;
    const char *hashSetting = std::getenv("PS2X_FRAME_HASH");
    const bool hashImages = hashSetting && *hashSetting == '1';
    uint64_t lastHash = 0u;
    uint32_t lastHashWidth = 0u;
    uint32_t lastHashHeight = 0u;
    bool hadHash = false;
    ps2_host_display::FpsOverlay fpsOverlay;
    while (!isStopRequested() && !gameThreadFinished.load(std::memory_order_acquire))
    {
#if defined(PLATFORM_SWITCH)
        if (ps2_switch_present::shouldClose())
        {
            requestStop();
            break;
        }
        // v6 heartbeat (V6a+V6d): at the top of the loop, so it keeps firing
        // while UploadFrame returns early (EE stuck) but STOPS if the loop
        // blocks inside the latch — that distinction is the diagnosis.
        ++heartbeatTick;
        const auto heartbeatNow = PresentClock::now();
        if (heartbeatNow - lastHeartbeat >= std::chrono::seconds(2))
        {
            // v10: wall time of this heartbeat window, for the gsw% rate.
            const int64_t hbIntervalUs = std::chrono::duration_cast<std::chrono::microseconds>(heartbeatNow - lastHeartbeat).count();
            lastHeartbeat = heartbeatNow;
            const GSRegisters &hbGs = m_memory.gs();
            const auto hbSnapshot = m_eeScheduler->snapshot();
            size_t gsPending = 0u;
            uint64_t gsCompleted = 0u;
            bool gsWorkerStarted = false;
            const bool gsThreaded = ps2_switch_present::gsQueueStats(gsPending, gsCompleted, gsWorkerStarted);
            // v10 profiling: per-loop averages over this window, in integer
            // tenths of a millisecond (no float printf on newlib), plus the
            // GS worker busy rate (gsw%) over the same window.
            uint64_t hbWorkerBusyUs = 0u;
            uint64_t hbWorkerBusyChunks = 0u;
            const bool hbHasWorker = ps2_switch_present::gsWorkerBusy(hbWorkerBusyUs, hbWorkerBusyChunks);
            const uint64_t hbBusyDelta = hbHasWorker && hbWorkerBusyUs >= profLastWorkerBusyUs ? hbWorkerBusyUs - profLastWorkerBusyUs : 0u;
            profLastWorkerBusyUs = hbWorkerBusyUs;
            const uint64_t hbGswPct = hbIntervalUs > 0 ? (hbBusyDelta * 100u) / static_cast<uint64_t>(hbIntervalUs) : 0u;
            const auto hbMtvu = ps2x::asyncvif::busyStats();
            const auto hbPct = [hbIntervalUs](uint64_t now, uint64_t &last) {
                const uint64_t d = now >= last ? now - last : 0u;
                last = now;
                return hbIntervalUs > 0 ? (d * 100u) / static_cast<uint64_t>(hbIntervalUs) : 0u;
            };
            const uint64_t hbVuPct = hbPct(hbMtvu.vuBusyUs, profLastVuBusyUs);
            const uint64_t hbGifPct = hbPct(hbMtvu.gifBusyUs, profLastGifBusyUs);
            const uint64_t hbEeSyncPct = hbPct(hbMtvu.eeSyncWaitUs, profLastEeSyncUs);
            // v13 stall line: band-pool coordinator wait + band-worker idle,
            // per-loop averages over this window (tenths of ms, like wait/up/
            // blit). Coordinator wait >> 0 = the pool's barrier costs the GS
            // worker; band idle >> 0 = draws too small for the band floor.
            uint64_t hbBandCoordUs = 0u;
            uint64_t hbBandIdleUs = 0u;
            const bool hbHasBand = ps2_switch_present::gsBandStats(hbBandCoordUs, hbBandIdleUs);
            const uint64_t hbBandCoordDelta = hbHasBand && hbBandCoordUs >= profLastBandCoordUs ? hbBandCoordUs - profLastBandCoordUs : 0u;
            const uint64_t hbBandIdleDelta = hbHasBand && hbBandIdleUs >= profLastBandIdleUs ? hbBandIdleUs - profLastBandIdleUs : 0u;
            if (hbHasBand)
            {
                profLastBandCoordUs = hbBandCoordUs;
                profLastBandIdleUs = hbBandIdleUs;
            }
            const uint64_t hbBandWait10 = profLoops > 0u ? (hbBandCoordDelta / profLoops + 50u) / 100u : 0u;
            const uint64_t hbBandIdle10 = profLoops > 0u ? (hbBandIdleDelta / profLoops + 50u) / 100u : 0u;
            const uint64_t hbWait10 = profLoops > 0u ? (profWaitUs / profLoops + 50u) / 100u : 0u;
            const uint64_t hbUp10 = profLoops > 0u ? (profUpUs / profLoops + 50u) / 100u : 0u;
            const uint64_t hbBlit10 = profLoops > 0u ? (profBlitUs / profLoops + 50u) / 100u : 0u;
            const uint64_t hbProfLoops = profLoops;
            profWaitUs = profUpUs = profBlitUs = profLoops = 0u;
            const uint64_t hbVsyncNow = eeScheduler().currentVSyncTick();
            const uint64_t hbVsyncDelta = hbVsyncNow >= heartbeatLastVsync ? hbVsyncNow - heartbeatLastVsync : 0u;
            heartbeatLastVsync = hbVsyncNow;
            const uint64_t hbVsyncRate10 = hbIntervalUs > 0 ? hbVsyncDelta * 10000000u / static_cast<uint64_t>(hbIntervalUs) : 0u;
            // v18.2 (rodada 5): separar regressao de ambiente — clock
            // CPU/MEM (clkrst, sessoes abertas 1x; falha = 0), applet vs
            // takeover (appletGetAppletType: 0=Application/takeover,
            // 2=LibraryApplet), nucleo da thread VU e modos VU.
            uint32_t hbCpuMhz = 0u, hbMemMhz = 0u, hbGpuMhz = 0u; // v23: gpu_mhz fecha diagnostico OC
            // v18.2 rodada6: wall x tick por thread/nucleo (hipotese
            // contencao: EE polling rouba nucleo). Tick 19.2MHz -> ms.
            uint64_t hbWallMs = hbIntervalUs > 0 ? static_cast<uint64_t>(hbIntervalUs) / 1000u : 0u;
            uint64_t hbMainTickMs = 0u, hbVuTickMs = 0u, hbIdleMs[3] = {0u, 0u, 0u};
            uint32_t hbIdleRc[3] = {0u, 0u, 0u}; // v18.4: idle0/1/2 vinha 0 sempre; logar o Result
            uint32_t hbMainCore = 0xFFFFFFFFu;
            {
                static uint64_t lastMainTick = 0u, lastVuTick = 0u, lastIdle[3] = {0u, 0u, 0u};
                const auto tickDeltaMs = [](uint64_t now, uint64_t &last) {
                    const uint64_t d = (now >= last && last != 0u) ? (now - last) / 19200u : 0u;
                    if (now != 0u) last = now;
                    return d;
                };
                hbVuTickMs = tickDeltaMs(ps2xVuCensusSnapshot().vuThreadTick, lastVuTick); // hbVu declarado abaixo
#if defined(__SWITCH__)
                hbMainCore = svcGetCurrentProcessorNumber();
                u64 tick = 0;
                if (R_SUCCEEDED(svcGetInfo(&tick, InfoType_ThreadTickCount, CUR_THREAD_HANDLE, TickCountInfo_Total)))
                    hbMainTickMs = tickDeltaMs(tick, lastMainTick);
                for (u64 core = 0; core < 3u; ++core)
                {
                    u64 idle = 0;
                    // IdleTickCount so le o nucleo da thread chamadora
                    // (libnx): da main, os outros nucleos recusam —
                    // dai idle0/1/2=0 no log v18.3. O idle% por nucleo
                    // de verdade vem das amostras de dentro de cada
                    // thread (asyncvif, campo idle_pct abaixo); aqui
                    // fica o Result p/ confirmar a hipotese no log.
                    const Result idleRc = svcGetInfo(&idle, InfoType_IdleTickCount, CUR_THREAD_HANDLE, core);
                    hbIdleRc[core] = idleRc;
                    if (R_SUCCEEDED(idleRc))
                        hbIdleMs[core] = tickDeltaMs(idle, lastIdle[core]);
                }
#endif
            }
            int hbAppletType = -99;
            const VuCensus hbVu = ps2xVuCensusSnapshot();
#if defined(__SWITCH__)
            {
                static bool clkrstReady = false;
                static ClkrstSession cpuSession{}, memSession{}, gpuSession{};
                static bool cpuOpen = false, memOpen = false, gpuOpen = false;
                if (!clkrstReady)
                {
                    clkrstReady = R_SUCCEEDED(clkrstInitialize());
                    if (clkrstReady)
                    {
                        cpuOpen = R_SUCCEEDED(clkrstOpenSession(&cpuSession, PcvModuleId_CpuBus, 3u));
                        memOpen = R_SUCCEEDED(clkrstOpenSession(&memSession, PcvModuleId_EMC, 3u));
                        gpuOpen = R_SUCCEEDED(clkrstOpenSession(&gpuSession, PcvModuleId_GPU, 3u));
                    }
                }
                uint32_t hz = 0u;
                if (cpuOpen && R_SUCCEEDED(clkrstGetClockRate(&cpuSession, &hz)))
                    hbCpuMhz = hz / 1000000u;
                hz = 0u;
                if (memOpen && R_SUCCEEDED(clkrstGetClockRate(&memSession, &hz)))
                    hbMemMhz = hz / 1000000u;
                hz = 0u;
                if (gpuOpen && R_SUCCEEDED(clkrstGetClockRate(&gpuSession, &hz)))
                    hbGpuMhz = hz / 1000000u;
                hbAppletType = static_cast<int>(appletGetAppletType());
            }
#endif
            // v18.4: deltas da janela (fila/espera GIF-EE + tick EE/GIF
            // + idle% por nucleo das amostras internas). -1 = sem
            // amostra fresca o bastante p/ a janela.
            const auto hbDelta = [](uint64_t now, uint64_t &last) {
                const uint64_t d = now >= last ? now - last : 0u;
                last = now;
                return d;
            };
            const uint64_t hbDChunks = hbDelta(hbMtvu.gifChunks, profLastGifChunks);
            const uint64_t hbDJobs = hbDelta(hbMtvu.vuJobs, profLastVuJobs);
            const uint64_t hbGifAgeAvgUs =
                hbDChunks > 0u ? hbDelta(hbMtvu.gifChunkAgeUs, profLastGifAgeUs) / hbDChunks : 0u;
            if (hbDChunks == 0u)
                profLastGifAgeUs = hbMtvu.gifChunkAgeUs;
            const uint64_t hbGifBlockMs = hbDelta(hbMtvu.gifBlockVuUs, profLastGifBlockUs) / 1000u;
            const uint64_t hbEnqBlockMs = hbDelta(hbMtvu.eeEnqueueBlockUs, profLastEnqBlockUs) / 1000u;
            const uint64_t hbSyncVuMs = hbDelta(hbMtvu.eeSyncVuUs, profLastSyncVuUs) / 1000u;
            const uint64_t hbSyncGifMs = hbDelta(hbMtvu.eeSyncGifUs, profLastSyncGifUs) / 1000u;
            const uint64_t hbEeTickMs =
                (profLastEeTick != 0u && hbMtvu.eeThreadTick >= profLastEeTick)
                    ? (hbMtvu.eeThreadTick - profLastEeTick) / 19200u
                    : 0u;
            if (hbMtvu.eeThreadTick != 0u)
                profLastEeTick = hbMtvu.eeThreadTick;
            const uint64_t hbGifTickMs =
                (profLastGifTick != 0u && hbMtvu.gifThreadTick >= profLastGifTick)
                    ? (hbMtvu.gifThreadTick - profLastGifTick) / 19200u
                    : 0u;
            if (hbMtvu.gifThreadTick != 0u)
                profLastGifTick = hbMtvu.gifThreadTick;
            int64_t hbIdlePct[4] = {-1, -1, -1, -1};
            for (int core = 0; core < 4; ++core)
            {
                const uint64_t sampleUs = hbMtvu.idleSampleUs[core];
                const uint64_t idleTick = hbMtvu.idleTick[core];
                if (profLastIdleSampleUs[core] != 0u && sampleUs > profLastIdleSampleUs[core] + 500000u &&
                    idleTick >= profLastIdleTick[core])
                {
                    const uint64_t idleMs = (idleTick - profLastIdleTick[core]) / 19200u;
                    const uint64_t spanMs = (sampleUs - profLastIdleSampleUs[core]) / 1000u;
                    if (spanMs > 0u)
                        hbIdlePct[core] = static_cast<int64_t>(idleMs * 100u / spanMs);
                }
                if (sampleUs != 0u)
                {
                    profLastIdleSampleUs[core] = sampleUs;
                    profLastIdleTick[core] = idleTick;
                }
            }
            // v20.00 A: present assincrono/fila fina (cumulativos;
            // delta/janela no analise do log).
            ps2_switch_present::GsPresentStats hbPresent{};
            ps2_switch_present::gsPresentStats(hbPresent);
            // rt72: audio do heartbeat da mesma fonte do
            // rt71audio quando audout pronto (sem duplo-count
            // legado dropped_nostream=submitted da rt71).
            uint64_t hbAudioSub = m_audioBackend.submittedFrames();
            uint64_t hbAudioDrop = m_audioBackend.droppedNoStreamFrames();
            uint64_t hbAudioPlay = m_audioBackend.playCalls();
            (void)ps2xRt72AudioCounters(&hbAudioSub, &hbAudioDrop,
                                        &hbAudioPlay);
            char hbLine[4608]; // rt73 +rt73audio // rt72 +rt72audio // rt71 +rt71audio // rt22 +mem/temp // v27 gs_q27 // v18.0 censo; v18.2 clock/applet/vu; v18.4 GIF/EE/contencao; v20 present
            std::snprintf(hbLine, sizeof(hbLine),
                          "heartbeat tick=%llu vsync=%llu vsync_d=%llu vsync_rate=%llu.%llu/s pc=0x%x ra=0x%x sp=0x%x gp=0x%x gameFinished=%d threads=%llu dma=%llu gif=%llu gsw=%llu vif=%llu dispfb1=0x%llx display1=0x%llx dispfb2=0x%llx display2=0x%llx pmode=0x%llx gsThreaded=%d gsWorker=%d gsQueue=%llu/%llu cd=%llu/%llu prof wait=%llu.%llu up=%llu.%llu blit=%llu.%llu ms/loop n=%llu gsw=%llu%% bandwait=%llu.%llu bandidle=%llu.%llu mtvu=%d vu=%llu%% gif=%llu%% eesync=%llu%% fmac_ld=%llu cpu_mhz=%u mem_mhz=%u gpu_mhz=%u applet=%d vu_core=%u vu_sampler=%d vu_sched=%s vu_lazy=%d vu_gate=%d wall_ms=%llu main_tick_ms=%llu main_core=%u vu_tick_ms=%llu idle0_ms=%llu idle1_ms=%llu idle2_ms=%llu ee_tick_ms=%llu ee_core=%u gif_tick_ms=%llu gif_core=%u gif_q=%llu/%llu gif_qkb=%llu vu_q=%llu/%llu gif_age_us=%llu gif_age_max_us=%llu gif_block_vu_ms=%llu ee_enq_block_ms=%llu ee_sync_vu_ms=%llu ee_sync_gif_ms=%llu d_chunks=%llu d_jobs=%llu gif_wait_to=%llu gif_replays=%llu idle_rc=0x%x/0x%x/0x%x idle_pct=%lld/%lld/%lld/%lld present_async=%d/%llu/%llu/%llu publish_kb=%u publish_wait_ms=%llu/%llu published_kb=%llu chunks_pub=%llu gs_q27=%llu/%llu age_us=%llu/%llu exec_max_us=%llu gs_idle_ms=%llu pubwait_max_ms=%llu mem_mb=%llu/%llu temp_c=%d/%d temp_rc=0x%x/0x%x audio ready=%d sub_frames=%llu dropped_nostream=%llu play_calls=%llu %s",
                          static_cast<unsigned long long>(heartbeatTick),
                          static_cast<unsigned long long>(hbVsyncNow),
                          static_cast<unsigned long long>(hbVsyncDelta),
                          static_cast<unsigned long long>(hbVsyncRate10 / 10u),
                          static_cast<unsigned long long>(hbVsyncRate10 % 10u),
                          m_debugPc.load(std::memory_order_relaxed),
                          m_debugRa.load(std::memory_order_relaxed),
                          m_debugSp.load(std::memory_order_relaxed),
                          m_debugGp.load(std::memory_order_relaxed),
                          gameThreadFinished.load(std::memory_order_acquire) ? 1 : 0,
                          static_cast<unsigned long long>(hbSnapshot.threads.size()),
                          static_cast<unsigned long long>(m_memory.dmaStartCount()),
                          static_cast<unsigned long long>(m_memory.gifCopyCount()),
                          static_cast<unsigned long long>(m_memory.gsWriteCount()),
                          static_cast<unsigned long long>(m_memory.vifWriteCount()),
                          static_cast<unsigned long long>(hbGs.dispfb1),
                          static_cast<unsigned long long>(hbGs.display1),
                          static_cast<unsigned long long>(hbGs.dispfb2),
                          static_cast<unsigned long long>(hbGs.display2),
                          static_cast<unsigned long long>(hbGs.pmode),
                          gsThreaded ? 1 : 0,
                          gsWorkerStarted ? 1 : 0,
                          static_cast<unsigned long long>(gsPending),
                          static_cast<unsigned long long>(gsCompleted),
                          static_cast<unsigned long long>(cdReadOkCount()),
                          static_cast<unsigned long long>(cdReadFailCount()),
                          static_cast<unsigned long long>(hbWait10 / 10u),
                          static_cast<unsigned long long>(hbWait10 % 10u),
                          static_cast<unsigned long long>(hbUp10 / 10u),
                          static_cast<unsigned long long>(hbUp10 % 10u),
                          static_cast<unsigned long long>(hbBlit10 / 10u),
                          static_cast<unsigned long long>(hbBlit10 % 10u),
                          static_cast<unsigned long long>(hbProfLoops),
                          static_cast<unsigned long long>(hbGswPct),
                          static_cast<unsigned long long>(hbBandWait10 / 10u),
                          static_cast<unsigned long long>(hbBandWait10 % 10u),
                          static_cast<unsigned long long>(hbBandIdle10 / 10u),
                          static_cast<unsigned long long>(hbBandIdle10 % 10u),
                          hbMtvu.active ? 1 : 0,
                          static_cast<unsigned long long>(hbVuPct),
                          static_cast<unsigned long long>(hbGifPct),
                          static_cast<unsigned long long>(hbEeSyncPct),
                          static_cast<unsigned long long>(ps2xVuFmacLongDoubleFallbacks()),
                          hbCpuMhz, hbMemMhz, hbGpuMhz, hbAppletType, hbVu.vuCore,
                          hbVu.samplerEnabled ? 1 : 0, hbVu.schedNew ? "new" : "old",
                          hbVu.lazyFlags ? 1 : 0, hbVu.flagGateEnabled ? 1 : 0,
                          static_cast<unsigned long long>(hbWallMs),
                          static_cast<unsigned long long>(hbMainTickMs), hbMainCore,
                          static_cast<unsigned long long>(hbVuTickMs),
                          static_cast<unsigned long long>(hbIdleMs[0]),
                          static_cast<unsigned long long>(hbIdleMs[1]),
                          static_cast<unsigned long long>(hbIdleMs[2]),
                          static_cast<unsigned long long>(hbEeTickMs), hbMtvu.eeCore,
                          static_cast<unsigned long long>(hbGifTickMs), hbMtvu.gifCore,
                          static_cast<unsigned long long>(hbMtvu.gifQueueDepth),
                          static_cast<unsigned long long>(hbMtvu.gifQueueMax),
                          static_cast<unsigned long long>(hbMtvu.gifQueuedBytes / 1024u),
                          static_cast<unsigned long long>(hbMtvu.vuQueueDepth),
                          static_cast<unsigned long long>(hbMtvu.vuQueueMax),
                          static_cast<unsigned long long>(hbGifAgeAvgUs),
                          static_cast<unsigned long long>(hbMtvu.gifChunkAgeMaxUs),
                          static_cast<unsigned long long>(hbGifBlockMs),
                          static_cast<unsigned long long>(hbEnqBlockMs),
                          static_cast<unsigned long long>(hbSyncVuMs),
                          static_cast<unsigned long long>(hbSyncGifMs),
                          static_cast<unsigned long long>(hbDChunks),
                          static_cast<unsigned long long>(hbDJobs),
                          static_cast<unsigned long long>(hbMtvu.gifWaitTimeouts),
                          static_cast<unsigned long long>(hbMtvu.gifStallReplays),
                          hbIdleRc[0], hbIdleRc[1], hbIdleRc[2],
                          static_cast<long long>(hbIdlePct[0]), static_cast<long long>(hbIdlePct[1]),
                          static_cast<long long>(hbIdlePct[2]), static_cast<long long>(hbIdlePct[3]),
                          hbPresent.asyncEnabled ? 1 : 0,
                          static_cast<unsigned long long>(hbPresent.asyncEnqueued),
                          static_cast<unsigned long long>(hbPresent.asyncCoalesced),
                          static_cast<unsigned long long>(hbPresent.syncEnqueued),
                          hbPresent.publishBytes / 1024u,
                          static_cast<unsigned long long>(hbPresent.publishWaitUs / 1000u),
                          static_cast<unsigned long long>(hbPresent.publishWaits),
                          static_cast<unsigned long long>(hbPresent.publishedBytes / 1024u),
                          static_cast<unsigned long long>(hbPresent.publishedChunks),
                          static_cast<unsigned long long>(hbPresent.pendingChunks),
                          static_cast<unsigned long long>(hbPresent.queueDepthMax),
                          static_cast<unsigned long long>(hbPresent.chunkAgeUs),
                          static_cast<unsigned long long>(hbPresent.chunkAgeMaxUs),
                          static_cast<unsigned long long>(hbPresent.execMaxUs),
                          static_cast<unsigned long long>(hbPresent.workerIdleUs / 1000u),
                          static_cast<unsigned long long>(hbPresent.publishWaitMaxUs / 1000u),
                          // rt22 log completo: memoria do processo
                          // + temperatura SoC/PCB (ts, 1x/janela;
                          // falha = -1 + Result, nunca inventado).
                          // Audio: contadores vivem no backend
                          // (stats env-gated); sem acesso aqui,
                          // nao inventar -- ver relatorio rt22.
                          [] {
                            u64 v = 0;
                            return R_SUCCEEDED(svcGetInfo(
                                &v, InfoType_UsedMemorySize,
                                CUR_PROCESS_HANDLE, 0))
                                ? static_cast<unsigned long long>(
                                      v / (1024u * 1024u))
                                : 0ull;
                          }(),
                          [] {
                            u64 v = 0;
                            return R_SUCCEEDED(svcGetInfo(
                                &v, InfoType_TotalMemorySize,
                                CUR_PROCESS_HANDLE, 0))
                                ? static_cast<unsigned long long>(
                                      v / (1024u * 1024u))
                                : 0ull;
                          }(),
                          [] {
                            static bool tsReady = false;
                            if (!tsReady)
                              tsReady = R_SUCCEEDED(tsInitialize());
                            s32 t = -1;
                            if (tsReady)
                              (void)tsGetTemperature(
                                  TsLocation_External, &t);
                            return static_cast<int>(t);
                          }(),
                          [] {
                            s32 t = -1;
                            (void)tsGetTemperature(
                                TsLocation_Internal, &t);
                            return static_cast<int>(t);
                          }(),
                          [] {
                            s32 t = 0;
                            return static_cast<unsigned>(
                                tsGetTemperature(
                                    TsLocation_External, &t));
                          }(),
                          [] {
                            s32 t = 0;
                            return static_cast<unsigned>(
                                tsGetTemperature(
                                    TsLocation_Internal, &t));
                          }(),
                          m_audioBackend.audioReady() ? 1 : 0,
                          static_cast<unsigned long long>(hbAudioSub),
                          static_cast<unsigned long long>(hbAudioDrop),
                          static_cast<unsigned long long>(hbAudioPlay),
                          [] {
                            static thread_local char rt71Buf[1024]; // rt73 +rt73audio
                            ps2xRt71AudioDiag(rt71Buf, sizeof(rt71Buf));
                            return rt71Buf;
                          }());
            urban::log::write(urban::log::Category::Run, urban::log::Level::Info, hbLine);
        }
        // v10: FPS overlay rate — push 1x/s (two-slot ~2s window). Checked
        // every loop iteration, so in practice it fires once per host-loop
        // pass (the loop itself runs ~1x per 2.5s on the title screen).
        if (heartbeatNow - rateTimeLast >= std::chrono::seconds(1))
        {
            rateVsyncPrev = rateVsyncLast;
            rateTimePrev = rateTimeLast;
            rateVsyncLast = eeScheduler().currentVSyncTick();
            rateTimeLast = heartbeatNow;
            const int64_t rateIntervalUs = std::chrono::duration_cast<std::chrono::microseconds>(rateTimeLast - rateTimePrev).count();
            const uint64_t rateDelta = rateVsyncLast >= rateVsyncPrev ? rateVsyncLast - rateVsyncPrev : 0u;
            const uint32_t rate10 = rateIntervalUs > 0 ? static_cast<uint32_t>((rateDelta * 10000000u) / static_cast<uint64_t>(rateIntervalUs)) : 0u;
            ps2_switch_present::setVsyncRate(rate10);
        }
#else
        if (IsWindowMinimized())
        {
            PollInputEvents();
            ps2_host_input::sample();
            if (WindowShouldClose())
            {
                requestStop();
                break;
            }
            WaitTime(1.0 / 120.0);
            continue;
        }
#endif
        PS2_IF_AGRESSIVE_LOGS({
            tick++;
            if ((tick % 120) == 0)
            {
                uint64_t curDma = m_memory.dmaStartCount();
                uint64_t curGif = m_memory.gifCopyCount();
                uint64_t curGs = m_memory.gsWriteCount();
                uint64_t curVif = m_memory.vifWriteCount();
                const GSRegisters &gs = m_memory.gs();
                const uint32_t dbgPc = m_debugPc.load(std::memory_order_relaxed);
                const uint32_t dbgRa = m_debugRa.load(std::memory_order_relaxed);
                const uint32_t dbgSp = m_debugSp.load(std::memory_order_relaxed);
                const uint32_t dbgGp = m_debugGp.load(std::memory_order_relaxed);
                const auto eeSnapshot = m_eeScheduler->snapshot();

                RUNTIME_LOG("[run:tick] tick=" << tick
                                               << " pc=0x" << std::hex << dbgPc
                                               << " ra=0x" << dbgRa
                                               << " sp=0x" << dbgSp
                                               << " gp=0x" << dbgGp
                                               << " dispfb1=0x" << gs.dispfb1
                                               << " display1=0x" << gs.display1
                                               << std::dec
                                               << " activeThreads=" << eeSnapshot.threads.size()
                                               << " dma=" << curDma
                                               << " gif=" << curGif
                                               << " gsw=" << curGs
                                               << " vif=" << curVif
                                               << std::endl);

            }
        });
        if (ps2_host_display::presentSyncEnabled())
        {
            static uint64_t lastPresentedField = 0u;
            const auto waitStart = std::chrono::steady_clock::now();
            while (eeScheduler().currentVSyncTick() == lastPresentedField && !isStopRequested() &&
                   std::chrono::steady_clock::now() - waitStart < std::chrono::milliseconds(50))
                std::this_thread::sleep_for(std::chrono::microseconds(250));
            lastPresentedField = eeScheduler().currentVSyncTick();
#if defined(PLATFORM_SWITCH)
            // v10: time the presentSync wait (host idle waiting for the EE).
            profWaitUs += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - waitStart).count());
#endif
        }
        ps2_host_display::updateWindowAspect();

        // rt31 missao2 loading: instrumentacao minima isolada.
        // Observa (present loop, ~16 ms) quando gif/dma param de
        // avancar com present vivo; pc/ra sao do thread rodando na
        // ultima observacao de avanco (refresh 1x/s, rotulado obs,
        // NAO e o submitter exato). GIF congelado >=5 s emite
        // hang-diag rt32-load curto a cada 5 s nomeando a espera
        // candidata (flag B/CRI/invocacao id1/audio) a partir dos
        // campos lidos -- sem mudar comportamento, HUD, watchdog,
        // held ou fallback.
        {
            static uint64_t rt32LastGif = 0u, rt32LastDma = 0u;
            static auto rt32LastAdvance = presentStart;
            static auto rt32LastObs = presentStart;
            static auto rt32LastShort = presentStart;
            static uint32_t rt32ObsPc = 0u, rt32ObsRa = 0u;
            static int rt32ObsThread = -1;
            // rt37 quit/missao2 observe: produtor ABA por transicao
            // amostrada no present (leitura, NUNCA escrita). Registra
            // ultimo set/clear observado com pc/ra do thread rodando.
            static int rt37AbaPrev = -1;
            static uint64_t rt37AbaSets = 0u, rt37AbaClears = 0u;
            static uint32_t rt37SetPc = 0u, rt37SetRa = 0u;
            static uint32_t rt37ClearPc = 0u, rt37ClearRa = 0u;
            static int rt37SetThread = -1, rt37ClearThread = -1;
            // rt40 quit/missao2: idade da ultima transicao ABA e
            // transicoes AC9 amostradas (leitura, NUNCA escrita).
            // Estatico guest: 0x10c680 limpa ABA+gs6A se AC9==0 e
            // seta ABA+ACA+gs6A se AC9!=0; handler 0x10bc38 so
            // seta ABA se gs6A!=0; AC9=1 e guarda transitoria de
            // 0x122378 durante submit 0x121b90.
            static auto rt40AbaLastTrans = presentStart;
            static int rt40Ac9Prev = -1;
            static uint64_t rt40Ac9Trans = 0u;
            {
                const uint8_t *rt37Rdram = m_memory.getRDRAM();
                const int rt37Aba = rt37Rdram ? rt37Rdram[0x35A27Au] : -1;
                const int rt40Ac9 = rt37Rdram ? rt37Rdram[0x35A289u] : -1;
                if (rt40Ac9 >= 0 && rt40Ac9Prev >= 0 && rt40Ac9 != rt40Ac9Prev)
                    ++rt40Ac9Trans;
                if (rt40Ac9 >= 0) rt40Ac9Prev = rt40Ac9;
                if (rt37Aba >= 0 && rt37AbaPrev >= 0 && rt37Aba != rt37AbaPrev)
                    rt40AbaLastTrans = presentStart;
                if (rt37Aba >= 0 && rt37AbaPrev >= 0 && rt37Aba != rt37AbaPrev)
                {
                    const auto rt37Snap = eeScheduler().snapshot();
                    uint32_t rt37Pc = 0u, rt37Ra = 0u;
                    for (const auto &th : rt37Snap.threads)
                        if (th.id == rt37Snap.runningThreadId) { rt37Pc = th.pc; rt37Ra = th.ra; }
                    // rt68 quit1/3: ABA set/clear no ring com
                    // pc/gs6a/sem da thread rodando (leitura).
                    {
                        uint32_t gs6a = 0, semWait = 0;
                        if (rt37Rdram)
                            gs6a = uint32_t(rt37Rdram[0x930F6Au]) |
                                   (uint32_t(rt37Rdram[0x930F6Bu]) << 8);
                        for (const auto &th : rt37Snap.threads)
                            if (th.id == rt37Snap.runningThreadId)
                                semWait = uint32_t(th.waitId);
                        ps2xRt68TracePush(
                            rt37Aba != 0 ? 5u : 6u,
                            uint32_t(rt37Aba), rt37Pc, gs6a,
                            semWait, 0);
                        // rt70: escritor ABA amostrado com
                        // pc/ra/thread/gs6a/siglblid no ring de
                        // transicao (sobrevive ao submit spam).
                        ps2xRt70TracePush(
                            rt37Aba != 0 ? ur::gs::rt70::kAbaSet
                                         : ur::gs::rt70::kAbaClear,
                            uint32_t(rt37Aba), rt37Pc, rt37Ra,
                            (gs6a << 16) |
                                uint32_t(rt37Snap.runningThreadId &
                                         0xFFFF));
                    }
                    if (rt37AbaPrev == 0 && rt37Aba != 0)
                    { ++rt37AbaSets; rt37SetPc = rt37Pc; rt37SetRa = rt37Ra; rt37SetThread = rt37Snap.runningThreadId; }
                    if (rt37AbaPrev != 0 && rt37Aba == 0)
                    { ++rt37AbaClears; rt37ClearPc = rt37Pc; rt37ClearRa = rt37Ra; rt37ClearThread = rt37Snap.runningThreadId; }
                    // rt76: quem setou/limpou ABA amostrado no
                    // anel breadcrumb + ledger do produtor
                    // (leitura; ABA nunca escrita aqui).
                    rt76Crumb(rt37Aba != 0
                                  ? ur::gs::rt76::Crumb::AbaSet
                                  : ur::gs::rt76::Crumb::AbaClear,
                              rt37Pc,
                              static_cast<uint32_t>(
                                  rt37Snap.runningThreadId),
                              false);
                    if (rt37Aba != 0)
                        rt76NoteProducer(
                            ur::gs::rt76::Producer::GsHandlerFlagB);
                }
                if (rt37Aba >= 0) rt37AbaPrev = rt37Aba;
            }
            ps2xRt69FlushDeferredDmac(m_memory); // rt69
            // rt73 audio: parcial stale sai padded (present
            // loop, checagem barata com mutex do audout).
            {
                static auto rt73LastAudioFlush = presentStart;
                if (PresentClock::now() - rt73LastAudioFlush >=
                    std::chrono::milliseconds(250))
                {
                    rt73LastAudioFlush = PresentClock::now();
                    g_rt71AudioOut.flush_if_stale();
                }
            }
            const auto rt32Now = PresentClock::now();
            const uint64_t rt32Gif = m_memory.gifCopyCount();
            const uint64_t rt32Dma = m_memory.dmaStartCount();
            // rt68 quit2: idade do GIF separada; DMA de outro
            // canal avancando nao mascara GIF congelado (a
            // rt67 resetava a idade com gif OU dma e o
            // watchdog/hang-diag podia nunca disparar).
            static auto rt68LastGifAdvance = presentStart;
            static auto rt68LastDmaAdvance = presentStart;
            if (rt32Gif != rt32LastGif)
                rt68LastGifAdvance = rt32Now;
            if (rt32Dma != rt32LastDma)
                rt68LastDmaAdvance = rt32Now;
            if (rt32Gif != rt32LastGif || rt32Dma != rt32LastDma)
            {
                rt32LastGif = rt32Gif;
                rt32LastDma = rt32Dma;
                rt32LastAdvance = rt32Now;
                if (rt32Now - rt32LastObs >= std::chrono::seconds(1))
                {
                    rt32LastObs = rt32Now;
                    const auto snap = eeScheduler().snapshot();
                    for (const auto &th : snap.threads)
                        if (th.id == snap.runningThreadId)
                        {
                            rt32ObsPc = th.pc;
                            rt32ObsRa = th.ra;
                            rt32ObsThread = th.id;
                        }
                }
            }
            const int64_t rt32AgeS = std::chrono::duration_cast<std::chrono::seconds>(
                                         rt32Now - rt68LastGifAdvance)
                                         .count();
            const int64_t rt68DmaAgeS =
                std::chrono::duration_cast<std::chrono::seconds>(
                    rt32Now - rt68LastDmaAdvance)
                    .count();
            // rt70 frente B: amostrador de freeze (so leitura).
            // GIF parado >=2 s: a cada 50 ms amostra pc/ra da
            // thread rodando + id1 (histograma: onde o EE passa
            // o tempo esperando) e variaveis guest vigiadas
            // (flags ABA, gsStruct, CRI, entradas SIF: mudou ou
            // parou, e quando). Episodio zera quando o GIF volta
            // a avancar. Nao toca estado guest nem watchdog.
            static ur::gs::rt70::PcHistogram<> rt70Hist;
            static ur::gs::rt70::WatchTable<> rt70Watch;
            static bool rt70Episode = false;
            static uint64_t rt70PrevGif = 0u;
            static auto rt70LastSample = presentStart;
            if (rt32Gif != rt70PrevGif)
            {
                rt70PrevGif = rt32Gif;
                if (rt70Episode)
                {
                    rt70Episode = false;
                    rt70Hist.reset();
                    rt70Watch.reset();
                    ps2xRt71ClearFreezeRing(); // rt71
                    // rt76 breadcrumb critico: GIF voltou
                    // (transicao filme/menu/quit nomeada).
                    rt76Crumb(ur::gs::rt76::Crumb::GifResume,
                              static_cast<uint32_t>(rt32Gif),
                              m_memory.getRDRAM()
                                  ? m_memory.getRDRAM()[0x35A27Au]
                                  : 0u,
                              false);
                }
            }
            if (rt32AgeS >= 2 &&
                rt32Now - rt70LastSample >=
                    std::chrono::milliseconds(50))
            {
                rt70LastSample = rt32Now;
                if (!rt70Episode)
                {
                    rt70Episode = true;
                    // rt76 breadcrumb critico: GIF congelou
                    // >=2 s (ultimo ponto antes de corte).
                    rt76Crumb(ur::gs::rt76::Crumb::GifFreeze,
                              static_cast<uint32_t>(rt32AgeS),
                              m_memory.getRDRAM()
                                  ? m_memory.getRDRAM()[0x35A27Au]
                                  : 0u,
                              true);
                    ps2xRt71FreezeRing(); // rt71 snapshot transicao
                    ps2xRt70TracePush(ur::gs::rt70::kFreezeMark,
                                      uint32_t(rt32AgeS), (m_memory.getRDRAM() ? m_memory.getRDRAM()[0x35A27Au] : 0u),
                                      0, 0);
                }
                const auto rt70Snap = eeScheduler().snapshot();
                for (const auto &th : rt70Snap.threads)
                    if (th.id == rt70Snap.runningThreadId || th.id == 1)
                        rt70Hist.sample(th.id, th.pc, th.ra);
                const uint8_t *rt70Rd = m_memory.getRDRAM();
                auto rt70U32 = [rt70Rd](uint32_t addr) {
                    uint32_t v = 0;
                    if (rt70Rd && addr <= PS2_RAM_SIZE - sizeof(v))
                        std::memcpy(&v, rt70Rd + addr, sizeof(v));
                    return v;
                };
                const uint64_t rt70Ms = rt69NowMs();
                static const uint32_t kRt70Watch[] = {
                    0x35A278u,  // AB9/ABA/AC8/AC9 bytes
                    0x35A28Au,  // ACA..
                    0x35A2A0u, 0x35A2A4u,
                    0x930F6Au,  // gs6a..
                    0x930F74u, 0x930F7Cu,
                    0x682DC8u, 0x682DD0u, 0x682D14u, 0x682E2Cu,
                };
                for (uint32_t addr : kRt70Watch)
                    rt70Watch.observe(addr, rt70U32(addr), rt70Ms);
                for (uint32_t i = 0; i < 8u; ++i)
                    rt70Watch.observe(0x6AAD0u + i * 0x40u + 0x10u,
                                      rt70U32(0x6AAD0u + i * 0x40u +
                                              0x10u),
                                      rt70Ms); // SIF pend
                for (uint32_t i = 0; i < 4u; ++i)
                    rt70Watch.observe(0x6AAD0u + i * 0x40u + 0x38u,
                                      rt70U32(0x6AAD0u + i * 0x40u +
                                              0x38u),
                                      rt70Ms); // SIF tot
            }

            // rt68 quit/missao2 watchdog de release SEPARADO do
            // hang-diag: gif/dma congelados >=1 s, no maximo
            // 1x/s (antes so dentro do hang-diag, >=5 s e a
            // cada 5 s). Fila SIGNAL/FINISH ou stall GIF com
            // CSR/handler livres = release perdido; solta na
            // ordem, sem escrever ABA nem fabricar evento.
            // Rede de seguranca, nao correcao declarada: log
            // rt61b zjw2 tinha fila vazia (watchdog_release=0,
            // sigQueue=0, stall inativo) e o guest parou de
            // submeter -- nada p/ soltar. Contadores cumulativos
            // rt68quit(watchdog_sig/watchdog_stall/reassert/wake)
            // no hang-diag. Rt63 soma ao release: (1) re-disparo
            // por nivel CSR SIGNAL/FINISH pendente (borda perdida
            // com handler desabilitado nao re-dispara ao
            // reabilitar; hardware e nivel) e (2) wake EE
            // garantido: postEvent ExternalWake tipo unico
            // 0x52543334 ('RT68', nao casa espera guest nenhuma)
            // forca checkpointPending/processPendingEvents/
            // dispatchGsInterrupt na thread EE + wake da espera
            // flagB. Sem escrever ABA, sem fabricar
            // SIGNAL/FINISH/vsync, sem tocar estado guest.
            static uint64_t rt68WatchdogSig = 0u, rt68WatchdogStall = 0u;
            static uint64_t rt68WatchdogReassert = 0u, rt68WatchdogWake = 0u;
            static uint64_t rt68WatchdogVsint = 0u;  // rt68 quit residuo
            static uint64_t rt68WatchdogCdWake = 0u;  // rt68 culpado7 CD stream
            static uint64_t rt68VsintMaskedSkip = 0u;
            static uint64_t rt68WakeNoSourceSkip = 0u;
            static uint64_t rt68CdNoStreamSkip = 0u;
            static uint64_t rt68CdNotPausedSkip = 0u;
            static auto rt68LastWatchdog = presentStart;
            if (rt32AgeS >= 1 &&
                rt32Now - rt68LastWatchdog >= std::chrono::seconds(1))
            {
                rt68LastWatchdog = rt32Now;
                // rt73 ring transicao: congela ja no 1o sinal
                // (>=1 s), sem sobrescrever episodio; rt72
                // esperava >=2 s e a transicao podia sair.
                ps2xRt73FreezeRingEarly();
                const uint64_t sigReleased =
                    ps2xGsReleaseQueuedIfUnblocked(m_memory.gs());
                rt68WatchdogSig += sigReleased;
                const uint64_t cdState = ps2xCdQuitWakeState();
                const uint64_t cdWoke = cdState == 1u ? 1u : 0u;
                if (cdState == 0u) ++rt68CdNoStreamSkip;
                if (cdState == 2u) ++rt68CdNotPausedSkip;
                rt68WatchdogCdWake += cdWoke;  // rt68 titulo/CRI
                if (cdWoke)
                {
                    ps2xRt68TracePush(12u, uint32_t(cdWoke), 0, 0,
                                      0, uint32_t(rt68WatchdogWake));
                    ps2xRt70TracePush(ur::gs::rt70::kCdWake,
                                      uint32_t(cdWoke), 0, 0,
                                      uint32_t(rt68WatchdogWake));
                }
                const bool stallRel = ps2xGsStallNeedsRelease();
                if (stallRel) { ++rt68WatchdogStall; ps2xGsReleaseStall(); }
                const uint64_t reasserted =
                    ps2xGsReassertPendingInterrupt(m_memory.gs());
                if (reasserted != 0u)
                    ++rt68WatchdogReassert;
                // rt68 quit5/6: wake so com fonte existente
                // (CSR pendente desmascarado, fila, stall,
                // release, CD); sem fonte = skip contado, sem
                // signal/wait fabricado (iv95 wake9 sem efeito).
                const uint64_t csrNow = m_memory.gs().csr.load(
                    std::memory_order_acquire);
                const uint64_t imrNow = m_memory.gs().imr;
                // rt68 quit1/4: IMR mascara CSR nos bits8-12.
                const bool sourceExists =
                    (csrNow & ~((imrNow >> 8u) & 0x1Fu) & 0x1Fu) != 0u ||
                    ps2xGsSignalQueuePending2() || stallRel ||
                    sigReleased != 0u || cdWoke != 0u ||
                    reasserted != 0u;
                if (sourceExists) {
                    eeScheduler().postEvent(EeEvent{EeEventType::ExternalWake, 0x52543635u, rt68WatchdogWake});
                    ps2xEeFlagBWake();
                    ++rt68WatchdogWake;
                    ps2xRt68TracePush(
                        7u, uint32_t(csrNow & 0xFu), 0, 0, 0,
                        uint32_t(rt68WatchdogWake));
                    ps2xRt70TracePush(ur::gs::rt70::kWake,
                                      uint32_t(csrNow & 0xFu), 0, 0,
                                      uint32_t(rt68WatchdogWake));
                } else {
                    ++rt68WakeNoSourceSkip;
                }
                // rt68 quit residuo (log rt63: wake=49 sem efeito,
                // reassert=0, fila vazia, CSR 0x4108/0x6108 bit3
                // VSINT pendente alternando, CD avancando, sem3
                // wait1, thread4 rodando pri1, id1 ready inv1):
                // VSINT e nivel no hardware; pendente no CSR =
                // re-disparo/wake EE extra nomeado, sem fabricar
                // vsync/SIGNAL/FINISH e sem escrever ABA.
                // rt68 quit4: vsint so desmascarado (IMR bit11;
                // imr=0x7c00 do z40v mascara VSINT).
                if ((csrNow & 0x8u) != 0u &&
                    (imrNow & 0x800u) == 0u)
                {
                    ++rt68WatchdogVsint;
                    eeScheduler().postEvent(EeEvent{
                        EeEventType::ExternalWake, 0x52543636u,
                        rt68WatchdogVsint});
                    ps2xEeFlagBWake();
                    ps2xRt68TracePush(
                        11u, uint32_t(imrNow), 0, 0, 0,
                        uint32_t(rt68WatchdogVsint));
                    ps2xRt70TracePush(ur::gs::rt70::kVsint,
                                      uint32_t(imrNow), 0, 0,
                                      uint32_t(rt68WatchdogVsint));
                } else if ((csrNow & 0x8u) != 0u) {
                    ++rt68VsintMaskedSkip;
                }
            }
            if (rt32AgeS >= 5 &&
                rt32Now - rt32LastShort >= std::chrono::seconds(5))
            {
                rt32LastShort = rt32Now;
                const uint8_t *rdram = m_memory.getRDRAM();
                auto guestU32 = [rdram](uint32_t addr) {
                    uint32_t v = 0;
                    if (rdram && addr <= PS2_RAM_SIZE - sizeof(v))
                        std::memcpy(&v, rdram + addr, sizeof(v));
                    return v;
                };
                const unsigned ab9 = rdram ? rdram[0x35A279u] : 0u;
                const unsigned flagB = rdram ? rdram[0x35A27Au] : 0u; // ABA: flag B real (handler GS 0x10bc38 seta); AB9 e byte vizinho, nao a flag
                const int cri2e2c = static_cast<int>(guestU32(0x682E2Cu));
                const auto snap = eeScheduler().snapshot();
                int id1St = -1;
                uint32_t id1Inv = 0u, id1Pc = 0u, id1Ra = 0u;
                uint32_t runPc = 0u, runRa = 0u;
                for (const auto &th : snap.threads)
                {
                    if (th.id == 1)
                    {
                        id1St = static_cast<int>(th.status);
                        id1Inv = th.invocationDepth;
                        id1Pc = th.pc;
                        id1Ra = th.ra;
                    }
                    if (th.id == snap.runningThreadId)
                    {
                        runPc = th.pc;
                        runRa = th.ra;
                    }
                }
                char gsDiag[4096], audioDiag[1024]; // rt70 audio idades
                char stallDiag[256], cdDiag[1024], schedDiag[512];
                char ioDiag[512], ringDiag[2048];
                char sifDiag70[1024], rt70Diag[8192], iopDiag70[2048]; // rt76 +rt76sif/iop
                char rt73QuitDiag[512]; // rt73 causas
                char rt74QuitDiag[512]; // rt74 causas
                char rt75QuitDiag[512]; // rt75 causas
                char rt76QuitDiag[1024]; // rt76 produtor/orfao
                char freezeDiag[4096] = "";
                ps2xGsHangDiag(gsDiag, sizeof(gsDiag));
                ps2xRt68TraceDiag(ringDiag, sizeof(ringDiag));
                ps2xHangDiagIo(m_memory, ioDiag, sizeof(ioDiag));
                // rt70: SIF/IOP no hang de 5 s (antes so no census
                // de 30 s) + dual ring/cadeias + freeze amostrado.
                ps2xSifDmaHangDiag(sifDiag70, sizeof(sifDiag70));
                ps2xRt70Diag(rt70Diag, sizeof(rt70Diag));
                ps2x::iop::rt70IopDiag(iopDiag70, sizeof(iopDiag70));
                ps2xRt73QuitDiag(rt73QuitDiag, sizeof(rt73QuitDiag));
                ps2xRt74QuitDiag(rt74QuitDiag, sizeof(rt74QuitDiag));
                ps2xRt75QuitDiag(rt75QuitDiag, sizeof(rt75QuitDiag));
                {
                    const uint64_t now70 = rt69NowMs();
                    int used70 = std::snprintf(
                        freezeDiag, sizeof(freezeDiag),
                        "hist_total=%llu hist_ovf=%llu top[",
                        static_cast<unsigned long long>(rt70Hist.total),
                        static_cast<unsigned long long>(
                            rt70Hist.overflow));
                    ur::gs::rt70::PcHistogram<>::Slot top70[8];
                    const size_t nTop70 = rt70Hist.top(top70, 8);
                    for (size_t i = 0; i < nTop70 && used70 > 0 &&
                         static_cast<size_t>(used70) <
                             sizeof(freezeDiag) - 128u; ++i)
                        used70 += std::snprintf(
                            freezeDiag + used70,
                            sizeof(freezeDiag) -
                                static_cast<size_t>(used70),
                            "th%d:pc0x%x/ra0x%x/n%u/insn0x%x/prev0x%x ",
                            top70[i].thread, top70[i].pc, top70[i].ra,
                            top70[i].count,
                            guestU32(top70[i].pc & ~3u),
                            guestU32((top70[i].pc & ~3u) - 4u));
                    if (used70 > 0 &&
                        static_cast<size_t>(used70) <
                            sizeof(freezeDiag) - 64u)
                        used70 += std::snprintf(
                            freezeDiag + used70,
                            sizeof(freezeDiag) -
                                static_cast<size_t>(used70),
                            "] run_insn0x%x run_prev0x%x ra_call0x%x "
                            "id1_insn0x%x watch[",
                            guestU32(runPc & ~3u),
                            guestU32((runPc & ~3u) - 4u),
                            guestU32((runRa & ~3u) - 8u),
                            guestU32(id1Pc & ~3u));
                    for (const auto &e : rt70Watch.entries)
                    {
                        if (!e.seen || used70 <= 0 ||
                            static_cast<size_t>(used70) >=
                                sizeof(freezeDiag) - 96u)
                            continue;
                        used70 += std::snprintf(
                            freezeDiag + used70,
                            sizeof(freezeDiag) -
                                static_cast<size_t>(used70),
                            "0x%x=0x%x/chg%llu/age%llums ",
                            e.addr, e.value,
                            static_cast<unsigned long long>(e.changes),
                            static_cast<unsigned long long>(
                                now70 >= e.last_change_ms
                                    ? now70 - e.last_change_ms
                                    : 0u));
                    }
                    uint32_t runSp70 = 0, id1Sp70 = 0;
                    for (const auto &th : snap.threads)
                    {
                        if (th.id == snap.runningThreadId)
                            runSp70 = th.sp;
                        if (th.id == 1) id1Sp70 = th.sp;
                    }
                    if (used70 > 0 &&
                        static_cast<size_t>(used70) <
                            sizeof(freezeDiag) - 64u)
                        used70 += std::snprintf(
                            freezeDiag + used70,
                            sizeof(freezeDiag) -
                                static_cast<size_t>(used70),
                            "] stack_run0x%x[", runSp70);
                    for (uint32_t i = 0; i < 8u && used70 > 0 &&
                         static_cast<size_t>(used70) <
                             sizeof(freezeDiag) - 32u; ++i)
                        used70 += std::snprintf(
                            freezeDiag + used70,
                            sizeof(freezeDiag) -
                                static_cast<size_t>(used70),
                            "0x%x ", guestU32(runSp70 + i * 4u));
                    if (used70 > 0 &&
                        static_cast<size_t>(used70) <
                            sizeof(freezeDiag) - 64u)
                        used70 += std::snprintf(
                            freezeDiag + used70,
                            sizeof(freezeDiag) -
                                static_cast<size_t>(used70),
                            "] stack_id1_0x%x[", id1Sp70);
                    for (uint32_t i = 0; i < 8u && used70 > 0 &&
                         static_cast<size_t>(used70) <
                             sizeof(freezeDiag) - 32u; ++i)
                        used70 += std::snprintf(
                            freezeDiag + used70,
                            sizeof(freezeDiag) -
                                static_cast<size_t>(used70),
                            "0x%x ", guestU32(id1Sp70 + i * 4u));
                    if (used70 > 0 &&
                        static_cast<size_t>(used70) <
                            sizeof(freezeDiag) - 4u)
                        std::snprintf(freezeDiag + used70,
                                      sizeof(freezeDiag) -
                                          static_cast<size_t>(used70),
                                      "]");
                }
                // rt68: spin vs progresso entre linhas de 5s.
                static uint32_t rt68PrevRunPc = 0u, rt68PrevId1Pc = 0u;
                static uint64_t rt68SamePcLines = 0u;
                if (runPc == rt68PrevRunPc && id1Pc == rt68PrevId1Pc &&
                    runPc != 0u)
                    ++rt68SamePcLines;
                else
                    rt68SamePcLines = 0u;
                rt68PrevRunPc = runPc;
                rt68PrevId1Pc = id1Pc;
                ps2xGsStallDiag(stallDiag, sizeof(stallDiag));
                ps2xCdHangDiag(cdDiag, sizeof(cdDiag));
                eeScheduler().hangDiag(schedDiag, sizeof(schedDiag));
                ps2_stubs::audioHangDiag(audioDiag, sizeof(audioDiag));
                const char *waitCandidate =
                    flagB == 0u ? "flagB_clear_no_producer_gif_frozen"
                    : cri2e2c != 0 ? "cri_stream_flag_gif_frozen"
                    : id1Inv != 0u ? "id1_invocation_gif_frozen"
                                   : "gif_frozen_unknown";
                char rt40Threads[1536] = "";
                {
                    size_t rt40Off = 0u;
                    for (const auto &th : snap.threads)
                    {
                        if (rt40Off >= sizeof(rt40Threads) - 64u) break;
                        const int rt40N = std::snprintf(
                            rt40Threads + rt40Off, sizeof(rt40Threads) - rt40Off,
                            "%d:st%d/wait%u/%d/inv%u/wk%u/pc0x%x/ra0x%x/sp0x%x/entry0x%x/pri%d ",
                            th.id, static_cast<int>(th.status),
                            static_cast<unsigned>(th.waitReason), th.waitId,
                            th.invocationDepth, th.wakeupCount, th.pc, th.ra, th.sp,
                            th.entry, th.currentPriority);
                        if (rt40N <= 0) break;
                        rt40Off += static_cast<size_t>(rt40N);
                    }
                }
                // rt68 diag: semaforos/eventflags do snapshot +
                // wakeupCount por thread (wk no threads[]) p/
                // nomear a espera no proximo hang (thread2 sem,
                // threads sleep, etc.) sem mudar comportamento.
                char rt68Sem[512] = "", rt68Evf[512] = "";
                {
                    size_t off = 0u;
                    for (const auto &sem : snap.semaphores)
                    {
                        if (off >= sizeof(rt68Sem) - 48u) break;
                        const int n = std::snprintf(rt68Sem + off, sizeof(rt68Sem) - off,
                                                    "%d:cnt%d/%d/wait%u ", sem.id, sem.count, sem.maxCount, sem.waiters);
                        if (n <= 0) break;
                        off += static_cast<size_t>(n);
                    }
                    off = 0u;
                    for (const auto &evf : snap.eventFlags)
                    {
                        if (off >= sizeof(rt68Evf) - 48u) break;
                        const int n = std::snprintf(rt68Evf + off, sizeof(rt68Evf) - off,
                                                    "%d:bits0x%x/wait%u ", evf.id, evf.bits, evf.waiters);
                        if (n <= 0) break;
                        off += static_cast<size_t>(n);
                    }
                }
                const long long rt40AbaAgeS = static_cast<long long>(
                    std::chrono::duration_cast<std::chrono::seconds>(
                        rt32Now - rt40AbaLastTrans).count());
                auto guestU16 = [rdram](uint32_t addr) {
                    uint16_t v = 0;
                    if (rdram && addr <= PS2_RAM_SIZE - sizeof(v))
                        std::memcpy(&v, rdram + addr, sizeof(v));
                    return v;
                };
                const uint64_t rt70SifAgeMs =
                    g_rt69SifNotify.load(std::memory_order_relaxed)
                        ? rt69NowMs() - g_rt69SifNotifyMs.load(
                                            std::memory_order_relaxed)
                        : 999999ull;
                const char *rt70Wait = ur::gs::rt70::wait_name(
                    ur::gs::rt70::classify_wait(
                        true, flagB,
                        ps2xGsSignalQueuePending2() ? 1u : 0u, false,
                        static_cast<uint32_t>(
                            m_memory.gs().csr.load(
                                std::memory_order_acquire) &
                            ~((m_memory.gs().imr >> 8u) & 0x1Fu) &
                            0x3u),
                        rt70SifAgeMs,
                        ps2x::iop::rt70IopRunAgeMs(),
                        g_rt69Rpc.load(std::memory_order_relaxed)
                            ? rt69NowMs() - g_rt69RpcMs.load(
                                                std::memory_order_relaxed)
                            : 999999ull)); // rt71 rpc stale
                {
                    // rt76 RECVX (MIT): wait orfao reportado
                    // com produtor esperado + ultimo produtor
                    // conhecido; orfao nunca libera sinal.
                    ur::gs::rt76::WaitInputs wi76;
                    wi76.flag_b = flagB;
                    wi76.gif_age_s = rt32AgeS;
                    wi76.sif_age_ms = rt70SifAgeMs;
                    wi76.rpc_age_ms =
                        g_rt69Rpc.load(std::memory_order_relaxed)
                            ? rt69NowMs() - g_rt69RpcMs.load(
                                                std::memory_order_relaxed)
                            : 999999ull;
                    wi76.iop_run_age_ms =
                        ps2x::iop::rt70IopRunAgeMs();
                    wi76.iop_queue_depth =
                        ps2x::iop::rt76IopQueueDepth();
                    wi76.defer_pending = ps2xRt76DeferPending();
                    wi76.nohandler_total =
                        ps2x::iop::rt76NoHandlerTotal();
                    wi76.aba_age_s = rt40AbaAgeS;
                    const auto verdict76 =
                        ur::gs::rt76::classify_wait(wi76);
                    const uint64_t lastProdMs76 =
                        g_rt76LastProducerMs.load(
                            std::memory_order_relaxed);
                    const char *crumbKind76 = "none";
                    uint32_t crumbA76 = 0, crumbB76 = 0;
                    uint64_t crumbTotal76 = 0, crumbAge76 = 999999;
                    {
                        std::lock_guard<std::mutex> lock76(
                            g_rt76CrumbMutex);
                        if (const auto *last76 =
                                g_rt76Crumbs.last())
                        {
                            crumbKind76 =
                                ur::gs::rt76::crumb_name(
                                    last76->kind);
                            crumbA76 = last76->a;
                            crumbB76 = last76->b;
                            crumbAge76 =
                                rt69NowMs() >= last76->ms
                                    ? rt69NowMs() - last76->ms
                                    : 0u;
                        }
                        crumbTotal76 = g_rt76Crumbs.total;
                    }
                    std::snprintf(
                        rt76QuitDiag, sizeof(rt76QuitDiag),
                        "rt76quit(expected_producer=%s "
                        "last_producer=%s last_producer_age_ms=%llu "
                        "aba_age_s=%lld aba_sets=%llu aba_clears=%llu "
                        "last_set_pc=0x%x last_set_thread=%d "
                        "defer_pending=%u iop_queue=%llu "
                        "nohandler_total=%llu) "
                        "rt76wait(orphan=%u expected=%s "
                        "last_alive=%s) "
                        "rt76crumb(last=%s a=0x%x b=%u age_ms=%llu "
                        "total=%llu)",
                        ur::gs::rt76::producer_name(
                            verdict76.expected),
                        ur::gs::rt76::producer_name(
                            static_cast<ur::gs::rt76::Producer>(
                                g_rt76LastProducer.load(
                                    std::memory_order_relaxed))),
                        static_cast<unsigned long long>(
                            lastProdMs76 &&
                                    rt69NowMs() >= lastProdMs76
                                ? rt69NowMs() - lastProdMs76
                                : 999999ull),
                        static_cast<long long>(rt40AbaAgeS),
                        static_cast<unsigned long long>(rt37AbaSets),
                        static_cast<unsigned long long>(rt37AbaClears),
                        rt37SetPc, rt37SetThread,
                        static_cast<unsigned>(wi76.defer_pending),
                        static_cast<unsigned long long>(
                            wi76.iop_queue_depth),
                        static_cast<unsigned long long>(
                            wi76.nohandler_total),
                        verdict76.orphan ? 1u : 0u,
                        ur::gs::rt76::producer_name(
                            verdict76.expected),
                        ur::gs::rt76::producer_name(
                            verdict76.last_alive),
                        crumbKind76, crumbA76, crumbB76,
                        static_cast<unsigned long long>(crumbAge76),
                        static_cast<unsigned long long>(
                            crumbTotal76));
                }
                char line[32768];  // rt70: dual ring + freeze
                std::snprintf(
                    line, sizeof(line),
                    "hang-diag rt32-load: wait_candidate=%s gif=%llu dma=%llu gif_age_s=%lld "
                    "last_gif_obs(thread=%d pc=0x%x ra=0x%x) "
                    "flags(AC8=%u AC9=%u AB9=%u ABA=%u ACA=%u) flagB=%u csr=0x%llx %s "
                    "cri(2dc8=0x%llx 2dd0=0x%llx 2d14=%d 2e2c=%d) "
                    "id1(st=%d inv=%u pc=0x%x ra=0x%x) run(thread=%d pc=0x%x ra=0x%x) "
                    "rt37aba(sets=%llu clears=%llu last_set(thread=%d pc=0x%x ra=0x%x) "
                    "last_clear(thread=%d pc=0x%x ra=0x%x)) "
                    "rt40b(aba_age_s=%lld ac9_trans=%llu ab9_signed=%d "
                    "submit_gif=%llu submit_dma=%llu handler_sig=%u handler_fin=%u "
                    "aba_sets=%llu aba_clears=%llu "
                    "gs(6a=%u 74=0x%x 7c=%u 7e=%u 7f=%u) ae0=0x%x ae4=0x%x "
                    "threads[%s]) rt68quit(watchdog_sig=%llu watchdog_stall=%llu reassert=%llu wake=%llu vsint=%llu cdwake=%llu vsint_masked_skip=%llu wake_no_source_skip=%llu) rt68quit3(gif_age_s=%lld dma_age_s=%lld cd_no_stream_skip=%llu cd_not_paused_skip=%llu) "
                    "rt68wait(imr=0x%llx siglblid=0x%llx same_pc_lines=%llu) rt68diag(sem[%s] evf[%s]) "
                    "rt70sif(notify=%llu rpc=%llu rpc_nowait=%llu notify_age_ms=%llu rpc_age_ms=%llu) rt70wait=%s %s %s %s %s %s %s %s %s %s %s %s %s %s rt70freeze(%s)",
                    waitCandidate,
                    static_cast<unsigned long long>(rt32Gif),
                    static_cast<unsigned long long>(rt32Dma),
                    static_cast<long long>(rt32AgeS),
                    rt32ObsThread, rt32ObsPc, rt32ObsRa,
                    rdram ? rdram[0x35A288u] : 0u, rdram ? rdram[0x35A289u] : 0u,
                    ab9, flagB,
                    rdram ? rdram[0x35A28Au] : 0u, flagB,
                    static_cast<unsigned long long>(
                        m_memory.gs().csr.load(std::memory_order_acquire)),
                    gsDiag,
                    static_cast<unsigned long long>(guestU32(0x682DC8u)) |
                        (static_cast<unsigned long long>(guestU32(0x682DCCu)) << 32),
                    static_cast<unsigned long long>(guestU32(0x682DD0u)) |
                        (static_cast<unsigned long long>(guestU32(0x682DD4u)) << 32),
                    static_cast<int>(guestU32(0x682D14u)), cri2e2c,
                    id1St, id1Inv, id1Pc, id1Ra,
                    snap.runningThreadId, runPc, runRa,
                    static_cast<unsigned long long>(rt37AbaSets),
                    static_cast<unsigned long long>(rt37AbaClears),
                    rt37SetThread, rt37SetPc, rt37SetRa,
                    rt37ClearThread, rt37ClearPc, rt37ClearRa,
                    rt40AbaAgeS,
                    static_cast<unsigned long long>(rt40Ac9Trans),
                    static_cast<int>(static_cast<int8_t>(ab9)),
                    static_cast<unsigned long long>(rt32Gif),
                    static_cast<unsigned long long>(rt32Dma),
                    ps2xGsSignalSerial(), ps2xGsFinishSerial(),
                    static_cast<unsigned long long>(rt37AbaSets),
                    static_cast<unsigned long long>(rt37AbaClears),
                    guestU16(0x930F6Au), guestU32(0x930F74u),
                    guestU16(0x930F7Cu),
                    rdram ? rdram[0x930F7Eu] : 0u,
                    rdram ? rdram[0x930F7Fu] : 0u,
                    guestU32(0x35A2A0u), guestU32(0x35A2A4u),
                    rt40Threads,
                    static_cast<unsigned long long>(rt68WatchdogSig),
                    static_cast<unsigned long long>(rt68WatchdogStall),
                    static_cast<unsigned long long>(rt68WatchdogReassert),
                    static_cast<unsigned long long>(rt68WatchdogWake),
                    static_cast<unsigned long long>(rt68WatchdogVsint),
                    static_cast<unsigned long long>(rt68WatchdogCdWake),
                    static_cast<unsigned long long>(rt68VsintMaskedSkip),
                    static_cast<unsigned long long>(rt68WakeNoSourceSkip),
                    static_cast<long long>(rt32AgeS),
                    static_cast<long long>(rt68DmaAgeS),
                    static_cast<unsigned long long>(rt68CdNoStreamSkip),
                    static_cast<unsigned long long>(rt68CdNotPausedSkip),
                    static_cast<unsigned long long>(m_memory.gs().imr),
                    static_cast<unsigned long long>(
                        m_memory.gs().siglblid),
                    static_cast<unsigned long long>(rt68SamePcLines),
                    rt68Sem, rt68Evf,
                    static_cast<unsigned long long>(g_rt69SifNotify.load(std::memory_order_relaxed)),
                    static_cast<unsigned long long>(g_rt69Rpc.load(std::memory_order_relaxed)),
                    static_cast<unsigned long long>(g_rt69RpcNowait.load(std::memory_order_relaxed)),
                    static_cast<unsigned long long>(rt69NowMs() - g_rt69SifNotifyMs.load(std::memory_order_relaxed)),
                    static_cast<unsigned long long>(rt69NowMs() - g_rt69RpcMs.load(std::memory_order_relaxed)),
                    rt70Wait, stallDiag, cdDiag, schedDiag, audioDiag,
                    ioDiag, ringDiag, sifDiag70, rt70Diag, iopDiag70,
                    rt73QuitDiag, rt74QuitDiag, rt75QuitDiag,
                    rt76QuitDiag, freezeDiag);
#if defined(PLATFORM_SWITCH)
                urban::log::write(urban::log::Category::Run, urban::log::Level::Info, line);
#else
                RUNTIME_LOG(line << '\n');
                std::cout.flush();
#endif
            }
        }
        // v14 M0: movie census (both platforms; the Switch
        // heartbeat does not carry it). rt72 frente C (interface
        // indispensavel declarada, so a agenda): era 30 s fixo e a
        // sessao real rt71 de 14,7 s (boot quebrado) saiu com ZERO
        // census MOVIE-DIRECT -- why/serve/pres invisiveis. Agora
        // 1o aos 2 s e a cada 5 s (cutscene_census_due, provado
        // host); hang-diag pesado segue a cada 30 s abaixo, sem
        // custo por frame (pisca/HUD/unique intocados).
        {
            static int64_t lastCensusMs = -1;
            static auto lastHangDiag = presentStart;
            static uint64_t lastDma = 0u, lastGif = 0u, lastGsw = 0u, lastVif = 0u, lastVsync = 0u;
            const auto censusNow = PresentClock::now();
            const int64_t censusElapsedMs =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    censusNow - presentStart)
                    .count();
            if (ur::present::cutscene_census_due(censusElapsedMs,
                                                 lastCensusMs))
            {
                lastCensusMs = censusElapsedMs;
                const bool hangDiagDue =
                    censusNow - lastHangDiag >= std::chrono::seconds(30);
                if (hangDiagDue)
                    lastHangDiag = censusNow;
                char ipuLine[2048]; /* v15 M2: was 512; rt11 fatia0
                                     * PS2X_IPU_STATS/MOVIE-END appended
                                     * last must not be dropped. */
                ps2_ipu_census(ipuLine, sizeof(ipuLine));
                const uint64_t curDma = m_memory.dmaStartCount();
                const uint64_t curGif = m_memory.gifCopyCount();
                const uint64_t curGsw = m_memory.gsWriteCount();
                const uint64_t curVif = m_memory.vifWriteCount();
                const uint64_t curVsync = eeScheduler().currentVSyncTick();
                char line[3072]; /* rt70: census MOVIE-DIRECT cresceu (why/feed) */
                std::snprintf(line, sizeof(line),
                              "movie-census: vsync=%llu (+%llu) wait-stream=%llu csc-frame=%llu ipu-reset=%llu feed-stream=%llu fdec-skip32=%llu ipu-cmd-helper=%llu | %s | dma +%llu gif +%llu gsw +%llu vif +%llu",
                              static_cast<unsigned long long>(curVsync),
                              static_cast<unsigned long long>(curVsync - lastVsync),
                              static_cast<unsigned long long>(g_movieCalls[0].load(std::memory_order_relaxed)),
                              static_cast<unsigned long long>(g_movieCalls[1].load(std::memory_order_relaxed)),
                              static_cast<unsigned long long>(g_movieCalls[2].load(std::memory_order_relaxed)),
                              static_cast<unsigned long long>(g_movieCalls[3].load(std::memory_order_relaxed)),
                              static_cast<unsigned long long>(g_movieCalls[4].load(std::memory_order_relaxed)),
                              static_cast<unsigned long long>(g_movieCalls[5].load(std::memory_order_relaxed)),
                              ipuLine,
                              static_cast<unsigned long long>(curDma - lastDma),
                              static_cast<unsigned long long>(curGif - lastGif),
                              static_cast<unsigned long long>(curGsw - lastGsw),
                              static_cast<unsigned long long>(curVif - lastVif));
                // (the Switch heartbeat writes through urban::log — the one
                // FILE* that reaches urban.log; RUNTIME_LOG goes to stdout,
                // which is where the Linux smoke log comes from. NOTE: endl
                // inside RUNTIME_LOG only flushes the macro's ostringstream,
                // not std::cout — the explicit flush below is what makes the
                // line survive a timeout kill; without it the lines sat in
                // cout's buffer and were lost on SIGTERM.)
#if defined(PLATFORM_SWITCH)
                urban::log::write(urban::log::Category::Run, urban::log::Level::Info, line);
#else
                RUNTIME_LOG(line << '\n');
                std::cout.flush();
#endif
                // Hang diagnosis: why the guest may be waiting (flag B spin
                // 0x1298a0 after the NAMCO logo / movie). One extra line per
                // census: GS CSR/IMR/SIGLBLID, SIGNAL queue + handlerBusy,
                // GIF stall, scheduler INTC/invocation state, flag bytes
                // AB9/ABA/ACA, thread snapshot, SIF DMA ok/fail.
                if (hangDiagDue)
                {
                    char gsDiag[3072], stallDiag[192], schedDiag[384], sifDiag[768], ioDiag[384]; // rt69
                    char rt70DiagC[8192]; // rt70 dual ring/cadeias
                    char iopDiagC[1536]; // rt73 +rt73iop
                    ps2xRt70Diag(rt70DiagC, sizeof(rt70DiagC));
                    ps2x::iop::rt70IopDiag(iopDiagC, sizeof(iopDiagC));
                    char cdDiag[896], syncDiag[256], thrDiag[256], audioDiag[1024]; // rt70
                    ps2xGsHangDiag(gsDiag, sizeof(gsDiag));
                    ps2xGsStallDiag(stallDiag, sizeof(stallDiag));
                    eeScheduler().hangDiag(schedDiag, sizeof(schedDiag));
                    ps2xSifDmaHangDiag(sifDiag, sizeof(sifDiag));
                    ps2xCdHangDiag(cdDiag, sizeof(cdDiag));
                    ps2xSyncHangDiag(syncDiag, sizeof(syncDiag));
                    ps2xThreadHangDiag(thrDiag, sizeof(thrDiag));
                    ps2xHangDiagIo(m_memory, ioDiag, sizeof(ioDiag));
                    ps2_stubs::audioHangDiag(audioDiag, sizeof(audioDiag)); // rt31
                    const GSRegisters &gsRegs = m_memory.gs();
                    const uint8_t *rdram = m_memory.getRDRAM();
                    auto guestU32 = [rdram](uint32_t addr) {
                        uint32_t v = 0;
                        if (rdram && addr <= PS2_RAM_SIZE - sizeof(v))
                            std::memcpy(&v, rdram + addr, sizeof(v));
                        return v;
                    };
                    char hangLine[16384]; // rt70
                    int used = std::snprintf(
                        hangLine, sizeof(hangLine),
                        "hang-diag: csr=0x%llx imr=0x%llx siglblid=0x%llx flags(AC8=%u AC9=%u AB9=%u ABA=%u ACA=%u) "
                        "gsStruct(6a=%u 74=0x%x 7c=%u 7e=%u 7f=%u) cri(2dc8=0x%llx 2dd0=0x%llx 2d14=%d 2e2c=%d) "
                        "%s %s %s %s %s %s %s %s rt32 %s %s %s threads:",
                        static_cast<unsigned long long>(gsRegs.csr.load(std::memory_order_acquire)),
                        static_cast<unsigned long long>(gsRegs.imr),
                        static_cast<unsigned long long>(gsRegs.siglblid),
                        rdram ? rdram[0x35A288u] : 0u, rdram ? rdram[0x35A289u] : 0u,
                        rdram ? rdram[0x35A279u] : 0u, rdram ? rdram[0x35A27Au] : 0u,
                        rdram ? rdram[0x35A28Au] : 0u, // ACA = base 0x3597C0 + 0xACA (was 0x35A27B, ABA+1)
                        rdram ? static_cast<unsigned>(rdram[0x930F00u + 0x6Au] | (rdram[0x930F00u + 0x6Bu] << 8)) : 0u,
                        guestU32(0x930F00u + 0x74u),
                        rdram ? static_cast<unsigned>(rdram[0x930F00u + 0x7Cu] | (rdram[0x930F00u + 0x7Du] << 8)) : 0u,
                        rdram ? rdram[0x930F00u + 0x7Eu] : 0u, rdram ? rdram[0x930F00u + 0x7Fu] : 0u,
                        static_cast<unsigned long long>(guestU32(0x682DC8u)) |
                            (static_cast<unsigned long long>(guestU32(0x682DCCu)) << 32),
                        static_cast<unsigned long long>(guestU32(0x682DD0u)) |
                            (static_cast<unsigned long long>(guestU32(0x682DD4u)) << 32),
                        static_cast<int>(guestU32(0x682D14u)), static_cast<int>(guestU32(0x682E2Cu)), gsDiag,
                        stallDiag, schedDiag, sifDiag, ioDiag, cdDiag, syncDiag, thrDiag, audioDiag, rt70DiagC, iopDiagC);
                    const auto snap = eeScheduler().snapshot();
                    for (const auto &th : snap.threads)
                    {
                        if (used < 0 || static_cast<size_t>(used) >= sizeof(hangLine) - 160)
                            break;
                        used += std::snprintf(hangLine + used, sizeof(hangLine) - static_cast<size_t>(used),
                                              " [id=%d st=%u wait=%u/%d pc=0x%x ra=0x%x sp=0x%x entry=0x%x pri=%d inv=%u]",
                                              th.id, static_cast<unsigned>(th.status),
                                              static_cast<unsigned>(th.waitReason), th.waitId, th.pc, th.ra, th.sp,
                                              th.entry, th.currentPriority, th.invocationDepth);
                    }
                    // Missao 2: maquina de estados SIF 0x6aad0, 32 entries
                    // stride 0x40 (poll 0x2fe628/start 0x2fe2b8). So ativas:
                    // idx:b0b1b2 pend(+0x10) tot(+0x38) acc(+0x3c) trid(+0x2c)
                    if (rdram && used > 0 && static_cast<size_t>(used) < sizeof(hangLine) - 32)
                        used += std::snprintf(hangLine + used, sizeof(hangLine) - static_cast<size_t>(used), " sifEntries:");
                    for (uint32_t i = 0; rdram && i < 32u; ++i)
                    {
                        const uint32_t e = 0x6AAD0u + i * 0x40u;
                        if (!rdram[e] && !rdram[e + 1] && !rdram[e + 2]) continue;
                        if (used < 0 || static_cast<size_t>(used) >= sizeof(hangLine) - 96) break;
                        used += std::snprintf(hangLine + used, sizeof(hangLine) - static_cast<size_t>(used),
                                              " %u:%u%u%u/p%x/t%x/a%x/tr%x", i, rdram[e], rdram[e + 1], rdram[e + 2],
                                              guestU32(e + 0x10u), guestU32(e + 0x38u), guestU32(e + 0x3Cu), guestU32(e + 0x2Cu));
                    }
#if defined(PLATFORM_SWITCH)
                    urban::log::write(urban::log::Category::Run, urban::log::Level::Info, hangLine);
#else
                    RUNTIME_LOG(hangLine << '\n');
                    std::cout.flush();
#endif
                }
                lastDma = curDma;
                lastGif = curGif;
                lastGsw = curGsw;
                lastVif = curVif;
                lastVsync = curVsync;
            }
        }
        const auto submitStart = tracingFrames ? PresentClock::now() : presentStart;
        uint32_t presentWidth = 0u;
        uint32_t presentHeight = 0u;
        GSSharedPresent::Frame sharedFrame;
        // PS2X_MTVU_TRACE: the host present, with the display buffer it is about to show and the field.
        ps2x::asyncvif::traceEvent('R', static_cast<uint32_t>(m_memory.gs().dispfb1 & 0x1FFu) |
                                            (static_cast<uint32_t>(m_memory.gs().dispfb2 & 0x1FFu) << 9u) |
                                            (static_cast<uint32_t>(m_memory.gs().pmode & 3u) << 18u) |
                                            static_cast<uint32_t>(eeScheduler().currentVSyncTick() << 20u));
        // PCSX2's GS presents into its child window on the GS thread; this loop then only keeps the window, the input
        // and the pacing.
        const bool pcsx2Gs = GSPcsx2Backend::Active();
        if (pcsx2Gs)
        {
            GSPcsx2Backend::HostTick();
            // The overlays fpsOverlay.draw() and the save-state message draw with raylib below would be hidden under
            // the GS window: the GS draws them (same texts, same places).
            std::string top;
            uint32_t topRgba = 0xCC000000u;
            float topAlpha = 0.0f;
            if (ps2x::savestate::overlayMessage(top, topAlpha) || ps2x::pnach::overlayMessage(top, topAlpha))
                topRgba = 0x99000000u; // black, 60%
            else
            {
                std::lock_guard<std::mutex> lock(ps2_host_display::overlayMutex);
                top = ps2_host_display::overlayNote;
                topAlpha = top.empty() ? 0.0f : 1.0f;
                topRgba = 0xCC3721BEu; // raylib MAROON (190, 33, 55), 80%
            }
            GSPcsx2Backend::SetOsd(top.c_str(), topRgba, topAlpha, fpsOverlay.visible ? fpsOverlay.text.c_str() : "");
        }
        else
#if defined(PLATFORM_SWITCH)
        {
            // v10: time UploadFrame (GS latch + drain + frame copy).
            const auto upStart = PresentClock::now();
            UploadFrame(this, presentWidth, presentHeight, hashImages, sharedFrame);
            profUpUs += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(PresentClock::now() - upStart).count());
            ++profLoops;
        }
#else
            UploadFrame(frameTex, this, presentWidth, presentHeight, hashImages, sharedFrame);
#endif
#if !defined(PLATFORM_SWITCH)
        Texture2D displayTex = frameTex;
#endif
        const bool shared = GSSharedPresent::Active();
        if (shared)
        {
            sharedFrame = {};
#if !defined(PLATFORM_SWITCH)
            displayTex = {};
#endif
            presentWidth = presentHeight = 0u;
            if (GSSharedPresent::Acquire(sharedFrame))
            {
#if !defined(PLATFORM_SWITCH)
                displayTex = Texture2D{sharedFrame.texture, static_cast<int>(sharedFrame.width),
                                       static_cast<int>(sharedFrame.height), 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
#endif
                presentWidth = sharedFrame.width;
                presentHeight = sharedFrame.height;
            }
        }
        else
        {
            sharedFrame.width = presentWidth;
            sharedFrame.height = presentHeight;
        }

        // With PCSX2's GS the image is the child window's; this window presents nothing of its own unless the F1
        // debugger (drawn by raylib) is open. Its black frames covered the child in fullscreen: a window as big as the
        // monitor gets its swap chain flipped straight to the screen, skipping the composition that puts the child on
        // top (PROGRESS §98). PS2X_HOST_PRESENT=1 always presents, as before.
        static const bool alwaysPresent = []
        { const char *v = std::getenv("PS2X_HOST_PRESENT"); return v && *v == '1'; }();
        const bool hostPresents = !pcsx2Gs || alwaysPresent || GSPcsx2Backend::HostUiVisible();
#if defined(PLATFORM_SWITCH)
        // No GL window: blit the software GS frame straight to the libnx
        // framebuffer (aspect-fit, letterboxed). No overlays, no screenshots.
        if (hostPresents && !pcsx2Gs && presentWidth != 0u && presentHeight != 0u && !s_uploadScratch.empty())
        {
            // v10: time present() (the blit, deko3d or framebuffer fallback).
            const auto blitStart = PresentClock::now();
            ps2_switch_present::present(
                s_uploadScratch.data(), presentWidth, presentHeight,
                ps2_switch_present::consumeLatchedNewFrame());
            profBlitUs += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(PresentClock::now() - blitStart).count());
        }
#else
        if (!hostPresents)
            PollInputEvents();
        else
        {
        BeginDrawing();
        ClearBackground(BLACK);
        if (!pcsx2Gs && displayTex.id != 0 && presentWidth != 0u && presentHeight != 0u)
        {
            const float screenWidth = static_cast<float>(GetScreenWidth());
            const float screenHeight = static_cast<float>(GetScreenHeight());
            const float displayAspect = ps2_host_display::aspect();
            float dstWidth = screenWidth;
            float dstHeight = screenHeight;
            if (!ps2_host_display::fitWindow.load(std::memory_order_relaxed))
            {
                dstHeight = screenWidth / displayAspect;
                if (dstHeight > screenHeight)
                {
                    dstHeight = screenHeight;
                    dstWidth = screenHeight * displayAspect;
                }
            }
            const Rectangle srcRect{0.0f, 0.0f, static_cast<float>(presentWidth), static_cast<float>(presentHeight)};
            const Rectangle dstRect{(screenWidth - dstWidth) * 0.5f, (screenHeight - dstHeight) * 0.5f, dstWidth, dstHeight};
            DrawTexturePro(displayTex, srcRect, dstRect, Vector2{0.0f, 0.0f}, 0.0f, WHITE);
        }
        if (m_debugUiInitialized && m_debugUiDrawCallback)
        {
            m_debugUiDrawCallback(*this, m_debugUiUserData);
        }
        {
            std::string stateText;
            float stateAlpha = 0.0f;
            if (ps2x::savestate::overlayMessage(stateText, stateAlpha))
            {
                const int fontSize = std::max(18, GetScreenHeight() / 30);
                const int width = MeasureText(stateText.c_str(), fontSize);
                DrawRectangle(12, 12, width + 24, fontSize + 16, Fade(BLACK, 0.6f * stateAlpha));
                DrawText(stateText.c_str(), 24, 20, fontSize, Fade(RAYWHITE, stateAlpha));
            }
        }
        if (!screenshotFields.empty() && eeScheduler().currentVSyncTick() >= screenshotFields.back())
        {
            if (const char *directory = std::getenv("PS2X_SCREENSHOT_DIR"))
            {
                const auto path = std::filesystem::path(directory) / ("field-" + std::to_string(eeScheduler().currentVSyncTick()) + ".png");
                rlDrawRenderBatchActive();
                const Image screen = LoadImageFromScreen();
                ExportImage(screen, path.string().c_str());
                UnloadImage(screen);
            }
            screenshotFields.pop_back();
        }
        fpsOverlay.draw();
        }
#endif
        const auto swapStart = tracingFrames ? PresentClock::now() : presentStart;
#if !defined(PLATFORM_SWITCH)
        if (hostPresents)
            EndDrawing();
#endif
        // The image shown: the GS thread's shared-present sequence, or (copy path) the field it was uploaded for.
        ps2_host_display::notePresent(eeScheduler().currentVSyncTick(), shared ? sharedFrame.sequence : eeScheduler().currentVSyncTick());
        fpsOverlay.present(eeScheduler().currentVSyncTick());
        if (tracingFrames)
        {
            const auto now = PresentClock::now();
            const uint64_t field = eeScheduler().currentVSyncTick();
            const uint64_t source = shared ? sharedFrame.sequence : field;
            frameTimes << std::chrono::duration<double>(now - presentStart).count() << ',' << field << ','
                       << source << ',' << sharedFrame.renderSequence << ','
                       << (shared ? static_cast<int>(source != 0u && source != lastSource) : -1) << ','
                       << std::chrono::duration<double, std::milli>(now - lastSwap).count() << ','
                       << std::chrono::duration<double, std::milli>(swapStart - submitStart).count() << ','
                       << std::chrono::duration<double, std::milli>(now - swapStart).count() << ',' << shared;
            const bool imageChanged = sharedFrame.hashValid && (!hadHash || sharedFrame.contentHash != lastHash ||
                                      sharedFrame.width != lastHashWidth || sharedFrame.height != lastHashHeight);
            frameTimes << ',' << sharedFrame.hashValid << ',' << sharedFrame.contentHash << ','
                       << (sharedFrame.hashValid ? static_cast<int>(imageChanged) : -1) << '\n';
            hadHash = sharedFrame.hashValid;
            lastHash = sharedFrame.contentHash;
            lastHashWidth = sharedFrame.width;
            lastHashHeight = sharedFrame.height;
            lastSource = source;
            lastSwap = now;
        }
#if !defined(PLATFORM_VITA) && !defined(PLATFORM_SWITCH)
        if (IsKeyPressed(KEY_F11))
        {
            ps2_host_input::releaseMouse();
            const bool leavingFullscreen = IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE);
            if (!leavingFullscreen)
                restoreMaximized = IsWindowMaximized();
            ToggleBorderlessWindowed();
            if (leavingFullscreen && restoreMaximized)
                MaximizeWindow();
        }
#endif
        ps2_host_input::sample();
#if !defined(PLATFORM_SWITCH)
        if (IsKeyPressed(KEY_F4))
            ps2x::pnach::requestReload(); // reload the enabled .pnach files
        ps2x::menu::hostTick();           // F2: the in-game menu
        if (IsKeyPressed(KEY_F5))
            ps2x::savestate::requestQuickSave();
        if (IsKeyPressed(KEY_F9))
            ps2x::savestate::requestQuickLoad();
        if (IsKeyPressed(KEY_F3))
            fpsOverlay.visible = !fpsOverlay.visible;
        if (IsKeyPressed(KEY_F8))
        {
            // Debug capture: VU1 trace of the next 2 fields (vu1trace_<tick>.bin) plus the EE RAM (ram_<tick>.bin).
            const unsigned long long tick = static_cast<unsigned long long>(m_memory.gs().vsyncTick.load());
            char name[64];
            std::snprintf(name, sizeof(name), "ram_%llu.bin", tick);
            if (std::FILE *file = std::fopen(name, "wb"))
            {
                std::fwrite(m_memory.getRDRAM(), 1, PS2_RAM_SIZE, file);
                std::fclose(file);
            }
            ps2xRequestVu1Trace(2u);
            std::fprintf(stderr, "[F8] wrote %s, VU1 trace requested\n", name);
        }
#endif

#if defined(PLATFORM_SWITCH)
        if (ps2_switch_present::shouldClose())
#else
        if (WindowShouldClose())
#endif
        {
            RUNTIME_LOG("[run] window close requested, breaking out of loop");
            requestStop();
            break;
        }
    }

    RUNTIME_LOG("[quit-rt37] QuitBegin requestStop");
    requestStop();
    RUNTIME_LOG("[quit-rt37] JoinBegin gameThread");
#if defined(PLATFORM_SWITCH)
    if (gameThreadHandle)
        pthread_join(gameThreadHandle, nullptr);
#else
    if (gameThread.joinable())
    {
        gameThread.join();
    }
#endif
    RUNTIME_LOG("[quit-rt37] JoinEnd gameThread");

    if (m_debugUiInitialized && m_debugUiShutdownCallback)
    {
        m_debugUiShutdownCallback(*this, m_debugUiUserData);
        m_debugUiInitialized = false;
    }
#if defined(PLATFORM_SWITCH)
    // Fase 2 D3c (§8.90): ver o comentário no `~PS2Runtime()`.
    RUNTIME_LOG("[quit-rt37] SwapchainShutdownBegin releaseRasterBackend");
    m_gs.releaseRasterBackend();
    RUNTIME_LOG("[quit-rt37] SwapchainShutdown present::shutdown");
    ps2_switch_present::shutdown();
    RUNTIME_LOG("[quit-rt37] SwapchainShutdownEnd");
#else
    if (frameTex.id != 0)
        UnloadTexture(frameTex);
    CloseWindow();
#endif
    GSSharedPresent::ShutdownHost();
    ps2_host_input::releaseMouse();

    RUNTIME_LOG("[quit-rt37] QuitEnd");
    RUNTIME_LOG("[run] exiting loop");
}
