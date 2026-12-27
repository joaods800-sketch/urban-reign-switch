// Switch presentation: the software GS produces plain RGBA frames
// (GSCpuBackend::Present -> UploadFrame scratch). v9 presents them through
// deko3d (GPU blit) when it initializes, and falls back to the libnx
// framebuffer blit (aspect-fit, letterboxed) if deko3d fails.
// Audio is stubbed (ps2_audio.cpp) and input is hid (ps2_host_input_switch.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__SWITCH__)
#include <deko3d.h>

#include <mutex>
#endif

namespace ps2_switch_present
{
    bool initialize(); // creates the 1280x720 RGBA framebuffer (double-buffered)
    void shutdown();
    // Blits an RGBA frame (bytes R,G,B,A) to the screen, aspect-fit. No-op if
    // the frame is empty or the framebuffer is not ready.
    void present(const uint8_t *rgba, uint32_t width, uint32_t height, bool newFrame);
    // rt66: ponte latch software (frontend grava, runtime consome 1x).
    void noteLatchedNewFrame(bool newFrame);
    bool consumeLatchedNewFrame();
    // v6: blits a solid magenta frame and logs "test frame presented" (via
    // urban::log, category GS).
    // Proves the blit path end to end before any real GS frame exists; the
    // first real frame overwrites it and still logs "first frame presented".
    void presentTestFrame();
    // True when the user closed the applet (Home -> close / appletMainLoop false).
    bool shouldClose();
    // v6: GS worker queue stats (pending/completed chunks, worker started).
    // False when no threaded GS backend is live. Implemented in
    // gs_threaded_backend.cpp via a live-instance registry, so the Switch
    // heartbeat can read the counters without touching gs_frontend.h (which
    // ps2_runtime.h includes — editing it would rebuild the whole game code).
    bool gsQueueStats(size_t &pending, uint64_t &completed, bool &workerStarted);
    // v10: GS worker busy time (microseconds inside Execute()) + chunks
    // executed. False when no threaded GS backend is live.
    bool gsWorkerBusy(uint64_t &busyUs, uint64_t &chunks);
    // v20.00 A: present assincrono/fila fina (heartbeat). False sem
    // backend threaded vivo.
    struct GsPresentStats
    {
        uint64_t asyncEnqueued = 0, asyncCoalesced = 0, syncEnqueued = 0;
        uint64_t publishWaitUs = 0, publishWaits = 0, publishedBytes = 0;
        uint64_t publishedChunks = 0, pendingChunks = 0;
        uint64_t queueDepthMax = 0, chunkAgeUs = 0, chunkAgeMaxUs = 0; // v27
        uint64_t execMaxUs = 0, workerIdleUs = 0, publishWaitMaxUs = 0; // v27
        uint32_t publishBytes = 0;
        bool asyncEnabled = false, presentPending = false, lastPresentGpu = false;
    };
    bool gsPresentStats(GsPresentStats &out);
    // v13 stall line: band-pool coordinator wait + band-worker idle time
    // (cumulative microseconds). False when no threaded GS backend is live
    // or the inner backend has no band pool.
    bool gsBandStats(uint64_t &coordWaitUs, uint64_t &bandIdleUs);
    // rt66: overlay "<fps> FPS" verde canto superior esquerdo,
    // L3+R3 liga/desliga. FPS medido na camada de present:
    // presents bem-sucedidos/s (direct + software, janela
    // 500 ms), nunca vsync guest. Setters legados ficam p/
    // compatibilidade do host loop, sem alimentar o overlay.
    void setVsyncRate(uint32_t tenthsPerSecond);
    void setNewFrameRate(uint32_t tenthsPerSecond);
    // v17.1: timestamp (us, relógio monotônico) do último pad press
    // publicado ao jogo; o backend mede press->present seguinte nos
    // resumos (aproximação/piso da latência input->tela).
    void notePadPress();
    uint64_t lastPadPressUs();

    // -----------------------------------------------------------------
    // v18.4 frente artefatos (blocos persistem desde v17.3; no log
    // v18.3 o cross-split examinou 4.695 runs/490.121 formas e cortou
    // ZERO — a divergencia intra-run nao foi exercitada, entao o
    // proximo teste precisa separar: imagem ja errada no target,
    // passe parcial apresentado, ou blit/scale/barrier do present).
    //
    // Diagnostico OPT-IN por arquivo em sdmc:/switch/urban-reign/:
    //   gs_present_hash    — hash por regiao do quadro apresentado
    //                        (grade 10x14; a 640x448 cada celula =
    //                        64x32 px guest = 1 pagina CT32 / meia
    //                        pagina C16), logado quando muda, com
    //                        contagem de regioes que REVERTEM a um
    //                        hash de 2..16 quadros atras (bloco
    //                        stale) vs regioes novas. No present
    //                        direto a copia GPU->CPU entra no mesmo
    //                        cmdbuf do blit e o hash roda no present
    //                        seguinte, apos a espera de fence que ja
    //                        existe (sem espera nova; o ultimo
    //                        quadro da sessao nao e hasheado). No
    //                        present software hasheia o frame RGBA
    //                        ANTES do overlay FPS. Custo so com a
    //                        flag; imagem padrao inalterada.
    //   gs_present_barrier — DkBarrier_Full + invalidacao total antes
    //                        do blit do present (testa hazard
    //                        draw->blit/cache; so muda timing).
    //   gs_present_nearest — blit principal com FilterNearest em vez
    //                        de FilterLinear (testa scale/filtro).
    // Sem nenhuma flag: so incrementos de contador (custo ~zero).
    // -----------------------------------------------------------------
    constexpr uint32_t kArtifactGridCols = 10u;
    constexpr uint32_t kArtifactGridRows = 14u;
    constexpr uint32_t kArtifactGridCells = kArtifactGridCols * kArtifactGridRows;
    constexpr uint32_t kArtifactHistoryFrames = 16u;

    struct ArtifactStats
    {
        uint64_t directPresents = 0;   // presentImageView com blit submetido
        uint64_t softwarePresents = 0; // present() com blit ok
        uint64_t srcDimChanges = 0;    // src/disp do present direto mudou
        uint64_t srcOffsetPresents = 0; // srcX/srcY != 0 no present direto
        uint64_t dstRectChanges = 0;   // retangulo aspect-fit mudou
        uint64_t overlayUploads = 0;   // re-upload da textura FPS
        uint64_t barrierPresents = 0;  // blits com gs_present_barrier
        uint64_t hashFrames = 0;       // quadros hasheados (flag hash)
        uint64_t hashChanged = 0;      // >=1 regiao diferente do anterior
        uint64_t hashStale = 0;        // identico ao anterior
        uint64_t hashRegionsChanged = 0;
        uint64_t hashRegionsReverted = 0; // regiao voltou a hash antigo
        uint64_t hashMaxRegionsChanged = 0;
        uint64_t hashCopyQueued = 0;   // copias GPU->CPU enfileiradas
        uint64_t hashCopySkipped = 0;  // src grande demais / sem buffer
        uint64_t hashLinesSuppressed = 0; // teto de linhas de log
        uint32_t lastSrcWidth = 0, lastSrcHeight = 0;
        uint32_t lastDisplayWidth = 0, lastDisplayHeight = 0;
    };
    ArtifactStats artifactStats();
    bool artifactHashEnabled();

    // Hash FNV-1a 64 (dobrado p/ 32 bits) de cada celula da grade
    // sobre um frame RGBA8 tightly packed por linha (strideBytes).
    // Puro/platform-shared: o teste no host exercita exatamente isto.
    // Celula (col,row) cobre x em [col*w/cols, (col+1)*w/cols) etc.,
    // entao a mesma grade mapeia guest 640x448 e target 320x224
    // (scale 1/2) celula a celula — os VALORES so sao comparaveis
    // entre runs com a mesma resolucao de src (fullres x painter
    // comparam direto; 1/2 compara padrao de mudanca/reversao).
    inline void artifactHashRegions(const uint8_t *rgba, uint32_t width, uint32_t height,
                                    uint32_t strideBytes, uint32_t out[kArtifactGridCells])
    {
        for (uint32_t row = 0; row < kArtifactGridRows; ++row)
        {
            const uint32_t y0 = row * height / kArtifactGridRows;
            const uint32_t y1 = (row + 1u) * height / kArtifactGridRows;
            for (uint32_t col = 0; col < kArtifactGridCols; ++col)
            {
                const uint32_t x0 = col * width / kArtifactGridCols;
                const uint32_t x1 = (col + 1u) * width / kArtifactGridCols;
                uint64_t h = 0xCBF29CE484222325ull ^ (static_cast<uint64_t>(width) << 32) ^ height ^
                             (static_cast<uint64_t>(row * kArtifactGridCols + col) << 8);
                for (uint32_t y = y0; y < y1; ++y)
                {
                    const uint8_t *p = rgba + static_cast<size_t>(y) * strideBytes +
                                       static_cast<size_t>(x0) * 4u;
                    const uint32_t words = x1 - x0; // 1 palavra RGBA por px
                    for (uint32_t i = 0; i < words; ++i)
                    {
                        uint32_t w;
                        std::memcpy(&w, p + static_cast<size_t>(i) * 4u, 4u);
                        h = (h ^ w) * 0x100000001B3ull;
                    }
                }
                out[row * kArtifactGridCols + col] =
                    static_cast<uint32_t>(h ^ (h >> 32));
            }
        }
    }

    struct ArtifactDiff
    {
        uint32_t changed = 0;  // regioes != quadro anterior
        uint32_t reverted = 0; // mudaram p/ um hash de 2..N quadros atras
    };

    // `history` = anel dos ultimos quadros hasheados (o mais recente
    // e o quadro anterior, em `historyNewest`); reversao so conta
    // hash igual a um quadro ESTRITAMENTE mais velho que o anterior
    // (bloco que voltou no tempo), nunca o proprio anterior.
    inline ArtifactDiff artifactDiffRegions(
        const uint32_t cur[kArtifactGridCells], const uint32_t prev[kArtifactGridCells],
        const uint32_t history[kArtifactHistoryFrames][kArtifactGridCells],
        uint32_t historyCount, uint32_t historyNewest)
    {
        ArtifactDiff d;
        for (uint32_t cell = 0; cell < kArtifactGridCells; ++cell)
        {
            if (cur[cell] == prev[cell])
                continue;
            ++d.changed;
            for (uint32_t age = 1; age < historyCount && age < kArtifactHistoryFrames; ++age)
            {
                const uint32_t idx =
                    (historyNewest + kArtifactHistoryFrames - age) % kArtifactHistoryFrames;
                if (cur[cell] == history[idx][cell])
                {
                    ++d.reverted;
                    break;
                }
            }
        }
        return d;
    }
#if defined(__SWITCH__)
    // Fase 2 D3c (§8.90): o card deko3d REUSA o device/queue do present
    // (opção (a) do §8.88) — nunca cria um segundo device. nullptr quando
    // o present não inicializou o deko3d (fallback: painter desenha tudo).
    // `queueSubmitMutex()` serializa os submits do present e do card na
    // mesma fila. O CardDeko TEM que ser destruído antes de `shutdown()`
    // (o device/queue são emprestados, nunca destruídos pelo card).
    DkDevice device();
    DkQueue queue();
    std::mutex &queueSubmitMutex();
    // v17.0: present direto de uma imagem GPU (target do card) para o
    // swapchain, aspect-fit pelo tamanho de display do guest, com o
    // overlay de FPS composto por cima. False = sem swapchain/falha
    // (o chamador cai no caminho software). Chamado na thread do GS
    // worker (dentro do Present do backend); o submit é serializado
    // com o do card pela mesma queueSubmitMutex.
    bool presentImageView(const DkImageView &srcView, uint32_t srcX, uint32_t srcY, uint32_t srcWidth,
                          uint32_t srcHeight, uint32_t displayWidth, uint32_t displayHeight,
                          bool newFrame);
    // Compat card legado (TU fora do repo rastreado): sem
    // identidade de quadro novo, nunca conta unique.
    bool presentImageView(const DkImageView &srcView, uint32_t srcX, uint32_t srcY, uint32_t srcWidth,
                          uint32_t srcHeight, uint32_t displayWidth, uint32_t displayHeight);
    bool gpuPresentReady();
    // v17.2 (regressão v17.1): a fila GPU compartilhada é declarada
    // morta quando um fence de present/card estoura o timeout — o
    // present deko3d para de adquirir/esperar nela (nunca WaitIdle
    // sem timeout) e o present software tenta o framebuffer libnx
    // como saída. O card chama noteQueueDead() no timeout de fence
    // dele; o present chama no timeout do fence de present.
    void noteQueueDead(const char *where);
    bool queueDead();
    uint32_t presentStage(); // rt24b watchdog sub-stage
#endif
}
