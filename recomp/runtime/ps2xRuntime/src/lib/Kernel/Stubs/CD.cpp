#include "Common.h"
#include "CD.h"
#include "MPEG.h"
#include "runtime/ee_scheduler.h"
#include "ps2x/state_io.h"

namespace ps2_stubs
{
    namespace
    {
        constexpr uint32_t kCdStreamBlocking = 1u;
        constexpr uint32_t kDvdSectorsPerSecondX1 = 675u;
        constexpr uint32_t kDvdSectorsPerSecondX4 = kDvdSectorsPerSecondX1 * 4u;
        constexpr uint64_t kNtScFieldsPerSecondNumerator = 60000u;
        constexpr uint64_t kNtScFieldsPerSecondDenominator = 1001u;

        struct CdStreamTimingState
        {
            bool initialized = false;
            bool active = false;
            bool paused = false;
            uint32_t capacitySectors = 64u;
            uint32_t bankCount = 4u;
            uint32_t sectorsPerBank = 16u;
            uint32_t sectorsPerSecond = kDvdSectorsPerSecondX4;
            uint64_t producedSectors = 0u;
            uint64_t consumedSectors = 0u;
            uint64_t productionRemainder = 0u;
            uint64_t lastVSyncTick = 0u;
        };

        uint32_t g_cdStReadTraceCount = 0u;
        // Missao 2 pos-DMA (23/12): cap de 128 linhas escondia leituras
        // reais (cd=176 no heartbeat c/ CDREQ parando em 128). Ring das
        // ultimas 16 + total/fail, despejado no hang-diag; log a cada 512.
        struct CdReqRing { uint32_t id=0,lbn=0,sectors=0,buf=0,ra=0; int ok=0; };
        CdReqRing g_cdReqRing[16]; uint32_t g_cdReqRingPos=0;
        uint64_t g_cdReqTotal=0, g_cdReqFail=0;
        // rt76c missao2: progresso de carga nomeado (so
        // leitura/contagem, semantica CD intacta): maior fim
        // de leitura (lbn+sectors) e arquivos resolvidos.
        // Gate exige exercicio alem da abertura (4csu cd=64)
        // ou nomeia nao-exercitada e reprova entrega completa.
        uint32_t g_rt76CdMaxEnd=0; uint64_t g_rt76CdFiles=0;
        uint32_t g_cdCallbackAddr=0, g_cdCallbackRa=0, g_cdCallbackGp=0;
        uint64_t g_cdCallbackRegs=0, g_cdCallbackCalls=0;
        uint64_t g_cdStatusCalls=0, g_cdSyncCalls=0; uint32_t g_cdSyncRa=0;
        uint64_t g_rt68CdStatusPause=0, g_rt68CdStatusRead=0;  // rt68 quit
        uint64_t g_rt68CdWake=0;  // rt68 quit/title stream wake
        uint64_t g_rt69CdCbByReason[9] = {}; // rt69 callback CD
        uint32_t g_rt69CdCbLastReason=0;

        // Missao 2 (23/12): correcoes atras de flag, padrao OFF =
        // comportamento atual identico. Arquivo criado ANTES de abrir o
        // jogo (leitura unica, cacheada no 1o uso). Host: env =1.
        bool cdFlagOn(const char *envName, const char *switchPath)
        {
            if (const char *v = std::getenv(envName); v && *v == '1')
                return true;
#if defined(PLATFORM_SWITCH)
            if (std::FILE *f = std::fopen(switchPath, "rb")) { std::fclose(f); return true; }
#else
            (void)switchPath;
#endif
            return false;
        }
        // cd_callback_on: chamar o callback registrado na conclusao do
        // N-command (queueInvocation, mesmo padrao MPEG/SIF: roda como
        // invocation no checkpoint, nunca reentrante dentro do stub).
        bool cdCallbackOn()
        {
            // rt57 missao2: callback registrado despacha por
            // padrao (queueInvocation, nunca reentrante). Log
            // rt56d cbRegs=0: sem registro = no-op. Desliga com
            // PS2X_CD_CALLBACK_ON=0.
            static const bool on = [] {
                const char *v = std::getenv("PS2X_CD_CALLBACK_ON");
                return !(v && *v == '0');
            }();
            return on;
        }
        // cd_status_pause_on: sceCdStatus 6=SCECdStatRead (lendo p/
        // sempre) -> 0x0A=SCECdStatPause, igual ao lado IOP. Flag
        // separada p/ atribuir o efeito a um elo de cada vez.
        bool cdStatusPauseOn()
        {
            // rt68 quit/missao2: leitura e sincrona, drive nunca
            // esta lendo ao retornar; status Read(6) p/ sempre
            // prendia quem espera sair de Read (cd subia 164->176
            // com gif/dma congelados no log rt57). Padrao Pause
            // (0x0A, igual IOP); PS2X_CD_STATUS_PAUSE_ON=0 volta.
            static const bool on = [] {
                const char *v = std::getenv("PS2X_CD_STATUS_PAUSE_ON");
                return !(v && *v == '0');
            }();
            return on;
        }
        void cdLogLine(const char *line, bool warn)
        {
            std::fprintf(stderr, "%s\n", line);
#if defined(PLATFORM_SWITCH)
            urban::log::write(urban::log::Category::File,
                warn ? urban::log::Level::Warn : urban::log::Level::Info, line);
#else
            (void)warn;
#endif
        }
        // Razoes SCECdvdCallbackReason (ps2sdk): Read=1 ReadCDDA=2
        // GetToc=3 Seek=4 Standby=5 Stop=6 Pause=7 Break=8.
        void dispatchCdCallback(R5900Context *ctx, PS2Runtime *runtime, uint32_t reason)
        {
            if (!cdCallbackOn() || g_cdCallbackAddr == 0u || !ctx || !runtime)
                return;
            if (!runtime->hasFunction(g_cdCallbackAddr))
            {
                static uint32_t refused = 0;
                if (++refused <= 4u)
                {
                    char line[160];
                    std::snprintf(line, sizeof(line),
                        "[CDCB] call recusado func=0x%x reason=%u (sem funcao recompilada)",
                        g_cdCallbackAddr, reason);
                    cdLogLine(line, true);
                }
                return;
            }
            GuestInvocation invocation{};
            invocation.kind = GuestInvocationKind::RpcCallback; // sem kind novo: header intocado, sem stale de ABI
            invocation.tag = 0xCDCB0000u | reason;
            invocation.context = *ctx;
            invocation.context.pc = g_cdCallbackAddr;
            SET_GPR_U32(&invocation.context, 4, reason);
            SET_GPR_U32(&invocation.context, 5, 0u);
            SET_GPR_U32(&invocation.context, 6, 0u);
            SET_GPR_U32(&invocation.context, 7, 0u);
            if (g_cdCallbackGp != 0u)
                SET_GPR_U32(&invocation.context, 28, g_cdCallbackGp);
            SET_GPR_U32(&invocation.context, 29, 0u); // scheduler poe a pilha de invocation
            SET_GPR_U32(&invocation.context, 31, 0u); // jr ra -> pc=0 -> conclusao
            ++g_cdCallbackCalls;
            if (reason < 9u) ++g_rt69CdCbByReason[reason];
            g_rt69CdCbLastReason = reason;
            if (g_cdCallbackCalls <= 32u || (g_cdCallbackCalls & 511u) == 0u)
            {
                char line[192];
                std::snprintf(line, sizeof(line),
                    "[CDCB] call func=0x%x reason=%u calls=%llu",
                    g_cdCallbackAddr, reason,
                    static_cast<unsigned long long>(g_cdCallbackCalls));
                cdLogLine(line, false);
            }
            try { runtime->eeScheduler().queueInvocation(std::move(invocation)); }
            catch (...) { cdLogLine("[CDCB] call falhou no queueInvocation", true); }
        }
        CdStreamTimingState g_cdStreamTiming;

        uint64_t currentCdStreamTick(PS2Runtime *runtime)
        {
            return runtime != nullptr ? runtime->eeScheduler().currentVSyncTick() : 0u;
        }

        uint32_t dvdStreamSectorsPerSecond(uint8_t spindleControl)
        {
            switch (spindleControl)
            {
            case 2u: // SCECdSpinX1
                return kDvdSectorsPerSecondX1;
            case 3u: // SCECdSpinX2
                return kDvdSectorsPerSecondX1 * 2u;
            case 11u: // SCECdSpin1p6
                return 1080u;
            case 4u:  // SCECdSpinX4
            case 0u:  // SCECdSpinStm / max
            case 1u:  // optimized
            case 20u: // max
            default:
                return kDvdSectorsPerSecondX4;
            }
        }

        void resetCdStreamProduction(PS2Runtime *runtime)
        {
            g_cdStreamTiming.producedSectors = 0u;
            g_cdStreamTiming.consumedSectors = 0u;
            g_cdStreamTiming.productionRemainder = 0u;
            g_cdStreamTiming.lastVSyncTick = currentCdStreamTick(runtime);
        }

        uint64_t totalCdStreamSectors()
        {
            if (g_cdStreamingEndLbn == 0xFFFFFFFFu || g_cdStreamingEndLbn < g_cdStreamingLbn)
            {
                return std::numeric_limits<uint64_t>::max();
            }
            return g_cdStreamTiming.consumedSectors + static_cast<uint64_t>(g_cdStreamingEndLbn - g_cdStreamingLbn);
        }

        void updateCdStreamProduction(PS2Runtime *runtime)
        {
            if (!g_cdStreamTiming.active || g_cdStreamTiming.paused || runtime == nullptr)
            {
                return;
            }

            const uint64_t tick = currentCdStreamTick(runtime);
            if (tick <= g_cdStreamTiming.lastVSyncTick)
            {
                return;
            }

            const uint64_t elapsedTicks = tick - g_cdStreamTiming.lastVSyncTick;
            g_cdStreamTiming.lastVSyncTick = tick;

            // 59.94 Hz field clock: sectors = fields * sectors/s * 1001 / 60000.
            const uint64_t unitsPerTick = static_cast<uint64_t>(g_cdStreamTiming.sectorsPerSecond) * kNtScFieldsPerSecondDenominator;
            const uint64_t accumulated = g_cdStreamTiming.productionRemainder + elapsedTicks * unitsPerTick;
            const uint64_t elapsedProduction = accumulated / kNtScFieldsPerSecondNumerator;
            g_cdStreamTiming.productionRemainder = accumulated % kNtScFieldsPerSecondNumerator;
            if (elapsedProduction == 0u)
            {
                return;
            }

            const uint64_t buffered = g_cdStreamTiming.producedSectors - g_cdStreamTiming.consumedSectors;
            const uint64_t effectiveCapacity = std::max<uint32_t>(1u, g_cdStreamTiming.capacitySectors);
            const uint64_t space = buffered < effectiveCapacity ? effectiveCapacity - buffered : 0u;
            uint64_t newlyProduced = std::min(elapsedProduction, space);

            const uint64_t streamTotal = totalCdStreamSectors();
            if (streamTotal != std::numeric_limits<uint64_t>::max())
            {
                const uint64_t remainingToProduce = streamTotal > g_cdStreamTiming.producedSectors
                                                        ? streamTotal - g_cdStreamTiming.producedSectors
                                                        : 0u;
                newlyProduced = std::min(newlyProduced, remainingToProduce);
            }

            g_cdStreamTiming.producedSectors += newlyProduced;
            if (elapsedProduction > newlyProduced)
            {
                g_cdStreamTiming.productionRemainder = 0u;
            }
        }

        uint32_t bufferedCdStreamSectors(PS2Runtime *runtime)
        {
            updateCdStreamProduction(runtime);
            const uint64_t buffered = g_cdStreamTiming.producedSectors - g_cdStreamTiming.consumedSectors;
            return static_cast<uint32_t>(std::min<uint64_t>(buffered, std::numeric_limits<uint32_t>::max()));
        }

        uint32_t readableCdStreamSectors(PS2Runtime *runtime)
        {
            const uint32_t buffered = bufferedCdStreamSectors(runtime);
            if (buffered == 0u)
            {
                return 0u;
            }

            const uint64_t streamTotal = totalCdStreamSectors();
            if (streamTotal != std::numeric_limits<uint64_t>::max() && g_cdStreamTiming.producedSectors >= streamTotal)
            {
                return buffered;
            }

            const uint32_t bank = std::max(1u, g_cdStreamTiming.sectorsPerBank);
            return (buffered / bank) * bank;
        }

        uint64_t cdStreamWakeTickForSectors(PS2Runtime *runtime, uint32_t sectorsNeeded)
        {
            const uint64_t now = currentCdStreamTick(runtime);
            if (sectorsNeeded == 0u || g_cdStreamTiming.sectorsPerSecond == 0u)
            {
                return now;
            }

            const uint64_t requiredUnits = static_cast<uint64_t>(sectorsNeeded) * kNtScFieldsPerSecondNumerator;
            const uint64_t remainingUnits = requiredUnits > g_cdStreamTiming.productionRemainder
                                                ? requiredUnits - g_cdStreamTiming.productionRemainder
                                                : 0u;
            const uint64_t unitsPerTick = static_cast<uint64_t>(g_cdStreamTiming.sectorsPerSecond) * kNtScFieldsPerSecondDenominator;
            const uint64_t ticks = std::max<uint64_t>(1u, (remainingUnits + unitsPerTick - 1u) / unitsPerTick);
            return now + ticks;
        }

        void restartCdStreamAt(uint32_t lbn, PS2Runtime *runtime)
        {
            g_cdStreamingLbn = lbn;
            g_cdStreamingEndLbn = cdStreamingEndLbnForStart(lbn);
            resetCdStreamProduction(runtime);
        }
    }

    CdDebugSnapshot getCdDebugSnapshot()
    {
        CdDebugSnapshot snapshot{};
        snapshot.initialized = g_cdInitialized;
        snapshot.lastError = g_lastCdError;
        snapshot.mode = g_cdMode;
        snapshot.streamingLbn = g_cdStreamingLbn;
        snapshot.streamingEndLbn = g_cdStreamingEndLbn;
        snapshot.nextPseudoLbn = g_nextPseudoLbn;
        snapshot.imageSizeBytes = g_cdImageSizeBytes;
        snapshot.imageSizeValid = g_cdImageSizeValid;
        snapshot.cdRoot = getCdRootPath();
        snapshot.cdImage = getCdImagePath();
        snapshot.imageSizePath = g_cdImageSizePath;
        snapshot.leafIndexRoot = g_cdLeafIndexRoot;
        snapshot.leafIndexBuilt = g_cdLeafIndexBuilt;
        snapshot.leafIndexCount = g_cdLeafIndex.size();
        snapshot.loosePathIndexCount = g_cdLoosePathIndex.size();

        snapshot.files.reserve(g_cdFilesByKey.size());
        for (const auto &[key, entry] : g_cdFilesByKey)
        {
            CdDebugFileEntry row{};
            row.key = key;
            row.hostPath = entry.hostPath;
            row.sizeBytes = entry.sizeBytes;
            row.baseLbn = entry.baseLbn;
            row.sectors = entry.sectors;
            snapshot.files.push_back(std::move(row));
        }
        std::sort(snapshot.files.begin(), snapshot.files.end(), [](const CdDebugFileEntry &a, const CdDebugFileEntry &b)
                  { return a.baseLbn < b.baseLbn; });
        return snapshot;
    }

    void sceCdRead(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        // Missao 2 (23/12): request_id correlacionado c/ SIFDMA.
        static uint32_t s_cdReqId = 0;
        const uint32_t cdReqId = ++s_cdReqId;
        const uint32_t a0 = getRegU32(ctx, 4); // usually lbn
        const uint32_t a1 = getRegU32(ctx, 5); // usually sector count
        const uint32_t a2 = getRegU32(ctx, 6); // usually destination buffer

        struct CdReadArgs
        {
            uint32_t lbn = 0;
            uint32_t sectors = 0;
            uint32_t buf = 0;
            const char *tag = "";
        };

        auto clampReadBytes = [](uint32_t sectors, uint32_t offset) -> size_t
        {
            const uint64_t requested = static_cast<uint64_t>(sectors) * static_cast<uint64_t>(kCdSectorSize);
            if (requested == 0)
            {
                return 0;
            }

            const uint64_t maxBytes = static_cast<uint64_t>(PS2_RAM_SIZE - offset);
            const uint64_t clamped = std::min<uint64_t>(requested, maxBytes);
            return static_cast<size_t>(clamped);
        };

        auto tryRead = [&](const CdReadArgs &args) -> bool
        {
            const uint32_t offset = args.buf & PS2_RAM_MASK;
            const size_t bytes = clampReadBytes(args.sectors, offset);
            if (bytes == 0)
            {
                return true;
            }

            return readCdSectors(args.lbn, args.sectors, rdram + offset, bytes);
        };

        CdReadArgs selected{a0, a1, a2, "a0/a1/a2"};
        // PS2X_CD_READ_LOG=1: one line per sceCdRead (LBN, sector count, destination, caller).
        static const bool logReads = [] { const char *v = std::getenv("PS2X_CD_READ_LOG"); return v && *v == '1'; }();
        if (logReads)
            std::fprintf(stderr, "[cd-read] lbn=%u sectors=%u buf=0x%x ra=0x%x\n", a0, a1, a2, getRegU32(ctx, 31));
        bool ok = tryRead(selected);

        if (!ok)
        {
            // Some game-side wrappers use a nonstandard register layout.
            // If primary decode does not resolve to a known LBN, try safe alternatives.
            constexpr uint32_t kMaxReasonableSectors = PS2_RAM_SIZE / kCdSectorSize;
            if (!isResolvableCdLbn(selected.lbn))
            {
                const std::array<CdReadArgs, 5> alternatives = {
                    CdReadArgs{a2, a1, a0, "a2/a1/a0"},
                    CdReadArgs{a0, a2, a1, "a0/a2/a1"},
                    CdReadArgs{a1, a0, a2, "a1/a0/a2"},
                    CdReadArgs{a1, a2, a0, "a1/a2/a0"},
                    CdReadArgs{a2, a0, a1, "a2/a0/a1"}};

                for (const CdReadArgs &candidate : alternatives)
                {
                    if (candidate.sectors > kMaxReasonableSectors)
                    {
                        continue;
                    }
                    if (!isResolvableCdLbn(candidate.lbn))
                    {
                        continue;
                    }

                    if (tryRead(candidate))
                    {
                        static uint32_t recoverLogCount = 0;
                        if (recoverLogCount < 16)
                        {
                            std::ostringstream trace;
                            trace << "[sceCdRead] recovered with alternate args " << candidate.tag
                                  << " (pc=0x" << std::hex << ctx->pc
                                  << " ra=0x" << getRegU32(ctx, 31)
                                  << " a0=0x" << a0
                                  << " a1=0x" << a1
                                  << " a2=0x" << a2 << std::dec << ")";
                            RUNTIME_LOG(trace.str() << std::endl);
#if defined(PLATFORM_SWITCH)
                            urban::log::write(urban::log::Category::File, urban::log::Level::Info, trace.str());
#endif
                            ++recoverLogCount;
                        }
                        selected = candidate;
                        ok = true;
                        break;
                    }
                }
            }

            if (!ok)
            {
                const uint32_t offset = a2 & PS2_RAM_MASK;
                const size_t bytes = clampReadBytes(a1, offset);
                if (bytes > 0)
                {
                    std::memset(rdram + offset, 0, bytes);
                }

                static uint32_t unresolvedLogCount = 0;
                if (unresolvedLogCount < 32)
                {
                    std::ostringstream trace;
                    trace << "[sceCdRead] unresolved request pc=0x" << std::hex << ctx->pc
                          << " ra=0x" << getRegU32(ctx, 31)
                          << " a0=0x" << a0
                          << " a1=0x" << a1
                          << " a2=0x" << a2 << std::dec;
                    std::cerr << trace.str() << std::endl;
#if defined(PLATFORM_SWITCH)
                    urban::log::write(urban::log::Category::File, urban::log::Level::Warn, trace.str());
#endif
                    ++unresolvedLogCount;
                }
            }
        }

        // v8d: count the final outcome (after the alternate-args retries) so
        // the Switch heartbeat can show CD-read ok/fail per period even when
        // the per-request WARN above is capped at 32.
        if (runtime != nullptr)
        {
            runtime->noteCdRead(ok);
        }
        {
            g_cdReqRing[g_cdReqRingPos++ & 15u] = {cdReqId, selected.lbn, selected.sectors, selected.buf, getRegU32(ctx, 31), ok ? 1 : 0};
            ++g_cdReqTotal; if (!ok) ++g_cdReqFail;
            if (ok && selected.lbn + selected.sectors > g_rt76CdMaxEnd)
                g_rt76CdMaxEnd = selected.lbn + selected.sectors;
            if (!ok || cdReqId <= 128u || (cdReqId & 15u) == 0u)  // rt68: cd pos-freeze visivel (era 512, invisivel no hang)
            {
                char line[256];
                std::snprintf(line, sizeof(line),
                    "[CDREQ] id=%u lbn=%u sectors=%u buf=0x%x ra=0x%x ok=%d",
                    cdReqId, selected.lbn, selected.sectors, selected.buf,
                    getRegU32(ctx, 31), ok ? 1 : 0);
                std::fprintf(stderr, "%s\n", line);
#if defined(PLATFORM_SWITCH)
                urban::log::write(urban::log::Category::File,
                    ok ? urban::log::Level::Info : urban::log::Level::Warn, line);
#endif
            }
        }

        if (ok)
        {
            g_cdStreamingLbn = selected.lbn + selected.sectors;
            setReturnS32(ctx, 1); // command accepted/success
            dispatchCdCallback(ctx, runtime, 1u); // SCECdFuncRead (so com flag)
            return;
        }

        setReturnS32(ctx, 0);
    }

    void sceCdSync(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        ++g_cdSyncCalls; g_cdSyncRa = getRegU32(ctx, 31);
        setReturnS32(ctx, 0); // 0 = completed/not busy (leitura sincrona)
    }

    void sceCdGetError(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        setReturnS32(ctx, g_lastCdError);
    }

    void sceCdRI(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        TODO_NAMED("sceCdRI", rdram, ctx, runtime);
    }

    void sceCdRM(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        TODO_NAMED("sceCdRM", rdram, ctx, runtime);
    }

    void sceCdApplyNCmd(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        setReturnS32(ctx, 1);
    }

    void sceCdBreak(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        setReturnS32(ctx, 1);
        dispatchCdCallback(ctx, runtime, 8u); // SCECdFuncBreak
    }

    void sceCdCallback(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        // Missao 2: stub descartava o callback sem registrar. Leituras sao
        // sincronas + sceCdSync=0, mas se o jogo avanca estado so pelo
        // callback ele nunca dispara. Registrar/logar (NAO chamar: sem
        // prova, chamar sincrono reentra no meio do sceCdRead).
        const uint32_t previous = g_cdCallbackAddr;
        g_cdCallbackAddr = getRegU32(ctx, 4); // 0 remove (semantica libcdvd)
        g_cdCallbackRa = getRegU32(ctx, 31);
        g_cdCallbackGp = getRegU32(ctx, 28);
        ++g_cdCallbackRegs;
        char line[224];
        std::snprintf(line, sizeof(line),
                      "[CDCB] sceCdCallback func=0x%x prev=0x%x ra=0x%x regs=%llu flag=%d%s",
                      g_cdCallbackAddr, previous, g_cdCallbackRa,
                      static_cast<unsigned long long>(g_cdCallbackRegs),
                      cdCallbackOn() ? 1 : 0,
                      cdCallbackOn() ? " (chama na conclusao)" : " (registrado, nao chamado)");
        cdLogLine(line, true);
        // libcdvd retorna o callback anterior; OFF mantem o 0 atual.
        setReturnU32(ctx, cdCallbackOn() ? previous : 0u);
    }

    void sceCdChangeThreadPriority(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        setReturnS32(ctx, 1);
    }

    void sceCdDelayThread(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        setReturnS32(ctx, 0);
    }

    void sceCdDiskReady(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        setReturnS32(ctx, 2);
    }

    void sceCdGetDiskType(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        // SCECdPS2DVD
        setReturnS32(ctx, 0x14);
    }

    void sceCdGetReadPos(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        setReturnU32(ctx, g_cdStreamingLbn);
    }

    void sceCdGetToc(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        uint32_t tocAddr = getRegU32(ctx, 4);
        if (uint8_t *toc = getMemPtr(rdram, tocAddr))
        {
            std::memset(toc, 0, 1024);
        }
        setReturnS32(ctx, 1);
        dispatchCdCallback(ctx, runtime, 3u); // SCECdFuncGetToc
    }

    void sceCdInit(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        g_cdInitialized = true;
        g_lastCdError = 0;
        if (cdCallbackOn()) { g_cdCallbackAddr = 0u; g_cdCallbackGp = 0u; }
        g_cdStreamTiming = {};
        setReturnS32(ctx, 1);
    }

    void sceCdInitEeCB(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        // Thread de callback do EE no libcdvd real; aqui a invocation do
        // scheduler cumpre o papel. Log prova se o jogo a configura.
        char line[192];
        std::snprintf(line, sizeof(line),
                      "[CDCB] sceCdInitEeCB prio=%u stack=0x%x size=%u ra=0x%x",
                      getRegU32(ctx, 4), getRegU32(ctx, 5), getRegU32(ctx, 6),
                      getRegU32(ctx, 31));
        cdLogLine(line, true);
        setReturnS32(ctx, 1);
    }

    void sceCdIntToPos(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        uint32_t lsn = getRegU32(ctx, 4);
        uint32_t posAddr = getRegU32(ctx, 5);
        uint8_t *pos = getMemPtr(rdram, posAddr);
        if (!pos)
        {
            setReturnS32(ctx, 0);
            return;
        }

        uint32_t adjusted = lsn + 150;
        const uint32_t minutes = adjusted / (60 * 75);
        adjusted %= (60 * 75);
        const uint32_t seconds = adjusted / 75;
        const uint32_t sectors = adjusted % 75;

        pos[0] = toBcd(minutes);
        pos[1] = toBcd(seconds);
        pos[2] = toBcd(sectors);
        pos[3] = 0;
        setReturnS32(ctx, 1);
    }

    void sceCdMmode(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        g_cdMode = getRegU32(ctx, 4);
        setReturnS32(ctx, 1);
    }

    void sceCdNcmdDiskReady(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        setReturnS32(ctx, 2);
    }

    void sceCdPause(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        setReturnS32(ctx, 1);
        dispatchCdCallback(ctx, runtime, 7u); // SCECdFuncPause
    }

    void sceCdPosToInt(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        uint32_t posAddr = getRegU32(ctx, 4);
        const uint8_t *pos = getConstMemPtr(rdram, posAddr);
        if (!pos)
        {
            setReturnS32(ctx, -1);
            return;
        }

        const uint32_t minutes = fromBcd(pos[0]);
        const uint32_t seconds = fromBcd(pos[1]);
        const uint32_t sectors = fromBcd(pos[2]);
        const uint32_t absolute = (minutes * 60 * 75) + (seconds * 75) + sectors;
        const int32_t lsn = static_cast<int32_t>(absolute) - 150;
        setReturnS32(ctx, lsn);
    }

    void sceCdReadChain(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        uint32_t chainAddr = getRegU32(ctx, 4);
        bool ok = true;

        for (int i = 0; i < 64; ++i)
        {
            uint32_t *entry = reinterpret_cast<uint32_t *>(getMemPtr(rdram, chainAddr + (i * 16)));
            if (!entry)
            {
                ok = false;
                break;
            }

            const uint32_t lbn = entry[0];
            const uint32_t sectors = entry[1];
            const uint32_t buf = entry[2];
            if (lbn == 0xFFFFFFFFu || sectors == 0)
            {
                break;
            }

            uint32_t offset = buf & PS2_RAM_MASK;
            size_t bytes = static_cast<size_t>(sectors) * kCdSectorSize;
            const size_t maxBytes = PS2_RAM_SIZE - offset;
            if (bytes > maxBytes)
            {
                bytes = maxBytes;
            }

            if (!readCdSectors(lbn, sectors, rdram + offset, bytes))
            {
                ok = false;
                break;
            }

            g_cdStreamingLbn = lbn + sectors;
        }

        setReturnS32(ctx, ok ? 1 : 0);
        if (ok)
            dispatchCdCallback(ctx, runtime, 1u); // SCECdFuncRead
    }

    void sceCdReadClock(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        uint32_t clockAddr = getRegU32(ctx, 4);
        uint8_t *clockData = getMemPtr(rdram, clockAddr);
        if (!clockData)
        {
            setReturnS32(ctx, 0);
            return;
        }

        std::time_t now = std::time(nullptr);
        std::tm localTm{};
#ifdef _WIN32
        localtime_s(&localTm, &now);
#else
        localtime_r(&now, &localTm);
#endif

        // sceCdCLOCK format (BCD fields).
        clockData[0] = 0;
        clockData[1] = toBcd(static_cast<uint32_t>(localTm.tm_sec));
        clockData[2] = toBcd(static_cast<uint32_t>(localTm.tm_min));
        clockData[3] = toBcd(static_cast<uint32_t>(localTm.tm_hour));
        clockData[4] = 0;
        clockData[5] = toBcd(static_cast<uint32_t>(localTm.tm_mday));
        clockData[6] = toBcd(static_cast<uint32_t>(localTm.tm_mon + 1));
        clockData[7] = toBcd(static_cast<uint32_t>((localTm.tm_year + 1900) % 100));
        setReturnS32(ctx, 1);
    }

    void sceCdReadIOPm(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t lbn = getRegU32(ctx, 4);
        const uint32_t sectors = getRegU32(ctx, 5);
        const uint32_t iopAddress = getRegU32(ctx, 6);
        std::vector<uint8_t> data(static_cast<size_t>(sectors) * kCdSectorSize);
        const bool ok = !data.empty() &&
                        runtime->isIopMemoryRange(iopAddress, data.size()) &&
                        readCdSectors(lbn, sectors, data.data(), data.size()) &&
                        runtime->writeIopMemory(iopAddress, data.data(), data.size());
        if (!ok)
        {
            std::cerr << "[sceCdReadIOPm] failed lbn=0x" << std::hex << lbn << " sectors=0x" << sectors
                      << " iop=0x" << iopAddress << std::dec << std::endl;
            setReturnS32(ctx, 0);
            return;
        }
        g_cdStreamingLbn = lbn + sectors;
        setReturnS32(ctx, 1);
    }

    void sceCdSearchFile(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        uint32_t fileAddr = getRegU32(ctx, 4);
        uint32_t pathAddr = getRegU32(ctx, 5);
        const std::string path = readPs2CStringBounded(rdram, pathAddr, 260);
        const std::string normalizedPath = normalizeCdPathNoPrefix(path);
        static uint32_t traceCount = 0;
        const uint32_t callerRa = getRegU32(ctx, 31);
        const bool shouldTrace = (traceCount < 128u) || ((traceCount % 512u) == 0u);
        if (shouldTrace)
        {
            std::ostringstream trace;
            trace << "[sceCdSearchFile] pc=0x" << std::hex << ctx->pc
                  << " ra=0x" << callerRa
                  << " file=0x" << fileAddr
                  << " pathAddr=0x" << pathAddr
                  << " path=\"" << sanitizeForLog(path) << "\""
                  << std::dec;
            RUNTIME_LOG(trace.str() << std::endl);
#if defined(PLATFORM_SWITCH)
            // v7: mirror the CD search into urban.log — this is the trace that
            // proves the game reached the AFS search after GsSetCrt.
            urban::log::write(urban::log::Category::File, urban::log::Level::Info, trace.str());
#endif
        }
        ++traceCount;

        if (path.empty())
        {
            static uint32_t emptyPathCount = 0;
            if (emptyPathCount < 64 || (emptyPathCount % 512u) == 0u)
            {
                std::ostringstream preview;
                preview << std::hex;
                for (uint32_t i = 0; i < 16; ++i)
                {
                    const uint8_t byte = *getConstMemPtr(rdram, pathAddr + i);
                    preview << (i == 0 ? "" : " ") << static_cast<uint32_t>(byte);
                }
                std::cerr << "[sceCdSearchFile] empty path at 0x" << std::hex << pathAddr
                          << " preview=" << preview.str()
                          << " ra=0x" << callerRa << std::dec << std::endl;
            }
            ++emptyPathCount;
            g_lastCdError = -1;
            setReturnS32(ctx, 0);
            return;
        }

        if (normalizedPath.empty())
        {
            static uint32_t emptyNormalizedCount = 0;
            if (emptyNormalizedCount < 64u || (emptyNormalizedCount % 512u) == 0u)
            {
                std::cerr << "sceCdSearchFile failed: " << sanitizeForLog(path)
                          << " (normalized path is empty, root: " << getCdRootPath().string() << ")"
                          << std::endl;
            }
            ++emptyNormalizedCount;
            g_lastCdError = -1;
            setReturnS32(ctx, 0);
            return;
        }

        CdFileEntry entry;
        bool found = registerCdFile(path, entry);
        CdFileEntry resolvedEntry = entry;
        std::string resolvedPath;

        if (!found)
        {
            static std::string lastFailedPath;
            static uint32_t samePathFailCount = 0;
            if (path == lastFailedPath)
            {
                ++samePathFailCount;
            }
            else
            {
                lastFailedPath = path;
                samePathFailCount = 1;
            }

            if (samePathFailCount <= 16u || (samePathFailCount % 512u) == 0u)
            {
                std::ostringstream trace;
                trace << "sceCdSearchFile failed: " << sanitizeForLog(path)
                      << " (root: " << getCdRootPath().string()
                      << ", repeat=" << samePathFailCount << ")";
                std::cerr << trace.str() << std::endl;
#if defined(PLATFORM_SWITCH)
                urban::log::write(urban::log::Category::File, urban::log::Level::Warn, trace.str());
#endif
            }
            setReturnS32(ctx, 0);
            return;
        }

        if (!writeCdSearchResult(rdram, fileAddr, path, resolvedEntry))
        {
            g_lastCdError = -1;
            setReturnS32(ctx, 0);
            return;
        }

        ++g_rt76CdFiles;  // rt76c arquivo resolvido (missao2)
        g_cdStreamingLbn = resolvedEntry.baseLbn;
        g_cdStreamingEndLbn = resolvedEntry.baseLbn + resolvedEntry.sectors;
        if (shouldTrace)
        {
            std::ostringstream trace;
            trace << "[sceCdSearchFile:ok] path=\"" << sanitizeForLog(path)
                  << "\" lsn=0x" << std::hex << resolvedEntry.baseLbn
                  << " size=0x" << resolvedEntry.sizeBytes
                  << " sectors=0x" << resolvedEntry.sectors
                  << std::dec;
            RUNTIME_LOG(trace.str() << std::endl);
#if defined(PLATFORM_SWITCH)
            urban::log::write(urban::log::Category::File, urban::log::Level::Info, trace.str());
#endif
        }
        setReturnS32(ctx, 1);
    }

    void sceCdSeek(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        restartCdStreamAt(getRegU32(ctx, 4), runtime);
        setReturnS32(ctx, 1);
        dispatchCdCallback(ctx, runtime, 4u); // SCECdFuncSeek
    }

    void sceCdStandby(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        setReturnS32(ctx, 1);
        dispatchCdCallback(ctx, runtime, 5u); // SCECdFuncStandby
    }

    void sceCdStatus(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        // 6=SCECdStatRead: com leitura sincrona o drive nunca esta
        // "lendo" ao retornar; quem espera sair de Read gira p/ sempre.
        // IOP retorna 0x0A=SCECdStatPause. Correcao atras de flag.
        const int32_t status = !g_cdInitialized ? 0 : (cdStatusPauseOn() ? 0x0A : 6);
        if (status == 0x0A) ++g_rt68CdStatusPause; else if (status == 6) ++g_rt68CdStatusRead;
        if (++g_cdStatusCalls == 1u || (g_cdStatusCalls & 4095u) == 0u)
        {
            char line[192];
            std::snprintf(line, sizeof(line),
                          "[CDCB] sceCdStatus calls=%llu ra=0x%x ret=%d pauseFlag=%d",
                          static_cast<unsigned long long>(g_cdStatusCalls),
                          getRegU32(ctx, 31), status, cdStatusPauseOn() ? 1 : 0);
            cdLogLine(line, false);
        }
        setReturnS32(ctx, status);
    }

    void sceCdStInit(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t bufferSectors = getRegU32(ctx, 4);
        const uint32_t bankCount = getRegU32(ctx, 5);
        const uint32_t bufferAddr = getRegU32(ctx, 6);

        if (bufferSectors == 0u || bankCount == 0u || bufferAddr == 0u || bufferSectors / bankCount == 0u)
        {
            setReturnS32(ctx, 0);
            return;
        }

        g_cdStreamTiming.initialized = true;
        g_cdStreamTiming.active = false;
        g_cdStreamTiming.paused = false;
        g_cdStreamTiming.capacitySectors = bufferSectors;
        g_cdStreamTiming.bankCount = bankCount;
        g_cdStreamTiming.sectorsPerBank = std::max(1u, bufferSectors / bankCount);
        resetCdStreamProduction(runtime);
        setReturnS32(ctx, 1);
    }

    void sceCdStop(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        setReturnS32(ctx, 1);
        dispatchCdCallback(ctx, runtime, 6u); // SCECdFuncStop
    }

    void sceCdStPause(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        updateCdStreamProduction(runtime);
        g_cdStreamTiming.paused = true;
        setReturnS32(ctx, 1);
    }

    namespace
    {
        struct CdStReadContinuation
        {
            uint32_t requestedSectors = 0u;
            uint32_t buffer = 0u;
            uint32_t errorAddress = 0u;
            uint32_t sectorsRead = 0u;
        };

        void finishCdStRead(uint8_t *rdram, R5900Context *ctx, const CdStReadContinuation &state, int32_t error)
        {
            if (int32_t *errorOut = reinterpret_cast<int32_t *>(getMemPtr(rdram, state.errorAddress)); errorOut)
            {
                *errorOut = error;
            }
            setReturnS32(ctx, static_cast<int32_t>(state.sectorsRead));
        }

        void continueCdStRead(uint8_t *rdram,
                              R5900Context *ctx,
                              PS2Runtime *runtime,
                              CdStReadContinuation state)
        {
            if (!g_cdStreamTiming.active || state.requestedSectors == 0u)
            {
                finishCdStRead(rdram, ctx, state, 0);
                return;
            }

            for (;;)
            {
                uint32_t remaining = state.requestedSectors - state.sectorsRead;
                bool atEnd = false;
                if (g_cdStreamingEndLbn != 0xFFFFFFFFu)
                {
                    if (g_cdStreamingLbn >= g_cdStreamingEndLbn)
                    {
                        remaining = 0u;
                        atEnd = true;
                    }
                    else
                    {
                        const uint32_t streamRemaining = g_cdStreamingEndLbn - g_cdStreamingLbn;
                        if (remaining > streamRemaining)
                        {
                            remaining = streamRemaining;
                            atEnd = true;
                        }
                    }
                }

                if (remaining == 0u)
                {
                    if (atEnd || (g_cdStreamingEndLbn != 0xFFFFFFFFu && g_cdStreamingLbn >= g_cdStreamingEndLbn))
                    {
                        notifyMpegCdStreamEof(runtime);
                    }
                    finishCdStRead(rdram, ctx, state, 0);
                    return;
                }

                uint32_t available = readableCdStreamSectors(runtime);
                if (runtime == nullptr)
                {
                    available = remaining;
                }

                if (available == 0u)
                {
                    if (!runtime)
                    {
                        finishCdStRead(rdram, ctx, state, 0);
                        return;
                    }

                    const uint32_t bank = std::max(1u, g_cdStreamTiming.sectorsPerBank);
                    const uint32_t wakeSectors = std::min(remaining, bank);
                    const uint32_t buffered = bufferedCdStreamSectors(runtime);
                    const uint32_t needed = wakeSectors > buffered ? wakeSectors - buffered : 1u;
                    const uint64_t wakeTick = cdStreamWakeTickForSectors(runtime, needed);
                    runtime->eeScheduler().waitVSync(
                        wakeTick - 1u,
                        -1,
                        [rdram, runtime, state](R5900Context &resumeContext)
                        {
                            if (static_cast<int32_t>(getRegU32(&resumeContext, 2)) < 0)
                            {
                                return;
                            }
                            continueCdStRead(rdram, &resumeContext, runtime, state);
                        });
                }

                uint32_t sectors = std::min(remaining, available);
                const uint64_t destination64 = static_cast<uint64_t>(state.buffer) + static_cast<uint64_t>(state.sectorsRead) * kCdSectorSize;
                const uint32_t destination = static_cast<uint32_t>(destination64);
                const uint32_t offset = destination & PS2_RAM_MASK;
                const size_t maxBytes = PS2_RAM_SIZE - offset;
                sectors = std::min<uint32_t>(sectors, static_cast<uint32_t>(maxBytes / kCdSectorSize));

                if (sectors == 0u)
                {
                    g_lastCdError = -1;
                    finishCdStRead(rdram, ctx, state, g_lastCdError);
                    return;
                }

                const uint32_t readLbn = g_cdStreamingLbn;
                const size_t readBytes = static_cast<size_t>(sectors) * kCdSectorSize;
                if (!readCdSectors(readLbn, sectors, rdram + offset, readBytes))
                {
                    finishCdStRead(rdram, ctx, state, g_lastCdError);
                    return;
                }

                g_cdStreamingLbn += sectors;
                if (runtime == nullptr)
                {
                    g_cdStreamTiming.producedSectors += sectors;
                }
                g_cdStreamTiming.consumedSectors += sectors;
                state.sectorsRead += sectors;

                const bool hitStreamEnd = g_cdStreamingEndLbn != 0xFFFFFFFFu && g_cdStreamingLbn >= g_cdStreamingEndLbn;
                notifyMpegCdStreamDataProduced(static_cast<uint32_t>(readBytes), hitStreamEnd);

                if (g_cdStReadTraceCount < 32u)
                {
                    std::cerr << "[sceCdStRead] requested=" << state.requestedSectors
                              << " accumulated=" << state.sectorsRead
                              << " chunk=" << sectors
                              << " buffered=" << readableCdStreamSectors(runtime)
                              << " lbn=0x" << std::hex << readLbn
                              << " end=0x" << g_cdStreamingEndLbn
                              << std::dec << std::endl;
                    ++g_cdStReadTraceCount;
                }

                if (state.sectorsRead >= state.requestedSectors || hitStreamEnd)
                {
                    finishCdStRead(rdram, ctx, state, 0);
                    return;
                }

                // STMBLK is implemented by repeatedly consuming the stream ring.
                // If a complete bank is still available, keep draining it before
                // yielding.  Otherwise the next iteration parks on the producer.
            }
        }
    }

    void sceCdStRead(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t requestedSectors = getRegU32(ctx, 4);
        const uint32_t buffer = getRegU32(ctx, 5);
        const uint32_t mode = getRegU32(ctx, 6);
        const uint32_t errorAddress = getRegU32(ctx, 7);

        CdStReadContinuation state{};
        state.requestedSectors = requestedSectors;
        state.buffer = buffer;
        state.errorAddress = errorAddress;

        if (int32_t *errorOut = reinterpret_cast<int32_t *>(getMemPtr(rdram, errorAddress)); errorOut)
        {
            *errorOut = 0;
        }

        if (!g_cdStreamTiming.active || requestedSectors == 0u)
        {
            setReturnS32(ctx, 0);
            return;
        }

        if (mode == kCdStreamBlocking)
        {
            continueCdStRead(rdram, ctx, runtime, state);
            return;
        }

        uint32_t remaining = requestedSectors;
        if (g_cdStreamingEndLbn != 0xFFFFFFFFu)
        {
            remaining = g_cdStreamingLbn < g_cdStreamingEndLbn
                            ? std::min(remaining, g_cdStreamingEndLbn - g_cdStreamingLbn)
                            : 0u;
        }

        const uint32_t available = runtime != nullptr
                                       ? readableCdStreamSectors(runtime)
                                       : remaining;
        const uint32_t sectors = std::min(remaining, available);
        if (sectors == 0u)
        {
            if (g_cdStreamingEndLbn != 0xFFFFFFFFu && g_cdStreamingLbn >= g_cdStreamingEndLbn)
            {
                notifyMpegCdStreamEof(runtime);
            }
            setReturnS32(ctx, 0);
            return;
        }

        state.requestedSectors = sectors;
        continueCdStRead(rdram, ctx, runtime, state);
    }

    void sceCdStream(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        setReturnS32(ctx, 1);
    }

    void sceCdStResume(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        g_cdStreamTiming.paused = false;
        g_cdStreamTiming.lastVSyncTick = currentCdStreamTick(runtime);
        setReturnS32(ctx, 1);
    }

    void sceCdStSeek(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        restartCdStreamAt(getRegU32(ctx, 4), runtime);
        setReturnS32(ctx, 1);
    }

    void sceCdStSeekF(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        restartCdStreamAt(getRegU32(ctx, 4), runtime);
        setReturnS32(ctx, 1);
    }

    void sceCdStStart(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t lbn = getRegU32(ctx, 4);
        const uint32_t modeAddr = getRegU32(ctx, 5);
        uint8_t spindleControl = 0u;
        if (const uint8_t *mode = getConstMemPtr(rdram, modeAddr); mode)
        {
            spindleControl = mode[1u];
        }

        restartCdStreamAt(lbn, runtime);
        g_cdStreamTiming.active = true;
        g_cdStreamTiming.paused = false;
        g_cdStreamTiming.sectorsPerSecond = dvdStreamSectorsPerSecond(spindleControl);
        g_cdStReadTraceCount = 0u;

        notifyMpegCdStreamStart(runtime);

        std::cerr << "[sceCdStStart] lbn=0x" << std::hex << g_cdStreamingLbn
                  << " endLbn=0x" << g_cdStreamingEndLbn << std::dec
                  << " rate=" << g_cdStreamTiming.sectorsPerSecond << " sectors/s"
                  << " buffer=" << g_cdStreamTiming.capacitySectors << " sectors"
                  << " bank=" << g_cdStreamTiming.sectorsPerBank << " sectors"
                  << std::endl;
        setReturnS32(ctx, 1);
    }

    void sceCdStStat(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t buffered = bufferedCdStreamSectors(runtime);
        const uint32_t bankSize = std::max(1u, g_cdStreamTiming.sectorsPerBank);
        setReturnS32(ctx, static_cast<int32_t>((buffered / bankSize) * bankSize));
    }

    void sceCdStStop(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        updateCdStreamProduction(runtime);
        g_cdStreamTiming.active = false;
        g_cdStreamTiming.paused = false;
        notifyMpegCdStreamEof(runtime);
        setReturnS32(ctx, 1);
    }

    void sceCdSyncS(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        setReturnS32(ctx, 0);
    }

    void sceCdTrayReq(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        uint32_t statusPtr = getRegU32(ctx, 5);
        if (uint32_t *status = reinterpret_cast<uint32_t *>(getMemPtr(rdram, statusPtr)); status)
        {
            *status = 0;
        }
        setReturnS32(ctx, 1);
    }

    void saveCdStubState(ps2x::state::Writer &out)
    {
        ps2x::state::fields(out, g_lastCdError, g_cdMode, g_cdStreamingLbn, g_cdStreamingEndLbn, g_cdInitialized, g_cdStreamTiming);
    }

    void loadCdStubState(ps2x::state::Reader &in)
    {
        ps2x::state::fields(in, g_lastCdError, g_cdMode, g_cdStreamingLbn, g_cdStreamingEndLbn, g_cdInitialized, g_cdStreamTiming);
    }
}

// Hang diagnosis (missao 2 pos-DMA): total/fail + ring ultimas 16 + callback.
void ps2xCdHangDiag(char *out, size_t outSize)
{
    using namespace ps2_stubs;
    int used = std::snprintf(out, outSize,
                             "rt76c(cd_max=%u cd_files=%llu cd_req=%llu missao2=%s) "
                             "cdReq(total=%llu fail=%llu cb=0x%x cbRa=0x%x cbRegs=%llu cbCalls=%llu rt70cdcb(last=%u r1=%llu r7=%llu r8=%llu) cbOn=%d stCalls=%llu stPause=%d syncCalls=%llu syncRa=0x%x rt68cd(status_pause=%llu status_read=%llu cdwake=%llu stream_init=%d stream_active=%d stream_paused=%d produced=%llu consumed=%llu lbn=%u end=%u) last16:",
                             g_rt76CdMaxEnd,
                             static_cast<unsigned long long>(g_rt76CdFiles),
                             static_cast<unsigned long long>(g_cdReqTotal),
                             g_cdReqTotal >= 200u ? "exercised_proxy"
                                                  : "not_exercised",
                             static_cast<unsigned long long>(g_cdReqTotal),
                             static_cast<unsigned long long>(g_cdReqFail),
                             g_cdCallbackAddr, g_cdCallbackRa,
                             static_cast<unsigned long long>(g_cdCallbackRegs),
                             static_cast<unsigned long long>(g_cdCallbackCalls),
                             g_rt69CdCbLastReason,
                             static_cast<unsigned long long>(g_rt69CdCbByReason[1]),
                             static_cast<unsigned long long>(g_rt69CdCbByReason[7]),
                             static_cast<unsigned long long>(g_rt69CdCbByReason[8]),
                             cdCallbackOn() ? 1 : 0,
                             static_cast<unsigned long long>(g_cdStatusCalls),
                             cdStatusPauseOn() ? 1 : 0,
                             static_cast<unsigned long long>(g_cdSyncCalls),
                             g_cdSyncRa,
                             static_cast<unsigned long long>(g_rt68CdStatusPause),
                             static_cast<unsigned long long>(g_rt68CdStatusRead),
                             static_cast<unsigned long long>(g_rt68CdWake),
                             g_cdStreamTiming.initialized ? 1 : 0,
                             g_cdStreamTiming.active ? 1 : 0,
                             g_cdStreamTiming.paused ? 1 : 0,
                             static_cast<unsigned long long>(
                                 g_cdStreamTiming.producedSectors),
                             static_cast<unsigned long long>(
                                 g_cdStreamTiming.consumedSectors),
                             g_cdStreamingLbn, g_cdStreamingEndLbn);
    for (uint32_t i = 0; i < 16u && used > 0 && static_cast<size_t>(used) < outSize - 64; ++i)
    {
        const CdReqRing &r = g_cdReqRing[(g_cdReqRingPos + i) & 15u];
        if (r.id == 0u) continue;
        used += std::snprintf(out + used, outSize - static_cast<size_t>(used),
                              " #%u/lbn%u/s%u/b%x/ra%x/%d", r.id, r.lbn, r.sectors, r.buf, r.ra, r.ok);
    }
    if (used > 0 && static_cast<size_t>(used) < outSize - 2)
        std::snprintf(out + used, outSize - static_cast<size_t>(used), ")");
}

// rt68 quit/title culpado 7 (log l8ad: titulo alcancado, gif
// congelado 65s, wake/vsint sem efeito, CD avancando,
// cri 2e2c alternando): stream CD pausado na transicao
// quit->titulo prendia o CRI esperando setores que nunca
// produzem. Watchdog (gif congelado >=1s) despausa o stream
// contado; sem escrever ABA, sem fabricar callback/SIGNAL.
uint64_t ps2xCdQuitWake()
{
    using namespace ps2_stubs;
    if (g_cdStreamTiming.initialized && g_cdStreamTiming.paused) {
        g_cdStreamTiming.paused = false;
        ++g_rt68CdWake;
        return 1u;
    }
    return 0u;
}

// rt68 quit5 CD: estado do wake p/ o watchdog contar skip
// nomeado (0=sem stream, z40v stream_init=0 sempre;
// 1=despausou; 2=stream nao pausado). Sem fabricar
// callback/setores quando nao ha stream.
uint64_t ps2xCdQuitWakeState()
{
    using namespace ps2_stubs;
    if (!g_cdStreamTiming.initialized)
        return 0u;
    if (g_cdStreamTiming.paused) {
        g_cdStreamTiming.paused = false;
        ++g_rt68CdWake;
        return 1u;
    }
    return 2u;
}
