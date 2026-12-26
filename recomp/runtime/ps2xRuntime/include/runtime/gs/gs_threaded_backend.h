#pragma once

#include "runtime/gs/gs_backend.h"
#include "runtime/gs/gs_backend_state.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

class GSThreadedBackend final : public GSRasterBackend, public GSBackendStateAccess
{
public:
    explicit GSThreadedBackend(std::unique_ptr<GSRasterBackend> inner);
    ~GSThreadedBackend() override;

    static std::unique_ptr<GSRasterBackend> MakeDefault();
    static void SetEnabledByDefault(bool enabled);
    static void SetGpuByDefault(bool enabled);

    void Initialize(uint8_t *vram, uint32_t vramSize) override;
    void Reset() override;

    void Submit(const GSPrimitiveBatch &batch) override;
    void LoadClut(const GSTex0Reg &tex0, const GSTexClutReg &texclut) override;

    void BeginTransfer(const GSTransferCommand &command) override;
    void UploadImage(const uint8_t *data, uint32_t sizeBytes) override;

    void Flush() override;
    void TextureFlush() override;
    void Sync(GSSyncReason reason) override;
    PresentationFrame Present(const GSPresentationRequest &request) override;

    bool ClearFramebuffer(const GSContext &context, uint32_t rgba) override;
    uint32_t ConsumeLocalToHostBytes(uint8_t *dst, uint32_t maxBytes) override;

    uint32_t ReadVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const override;
    void WriteVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value) override;
    void SnapshotVram(std::vector<uint8_t> &out) const override;
    GSTransferSnapshot GetTransferSnapshot() const override;

    bool WantsRawGif() const override { return m_rawGif; }
    void RawGif(const uint8_t *data, uint32_t sizeBytes) override;
    void VSync(const GSVSyncRegs &regs) override;
    void GsReset() override;

    bool ExportState(GSBackendState &out) override;
    bool ImportState(const GSBackendState &state) override;

    GSRasterBackend &Inner() { return *m_inner; }

    // v6 diagnostics: GS worker queue depth / completed chunks (mutex-guarded),
    // and whether the worker thread has started (set on WorkerLoop entry).
    size_t pendingChunks() const
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        return m_pending.size();
    }
    uint64_t completedChunks() const
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        return m_completed;
    }
    bool workerStarted() const { return m_workerStarted.load(std::memory_order_acquire); }
    // v10 diagnostics: total time the worker spent inside Execute() (busy)
    // and how many chunks it executed. Atomics: the worker writes, the
    // heartbeat reads. Busy rate near 100% of wall time = GS-bound.
    uint64_t workerBusyUs() const { return m_workerBusyUs.load(std::memory_order_relaxed); }
    uint64_t workerBusyChunks() const { return m_workerBusyChunks.load(std::memory_order_relaxed); }
    // v20.00 frente A (ritmo/entrega): contadores do present
    // assincrono coalescido + espera do produtor na fila fina.
    // Lidos pelo heartbeat (ps2_switch_present::gsPresentStats).
    struct PresentStats
    {
        uint64_t asyncEnqueued = 0, asyncCoalesced = 0, syncEnqueued = 0;
        uint64_t publishWaitUs = 0, publishWaits = 0, publishedBytes = 0;
        uint64_t publishedChunks = 0, pendingChunks = 0;
        // v27 fila GS: profundidade max, idade do chunk (publish ->
        // inicio do Execute) soma/max, Execute max, idle do worker
        // esperando trabalho, espera max do produtor por vaga.
        uint64_t queueDepthMax = 0, chunkAgeUs = 0, chunkAgeMaxUs = 0;
        uint64_t execMaxUs = 0, workerIdleUs = 0, publishWaitMaxUs = 0;
        uint32_t publishBytes = 0;
        bool asyncEnabled = false, presentPending = false, lastPresentGpu = false;
    };
    PresentStats presentStats() const
    {
        PresentStats s;
        s.asyncEnqueued = m_presentAsyncEnqueued.load(std::memory_order_relaxed);
        s.asyncCoalesced = m_presentAsyncCoalesced.load(std::memory_order_relaxed);
        s.syncEnqueued = m_presentSyncEnqueued.load(std::memory_order_relaxed);
        s.publishWaitUs = m_publishWaitUs.load(std::memory_order_relaxed);
        s.publishWaits = m_publishWaits.load(std::memory_order_relaxed);
        s.publishedBytes = m_publishedBytes.load(std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            s.publishedChunks = m_published;
            s.pendingChunks = m_pending.size();
            s.queueDepthMax = m_queueDepthMax;
        }
        s.chunkAgeUs = m_chunkAgeUs.load(std::memory_order_relaxed);
        s.chunkAgeMaxUs = m_chunkAgeMaxUs.load(std::memory_order_relaxed);
        s.execMaxUs = m_execMaxUs.load(std::memory_order_relaxed);
        s.workerIdleUs = m_workerIdleUs.load(std::memory_order_relaxed);
        s.publishWaitMaxUs = m_publishWaitMaxUs.load(std::memory_order_relaxed);
        s.publishBytes = m_publishBytes;
        s.asyncEnabled = m_presentAsync;
        s.presentPending = m_presentPending.load(std::memory_order_relaxed);
        s.lastPresentGpu = m_lastPresentGpu.load(std::memory_order_relaxed);
        return s;
    }

private:
    enum class Op : uint8_t
    {
        Mxcsr,
        Submit,
        LoadClut,
        BeginTransfer,
        Upload,
        TextureFlush,
        WriteVram,
        Sync,
        Present,
        DrawState,
        Vertices,
        Call,
        RawGif,
        VSync,
        GsReset,
    };

    void Enqueue(Op op, const void *payload, uint32_t size);
    void PublishLocked();
    void Drain() const;
    void RunOnWorker(const std::function<void()> &function) const;
    void WorkerLoop();
    void WatchdogLoop();  // rt27 independente
    void Execute(const std::vector<uint8_t> &chunk, GSPrimitiveBatch &draw);

    std::unique_ptr<GSRasterBackend> m_inner;
    bool m_rawGif = false; // m_inner->WantsRawGif(), read without going to the worker

    mutable std::mutex m_producerMutex;
    std::vector<uint8_t> m_open;
    uint32_t m_lastMxcsr = UINT32_MAX;
    GSDrawState m_lastDrawState{};
    bool m_drawStateValid = false;
    bool m_compactQueue = true;
    size_t m_queueChunkLimit = 8u;
    // v20.00 A: chunk de publicacao (16 KB fila fina; 64 KB com
    // gs_queue_fine_off) e present assincrono coalescido
    // (gs_present_async_off reverte p/ dreno sincrono duplo v19.5).
    uint32_t m_publishBytes = 64u * 1024u;
    bool m_presentAsync = false;
    mutable std::atomic<bool> m_presentPending{false};
    mutable std::atomic<bool> m_lastPresentGpu{false};
    mutable std::atomic<uint64_t> m_presentAsyncEnqueued{0u};
    mutable std::atomic<uint64_t> m_presentAsyncCoalesced{0u};
    mutable std::atomic<uint64_t> m_presentSyncEnqueued{0u};
    // 22/12/2026 pacing SW (backend novo, WantsRawGif): ultimo frame
    // completo produzido no worker; a main devolve copia dele sem
    // drenar a fila GS (present sincrono = up~150ms/loop, tela
    // engasgando com vsync alto). Coalescing igual ao caminho GPU.
    mutable std::mutex m_swFrameMutex;
    PresentationFrame m_swLatest;
    bool m_swHasFrame = false;
    uint64_t m_swReturnedSeq = ~0ull;
    mutable std::atomic<uint64_t> m_publishWaitUs{0u};
    mutable std::atomic<uint64_t> m_publishWaits{0u};
    mutable std::atomic<uint64_t> m_publishedBytes{0u};

    mutable std::mutex m_queueMutex;
    mutable std::condition_variable m_workCv;
    mutable std::condition_variable m_doneCv;
    std::deque<std::vector<uint8_t>> m_pending;
    mutable std::deque<uint64_t> m_pendingSinceUs; // v27 idade do chunk
    mutable uint64_t m_queueDepthMax = 0; // v27 (sob m_queueMutex)
    std::vector<std::vector<uint8_t>> m_spare;
    // rt27b quarentena (sob m_queueMutex): chunks/buffers que
    // estavam na fila/spare quando o stream foi declarado
    // morto. Nunca reusados nem liberados antes do destrutor:
    // thread antiga pode ainda ter ponteiro p/ dentro deles.
    std::deque<std::vector<uint8_t>> m_quarantine;
    uint64_t m_published = 0u;
    uint64_t m_completed = 0u;
    bool m_stop = false;

    mutable std::mutex m_execMutex;
    std::thread m_worker;
    std::thread m_watchdog;  // rt27: avalia stall sem EE
    std::atomic<bool> m_watchdogStop{false};
    std::atomic<bool> m_workerStarted{false}; // v6: set on WorkerLoop entry
    std::atomic<uint64_t> m_workerBusyUs{0u};     // v10: Execute() wall time
    std::atomic<uint64_t> m_workerBusyChunks{0u}; // v10: Execute() calls
    // v27 fila GS (atomicos: produtor/worker escrevem, heartbeat le)
    mutable std::atomic<uint64_t> m_chunkAgeUs{0u}, m_chunkAgeMaxUs{0u};
    mutable std::atomic<uint64_t> m_execMaxUs{0u}, m_workerIdleUs{0u};
    // rt24 watchdog travamento (log sepu): stage do worker
    // (Op em execucao + inicio do chunk) p/ publish/drain
    // nomearem onde o worker esta preso quando a fila enche.
    mutable std::atomic<uint32_t> m_workerStage{0u};
    mutable std::atomic<uint64_t> m_workerExecStartUs{0u};
    mutable std::atomic<uint64_t> m_workerChunkSeq{0u};
    mutable std::atomic<uint64_t> m_publishWaitMaxUs{0u};
    // rt24b (bloqueio GPT): watchdog com recuperacao. Sem
    // progresso do worker por kGpuWatchdogDeadMs, o stream GS
    // e declarado morto: pendentes descartados contados,
    // publish/drain devolvem o controle e chunks novos sao
    // descartados no publish (EE segue, tela no ultimo
    // frame/fallback). Worker preso e vazado; se destravar,
    // descarta chunks sem executar (estado com gap nunca
    // volta a desenhar).
    mutable std::atomic<bool> m_streamDead{false};
    mutable std::atomic<uint64_t> m_watchdogDroppedChunks{0u};
    mutable std::atomic<uint64_t> m_watchdogDroppedBytes{0u};
    // rt27b heartbeat independente: seq do produtor (Enqueue
    // de trabalho GS, sem Present; store sob m_producerMutex)
    // e seq do latch de present (Present/Sync apresentacao).
    // Watchdog le os atomicos sem o mutex da fila: progresso
    // detectavel mesmo com fila vazia ou mutex contendido.
    mutable std::atomic<uint64_t> m_producerSeq{0u};
    uint64_t m_producerSeqLocal = 0u; // sob m_producerMutex
    mutable std::atomic<uint64_t> m_presentCallSeq{0u};
    // rt27b epoch do stream: sobe na declaracao de morte;
    // chunk que saiu da fila em epoch velha nunca volta ao
    // spare (quarentena contada).
    mutable std::atomic<uint64_t> m_streamEpoch{0u};
    mutable std::atomic<uint64_t> m_quarantinedChunks{0u};
    mutable std::atomic<uint64_t> m_quarantinedBytes{0u};
    // rt28: quarentena com teto (morte instantanea/OOM
    // pos-morte); despejo do mais velho contado.
    mutable std::atomic<uint64_t> m_quarantineDropped{0u};
    mutable std::atomic<uint64_t> m_stageWriteMaxMs{0u};
    // rt27b contencao do mutex da fila vista pelo watchdog
    // (try_to_lock falhando): episodios/total/max, nomeados.
    mutable std::atomic<uint64_t> m_queueLockContentionEpisodes{0u};
    mutable std::atomic<uint64_t> m_queueLockContentionMs{0u};
    mutable std::atomic<uint64_t> m_queueLockContentionMaxMs{0u};
    // Sob m_queueMutex: declara morto, quarentena pendentes.
    void DeclareStreamDeadLocked(const char *where) const;
    // Sem m_queueMutex (mutex preso e o proprio stall):
    // marca morto por atomico, fila intocada em quarentena.
    void DeclareStreamDeadNoLock(const char *where) const;
    // rt28: excecao do Execute nomeada por tipo; retorna
    // true se deve declarar stream morto (bad_alloc/
    // length_error repetido, decisao pura gpu_sink_plan).
    bool NoteExecuteException(int kind, const char *what);
    mutable std::atomic<uint64_t> m_exceptionBadAlloc{0u};
    mutable std::atomic<uint64_t> m_exceptionLength{0u};
    mutable std::atomic<uint64_t> m_exceptionOther{0u};
};
