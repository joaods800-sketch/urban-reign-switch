/* v15 M2 — native MPEG-2/IPU movie decode.
 *
 * The worker thread runs a vendored GT3 Revisited MPEG-2 decoder (MIT,
 * see native_mpeg2/LICENSE-GT3-REVISITED-MIT.txt) fed with exactly the
 * video-ES bits the emulated IPU consumed (the nf_pushed_bit tap in
 * ps2_ipu.c). It queues one MbRecord per P/B with-blocks MB, in decode
 * order, tagged with a BDEC sequence number. cmd_bdec (EE thread) peeks
 * the record for the current BDEC index and either compares against it
 * (COMPARE mode) or uses its precomputed IDCT output (SERVE mode), while
 * still running the emulated VLC+dequant parse so bit consumption stays
 * exact. See ps2_ipu_native.h and PROGRESS.md §8.76.
 *
 * A/B switch (GT4 model): a file named `movienative.off` next to the
 * running binary (or in the current directory) disables the native supply
 * for the whole run; env URBAN_MOVIE_NATIVE=0 disables it too (Linux
 * testing only).
 */
#include "ps2_ipu_native.h"

#include "native_mpeg2/mpeg2_decoder.h"
#include "ur_novo/present/cutscene_ring.hpp"  // rt69 frente C

#include <atomic>
#include <condition_variable>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>
#ifdef __SWITCH__
#include <switch.h>
#endif
#ifdef __linux__
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace {

using gt3r::video::Mpeg2Decoder;

constexpr uint64_t kCompareFirst = PS2_IPU_NATIVE_COMPARE_FIRST;
constexpr uint64_t kSpotInterval = 4096; /* every Nth BDEC is a spot-check */

/* --- tap dump (diagnostic, env-gated) ---------------------------------- */
FILE *g_tap_fp = nullptr;
bool g_tap_tried = false;
uint64_t g_tap_bits = 0;
/* Dump accumulator (tap dump only): the committed video bits, joined
 * MSB-first into bytes exactly as the engine accumulator does. */
unsigned g_dump_acc_byte = 0;
int g_dump_acc_bits = 0;
/* Engine accumulator (worker feed only). */
unsigned g_acc_byte = 0;
int g_acc_bits = 0;

FILE *tap_file() {
    if (!g_tap_tried) {
        g_tap_tried = true;
        const char *p = getenv("PS2_IPU_TAP_DUMP");
        if (p && *p) g_tap_fp = fopen(p, "wb");
    }
    return g_tap_fp;
}

/* --- A/B switch --------------------------------------------------------- */
bool g_enabled_known = false;
bool g_enabled = false;  // rt54 missao2 janela: IPU native OFF padrao (env/file religam)
/* rt68 decoder shadow: medicao full-frame SO (pictures/blocks/
 * push_us/diff amostrado), present intocado, SERVE proibido.
 * Opt-in arquivo moviedecoder.shadow ou URBAN_DECODER_SHADOW=1;
 * kill-switch moviedecoder.off / URBAN_DECODER_SHADOW=0 /
 * movienative.off. Native segue OFF padrao (suspeito
 * quit/missao2 desde rt54); shadow nao religa SERVE. */
bool g_shadow_known = false;
bool g_shadow = false;
bool g_shadow_killed = false;
uint64_t g_shadow_dropped = 0;  /* cap fila estourado */
constexpr uint64_t kShadowQueueCapBytes = 4ull << 20;

bool file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f) fclose(f);
    return f != nullptr;
}
bool shadow_enabled() {
    if (!g_shadow_known) {
        g_shadow_known = true;
        const char *env = getenv("URBAN_DECODER_SHADOW");
        if (env && strcmp(env, "1") == 0) g_shadow = true;
        if (file_exists("moviedecoder.shadow")) g_shadow = true;
        if (env && strcmp(env, "0") == 0) g_shadow = false;
        if (file_exists("moviedecoder.off") ||
            file_exists("movienative.off"))
            g_shadow = false;  /* kill-switch vence opt-in */
    }
    return g_shadow && !g_shadow_killed;
}

/* --- rt69 frente C: cutscene ring + CSC shader + present direto ---
 * rt69 tudo-combinada: caminho ATIVO por default, sem flag manual
 * (Joao: implementar tudo): decode full-frame + ring em shadow e
 * present do ring SO apos o gate provar (rt75: amostra >=5,
 * >=3 e >=60% limpos, corrente limpo; rt73 amostra 10 ainda
 * travava na carga do log rt74 4csu -- feed pos-Capcom aos
 * ~11 s, census pics=6 win=3/5 why=gate_window pushed=0
 * pres=0, sessao morreu antes do 10o observado)
 * (dims/hash/indice integros, serr de emenda dropado); antes disso e em qualquer falha o
 * guest apresenta (L2, fallback livre). Arquivo ao lado do NRO:
 * moviedirect.shadow = shadow-only (nunca serve);
 * moviedirect.serve = explicito (idem default). Kill-switch
 * moviedirect.off / movienative.off vence tudo. Env
 * URBAN_MOVIE_DIRECT=shadow|serve|0 (teste host). */
std::once_flag g_movie_flags_once;  /* rt75: init sem corrida
 * present(EE/poll) x worker(prewarm) x feed(EE) */
ur::present::CutsceneGate g_movie_gate;
std::mutex g_movie_mu;
ur::present::CutsceneRing g_movie_ring;
ur::present::CutsceneAudioClock g_movie_clock;
std::vector<uint8_t> g_movie_planes[ur::present::kCutsceneRingSlots];
uint64_t g_movie_frame_index = 0;
uint64_t g_movie_last_serr = 0;
uint64_t g_movie_present_seq = 0;
/* rt74: produtor observe-once + chegada do ultimo frame.
 * Substitui last_push (nascia 0, shadow nunca empurra: o poll
 * latchava guest_left no 1o vsync pos-prova, log rt73 1qd2
 * prove_at=10 pushed=0 pres=0 why=guest_left_movie). */
ur::present::CutsceneProducer g_movie_producer;
uint64_t g_movie_present_fails = 0;
bool g_movie_anchored = false;
bool g_movie_clock_audio = false;
/* rt70: frames decodificados em shadow que o ring nao aceitou
 * (Full/janela sem consumidor -- present so consome servindo).
 * Contados e descartados p/ o decoder acompanhar o guest e o
 * gate fechar a janela; guest apresenta (L2). Servindo, o
 * comportamento segue backpressure (segura e retenta). */
uint64_t g_movie_shadow_drop = 0;
/* rt71: frames serr (emenda do feed DMA) dropados do ring: slice
 * corrompida nunca apresenta; repeat do anterior cobre o PTS e o
 * indice segue (sync/legenda pelo relogio, sem deriva). */
uint64_t g_movie_serr_drop = 0;
/* rt70: fila de entrada estourou sem supply nativo -> feed morto
 * ate o proximo reset/filme, fallback nomeado queue_overflow. */
std::atomic<bool> g_movie_feed_dead{false};  /* rt75: lido sem trava no feed_wanted */
uint64_t g_movie_feed_dead_events = 0;
/* rt73: worker pre-aquecido pelo poll do present antes do 1o
 * frame (feed mais cedo: spawn do decoder fora do caminho do
 * 1o feed DMA). 1 no census = prewarm aconteceu neste filme. */
std::atomic<int> g_movie_prewarm{0};
/* rt70: records MB nao enfileirados (supply OFF: ninguem consome;
 * enfileirar o filme inteiro custaria ~164 MB). */
uint64_t g_rec_skip_supply_off = 0;

uint64_t movie_now_us() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
void movie_flags_init() {
    std::call_once(g_movie_flags_once, [] {
    const char *env = getenv("URBAN_MOVIE_DIRECT");
    if (env && strcmp(env, "shadow") == 0) g_movie_gate.shadow_flag = true;
    if (env && strcmp(env, "serve") == 0) g_movie_gate.serve_flag = true;
    if (file_exists("moviedirect.shadow")) g_movie_gate.shadow_flag = true;
    if (file_exists("moviedirect.serve")) g_movie_gate.serve_flag = true;
    if (env && strcmp(env, "0") == 0) g_movie_gate.kill = true;
    if (file_exists("moviedirect.off") || file_exists("movienative.off"))
        g_movie_gate.kill = true;  /* kill-switch vence tudo */
    /* Default ativo gated: so shadow explicito (sem serve) segura
     * o serve; sem nenhuma flag, auto serve apos gate provado. */
    if (!g_movie_gate.shadow_flag || g_movie_gate.serve_flag)
        g_movie_gate.auto_default = true;
    });
}
bool movie_shadow_on() {
    movie_flags_init();
    return g_movie_gate.shadow_on();
}
/* Worker: frame full decodificado -> gate + ring. Retorna false se
 * o ring nao aceitou agora (Full/janela): o worker segura o frame
 * (backpressure de decode) e tenta de novo -- nunca dropa em
 * silencio, senao o indice pula e o gate latcha. */
bool movie_on_frame(const gt3r::video::Frame &f, double fps,
                    uint64_t serr_total) {
    std::lock_guard<std::mutex> lk(g_movie_mu);
    if (fps > 1.0) g_movie_ring.set_frame_rate(fps);
    const int64_t pts = (int64_t)g_movie_frame_index *
                        g_movie_ring.frame_dur_us;
    /* rt75: planos validados ANTES do hash (hash le w*h/cw*ch;
     * dims lixo/plano curto na carga liam fora do vetor no
     * worker e o gate so conferia dims depois). Invalido =
     * hash 0: observe latcha nomeado (bad_dims/hash_degenerate),
     * nunca Push, guest segue (L2). */
    const bool planes_ok = ur::present::cutscene_planes_ok(
        (uint32_t)f.width, (uint32_t)f.height, f.y.size(),
        f.u.size(), f.v.size());
    const uint64_t hash =
        planes_ok ? ur::present::cutscene_frame_hash(
                        f.y.data(), f.u.data(), f.v.data(),
                        (uint32_t)f.width, (uint32_t)f.height)
                  : 0;
    const uint64_t mono = movie_now_us();
    if (!g_movie_anchored) {
        g_movie_clock.anchor(pts, mono);
        g_movie_anchored = true;
    }
    const int64_t media = g_movie_clock.media_us(mono);
    /* rt74: observa 1x (retry de backpressure nao conta 2x nem
     * latcha IndexJump) e decide DEPOIS: o frame limpo que
     * prova o gate ja empurra; serr nunca entra no ring
     * (repeat cobre o PTS, indice avanca, sync/legenda sem
     * deriva); limpo sem serve descarta contado em shadow
     * (ring sem consumidor nao guarda frame velho, rt72).
     * Falha dura no observe (dims/hash/indice/tempestade/kill)
     * derruba serve_on: a acao vira drop contado, nunca Push. */
    if (g_movie_producer.observe_once(
            g_movie_gate, g_movie_frame_index, (uint32_t)f.width,
            (uint32_t)f.height, hash,
            ur::present::cutscene_serr_delta(serr_total,
                                             g_movie_last_serr),
            mono))
        g_movie_last_serr = serr_total;
    switch (g_movie_producer.action(g_movie_gate)) {
    case ur::present::CutsceneFrameAction::SerrDrop:
        ++g_movie_serr_drop;
        break;
    case ur::present::CutsceneFrameAction::ShadowDrop:
        ++g_movie_shadow_drop;
        break;
    case ur::present::CutsceneFrameAction::Push: {
        int slot = -1;
        auto pr = g_movie_ring.push(g_movie_ring.gen,
                                    g_movie_frame_index, pts,
                                    (uint32_t)f.width,
                                    (uint32_t)f.height, hash, media,
                                    &slot);
        if (pr == ur::present::CutscenePush::Full ||
            pr == ur::present::CutscenePush::TooFarAhead)
            return false;  /* backpressure: segura e retenta o
                            * mesmo indice sem re-observar; se o
                            * hold passar de 2 s o poll latcha
                            * guest_left e o retry descarta em
                            * shadow (fallback guest destrava) */
        if (pr == ur::present::CutscenePush::Ok && slot >= 0 &&
            planes_ok) {
            /* rt75: copia exata ysz/csz/csz (layout empacotado
             * que o present le); vetor com padding deslocaria
             * U/V no present. */
            const size_t ysz = size_t(f.width) * size_t(f.height);
            const size_t csz = size_t((f.width + 1) / 2) *
                               size_t((f.height + 1) / 2);
            auto &dst = g_movie_planes[slot];
            dst.clear();
            dst.insert(dst.end(), f.y.begin(),
                       f.y.begin() + (ptrdiff_t)ysz);
            dst.insert(dst.end(), f.u.begin(),
                       f.u.begin() + (ptrdiff_t)csz);
            dst.insert(dst.end(), f.v.begin(),
                       f.v.begin() + (ptrdiff_t)csz);
        } else {
            ++g_movie_shadow_drop;  /* BadDims/StaleGen: contado */
        }
        break;
    }
    }
    g_movie_producer.commit();
    ++g_movie_frame_index;
    return true;
}
void movie_reset_locked() {
    g_movie_feed_dead.store(false);  /* rt70: filme novo rearma */
    g_movie_prewarm.store(0);   /* rt73: prewarm por filme */
    g_movie_ring.bump_generation();
    g_movie_gate.new_movie();
    g_movie_clock.reset();
    g_movie_frame_index = 0;
    g_movie_last_serr = 0;
    g_movie_producer.reset();  /* rt74: pending/chegada por filme */
    g_movie_anchored = false;
    g_movie_present_fails = 0;
}

/* --- engine state -------------------------------------------------------- */
std::mutex g_mu;
std::condition_variable g_cv_in;  /* input bytes available / stop */
std::deque<uint8_t> g_input;      /* fed ES bytes, worker drains them */
std::deque<ps2_ipu_native_mb> g_records; /* queued MB records (seq order) */
uint64_t g_next_seq = 0;          /* seq of the next record to queue */
uint64_t g_bdec_index = 0;        /* BDECs committed by the game */
uint64_t g_compared = 0;          /* MBs actually compared clean */
uint64_t g_served = 0;            /* MBs served natively (IDCT skipped) */
uint64_t g_fallback = 0;          /* MBs that fell back to emulated */
uint64_t g_mismatch = 0;          /* compare mismatches (disables native) */
uint64_t g_worker_pushes = 0;     /* dec.push() calls (diagnostic) */
uint64_t g_records_queued = 0;    /* records ever queued (diagnostic) */
uint64_t g_worker_push_us = 0;    /* total us inside dec.push() (diagnostic) */
uint64_t g_worker_push_max_us = 0; /* rt11 fatia0: maior push (chunk DMA) */
uint64_t g_pix_tol = 0;           /* rt11: PIX diff<=1 tolerado */
uint64_t g_pix_tol_max = 0;       /* maior max_abs_diff tolerado */
uint64_t g_pix_tol_ndiff = 0;     /* amostras divergentes toleradas */
uint64_t g_worker_bytes = 0;      /* total bytes pushed to the decoder */
uint64_t g_dec_pictures = 0;      /* decoder pictures finished (diagnostic) */
uint64_t g_dec_blocks = 0;        /* decoder coded_mbs_blocks (diagnostic) */
uint64_t g_dec_slice_err = 0;     /* decoder slice errors (diagnostic) */
bool g_disabled = false;          /* permanently off (mismatch) */
uint64_t g_dup_dropped = 0;       /* phantom duplicate records dropped */
uint64_t g_phantom_drops = 0;     /* HDR-resync drops (eff seq offset) */
uint64_t g_resyncs = 0;           /* HDR resync drops */
uint64_t g_refunds = 0;           /* resyncs proven by clean compares */
uint64_t g_serve_after = kCompareFirst; /* compares needed for SERVE */
bool g_pending_refund = false;    /* resync awaiting its proof */
/* Sanity bound only (whole movie is 213623 records): the real guard
 * is the mismatch budget, which only proven resyncs refund -- an
 * unproven desync burns 8 and disables long before this. The old
 * cap of 64 would itself have become the next permanent OFF
 * (mkhy: 12 resyncs by idx 64535, phantom interval shrinking). */
constexpr uint64_t kMaxResyncs = 262144;
int g_last_pic = -1;              /* last queued record picture/pos */
int g_last_pos = -1;
/* Last mismatch detail (census; ps2_log never reaches the Switch log). */
struct MmDetail {
    int kind = 0; /* 1=HDR 2=pixel */
    uint64_t idx = 0;
    int b_intra = 0, b_cbp = 0, b_field = 0, qsc = 0;
    int r_pic = '?', r_x = -1, r_y = -1, r_intra = 0, r_cbp = 0, r_field = 0;
    int d_blk = -1, d_idx = -1, d_emu = 0, d_rec = 0;
} g_mm;
bool g_stop = false;
/* rt12: TEMP-DIAG fprintf so com PS2_IPU_TEMP_DIAG=1 (default
 * off: gate4/5 logavam por record no worker, custo no filme). */
bool temp_diag() {
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("PS2_IPU_TEMP_DIAG");
        on = (e && e[0] == '1' && !e[1]) ? 1 : 0;
    }
    return on != 0;
}
/* rt12: contadores cumulativos (reset nao zera) + telemetria
 * de placement do worker (core3/prioridade no Switch). */
uint64_t g_cum_served = 0, g_cum_fallback = 0, g_cum_pics = 0;
uint32_t g_worker_core_rc = 0xFFFFFFFFu, g_worker_prio_rc = 0xFFFFFFFFu;
bool g_worker_started = false;
std::thread g_worker;
/* rt73: ensure_worker agora e chamado do poll (present) e do
 * feed (EE): serializa spawn/stop p/ nao criar 2 workers. */
std::mutex g_worker_mu;
Mpeg2Decoder *g_dec = nullptr;
/* v15 M2 lookahead: host quant matrices (SETIQ values, raster order).
 * The worker decodes nothing until both arrive (the decoder's own
 * ES parse reads heap garbage for this stream); later updates are
 * applied before the next push (no-op when unchanged). */
uint8_t g_q_intra[64];
uint8_t g_q_nonintra[64];
bool g_q_have_intra = false;
bool g_q_have_nonintra = false;
bool g_q_pend = false;              /* matrices waiting to be applied */
uint64_t g_q_updates = 0;           /* set_quant calls (diagnostic) */

/* Record callback (worker thread, during dec.push()). Every with-blocks
 * MB is queued: the game decodes I pictures with per-MB BDEC commands
 * (mbi=1), not IDEC (the census shows IDEC:0 for this movie), so I
 * records are BDEC records too and the sequence must include them. */
void on_mb_record(const Mpeg2Decoder::MbRecord &r, void * /*ctx*/) {
    /* rt70: sem supply nativo ninguem consome records (peek/BDEC
     * gateados por enabled; shadow/ring so querem frames). Nao
     * enfileirar: o filme inteiro seriam 213623 records (~164 MB)
     * crescendo sem teto agora que o feed roda com supply OFF. */
    if (!ps2_ipu_native_enabled()) {
        ++g_rec_skip_supply_off;
        return;
    }
    /* TEMP-DIAG gate4: log picture transitions (seq of the first record
     * of each picture) to locate the phantom record (online stream has
     * one extra record before seq 10382 vs the offline tap decode). */
    static char last_pic = 0;
    if (r.pic_type != last_pic) {
        if (temp_diag() && g_next_seq < 200000)
            fprintf(stderr, "[ipu] NATIVE PIC seq=%llu type=%c\n",
                    (unsigned long long)g_next_seq, r.pic_type);
        last_pic = r.pic_type;
    }
    /* TEMP-DIAG gate5: log picture-10/11 records (seq 9262..11300) with MB
     * coordinates to locate the phantom records. */
    if (temp_diag() && g_next_seq >= 9262 && g_next_seq <= 11300)
        fprintf(stderr, "[ipu] NATIVE REC seq=%llu pic=%c x=%d y=%d intra=%d cbp=%u\n",
                (unsigned long long)g_next_seq, r.pic_type, r.mb_x, r.mb_y,
                r.intra ? 1 : 0, r.cbp);
    ps2_ipu_native_mb m;
    std::memcpy(m.y, r.y, sizeof(m.y));
    std::memcpy(m.cb, r.cb, sizeof(m.cb));
    std::memcpy(m.cr, r.cr, sizeof(m.cr));
    m.intra = r.intra ? 1 : 0;
    m.cbp = r.cbp;
    m.field_dct = r.field_dct ? 1 : 0;
    m.pic_type = r.pic_type;
    m.mb_x = r.mb_x;
    m.mb_y = r.mb_y;
    m.pic_index = r.pic_index;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        /* Phantom-duplicate suppression (see ps2_ipu_native_rec_dup):
         * a re-decoded slice prefix re-emits MBs already queued; one
         * extra record shifts every later seq and the HDR check then
         * mismatches on every BDEC (8/8 in log 4pr0). Drop it before
         * it takes a seq number. */
        int pos = r.mb_y * 256 + r.mb_x;
        if (ps2_ipu_native_rec_dup(g_last_pic, g_last_pos,
                                   r.pic_index, pos)) {
            g_dup_dropped++;
            return;
        }
        g_last_pic = r.pic_index;
        g_last_pos = pos;
        m.seq = g_next_seq++;
        g_records.push_back(m);
        g_records_queued++;
    }
}

void worker_main() {
    /* v15 M2: the worker must stay ahead of the EE (records are consumed
     * as fast as the EE issues BDECs). The emulator's threads otherwise
     * starve it on the shared vCPUs, so raise its scheduling priority.
     * Best-effort: setpriority on the thread id; failure is ignored. */
#ifdef __linux__
    {
        long tid = (long)syscall(SYS_gettid);
        if (tid > 0) setpriority(PRIO_PROCESS, (id_t)tid, -10);
    }
#endif
#ifdef __SWITCH__
    /* rt12: worker no core 3 (EE=1, GS/main=0, VU=2 no padrao do
     * runtime) com prioridade alta (0x2A, mesma faixa do EE):
     * dec_nat 22,35ms/pic disputava core com EE/GS e ~43% das
     * pictures dropavam no CRI. Best-effort, rc no census. */
    {
        Handle h = threadGetCurHandle();
        g_worker_core_rc = svcSetThreadCoreMask(h, 3, 1u << 3);
        g_worker_prio_rc = svcSetThreadPriority(h, 0x2A);
    }
#endif
    Mpeg2Decoder dec;
    dec.set_mb_record_fn(on_mb_record, nullptr);
    /* rt69: full-frame (MC+saida) SO com moviedirect shadow/serve;
     * sem flag, records-only identico ao caminho atual. Records MB
     * sao emitidos nos dois modos (rec_emit incondicional). */
    dec.set_records_only(!movie_shadow_on());
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_dec = &dec;
    }
    std::vector<uint8_t> buf;
    for (;;) {
        {
            std::unique_lock<std::mutex> lk(g_mu);
            g_cv_in.wait(lk, [] { return g_stop || !g_input.empty(); });
            if (g_stop) break;
            /* v15 M2 lookahead: do not decode until the host quant
             * matrices arrived (first SETIQ); the decoder's defaults
             * are wrong for this stream and its ES parse reads heap
             * garbage. Bytes stay queued meanwhile. If the queue grows
             * large without matrices (non-movie IPU use), proceed with
             * the defaults rather than stalling forever. */
            if ((!g_q_have_intra || !g_q_have_nonintra) && g_input.size() < 65536) {
                g_cv_in.wait_for(lk, std::chrono::milliseconds(100), [] {
                    return g_stop || (g_q_have_intra && g_q_have_nonintra);
                });
                if (g_stop) break;
                if ((!g_q_have_intra || !g_q_have_nonintra) && g_input.size() < 65536)
                    continue;
            }
            /* Apply pending host matrices before decoding these bytes
             * (no-op when unchanged: a repeated SETIQ of the same
             * values must not disturb the stream). Only the matrices
             * that arrived are applied; the other keeps the decoder's
             * default until its SETIQ arrives. */
            if (g_q_pend) {
                dec.set_quant_matrices(g_q_have_intra ? g_q_intra : nullptr,
                                       g_q_have_nonintra ? g_q_nonintra : nullptr);
                g_q_pend = false;
            }
            if (g_disabled) { /* OFF: never decode for nobody (wwxf) */
                g_input.clear();
                continue;
            }
            buf.assign(g_input.begin(), g_input.end());
            g_input.clear();
        }
        if (!buf.empty()) {
            auto t0 = std::chrono::steady_clock::now();
            dec.push(buf.data(), buf.size());
            auto t1 = std::chrono::steady_clock::now();
            {
                std::lock_guard<std::mutex> lk(g_mu);
                g_worker_pushes++;
                {
                    uint64_t push_us = (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();
                    g_worker_push_us += push_us;
                    if (push_us > g_worker_push_max_us)
                        g_worker_push_max_us = push_us;
                }
                g_worker_bytes += buf.size();
                if (dec.stats().pictures > g_dec_pictures)
                    g_cum_pics += dec.stats().pictures - g_dec_pictures;
                g_dec_pictures = dec.stats().pictures;
                g_dec_blocks = dec.stats().coded_mbs_blocks;
                g_dec_slice_err = dec.stats().slice_errors;
            }
            /* Drain decoded frames. Sem moviedirect: descarta (so
             * records importam). Com shadow/serve: frame vai p/ o
             * ring; ring cheio/janela = segura o frame e retenta
             * com espera curta (backpressure, nunca drop silencioso
             * nem espera sem teto: stop/reset interrompe). */
            gt3r::video::Frame f;
            while (dec.pop(f)) {
                if (!movie_shadow_on()) continue;
                while (!movie_on_frame(f, dec.sequence().frame_rate,
                                       dec.stats().slice_errors)) {
                    std::unique_lock<std::mutex> lk(g_mu);
                    if (g_cv_in.wait_for(lk, std::chrono::milliseconds(2),
                                         [] { return g_stop; }))
                        break;
                }
                if (g_stop) break;
            }
        }
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_dec = nullptr;
    }
}

void ensure_worker() {
    std::lock_guard<std::mutex> lk(g_worker_mu);
    if (g_worker_started) return;
    g_worker_started = true;
    g_stop = false;
    g_worker = std::thread(worker_main);
}

void stop_worker() {
    /* Segura g_worker_mu no join: ensure concorrente (poll/feed)
     * espera o reset terminar em vez de spawnar no meio dele.
     * O worker nao pega g_worker_mu, entao nao ha deadlock. */
    std::lock_guard<std::mutex> lk(g_worker_mu);
    if (!g_worker_started) return;
    {
        std::lock_guard<std::mutex> lk2(g_mu);
        g_stop = true;
    }
    g_cv_in.notify_all();
    if (g_worker.joinable()) g_worker.join();
    g_worker_started = false;
    g_stop = false;
}

} // namespace

/* Shared bit-packer: append bits [from_bit, to_bit) of base (MSB-first)
 * to a byte accumulator, emitting whole bytes through emit(). */
template <typename Emit>
static void pack_bits(const uint8_t *base, uint64_t from_bit, uint64_t to_bit,
                      unsigned &acc_byte, int &acc_bits, Emit &&emit) {
    uint64_t b = from_bit;
    if (to_bit <= b) return;
    while (b < to_bit && acc_bits > 0) {
        unsigned bit = (base[b >> 3] >> (7 - (b & 7))) & 1u;
        acc_byte = (acc_byte << 1) | bit;
        acc_bits++;
        b++;
        if (acc_bits == 8) {
            emit((uint8_t)(acc_byte & 0xFFu));
            acc_byte = 0;
            acc_bits = 0;
        }
    }
    while (b + 8 <= to_bit) {
        unsigned byte = base[b >> 3];
        if (b & 7) {
            unsigned sh = (unsigned)(b & 7);
            byte = (unsigned)((base[b >> 3] << sh) |
                              (base[(b >> 3) + 1] >> (8 - sh))) & 0xFFu;
        }
        emit((uint8_t)byte);
        b += 8;
    }
    while (b < to_bit) {
        unsigned bit = (base[b >> 3] >> (7 - (b & 7))) & 1u;
        acc_byte = (acc_byte << 1) | bit;
        acc_bits++;
        b++;
    }
}

extern "C" void ps2_ipu_native_tap_dump_bits(const uint8_t *base, uint64_t from_bit, uint64_t to_bit) {
    FILE *f = tap_file();
    if (to_bit <= from_bit) return;
    g_tap_bits += (to_bit - from_bit);
    if (!f) return;
    pack_bits(base, from_bit, to_bit, g_dump_acc_byte, g_dump_acc_bits,
              [f](uint8_t byte) { fputc((int)byte, f); });
}

extern "C" void ps2_ipu_native_set_quant(int nonintra, const uint8_t *matrix_raster64) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_q_updates++;
    if (nonintra) {
        if (g_q_have_nonintra && std::memcmp(g_q_nonintra, matrix_raster64, 64) == 0)
            return;
        std::memcpy(g_q_nonintra, matrix_raster64, 64);
        g_q_have_nonintra = true;
    } else {
        if (g_q_have_intra && std::memcmp(g_q_intra, matrix_raster64, 64) == 0)
            return;
        std::memcpy(g_q_intra, matrix_raster64, 64);
        g_q_have_intra = true;
    }
    g_q_pend = true;
    g_cv_in.notify_all(); /* wake the worker gate */
}

extern "C" void ps2_ipu_native_feed_bits(const uint8_t *base, uint64_t from_bit, uint64_t to_bit) {
    if (to_bit <= from_bit) return;
    if (!ps2_ipu_native_enabled() && !shadow_enabled() &&
        !movie_shadow_on())
        return;
    /* Feed the engine: accumulate bits into whole bytes (same MSB-first
     * bitstream the IPU reads) and hand them to the worker thread. */
    std::vector<uint8_t> bytes;
    pack_bits(base, from_bit, to_bit, g_acc_byte, g_acc_bits,
              [&bytes](uint8_t byte) { bytes.push_back(byte); });
    if (bytes.empty()) return;
    ensure_worker();
    std::lock_guard<std::mutex> lk(g_mu);
    if (!ps2_ipu_native_should_feed(1, g_disabled ? 1 : 0) &&
        !shadow_enabled() && !movie_shadow_on())
        return;
    /* rt68 cap fila shadow + rt70 idem p/ o ring do filme:
     * estouro desliga o feed contado com fallback nomeado,
     * nunca bloqueia o guest nem cresce sem teto. rt75: o cap
     * conta o chunk que ENTRA (antes so a fila pre-append: um
     * DMA grande na carga estourava num append so). */
    if (!ps2_ipu_native_enabled() &&
        (shadow_enabled() || movie_shadow_on()) &&
        ur::present::cutscene_feed_overflow(
            g_input.size(), bytes.size(), kShadowQueueCapBytes)) {
        if (shadow_enabled()) {
            g_shadow_killed = true;
            ++g_shadow_dropped;
        }
        if (movie_shadow_on() && !g_movie_feed_dead.load()) {
            g_movie_feed_dead.store(true);
            ++g_movie_feed_dead_events;
            std::lock_guard<std::mutex> mlk(g_movie_mu);
            g_movie_gate.latch(
                ur::present::CutsceneFallback::QueueOverflow);
        }
        g_input.clear();
        return;
    }
    g_input.insert(g_input.end(), bytes.begin(), bytes.end());
    g_cv_in.notify_one();
}

extern "C" uint64_t ps2_ipu_native_tap_bits(void) {
    return g_tap_bits;
}

extern "C" void ps2_ipu_native_reset(void) {
    stop_worker();
    {
        std::lock_guard<std::mutex> lk(g_movie_mu);
        movie_reset_locked();  /* rt69: geracao nova, gate rearma shadow */
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_input.clear();
        g_records.clear();
        g_next_seq = 0;
        g_bdec_index = 0;
        g_compared = 0;
        g_served = 0;
        g_fallback = 0;
        g_mismatch = 0;
        g_worker_pushes = 0;
        g_records_queued = 0;
        g_worker_push_us = 0;
        g_worker_push_max_us = 0;
        g_pix_tol = g_pix_tol_max = g_pix_tol_ndiff = 0;
        g_worker_bytes = 0;
        g_dec_pictures = 0;
        g_dec_blocks = 0;
        g_dec_slice_err = 0;
        g_disabled = false;
        g_dup_dropped = 0;
        g_phantom_drops = 0;
        g_resyncs = 0;
        g_refunds = 0;
        g_serve_after = kCompareFirst;
        g_pending_refund = false;
        g_last_pic = -1;
        g_last_pos = -1;
        g_mm = MmDetail();
    }
    g_acc_byte = 0;
    g_acc_bits = 0;
    g_tap_bits = 0;
    g_dump_acc_byte = 0;
    g_dump_acc_bits = 0;
    g_q_have_intra = false;
    g_q_have_nonintra = false;
    g_q_pend = false;
    g_q_updates = 0;
    /* The tap dump file is per-process (diagnostic); a fresh IPU init
     * starts a fresh dump segment only via a new file. */
}

extern "C" void ps2_ipu_native_census(char *buf, size_t n) {
    if (!n) return;
    std::lock_guard<std::mutex> lk(g_mu);
    int w = std::snprintf(buf, n,
                  "native: %s idx=%llu compared=%llu served=%llu fallback=%llu mismatch=%llu q=%zu decblocks=%llu qmat=I%d/N%d qup=%llu dup=%llu serr=%llu lead=%lld resync=%llu refund=%llu rt68shadow(on=%d serve=0 pictures=%llu push_us=%llu push_max_us=%llu dropped=%llu diff_sample=64)",
                  g_disabled ? "OFF(mismatch)" : (ps2_ipu_native_enabled() ? "on" : "off"),
                  (unsigned long long)g_bdec_index,
                  (unsigned long long)g_compared,
                  (unsigned long long)g_served,
                  (unsigned long long)g_fallback,
                  (unsigned long long)g_mismatch,
                  g_records.size(),
                  (unsigned long long)g_dec_blocks,
                  g_q_have_intra ? 1 : 0, g_q_have_nonintra ? 1 : 0,
                  (unsigned long long)g_q_updates,
                  (unsigned long long)g_dup_dropped,
                  (unsigned long long)g_dec_slice_err,
                  (long long)(g_records_queued - g_phantom_drops) -
                      (long long)g_bdec_index,
                  (unsigned long long)g_resyncs,
                  (unsigned long long)g_refunds,
                  shadow_enabled() ? 1 : 0,
                  (unsigned long long)g_dec_pictures,
                  (unsigned long long)g_worker_push_us,
                  (unsigned long long)g_worker_push_max_us,
                  (unsigned long long)g_shadow_dropped);
    if (w > 0 && (size_t)w < n) {
        int w2 = std::snprintf(
            buf + w, n - (size_t)w,
            " | PS2X_IPU_STATS rt11 clock=steady dec_nat_us=%llu "
            "dec_nat_maxpush_us=%llu dec_nat_avg_pic_us=%llu pics=%llu "
            "pix_tol=%llu pix_max=%llu pix_ndiff=%llu serr=%llu",
            (unsigned long long)g_worker_push_us,
            (unsigned long long)g_worker_push_max_us,
            (unsigned long long)(g_dec_pictures
                                     ? g_worker_push_us / g_dec_pictures
                                     : 0),
            (unsigned long long)g_dec_pictures,
            (unsigned long long)g_pix_tol,
            (unsigned long long)g_pix_tol_max,
            (unsigned long long)g_pix_tol_ndiff,
            (unsigned long long)g_dec_slice_err);
        if (w2 > 0) w += w2;
        if (w > 0 && (size_t)w < n) {
            int w3 = std::snprintf(
                buf + w, n - (size_t)w,
                " rt12_cum_served=%llu rt12_cum_fallback=%llu "
                "rt12_cum_pics=%llu rt12_worker_core3_rc=0x%x "
                "rt12_worker_prio_rc=0x%x",
                (unsigned long long)g_cum_served,
                (unsigned long long)g_cum_fallback,
                (unsigned long long)g_cum_pics,
                g_worker_core_rc, g_worker_prio_rc);
            if (w3 > 0) w += w3;
        }
    }
    if (w > 0 && (size_t)w < n) {
        /* rt69 frente C: census do filme direto. Contadores fecham:
         * pushed = presented+drop_old+drop_late+drop_gen+occ. */
        std::lock_guard<std::mutex> mlk(g_movie_mu);
        const auto &c = g_movie_ring.cnt;
        int w4 = std::snprintf(
            buf + w, n - (size_t)w,
            " MOVIE-DIRECT shadow=%d serve_flag=%d auto=%d serve=%d proven=%d "
            "streak=%u gen=%u occ=%u/%u pushed=%llu pres=%llu rep=%llu "
            "starved=%llu drop_old=%llu drop_late=%llu drop_gen=%llu "
            "push_full=%llu push_ahead=%llu late_ms=%lld/%lld clock=%s "
            "drift_stale=%llu fallback=%llu reason=%s closes=%d "
            "feed=%d fed_kb=%llu pics=%llu rec_skip=%llu "
            "shadow_drop=%llu serr_ev=%llu serr_drop=%llu win=%u/%u "
            "feed_dead=%llu why=%s idx=%llu rt72c=1 "
            "rt73c=1 prewarm=%d seen_tot=%llu clean_tot=%llu "
            "prove_at=%lld prove_ev=%llu revoke_ev=%llu "
            "rt74c=1 frame_age_ms=%lld rt75c=1 "
            "rt76c=1 ring=%u ahead_max=%u audio_notes=%llu",
            g_movie_gate.shadow_on() ? 1 : 0,
            g_movie_gate.serve_flag ? 1 : 0,
            g_movie_gate.auto_default ? 1 : 0,
            g_movie_gate.serve_on() ? 1 : 0, g_movie_gate.proven ? 1 : 0,
            g_movie_gate.clean_streak, g_movie_ring.gen,
            g_movie_ring.occupancy(), ur::present::kCutsceneRingSlots,
            (unsigned long long)c.pushed,
            (unsigned long long)c.presented,
            (unsigned long long)c.repeats,
            (unsigned long long)c.starved,
            (unsigned long long)c.drop_due_old,
            (unsigned long long)c.drop_late,
            (unsigned long long)c.drop_gen,
            (unsigned long long)c.push_full,
            (unsigned long long)c.push_ahead,
            (long long)(c.last_late_us / 1000),
            (long long)(c.max_late_us / 1000),
            g_movie_clock_audio ? "audio" : "mono",
            (unsigned long long)g_movie_clock.stale_fallbacks,
            (unsigned long long)g_movie_gate.fallbacks,
            ur::present::cutscene_fallback_name(g_movie_gate.latched),
            c.closes(g_movie_ring.ready_occupancy()) ? 1 : 0,
            ps2_movie_direct_feed_wanted(),
            (unsigned long long)(g_worker_bytes / 1024),
            (unsigned long long)g_dec_pictures,
            (unsigned long long)g_rec_skip_supply_off,
            (unsigned long long)g_movie_shadow_drop,
            (unsigned long long)g_movie_gate.serr_events,
            (unsigned long long)g_movie_serr_drop,
            g_movie_gate.window_clean, g_movie_gate.window_seen,
            (unsigned long long)g_movie_feed_dead_events,
            /* rt70 why: motivo nomeado de (nao) servir no census.
             * serving = pres tem que crescer; gate_streak = shadow
             * alimentado provando; no_feed = stream nao chegou ao
             * worker (bug rt69); no_frames = fed mas sem picture. */
            /* rt72 why: todo nao-serve nomeado (kill/latch/
             * shadow_only/no_feed/no_frames/gate_window/
             * gate_low_clean), serving so servindo. */
            ur::present::cutscene_why_name(g_movie_gate,
                                           g_movie_anchored,
                                           g_worker_bytes),
            (unsigned long long)g_movie_frame_index,
            /* rt73: prova antecipada nomeada no census (quando
             * provou, revogou, worker pre-aquecido). rt72c=1
             * fica p/ o gate da integracao nao quebrar. */
            g_movie_prewarm.load(),
            (unsigned long long)g_movie_gate.total_seen,
            (unsigned long long)g_movie_gate.total_clean,
            (long long)g_movie_gate.proven_at_total,
            (unsigned long long)g_movie_gate.prove_events,
            (unsigned long long)g_movie_gate.revoke_events,
            /* rt74: idade do ultimo frame do produtor no census:
             * servindo tem que ficar ~ritmo de chegada (<<2 s);
             * guest_left so com frame_age_ms>2000. */
            g_movie_producer.last_frame_mono_us
                ? (long long)((movie_now_us() -
                               g_movie_producer.last_frame_mono_us) /
                              1000)
                : -1ll,
            ur::present::kCutsceneRingSlots,
            c.ahead_max,
            (unsigned long long)g_movie_clock.notes);
        if (w4 > 0) w += w4;
    }
    if (g_mm.kind && w > 0 && (size_t)w < n) {
        std::snprintf(buf + w, n - (size_t)w,
                      " mm=%s@%llu bdec=i%d/c%d/f%d/q%d rec=%c%d,%d/i%d/c%d/f%d diff=%s[%d]%d->%d",
                      g_mm.kind == 1 ? "HDR" : "PIX",
                      (unsigned long long)g_mm.idx,
                      g_mm.b_intra, g_mm.b_cbp, g_mm.b_field, g_mm.qsc,
                      g_mm.r_pic, g_mm.r_x, g_mm.r_y,
                      g_mm.r_intra, g_mm.r_cbp, g_mm.r_field,
                      g_mm.d_blk == 0 ? "y" : g_mm.d_blk == 1 ? "cb" :
                      g_mm.d_blk == 2 ? "cr" : "-",
                      g_mm.d_idx, g_mm.d_emu, g_mm.d_rec);
    }
}

extern "C" int ps2_ipu_native_enabled(void) {
    if (!g_enabled_known) {
        g_enabled_known = true;
        const char *env = getenv("URBAN_MOVIE_NATIVE");
        if (env && strcmp(env, "1") == 0) g_enabled = true;  // rt54 religa explicito
        if (env && strcmp(env, "0") == 0) g_enabled = false;
        if (file_exists("movienative.off")) g_enabled = false;
    }
    return g_enabled ? 1 : 0;
}

/* rt70: ps2_ipu.c pergunta isto antes de alimentar o worker com o
 * stream DMA. rt69 gateava so por ps2_ipu_native_enabled() (supply
 * de MB, OFF padrao desde rt54) e o ring nunca recebia frame:
 * pushed=0/streak=0/pics=0/dma fed=0 no log real, com shadow=1
 * auto=1. Supply de MB segue OFF; so o feed do decoder religa. */
extern "C" int ps2_movie_direct_feed_wanted(void) {
    return ur::present::cutscene_feed_wanted(
               ps2_ipu_native_enabled() != 0, shadow_enabled(),
               movie_shadow_on(), g_movie_feed_dead.load())
               ? 1
               : 0;
}

extern "C" int ps2_ipu_native_mode(void) {
    /* rt68 shadow: COMPARE/medicao so, SERVE proibido; sem
     * native ligado o guest segue 100% emulado (present
     * intocado). */
    if (shadow_enabled() && !ps2_ipu_native_enabled())
        return PS2_IPU_NATIVE_COMPARE;
    if (!ps2_ipu_native_enabled()) return PS2_IPU_NATIVE_OFF;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_disabled) return PS2_IPU_NATIVE_OFF;
    if (g_compared < g_serve_after) return PS2_IPU_NATIVE_COMPARE;
    if (g_bdec_index % kSpotInterval == 0) return PS2_IPU_NATIVE_COMPARE;
    return PS2_IPU_NATIVE_SERVE;
}

extern "C" const ps2_ipu_native_mb *ps2_ipu_native_peek_mb(void) {
    if (!ps2_ipu_native_enabled()) return nullptr;  /* shadow nao serve */
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_disabled) return nullptr;
    /* Drop stale records (decoder behind on a fallback MB). */
    while (!g_records.empty() &&
           ps2_ipu_native_rec_stale(g_records.front().seq,
                                    g_phantom_drops, g_bdec_index))
        g_records.pop_front();
    if (g_records.empty() ||
        ps2_ipu_native_eff_seq(g_records.front().seq, g_phantom_drops) !=
            g_bdec_index)
        return nullptr;
    return &g_records.front();
}

extern "C" void ps2_ipu_native_note_bdec(void) {
    std::lock_guard<std::mutex> lk(g_mu);
    /* Drop the record for this BDEC (used, or skipped on fallback) and
     * any stale records in front of it, so the next BDEC aligns with
     * the next record. Popping only seq==idx left a stale front
     * (seq<idx, late fallback record) blocking the queue forever:
     * log wwxf q grew to 66407 after OFF. */
    while (!g_records.empty() &&
           ps2_ipu_native_eff_seq(g_records.front().seq,
                                  g_phantom_drops) <= g_bdec_index)
        g_records.pop_front();
    g_bdec_index++;
}

extern "C" void ps2_ipu_native_note_mismatch(void) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_mismatch++;
    /* p95/filme 23/12 (log 3vng: compared=2001 served=5308
     * mismatch=1 -> OFF pelo resto do filme, cutscene engasgada):
     * um mismatch transiente (corrida de matriz/fronteira de
     * picture) nao desliga pra sempre. Volta p/ COMPARE: SERVE so
     * apos kCompareFirst compares limpos consecutivos (saida
     * emulada exata durante COMPARE, spot-checks seguem). Se o
     * desalinhamento for permanente, cada re-compare mismatcheia
     * de novo e desliga de vez apos 8 -- pior caso = comportamento
     * antigo + memcmp de 768B/MB nos re-compares. */
    g_compared = 0;
    /* HDR mismatch = +1 phantom shift (see ps2_ipu_native.h): drop the
     * shifted front record and offset the effective seq. The BDEC that
     * mismatched already ran emulated-exact; COMPARE re-verifies the
     * realigned stream pixel by pixel before SERVE resumes. Log mkhy:
     * requiring the full 2000 compares to re-earn SERVE *and* the
     * budget let proven resyncs accumulate into OFF (phantom recurs
     * every ~500 compares late in the movie); a resync proven by
     * PS2_IPU_NATIVE_RESYNC_PROVE clean compares refunds its budget
     * unit and re-earns SERVE there. Unproven (permanent desync, or
     * the next phantom inside the proof window) keeps accumulating. */
    int resynced = 0;
    if (g_mm.kind == 1 && !g_disabled && g_resyncs < kMaxResyncs &&
        !g_records.empty() &&
        ps2_ipu_native_eff_seq(g_records.front().seq, g_phantom_drops) ==
            g_bdec_index) {
        g_records.pop_front();
        g_phantom_drops++;
        g_resyncs++;
        resynced = 1;
    }
    g_serve_after = ps2_ipu_native_serve_after(g_mm.kind, resynced);
    g_pending_refund = resynced != 0;
    if (g_mismatch >= PS2_IPU_NATIVE_MISMATCH_BUDGET && !g_disabled) {
        g_disabled = true;
        /* Free the queue and stop the worker feed (wwxf: q=66407,
         * serr 27->52 after OFF). Reset re-enables from scratch. */
        g_records.clear();
        g_input.clear();
    }
}

extern "C" void ps2_ipu_native_note_mismatch_detail(
    int kind, int bdec_intra, int bdec_cbp, int bdec_field, int qsc,
    int rec_pic_type, int rec_x, int rec_y, int rec_intra, int rec_cbp,
    int rec_field, int diff_blk, int diff_idx, int diff_emu, int diff_rec) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_mm.kind = kind;
    g_mm.idx = g_bdec_index;
    g_mm.b_intra = bdec_intra; g_mm.b_cbp = bdec_cbp;
    g_mm.b_field = bdec_field; g_mm.qsc = qsc;
    g_mm.r_pic = rec_pic_type; g_mm.r_x = rec_x; g_mm.r_y = rec_y;
    g_mm.r_intra = rec_intra; g_mm.r_cbp = rec_cbp; g_mm.r_field = rec_field;
    g_mm.d_blk = diff_blk; g_mm.d_idx = diff_idx;
    g_mm.d_emu = diff_emu; g_mm.d_rec = diff_rec;
}

/* Called by ps2_ipu.c after a successful COMPARE (memcmp equal). */
extern "C" void ps2_ipu_native_note_compare_ok(void) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_compared++;
    /* Proven resync (mkhy): the proof compares passed, so this
     * phantom was realignment, not divergence -- refund its budget
     * unit. Only the latest resync is refundable; one that was
     * interrupted by another mismatch inside the proof window stays
     * charged, so a phantom storm still disables. */
    if (ps2_ipu_native_refund_due(g_pending_refund ? 1 : 0, g_compared)) {
        g_pending_refund = false;
        if (g_mismatch > 0) g_mismatch--;
        g_refunds++;
    }
    /* A full 2000 clean compares (initial entry, or recovery from a
     * pixel mismatch) re-earns the whole budget as before. */
    if (g_compared == kCompareFirst) g_mismatch = 0;
}

/* Called by ps2_ipu.c when a BDEC is served natively (IDCT skipped). */
extern "C" void ps2_ipu_native_note_pix_tol(int max_abs_diff,
                                            int n_diff) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_pix_tol++;
    if ((uint64_t)max_abs_diff > g_pix_tol_max)
        g_pix_tol_max = (uint64_t)max_abs_diff;
    g_pix_tol_ndiff += (uint64_t)(n_diff > 0 ? n_diff : 0);
    /* Nao toca g_compared/g_mismatch: nativo nao morre por +-1,
     * mas tambem nao ganha credito de compare limpo. */
}

extern "C" void ps2_ipu_native_note_served(void) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_served++;
    g_cum_served++;
}

/* Called by ps2_ipu.c when a BDEC falls back to emulated (no record). */
extern "C" void ps2_ipu_native_note_fallback(void) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_fallback++;
    g_cum_fallback++;
}

/* rt11 fatia0: relogio nomeado das estatisticas de filme
 * (clock=steady no census). steady_clock e monotonico nas duas
 * plataformas; o custo e 2 chamadas por comando IPU commitado --
 * fora de filme nao ha comando IPU, custo zero. */
extern "C" uint64_t ps2_ipu_stats_now_us(void) {
    return (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

extern "C" uint64_t ps2_ipu_native_pictures(void) {
    std::lock_guard<std::mutex> lk(g_mu);
    /* rt12c: cumulativo monotonico, NUNCA g_dec_pictures: o
     * reset zera g_dec_pictures e o delta do census
     * (cur-base, u64) underflowava p/ drop astronomico. */
    return g_cum_pics;
}

/* --- rt69 frente C: API do present (ps2_switch_present.cpp) --- */
/* 1 = frame do ring p/ apresentar agora (planos validos ate o
 * present_done); 0 = nao servindo/starved (guest apresenta). */
extern "C" int ps2_movie_direct_poll(const uint8_t **y, const uint8_t **u,
                                     const uint8_t **v, uint32_t *w,
                                     uint32_t *h, int *is_new) {
    movie_flags_init();
    /* rt73 feed mais cedo: pre-aquece o worker decoder neste
     * poll (present, antes do filme) em vez de spawnar thread +
     * decoder no 1o feed DMA. Fora de g_movie_mu (ordem de
     * travas: stop_worker segura g_worker_mu no join e o worker
     * pega g_movie_mu ao entregar frame). Kill-switch entra em
     * shadow_on; worker pre-aquecido fica na fila, sem CPU, e
     * o supply de MB segue OFF (g_enabled nao muda). */
    {
        bool anchored;
        {
            std::lock_guard<std::mutex> lk(g_movie_mu);
            anchored = g_movie_anchored;
        }
        if (ur::present::cutscene_prewarm_wanted(movie_shadow_on(),
                                                 anchored)) {
            ensure_worker();
            g_movie_prewarm.store(1);
        }
    }
    std::lock_guard<std::mutex> lk(g_movie_mu);
    if (!g_movie_gate.serve_on() || !g_movie_anchored) return 0;
    const uint64_t mono = movie_now_us();
    /* rt74: guest saiu do filme/skip = 2 s sem frame decodificado
     * novo (chegada do produtor, limpo ou serr), nao sem push:
     * last_push nascia 0 e shadow nunca empurra, entao o 1o poll
     * pos-prova latchava guest_left antes do proximo limpo
     * chegar (log rt73 1qd2: prove_at=10 win=24/30 pics=91
     * pushed=0 pres=0). Occupancy fora da conta: o slot de
     * repeat ocupado mascarava o fim do filme p/ sempre.
     * Fallback guest nomeado; proximo filme rearma via reset. */
    if (g_movie_producer.guest_left(g_movie_gate, g_movie_anchored,
                                    mono)) {
        g_movie_gate.latch(ur::present::CutsceneFallback::GuestLeftMovie);
        return 0;
    }
    bool from_audio = false;
    const int64_t media = g_movie_clock.media_us(mono, &from_audio);
    g_movie_clock_audio = from_audio;
    int slot = -1;
    auto pol = g_movie_ring.poll(media, g_movie_present_seq, &slot);
    if (pol == ur::present::CutscenePoll::Starved || slot < 0) return 0;
    const auto &s = g_movie_ring.slots[slot];
    const auto &planes = g_movie_planes[slot];
    const size_t ysz = size_t(s.w) * s.h;
    const size_t csz = size_t((s.w + 1) / 2) * ((s.h + 1) / 2);
    if (planes.size() < ysz + 2 * csz) {
        /* rt75: plano curto no slot nao pode virar why=serving
         * com pres congelado (poll ja contou PresentNew e sem
         * present_done o fence nunca anda): latch nomeado,
         * guest volta (L2) e o census diz bad_dims. Com a
         * validacao pre-hash isto e so cinto de seguranca. */
        g_movie_gate.latch(ur::present::CutsceneFallback::BadDims);
        return 0;
    }
    *y = planes.data();
    *u = planes.data() + ysz;
    *v = planes.data() + ysz + csz;
    *w = s.w;
    *h = s.h;
    *is_new = pol == ur::present::CutscenePoll::PresentNew ? 1 : 0;
    return 1;
}
extern "C" void ps2_movie_direct_present_done(int ok) {
    std::lock_guard<std::mutex> lk(g_movie_mu);
    /* Planos CPU ja copiados p/ staging no present: slot libera p/
     * reuso (staging GPU protegido pelo fence do filme no present). */
    g_movie_ring.fence_ack(g_movie_present_seq);
    ++g_movie_present_seq;
    if (ok) {
        g_movie_present_fails = 0;
    } else if (++g_movie_present_fails >= 3) {
        /* 3 falhas seguidas de present = fallback latched nomeado;
         * guest segue apresentando (L2), sem travar. */
        g_movie_gate.latch(ur::present::CutsceneFallback::FenceTimeout);
    }
}
/* Relogio de audio mestre: produtor = saida de audio (amostras
 * efetivamente tocadas). Hoje o audio e stub sem produtor, entao o
 * census diz clock=mono ate a saida real chamar isto. */
extern "C" void ps2_movie_direct_note_audio_samples(uint64_t played,
                                                    uint32_t rate_hz) {
    std::lock_guard<std::mutex> lk(g_movie_mu);
    g_movie_clock.note_samples(played, rate_hz, movie_now_us());
}
