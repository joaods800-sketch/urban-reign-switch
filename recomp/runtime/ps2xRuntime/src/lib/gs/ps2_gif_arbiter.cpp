#include "runtime/gs/ps2_gif_arbiter.h"
#if defined(__SWITCH__) || defined(PLATFORM_SWITCH)
#include "ps2_switch_tls.h" // v5: PS2X_TLS_STORAGE (no TLS on Switch, PROGRESS.md §8.16/§8.17)
#endif
#ifndef PS2X_TLS_STORAGE
#define PS2X_TLS_STORAGE thread_local
#endif
#include <algorithm>
#include <cstring>

namespace
{
    // v5: PS2X_TLS_STORAGE — plain global on Switch (no TLS there). The
    // arbiter is single-threaded at a time by design (game thread when MTVU
    // is off — the Switch default — VU worker when on), same discipline as
    // its m_queue member, so one shared pool is safe.
    PS2X_TLS_STORAGE std::vector<std::vector<uint8_t>> s_packetPool;
}

GifArbiter::GifArbiter(ProcessPacketFn processFn)
    : m_processFn(std::move(processFn))
{
}

bool GifArbiter::isImagePacket(const uint8_t *data, uint32_t sizeBytes)
{
    if (!data || sizeBytes < 16u)
        return false;

    uint64_t tagLo = 0;
    std::memcpy(&tagLo, data, sizeof(tagLo));
    const uint8_t flg = static_cast<uint8_t>((tagLo >> 58) & 0x3u);
    return flg == 2u;
}

// GIF path of the packet being processed, for PS2X_GS_TRACE (defined in gs_frontend.cpp).
extern PS2X_TLS_STORAGE int g_gsTracePath;

void GifArbiter::submit(GifPathId pathId, const uint8_t *data, uint32_t sizeBytes, bool path2DirectHl)
{
    if (!data || sizeBytes < 16 || !m_processFn)
        return;

    GifArbiterPacket pkt;
    pkt.pathId = pathId;
    pkt.path2DirectHl = (pathId == GifPathId::Path2) && path2DirectHl;
    pkt.path3Image = (pathId == GifPathId::Path3) && isImagePacket(data, sizeBytes);
    if (!s_packetPool.empty())
    {
        pkt.data = std::move(s_packetPool.back());
        s_packetPool.pop_back();
    }
    pkt.data.assign(data, data + sizeBytes);
    m_queue.push_back(std::move(pkt));
}

void GifArbiter::drain()
{
    if (!m_processFn)
        return;

    // rt57 missao2: ordem de SUBMISSAO (FIFO), nao prioridade
    // de path. O stable_sort por path reordenava pacotes entre
    // paths e um SIGNAL/FINISH podia sair da ordem do guest
    // (handler/ABA nunca avancava na transicao). Unica regra
    // mantida: DIRECTHL nao preempta PATH3 IMAGE pendente --
    // ele espera atras das imagens ja submetidas, resto FIFO.
    while (!m_queue.empty())
    {
        size_t pick = 0;
        if (m_queue[0].path2DirectHl)
        {
            for (size_t i = 1; i < m_queue.size(); ++i)
            {
                if (m_queue[i].path3Image)
                {
                    pick = i;
                    break;
                }
            }
        }
        GifArbiterPacket pkt = std::move(m_queue[pick]);
        m_queue.erase(m_queue.begin() + static_cast<std::ptrdiff_t>(pick));
        if (!pkt.data.empty())
        {
            g_gsTracePath = static_cast<int>(pkt.pathId);
            m_processFn(pkt.data.data(), static_cast<uint32_t>(pkt.data.size()));
            g_gsTracePath = -1;
        }
        if (s_packetPool.size() < 64u && pkt.data.capacity() != 0u)
            s_packetPool.push_back(std::move(pkt.data));
    }
}

uint8_t GifArbiter::pathPriority(GifPathId id)
{
    return static_cast<uint8_t>(id);
}
