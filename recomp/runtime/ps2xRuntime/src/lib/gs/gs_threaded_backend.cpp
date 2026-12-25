#include "runtime/gs/gs_threaded_backend.h"
#include "runtime/ps2_async_vif.h" // v18.8: traceNoteGsPublish (linha [trace])
#include "runtime/gs/gs_band_pool.h" // v13: stall line reads the pool registry
#include "runtime/gs/gs_card_backend.h" // Fase 2 D3c (§8.89): esqueleto do card
#include "runtime/gs/gs_card_setup.h" // v20.00 A: decisoes puras present/fila
#include "runtime/gs/gs_cpu_backend.h"
#include "runtime/gs/gs_null_backend.h"
#include "ur_novo/integration/gs_novo_backend.hpp" // Entrega 8: nucleo novo VRAM unica // §8.62: diagnostic null backend (PS2_GS_NULL)
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
#include "ps2_switch_tls.h" // v5: PS2X_TLS_STORAGE + TLS init for the GS worker
#include "../ps2_switch_present.h" // v6: GS worker queue stats (gsQueueStats)
#if defined(__SWITCH__)
#include "ur_novo/platform/deko3d_sink.hpp" // passo2: sink GPU tiers gs_gpu_*
#endif
#include "urban/switch_thread_place.h" // v17.0: placement core 2
#include "urban/log.h"              // v7: worker-started marker via urban::log::write
#endif
#ifndef PS2X_TLS_STORAGE
#define PS2X_TLS_STORAGE thread_local
#endif
#include "runtime/gs/gs_gpu_backend.h"
#include "runtime/gs/gs_pcsx2_backend.h"
#include "runtime/gs/gs_shared_present.h"
#include "ThreadPriority.h"
#include "ThreadNaming.h"

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <functional>
#include <map>
#include <mutex>
#include <tuple>
#include <vector>
#if defined(USE_SSE2NEON)
#include "sse2neon.h" // Switch (ARM64): _mm_getcsr/_mm_setcsr via sse2neon
#else
#include <xmmintrin.h>
#endif

namespace
{
    // Asynchronous readback of tiny local->host transfers (docs/PROGRESS.md §50). Urban Reign reads an 8x8 block of the
    // depth buffer about once a frame (its light-flare visibility test, sub_003155F8). Synchronously, each one waits for
    // the GS thread to finish everything queued and for the GPU (~9.5% of the game thread in the heaviest map). For such
    // transfers the game gets the data of the previous transfer with the same buffer, format and size (one frame
    // late; the position is not part of the key since the flare moves with the camera), and the GS thread reads the
    // new block in the background. The first time, it is read synchronously as before. Other downloads stay exact.
    // PS2X_GS_ASYNC_READBACK=0 turns it off; =all also covers 8x8 color blocks.
    int asyncReadbackMode()
    {
        static const int mode = []
        {
            const char *v = std::getenv("PS2X_GS_ASYNC_READBACK");
            if (v && *v == '0')
                return 0;
            if (v && std::strcmp(v, "all") == 0)
                return 2;
            return 1;
        }();
        return mode;
    }

    bool isDepthFormat(uint8_t psm)
    {
        return psm == 0x30u || psm == 0x31u || psm == 0x32u || psm == 0x3Au;
    }

    uint32_t bitsPerPixel(uint8_t psm)
    {
        switch (psm)
        {
        case 0x00u: case 0x30u: return 32u;
        case 0x01u: case 0x31u: return 24u;
        case 0x02u: case 0x0Au: case 0x32u: case 0x3Au: return 16u;
        case 0x13u: return 8u;
        case 0x14u: return 4u;
        default: return 0u;
        }
    }

    using ReadbackKey = std::tuple<uint32_t, uint8_t, uint8_t, uint16_t, uint16_t>; // sbp, sbw, spsm, w, h

    struct AsyncReadback
    {
        std::mutex mutex;
        std::map<ReadbackKey, std::vector<uint8_t>> cache;
        // EE side: bytes of a cache hit being consumed instead of the GS thread's transfer.
        std::vector<uint8_t> serve;
        size_t servePos = 0u;
        bool serving = false;
        // EE side: a first (synchronous) transfer whose bytes go into the cache as they are consumed.
        bool capturing = false;
        ReadbackKey captureKey{};
        size_t captureExpected = 0u;
        std::vector<uint8_t> capture;
        // GS thread side: refreshes queued by cache hits.
        std::deque<std::pair<ReadbackKey, GSTransferCommand>> refresh;
        GSRasterBackend *inner = nullptr; // the backend whose GS thread runs the refreshes
        uint64_t hits = 0u, misses = 0u;
    };
    AsyncReadback g_readback;

    constexpr size_t kMaxPendingChunks = 256u;
    std::atomic<bool> s_enabledByDefault{false};
    std::atomic<bool> s_gpuByDefault{false};

    bool discardDraws()
    {
        static const bool discard = []
        {
            const char *value = std::getenv("PS2X_GS_DISCARD_DRAWS");
            return value && *value && *value != '0';
        }();
        return discard;
    }

    struct LoadClutArgs
    {
        GSTex0Reg tex0;
        GSTexClutReg texclut;
    };

    struct WriteVramArgs
    {
        uint32_t psm;
        uint32_t base;
        uint32_t bw;
        uint32_t x;
        uint32_t y;
        uint32_t value;
    };

    template <typename T>
    T readAt(const uint8_t *data)
    {
        T value;
        std::memcpy(&value, data, sizeof(T));
        return value;
    }
}

namespace
{
    uint64_t queueNowUs()
    {
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch())
                                         .count());
    }
    void queueStoreMax(std::atomic<uint64_t> &slot, uint64_t value)
    {
        uint64_t cur = slot.load(std::memory_order_relaxed);
        while (value > cur && !slot.compare_exchange_weak(cur, value, std::memory_order_relaxed))
        {
        }
    }
} // namespace

namespace ps2_switch_present
{
    // v6: live threaded-GS-backend registry for the Switch heartbeat.
    // Set in the constructor, cleared in the destructor (only if it still
    // points at this instance). The heartbeat reads the queue counters
    // through gsQueueStats() without touching gs_frontend.h. Static: this
    // translation unit is the only one that knows the registry exists.
    static std::atomic<GSThreadedBackend *> g_liveThreadedBackend{nullptr};

    bool gsQueueStats(size_t &pending, uint64_t &completed, bool &workerStarted)
    {
        GSThreadedBackend *backend = g_liveThreadedBackend.load(std::memory_order_acquire);
        if (!backend)
            return false;
        pending = backend->pendingChunks();
        completed = backend->completedChunks();
        workerStarted = backend->workerStarted();
        return true;
    }

    // v10: GS worker busy time — total microseconds inside Execute() plus
    // chunks executed, for the heartbeat's gsw% (worker busy rate).
    bool gsWorkerBusy(uint64_t &busyUs, uint64_t &chunks)
    {
        GSThreadedBackend *backend = g_liveThreadedBackend.load(std::memory_order_acquire);
        if (!backend)
            return false;
        busyUs = backend->workerBusyUs();
        chunks = backend->workerBusyChunks();
        return true;
    }

    // v13 stall line: band-pool coordinator wait + band-worker idle time
    // (cumulative microseconds), read straight from the pool's live-instance
    // registry. False when no band pool exists yet (serial draws).
    bool gsPresentStats(GsPresentStats &out)
    {
        GSThreadedBackend *backend = g_liveThreadedBackend.load(std::memory_order_acquire);
        if (!backend)
            return false;
        const auto s = backend->presentStats();
        out.asyncEnqueued = s.asyncEnqueued;
        out.asyncCoalesced = s.asyncCoalesced;
        out.syncEnqueued = s.syncEnqueued;
        out.publishWaitUs = s.publishWaitUs;
        out.publishWaits = s.publishWaits;
        out.publishedBytes = s.publishedBytes;
        out.publishedChunks = s.publishedChunks;
        out.pendingChunks = s.pendingChunks;
        out.queueDepthMax = s.queueDepthMax; // v27
        out.chunkAgeUs = s.chunkAgeUs;
        out.chunkAgeMaxUs = s.chunkAgeMaxUs;
        out.execMaxUs = s.execMaxUs;
        out.workerIdleUs = s.workerIdleUs;
        out.publishWaitMaxUs = s.publishWaitMaxUs;
        out.publishBytes = s.publishBytes;
        out.asyncEnabled = s.asyncEnabled;
        out.presentPending = s.presentPending;
        out.lastPresentGpu = s.lastPresentGpu;
        return true;
    }

    bool gsBandStats(uint64_t &coordWaitUs, uint64_t &bandIdleUs)
    {
        GSBandPool *pool = GSBandPool::LiveInstance();
        if (!pool)
            return false;
        coordWaitUs = pool->CoordWaitUs();
        bandIdleUs = pool->BandIdleUs();
        return true;
    }
}

GSThreadedBackend::GSThreadedBackend(std::unique_ptr<GSRasterBackend> inner)
    : m_inner(std::move(inner))
{
    ps2_switch_present::g_liveThreadedBackend.store(this, std::memory_order_release);
    m_rawGif = m_inner && m_inner->WantsRawGif();
    const char *compact = std::getenv("PS2X_GS_COMPACT_QUEUE");
    m_compactQueue = !compact || *compact != '0';
    // 64 chunks (4 MB) in flight by default instead of 8: the game thread produces draws in bursts (each VU1 job's
    // XGKICK output) and waited for room ~8.6% of the time in Urban Reign's heaviest 4-fighter map while this thread
    // sat idle the rest of the frame (37.6/40.2 -> 44.6 FPS; 256 gives the same as 64).
    m_queueChunkLimit = 64u;
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
    // v17.3 (ordem do Victor: tudo ligado, meta 20 fps p/ testar;
    // latência média de input foi 1.462 ms com fila 64 no log v17.2):
    // fila de 8 chunks por PADRÃO. gs_queue_64 volta p/ 64 e VENCE
    // qualquer outro flag (se ficou no SD, comportamento é 64 —
    // apagar p/ valer o padrão 8). gs_queue_8 antigo segue aceito
    // como no-op (já é o padrão), sem quebrar nada se existir.
    m_queueChunkLimit = 8u;
    if (std::FILE *flag = std::fopen("sdmc:/switch/urban-reign/gs_queue_8", "rb"))
    {
        std::fclose(flag);
        m_queueChunkLimit = 8u;
    }
    if (std::FILE *flag = std::fopen("sdmc:/switch/urban-reign/gs_queue_64", "rb"))
    {
        std::fclose(flag);
        m_queueChunkLimit = 64u;
    }
    {
        char line[160];
        std::snprintf(line, sizeof(line),
                      "gs queue chunk limit=%zu (v18.0 default 8; gs_queue_64 = 64, gs_queue_8 = 8 legacy no-op)",
                      m_queueChunkLimit);
        urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, line);
    }
#endif
    if (const char *limit = std::getenv("PS2X_GS_QUEUE_CHUNKS"))
        m_queueChunkLimit = static_cast<size_t>(std::clamp(std::atoi(limit), 1, static_cast<int>(kMaxPendingChunks)));
    // v20.00 frente A (ritmo/entrega): fila fina 16 KB + present
    // assincrono coalescido, padrao ON no Switch. Log v19.5: fila
    // 7-8/8 x 64 KB pinada, gsw 93-95%, present 22/s x new ~13-15,
    // prof up=41-45 ms/loop (main drenando a fila 2x por present).
    // Reversoes: gs_queue_fine_off (64 KB), gs_present_async_off
    // (dreno sincrono v19.5). Host: PS2X_GS_QUEUE_FINE /
    // PS2X_GS_PRESENT_ASYNC =1 liga, =0 desliga.
    bool queueFine = false;
    bool presentAsync = false;
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
    queueFine = false; // v20.1 OFF padrao (fila cheia publish_wait; opt-in gs_queue_fine_on)
    presentAsync = true;
    if (std::FILE *flag = std::fopen("sdmc:/switch/urban-reign/gs_queue_fine_on", "rb"))
    {
        std::fclose(flag);
        queueFine = true;
    }
    if (std::FILE *flag = std::fopen("sdmc:/switch/urban-reign/gs_present_async_off", "rb"))
    {
        std::fclose(flag);
        presentAsync = false;
    }
    // A/B opt-in fila rasa (gs_queue_4): limite 4 chunks finos
    // (64 KB). NAO e o padrao: no log v19.5 sao ~35 chunks/quadro
    // novo e ~27 submits/quadro, entao 8 chunks ja e ~0,2 quadro em
    // voo (idade ~15 ms) e cmd_slots=8 ~0,3 quadro — "1 quadro em
    // voo" ja esta cumprido em unidades de quadro; raso demais so
    // arrisca starvation do worker (throughput). O A/B prova o
    // tradeoff: publish_wait/gsw/new/hist com e sem.
    if (std::FILE *flag = std::fopen("sdmc:/switch/urban-reign/gs_queue_4", "rb"))
    {
        std::fclose(flag);
        m_queueChunkLimit = 4u;
    }
#endif
    if (const char *v = std::getenv("PS2X_GS_QUEUE_FINE"); v && *v)
        queueFine = *v != '0';
    if (const char *v = std::getenv("PS2X_GS_PRESENT_ASYNC"); v && *v)
        presentAsync = *v != '0';
    m_publishBytes = urban::gs_card::cardQueuePublishBytes(queueFine);
    m_presentAsync = presentAsync;
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
    {
        char line[192];
        std::snprintf(line, sizeof(line),
                      "gs queue fine %s publish=%uKB limit=%zu backlog<=%zuKB (off: gs_queue_fine_off); "
                      "present_async %s coalesced (off: gs_present_async_off)",
                      queueFine ? "ON default v20" : "OFF", m_publishBytes / 1024u, m_queueChunkLimit,
                      static_cast<size_t>(m_publishBytes) * m_queueChunkLimit / 1024u,
                      presentAsync ? "ON default v20" : "OFF");
        urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, line);
    }
#endif
    m_open.reserve(m_publishBytes + 4096u);
    m_worker = std::thread([this]
                           { WorkerLoop(); });
    // rt27 watchdog independente (crash silencioso w1g6: EE
    // girando sem publish nunca avaliava o watchdog rt24b).
    m_watchdog = std::thread([this]
                             { WatchdogLoop(); });
}

GSThreadedBackend::~GSThreadedBackend()
{
    if (ps2_switch_present::g_liveThreadedBackend.load(std::memory_order_acquire) == this)
        ps2_switch_present::g_liveThreadedBackend.store(nullptr, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        m_stop = true;
        m_pending.clear();
        m_pendingSinceUs.clear(); // v27
    }
    m_workCv.notify_all();
    m_watchdogStop.store(true, std::memory_order_release);
    if (m_watchdog.joinable())
        m_watchdog.join();
    if (m_worker.joinable())
        m_worker.join();
}

std::unique_ptr<GSRasterBackend> GSThreadedBackend::MakeDefault()
{
    // Diagnostic (§8.62): PS2X_GS_NULL=1 (env) or -DPS2X_GS_NULL_DEFAULT=1
    // (build flag — the Switch diagnostic build, since the Switch has no
    // shell and env vars can't be set there) selects the null backend: every
    // GS call is accepted, nothing is drawn, Present returns an empty frame
    // (black screen). The threaded wrapper is kept so the queue/front-end
    // cost stays identical to v13; only the raster work disappears. This
    // measures the EE + front-end + queue ceiling with zero raster cost.
    bool nullRequested = false;
    if (const char *nullValue = std::getenv("PS2X_GS_NULL"))
        nullRequested = *nullValue != '0';
#ifdef PS2X_GS_NULL_DEFAULT
    nullRequested = true;
#endif
    if (nullRequested)
        return std::make_unique<GSThreadedBackend>(std::make_unique<GSNullBackend>());

    // Entrega 8 (19/12/2026): backend novo (VRAM unica, WantsRawGif).
    // PS2X_GS_NOVO=1 (env) / -DPS2X_GS_NOVO_DEFAULT=1 / arquivo force_gs_novo.
    bool novoRequested = false;
    if (const char *novoValue = std::getenv("PS2X_GS_NOVO"))
        novoRequested = *novoValue != '0';
#ifdef PS2X_GS_NOVO_DEFAULT
    novoRequested = true;
#endif
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
    if (std::FILE *flag = std::fopen("sdmc:/switch/urban-reign/force_gs_novo", "rb")) {
        std::fclose(flag);
        novoRequested = true;
    }
#endif
    if (novoRequested) {
        auto backend = std::make_unique<ur::gs::GsNovoBackend>();
#if defined(__SWITCH__)
        // Passo2 motosserra GPU (23/12/2026, aprovacao Victor):
        // T2 gs_gpu_sprite + T3 gs_gpu_texblend_tri LIGADOS por
        // padrao (Victor nao consegue baixar os arquivos de flag);
        // arquivo gs_gpu_off desliga tudo. T1 gs_gpu_opaque_tri
        // segue opt-in por arquivo (elig=0 no log mkhy). Alguma ON
        // + present deko3d pronto -> sink deko3d (zlib) dono no
        // backend, tiers pedidos ligados; init falhou/sem device ->
        // log nomeado, tiers OFF, nunca ON sem sink disfarcado.
        // Recusa do sink = replay CPU contado; HUD software.
        // ORDEM DE BOOT (log u4kk, build 5cc01f5): o GS constroi o
        // backend (ctor -> MakeDefault) ANTES de
        // PS2Runtime::initialize() chamar
        // ps2_switch_present::initialize() -- device/queue ainda
        // nulos e os tiers saiam OFF apesar do default ON.
        // initialize() e idempotente (early-return se deko/fb ja
        // prontos; a 2a chamada no PS2Runtime so reloga as diag
        // flags) e seguro aqui: libnx/nwindow ja estao de pe antes
        // do main e nada entre o ctor do runtime e o initialize()
        // depende do present nao inicializado. Chamar ANTES de
        // checar device/queue/ready.
        auto gpuFlag = [](const char *name) {
            char path[128];
            std::snprintf(path, sizeof(path),
                          "sdmc:/switch/urban-reign/%s", name);
            if (std::FILE *f = std::fopen(path, "rb")) {
                std::fclose(f);
                return true;
            }
            return false;
        };
        // urban-gpu4 (23/12/2026, Victor: GPU LIGADA por padrao):
        // causa do travamento do gpu3 provada no log xull +
        // codigo do card (v16.4/§8.100): o sink submetia sem
        // dkQueueFlush -- submit/signal so anexam ao cmdbuf da
        // fila, flush=true do SignalFence e cache, nao kickoff;
        // a espera sincrona do fence no GS worker (thread do
        // present direto) impedia qualquer flush: timeout 2s,
        // sink dead e on_dead declarava a fila do present morta
        // (fallback fb falhou, presents pararam, tela congelada
        // com o jogo em CPU ate ~70s). Correcoes no sink: flush
        // apos todo submit, fila PROPRIA (morte do sink nao toca
        // o present), watchdog fence 250ms, Z32 depth irrelevante
        // (ALWAYS sem escrita) desenha sem depth.
        // BLOQUEIO HONESTO (direcao agente3, 23/12): seed/readback
        // por batch + fence sincrono por batch e o padrao errado;
        // o desenho certo e RT persistente na GPU, ring async 3
        // slots (espera so slot velho), submit agregado por
        // barreira, batch pequeno em CPU, materializar/invalidar
        // so em barreira xfer/present/feedback com prova host
        // pixel/golden. Essa refatoracao exige interface nova no
        // core (submit async + materialize em barreira; hoje
        // flush_gpu_batch com batch vazio nem chama o sink e o
        // contrato e materializado-ao-voltar) e NAO esta provada.
        // Victor (23/12/2026) mandou GPU LIGADA mesmo assim:
        // T2/T3 default ON sem arquivo, gs_gpu_off desliga tudo,
        // T1 opt-in. Watchdog/fila propria protegem o present;
        // RT persistente async segue proximo degrau.
        const bool gpuOff = gpuFlag("gs_gpu_off");
        // Log p57f (gpu7 segura): present 50/75 normal, GPU OFF.
        // Victor quer GPU ligada: T2/T3 ON por padrao sem arquivo,
        // fila compartilhada do present + mutex (correcao c0e72bd),
        // bringup 3 estagios + watchdog 100ms protegem; gs_gpu_off
        // desliga tudo, T1 segue opt-in.
        // Gate automatico (Victor 23/12): bringup isolado v2 no
        // boot; stage=3/3 -> tier T2/T3 liga sozinho nesta build;
        // falha -> CPU, nenhum tier. gs_gpu_off forca CPU e PULA
        // o bringup (escape nao pode travar no proprio teste).
        int bringupStage = 0;
        {
            const bool presentInit = ps2_switch_present::initialize();
            DkDevice device = ps2_switch_present::device();
            DkQueue queue = ps2_switch_present::queue();
            char line[256];
            if (gpuOff) {
                std::snprintf(line, sizeof(line),
                    "GS-GPU-BRINGUP gate gs_gpu_off: bringup pulado, tiers=OFF jogo=CPU forcado");
            } else if (presentInit && device && queue) {
                bringupStage = ur::platform::run_isolated_gpu_bringup(
                    device, queue, &ps2_switch_present::queueSubmitMutex(),
                    [](const char *msg) {
                        urban::log::write(urban::log::Category::Gs,
                                          urban::log::Level::Info, msg);
                    },
                    line, sizeof(line));
            } else {
                std::snprintf(line, sizeof(line),
                    "GS-GPU-BRINGUP isolado stage=0/3 sem present deko3d (init=%d device=%d queue=%d) tiers=OFF jogo=CPU",
                    presentInit ? 1 : 0, device ? 1 : 0, queue ? 1 : 0);
            }
            urban::log::write(urban::log::Category::Gs,
                              urban::log::Level::Info, line);
        }
        const bool gpuOn = bringupStage == 3 && !gpuOff;
        const bool t1 = false;
        const bool t2 = gpuOn;
        const bool t3 = gpuOn;
        if (t1 || t2 || t3) {
            const bool presentInit = ps2_switch_present::initialize();
            DkDevice device = ps2_switch_present::device();
            DkQueue queue = ps2_switch_present::queue();
            const bool presentReady = ps2_switch_present::gpuPresentReady();
            char line[256];
            if (presentInit && device && queue && presentReady) {
                ur::platform::Deko3dSink::Config cfg;
                cfg.own_queue = false;
                // rt5 present direto RT->swapchain exige RT no
                // device do present (view de outro device nao
                // blita). Gate: bringup stage3 ja provou upload/
                // fence/bind/quad nesta fila; watchdog 100ms +
                // fallback scanout; gs_gpu_direct_present_off
                // volta ao device proprio (log z721) sem direct.
                const bool directPresent =
                    !gpuFlag("gs_gpu_direct_present_off");
                cfg.own_device = !directPresent;
                // Watchdog 100ms (default do sink).
                // on_dead SO loga: nunca noteQueueDead -- a fila do
                // present nao morre com o sink (licao log xull).
                cfg.on_dead = [](const char *why) {
                    urban::log::write(urban::log::Category::Gs,
                                      urban::log::Level::Error,
                                      std::string("gs_gpu sink dead (") + why +
                                          "): tiers replay CPU, present intacto");
                };
                auto sink = std::make_unique<ur::platform::Deko3dSink>(
                    device, queue, backend->vram(),
                    &ps2_switch_present::queueSubmitMutex(), cfg);
                if (sink->init()) {
                    backend->install_gpu_sink(std::move(sink), t1, t2, t3);
                    if (directPresent) {
                        backend->set_direct_present_cb(
                            [](const void *view, uint32_t w, uint32_t h) {
                                return ps2_switch_present::presentImageView(
                                    *static_cast<const DkImageView *>(view),
                                    0, 0, w, h, w, h);
                            });
                    }
                    std::snprintf(line, sizeof(line),
                        "gs_gpu sink=deko3d ON opaque_tri=%d sprite=%d texblend_tri=%d direct_present=%d (gate bringup3, gs_gpu_off desliga, gs_gpu_direct_present_off volta device proprio; segmento clamp/alpha/test, blend real dual, texfmt, feedback sink, cache tex hash, barreira disjunta sem readback, RT residente; recusa=replay CPU contado)",
                        t1 ? 1 : 0, t2 ? 1 : 0, t3 ? 1 : 0,
                        directPresent ? 1 : 0);
                } else {
                    std::snprintf(line, sizeof(line),
                        "gs_gpu sink=deko3d INIT FAILED (%s): tiers OFF, CPU segue",
                        sink->last_error());
                }
            } else {
                std::snprintf(line, sizeof(line),
                    "gs_gpu flags ON (t1=%d t2=%d t3=%d) sem present deko3d (init=%d device=%d queue=%d ready=%d): tiers OFF, CPU segue",
                    t1 ? 1 : 0, t2 ? 1 : 0, t3 ? 1 : 0,
                    presentInit ? 1 : 0, device ? 1 : 0,
                    queue ? 1 : 0, presentReady ? 1 : 0);
            }
            urban::log::write(urban::log::Category::Gs,
                              urban::log::Level::Info, line);
        } else {
            urban::log::write(urban::log::Category::Gs,
                              urban::log::Level::Info,
                              "gs_gpu tiers OFF (bringup nao passou ou gs_gpu_off): CPU segue");
        }
#endif
        return std::make_unique<GSThreadedBackend>(std::move(backend));
    }

    // Fase 2 D3c (§8.89): PS2X_GS_CARD=1 (env) / -DPS2X_GS_CARD_DEFAULT=1
    // (build flag) / arquivo `force_gs_card` no Switch seleciona o card
    // backend, que embrulha o GSCpuBackend como painter-fallback. Nesta
    // etapa (esqueleto) o card não desenha nada: o painter desenha tudo e
    // o comportamento é o do v16-bench. Precedência: NULL > CARD > PCSX2.
    if (GSCardBackend::Requested())
        return std::make_unique<GSThreadedBackend>(std::make_unique<GSCardBackend>());

    const char *value = std::getenv("PS2X_GS_THREAD");
    const bool enabled = (value && *value) ? *value != '0' : s_enabledByDefault.load();
    const char *gpu = std::getenv("PS2X_GS_GPU");
    const bool useGpu = (gpu && *gpu) ? *gpu != '0' : s_gpuByDefault.load();
    if (GSPcsx2Backend::Requested())
        return std::make_unique<GSThreadedBackend>(std::make_unique<GSPcsx2Backend>());
    if (useGpu)
        return std::make_unique<GSThreadedBackend>(std::make_unique<GSGpuBackend>());
    if (!enabled)
        return std::make_unique<GSCpuBackend>();
    return std::make_unique<GSThreadedBackend>(std::make_unique<GSCpuBackend>());
}

void GSThreadedBackend::SetEnabledByDefault(bool enabled)
{
    s_enabledByDefault.store(enabled);
}

void GSThreadedBackend::SetGpuByDefault(bool enabled)
{
    s_gpuByDefault.store(enabled);
}

void GSThreadedBackend::Enqueue(Op op, const void *payload, uint32_t size)
{
    std::lock_guard<std::mutex> lock(m_producerMutex);
    const uint32_t csr = _mm_getcsr();
    if (csr != m_lastMxcsr)
    {
        m_lastMxcsr = csr;
        const uint8_t header = static_cast<uint8_t>(Op::Mxcsr);
        const uint32_t csrSize = sizeof(csr);
        m_open.push_back(header);
        m_open.insert(m_open.end(), reinterpret_cast<const uint8_t *>(&csrSize), reinterpret_cast<const uint8_t *>(&csrSize) + 4);
        m_open.insert(m_open.end(), reinterpret_cast<const uint8_t *>(&csr), reinterpret_cast<const uint8_t *>(&csr) + 4);
    }
    const auto append = [&](Op kind, const void *bytes, uint32_t length)
    {
        uint8_t header[5];
        header[0] = static_cast<uint8_t>(kind);
        std::memcpy(header + 1u, &length, sizeof(length));
        m_open.insert(m_open.end(), header, header + sizeof(header));
        if (length)
            m_open.insert(m_open.end(), static_cast<const uint8_t *>(bytes), static_cast<const uint8_t *>(bytes) + length);
    };
    if (op == Op::Submit && m_compactQueue)
    {
        // One primitive per vertex kick, so this runs ~a million times a second on the GIF thread. The records are
        // built in a fixed-size local buffer (copies of known size, inlined) and appended with one insert, instead of
        // 2-3 vector inserts of variable size, each an out-of-line memmove of a few dozen bytes (PROGRESS §70).
        const auto &draw = *static_cast<const GSPrimitiveBatch *>(payload);
        constexpr uint32_t kStateBytes = sizeof(draw.state);
        constexpr uint32_t kVertexBytes = static_cast<uint32_t>(offsetof(GSPrimitiveBatch, state));
        alignas(16) uint8_t record[2u * 5u + kStateBytes + kVertexBytes];
        size_t used = 0u;
        if (!m_drawStateValid || std::memcmp(&m_lastDrawState, &draw.state, kStateBytes) != 0)
        {
            std::memcpy(&m_lastDrawState, &draw.state, kStateBytes);
            m_drawStateValid = true;
            record[used] = static_cast<uint8_t>(Op::DrawState);
            std::memcpy(record + used + 1u, &kStateBytes, sizeof(kStateBytes));
            std::memcpy(record + used + 5u, &draw.state, kStateBytes);
            used += 5u + kStateBytes;
        }
        record[used] = static_cast<uint8_t>(Op::Vertices);
        std::memcpy(record + used + 1u, &kVertexBytes, sizeof(kVertexBytes));
        std::memcpy(record + used + 5u, &draw, kVertexBytes);
        used += 5u + kVertexBytes;
        m_open.insert(m_open.end(), record, record + used);
    }
    else
        append(op, payload, size);
    if (m_open.size() >= m_publishBytes)
        PublishLocked();
}

// rt24b (bloqueio GPT): watchdog com recuperacao. Sob
// m_queueMutex. Descarta pendentes contados, completa o
// publicado (drain destrava), present pendente limpo e
// fila de present declarada morta (nunca readquire).
void GSThreadedBackend::DeclareStreamDeadLocked(const char *where) const
{
    auto *self = const_cast<GSThreadedBackend *>(this);
    if (m_streamDead.exchange(true))
        return;
    uint64_t droppedBytes = 0;
    for (const auto &chunk : m_pending)
        droppedBytes += chunk.size();
    m_watchdogDroppedChunks.fetch_add(m_pending.size(),
                                      std::memory_order_relaxed);
    m_watchdogDroppedBytes.fetch_add(droppedBytes,
                                     std::memory_order_relaxed);
    self->m_pending.clear();
    self->m_pendingSinceUs.clear();
    self->m_completed = self->m_published;
    m_presentPending.store(false, std::memory_order_release);
    m_lastPresentGpu.store(false, std::memory_order_release);
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
    ps2_switch_present::noteQueueDead(where);
    char wbuf[256];
    std::snprintf(wbuf, sizeof(wbuf),
                  "GS-WATCHDOG rt27 stream_dead where=%s dropped_chunks=%llu "
                  "dropped_bytes=%llu worker_stage=%u present_stage=%u: "
                  "publish/drain liberados, chunks novos descartados",
                  where,
                  (unsigned long long)m_watchdogDroppedChunks.load(
                      std::memory_order_relaxed),
                  (unsigned long long)m_watchdogDroppedBytes.load(
                      std::memory_order_relaxed),
                  m_workerStage.load(std::memory_order_relaxed),
                  ps2_switch_present::presentStage());
    urban::log::write(urban::log::Category::Gs,
                      urban::log::Level::Error, wbuf);
#endif
    m_doneCv.notify_all();
    m_workCv.notify_all();
}

void GSThreadedBackend::PublishLocked()
{
    if (m_open.empty())
        return;
    if (m_streamDead.load(std::memory_order_relaxed))
    {
        // rt24b: stream morto, chunk descartado contado.
        m_watchdogDroppedChunks.fetch_add(1, std::memory_order_relaxed);
        m_watchdogDroppedBytes.fetch_add(m_open.size(),
                                         std::memory_order_relaxed);
        m_open.clear();
        m_presentPending.store(false, std::memory_order_release);
        return;
    }
    ps2x::asyncvif::traceNoteGsPublish(); // v18.8: saida pacing -> 1o publish GS
    std::vector<uint8_t> next;
    {
        std::unique_lock<std::mutex> lock(m_queueMutex);
        // v20.00 A: espera do produtor por vaga na fila (idade do
        // backlog); so cronometra quando a fila esta cheia.
        if (!m_stop && m_pending.size() >= m_queueChunkLimit)
        {
            const auto waitStart = std::chrono::steady_clock::now();
            // rt24: espera com timeout+watchdog nomeado (nunca
            // silenciosa eterna): a cada 1s loga stage/idade do
            // worker e profundidade; chunk NUNCA e descartado
            // (descartar corromperia o stream GS), mas o log
            // nomeia o travamento mesmo com heartbeat parado.
            uint64_t lastCompleted = m_completed;
            auto lastProgress = std::chrono::steady_clock::now();
            while (!m_stop && !m_streamDead.load(std::memory_order_relaxed) &&
                   m_pending.size() >= m_queueChunkLimit)
            {
                // rt24c: cv.wait_for pode lancar (system_error);
                // propagar prenderia/derrubaria o produtor
                // (EE/GIF/boot). Sem cv confiavel nao da p/
                // esperar: mesma recuperacao do watchdog --
                // stream morto declarado, pendentes descartados
                // contados, controle devolvido. Log fora do
                // mutex; declare e idempotente se o estado
                // mudar enquanto o lock esta solto.
                bool waitDone = false;
                try
                {
                    waitDone = m_doneCv.wait_for(lock, std::chrono::seconds(1), [&]
                                                 { return m_stop || m_pending.size() < m_queueChunkLimit; });
                }
                catch (const std::exception &e)
                {
                    char ebuf[320];
                    std::snprintf(ebuf, sizeof(ebuf),
                                  "GS-WATCHDOG rt27 publish_wait_exception what=%s: "
                                  "stream GS declarado morto, pendentes descartados "
                                  "contados, produtor liberado",
                                  e.what());
                    lock.unlock();
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
                    urban::log::write(urban::log::Category::Gs,
                                      urban::log::Level::Error, ebuf);
#else
                    std::fprintf(stderr, "%s\n", ebuf);
#endif
                    lock.lock();
                    if (ur::gs::gpu_fault_recovery(
                            false, m_streamDead.load(std::memory_order_relaxed)) ==
                        ur::gs::GpuFaultRecovery::DeclareStreamDeadDrop)
                        DeclareStreamDeadLocked("watchdog publish exception rt27");
                    break;
                }
                catch (...)
                {
                    lock.unlock();
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
                    urban::log::write(urban::log::Category::Gs,
                                      urban::log::Level::Error,
                                      "GS-WATCHDOG rt27 publish_wait_exception "
                                      "what=unknown: stream GS declarado morto, "
                                      "pendentes descartados contados, produtor liberado");
#endif
                    lock.lock();
                    if (ur::gs::gpu_fault_recovery(
                            false, m_streamDead.load(std::memory_order_relaxed)) ==
                        ur::gs::GpuFaultRecovery::DeclareStreamDeadDrop)
                        DeclareStreamDeadLocked("watchdog publish exception rt27");
                    break;
                }
                if (waitDone)
                    break;
                if (m_completed != lastCompleted)
                {
                    lastCompleted = m_completed;
                    lastProgress = std::chrono::steady_clock::now();
                    continue;
                }
                const uint64_t noProgressMs = uint64_t(
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - lastProgress).count());
                if (ur::gs::gpu_watchdog_decision(
                        noProgressMs, ur::gs::kGpuWatchdogDeadMs) ==
                    ur::gs::GpuWatchdogDecision::DeclareDeadDrop)
                {
                    DeclareStreamDeadLocked("watchdog publish rt27");
                    break;
                }
                // Log FORA do mutex (fflush SD nao pode segurar
                // a fila nem atrasar o worker).
                char wbuf[320];
                const uint64_t nowUs = queueNowUs();
                const uint64_t execStart = m_workerExecStartUs.load(std::memory_order_relaxed);
                std::snprintf(wbuf, sizeof(wbuf),
                              "GS-WATCHDOG rt27 publish_wait pending=%zu/%zu completed=%llu published=%llu worker_stage=%u present_stage=%u worker_chunk=%llu exec_age_ms=%llu no_progress_ms=%llu present_pending=%d",
                              m_pending.size(), m_queueChunkLimit,
                              (unsigned long long)m_completed,
                              (unsigned long long)m_published,
                              m_workerStage.load(std::memory_order_relaxed),
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
                              ps2_switch_present::presentStage(),
#else
                              0u,
#endif
                              (unsigned long long)m_workerChunkSeq.load(std::memory_order_relaxed),
                              (unsigned long long)(execStart && nowUs > execStart ? (nowUs - execStart) / 1000u : 0u),
                              (unsigned long long)noProgressMs,
                              m_presentPending.load(std::memory_order_relaxed) ? 1 : 0);
                lock.unlock();
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Error, wbuf);
                lock.lock();
            }
            if (m_streamDead.load(std::memory_order_relaxed))
            {
                // Chunk atual tambem descartado contado.
                m_watchdogDroppedChunks.fetch_add(1, std::memory_order_relaxed);
                m_watchdogDroppedBytes.fetch_add(m_open.size(),
                                                 std::memory_order_relaxed);
                m_open.clear();
                m_presentPending.store(false, std::memory_order_release);
                return;
            }
            const uint64_t waitedUs = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - waitStart)
                    .count());
            m_publishWaitUs.fetch_add(waitedUs, std::memory_order_relaxed);
            queueStoreMax(m_publishWaitMaxUs, waitedUs); // v27
            m_publishWaits.fetch_add(1u, std::memory_order_relaxed);
        }
        m_publishedBytes.fetch_add(m_open.size(), std::memory_order_relaxed);
        m_pending.push_back(std::move(m_open));
        m_pendingSinceUs.push_back(queueNowUs()); // v27
        if (m_pending.size() > m_queueDepthMax)
            m_queueDepthMax = m_pending.size();
        ++m_published;
        if (!m_spare.empty())
        {
            next = std::move(m_spare.back());
            m_spare.pop_back();
        }
    }
    m_workCv.notify_one();
    next.clear();
    m_open = std::move(next);
    if (m_open.capacity() < m_publishBytes)
        m_open.reserve(m_publishBytes + 4096u);
}

void GSThreadedBackend::Drain() const
{
    auto *self = const_cast<GSThreadedBackend *>(this);
    uint64_t target = 0u;
    {
        std::lock_guard<std::mutex> lock(m_producerMutex);
        self->PublishLocked();
        std::lock_guard<std::mutex> queueLock(m_queueMutex);
        target = m_published;
    }
    std::unique_lock<std::mutex> lock(m_queueMutex);
    // rt24b: Drain com watchdog + recuperacao (idem publish).
    uint64_t lastCompleted = m_completed;
    auto lastProgress = std::chrono::steady_clock::now();
    while (m_completed < target && !m_stop &&
           !m_streamDead.load(std::memory_order_relaxed))
    {
        // rt24c: idem publish -- wait_for lancando no Drain
        // (caminho do Initialize/boot via RunOnWorker) nao
        // pode derrubar a inicializacao; stream morto
        // declarado libera quem espera, log nomeado fora do
        // mutex, declare idempotente.
        bool waitDone = false;
        try
        {
            waitDone = m_doneCv.wait_for(lock, std::chrono::seconds(1), [&]
                                         { return m_completed >= target || m_stop; });
        }
        catch (const std::exception &e)
        {
            char ebuf[320];
            std::snprintf(ebuf, sizeof(ebuf),
                          "GS-WATCHDOG rt27 drain_wait_exception what=%s: "
                          "stream GS declarado morto, pendentes descartados "
                          "contados, drain liberado",
                          e.what());
            lock.unlock();
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
            urban::log::write(urban::log::Category::Gs,
                              urban::log::Level::Error, ebuf);
#else
            std::fprintf(stderr, "%s\n", ebuf);
#endif
            lock.lock();
            if (ur::gs::gpu_fault_recovery(
                    false, m_streamDead.load(std::memory_order_relaxed)) ==
                ur::gs::GpuFaultRecovery::DeclareStreamDeadDrop)
                DeclareStreamDeadLocked("watchdog drain exception rt27");
            break;
        }
        catch (...)
        {
            lock.unlock();
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
            urban::log::write(urban::log::Category::Gs,
                              urban::log::Level::Error,
                              "GS-WATCHDOG rt27 drain_wait_exception "
                              "what=unknown: stream GS declarado morto, "
                              "pendentes descartados contados, drain liberado");
#endif
            lock.lock();
            if (ur::gs::gpu_fault_recovery(
                    false, m_streamDead.load(std::memory_order_relaxed)) ==
                ur::gs::GpuFaultRecovery::DeclareStreamDeadDrop)
                DeclareStreamDeadLocked("watchdog drain exception rt27");
            break;
        }
        if (waitDone)
            break;
        if (m_completed != lastCompleted)
        {
            lastCompleted = m_completed;
            lastProgress = std::chrono::steady_clock::now();
            continue;
        }
        const uint64_t noProgressMs = uint64_t(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - lastProgress).count());
        if (ur::gs::gpu_watchdog_decision(
                noProgressMs, ur::gs::kGpuWatchdogDeadMs) ==
            ur::gs::GpuWatchdogDecision::DeclareDeadDrop)
        {
            DeclareStreamDeadLocked("watchdog drain rt27");
            break;
        }
        char wbuf[320];
        const uint64_t nowUs = queueNowUs();
        const uint64_t execStart = m_workerExecStartUs.load(std::memory_order_relaxed);
        std::snprintf(wbuf, sizeof(wbuf),
                      "GS-WATCHDOG rt27 drain_wait completed=%llu target=%llu pending=%zu worker_stage=%u present_stage=%u worker_chunk=%llu exec_age_ms=%llu no_progress_ms=%llu",
                      (unsigned long long)m_completed,
                      (unsigned long long)target, m_pending.size(),
                      m_workerStage.load(std::memory_order_relaxed),
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
                      ps2_switch_present::presentStage(),
#else
                      0u,
#endif
                      (unsigned long long)m_workerChunkSeq.load(std::memory_order_relaxed),
                      (unsigned long long)(execStart && nowUs > execStart ? (nowUs - execStart) / 1000u : 0u),
                      (unsigned long long)noProgressMs);
        lock.unlock();
        urban::log::write(urban::log::Category::Gs, urban::log::Level::Error, wbuf);
        lock.lock();
    }
}

// rt27 watchdog independente (log w1g6: present para
// 1140/66,96s, heartbeat para 67,82s, EE gira 94% ate
// 73,32s, zero excecao/watchdog/stream -- silencioso). O
// watchdog rt24b so avaliava dentro de publish/drain do EE;
// EE girando sem publicar = nunca avaliava. Esta thread
// avalia sozinha: pendente>0 sem progresso do worker =
// stall nomeado a cada 1s (stage/present_stage/chunk/
// exec_age persistidos no log com flush por linha) e, no
// teto kGpuWatchdogDeadMs, stream morto declarado com a
// MESMA recuperacao rt24b (sem enfraquecer watchdog/
// fallback). Sem pendente = ocioso legitimo, nunca declara.
// Causa nao e declarada: stall nomeia onde parou, nao por que.
void GSThreadedBackend::WatchdogLoop()
{
    uint64_t lastCompleted = 0;
    auto lastProgress = std::chrono::steady_clock::now();
    auto lastWarn = lastProgress;
    bool haveBase = false;
    while (!m_watchdogStop.load(std::memory_order_relaxed))
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        if (m_streamDead.load(std::memory_order_relaxed))
            continue;
        uint64_t completed = 0, published = 0;
        size_t pending = 0;
        {
            std::unique_lock<std::mutex> lock(m_queueMutex,
                                              std::try_to_lock);
            if (!lock.owns_lock())
                continue;  // mutex ocupado: proximo tick
            completed = m_completed;
            published = m_published;
            pending = m_pending.size();
            if (m_stop)
                return;
        }
        const auto now = std::chrono::steady_clock::now();
        if (!haveBase || completed != lastCompleted || pending == 0)
        {
            lastCompleted = completed;
            lastProgress = now;
            haveBase = true;
            continue;
        }
        const uint64_t noProgressMs = uint64_t(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                now - lastProgress).count());
        if (noProgressMs < 1000)
            continue;
        const bool declare = ur::gs::gpu_watchdog_stall_declare(
            false, pending, noProgressMs,
            ur::gs::kGpuWatchdogDeadMs);
        if (!declare &&
            std::chrono::duration_cast<std::chrono::milliseconds>(
                now - lastWarn).count() < 1000)
            continue;
        lastWarn = now;
        const uint64_t nowUs = queueNowUs();
        const uint64_t execStart =
            m_workerExecStartUs.load(std::memory_order_relaxed);
        char wbuf[384];
        std::snprintf(wbuf, sizeof(wbuf),
                      "GS-WATCHDOG rt27 stall_%s pending=%zu completed=%llu published=%llu worker_stage=%u present_stage=%u worker_chunk=%llu exec_age_ms=%llu no_progress_ms=%llu present_pending=%d",
                      declare ? "dead" : "warn", pending,
                      (unsigned long long)completed,
                      (unsigned long long)published,
                      m_workerStage.load(std::memory_order_relaxed),
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
                      ps2_switch_present::presentStage(),
#else
                      0u,
#endif
                      (unsigned long long)m_workerChunkSeq.load(
                          std::memory_order_relaxed),
                      (unsigned long long)(execStart && nowUs > execStart
                                               ? (nowUs - execStart) / 1000u
                                               : 0u),
                      (unsigned long long)noProgressMs,
                      m_presentPending.load(std::memory_order_relaxed)
                          ? 1 : 0);
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
        urban::log::write(urban::log::Category::Gs,
                          urban::log::Level::Error, wbuf);
        if (declare)
            urban::log::appendCrashLine(wbuf);  // sobrevive crash
#else
        std::fprintf(stderr, "%s\n", wbuf);
#endif
        if (declare)
        {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            DeclareStreamDeadLocked("watchdog stall rt27");
        }
    }
}

void GSThreadedBackend::WorkerLoop()
{
    m_workerStarted.store(true, std::memory_order_release);
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
    ps2x::switch_tls::initWorkerThreadTls(); // v5: this thread's TLS block (no TLS on Switch by default)
    // v6: the worker is alive; the main-loop heartbeat reads the counters.
    // v7: via urban::log::write — the old logLine() never wrote.
    urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, "gs worker: started");
    // v17.0 (itens 5/7): GS worker no core 2, prioridade acima do default.
    {
        const auto placed = urban::threadplace::placeCurrent(2, 0x2Bu);
        char line[128];
        std::snprintf(line, sizeof(line), "thread place: gs worker core2 mask=0x%x prio=0x%x fourCores=%d",
                      placed.coreMask, placed.priority, placed.fourCores ? 1 : 0);
        urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, line);
    }
#endif
    ThreadNaming::SetCurrentThreadName("GSThread");
    ThreadPriority::RaiseCurrentThread(ThreadPriority::Level::AboveNormal);
    GSPrimitiveBatch draw;
    for (;;)
    {
        std::vector<uint8_t> chunk;
        {
            std::unique_lock<std::mutex> lock(m_queueMutex);
            const uint64_t idleStartUs = queueNowUs(); // v27
            m_workCv.wait(lock, [&]
                          { return m_stop || !m_pending.empty(); });
            m_workerIdleUs.fetch_add(queueNowUs() - idleStartUs, std::memory_order_relaxed);
            if (m_stop)
            {
                m_inner.reset();
                return;
            }
            chunk = std::move(m_pending.front());
            m_pending.pop_front();
            if (!m_pendingSinceUs.empty()) // v27 idade publish->Execute
            {
                const uint64_t sinceUs = m_pendingSinceUs.front();
                m_pendingSinceUs.pop_front();
                const uint64_t ageUs = queueNowUs() > sinceUs ? queueNowUs() - sinceUs : 0u;
                m_chunkAgeUs.fetch_add(ageUs, std::memory_order_relaxed);
                queueStoreMax(m_chunkAgeMaxUs, ageUs);
            }
        }
        if (m_streamDead.load(std::memory_order_relaxed))
        {
            // rt24b: worker destravou depois do watchdog;
            // estado com gap nunca volta a desenhar.
            m_watchdogDroppedChunks.fetch_add(1, std::memory_order_relaxed);
            m_watchdogDroppedBytes.fetch_add(chunk.size(),
                                             std::memory_order_relaxed);
            {
                std::lock_guard<std::mutex> lock(m_queueMutex);
                ++m_completed;
                if (m_spare.size() < 64u)
                    m_spare.push_back(std::move(chunk));
            }
            m_doneCv.notify_all();
            continue;
        }
        {
            std::lock_guard<std::mutex> exec(m_execMutex);
            // v10: worker busy time — how long Execute() actually runs.
            const auto execStart = std::chrono::steady_clock::now();
            m_workerExecStartUs.store(queueNowUs(), std::memory_order_relaxed); // rt24
            m_workerChunkSeq.fetch_add(1u, std::memory_order_relaxed);
            try
            {
                Execute(chunk, draw);
            }
            catch (...)
            {
                // v17.1 (crash na seleção de personagens, log para sem
                // erro): exceção no worker (bad_alloc na carga da cena)
                // terminava o processo em silêncio. Loga e segue para o
                // próximo chunk; o estado pode ter artefato de um quadro,
                // nunca um fechamento sem explicação.
                static std::atomic<uint64_t> exceptions{0};
                const uint64_t n = exceptions.fetch_add(1, std::memory_order_relaxed) + 1;
                if (n <= 8 || n % 100 == 0)
                {
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
                    char line[128];
                    std::snprintf(line, sizeof(line),
                                  "gs worker: exception in Execute (#%llu) — chunk dropped, continuing",
                                  static_cast<unsigned long long>(n));
                    urban::log::write(urban::log::Category::Gs, urban::log::Level::Error, line);
#else
                    std::fprintf(stderr, "gs worker: exception in Execute (#%llu) — chunk dropped\n",
                                 static_cast<unsigned long long>(n));
#endif
                }
            }
            const auto execEnd = std::chrono::steady_clock::now();
            const uint64_t execUs =
                static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(execEnd - execStart).count());
            m_workerBusyUs.fetch_add(execUs, std::memory_order_relaxed);
            queueStoreMax(m_execMaxUs, execUs); // v27
            m_workerBusyChunks.fetch_add(1u, std::memory_order_relaxed);
        }
        m_workerStage.store(0, std::memory_order_relaxed);
        m_workerExecStartUs.store(0, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            ++m_completed;
            if (m_spare.size() < 64u)
                m_spare.push_back(std::move(chunk));
        }
        m_doneCv.notify_all();
    }
}

void GSThreadedBackend::Execute(const std::vector<uint8_t> &chunk, GSPrimitiveBatch &draw)
{
    const uint8_t *data = chunk.data();
    const size_t size = chunk.size();
    size_t offset = 0u;
    while (offset + 5u <= size)
    {
        const Op op = static_cast<Op>(data[offset]);
        m_workerStage.store(static_cast<uint32_t>(op), std::memory_order_relaxed); // rt24
        const uint32_t length = readAt<uint32_t>(data + offset + 1u);
        const uint8_t *payload = data + offset + 5u;
        offset += 5u + length;
        switch (op)
        {
        case Op::Mxcsr:
            _mm_setcsr(readAt<uint32_t>(payload));
            break;
        case Op::Submit:
            if (!discardDraws())
                m_inner->Submit(readAt<GSPrimitiveBatch>(payload));
            break;
        case Op::LoadClut:
        {
            const LoadClutArgs args = readAt<LoadClutArgs>(payload);
            m_inner->LoadClut(args.tex0, args.texclut);
            break;
        }
        case Op::BeginTransfer:
            m_inner->BeginTransfer(readAt<GSTransferCommand>(payload));
            break;
        case Op::Upload:
            m_inner->UploadImage(payload, length);
            break;
        case Op::TextureFlush:
            m_inner->TextureFlush();
            break;
        case Op::WriteVram:
        {
            const WriteVramArgs a = readAt<WriteVramArgs>(payload);
            m_inner->WriteVram(a.psm, a.base, a.bw, a.x, a.y, a.value);
            break;
        }
        case Op::Sync:
            m_inner->Sync(readAt<GSSyncReason>(payload));
            break;
        case Op::DrawState:
            std::memcpy(&draw.state, payload, sizeof(draw.state));
            break;
        case Op::Vertices:
            std::memcpy(&draw, payload, offsetof(GSPrimitiveBatch, state));
            if (!discardDraws())
                m_inner->Submit(draw);
            break;
        case Op::Present:
        {
            // v20.00 A: o resultado decide se o proximo present pode
            // ser assincrono (so com present direto da GPU provado;
            // recusa/fallback software volta ao sincrono no latch
            // seguinte, sem perder a imagem) e libera o coalescing.
            PresentationFrame frame = m_inner->Present(readAt<GSPresentationRequest>(payload));
            m_lastPresentGpu.store(frame.gpuPresented, std::memory_order_release);
            if (!frame.gpuPresented && frame)
            {
                std::lock_guard<std::mutex> lock(m_swFrameMutex);
                m_swLatest = std::move(frame);
                m_swHasFrame = true;
            }
            m_presentPending.store(false, std::memory_order_release);
            break;
        }
        case Op::Call:
            (*readAt<const std::function<void()> *>(payload))();
            break;
        case Op::RawGif:
            // PCSX2's GIF parser loads whole qwords with aligned vector loads; the queue packs records at any byte.
            // Back ends that accept unaligned (GS novo feed_bytes) skip the copy.
            if ((reinterpret_cast<uintptr_t>(payload) & 15u) != 0u && !m_inner->RawGifAcceptsUnaligned())
            {
                // v5: PS2X_TLS_STORAGE — plain static on Switch (no TLS
                // there). Execute() runs only on the GS worker thread.
                static PS2X_TLS_STORAGE std::vector<__m128> aligned;
                aligned.resize((length + 15u) / 16u);
                std::memcpy(aligned.data(), payload, length);
                m_inner->RawGif(reinterpret_cast<const uint8_t *>(aligned.data()), length);
            }
            else
                m_inner->RawGif(payload, length);
            break;
        case Op::VSync:
            m_inner->VSync(readAt<GSVSyncRegs>(payload));
            break;
        case Op::GsReset:
            m_inner->GsReset();
            break;
        }
    }
}

void GSThreadedBackend::RunOnWorker(const std::function<void()> &function) const
{
    auto *self = const_cast<GSThreadedBackend *>(this);
    const std::function<void()> *pointer = &function;
    self->Enqueue(Op::Call, &pointer, sizeof(pointer));
    Drain();
}

void GSThreadedBackend::Initialize(uint8_t *vram, uint32_t vramSize)
{
    RunOnWorker([&] { m_inner->Initialize(vram, vramSize); });
}

void GSThreadedBackend::Reset()
{
    RunOnWorker([&] { m_inner->Reset(); });
}

void GSThreadedBackend::Submit(const GSPrimitiveBatch &batch)
{
    Enqueue(Op::Submit, &batch, sizeof(batch));
}

void GSThreadedBackend::LoadClut(const GSTex0Reg &tex0, const GSTexClutReg &texclut)
{
    const LoadClutArgs args{tex0, texclut};
    Enqueue(Op::LoadClut, &args, sizeof(args));
}

void GSThreadedBackend::BeginTransfer(const GSTransferCommand &command)
{
    const int mode = asyncReadbackMode();
    const GSBitBltBuf &b = command.bitbltbuf;
    const uint32_t bpp = bitsPerPixel(b.spsm);
    // "all" takes blocks up to 16x16: Urban Reign's flare color read becomes 1x16..7x16 when the sun nears the screen
    // edge, and those stayed synchronous (~3% of the game thread with 8 fighters; docs/PROGRESS.md §64).
    const uint32_t tinyLimit = mode == 2 ? 16u : 8u;
    const bool tiny = command.direction == 1u && command.trxreg.rrw != 0u && command.trxreg.rrh != 0u &&
                      command.trxreg.rrw <= tinyLimit && command.trxreg.rrh <= tinyLimit && bpp != 0u;
    if (mode != 0 && tiny && (mode == 2 || isDepthFormat(b.spsm)))
    {
        const ReadbackKey key{b.sbp, b.sbw, b.spsm, static_cast<uint16_t>(command.trxreg.rrw), static_cast<uint16_t>(command.trxreg.rrh)};
        bool hit = false;
        {
            std::lock_guard<std::mutex> lock(g_readback.mutex);
            const auto it = g_readback.cache.find(key);
            hit = it != g_readback.cache.end();
            if (hit)
            {
                g_readback.serve = it->second;
                g_readback.servePos = 0u;
                g_readback.serving = true;
                g_readback.capturing = false;
                g_readback.refresh.emplace_back(key, command);
                g_readback.inner = m_inner.get();
                ++g_readback.hits;
            }
            else
            {
                g_readback.serving = false;
                g_readback.capturing = true;
                g_readback.captureKey = key;
                g_readback.captureExpected = static_cast<size_t>(command.trxreg.rrw) * command.trxreg.rrh * bpp / 8u;
                g_readback.capture.clear();
                ++g_readback.misses;
            }
        }
        if (hit)
        {
            // The GS thread reads the new block when it gets there, in order with the draws before it.
            static const std::function<void()> refresher = []
            {
                for (;;)
                {
                    std::pair<ReadbackKey, GSTransferCommand> job;
                    GSRasterBackend *inner = nullptr;
                    {
                        std::lock_guard<std::mutex> lock(g_readback.mutex);
                        if (g_readback.refresh.empty() || !g_readback.inner)
                            return;
                        job = g_readback.refresh.front();
                        g_readback.refresh.pop_front();
                        inner = g_readback.inner;
                    }
                    // On the GPU back end the read itself does not wait either (a synchronous one waited for
                    // everything queued before it: ~half the GS thread at 2x internal resolution with 8 fighters).
                    if (auto *gpu = dynamic_cast<GSGpuBackend *>(inner))
                    {
                        const ReadbackKey key = job.first;
                        if (gpu->BeginDownloadAsync(job.second, [key](std::vector<uint8_t> &&bytes)
                                                    {
                                                        std::lock_guard<std::mutex> lock(g_readback.mutex);
                                                        g_readback.cache[key] = std::move(bytes);
                                                    }))
                            continue;
                    }
                    // PCSX2's GS: the stream's own transfer is the game's (TRXDIR=1 went through the GIF); the
                    // refresh reads the area beside it (PROGRESS §83).
                    if (auto *pcsx2 = dynamic_cast<GSPcsx2Backend *>(inner))
                    {
                        std::vector<uint8_t> bytes;
                        if (pcsx2->ReadTransfer(job.second, bytes) && !bytes.empty())
                        {
                            std::lock_guard<std::mutex> lock(g_readback.mutex);
                            g_readback.cache[job.first] = std::move(bytes);
                        }
                        continue;
                    }
                    inner->BeginTransfer(job.second);
                    std::vector<uint8_t> bytes(static_cast<size_t>(job.second.trxreg.rrw) * job.second.trxreg.rrh *
                                               bitsPerPixel(job.second.bitbltbuf.spsm) / 8u);
                    const uint32_t got = inner->ConsumeLocalToHostBytes(bytes.data(), static_cast<uint32_t>(bytes.size()));
                    if (got == bytes.size())
                    {
                        std::lock_guard<std::mutex> lock(g_readback.mutex);
                        g_readback.cache[job.first] = std::move(bytes);
                    }
                }
            };
            const std::function<void()> *pointer = &refresher;
            Enqueue(Op::Call, &pointer, sizeof(pointer));
            return;
        }
    }
    else if (command.direction == 1u || command.direction == 2u)
    {
        std::lock_guard<std::mutex> lock(g_readback.mutex);
        g_readback.serving = false;
        g_readback.capturing = false;
    }
    Enqueue(Op::BeginTransfer, &command, sizeof(command));
}

void GSThreadedBackend::RawGif(const uint8_t *data, uint32_t sizeBytes)
{
    if (data && sizeBytes >= 16u)
        Enqueue(Op::RawGif, data, sizeBytes & ~15u);
}

// The field ends: published at once, so the GS thread presents it without waiting for more GIF data.
void GSThreadedBackend::VSync(const GSVSyncRegs &regs)
{
    Enqueue(Op::VSync, &regs, sizeof(regs));
    std::lock_guard<std::mutex> lock(m_producerMutex);
    PublishLocked();
}

void GSThreadedBackend::GsReset()
{
    Enqueue(Op::GsReset, nullptr, 0u);
}

void GSThreadedBackend::UploadImage(const uint8_t *data, uint32_t sizeBytes)
{
    Enqueue(Op::Upload, data, data ? sizeBytes : 0u);
}

void GSThreadedBackend::Flush()
{
}

void GSThreadedBackend::TextureFlush()
{
    Enqueue(Op::TextureFlush, nullptr, 0u);
}

void GSThreadedBackend::Sync(GSSyncReason reason)
{
    if (reason == GSSyncReason::Presentation && GSSharedPresent::Active())
        return;
    // v20.00 A: Sync de apresentacao assincrono em ordem na fila GS
    // (era RunOnWorker = dreno total da fila antes do Present, que
    // drenava de novo). Com present ja pendente, o Sync e coalescido:
    // o present pendente faz o flush dele no worker.
    if (reason == GSSyncReason::Presentation && m_presentAsync &&
        (m_lastPresentGpu.load(std::memory_order_acquire) || m_rawGif))
    {
        if (m_presentPending.load(std::memory_order_acquire))
            return;
        Enqueue(Op::Sync, &reason, sizeof(reason));
        std::lock_guard<std::mutex> lock(m_producerMutex);
        PublishLocked();
        m_presentSyncEnqueued.fetch_add(1u, std::memory_order_relaxed);
        return;
    }
    if (reason == GSSyncReason::Finish)
    {
        Enqueue(Op::Sync, &reason, sizeof(reason));
        return;
    }
    RunOnWorker([&] { m_inner->Sync(reason); });
}

PresentationFrame GSThreadedBackend::Present(const GSPresentationRequest &request)
{
    if (GSSharedPresent::Active())
    {
        Enqueue(Op::Present, &request, sizeof(request));
        std::lock_guard<std::mutex> lock(m_producerMutex);
        PublishLocked();
        return {};
    }
    // v20.00 A: present assincrono coalescido (ver cardPresentAsync-
    // Decision). Enfileira em ordem atras do trabalho ja publicado e
    // volta na hora: a main nao drena mais a fila GS por present
    // (up=41-45 ms/loop no v19.5) e presents stale intermediarios sao
    // coalescidos em vez de blitar a mesma imagem. O frame vazio diz
    // ao latch/main que nao ha pixels p/ reapresentar (o blit direto
    // ja vai p/ a swapchain no worker), igual ao caminho shared.
    // 22/12/2026 pacing SW: backend novo (rawGif, gpuPresented=false)
    // nunca entrava no async (exigia lastPresentGpu) e cada latch
    // drenava a fila GS inteira 2x (Sync+Present RunOnWorker).
    // Agora: enfileira 1 present, coalesce os stale, devolve copia
    // do ultimo frame completo do worker. Sem card, sem 2a VRAM:
    // so handoff do frame ja produzido. gs_present_async_off reverte.
    if (m_presentAsync && m_rawGif &&
        !m_lastPresentGpu.load(std::memory_order_acquire))
    {
        if (m_presentPending.exchange(true, std::memory_order_acq_rel))
        {
            m_presentAsyncCoalesced.fetch_add(1u, std::memory_order_relaxed);
        }
        else
        {
            Enqueue(Op::Present, &request, sizeof(request));
            std::lock_guard<std::mutex> lock(m_producerMutex);
            PublishLocked();
            m_presentAsyncEnqueued.fetch_add(1u, std::memory_order_relaxed);
        }
        std::lock_guard<std::mutex> lock(m_swFrameMutex);
        if (!m_swHasFrame)
            return {};
        PresentationFrame out = m_swLatest;
        out.newContent = out.contentSeq != m_swReturnedSeq;
        m_swReturnedSeq = out.contentSeq;
        return out;
    }
    switch (urban::gs_card::cardPresentAsyncDecision(
        m_presentAsync, m_lastPresentGpu.load(std::memory_order_acquire),
        m_presentPending.load(std::memory_order_acquire)))
    {
    case urban::gs_card::CardPresentAsync::kCoalesce:
        m_presentAsyncCoalesced.fetch_add(1u, std::memory_order_relaxed);
        return {};
    case urban::gs_card::CardPresentAsync::kEnqueue:
        if (m_presentPending.exchange(true, std::memory_order_acq_rel))
        {
            m_presentAsyncCoalesced.fetch_add(1u, std::memory_order_relaxed);
            return {};
        }
        Enqueue(Op::Present, &request, sizeof(request));
        {
            std::lock_guard<std::mutex> lock(m_producerMutex);
            PublishLocked();
        }
        m_presentAsyncEnqueued.fetch_add(1u, std::memory_order_relaxed);
        return {};
    case urban::gs_card::CardPresentAsync::kSync:
        break;
    }
    PresentationFrame frame;
    RunOnWorker([&] { frame = m_inner->Present(request); });
    m_lastPresentGpu.store(frame.gpuPresented, std::memory_order_release);
    return frame;
}

bool GSThreadedBackend::ClearFramebuffer(const GSContext &context, uint32_t rgba)
{
    bool result = false;
    RunOnWorker([&] { result = m_inner->ClearFramebuffer(context, rgba); });
    return result;
}

// Save state loaded: a readback being served or captured belongs to the session before it (the cache stays).
void ps2xGsResetAsyncReadback()
{
    std::lock_guard<std::mutex> lock(g_readback.mutex);
    g_readback.serving = false;
    g_readback.capturing = false;
    g_readback.refresh.clear();
}

uint32_t GSThreadedBackend::ConsumeLocalToHostBytes(uint8_t *dst, uint32_t maxBytes)
{
    {
        std::lock_guard<std::mutex> lock(g_readback.mutex);
        if (g_readback.serving)
        {
            const size_t count = std::min<size_t>(maxBytes, g_readback.serve.size() - g_readback.servePos);
            if (dst && count)
                std::memcpy(dst, g_readback.serve.data() + g_readback.servePos, count);
            g_readback.servePos += count;
            if (g_readback.servePos >= g_readback.serve.size())
                g_readback.serving = false;
            return static_cast<uint32_t>(count);
        }
    }
    uint32_t result = 0u;
    RunOnWorker([&] { result = m_inner->ConsumeLocalToHostBytes(dst, maxBytes); });
    std::lock_guard<std::mutex> lock(g_readback.mutex);
    if (g_readback.capturing && dst && result)
    {
        g_readback.capture.insert(g_readback.capture.end(), dst, dst + result);
        if (g_readback.capture.size() >= g_readback.captureExpected)
        {
            g_readback.capture.resize(g_readback.captureExpected);
            g_readback.cache[g_readback.captureKey] = g_readback.capture;
            g_readback.capturing = false;
        }
    }
    return result;
}

uint32_t GSThreadedBackend::ReadVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const
{
    uint32_t result = 0u;
    RunOnWorker([&] { result = m_inner->ReadVram(psm, base, bw, x, y); });
    return result;
}

void GSThreadedBackend::WriteVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value)
{
    const WriteVramArgs args{psm, base, bw, x, y, value};
    Enqueue(Op::WriteVram, &args, sizeof(args));
}

void GSThreadedBackend::SnapshotVram(std::vector<uint8_t> &out) const
{
    RunOnWorker([&] { m_inner->SnapshotVram(out); });
}

GSTransferSnapshot GSThreadedBackend::GetTransferSnapshot() const
{
    GSTransferSnapshot result;
    RunOnWorker([&] { result = m_inner->GetTransferSnapshot(); });
    return result;
}

bool GSThreadedBackend::ExportState(GSBackendState &out)
{
    bool result = false;
    RunOnWorker([&]
                {
        auto *access = dynamic_cast<GSBackendStateAccess *>(m_inner.get());
        result = access && access->ExportState(out); });
    return result;
}

bool GSThreadedBackend::ImportState(const GSBackendState &state)
{
    bool result = false;
    RunOnWorker([&]
                {
        auto *access = dynamic_cast<GSBackendStateAccess *>(m_inner.get());
        result = access && access->ImportState(state); });
    return result;
}
