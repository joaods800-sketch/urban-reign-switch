#include "ps2x/iop/iop_subsystem.h"
// rt71 frente B: saida audout do host (ps2_runtime.cpp).
// submitAudio do IOP alimenta o pool audout antes do
// backend legado (que no Switch so contava dropped).
extern "C" bool ps2xRt71AudioSubmit(const int16_t *samples,
                                    size_t frames);
extern "C" void ps2xRt71AudioFlush();

#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
#include "ps2_switch_tls.h" // v5: thread identity for t_onIopWorker + TLS init (no TLS on Switch)
#endif

#include "iop_service.h"
#include "iop_module_manager.h"
#include "emulator/iop_emulator.h"
#include "module_factories.h"
#include "ps2x/iop/ps2_path.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#pragma comment(lib, "Synchronization.lib") // WaitOnAddress / WakeByAddressSingle
#else
#include <climits>
#include <ctime>
#if !defined(__SWITCH__)
// Horizon has no futex: the Switch branch below polls the flag instead.
#include <linux/futex.h>
#include <sys/syscall.h>
#endif
#include <pthread.h>
#include <unistd.h>
#endif

#if defined(_M_X64) || defined(__x86_64__)
#include <immintrin.h>
#define PS2X_IOP_SPIN_PAUSE() _mm_pause()
#else
#define PS2X_IOP_SPIN_PAUSE() std::this_thread::yield()
#endif

namespace ps2x::iop
{
    namespace
    {
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
        // v5: no TLS on Switch — the "am I on the IOP worker" flag becomes
        // an explicit thread identity (recorded in workerLoop() below).
        // DeferringHost runs on both the EE thread and the IOP worker, so a
        // plain bool would be wrong: the EE must see false after the worker
        // set it. Same semantics as the thread_local bool, without TLS.
        std::atomic<std::uintptr_t> g_iopWorkerThreadId{0};
        inline bool isOnIopWorker()
        {
            return ps2x::switch_tls::isCurrentThread(g_iopWorkerThreadId);
        }
#else
        // True on the IOP worker thread while it runs a batch (PS2X_IOP_THREAD).
        thread_local bool t_onIopWorker = false;
        inline bool isOnIopWorker()
        {
            return t_onIopWorker;
        }
#endif

        uint32_t envMicros(const char *name, uint32_t fallback)
        {
            const char *v = std::getenv(name);
            return v && *v ? static_cast<uint32_t>(std::strtoul(v, nullptr, 10)) : fallback;
        }

        // How the EE and the IOP worker wait for each other. Default: spin a few microseconds with pause, then sleep on
        // the busy flag's address (WaitOnAddress on Windows, a futex on Linux); the other side wakes it only when it
        // sees a sleeper. PS2X_IOP_SPIN=1: the old behaviour (the worker spins up to 2 ms between batches, join spins
        // forever).
        struct IopWaitPolicy
        {
            bool spinOnly = true;
            uint32_t workerSpinUs = 0u; // PS2X_IOP_WORKER_SPIN_US: idle worker spin before sleeping
            uint32_t joinSpinUs = 0u;   // PS2X_IOP_JOIN_SPIN_US: EE spin in join() before sleeping
        };

        const IopWaitPolicy &iopWaitPolicy()
        {
            static const IopWaitPolicy policy = [] {
                IopWaitPolicy p;
                const char *spin = std::getenv("PS2X_IOP_SPIN");
                p.spinOnly = spin && *spin == '1';
                // 5 us (was 20): at ~17k batches/s the 20 us spin was ~6-8 points of a core with no FPS effect (PROGRESS §75).
                p.workerSpinUs = envMicros("PS2X_IOP_WORKER_SPIN_US", 5u);
                p.joinSpinUs = envMicros("PS2X_IOP_JOIN_SPIN_US", 200u);
                std::fprintf(stderr, "[iop-thread] wait policy: %s (worker spin %u us, join spin %u us)\n",
                             p.spinOnly ? "spin (PS2X_IOP_SPIN=1)" : "spin then sleep on the address", p.workerSpinUs, p.joinSpinUs);
                return p;
            }();
            return policy;
        }

        // The batch flag the EE and the worker sleep on. A futex is a 32-bit word, so on Linux the flag is one (0/1).
#if defined(_WIN32)
        using BusyFlag = std::atomic<bool>;
#else
        using BusyFlag = std::atomic<uint32_t>;
        static_assert(sizeof(BusyFlag) == sizeof(uint32_t), "a futex word");
#endif

        // Sleeps while the flag still holds `value` (re-checked by the system, so a wake in between is not lost), at most
        // timeoutMs: the timeout is only a safety net.
        void sleepWhileFlag(BusyFlag &flag, bool value, uint32_t timeoutMs)
        {
#if defined(_WIN32)
            WaitOnAddress(&flag, &value, sizeof(value), timeoutMs);
#elif defined(__SWITCH__)
            // Horizon has no futex: poll the flag. Both callers loop on the
            // flag, so an early return is harmless; the timeout is only a
            // safety net. wakeFlag() is a no-op on Switch (polling notices
            // the change).
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
            const uint32_t wanted = value ? 1u : 0u;
            while (flag.load(std::memory_order_acquire) == wanted && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::microseconds(100));
#else
            const timespec timeout{static_cast<time_t>(timeoutMs / 1000u), static_cast<long>(timeoutMs % 1000u) * 1000000L};
            syscall(SYS_futex, reinterpret_cast<uint32_t *>(&flag), FUTEX_WAIT_PRIVATE, value ? 1u : 0u, &timeout, nullptr, 0);
#endif
        }

        void wakeFlag(BusyFlag &flag, bool all)
        {
#if defined(_WIN32)
            if (all)
                WakeByAddressAll(&flag);
            else
                WakeByAddressSingle(&flag);
#elif defined(__SWITCH__)
            (void)flag;
            (void)all; // polling sleep notices the change; nothing to wake
#else
            syscall(SYS_futex, reinterpret_cast<uint32_t *>(&flag), FUTEX_WAKE_PRIVATE, all ? INT_MAX : 1, nullptr, nullptr, 0);
#endif
        }

        // Host proxy for the threaded IOP. While a batch runs on the worker, the effects that land on the EE side -
        // writes into EE RAM (SIF DMA) and SIF command packets (they run EE handlers) - are queued and replayed in order
        // on the EE thread when it joins the batch. The EE therefore sees them at batch boundaries, as when the IOP
        // ran inline. Everything else (audio, pad, host files, EE RAM reads) is thread-safe and passes through.
        extern std::atomic<uint64_t> g_rt73IopDrained,
            g_rt73IopDrainReentrant; // rt73, definidos abaixo
        extern std::atomic<uint64_t> g_rt74IopQueueDepth,
            g_rt74IopQueueMax; // rt74, definidos abaixo
        extern std::atomic<uint64_t> g_rt75IopDrainReentrant,
            g_rt75IopDrainCapped, g_rt75IopDrainExcept,
            g_rt75IopBatchExcept; // rt75, definidos abaixo
        // rt76 frente B (CTTR MIT: contador SIF sem handler
        // por cid; RECVX MIT wait orfao; un5/vcs GPL so
        // ideia): TU IOP sem include ur_novo, espelho manual
        // de src/gs/produtor_rt76.hpp (logica pura testada
        // host). Definidos abaixo.
        void rt76RecordNoHandler(uint32_t cid, uint32_t fn,
                                 uint32_t mode);
        class DeferringHost final : public IopHost
        {
            struct Deferred; // definido abaixo (private)
        public:
            explicit DeferringHost(IopHost &inner) : m_inner(inner) {}

            void drain()
            {
                // rt73 causa SIF/ADX perdido: drain iterava
                // m_queue direto; callback do inner (SIF/RPC)
                // que enfileirasse de novo invalidava a
                // iteracao e perdia/corrompia completacao.
                // Swap-out em loop: reentrante entra na
                // proxima volta, nada se perde.
                // rt74: m_queue sem mutex -- callback do inner
                // durante o drain pode postar batch novo e o
                // worker faz push_back concorrente com o swap
                // do EE (vector race, completacao SIF/RPC
                // perdida/corrompida). Push/swap/hasPending
                // sob mutex; inner roda fora do lock.
                // rt75: callback inner (SIF/RPC) chamando
                // flush/join reentrava aqui (recursao ate
                // stack overflow no stream ADX da abertura);
                // posting continuo prendia o EE no loop;
                // excecao atravessando join() noexcept =
                // terminate (log termina abrupto, foto 4csu).
                // Reentrante nao entra (a volta externa
                // recolhe), voltas limitadas (resto fica na
                // fila p/ o proximo join, nada se perde),
                // excecao por item contida e contada.
                // Espelho de produtor_rt75.hpp (TU IOP sem
                // o include ur_novo): depth==0 entra, cap 64.
                if (m_drainDepth != 0u)
                {
                    g_rt75IopDrainReentrant.fetch_add(
                        1u, std::memory_order_relaxed);
                    return;
                }
                struct DrainGuard {
                    uint32_t &depth;
                    ~DrainGuard() { depth = 0u; }
                } guard{m_drainDepth};
                m_drainDepth = 1u;
                uint32_t rounds75 = 0u;
                for (;;)
                {
                if (rounds75 >= 64u)
                {
                    if (hasPending())
                        g_rt75IopDrainCapped.fetch_add(
                            1u, std::memory_order_relaxed);
                    break;
                }
                ++rounds75;
                std::vector<Deferred> items;
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    items.swap(m_queue);
                    g_rt74IopQueueDepth.store(
                        0u, std::memory_order_relaxed);
                }
                if (items.empty())
                    break;
                g_rt73IopDrained.fetch_add(items.size(),
                                           std::memory_order_relaxed);
                for (Deferred &item : items)
                {
                  try
                  {
                    switch (item.kind)
                    {
                    case Deferred::Kind::Write:
                        (void)m_inner.writeGuest(item.address, item.data.data(), item.data.size());
                        break;
                    case Deferred::Kind::Zero:
                        (void)m_inner.zeroGuest(item.address, item.size);
                        break;
                    case Deferred::Kind::SifCommand:
                        // rt76 CTTR: comando SIF sem handler
                        // (retorno false) contado por cid;
                        // semantica intacta (retorno ja era
                        // descartado aqui).
                        if (!m_inner.sendSifCommand(item.address, item.data.data(), item.data.size()))
                            rt76RecordNoHandler(item.address,
                                                static_cast<uint32_t>(item.size), 0u);
                        break;
                    case Deferred::Kind::RpcComplete:
                        m_inner.completeRpc(static_cast<uint64_t>(item.size));
                        break;
                    }
                  }
                  catch (...)
                  {
                    g_rt75IopDrainExcept.fetch_add(
                        1u, std::memory_order_relaxed);
                  }
                }
                if (hasPending())
                    g_rt73IopDrainReentrant.fetch_add(
                        1u, std::memory_order_relaxed);
                }
            }

            bool hasPending() const
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                return !m_queue.empty();
            }
            void pushDeferred(Deferred item);
            bool readGuest(uint32_t address, void *destination, size_t size) const override { return m_inner.readGuest(address, destination, size); }
            bool writeGuest(uint32_t address, const void *source, size_t size) override
            {
                if (!isOnIopWorker())
                    return m_inner.writeGuest(address, source, size);
                Deferred item{Deferred::Kind::Write, address, size, {}};
                item.data.assign(static_cast<const uint8_t *>(source), static_cast<const uint8_t *>(source) + size);
                pushDeferred(std::move(item));
                return true;
            }
            bool zeroGuest(uint32_t address, size_t size) override
            {
                if (!isOnIopWorker())
                    return m_inner.zeroGuest(address, size);
                pushDeferred({Deferred::Kind::Zero, address, size, {}});
                return true;
            }
            bool normalizeGuestAddress(uint32_t address, uint32_t &normalized) const override { return m_inner.normalizeGuestAddress(address, normalized); }
            bool readIopMemory(uint32_t address, void *destination, size_t size) const override { return m_inner.readIopMemory(address, destination, size); }
            bool writeIopMemory(uint32_t address, const void *source, size_t size) override { return m_inner.writeIopMemory(address, source, size); }
            bool zeroIopMemory(uint32_t address, size_t size) override { return m_inner.zeroIopMemory(address, size); }
            bool normalizeIopAddress(uint32_t address, uint32_t &normalized) const override { return m_inner.normalizeIopAddress(address, normalized); }
            uint32_t allocateIopHandle(IopHandleKind kind) override { return m_inner.allocateIopHandle(kind); }
            uint32_t allocateGuest(uint32_t size, uint32_t alignment) override { return m_inner.allocateGuest(size, alignment); }
            void freeGuest(uint32_t address) override { m_inner.freeGuest(address); }
            void audioCommand(uint32_t sid, uint32_t function, GuestBuffer send, GuestBuffer receive) override { m_inner.audioCommand(sid, function, send, receive); }
            void submitAudio(std::span<const int16_t> samples) override {
                // rt72: stereo int16 48k (SPU2) -> audout host;
                // consumido nao vai ao legado (duplo-count
                // dropped_nostream=submitted do log rt71).
                if (!ps2xRt71AudioSubmit(samples.data(),
                                         samples.size() / 2u))
                    m_inner.submitAudio(samples);
            }
            void resetAudio() override {
                ps2xRt71AudioFlush();  // rt72 parcial final sai
                m_inner.resetAudio();
            }
            std::string hostPath(HostPathKind kind) const override { return m_inner.hostPath(kind); }
            std::string translateGuestPath(std::string_view path) const override { return m_inner.translateGuestPath(path); }
            uint64_t openHostFile(std::string_view path) override { return m_inner.openHostFile(path); }
            bool hostFileSize(uint64_t handle, uint64_t &size) const override { return m_inner.hostFileSize(handle, size); }
            bool readHostFile(uint64_t handle, uint64_t offset, void *destination, size_t size, size_t &bytesRead) override
            {
                return m_inner.readHostFile(handle, offset, destination, size, bytesRead);
            }
            void closeHostFile(uint64_t handle) override { m_inner.closeHostFile(handle); }
            int32_t memoryCard(const MemoryCardRequest &request) override { return m_inner.memoryCard(request); }
            bool hasGuestFunction(uint32_t address) const override { return m_inner.hasGuestFunction(address); }
            bool invokeGuestFunction(uint64_t callToken, uint32_t address, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                                     uint32_t *resultAddress) override
            {
                return m_inner.invokeGuestFunction(callToken, address, a0, a1, a2, a3, resultAddress);
            }
            bool sendSifCommand(uint32_t commandId, const void *packet, size_t packetSize) override
            {
                if (!isOnIopWorker())
                {
                    // rt76 CTTR: sem handler por cid contado,
                    // retorno ao chamador identico.
                    const bool handled = m_inner.sendSifCommand(commandId, packet, packetSize);
                    if (!handled)
                        rt76RecordNoHandler(commandId,
                                            static_cast<uint32_t>(packetSize), 0u);
                    return handled;
                }
                Deferred item{Deferred::Kind::SifCommand, commandId, packetSize, {}};
                item.data.assign(static_cast<const uint8_t *>(packet), static_cast<const uint8_t *>(packet) + packetSize);
                pushDeferred(std::move(item));
                return true;
            }
            void completeRpc(uint64_t callToken) override
            {
                if (!isOnIopWorker())
                    return m_inner.completeRpc(callToken);
                pushDeferred(Deferred{Deferred::Kind::RpcComplete, 0u, static_cast<size_t>(callToken), {}});
            }
            bool readPad(uint32_t port, PadInputState &state) override { return m_inner.readPad(port, state); }
            void padVibration(uint32_t port, uint8_t smallMotor, uint8_t largeMotor) override { m_inner.padVibration(port, smallMotor, largeMotor); }
            bool readPadSlot(uint32_t port, uint32_t slot, PadInputState &state) override { return m_inner.readPadSlot(port, slot, state); }
            void padVibrationSlot(uint32_t port, uint32_t slot, uint8_t smallMotor, uint8_t largeMotor) override
            {
                m_inner.padVibrationSlot(port, slot, smallMotor, largeMotor);
            }
            void log(LogLevel level, std::string_view message) override { m_inner.log(level, message); }

        private:
            struct Deferred
            {
                enum class Kind : uint8_t
                {
                    Write,
                    Zero,
                    SifCommand,
                    RpcComplete // size = call token
                } kind;
                uint32_t address; // EE address, or the command id
                size_t size;
                std::vector<uint8_t> data;
            };

            IopHost &m_inner;
            uint32_t m_drainDepth = 0u; // rt75 guard reentrancia (thread EE)
            mutable std::mutex m_mutex; // rt74 push worker x swap EE
            std::vector<Deferred> m_queue; // worker appends during a batch; the EE drains after joining it
        };
        inline void DeferringHost::pushDeferred(Deferred item)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_queue.push_back(std::move(item));
            const uint64_t depth = m_queue.size();
            g_rt74IopQueueDepth.store(
                depth, std::memory_order_relaxed);
            uint64_t prev = g_rt74IopQueueMax.load(
                std::memory_order_relaxed);
            while (depth > prev &&
                   !g_rt74IopQueueMax.compare_exchange_weak(
                       prev, depth,
                       std::memory_order_relaxed))
            {
            }
        }

        // On by default (PS2X_IOP_THREAD=0 runs the IOP inline on the EE thread again). Urban Reign fight: 22 -> 25
        // game frames/s; the IOP may lag the EE by up to kMaxAsyncLagEeCycles, but every interaction catches it up.
        bool iopThreadEnabled()
        {
            static const bool enabled = [] { const char *v = std::getenv("PS2X_IOP_THREAD"); return !v || *v != '0'; }();
            return enabled;
        }

        // rt70 frente B (quit produtor SIF/IOP/ADX): tela do
        // Joao -- no quit travado o AUDIO fica mudo e o SAVE
        // funciona. Audio ADX/SPU2 vive no IOP e so avanca com
        // ciclos EE (runEeCycles) ou flush de interacao
        // (RPC/SIF/save); save vivo prova IOP basico vivo.
        // Contadores atomicos com idade separam: EE parou de
        // alimentar ciclos (run_age cresce), batch IOP travado
        // (batch_age/busy), bloco SIF perdido (sif_age cresce
        // com rpc vivo). So leitura: diag NAO faz flush (flush
        // avancaria o IOP e mascararia a espera).
        std::atomic<uint64_t> g_rt70IopRunCalls{0},
            g_rt70IopRunCycles{0}, g_rt70IopRunMs{0},
            g_rt70IopFlush{0}, g_rt70IopFlushCycles{0},
            g_rt70IopFlushMs{0}, g_rt70IopBatches{0},
            g_rt70IopBatchCycles{0}, g_rt70IopBatchMs{0},
            g_rt70IopRpc{0}, g_rt70IopRpcMs{0},
            g_rt70IopRpcEmulated{0}, g_rt70IopRpcHle{0},
            g_rt70IopSif{0}, g_rt70IopSifMs{0},
            g_rt70IopPendingEe{0};
        // rt73 frente B: residuo de ciclos postado por idade,
        // drain deferido reentrante, fila drenada sem worker.
        std::atomic<uint64_t> g_rt73IopResiduePost{0},
            g_rt73IopResidueCycles{0}, g_rt73IopDrained{0},
            g_rt73IopDrainReentrant{0}, g_rt73IopDrainNoWorker{0};
        // rt74 frente B: profundidade da fila deferida
        // SIF/RPC (hang 1qd2: pending_ee=365864, profundidade
        // desconhecida; audio intocado).
        std::atomic<uint64_t> g_rt74IopQueueDepth{0},
            g_rt74IopQueueMax{0};
        // rt75 frente B (crash abertura 4csu): drain
        // reentrante/sem limite + excecao em join() noexcept.
        std::atomic<uint64_t> g_rt75IopDrainReentrant{0},
            g_rt75IopDrainCapped{0}, g_rt75IopDrainExcept{0},
            g_rt75IopBatchExcept{0};
        // rt76 frente B: residuo velho postado com worker
        // ocupado, yields do spin do join, e tabela SIF/RPC
        // sem handler por cid/sid (CTTR MIT, espelho de
        // produtor_rt76.hpp NoHandlerTable<16>: sid repetido
        // soma, alem da capacidade overflow contado, total
        // nunca perde). Mutex so no caminho sem handler.
        std::atomic<uint64_t> g_rt76ResidueBusyPost{0},
            g_rt76JoinYield{0};
        struct Rt76NoHandlerEntry {
            uint32_t sid = 0, last_fn = 0, last_mode = 0;
            uint64_t count = 0, last_ms = 0;
            bool used = false;
        };
        std::mutex g_rt76NoHandlerMutex;
        Rt76NoHandlerEntry g_rt76NoHandler[16]{};
        uint64_t g_rt76NoHandlerTotal = 0,
                 g_rt76NoHandlerOverflow = 0,
                 g_rt76NoHandlerLastMs = 0;
        uint32_t g_rt76NoHandlerLastSid = 0,
                 g_rt76NoHandlerLastFn = 0,
                 g_rt76NoHandlerLastMode = 0;
        std::atomic<uint32_t> g_rt70IopLastSid{0},
            g_rt70IopLastFn{0}, g_rt70IopLastMode{0},
            g_rt70IopBusy{0};
        uint64_t rt70IopNowMs()
        {
            return static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now()
                        .time_since_epoch())
                    .count());
        }
        // rt76 CTTR (MIT): mode 0=comando SIF (cid, fn=
        // tamanho do pacote), 1=RPC (sid, fn=function).
        // So instrumentacao: nenhum retorno muda.
        void rt76RecordNoHandler(uint32_t cid, uint32_t fn,
                                 uint32_t mode)
        {
            const uint64_t now = rt70IopNowMs();
            std::lock_guard<std::mutex> lock(
                g_rt76NoHandlerMutex);
            ++g_rt76NoHandlerTotal;
            g_rt76NoHandlerLastSid = cid;
            g_rt76NoHandlerLastFn = fn;
            g_rt76NoHandlerLastMode = mode;
            g_rt76NoHandlerLastMs = now;
            for (auto &e : g_rt76NoHandler)
                if (e.used && e.sid == cid)
                {
                    ++e.count;
                    e.last_fn = fn;
                    e.last_mode = mode;
                    e.last_ms = now;
                    return;
                }
            for (auto &e : g_rt76NoHandler)
                if (!e.used)
                {
                    e.used = true;
                    e.sid = cid;
                    e.last_fn = fn;
                    e.last_mode = mode;
                    e.count = 1;
                    e.last_ms = now;
                    return;
                }
            ++g_rt76NoHandlerOverflow;
        }
    }

    class IopSubsystem::Impl
    {
    public:
        explicit Impl(IopHost &hostRef)
            : host(hostRef),
              deferringHost(hostRef),
              emulator(iopThreadEnabled() ? static_cast<IopHost &>(deferringHost) : hostRef)
        {
            // PS2X_IOP_HLE_MCSERV=0: let the game's own MCSERV/MCMAN IRX (loaded on the emulated IOP) serve memory card
            // RPCs over the emulated SIO2 card instead of the HLE service. The HLE implements the newer XMCSERV
            // protocol; libmc 2.x games such as Urban Reign talk to the old MCSERV.
            if (const char *mcservHle = std::getenv("PS2X_IOP_HLE_MCSERV"); !mcservHle || *mcservHle != '0')
                coreServices.emplace_back(detail::createMcservService(host));
            coreServices.emplace_back(detail::createDbcmanService(host));
            // PS2X_IOP_HLE_LIBSD=0: let the game's own SDRDRV.IRX serve the sceSdRemote RPC (sid 0x80000701) on the
            // emulated IOP and real LIBSD.IRX, instead of the host-audio HLE that swallows those commands.
            if (const char *libsdHle = std::getenv("PS2X_IOP_HLE_LIBSD"); !libsdHle || *libsdHle != '0')
                coreServices.emplace_back(detail::createLibSdService(host));
            refreshServiceModuleKeys();
            rebuildRoutes();
        }

        bool serviceActive(const detail::IopService &service) const
        {
            return moduleManager.isLoaded(service.moduleAliases());
        }

        void refreshServiceModuleKeys()
        {
            std::vector<std::string> keys;
            for (const auto &service : coreServices)
            {
                for (std::string_view alias : service->moduleAliases())
                    keys.emplace_back(alias);
            }
            moduleManager.setServiceModuleKeys(std::move(keys));
        }

        void rebuildRoutes()
        {
            routes.clear();
            lastError.clear();
            for (const auto &service : coreServices)
            {
                if (!serviceActive(*service))
                    continue;
                for (const uint32_t sid : service->sids())
                {
                    if (!routes.emplace(sid, service.get()).second)
                    {
                        std::ostringstream out;
                        out << "duplicate IOP SID 0x" << std::hex << sid << " in core services";
                        lastError = out.str();
                        routes.clear();
                        return;
                    }
                }
            }
        }

        void recordLoadOutcome(std::string_view path, bool hle)
        {
            constexpr size_t maxOutcomes = 32u;
            if (loadOutcomes.size() >= maxOutcomes || !loggedLoadPaths.emplace(path).second)
                return;
            std::string message = hle ? "[IOP:HLE] fallback module='" : "[IOP:load-failed] module='";
            message.append(path);
            message += hle ? "' physical IRX unavailable; using registered HLE provider"
                           : "' no HLE provider accepted the module; physical IRX was not loaded";
            loadOutcomes.push_back(message);
            host.log(hle ? LogLevel::Info : LogLevel::Warning, message);
        }

        ~Impl()
        {
            if (worker.joinable())
            {
                join();
                {
                    std::lock_guard<std::mutex> lock(wakeMutex);
                    stopWorker.store(true, std::memory_order_release);
                }
                wakeCv.notify_one();
                wakeFlag(busy, true);
                worker.join();
            }
        }

        void flushEeCycles() noexcept
        {
            join();
            g_rt70IopFlush.fetch_add(1u, std::memory_order_relaxed);
            g_rt70IopFlushMs.store(rt70IopNowMs(),
                                   std::memory_order_relaxed);
            if (pendingEeCycles != 0u)
            {
                const uint64_t cycles = pendingEeCycles;
                pendingEeCycles = 0u;
                pendingSinceMs = 0u;
                g_rt70IopFlushCycles.fetch_add(
                    cycles, std::memory_order_relaxed);
                g_rt70IopPendingEe.store(0u,
                                         std::memory_order_relaxed);
                emulator.runEeCycles(cycles);
            }
            eeCycleBudget = emulator.eeCyclesUntilBatch();
        }

        // PS2X_IOP_THREAD=1: whole IOP batches run on a worker thread while the EE keeps going. Every other entry
        // point joins the running batch first, so the EE never touches the IOP while it runs.
        void runEeCyclesAsync(uint64_t eeCycles) noexcept
        {
            if (pendingEeCycles == 0u)
                pendingSinceMs = rt70IopNowMs();
            pendingEeCycles += eeCycles;
            g_rt70IopPendingEe.store(pendingEeCycles,
                                     std::memory_order_relaxed);
            // rt73 causa SIF/ADX + secao critica IOP: residuo
            // abaixo do limiar encalhava ate a proxima
            // interacao; EE girando esperando completacao
            // sem interagir = IOP nunca roda. Residuo velho
            // (>=2 ms) com worker ocioso posta igual.
            const bool residue = pendingEeCycles < kAsyncBatchEeCycles;
            const uint64_t nowMs73 = residue ? rt70IopNowMs() : 0u;
            const uint64_t pendingAgeMs =
                residue && nowMs73 >= pendingSinceMs
                    ? nowMs73 - pendingSinceMs : 0u;
            // rt76 (un5/vcs GPL so ideia, espelho de
            // produtor_rt76.hpp residue_action): residuo
            // velho >=50 ms posta mesmo com worker ocupado
            // -- EE girando esperando flag sem interagir nao
            // encalha a completacao; o join abaixo drena o
            // que o IOP ja produziu de verdade, sem avancar
            // relogio inventando evento nem fabricar sinal.
            const bool residueBusyOld =
                residue && pendingAgeMs >= 50u &&
                busy.load(std::memory_order_acquire);
            if (residue && !residueBusyOld &&
                !(pendingAgeMs >= 2u &&
                  !busy.load(std::memory_order_acquire)))
                return;
            if (residue)
            {
                g_rt73IopResiduePost.fetch_add(
                    1u, std::memory_order_relaxed);
                g_rt73IopResidueCycles.fetch_add(
                    pendingEeCycles, std::memory_order_relaxed);
                if (residueBusyOld)
                    g_rt76ResidueBusyPost.fetch_add(
                        1u, std::memory_order_relaxed);
            }
            // While the worker is still on the previous batch, keep running and let cycles pile up (the EE skipping
            // idle time produces several batches back to back), up to kMaxAsyncLagEeCycles; then wait as before.
            // Every IOP interaction (RPC, SIF DMA, IOP memory) still joins and catches up first.
            // rt76: residuo velho ocupado fura o lag e faz
            // join+drain (completacao real entregue).
            if (!residueBusyOld &&
                busy.load(std::memory_order_acquire) && pendingEeCycles < kMaxAsyncLagEeCycles)
                return;
            join();
            postedEeCycles = pendingEeCycles;
            pendingEeCycles = 0u;
            pendingSinceMs = 0u;
            if (!worker.joinable())
                worker = std::thread([this] { workerLoop(); });
            if (!iopWaitPolicy().spinOnly)
            {
                // Store busy, then look for a sleeper (both seq_cst, paired with the worker's store of workerSleeping
                // and load of busy): either we see it asleep and wake it, or it sees busy and does not sleep.
                busy.store(true, std::memory_order_seq_cst);
                if (workerSleeping.load(std::memory_order_seq_cst))
                {
                    wakeFlag(busy, false);
                    workerWakes.fetch_add(1u, std::memory_order_relaxed);
                }
                return;
            }
            busy.store(true, std::memory_order_release);
            if (workerSleeping.load(std::memory_order_acquire))
            {
                std::lock_guard<std::mutex> lock(wakeMutex);
                wakeCv.notify_one();
            }
        }

        // Waits for the running batch, then replays its EE-side effects on this (the EE) thread.
        void join() noexcept
        {
            if (!worker.joinable())
            {
                // rt73: fila deferida sem worker nunca
                // drenava -- completacao SIF/RPC perdida.
                if (deferringHost.hasPending())
                {
                    g_rt73IopDrainNoWorker.fetch_add(
                        1u, std::memory_order_relaxed);
                    deferringHost.drain();
                }
                return;
            }
            if (busy.load(std::memory_order_acquire))
            {
                const auto waitStart = std::chrono::steady_clock::now();
                if (!iopWaitPolicy().spinOnly)
                    waitBatchDone(waitStart);
                else
                {
                    // rt76 (un5/vcs GPL so ideia, espelho de
                    // join_spin_should_yield): spin do EE
                    // cede CPU p/ o worker IOP a cada 1024
                    // voltas -- girar puro rouba o produtor
                    // que o EE espera. Nunca libera o wait.
                    uint32_t spins76 = 0u;
                    while (busy.load(std::memory_order_acquire))
                    {
                        PS2X_IOP_SPIN_PAUSE();
                        if (++spins76 % 1024u == 0u)
                        {
                            g_rt76JoinYield.fetch_add(
                                1u, std::memory_order_relaxed);
                            std::this_thread::yield();
                        }
                    }
                }
                const double waited = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - waitStart).count();
                double expected = joinWaitUs.load(std::memory_order_relaxed);
                while (!joinWaitUs.compare_exchange_weak(expected, expected + waited, std::memory_order_relaxed))
                {
                }
            }
            deferringHost.drain();
        }

        void workerLoop()
        {
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
            ps2x::switch_tls::initWorkerThreadTls(); // v5: this thread's TLS block (no TLS on Switch by default)
            ps2x::switch_tls::recordCurrentThread(g_iopWorkerThreadId);
#else
            t_onIopWorker = true;
#endif
#if defined(_WIN32)
            SetThreadDescription(GetCurrentThread(), L"IOPThread"); // shows up in profilers (URBAN_NATIVE_PROFILE, F6)
#elif !defined(__SWITCH__)
            pthread_setname_np(pthread_self(), "IOPThread"); // libnx has no pthread_setname_np
#endif
            if (!iopWaitPolicy().spinOnly)
            {
                for (;;)
                {
                    if (!waitForBatch())
                        return;
                    runPostedBatch();
                    // Pairs with join(): either the EE sees busy == false, or we see it waiting and wake it.
                    busy.store(false, std::memory_order_seq_cst);
                    if (eeWaiting.load(std::memory_order_seq_cst))
                        wakeFlag(busy, false);
                }
            }
            for (;;)
            {
                // Spin briefly (batches arrive every few tens of microseconds while the game runs), then sleep.
                const auto idleSince = std::chrono::steady_clock::now();
                uint32_t spins = 0u;
                while (!busy.load(std::memory_order_acquire))
                {
                    if (stopWorker.load(std::memory_order_acquire))
                        return;
                    // Pure spinning (no yield: a yielded worker can take a whole OS quantum to come back, and the EE then
                    // waits for it in join) for up to 2 ms, then sleep until the next batch.
                    PS2X_IOP_SPIN_PAUSE();
                    if (++spins < 1024u)
                        continue;
                    spins = 0u;
                    if (std::chrono::steady_clock::now() - idleSince < std::chrono::milliseconds(2))
                        continue;
                    std::unique_lock<std::mutex> lock(wakeMutex);
                    workerSleeping.store(true, std::memory_order_release);
                    wakeCv.wait_for(lock, std::chrono::milliseconds(50),
                                    [this] { return busy.load(std::memory_order_acquire) || stopWorker.load(std::memory_order_acquire); });
                    workerSleeping.store(false, std::memory_order_release);
                }
                runPostedBatch();
                busy.store(false, std::memory_order_release);
            }
        }

        void runPostedBatch()
        {
            const auto batchStart = std::chrono::steady_clock::now();
            g_rt70IopBusy.store(1u, std::memory_order_relaxed);
            // rt75: excecao no worker (bad_alloc do push
            // deferido no stream) = terminate sem log.
            // Contem, conta e limpa busy p/ o EE nao travar
            // no join; correcao NAO declarada.
            try { emulator.runEeCycles(postedEeCycles); }
            catch (...)
            {
                g_rt75IopBatchExcept.fetch_add(
                    1u, std::memory_order_relaxed);
            }
            g_rt70IopBusy.store(0u, std::memory_order_relaxed);
            g_rt70IopBatches.fetch_add(1u, std::memory_order_relaxed);
            g_rt70IopBatchCycles.fetch_add(postedEeCycles,
                                           std::memory_order_relaxed);
            g_rt70IopBatchMs.store(rt70IopNowMs(),
                                   std::memory_order_relaxed);
            const auto batchEnd = std::chrono::steady_clock::now();
            // PS2X_IOP_THREAD_STATS=1: batches per second, worker busy time and EE join wait, every 5 s.
            static const bool stats = [] { const char *v = std::getenv("PS2X_IOP_THREAD_STATS"); return v && *v == '1'; }();
            if (stats)
            {
                static auto windowStart = batchStart;
                static double busyUs = 0.0;
                static uint64_t batches = 0u;
                busyUs += std::chrono::duration<double, std::micro>(batchEnd - batchStart).count();
                ++batches;
                const double windowS = std::chrono::duration<double>(batchEnd - windowStart).count();
                if (windowS >= 5.0)
                {
                    std::fprintf(stderr, "[iop-thread] %.0f batches/s, worker busy %.1f%% (%.1f us/batch), EE join wait %.1f%%, "
                                         "worker wakes %.0f/s, EE join sleeps %.0f/s\n",
                                 batches / windowS, busyUs / (windowS * 1e4), busyUs / static_cast<double>(batches),
                                 joinWaitUs.exchange(0.0) / (windowS * 1e4), workerWakes.exchange(0u) / windowS,
                                 joinSleeps.exchange(0u) / windowS);
                    windowStart = batchEnd;
                    busyUs = 0.0;
                    batches = 0u;
                }
            }
        }

        // Worker side: spin PS2X_IOP_WORKER_SPIN_US for the next batch, then sleep on busy until the EE posts one.
        // Returns false when the worker must stop.
        bool waitForBatch()
        {
            const auto spinUntil = std::chrono::steady_clock::now() + std::chrono::microseconds(iopWaitPolicy().workerSpinUs);
            uint32_t spins = 0u;
            while (!busy.load(std::memory_order_acquire))
            {
                if (stopWorker.load(std::memory_order_acquire))
                    return false;
                PS2X_IOP_SPIN_PAUSE();
                if ((++spins & 63u) != 0u || std::chrono::steady_clock::now() < spinUntil)
                    continue;
                workerSleeping.store(true, std::memory_order_seq_cst);
                // The sleep re-checks the value, so a wake between this load and the call is not lost. The timeout is
                // only a safety net (shutdown also wakes us).
                if (!busy.load(std::memory_order_seq_cst) && !stopWorker.load(std::memory_order_acquire))
                    sleepWhileFlag(busy, false, 50u);
                workerSleeping.store(false, std::memory_order_relaxed);
            }
            return true;
        }

        // EE side: spin PS2X_IOP_JOIN_SPIN_US for the running batch (they take ~15 us), then sleep until it ends.
        void waitBatchDone(std::chrono::steady_clock::time_point waitStart)
        {
            const auto spinUntil = waitStart + std::chrono::microseconds(iopWaitPolicy().joinSpinUs);
            uint32_t spins = 0u;
            while (busy.load(std::memory_order_acquire))
            {
                PS2X_IOP_SPIN_PAUSE();
                if ((++spins & 63u) != 0u || std::chrono::steady_clock::now() < spinUntil)
                    continue;
                eeWaiting.store(true, std::memory_order_seq_cst);
                if (busy.load(std::memory_order_seq_cst))
                {
                    joinSleeps.fetch_add(1u, std::memory_order_relaxed);
                    sleepWhileFlag(busy, true, 50u);
                }
                eeWaiting.store(false, std::memory_order_relaxed);
            }
        }

        static constexpr uint64_t kAsyncBatchEeCycles = 8192u;
        // rt57 missao2: lag 512->64 batches (~14ms -> ~1,8ms EE);
        // conclusao IOP/CD nao atrasa a transicao. Interacao
        // segue joinando e alcancando o EE.
        static constexpr uint64_t kMaxAsyncLagEeCycles = 64u * kAsyncBatchEeCycles;

        IopHost &host;
        DeferringHost deferringHost;
        uint64_t pendingEeCycles = 0u;
        uint64_t pendingSinceMs = 0u; // rt73 idade do residuo
        uint64_t eeCycleBudget = 0u;
        uint64_t postedEeCycles = 0u;
        std::thread worker;
        BusyFlag busy{false};
        std::atomic<bool> stopWorker{false};
        std::atomic<bool> workerSleeping{false};
        std::atomic<bool> eeWaiting{false};
        std::atomic<uint32_t> workerWakes{0u};
        std::atomic<uint32_t> joinSleeps{0u};
        std::atomic<double> joinWaitUs{0.0};
        std::mutex wakeMutex;
        std::condition_variable wakeCv;
        detail::ServiceList coreServices;
        std::unordered_map<uint32_t, detail::IopService *> routes;
        std::vector<std::string> loadOutcomes;
        std::unordered_set<std::string> loggedLoadPaths;
        std::string lastError;
        detail::IopModuleManager moduleManager;
        detail::IopEmulator emulator;
    };

    IopSubsystem::IopSubsystem(IopHost &host)
        : m_impl(std::make_unique<Impl>(host))
    {
    }

    IopSubsystem::~IopSubsystem() = default;
    IopSubsystem::IopSubsystem(IopSubsystem &&) noexcept = default;
    IopSubsystem &IopSubsystem::operator=(IopSubsystem &&) noexcept = default;

    void IopSubsystem::reset()
    {
        m_impl->join();
        m_impl->pendingEeCycles = 0u;
        m_impl->eeCycleBudget = 0u;
        m_impl->moduleManager.reset();
        m_impl->loadOutcomes.clear();
        m_impl->loggedLoadPaths.clear();
        for (auto &service : m_impl->coreServices)
        {
            if (service)
            {
                service->reset();
            }
        }
        m_impl->emulator.reset();
        m_impl->refreshServiceModuleKeys();
        m_impl->rebuildRoutes();
    }

    ModuleLoadResult IopSubsystem::loadModule(std::string_view path, const void *arguments, uint32_t argumentSize)
    {
        m_impl->flushEeCycles();
        const ParsedPs2Path parsed = parsePs2Path(path);
        if (!parsed)
            return {true, -1, -1};

        if (parsed.device != Ps2PathDevice::Rom0)
        {
            ModuleLoadResult physical = m_impl->emulator.loadModule(path, arguments, argumentSize);
            if (physical.moduleId > 0)
            {
                m_impl->moduleManager.observePhysicalLoad(physical.moduleId, path);
                m_impl->rebuildRoutes();
                return physical;
            }
        }

        ModuleLoadResult hle = m_impl->moduleManager.loadHle(path);
        if (hle.moduleId > 0)
        {
            m_impl->rebuildRoutes();
            if (parsed.device != Ps2PathDevice::Rom0)
                m_impl->recordLoadOutcome(path, true);
        }
        else
        {
            m_impl->recordLoadOutcome(path, false);
        }
        return hle;
    }

    ModuleLoadResult IopSubsystem::loadModuleBuffer(uint32_t guestAddress, const void *arguments, uint32_t argumentSize)
    {
        m_impl->flushEeCycles();
        return m_impl->emulator.loadModuleBuffer(guestAddress, arguments, argumentSize);
    }

    bool IopSubsystem::stopModule(int32_t moduleId, int32_t *result)
    {
        m_impl->flushEeCycles();
        if (m_impl->moduleManager.stopHle(moduleId, result))
        {
            m_impl->rebuildRoutes();
            return true;
        }
        if (!m_impl->emulator.stopModule(moduleId, result))
            return false;
        m_impl->moduleManager.observePhysicalStop(moduleId);
        m_impl->rebuildRoutes();
        return true;
    }

    void IopSubsystem::runEeCycles(uint64_t eeCycles) noexcept
    {
        g_rt70IopRunCalls.fetch_add(1u, std::memory_order_relaxed);
        g_rt70IopRunCycles.fetch_add(eeCycles,
                                     std::memory_order_relaxed);
        g_rt70IopRunMs.store(rt70IopNowMs(),
                             std::memory_order_relaxed);
        if (iopThreadEnabled())
        {
            m_impl->runEeCyclesAsync(eeCycles);
            return;
        }
        m_impl->pendingEeCycles += eeCycles;
        g_rt70IopPendingEe.store(m_impl->pendingEeCycles,
                                 std::memory_order_relaxed);
        if (m_impl->pendingEeCycles >= m_impl->eeCycleBudget)
            m_impl->flushEeCycles();
    }

    RpcAbi IopSubsystem::selectRpcAbi(const RpcAbiRequest &request) const
    {
        m_impl->join();
        for (const auto &service : m_impl->coreServices)
        {
            if (service && m_impl->serviceActive(*service))
            {
                const RpcAbi selected = service->selectRpcAbi(request);
                if (selected != RpcAbi::RuntimeDefault)
                {
                    return selected;
                }
            }
        }
        return RpcAbi::RuntimeDefault;
    }

    bool IopSubsystem::canBindRpc(uint32_t sid) const noexcept
    {
        m_impl->join();
        if (m_impl->routes.find(sid) != m_impl->routes.end())
        {
            return true;
        }
        return m_impl->emulator.hasRpcServer(sid);
    }

    RpcResult IopSubsystem::handleRpc(const RpcRequest &request)
    {
        // PS2X_IOP_RPC_STATS=1: per server (sid) and function, calls per second, wait/NOWAIT and the time the EE spends
        // in the call (catching the IOP up + running the server), every 5 s.
        static const bool rpcStats = [] { const char *v = std::getenv("PS2X_IOP_RPC_STATS"); return v && *v == '1'; }();
        const auto statsStart = rpcStats ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        g_rt70IopRpc.fetch_add(1u, std::memory_order_relaxed);
        g_rt70IopRpcMs.store(rt70IopNowMs(),
                             std::memory_order_relaxed);
        g_rt70IopLastSid.store(request.sid,
                               std::memory_order_relaxed);
        g_rt70IopLastFn.store(request.function,
                              std::memory_order_relaxed);
        g_rt70IopLastMode.store(request.mode,
                                std::memory_order_relaxed);
        m_impl->flushEeCycles();
        const auto flushed = rpcStats ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        const auto route = m_impl->routes.find(request.sid);
        detail::IopService *hle = route != m_impl->routes.end() ? route->second : nullptr;

        RpcResult emulated = m_impl->emulator.handleRpc(request);
        if (rpcStats)
        {
            struct Entry
            {
                uint64_t calls = 0u;
                double flushUs = 0.0, serverUs = 0.0;
                uint32_t mode = 0u;
            };
            static std::map<std::pair<uint32_t, uint32_t>, Entry> entries;
            static auto windowStart = statsStart;
            const auto done = std::chrono::steady_clock::now();
            Entry &e = entries[{request.sid, request.function}];
            ++e.calls;
            e.mode = request.mode;
            e.flushUs += std::chrono::duration<double, std::micro>(flushed - statsStart).count();
            e.serverUs += std::chrono::duration<double, std::micro>(done - flushed).count();
            const double window = std::chrono::duration<double>(done - windowStart).count();
            if (window >= 5.0)
            {
                for (const auto &[key, value] : entries)
                    std::fprintf(stderr, "[iop-rpc] sid 0x%08x fn %u mode %u: %.1f calls/s, catch-up %.1f us, server %.1f us per call (%.2f%% of the EE)\n",
                                 key.first, key.second, value.mode, value.calls / window, value.flushUs / value.calls,
                                 value.serverUs / value.calls, (value.flushUs + value.serverUs) / (window * 1e4));
                entries.clear();
                windowStart = done;
            }
        }
        if (emulated.handled || !hle)
        {
            if (emulated.handled)
                g_rt70IopRpcEmulated.fetch_add(
                    1u, std::memory_order_relaxed);
            else
                // rt76 CTTR (MIT): RPC sem handler (nem
                // emulado nem HLE) contado por sid; retorno
                // identico, semantica intacta.
                rt76RecordNoHandler(request.sid,
                                    request.function, 1u);
            return emulated;
        }
        g_rt70IopRpcHle.fetch_add(1u, std::memory_order_relaxed);
        {
            RpcResult hleResult = hle->handleRpc(request);
            if (!hleResult.handled)
                rt76RecordNoHandler(request.sid,
                                    request.function, 1u);
            return hleResult;
        }
    }

    void IopSubsystem::onSifTransfer(const SifTransfer &transfer)
    {
        g_rt70IopSif.fetch_add(1u, std::memory_order_relaxed);
        g_rt70IopSifMs.store(rt70IopNowMs(),
                             std::memory_order_relaxed);
        m_impl->flushEeCycles();
        for (auto &service : m_impl->coreServices)
        {
            if (service && m_impl->serviceActive(*service))
            {
                service->onSifTransfer(transfer);
            }
        }
        m_impl->emulator.onSifTransfer(transfer);
    }

    uint32_t IopSubsystem::allocateMemory(uint32_t size, uint32_t alignment)
    {
        m_impl->join();
        return m_impl->emulator.allocateMemory(size, alignment);
    }

    bool IopSubsystem::freeMemory(uint32_t address)
    {
        m_impl->join();
        return m_impl->emulator.freeMemory(address);
    }

    bool IopSubsystem::readMemory(uint32_t address, void *destination, size_t size) const
    {
        m_impl->join();
        return m_impl->emulator.readMemory(address, destination, size);
    }

    bool IopSubsystem::writeMemory(uint32_t address, const void *source, size_t size)
    {
        m_impl->join();
        return m_impl->emulator.writeMemory(address, source, size);
    }

    bool IopSubsystem::zeroMemory(uint32_t address, size_t size)
    {
        m_impl->join();
        return m_impl->emulator.zeroMemory(address, size);
    }

    bool IopSubsystem::isMemoryRange(uint32_t address, size_t size) const
    {
        m_impl->join();
        return m_impl->emulator.isMemoryRange(address, size);
    }

    DebugSnapshot IopSubsystem::debugSnapshot() const
    {
        m_impl->flushEeCycles();
        DebugSnapshot snapshot;
        snapshot.emulatorCycles = m_impl->emulator.cycles();
        snapshot.emulatorInstructions = m_impl->emulator.instructions();
        snapshot.emulatorLoadedModules = m_impl->emulator.loadedModuleCount();
        snapshot.emulatorThreads = m_impl->emulator.threadCount();
        snapshot.emulatorRpcServers = m_impl->emulator.rpcServerCount();
        snapshot.diagnostics = m_impl->loadOutcomes;
        for (std::string &line : m_impl->emulator.describeThreads())
            snapshot.diagnostics.push_back(std::move(line));
        if (!m_impl->lastError.empty())
        {
            snapshot.diagnostics.push_back(m_impl->lastError);
        }

        for (const auto &service : m_impl->coreServices)
        {
            DebugService row;
            row.name = service->name();
            row.sids.assign(service->sids().begin(), service->sids().end());
            row.active = m_impl->serviceActive(*service);
            service->appendDebugMetrics(row.metrics);
            snapshot.services.push_back(std::move(row));
        }
        return snapshot;
    }

    void IopSubsystem::flushPendingWork()
    {
        m_impl->flushEeCycles();
    }

    bool IopSubsystem::hasPendingRpc()
    {
        m_impl->join();
        return m_impl->emulator.hasPendingRpc();
    }

    void IopSubsystem::saveState(ps2x::state::Writer &out)
    {
        m_impl->flushEeCycles();
        out.section(ps2x::state::fourcc("IOPS"));
        m_impl->moduleManager.serialize(out);
        m_impl->emulator.saveState(out);
    }

    // rt70: idade da ultima alimentacao de ciclos EE (p/
    // classify_wait do runtime) e diag sem flush.
    uint64_t rt70IopRunAgeMs()
    {
        const uint64_t t =
            g_rt70IopRunMs.load(std::memory_order_relaxed);
        const uint64_t now = rt70IopNowMs();
        return t && now >= t ? now - t : 999999ull;
    }
    // rt76: total sem handler + profundidade da fila p/
    // classify_wait do runtime (so leitura, sem flush).
    uint64_t rt76NoHandlerTotal()
    {
        std::lock_guard<std::mutex> lock(
            g_rt76NoHandlerMutex);
        return g_rt76NoHandlerTotal;
    }
    uint64_t rt76IopQueueDepth()
    {
        return g_rt74IopQueueDepth.load(
            std::memory_order_relaxed);
    }
    void rt70IopDiag(char *out, size_t outSize)
    {
        const uint64_t now = rt70IopNowMs();
        auto age = [now](uint64_t t) {
            return t && now >= t ? now - t : 999999ull;
        };
        // rt76sif snapshot sob mutex (caminho frio do diag).
        uint64_t nhTotal = 0, nhOverflow = 0, nhLastMs = 0,
                 nhDistinct = 0, nhTopCount = 0;
        uint32_t nhLastSid = 0, nhLastFn = 0, nhLastMode = 0,
                 nhTopSid = 0;
        {
            std::lock_guard<std::mutex> lock(
                g_rt76NoHandlerMutex);
            nhTotal = g_rt76NoHandlerTotal;
            nhOverflow = g_rt76NoHandlerOverflow;
            nhLastMs = g_rt76NoHandlerLastMs;
            nhLastSid = g_rt76NoHandlerLastSid;
            nhLastFn = g_rt76NoHandlerLastFn;
            nhLastMode = g_rt76NoHandlerLastMode;
            for (const auto &e : g_rt76NoHandler)
                if (e.used)
                {
                    ++nhDistinct;
                    if (e.count > nhTopCount)
                    {
                        nhTopCount = e.count;
                        nhTopSid = e.sid;
                    }
                }
        }
        std::snprintf(
            out, outSize,
            "rt70iop(thread=%d busy=%u run_calls=%llu "
            "run_cycles=%llu run_age_ms=%llu flush=%llu "
            "flush_cycles=%llu flush_age_ms=%llu batches=%llu "
            "batch_cycles=%llu batch_age_ms=%llu pending_ee=%llu "
            "rpc=%llu rpc_age_ms=%llu last_rpc=sid0x%x/fn%u/mode%u "
            "rpc_emulated=%llu rpc_hle=%llu sif=%llu "
            "sif_age_ms=%llu) rt73iop(residue_post=%llu "
            "residue_cycles=%llu drained=%llu "
            "drain_reentrant=%llu drain_noworker=%llu) "
            "rt74iop(queue_depth=%llu queue_max=%llu) "
            "rt75iop(drain_reentrant=%llu drain_capped=%llu "
            "drain_except=%llu batch_except=%llu) "
            "rt76sif(nohandler_total=%llu distinct=%llu "
            "overflow=%llu last_cid=0x%x last_fn=%u "
            "last_mode=%u last_age_ms=%llu top_cid=0x%x "
            "top_count=%llu) "
            "rt76iop(residue_busy_post=%llu join_yield=%llu)",
            iopThreadEnabled() ? 1 : 0,
            g_rt70IopBusy.load(std::memory_order_relaxed),
            static_cast<unsigned long long>(
                g_rt70IopRunCalls.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                g_rt70IopRunCycles.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                age(g_rt70IopRunMs.load(std::memory_order_relaxed))),
            static_cast<unsigned long long>(
                g_rt70IopFlush.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                g_rt70IopFlushCycles.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(age(
                g_rt70IopFlushMs.load(std::memory_order_relaxed))),
            static_cast<unsigned long long>(
                g_rt70IopBatches.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                g_rt70IopBatchCycles.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(age(
                g_rt70IopBatchMs.load(std::memory_order_relaxed))),
            static_cast<unsigned long long>(
                g_rt70IopPendingEe.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                g_rt70IopRpc.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                age(g_rt70IopRpcMs.load(std::memory_order_relaxed))),
            g_rt70IopLastSid.load(std::memory_order_relaxed),
            g_rt70IopLastFn.load(std::memory_order_relaxed),
            g_rt70IopLastMode.load(std::memory_order_relaxed),
            static_cast<unsigned long long>(
                g_rt70IopRpcEmulated.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                g_rt70IopRpcHle.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                g_rt70IopSif.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                age(g_rt70IopSifMs.load(std::memory_order_relaxed))),
            static_cast<unsigned long long>(
                g_rt73IopResiduePost.load(
                    std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                g_rt73IopResidueCycles.load(
                    std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                g_rt73IopDrained.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                g_rt73IopDrainReentrant.load(
                    std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                g_rt73IopDrainNoWorker.load(
                    std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                g_rt74IopQueueDepth.load(
                    std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                g_rt74IopQueueMax.load(
                    std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                g_rt75IopDrainReentrant.load(
                    std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                g_rt75IopDrainCapped.load(
                    std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                g_rt75IopDrainExcept.load(
                    std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                g_rt75IopBatchExcept.load(
                    std::memory_order_relaxed)),
            static_cast<unsigned long long>(nhTotal),
            static_cast<unsigned long long>(nhDistinct),
            static_cast<unsigned long long>(nhOverflow),
            nhLastSid, nhLastFn, nhLastMode,
            static_cast<unsigned long long>(age(nhLastMs)),
            nhTopSid,
            static_cast<unsigned long long>(nhTopCount),
            static_cast<unsigned long long>(
                g_rt76ResidueBusyPost.load(
                    std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                g_rt76JoinYield.load(
                    std::memory_order_relaxed)));
    }

    void IopSubsystem::loadState(ps2x::state::Reader &in)
    {
        m_impl->join();
        in.section(ps2x::state::fourcc("IOPS"));
        m_impl->moduleManager.serialize(in);
        m_impl->emulator.loadState(in);
        m_impl->pendingEeCycles = 0u;
        m_impl->eeCycleBudget = 0u;
        m_impl->rebuildRoutes();
    }
}
