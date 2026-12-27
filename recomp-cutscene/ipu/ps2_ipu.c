/* IPU (MPEG decoder) emulation: commands BCLR/IDEC/BDEC/VDEC/FDEC/SETIQ/SETVQ/CSC/PACK/SETTH, the registers at
 * 0x10002000-0x1000203C and the FIFOs, fed by the toIPU DMA and drained by fromIPU (ps2_memory.cpp).
 * From the Ace Combat 5 static recompilation (https://github.com/sal063/Ace-Combat-5-Static-recompilation,
 * runtime/src/ps2_ipu.c and ps2_ipu_dct.inc), Copyright its authors, Apache License 2.0 (compatible with this project's GPL-3.0; the license text is in
 * docs/licenses/AC5-Recomp-APACHE-2.0.txt). Changes: the two includes replaced by ps2_ipu_compat.h. */
#include "ps2_ipu_compat.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IPU_BCLR   0u
#define IPU_IDEC   1u
#define IPU_BDEC   2u
#define IPU_VDEC   3u
#define IPU_FDEC   4u
#define IPU_SETIQ  5u
#define IPU_SETVQ  6u
#define IPU_CSC    7u
#define IPU_PACK   8u
#define IPU_SETTH  9u

static u8  *in_buf;
static u64 ipu_in_bytes;
static int ipu_starved;
static int ipu_cmd_active;
static u32  in_cap, in_len;
static u64  in_bit;

static u8  *out_buf;
static u32  out_cap, out_len, out_pos;

static u32 ipu_ctrl;
static u32 ipu_data;
static u32 ipu_cbp;
static int ipu_scd, ipu_ecd;

static u8  iq_intra_raster[64], iq_noni_raster[64];
static u16 vq_clut[16];
static u32 ipu_th0, ipu_th1;
static s32 dc_pred[3];

static u64 stat_cmd[16], stat_mb, stat_err;
static u64 stat_starve, stat_resume;
static u64 stat_retry; /* v15 diag: silent starve+retry cycles (snap_restore
 * in ipu_command). Invisible in stalls: stat_starve only counts the
 * dry-out suspend, but every retry re-runs a command whose aborted
 * attempt may already have emitted. */

/* rt11 fatia0 (DESIGN 24/12): instrumentacao de filme ligada por
 * padrao (PS2X_IPU_STATS=0 desliga p/ A/B). Mede, so em comando IPU
 * COMMITADO (tentativa starved nao conta, igual aos outcomes do
 * nativo), os estagios seriais do EE: dec_ee = BDEC/IDEC (parse VLC
 * + dequant + IDCT ou copia do record + compare), csc = CSC
 * (YUV->RGB por MB), up_drain = ps2_dmac_ipu_drain (saida do IPU
 * p/ RAM guest, staging do upload; o upload GIF p/ VRAM em si nao
 * e cronometrado -- e hot path do gameplay -- e o census ja traz o
 * delta gif da janela). clock=steady (ps2_ipu_stats_now_us).
 * Fora de filme nao ha comando IPU: custo zero. shown = comandos
 * CSC commitados (frames convertidos p/ exibicao); pics = pictures
 * concluidas pelo worker nativo; drop_est = max(0, pics-shown) do
 * segmento (estimativa: CRI pode dropar antes do CSC; com nativo
 * desligado pics=0 e drop_est=0). mp1/mp2 amostram o bit MP1 do
 * IPU_CTRL em cada BDEC/IDEC commitado (MPEG-1 vs MPEG-2).
 * Resumo de fim de filme: o census (thread de present, 30 s)
 * detecta segmento ativo sem comando IPU ha >5 s, grava a linha
 * MOVIE-END e avanca a baseline; a linha segue no census ate o
 * proximo filme. Leituras do census cruzam threads como as de
 * stat_cmd/stat_mb acima (padrao existente). */
typedef struct { u64 n, us, max_us; } ipu_stage_stat;
static ipu_stage_stat st_dec_ee, st_csc, st_drain;
static u64 st_csc_mb, st_shown, st_mp1_cmds, st_mp2_cmds, st_resets;
static u64 st_first_us, st_last_us;
static int st_on = -1;
static int ipu_stats_on(void) {
    if (st_on < 0) {
        const char *e = getenv("PS2X_IPU_STATS");
        st_on = !(e && e[0] == '0' && !e[1]);
    }
    return st_on;
}
static void st_add(ipu_stage_stat *s, u64 us) {
    s->n++;
    s->us += us;
    if (us > s->max_us) s->max_us = us;
}
typedef struct {
    ipu_stage_stat dec, csc, drain;
    u64 csc_mb, shown, mp1, mp2, resets, pics, first_us, last_us;
} ipu_seg_stat;
static ipu_seg_stat st_base;
static char st_summary[640];
static void st_snapshot(ipu_seg_stat *s) {
    s->dec = st_dec_ee; s->csc = st_csc; s->drain = st_drain;
    s->csc_mb = st_csc_mb; s->shown = st_shown;
    s->mp1 = st_mp1_cmds; s->mp2 = st_mp2_cmds; s->resets = st_resets;
    s->pics = ps2_ipu_native_pictures();
    s->first_us = st_first_us; s->last_us = st_last_us;
}
static u64 st_avg(u64 us, u64 n) { return n ? us / n : 0; }
static u64 st_gen; /* rt12: geracao do segmento MOVIE-END */
static int st_format(char *buf, size_t n, const char *tag,
                     const ipu_seg_stat *cur, const ipu_seg_stat *base) {
    /* rt12 census honesto: shown era comandos CSC (meia-frame
     * cada, drop_est=0 falso). Frame 640x448 = 1120 MB; shown_
     * frames = csc_mb/1120, drop = pics - shown_frames. */
    /* rt12c: delta clampado (defesa: pics agora e cumulativo
     * monotonico via g_cum_pics, reset nao zera; qualquer
     * contador que volte atras vira 0, nunca underflow u64). */
    u64 shown = (cur->csc_mb >= base->csc_mb
                     ? cur->csc_mb - base->csc_mb : 0) / 1120u;
    u64 pics = cur->pics >= base->pics ? cur->pics - base->pics : 0;
    u64 mp1 = cur->mp1 - base->mp1, mp2 = cur->mp2 - base->mp2;
    return snprintf(buf, n,
        "%s gen=%llu clock=steady shown_frames=%llu csc_cmd=%llu pics=%llu drop=%llu "
        "mpeg=%s mp1cmd=%llu mp2cmd=%llu resets=%llu dur_ms=%llu "
        "dec_ee n=%llu avg_us=%llu max_us=%llu "
        "csc n=%llu mb=%llu avg_us=%llu avg_mb_us=%llu max_us=%llu "
        "up_drain n=%llu avg_us=%llu max_us=%llu",
        tag, (unsigned long long)st_gen,
        (unsigned long long)shown,
        (unsigned long long)(cur->shown - base->shown),
        (unsigned long long)pics,
        (unsigned long long)(pics > shown ? pics - shown : 0),
        mp1 && mp2 ? "mixed" : mp1 ? "1" : mp2 ? "2" : "?",
        (unsigned long long)mp1, (unsigned long long)mp2,
        (unsigned long long)(cur->resets - base->resets),
        (unsigned long long)(cur->last_us > cur->first_us && cur->first_us
                                 ? (cur->last_us - cur->first_us) / 1000 : 0),
        (unsigned long long)(cur->dec.n - base->dec.n),
        (unsigned long long)st_avg(cur->dec.us - base->dec.us,
                                   cur->dec.n - base->dec.n),
        (unsigned long long)cur->dec.max_us,
        (unsigned long long)(cur->csc.n - base->csc.n),
        (unsigned long long)(cur->csc_mb - base->csc_mb),
        (unsigned long long)st_avg(cur->csc.us - base->csc.us,
                                   cur->csc.n - base->csc.n),
        (unsigned long long)st_avg(cur->csc.us - base->csc.us,
                                   cur->csc_mb - base->csc_mb),
        (unsigned long long)cur->csc.max_us,
        (unsigned long long)(cur->drain.n - base->drain.n),
        (unsigned long long)st_avg(cur->drain.us - base->drain.us,
                                   cur->drain.n - base->drain.n),
        (unsigned long long)cur->drain.max_us);
}

/* v15 M2: tap of the CONSUMED IPU bitstream for the native MPEG-2
 * decoder. The raw DMA feed (ps2_ipu_dma_in) is NOT the logical stream:
 * the game re-feeds prefixes (BCLR discards in_len and restarts in_bit),
 * so a dump of fed bytes contains duplicated pictures and garbage seams.
 * The tap pushes exactly the bytes the emulated decoder consumed, in
 * order, once each: whole bytes fully below in_bit, at commit time (end
 * of a successful ipu_command). nf_pushed_bit only advances on commit,
 * so an aborted (starved) attempt never double-pushes; in_compact never
 * drops unpushed bytes. BCLR is a continuation: the new buffer resumes
 * at in_bit = opt & 0x7F, so nf_pushed_bit restarts there (the skipped
 * prefix bits are the re-feed of the <8 bits lost at the boundary).
 * The consumer is ps2_ipu_native_feed_bits() (ps2_ipu_native.cpp); the
 * diagnostic build writes the tap to PS2_IPU_TAP_DUMP instead. */
static u64 nf_pushed_bit;
static u64 nf_pushes;
static u64 nf_video_bits;  /* video-ES bits fed to the native decoder */
static u64 nf_skip_bits;   /* non-video bits consumed (SETIQ/SETVQ/CSC/PACK) */
static void native_tap_push(u32 code);
/* v15 M2 lookahead: DMA feed for the native worker. The tap above only
 * pushes at command commit (1 MB too late to serve); the DMA feed hands
 * the worker the bytes as they ARRIVE (ps2_ipu_dma_in), so the records
 * for MB k exist before BDEC k runs. The feed is tracked in LOGICAL bit
 * coordinates (nf_log_base = logical bit of in_buf[0]) so a BCLR re-feed
 * is recognised as already-fed bytes and skipped exactly (never fed
 * twice); non-video payloads (SETIQ/SETVQ/CSC/PACK) are skipped by the
 * skip range the current command sets in ipu_run (their lengths are
 * known from opt). Bytes that arrive BEFORE their command starts (the
 * <=8 qw DMA over-feed) cannot be classified yet and are fed as video:
 * they are <=128 B of YUV/matrix garbage at a picture boundary, which
 * the worker's start-code scanner skips (see PROGRESS.md §8.77).
 * nf_log_fed is append-only (never rewound by snap_restore: it tracks
 * DMA delivery, not consumption). */
static u64 nf_log_base;      /* logical bit of in_buf[0] */
static u64 nf_log_fed;       /* logical bit up to which the worker was fed */
static u64 nf_skip_a, nf_skip_b; /* current non-video range, logical bits */
static u64 nf_dma_fed_bits;  /* video bits fed to the worker via DMA */
static u64 nf_dma_dup_bits;  /* re-fed (BCLR) bits skipped by dedup */
static u64 nf_dma_skip_bits; /* non-video bits skipped by the skip range */
static u64 nf_dma_late;      /* commits whose video bits were not fed yet */
static u64 nf_compact_restore; /* compactions rewound by a starve retry */
static u64 nf_snap_compact_drop; /* bytes compacted since the last snap */
static void native_dma_feed_new(u32 old_len, u32 n);
/* v15 M2 lookahead: pending quant matrix from the last SETIQ (raster
 * order), applied to the worker at command commit. */
static u8 native_quant_pend[64];
static int native_quant_pend_nonintra;
static int native_quant_pend_set;
/* v14 M0/M1: FNV-1a 64 over every byte the decoder emits (out_push).
 * The census line prints it, so a before/after run of the same movie
 * segment proves the M1 fast paths decode bit-identically. */
static u64 stat_out_hash = 0xcbf29ce484222325ull;

/* v15 diag: second fingerprint fed ONLY by macroblock output (BDEC raw16
 * + IDEC rgb). CSC/PACK bytes hash into stat_out_hash but do not advance
 * stat_mb, so the milestone hash above also depends on where the guest
 * interleaves CSC commands — a timing-dependent quantity, not a pure
 * function of the decoded stream. The MB-only hash is, so it arbitrates
 * "decode differs" vs "CSC interleave differs" on the next Switch run. */
static u64 stat_mb_hash = 0xcbf29ce484222325ull;

/* v14 M1: timing-independent checkpoints. Wall-clock census lines drift
 * with run timing (the 90 s smoke decodes a different MB count each
 * run), but the hash captured the moment the Nth macroblock's emit
 * completes is a pure function of the decoded stream — the M1 fast
 * paths must reproduce these exactly. */
static const u64 milestone_mb[4] = { 5000u, 10000u, 20000u, 40000u };
static u64 milestone_hash[4];
static u64 milestone_mb_hash[4];
static int milestone_done[4];
static void milestone_note(void) {
    int i;
    for (i = 0; i < 4; i++)
        if (!milestone_done[i] && stat_mb >= milestone_mb[i]) {
            milestone_done[i] = 1;
            milestone_hash[i] = stat_out_hash;
            milestone_mb_hash[i] = stat_mb_hash;
        }
}

typedef struct {
    u64 in_bit;
    u32 in_len;
    u32 out_len, out_pos;
    u32 ipu_data, ipu_cbp, ipu_th0, ipu_th1;
    int ipu_scd, ipu_ecd;
    s32 dc_pred[3];
    u8  iq_intra[64], iq_noni[64];
    u16 vq[16];
    u64 stat_cmd[16], stat_mb, stat_err;
    /* v15 diag fix: the diagnostic fingerprints must roll back with the
     * command. Without these, a BDEC/IDEC that emits and then starves
     * (bit_peek sets ipu_starved but still returns zero-padded bits, so
     * the decode can "succeed" on short input) leaves its wrong bytes
     * hashed forever: snap_restore rewinds stat_mb/out_len but the hash
     * kept the aborted attempt's bytes, and a milestone captured in that
     * attempt stayed captured. The retry then re-hashes the correct
     * bytes, so the fingerprint diverges from a no-starve run even
     * though the guest-visible output is correct. Silent retries leave
     * no trace (stat_starve only counts the dry-out suspend), which is
     * why the hardware log shows 0 stalls and still diverges. */
    u64 stat_out_hash, stat_mb_hash;
    u64 milestone_hash[4], milestone_mb_hash[4];
    int milestone_done[4];
    /* v15 M2 tap: the pushed position must rewind with the command, or
     * a starved attempt's compaction would make the retry re-push bits
     * the previous command already pushed (duplicated tap stream). */
    u64 nf_pushed_bit;
    /* v15 M2 lookahead: the DMA-feed logical base rewinds with the
     * command for the same reason (in_compact moves it; a starve retry
     * must see the pre-compaction base). nf_log_fed is NOT snapshotted:
     * it tracks DMA delivery, which is append-only. */
    u64 nf_log_base;
} ipu_snap;

static ipu_snap cmd_snap;
static u32 ipu_pending_cmd;
static int ipu_pending;
static int ipu_in_command;
static int ipu_said_eos;
static int ipu_said_err;
static int ipu_said_bp;
static u32 ipu_need_qw;

#define IPU_BP_MAX_QW 18u

static void snap_save(ipu_snap *k) {
    k->in_bit = in_bit; k->in_len = in_len;
    k->out_len = out_len; k->out_pos = out_pos;
    k->ipu_data = ipu_data; k->ipu_cbp = ipu_cbp;
    k->ipu_th0 = ipu_th0; k->ipu_th1 = ipu_th1;
    k->ipu_scd = ipu_scd; k->ipu_ecd = ipu_ecd;
    memcpy(k->dc_pred, dc_pred, sizeof dc_pred);
    memcpy(k->iq_intra, iq_intra_raster, sizeof iq_intra_raster);
    memcpy(k->iq_noni, iq_noni_raster, sizeof iq_noni_raster);
    memcpy(k->vq, vq_clut, sizeof vq_clut);
    memcpy(k->stat_cmd, stat_cmd, sizeof stat_cmd);
    k->stat_mb = stat_mb; k->stat_err = stat_err;
    k->stat_out_hash = stat_out_hash; k->stat_mb_hash = stat_mb_hash;
    memcpy(k->milestone_hash, milestone_hash, sizeof milestone_hash);
    memcpy(k->milestone_mb_hash, milestone_mb_hash,
           sizeof milestone_mb_hash);
    memcpy(k->milestone_done, milestone_done, sizeof milestone_done);
    k->nf_pushed_bit = nf_pushed_bit;
    k->nf_log_base = nf_log_base;
    nf_snap_compact_drop = 0;
}

static void snap_restore(const ipu_snap *k) {
    in_bit = k->in_bit; in_len = k->in_len;
    out_len = k->out_len; out_pos = k->out_pos;
    ipu_data = k->ipu_data; ipu_cbp = k->ipu_cbp;
    ipu_th0 = k->ipu_th0; ipu_th1 = k->ipu_th1;
    ipu_scd = k->ipu_scd; ipu_ecd = k->ipu_ecd;
    memcpy(dc_pred, k->dc_pred, sizeof dc_pred);
    memcpy(iq_intra_raster, k->iq_intra, sizeof iq_intra_raster);
    memcpy(iq_noni_raster, k->iq_noni, sizeof iq_noni_raster);
    memcpy(vq_clut, k->vq, sizeof vq_clut);
    memcpy(stat_cmd, k->stat_cmd, sizeof stat_cmd);
    stat_mb = k->stat_mb; stat_err = k->stat_err;
    stat_out_hash = k->stat_out_hash; stat_mb_hash = k->stat_mb_hash;
    memcpy(milestone_hash, k->milestone_hash, sizeof milestone_hash);
    memcpy(milestone_mb_hash, k->milestone_mb_hash,
           sizeof milestone_mb_hash);
    memcpy(milestone_done, k->milestone_done, sizeof milestone_done);
    nf_pushed_bit = k->nf_pushed_bit;
    nf_log_base = k->nf_log_base;
    /* v15 M2 lookahead diag: a starve retry that rewinds a compaction
     * (drop>0 since snap_save) would break the base<->buffer mapping;
     * count it (must stay 0 in the movie; see §8.77). */
    if (nf_snap_compact_drop) {
        nf_compact_restore++;
        nf_snap_compact_drop = 0;
    }
    /* v15 M2 lookahead: discard the aborted attempt's quant stash (its
     * SETIQ may have read zero-padded bits); the retry re-stashes. */
    native_quant_pend_set = 0;
}

static void in_reserve(u32 n) {
    u32 cap;
    u8 *p;
    if (in_buf && in_len + n <= in_cap) return;
    cap = in_cap ? in_cap : 1u << 16;
    while (cap < in_len + n) cap *= 2u;
    p = (u8 *)realloc(in_buf, cap);
    if (!p) return;
    in_buf = p;
    in_cap = cap;
}

static void in_compact(void) {
    u32 qw = (u32)(in_bit >> 7);
    u32 drop;
    if (ipu_starved) return;
    if (qw < 8u) return;
    drop = qw * 16u;
    if (drop > in_len) drop = in_len;
    /* v15 M2 tap: never drop bytes the native tap has not pushed yet
     * (whole bytes fully below nf_pushed_bit); the tap pushes at commit
     * time, so a starved attempt's bytes must survive for the retry. */
    {   u32 pushed_bytes = (u32)(nf_pushed_bit >> 3) & ~15u;
        if (drop > pushed_bytes) drop = pushed_bytes;
    }
    if (!drop) return;
    if (in_len - drop > 65536u && qw < 256u) return;
    if (in_buf && in_len > drop)
        memmove(in_buf, in_buf + drop, in_len - drop);
    in_len -= drop;
    in_bit -= (u64)drop * 8u;
    nf_pushed_bit -= (u64)drop * 8u;
    nf_log_base += (u64)drop * 8u; /* v15 M2 lookahead: in_buf[0] moved */
    nf_snap_compact_drop += drop;
}

static u32 bit_avail(void) {
    u64 total = (u64)in_len * 8u;
    return in_bit >= total ? 0u : (u32)(total - in_bit);
}

static u32 bit_peek(u32 n) {
    u32 byte = (u32)(in_bit >> 3);
    u32 sh = (u32)(in_bit & 7u);
    u64 v;
    int i;
    if (!n) return 0;
    v = 0;
    for (i = 0; i < 5; i++)
        v = (v << 8) | (u64)(byte + (u32)i < in_len ? in_buf[byte + (u32)i] : 0u);
    if (ipu_cmd_active && bit_avail() < n) ipu_starved = 1;
    return (u32)((v >> (40u - sh - n)) & ((1ull << n) - 1ull));
}

static void bit_skip(u32 n) { in_bit += n; }
static u32  bit_get(u32 n) { u32 v = bit_peek(n); bit_skip(n); return v; }

static int at_start_code(void) {
    return bit_avail() >= 24u && bit_peek(23) == 0u;
}

static void align_to_start_code(void) {
    u64 save = in_bit;
    u32 i;
    in_bit = (in_bit + 7u) & ~7ull;
    for (i = 0; i < 64u; i++) {
        if (bit_avail() >= 24u && bit_peek(24) == 1u) return;
        in_bit += 8;
    }
    in_bit = save;
}

static void out_reset(void) { out_len = out_pos = 0; }

/* FNV-1a 64 over a byte run, in 8-byte words + tail bytes. Every out_push
 * call is a multiple of 8 bytes, so the word grouping is independent of
 * call boundaries: the value is a pure function of the concatenated
 * bytes. (v14 M0/M1 fingerprint; v15 diag reuses it for stat_mb_hash.) */
/* rt12: FNV opt-in (PS2_IPU_FNV=1): hash por byte em todo
 * out_push custava EE no filme; milestones so valem com FNV on. */
static int fnv_on(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("PS2_IPU_FNV");
        on = (e && e[0] == '1' && !e[1]) ? 1 : 0;
    }
    return on;
}
static void fnv1a_update(u64 *h, const void *p, u32 n) {
    const u8 *b = (const u8 *)p;
    if (!fnv_on()) return;
    u32 left = n;
    while (left >= 8u) {
        u64 w;
        memcpy(&w, b, 8);
        *h ^= w;
        *h *= 0x100000001b3ull;
        b += 8; left -= 8u;
    }
    while (left--) { *h ^= *b++; *h *= 0x100000001b3ull; }
}

static void out_push(const void *p, u32 n) {
    if (n > UINT32_MAX - out_len) ps2_fatal("IPU output size overflow");
    if (out_len + n > out_cap) {
        if (!out_cap) out_cap = 1u << 20;
        while (out_cap < out_len + n) {
            if (out_cap > UINT32_MAX / 2u) { out_cap = out_len + n; break; }
            out_cap *= 2u;
        }
        u8 *grown = (u8 *)realloc(out_buf, out_cap);
        if (!grown) ps2_fatal("IPU output allocation failed");
        out_buf = grown;
    }
    memcpy(out_buf + out_len, p, n);
    out_len += n;
    fnv1a_update(&stat_out_hash, p, n);
}

typedef struct { const char *bits; s16 a; } vlc_str;
typedef struct { u32 code; u8 len; s16 a; } vlc_ent;
typedef struct { vlc_ent *e; unsigned n; u8 maxlen; } vlc_tab;

static vlc_ent *vlc_build(const vlc_str *s, unsigned n) {
    vlc_ent *e = (vlc_ent *)malloc(sizeof(vlc_ent) * n);
    if (!e) ps2_fatal("IPU VLC allocation failed");
    unsigned i;
    for (i = 0; i < n; i++) {
        const char *p = s[i].bits;
        u32 v = 0, len = 0;
        for (; *p; p++) { v = (v << 1) | (u32)(*p - '0'); len++; }
        e[i].code = v;
        e[i].len = (u8)len;
        e[i].a = s[i].a;
    }
    return e;
}

static int vlc_get(const vlc_tab *t, s32 *out) {
    u32 win = bit_peek(t->maxlen);
    unsigned i;
    for (i = 0; i < t->n; i++)
        if ((win >> (t->maxlen - t->e[i].len)) == t->e[i].code) {
            bit_skip(t->e[i].len);
            *out = t->e[i].a;
            return 1;
        }
    return 0;
}

static const vlc_str s_mbai[] = {
    { "1",1 },{ "011",2 },{ "010",3 },{ "0011",4 },{ "0010",5 },
    { "00011",6 },{ "00010",7 },{ "0000111",8 },{ "0000110",9 },
    { "00001011",10 },{ "00001010",11 },{ "00001001",12 },{ "00001000",13 },
    { "00000111",14 },{ "00000110",15 },
    { "0000010111",16 },{ "0000010110",17 },{ "0000010101",18 },
    { "0000010100",19 },{ "0000010011",20 },{ "0000010010",21 },
    { "00000100011",22 },{ "00000100010",23 },{ "00000100001",24 },
    { "00000100000",25 },{ "00000011111",26 },{ "00000011110",27 },
    { "00000011101",28 },{ "00000011100",29 },{ "00000011011",30 },
    { "00000011010",31 },{ "00000011001",32 },{ "00000011000",33 },
    { "00000001111",34 },{ "00000001000",35 },
};

static const vlc_str s_mbt_i[] = { { "1",0x01 },{ "01",0x11 } };
static const vlc_str s_mbt_p[] = {
    { "1",0x0a },{ "01",0x02 },{ "001",0x08 },{ "00011",0x01 },
    { "00010",0x1a },{ "00001",0x12 },{ "000001",0x11 },
};
static const vlc_str s_mbt_b[] = {
    { "10",0x0c },{ "11",0x0e },{ "010",0x04 },{ "011",0x06 },
    { "0010",0x08 },{ "0011",0x0a },{ "00011",0x01 },{ "00010",0x1e },
    { "000011",0x1a },{ "000010",0x16 },{ "000001",0x11 },
};
static const vlc_str s_mbt_d[] = { { "1",0x01 } };

static const vlc_str s_motion[] = {
    { "1",0 },
    { "010",1 },{ "011",-1 },{ "0010",2 },{ "0011",-2 },
    { "00010",3 },{ "00011",-3 },{ "0000110",4 },{ "0000111",-4 },
    { "00001010",5 },{ "00001011",-5 },{ "00001000",6 },{ "00001001",-6 },
    { "00000110",7 },{ "00000111",-7 },
    { "0000010110",8 },{ "0000010111",-8 },{ "0000010100",9 },
    { "0000010101",-9 },{ "0000010010",10 },{ "0000010011",-10 },
    { "00000100010",11 },{ "00000100011",-11 },{ "00000100000",12 },
    { "00000100001",-12 },{ "00000011110",13 },{ "00000011111",-13 },
    { "00000011100",14 },{ "00000011101",-14 },{ "00000011010",15 },
    { "00000011011",-15 },{ "00000011000",16 },{ "00000011001",-16 },
};

static const vlc_str s_dmv[] = { { "0",0 },{ "10",1 },{ "11",-1 } };

static const vlc_str s_dc_lum[] = {
    { "100",0 },{ "00",1 },{ "01",2 },{ "101",3 },{ "110",4 },{ "1110",5 },
    { "11110",6 },{ "111110",7 },{ "1111110",8 },{ "11111110",9 },
    { "111111110",10 },{ "111111111",11 },
};
static const vlc_str s_dc_chr[] = {
    { "00",0 },{ "01",1 },{ "10",2 },{ "110",3 },{ "1110",4 },{ "11110",5 },
    { "111110",6 },{ "1111110",7 },{ "11111110",8 },{ "111111110",9 },
    { "1111111110",10 },{ "1111111111",11 },
};

static const vlc_str s_cbp[] = {
    { "111",60 },{ "1101",4 },{ "1100",8 },{ "1011",16 },{ "1010",32 },
    { "10011",12 },{ "10010",48 },{ "10001",20 },{ "10000",40 },
    { "01111",28 },{ "01110",44 },{ "01101",52 },{ "01100",56 },
    { "01011",1 },{ "01010",61 },{ "01001",2 },{ "01000",62 },
    { "001111",24 },{ "001110",36 },{ "001101",3 },{ "001100",63 },
    { "0010111",5 },{ "0010110",9 },{ "0010101",17 },{ "0010100",33 },
    { "0010011",6 },{ "0010010",10 },{ "0010001",18 },{ "0010000",34 },
    { "00011111",7 },{ "00011110",11 },{ "00011101",19 },{ "00011100",35 },
    { "00011011",13 },{ "00011010",49 },{ "00011001",21 },{ "00011000",41 },
    { "00010111",14 },{ "00010110",50 },{ "00010101",22 },{ "00010100",42 },
    { "00010011",15 },{ "00010010",51 },{ "00010001",23 },{ "00010000",43 },
    { "00001111",25 },{ "00001110",37 },{ "00001101",26 },{ "00001100",38 },
    { "00001011",29 },{ "00001010",45 },{ "00001001",53 },{ "00001000",57 },
    { "00000111",30 },{ "00000110",46 },{ "00000101",54 },{ "00000100",58 },
    { "000000111",31 },{ "000000110",47 },{ "000000101",55 },{ "000000100",59 },
    { "000000011",27 },{ "000000010",39 },{ "000000001",0 },
};

typedef struct { s16 run, level; u32 c14; u8 n14; u32 c15; u8 n15; } dct_row;
#include "ps2_ipu_dct.inc"
#define DCT_ESCAPE 111
#define DCT_EOB    112

static vlc_tab t_mbai, t_mbt_i, t_mbt_p, t_mbt_b, t_mbt_d, t_motion, t_dmv;
static vlc_tab t_dc_lum, t_dc_chr, t_cbp;

static s16 dct_lut14[1 << 16], dct_lut15[1 << 16];
static u8  dct_len14[1 << 16], dct_len15[1 << 16];
static int tables_ready;

static void tables_init(void) {
    unsigned i, j;
    if (tables_ready) return;
    t_mbai.e = vlc_build(s_mbai, t_mbai.n = sizeof s_mbai / sizeof *s_mbai);
    t_mbt_i.e = vlc_build(s_mbt_i, t_mbt_i.n = sizeof s_mbt_i / sizeof *s_mbt_i);
    t_mbt_p.e = vlc_build(s_mbt_p, t_mbt_p.n = sizeof s_mbt_p / sizeof *s_mbt_p);
    t_mbt_b.e = vlc_build(s_mbt_b, t_mbt_b.n = sizeof s_mbt_b / sizeof *s_mbt_b);
    t_mbt_d.e = vlc_build(s_mbt_d, t_mbt_d.n = sizeof s_mbt_d / sizeof *s_mbt_d);
    t_motion.e = vlc_build(s_motion, t_motion.n = sizeof s_motion / sizeof *s_motion);
    t_dmv.e = vlc_build(s_dmv, t_dmv.n = sizeof s_dmv / sizeof *s_dmv);
    t_dc_lum.e = vlc_build(s_dc_lum, t_dc_lum.n = sizeof s_dc_lum / sizeof *s_dc_lum);
    t_dc_chr.e = vlc_build(s_dc_chr, t_dc_chr.n = sizeof s_dc_chr / sizeof *s_dc_chr);
    t_cbp.e = vlc_build(s_cbp, t_cbp.n = sizeof s_cbp / sizeof *s_cbp);
    {   vlc_tab *all[10] = { &t_mbai, &t_mbt_i, &t_mbt_p, &t_mbt_b, &t_mbt_d,
                             &t_motion, &t_dmv, &t_dc_lum, &t_dc_chr, &t_cbp };
        for (i = 0; i < 10; i++) {
            u8 m = 0;
            for (j = 0; j < all[i]->n; j++)
                if (all[i]->e[j].len > m) m = all[i]->e[j].len;
            all[i]->maxlen = m;
        }
    }

    for (i = 0; i < (1u << 16); i++) { dct_lut14[i] = -1; dct_lut15[i] = -1; }
    for (i = 0; i < 113; i++) {
        u32 n = dct_rows[i].n14, c = dct_rows[i].c14;
        u32 base = c << (16 - n), span = 1u << (16 - n);
        for (j = 0; j < span; j++) { dct_lut14[base + j] = (s16)i; dct_len14[base + j] = (u8)n; }
        n = dct_rows[i].n15; c = dct_rows[i].c15;
        base = c << (16 - n); span = 1u << (16 - n);
        for (j = 0; j < span; j++) { dct_lut15[base + j] = (s16)i; dct_len15[base + j] = (u8)n; }
    }
    tables_ready = 1;
}

static const u8 scan_zigzag[64] = {
     0, 1, 8,16, 9, 2, 3,10, 17,24,32,25,18,11, 4, 5,
    12,19,26,33,40,48,41,34, 27,20,13, 6, 7,14,21,28,
    35,42,49,56,57,50,43,36, 29,22,15,23,30,37,44,51,
    58,59,52,45,38,31,39,46, 53,60,61,54,47,55,62,63
};
static const u8 scan_alt[64] = {
     0, 8,16,24, 1, 9, 2,10, 17,25,32,40,48,56,57,49,
    41,33,26,18, 3,11, 4,12, 19,27,34,42,50,58,35,43,
    51,59,20,28, 5,13, 6,14, 21,29,36,44,52,60,37,45,
    53,61,22,30, 7,15,23,31, 38,46,54,62,39,47,55,63
};
static const u8 qscale_nonlin[32] = {
     0, 1, 2, 3, 4, 5, 6, 7, 8,10,12,14,16,18,20,22,
    24,28,32,36,40,44,48,52,56,64,72,80,88,96,104,112
};

static double idct_c[8][8];

static void idct_init(void) {
    int u, x;
    for (u = 0; u < 8; u++)
        for (x = 0; x < 8; x++)
            idct_c[u][x] = (u ? 1.0 : 0.70710678118654752440)
                         * cos((2.0 * x + 1.0) * u * 3.14159265358979323846 / 16.0);
}

/* v14 M1 — ipu_fast (own implementation, written from scratch).
 * Technique following the approach described for the GT4 Switch Native
 * Port project's ipu_fast (MIT): skip zero DCT coefficients in the IDCT
 * and hoist the per-chroma-sample terms out of the CSC inner loop. No
 * code was copied from that project (see PROGRESS §8.72); the paths
 * below are bit-identical to the dense originals by construction —
 * same terms, same addition order (IDCT), same integer ops (CSC) —
 * and the M0 milestone hashes prove it. The aarch64 NEON path the GT4
 * notes describe was deliberately NOT added here: it cannot be executed
 * or verified on this x86 VM, and an unverified vector path risks the
 * bit-identical guarantee; the scalar sparse path below already
 * captures most of the gain (typical blocks carry ~5–15 nonzero
 * coefficients out of 64, and whole zero rows are common). A NEON
 * variant (vectorize across x, never across the sum, to keep the
 * per-lane addition order) can be layered on later behind the same
 * milestone hashes, validated on the Switch. */
static void idct_8x8(const s16 *in, s16 *out, int lo, int hi) {
    double tmp[64];
    int row_nz[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    int y, x, u, v;
    for (y = 0; y < 8; y++) {
        /* Nonzero coefficients of this row, in increasing u order: the
         * row sum then adds exactly the same terms in the same order as
         * the dense loop (which skipped zeros inline), so the result is
         * bit-identical. */
        int nz[8], nnz = 0, k;
        for (u = 0; u < 8; u++) if (in[y * 8 + u]) nz[nnz++] = u;
        for (x = 0; x < 8; x++) {
            double s = 0.0;
            for (k = 0; k < nnz; k++) {
                u = nz[k];
                s += idct_c[u][x] * in[y * 8 + u];
            }
            tmp[y * 8 + x] = s * 0.5;
            if (tmp[y * 8 + x] != 0.0) row_nz[y] = 1;
        }
    }
    for (x = 0; x < 8; x++)
        for (y = 0; y < 8; y++) {
            double s = 0.0;
            int r;
            /* Skip all-zero tmp rows: adding +0.0/-0.0 terms cannot
             * change a double sum except for a -0.0/+0.0 flip, and both
             * convert to int 0 below. Addition order is unchanged. */
            for (v = 0; v < 8; v++) if (row_nz[v]) s += idct_c[v][y] * tmp[v * 8 + x];
            s *= 0.5;
            r = (int)(s < 0 ? s - 0.5 : s + 0.5);
            if (r < lo) r = lo;
            if (r > hi) r = hi;
            out[y * 8 + x] = (s16)r;
        }
}

#define IPU_CTRL_RW  0x07FF0000u

#define CTRL_IDP(c)  (((c) >> 16) & 3u)
#define CTRL_AS(c)   (((c) >> 20) & 1u)
#define CTRL_IVF(c)  (((c) >> 21) & 1u)
#define CTRL_QST(c)  (((c) >> 22) & 1u)
#define CTRL_MP1(c)  (((c) >> 23) & 1u)
#define CTRL_PCT(c)  (((c) >> 24) & 7u)

static void dc_pred_reset(void) {
    s32 v = (s32)(128u << CTRL_IDP(ipu_ctrl));
    dc_pred[0] = dc_pred[1] = dc_pred[2] = v;
}

static u32 quant_scale(u32 qsc) {
    if (qsc > 31u) qsc = 31u;
    return CTRL_QST(ipu_ctrl) ? qscale_nonlin[qsc] : qsc * 2u;
}

/* v15 M2: VLC + dequant only (no IDCT). The coefficient bits are consumed
 * exactly as decode_block does; the caller runs the IDCT (emulated) or
 * substitutes the native record's precomputed output (SERVE mode). */
static int decode_block_coef(s16 *coef, int cc, int intra, u32 qsc) {
    const u8 *scan = CTRL_AS(ipu_ctrl) ? scan_alt : scan_zigzag;
    const u8 *w = intra ? iq_intra_raster : iq_noni_raster;
    u32 qs = quant_scale(qsc);
    int n = 0, sum = 0, i;
    int use15 = intra && CTRL_IVF(ipu_ctrl);
    const s16 *lut = use15 ? dct_lut15 : dct_lut14;
    const u8  *llen = use15 ? dct_len15 : dct_len14;

    memset(coef, 0, sizeof(s16) * 64);

    if (intra) {
        s32 size = 0, diff = 0;
        if (!vlc_get(cc ? &t_dc_chr : &t_dc_lum, &size)) return 0;
        if (size) {
            u32 v = bit_get((u32)size);
            diff = (v & (1u << (size - 1))) ? (s32)v
                                            : (s32)v - (1 << size) + 1;
        }
        dc_pred[cc] += diff;
        coef[0] = (s16)(dc_pred[cc] * (8 >> CTRL_IDP(ipu_ctrl)));
        sum += coef[0];
        n = 1;
    } else {
        if (bit_peek(1) == 1u) {
            s32 level;
            bit_skip(1);
            level = bit_get(1) ? -1 : 1;
            {
                int p = scan[0];
                int f = ((2 * level + (level < 0 ? -1 : 1)) * w[p] * (int)qs) / 32;
                if (f > 2047) f = 2047;
                if (f < -2048) f = -2048;
                coef[p] = (s16)f;
                sum += f;
            }
            n = 1;
        }
    }

    for (;;) {
        u32 win = bit_peek(16);
        int row = lut[win];
        s32 run, level;
        int p, f;
        if (row < 0) { ipu_ecd = 1; stat_err++; return 0; }
        if (row == DCT_EOB) { bit_skip(llen[win]); break; }
        if (row == DCT_ESCAPE) {
            bit_skip(llen[win]);
            run = (s32)bit_get(6);
            if (CTRL_MP1(ipu_ctrl)) {
                s32 v = (s32)bit_get(8);
                if (v == 0) level = (s32)bit_get(8);
                else if (v == 128) level = (s32)bit_get(8) - 256;
                else level = v >= 128 ? v - 256 : v;
            } else {
                u32 v = bit_get(12);
                level = (v & 0x800u) ? (s32)v - 4096 : (s32)v;
            }
        } else {
            bit_skip(llen[win]);
            run = dct_rows[row].run;
            level = dct_rows[row].level;
            if (bit_get(1)) level = -level;
        }
        n += (int)run;
        if (n > 63) { ipu_ecd = 1; stat_err++; return 0; }
        p = scan[n];
        if (intra)
            f = (level * w[p] * (int)qs * 2) / 32;
        else
            f = ((2 * level + (level < 0 ? -1 : 1)) * w[p] * (int)qs) / 32;
        if (f > 2047) f = 2047;
        if (f < -2048) f = -2048;
        coef[p] = (s16)f;
        sum += f;
        n++;
    }

    if (!CTRL_MP1(ipu_ctrl) && !(sum & 1)) coef[63] ^= 1;

    return 1;
}

static int decode_block(s16 *out, int cc, int intra, u32 qsc) {
    s16 coef[64];
    if (!decode_block_coef(coef, cc, intra, qsc)) return 0;
    idct_8x8(coef, out, intra ? 0 : -256, intra ? 255 : 255);
    return 1;
}

static void put_luma(s16 *y, const s16 *blk, int b, int field) {
    int r, c;
    for (r = 0; r < 8; r++)
        for (c = 0; c < 8; c++) {
            int x = (b & 1) * 8 + c;
            int line = field ? (r * 2 + (b >> 1)) : ((b >> 1) * 8 + r);
            y[line * 16 + x] = blk[r * 8 + c];
        }
}

/* v15 M2: native BDEC supply for the MB being decoded (set by cmd_bdec
 * before calling decode_macroblock; NULL = emulated). IDEC never sets it. */
static const ps2_ipu_native_mb *native_mb;
static int native_mode;
/* v15 M2: this BDEC fell back to emulated (no record yet). Counted once
 * at commit, not per retry attempt. */
static int native_fb_this;
/* Native outcome of the current BDEC attempt, applied ONLY at commit
 * (ipu_command). A starved attempt re-runs the whole command after
 * snap_restore; counting compare/served/mismatch inside the attempt
 * double-counted outcomes (~80-91/run in the gate logs: compared+
 * served+fallback exceeded the mismatch BDEC index) and a zero-padded
 * starved decode could register a spurious mismatch on every retry,
 * burning the 8-mismatch budget on a single BDEC (log 4pr0). Reset at
 * every cmd_bdec attempt; the committing attempt's outcome wins. */
enum { NAT_PEND_NONE = 0, NAT_PEND_OK, NAT_PEND_SERVED, NAT_PEND_MISMATCH,
       NAT_PEND_PIX_TOL };  /* rt11 */
static int native_pend;
static int native_pend_pix_max, native_pend_pix_ndiff; /* rt11 */
static int native_pend_kind; /* 1=HDR 2=pixel */
static int native_pend_b_intra, native_pend_b_cbp, native_pend_b_field;
static int native_pend_qsc;
static int native_pend_r_pic, native_pend_r_x, native_pend_r_y;
static int native_pend_r_intra, native_pend_r_cbp, native_pend_r_field;
static int native_pend_d_blk, native_pend_d_idx;
static int native_pend_d_emu, native_pend_d_rec;
static void native_pend_mismatch(int kind, int intra, u32 cbp, int field,
                                 u32 qsc) {
    native_pend = NAT_PEND_MISMATCH;
    native_pend_kind = kind;
    native_pend_b_intra = intra;
    native_pend_b_cbp = (int)cbp;
    native_pend_b_field = field;
    native_pend_qsc = (int)qsc;
    native_pend_r_pic = native_mb ? native_mb->pic_type : '?';
    native_pend_r_x = native_mb ? native_mb->mb_x : -1;
    native_pend_r_y = native_mb ? native_mb->mb_y : -1;
    native_pend_r_intra = native_mb ? native_mb->intra : 0;
    native_pend_r_cbp = native_mb ? native_mb->cbp : 0;
    native_pend_r_field = native_mb ? native_mb->field_dct : 0;
    native_pend_d_blk = -1;
    native_pend_d_idx = -1;
    native_pend_d_emu = native_pend_d_rec = 0;
}

static int decode_macroblock(s16 *y, s16 *cb, s16 *cr, int intra, u32 cbp,
                             u32 qsc, int field) {
    s16 blk[64];
    int b;
    memset(y, 0, 256 * sizeof(s16));
    memset(cb, 0, 64 * sizeof(s16));
    memset(cr, 0, 64 * sizeof(s16));
    if (native_mb && native_mode == PS2_IPU_NATIVE_SERVE) {
        /* SERVE: parse-only (VLC+dequant consumes the bits exactly, and
         * keeps dc_pred in sync), skip the IDCT, copy the record's
         * precomputed output. */
        for (b = 0; b < 6; b++) {
            int coded = (cbp >> (5 - b)) & 1u;
            if (!coded) continue;
            if (!decode_block_coef(blk, b < 4 ? 0 : (b == 4 ? 1 : 2), intra, qsc))
                return 0;
        }
        memcpy(y, native_mb->y, sizeof native_mb->y);
        memcpy(cb, native_mb->cb, sizeof native_mb->cb);
        memcpy(cr, native_mb->cr, sizeof native_mb->cr);
        native_pend = NAT_PEND_SERVED; /* applied at commit */
        stat_mb++;
        return 1;
    }
    for (b = 0; b < 6; b++) {
        int coded = (cbp >> (5 - b)) & 1u;
        if (!coded) continue;
        if (!decode_block(blk, b < 4 ? 0 : (b == 4 ? 1 : 2), intra, qsc))
            return 0;
        if (b < 4) put_luma(y, blk, b, field);
        else memcpy(b == 4 ? cb : cr, blk, sizeof blk);
    }
    if (native_mb && native_mode == PS2_IPU_NATIVE_COMPARE) {
        /* COMPARE: the emulated output is already computed above; memcmp
         * it against the record. Mismatch disables native permanently
         * (the correct emulated output is used for this MB). */
        if (memcmp(y, native_mb->y, sizeof native_mb->y) != 0 ||
            memcmp(cb, native_mb->cb, sizeof native_mb->cb) != 0 ||
            memcmp(cr, native_mb->cr, sizeof native_mb->cr) != 0) {
            /* rt11 PIX tol: max abs diff <=1 = arredondamento IDCT,
             * nao divergencia. Saida emulada usada; nativo nao
             * morre nem ganha credito (commit conta). */
            {   int k, mx = 0, nd = 0;
                for (k = 0; k < 256; k++) {
                    int d = (int)y[k] - (int)native_mb->y[k];
                    if (d < 0) d = -d;
                    if (d) { nd++; if (d > mx) mx = d; }
                }
                for (k = 0; k < 64; k++) {
                    int d = (int)cb[k] - (int)native_mb->cb[k];
                    if (d < 0) d = -d;
                    if (d) { nd++; if (d > mx) mx = d; }
                    d = (int)cr[k] - (int)native_mb->cr[k];
                    if (d < 0) d = -d;
                    if (d) { nd++; if (d > mx) mx = d; }
                }
                if (ps2_ipu_native_pix_tolerated_nd(mx, nd)) {
                    native_pend = NAT_PEND_PIX_TOL;
                    native_pend_pix_max = mx;
                    native_pend_pix_ndiff = nd;
                    stat_mb++;
                    return 1;
                }
            }
            static int said;
            if (!said) {
                said = 1;
                ps2_log("ipu: NATIVE MISMATCH intra=%d cbp=%u field=%d; native disabled",
                        intra, cbp, field);
            }
            /* v15 M2 lookahead diag (TEMPORARY): first differing
             * coefficients + active IPU matrices, to tell a matrix
             * race from a decoder difference from a queue misalignment. */
            {   static int said2;
                if (!said2) {
                    int d = 0, k;
                    said2 = 1;
                    for (k = 0; k < 256 && d < 4; k++)
                        if (y[k] != native_mb->y[k])
                            ps2_log("ipu: MISMATCH seq=%llu blk=y[%d] emu=%d rec=%d",
                                    (unsigned long long)native_mb->seq, k, y[k], native_mb->y[k]), d++;
                    for (k = 0; k < 64 && d < 4; k++)
                        if (cb[k] != native_mb->cb[k])
                            ps2_log("ipu: MISMATCH seq=%llu blk=cb[%d] emu=%d rec=%d",
                                    (unsigned long long)native_mb->seq, k, cb[k], native_mb->cb[k]), d++;
                    for (k = 0; k < 64 && d < 4; k++)
                        if (cr[k] != native_mb->cr[k])
                            ps2_log("ipu: MISMATCH seq=%llu blk=cr[%d] emu=%d rec=%d",
                                    (unsigned long long)native_mb->seq, k, cr[k], native_mb->cr[k]), d++;
                    ps2_log("ipu: MISMATCH seq=%llu emu y[0..3]=%d %d %d %d rec y[0..3]=%d %d %d %d | iq_intra[0..7]=%d %d %d %d %d %d %d %d iq_noni[0..3]=%d %d %d %d",
                            (unsigned long long)native_mb->seq,
                            y[0], y[1], y[2], y[3],
                            native_mb->y[0], native_mb->y[1], native_mb->y[2], native_mb->y[3],
                            iq_intra_raster[0], iq_intra_raster[1], iq_intra_raster[2], iq_intra_raster[3],
                            iq_intra_raster[4], iq_intra_raster[5], iq_intra_raster[6], iq_intra_raster[7],
                            iq_noni_raster[0], iq_noni_raster[1], iq_noni_raster[2], iq_noni_raster[3]);
                }
            }
            /* Stash outcome + first differing sample for the census;
             * applied at commit only (starved retries re-run this). */
            native_pend_mismatch(2, intra, cbp, field, qsc);
            {   int k;
                for (k = 0; k < 256 && native_pend_d_blk < 0; k++)
                    if (y[k] != native_mb->y[k]) {
                        native_pend_d_blk = 0; native_pend_d_idx = k;
                        native_pend_d_emu = y[k];
                        native_pend_d_rec = native_mb->y[k];
                    }
                for (k = 0; k < 64 && native_pend_d_blk < 0; k++)
                    if (cb[k] != native_mb->cb[k]) {
                        native_pend_d_blk = 1; native_pend_d_idx = k;
                        native_pend_d_emu = cb[k];
                        native_pend_d_rec = native_mb->cb[k];
                    }
                for (k = 0; k < 64 && native_pend_d_blk < 0; k++)
                    if (cr[k] != native_mb->cr[k]) {
                        native_pend_d_blk = 2; native_pend_d_idx = k;
                        native_pend_d_emu = cr[k];
                        native_pend_d_rec = native_mb->cr[k];
                    }
            }
        } else {
            native_pend = NAT_PEND_OK; /* applied at commit */
        }
    }
    stat_mb++;
    return 1;
}

static const s8 dither[4][4] = {
    { -8,  0, -6,  2 },
    {  4, -4,  6, -2 },
    { -5,  3, -7,  1 },
    {  7, -1,  5, -3 }
};

/* v14 M1: CSC tail shared by csc_pixel and the hoisted emit_rgb below.
 * Takes the already-computed integer terms; the arithmetic is identical
 * to the old csc_pixel body, term for term. */
static u32 csc_combine(int Y3, int Cr4, int Cr5, int Cb4, int Cb5, int sgn) {
    int r = (Y3 + Cr4 + 1) >> 1;
    int g = (Y3 - Cb4 - Cr5 + 1) >> 1;
    int b = (Y3 + Cb5 + 1) >> 1;
    int a;
    if (r < 0) r = 0;
    if (r > 255) r = 255;
    if (g < 0) g = 0;
    if (g > 255) g = 255;
    if (b < 0) b = 0;
    if (b > 255) b = 255;
    if (r < (int)ipu_th0 && g < (int)ipu_th0 && b < (int)ipu_th0) {
        r = g = b = 0; a = 0x00;
    } else if (r < (int)ipu_th1 && g < (int)ipu_th1 && b < (int)ipu_th1) {
        a = 0x40;
    } else {
        a = 0x80;
    }
    if (sgn) { r ^= 0x80; g ^= 0x80; b ^= 0x80; }
    return (u32)r | ((u32)g << 8) | ((u32)b << 16) | ((u32)a << 24);
}

static u32 csc_pixel(int Y, int Cb, int Cr, int sgn) {
    int Cr1 = Cr - 128, Cb1 = Cb - 128;
    return csc_combine((0x095 * (Y - 16)) >> 6,
                       (0x0cc * Cr1) >> 6, (0x068 * Cr1) >> 6,
                       (0x032 * Cb1) >> 6, (0x102 * Cb1) >> 6, sgn);
}

static u16 rgb32_to_rgb16(u32 p, int x, int y, int dte) {
    int r = (int)(p & 0xFFu), g = (int)((p >> 8) & 0xFFu);
    int b = (int)((p >> 16) & 0xFFu), a = (int)((p >> 24) & 0xFFu);
    if (dte) {
        int d = dither[y & 3][x & 3];
        r = (r * 2 + d) >> 1; g = (g * 2 + d) >> 1; b = (b * 2 + d) >> 1;
        if (r < 0) r = 0;
        if (r > 255) r = 255;
        if (g < 0) g = 0;
        if (g > 255) g = 255;
        if (b < 0) b = 0;
        if (b > 255) b = 255;
    }
    return (u16)((r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10)
               | ((a == 0x40) ? 0x8000u : 0u));
}

static u32 vq_index(u16 c) {
    int best = 0, bestd = 1 << 30, i;
    int r = c & 0x1F, g = (c >> 5) & 0x1F, b = (c >> 10) & 0x1F;
    for (i = 0; i < 16; i++) {
        int cr = vq_clut[i] & 0x1F, cg = (vq_clut[i] >> 5) & 0x1F;
        int cb = (vq_clut[i] >> 10) & 0x1F;
        int dr = r - cr, dg = g - cg, db = b - cb;
        int d = dr * dr + dg * dg + db * db;
        if (d < bestd) { bestd = d; best = i; }
    }
    return (u32)best;
}

static void emit_rgb(const s16 *y, const s16 *cb, const s16 *cr,
                     int ofm, int dte, int sgn, int mb) {
    u32 rgb[256];
    int j, i;
    /* v14 M1: each chroma sample is shared by a 2x2 pixel block, so the
     * Cr/Cb terms depend only on (Cb,Cr): 64 samples per macroblock,
     * not 256 pixels. Hoist them — same integer ops, exact, ~4x fewer
     * chroma multiplies. The per-pixel Y3 term is unchanged. */
    int cr4[64], cr5[64], cb4[64], cb5[64];
    for (i = 0; i < 64; i++) {
        int Cr1 = (int)cr[i] - 128, Cb1 = (int)cb[i] - 128;
        cr4[i] = (0x0cc * Cr1) >> 6;
        cr5[i] = (0x068 * Cr1) >> 6;
        cb4[i] = (0x032 * Cb1) >> 6;
        cb5[i] = (0x102 * Cb1) >> 6;
    }
    for (j = 0; j < 16; j++)
        for (i = 0; i < 16; i++) {
            int c = (j >> 1) * 8 + (i >> 1);
            rgb[j * 16 + i] = csc_combine((0x095 * ((int)y[j * 16 + i] - 16)) >> 6,
                                          cr4[c], cr5[c], cb4[c], cb5[c], sgn);
        }
    if (!ofm) {
        out_push(rgb, sizeof rgb);
        /* v15 diag: mb=1 only for IDEC macroblock output (CSC output
         * below is guest-timed and must not enter the MB-only hash). */
        if (mb) fnv1a_update(&stat_mb_hash, rgb, sizeof rgb);
    } else {
        u16 p16[256];
        for (j = 0; j < 16; j++)
            for (i = 0; i < 16; i++)
                p16[j * 16 + i] = rgb32_to_rgb16(rgb[j * 16 + i], i, j, dte);
        out_push(p16, sizeof p16);
        if (mb) fnv1a_update(&stat_mb_hash, p16, sizeof p16);
    }
}

static void emit_raw16(const s16 *y, const s16 *cb, const s16 *cr) {
    {   static int shown;
        if (!shown) {
            shown = 1;
            ps2_log("ipu: bdec out y[0..7]=%d %d %d %d %d %d %d %d  "
                    "cb[0..3]=%d %d %d %d  cr[0..3]=%d %d %d %d",
                    y[0], y[1], y[2], y[3], y[4], y[5], y[6], y[7],
                    cb[0], cb[1], cb[2], cb[3], cr[0], cr[1], cr[2], cr[3]);
        }
    }
    out_push(y, 256 * sizeof(s16));
    out_push(cb, 64 * sizeof(s16));
    out_push(cr, 64 * sizeof(s16));
    /* v15 diag: BDEC macroblock output also feeds the MB-only hash. */
    fnv1a_update(&stat_mb_hash, y, 256 * sizeof(s16));
    fnv1a_update(&stat_mb_hash, cb, 64 * sizeof(s16));
    fnv1a_update(&stat_mb_hash, cr, 64 * sizeof(s16));
}

static void cmd_bclr(u32 opt) {
    u64 old_in_bit = in_bit;
    in_len = 0;
    in_bit = opt & 0x7Fu;
    /* v15 M2 tap: continuation (see nf_pushed_bit note above). The new
     * buffer resumes at in_bit; the video bitstream continues there. */
    nf_pushed_bit = in_bit;
    /* v15 M2 lookahead: the new buffer's bit 0 is the logical bit
     * (old cursor - resume offset); the re-fed prefix (the resume
     * offset bits + the discarded tail) maps below nf_log_fed, so the
     * DMA feed skips it exactly as already-fed. */
    nf_log_base = nf_log_base + old_in_bit - in_bit;
    ipu_scd = ipu_ecd = 0;
}

static void cmd_fdec(u32 fb) {
    bit_skip(fb);
    ipu_data = bit_peek(32);
    in_compact();
}

static void cmd_vdec(u32 tbl, u32 fb) {
    const vlc_tab *t;
    s32 v = 0;
    u64 before;
    bit_skip(fb);
    switch (tbl) {
    case 0: t = &t_mbai; break;
    case 1:
        switch (CTRL_PCT(ipu_ctrl)) {
        case 1:  t = &t_mbt_i; break;
        case 2:  t = &t_mbt_p; break;
        case 3:  t = &t_mbt_b; break;
        default: t = &t_mbt_d; break;
        }
        break;
    case 2: t = &t_motion; break;
    default: t = &t_dmv; break;
    }
    before = in_bit;
    if (!vlc_get(t, &v)) { ipu_ecd = 1; stat_err++; ipu_data = 0; return; }
    ipu_data = ((u32)(in_bit - before) << 16) | ((u32)v & 0xFFFFu);
    in_compact();
}

static void cmd_setiq(u32 opt) {
    u8 *dst = (opt & (1u << 27)) ? iq_noni_raster : iq_intra_raster;
    u8 tmp[64];
    int i;
    bit_skip(opt & 0x3Fu);
    for (i = 0; i < 64; i++) tmp[i] = (u8)bit_get(8);
    for (i = 0; i < 64; i++) dst[scan_zigzag[i]] = tmp[i];
    /* v15 M2 lookahead: the native worker's decoder parses its quant
     * matrices from the ES sequence header, but this stream's header
     * claims custom matrices (load bits set) with no matrix bytes
     * before the next start code, so the decoder reads heap garbage
     * (see §8.77). The game's SETIQ values are the ground truth the
     * IPU dequantizes with. Stash them here; ipu_command applies them
     * at commit (never on a starved attempt: a mid-SETIQ starve would
     * hand the worker zero-padded garbage, and snap_restore discards
     * the stash with the attempt). */
    memcpy(native_quant_pend, dst, sizeof native_quant_pend);
    native_quant_pend_nonintra = (opt & (1u << 27)) ? 1 : 0;
    native_quant_pend_set = 1;
    /* v15 M2 lookahead diag (TEMPORARY, env-gated): print the matrices
     * the game programs, raster order, to compare with the native
     * decoder's ES-parsed matrices. */
    {   static int shown = 0;
        if (shown < 4 && getenv("PS2_IPU_SETIQ_LOG")) {
            char b[4 * 64 + 1];
            int j;
            shown++;
            for (j = 0; j < 64; j++) snprintf(b + j * 3, 4, "%02X ", dst[j]);
            b[4 * 64 - 1] = 0;
            ps2_log("ipu: SETIQ %s raster: %s", (opt & (1u << 27)) ? "nonintra" : "intra", b);
        }
    }
    in_compact();
}

static void cmd_setvq(void) {
    int i;
    for (i = 0; i < 16; i++) {
        u32 lo = bit_get(8), hi = bit_get(8);
        vq_clut[i] = (u16)(lo | (hi << 8));
    }
    in_compact();
}

static void cmd_setth(u32 opt) {
    ipu_th0 = opt & 0x1FFu;
    ipu_th1 = (opt >> 16) & 0x1FFu;
}

static void cmd_bdec(u32 opt) {
    s16 y[256], cb[64], cr[64];
    u32 fb  = opt & 0x3Fu;
    u32 qsc = (opt >> 16) & 0x1Fu;
    int dt  = (int)((opt >> 25) & 1u);
    int dcr = (int)((opt >> 26) & 1u);
    int mbi = (int)((opt >> 27) & 1u);
    u32 cbp = 0x3Fu;
    bit_skip(fb);
    if (dcr) dc_pred_reset();
    if (!mbi) {
        s32 v = 0;
        if (!vlc_get(&t_cbp, &v)) { ipu_ecd = 1; stat_err++; return; }
        cbp = (u32)v;
    }
    ipu_cbp = cbp;
    out_reset();
    /* v15 M2: native BDEC supply (see ps2_ipu_native.h). Peek the record
     * for this BDEC index and verify its header (intra/cbp/field) before
     * trusting it; the IDCT output itself is verified by the COMPARE
     * memcmp in decode_macroblock. */
    native_mb = NULL;
    native_mode = PS2_IPU_NATIVE_OFF;
    native_fb_this = 0;
    native_pend = NAT_PEND_NONE; /* this attempt's outcome (commit only) */
    if (ps2_ipu_native_enabled()) {
        native_mode = ps2_ipu_native_mode();
        if (native_mode != PS2_IPU_NATIVE_OFF) {
            native_mb = ps2_ipu_native_peek_mb();
            if (!native_mb) {
                /* Decoder behind: emulated for this MB. The record, when
                 * it arrives, is dropped by sequence number, so the
                 * stream stays aligned. (Counted once at commit.) */
                native_fb_this = 1;
                native_mode = PS2_IPU_NATIVE_OFF;
            } else if (native_mb->intra != mbi ||
                       native_mb->cbp != (int)cbp ||
                       native_mb->field_dct != dt) {
                /* v15 M2 lookahead diag (TEMPORARY): header mismatch —
                 * the record queue and the BDEC stream disagreed on this
                 * MB (count divergence or a cbp/type parse difference). */
                static int said_hdr;
                if (!said_hdr) {
                    said_hdr = 1;
                    ps2_log("ipu: NATIVE HDR MISMATCH seq=%llu BDEC intra=%d cbp=%u field=%d | rec intra=%d cbp=%d field=%d",
                            (unsigned long long)native_mb->seq,
                            mbi, cbp, dt,
                            native_mb->intra, native_mb->cbp, native_mb->field_dct);
                }
                native_pend_mismatch(1, mbi, cbp, dt, qsc);
                native_mb = NULL;
                native_mode = PS2_IPU_NATIVE_OFF;
            }
        }
    }
    if (!decode_macroblock(y, cb, cr, mbi, cbp, qsc, dt)) { native_mb = NULL; return; }
    native_mb = NULL;
    emit_raw16(y, cb, cr);
    milestone_note();
    if (at_start_code()) { ipu_scd = 1; align_to_start_code(); }
    in_compact();
}

static void cmd_idec(u32 opt) {
    s16 y[256], cb[64], cr[64];
    u32 fb  = opt & 0x3Fu;
    u32 qsc = (opt >> 16) & 0x1Fu;
    int dtd = (int)((opt >> 24) & 1u);
    int sgn = (int)((opt >> 25) & 1u);
    int dte = (int)((opt >> 26) & 1u);
    int ofm = (int)((opt >> 27) & 1u);
    int first = 1;

    bit_skip(fb);
    dc_pred_reset();
    out_reset();
    for (;;) {
        s32 mbt = 0;
        int field = 0;
        if (at_start_code()) { ipu_scd = 1; align_to_start_code(); break; }
        if (!first) {
            s32 inc = 0;
            if (!vlc_get(&t_mbai, &inc) || inc != 1) {
                ipu_ecd = 1; stat_err++; break;
            }
        }
        first = 0;
        if (!vlc_get(&t_mbt_i, &mbt)) { ipu_ecd = 1; stat_err++; break; }
        if (dtd) field = (int)bit_get(1);
        if (mbt & 0x10) qsc = bit_get(5);
        if (ipu_starved) break;
        if (!decode_macroblock(y, cb, cr, 1, 0x3Fu, qsc, field)) break;
        emit_rgb(y, cb, cr, ofm, dte, sgn, 1);
        milestone_note();
        if (ipu_starved) break;
        if (bit_avail() < 32u) { ipu_scd = 1; break; }
    }
    in_compact();
}

static void cmd_csc(u32 opt) {
    u32 mbc = opt & 0x7FFu;
    int dte = (int)((opt >> 26) & 1u);
    int ofm = (int)((opt >> 27) & 1u);
    u32 m;
    if (bit_avail() < mbc * (24u * 128u)) {
        ipu_starved = 1;
        ipu_need_qw = (mbc * (24u * 128u) - bit_avail() + 127u) / 128u;
        return;
    }
    out_reset();
    /* rt12 CSC byte-aligned fast path: in_bit%8==0 le bytes
     * direto (bit_get(8) x384/MB pagava bit_peek de 5 bytes cada;
     * CSC era 12,4ms/frame EE). Mesmos bytes, mesma ordem. */
    if (mbc && in_buf && (in_bit & 7u) == 0) {
        const u8 *src = in_buf + (in_bit >> 3);
        for (m = 0; m < mbc; m++, src += 384) {
            s16 y[256], cb[64], cr[64];
            int i;
            for (i = 0; i < 256; i++) y[i] = (s16)src[i];
            for (i = 0; i < 64; i++) cb[i] = (s16)src[256 + i];
            for (i = 0; i < 64; i++) cr[i] = (s16)src[320 + i];
            emit_rgb(y, cb, cr, ofm, dte, 0, 0);
        }
        in_bit += (u64)mbc * 384u * 8u;
        in_compact();
        return;
    }
    for (m = 0; m < mbc; m++) {
        s16 y[256], cb[64], cr[64];
        int i;
        for (i = 0; i < 256; i++) y[i] = (s16)bit_get(8);
        for (i = 0; i < 64; i++) cb[i] = (s16)bit_get(8);
        for (i = 0; i < 64; i++) cr[i] = (s16)bit_get(8);
        {   static int shown;
            if (!shown) {
                shown = 1;
                ps2_log("ipu: csc in  y[0..7]=%d %d %d %d %d %d %d %d  "
                        "cb[0..3]=%d %d %d %d  cr[0..3]=%d %d %d %d",
                        y[0], y[1], y[2], y[3], y[4], y[5], y[6], y[7],
                        cb[0], cb[1], cb[2], cb[3], cr[0], cr[1], cr[2], cr[3]);
            }
        }
        emit_rgb(y, cb, cr, ofm, dte, 0, 0);
    }
    in_compact();
}

static void cmd_pack(u32 opt) {
    u32 mbc = opt & 0x7FFu;
    int dte = (int)((opt >> 26) & 1u);
    int ofm = (int)((opt >> 27) & 1u);
    u32 m;
    if (bit_avail() < mbc * (64u * 128u)) {
        ipu_starved = 1;
        ipu_need_qw = (mbc * (64u * 128u) - bit_avail() + 127u) / 128u;
        return;
    }
    out_reset();
    for (m = 0; m < mbc; m++) {
        u32 px[256];
        int i;
        for (i = 0; i < 256; i++) {
            u32 a = bit_get(8), b = bit_get(8), c = bit_get(8), d = bit_get(8);
            px[i] = a | (b << 8) | (c << 16) | (d << 24);
        }
        if (ofm) {
            u16 o[256];
            for (i = 0; i < 256; i++)
                o[i] = rgb32_to_rgb16(px[i], i & 15, i >> 4, dte);
            out_push(o, sizeof o);
        } else {
            u8 o[128];
            memset(o, 0, sizeof o);
            for (i = 0; i < 256; i++) {
                u32 idx = vq_index(rgb32_to_rgb16(px[i], i & 15, i >> 4, dte));
                if (i & 1) o[i >> 1] |= (u8)(idx << 4);
                else       o[i >> 1] |= (u8)idx;
            }
            out_push(o, sizeof o);
        }
    }
    in_compact();
}

static void ipu_run(u32 cmd) {
    u32 code = cmd >> 28, opt = cmd & 0x0FFFFFFFu;
    tables_init();
    stat_cmd[code]++;
    ipu_scd = ipu_ecd = 0;
    /* v15 M2 lookahead: non-video commands consume a KNOWN number of
     * bits (from opt). Mark that logical range so the DMA feed skips
     * it: SETIQ = fb + 64 matrix bytes, SETVQ = 16 CLUT words,
     * CSC = mbc macroblocks x 384 B of raw YUV, PACK = mbc x 1024 B.
     * Video commands (BDEC/IDEC/VDEC/FDEC) consume a data-dependent
     * number of bits: no range (their bits are video). The range is
     * re-set on every attempt (a starve retry rewinds in_bit to the
     * same start) and cleared at commit in ipu_command, so a stale
     * range never classifies a later command's bytes. */
    nf_skip_a = nf_skip_b = 0;
    switch (code) {
    case IPU_SETIQ:
        nf_skip_a = nf_log_base + in_bit;
        nf_skip_b = nf_skip_a + (u64)(opt & 0x3Fu) + 512u;
        break;
    case IPU_SETVQ:
        nf_skip_a = nf_log_base + in_bit;
        nf_skip_b = nf_skip_a + 256u;
        break;
    case IPU_CSC:
        nf_skip_a = nf_log_base + in_bit;
        nf_skip_b = nf_skip_a + (u64)(opt & 0x7FFu) * 3072u;
        break;
    case IPU_PACK:
        nf_skip_a = nf_log_base + in_bit;
        nf_skip_b = nf_skip_a + (u64)(opt & 0x7FFu) * 8192u;
        break;
    default:
        break;
    }
    switch (code) {
    case IPU_BCLR:  cmd_bclr(opt); break;
    case IPU_IDEC:  cmd_idec(opt); break;
    case IPU_BDEC:  cmd_bdec(opt); break;
    case IPU_VDEC:  cmd_vdec((opt >> 26) & 3u, opt & 0x3Fu); break;
    case IPU_FDEC:  cmd_fdec(opt & 0x3Fu); break;
    case IPU_SETIQ: cmd_setiq(opt); break;
    case IPU_SETVQ: cmd_setvq(); break;
    case IPU_CSC:   cmd_csc(opt); break;
    case IPU_PACK:  cmd_pack(opt); break;
    case IPU_SETTH: cmd_setth(opt); break;
    default: break;
    }
}

static void native_tap_push(u32 code) {
    /* v15 M2 tap v2: the consumed stream is MULTIPLEXED — MPEG-2 video
     * ES (BDEC/IDEC/VDEC/FDEC) interleaved with command payloads that
     * are not video at all: SETIQ matrices, SETVQ CLUT, and the raw YUV
     * frames the game feeds back for CSC (one full frame = 1120 MB x
     * 384 B of Y=16/Cb=Cr=128 black — it looks like a 430 KB "slice 28"
     * to a naive start-code scanner). Only video-command bits go to the
     * native decoder, concatenated bit-precisely (video parsing is
     * bit-granular; a CSC boundary can fall mid-byte). Non-video bits
     * are discarded here; the native decoder never sees them. */
    u64 from = nf_pushed_bit, to = in_bit;
    int video = (code == IPU_BDEC || code == IPU_IDEC || code == IPU_VDEC
                 || code == IPU_FDEC);
    if (to > (u64)in_len * 8u) to = (u64)in_len * 8u;
    if (to <= from) {
        nf_pushed_bit = to; return;
    }
    nf_pushes++;
    if (video) {
        /* v15 M2 lookahead: the DMA feed (ps2_ipu_dma_in) is now the
         * worker's supplier; the tap only mirrors the committed video
         * bits to the diagnostic dump. Cross-check: every committed
         * video bit must already have reached the worker via DMA (the
         * bytes arrive before the command that consumes them commits).
         * A late bit means the feed is behind the consumer. */
        ps2_ipu_native_tap_dump_bits(in_buf, from, to);
        if (nf_log_base + to > nf_log_fed) nf_dma_late++;
        nf_video_bits += to - from;
    } else {
        nf_skip_bits += to - from;
    }
    nf_pushed_bit = to;
}

u32 ps2_ipu_want(void) { return ipu_need_qw; }

u32 ps2_ipu_out_pos(void) { return out_pos; }

u32 ps2_ipu_out_avail(void) {
    return out_len > out_pos ? (out_len - out_pos) / 16u : 0u;
}

u32 ps2_ipu_in_space(void) {
    u32 have = in_len / 16u;
    u32 used = (u32)(in_bit >> 7);
    u32 held = have > used ? have - used : 0u;
    if (ipu_pending) return 8u;
    return held >= 8u ? 0u : 8u - held;
}

#define IPU_CMD_LOG 48
static struct { u32 cmd, in_len, chcr, madr, qwc; u64 in_bit; } cmd_log[IPU_CMD_LOG];
static u32 cmd_log_n;

static void cmd_log_push(u32 cmd) {
    u32 i = cmd_log_n++ % IPU_CMD_LOG, tadr;
    cmd_log[i].cmd = cmd;
    cmd_log[i].in_len = in_len;
    cmd_log[i].in_bit = in_bit;
    ps2_dmac_ipu_report(&cmd_log[i].chcr, &cmd_log[i].madr,
                        &cmd_log[i].qwc, &tadr);
}

static void cmd_log_report(void) {
    static const char *nm[10] = { "BCLR", "IDEC", "BDEC", "VDEC", "FDEC",
                                  "SETIQ", "SETVQ", "CSC", "PACK", "SETTH" };
    u32 have = cmd_log_n < IPU_CMD_LOG ? cmd_log_n : IPU_CMD_LOG;
    u32 first = cmd_log_n - have, k;
    if (!have) return;
    ps2_log("ipu: last %u commands, oldest first "
            "(toIPU state as each was issued):", have);
    for (k = 0; k < have; k++) {
        u32 i = (first + k) % IPU_CMD_LOG, code = cmd_log[i].cmd >> 28;
        ps2_log("   %-5s cmd=%08X  in %u bytes, cursor byte %u | "
                "toIPU chcr=%08X mod=%u madr=%08X qwc=%u",
                code < 10u ? nm[code] : "?", cmd_log[i].cmd,
                cmd_log[i].in_len, (u32)(cmd_log[i].in_bit >> 3),
                cmd_log[i].chcr, (cmd_log[i].chcr >> 2) & 3u,
                cmd_log[i].madr, cmd_log[i].qwc);
    }
}

static void ipu_command(u32 cmd) {
    cmd_log_push(cmd);
    ipu_pending = 0;
    ipu_in_command = 1;
    for (;;) {
        u32 before;
        /* rt11 fatia0: cronometra a tentativa; so a commitada conta
         * (starved re-roda o comando inteiro no retry). */
        u64 st_t0 = ipu_stats_on() ? ps2_ipu_stats_now_us() : 0;
        snap_save(&cmd_snap);
        ipu_starved = 0;
        ipu_need_qw = 0;
        ipu_cmd_active = 1;
        ipu_run(cmd);
        ipu_cmd_active = 0;
        if (!ipu_starved) {
            if (st_t0) {
                u64 st_dt = ps2_ipu_stats_now_us() - st_t0;
                u32 st_code = cmd >> 28;
                if (st_code == IPU_BDEC || st_code == IPU_IDEC) {
                    st_add(&st_dec_ee, st_dt);
                    if (CTRL_MP1(ipu_ctrl)) st_mp1_cmds++;
                    else st_mp2_cmds++;
                } else if (st_code == IPU_CSC) {
                    st_add(&st_csc, st_dt);
                    st_csc_mb += cmd & 0x7FFu;
                    st_shown++;
                }
                if (!st_first_us) st_first_us = st_t0;
                st_last_us = st_t0 + st_dt;
            }
            if (ipu_ecd && !ipu_said_err) {
                u32 at = (u32)(in_bit >> 3), i, lo, hi;
                char hex[3 * 24 + 1];
                ipu_said_err = 1;
                lo = at > 8u ? at - 8u : 0u;
                hi = lo + 24u < in_len ? lo + 24u : in_len;
                for (i = lo; i < hi; i++)
                    snprintf(hex + (i - lo) * 3, 4, "%02X ", in_buf[i]);
                hex[(hi > lo ? (hi - lo) * 3 - 1 : 0)] = 0;
                ps2_log("ipu: cmd %08X decode error at bit %llu (byte %u of "
                        "%u); bytes %u..%u: %s", cmd,
                        (unsigned long long)in_bit, at, in_len, lo, hi, hex);
            }
            ipu_pending = 0; ipu_in_command = 0;
            native_tap_push(cmd >> 28); /* v15 M2: commit consumed bits */
            /* v15 M2 lookahead: the command committed, so its skip
             * range must not classify later bytes; and a SETIQ stashed
             * above is now known-good: hand it to the worker. */
            nf_skip_a = nf_skip_b = 0;
            if (native_quant_pend_set) {
                native_quant_pend_set = 0;
                ps2_ipu_native_set_quant(native_quant_pend_nonintra,
                                         native_quant_pend);
            }
            /* v15 M2: advance the native BDEC index (drops the record used
             * for this BDEC, or skipped on fallback). */
            if ((cmd >> 28) == IPU_BDEC) {
                /* Native outcome of the committing attempt only:
                 * starved attempts never counted (see native_pend). */
                if (native_pend == NAT_PEND_OK)
                    ps2_ipu_native_note_compare_ok();
                else if (native_pend == NAT_PEND_PIX_TOL)
                    ps2_ipu_native_note_pix_tol(native_pend_pix_max,
                                                native_pend_pix_ndiff);
                else if (native_pend == NAT_PEND_SERVED)
                    ps2_ipu_native_note_served();
                else if (native_pend == NAT_PEND_MISMATCH) {
                    ps2_ipu_native_note_mismatch_detail(
                        native_pend_kind, native_pend_b_intra,
                        native_pend_b_cbp, native_pend_b_field,
                        native_pend_qsc, native_pend_r_pic,
                        native_pend_r_x, native_pend_r_y,
                        native_pend_r_intra, native_pend_r_cbp,
                        native_pend_r_field, native_pend_d_blk,
                        native_pend_d_idx, native_pend_d_emu,
                        native_pend_d_rec);
                    ps2_ipu_native_note_mismatch();
                }
                native_pend = NAT_PEND_NONE;
                ps2_ipu_native_note_bdec();
                if (native_fb_this) {
                    ps2_ipu_native_note_fallback();
                    native_fb_this = 0;
                }
            }
            if (st_t0) { /* rt11 fatia0: up_drain (staging do upload) */
                u64 st_d0 = ps2_ipu_stats_now_us();
                ps2_dmac_ipu_drain();
                st_add(&st_drain, ps2_ipu_stats_now_us() - st_d0);
            } else {
                ps2_dmac_ipu_drain();
            }
            return;
        }
        snap_restore(&cmd_snap);
        stat_retry++;
        ipu_pending = 1;
        before = in_len;
        ps2_dmac_ipu_pull();
        if (in_len == before) {
            if (!ipu_said_eos) {
                u32 chcr, madr, qwc, tadr;
                u32 i, lo, n = 0;
                char hex[3 * 32 + 1];
                ipu_said_eos = 1;
                lo = in_len > 32u ? in_len - 32u : 0u;
                for (i = lo; i < in_len && n < 32u; i++, n++)
                    snprintf(hex + n * 3, 4, "%02X ", in_buf[i]);
                hex[n ? n * 3 - 1 : 0] = 0;
                ps2_dmac_ipu_report(&chcr, &madr, &qwc, &tadr);
                ps2_log("ipu: dry -- cmd %08X, %u bytes in, cursor byte %u, "
                        "%u bits left, toIPU chcr=%08X qwc=%u; last bytes "
                        "%u..%u: %s", cmd, in_len, (u32)(in_bit >> 3),
                        bit_avail(), chcr, qwc, lo, in_len, hex);
            }
            break;
        }
    }
    ipu_in_command = 0;
    ipu_pending_cmd = cmd;
    ipu_pending = 1;
    stat_starve++;
    if (stat_starve == 1) {
        static const char *nm[10] = { "BCLR", "IDEC", "BDEC", "VDEC", "FDEC",
                                      "SETIQ", "SETVQ", "CSC", "PACK",
                                      "SETTH" };
        u32 code = cmd >> 28;
        u32 chcr, madr, qwc, tadr;
        ps2_dmac_ipu_report(&chcr, &madr, &qwc, &tadr);
        ps2_log("ipu: %s (cmd %08X) suspended -- %u bytes in, %llu bits "
                "consumed, %u bits left",
                code < 10u ? nm[code] : "?", cmd, in_len,
                (unsigned long long)in_bit, bit_avail());
        ps2_log("ipu: toIPU at that moment: chcr=%08X %s madr=%08X qwc=%u "
                "tadr=%08X -- %s", chcr,
                (chcr & 0x100u) ? "running" : "STOPPED", madr, qwc, tadr,
                (chcr & 0x100u) ? "channel had more to give"
                : qwc ? "STOPPED WITH DATA STILL QUEUED"
                      : "genuinely out of data");
        ps2_dmac_ipu_history();
        ps2_dump_trace("ipu-starve");
    }
}

void ps2_ipu_init(void) {
    int i;
    idct_init();
    tables_init();
    nf_pushed_bit = 0; /* v15 M2 tap */
    nf_pushes = 0;
    nf_video_bits = 0;
    nf_skip_bits = 0;
    nf_log_base = 0; /* v15 M2 lookahead: logical stream restarts */
    nf_log_fed = 0;
    nf_skip_a = nf_skip_b = 0;
    nf_dma_fed_bits = 0;
    nf_dma_dup_bits = 0;
    nf_dma_skip_bits = 0;
    nf_dma_late = 0;
    nf_compact_restore = 0;
    nf_snap_compact_drop = 0;
    native_quant_pend_set = 0;
    ps2_ipu_native_reset();
    in_len = 0; in_bit = 0;
    out_reset();
    ipu_ctrl = 0; ipu_data = 0; ipu_cbp = 0;
    ipu_scd = ipu_ecd = 0;
    ipu_th0 = 0; ipu_th1 = 0;
    dc_pred[0] = dc_pred[1] = dc_pred[2] = 128;
    for (i = 0; i < 64; i++) { iq_intra_raster[i] = 16; iq_noni_raster[i] = 16; }
    memset(vq_clut, 0, sizeof vq_clut);
    memset(stat_cmd, 0, sizeof stat_cmd);
    /* rt12: contadores de filme CUMULATIVOS (reset IPU nao zera;
     * segmento = delta vs st_base, MOVIE-END avanca a baseline).
     * st_resets conta as fronteiras (write32 CTRL reset). */
    (void)0;
    stat_mb = stat_err = 0;
    stat_starve = stat_resume = 0;
    stat_retry = 0;
    stat_out_hash = 0xcbf29ce484222325ull;
    stat_mb_hash = 0xcbf29ce484222325ull;
    memset(milestone_done, 0, sizeof milestone_done);
    memset(milestone_hash, 0, sizeof milestone_hash);
    memset(milestone_mb_hash, 0, sizeof milestone_mb_hash);
    ipu_pending = 0; ipu_pending_cmd = 0;
    ipu_starved = 0; ipu_cmd_active = 0;
}

static u32 ipu_bp_reg(void) {
    u32 qw = (u32)(in_bit >> 7);
    u32 have = in_len / 16u;
    u32 held = have > qw ? have - qw : 0u;
    u32 ifc = held > 15u ? 15u : held;
    u32 fp  = held - ifc > 3u ? 3u : held - ifc;
    if (held > IPU_BP_MAX_QW && !ipu_said_bp) {
        ipu_said_bp = 1;
        ps2_log("ipu: IPU_BP cannot state a %u-quadword backlog (IFC+FP reach "
                "%u); a BCLR restart from here would be short by %u qw",
                held, IPU_BP_MAX_QW, held - IPU_BP_MAX_QW);
    }
    return (u32)(in_bit & 0x7Full) | (ifc << 8) | (fp << 16);
}

static u32 ipu_ctrl_reg(void) {
    u32 ifc = (ipu_bp_reg() >> 8) & 0xFu;
    u32 ofc = (out_len - out_pos) / 16u;
    if (ofc > 15u) ofc = 15u;
    return ifc | (ofc << 4) | ((ipu_cbp & 0x3Fu) << 8)
         | ((u32)ipu_ecd << 14) | ((u32)ipu_scd << 15)
         | (ipu_ctrl & IPU_CTRL_RW)
         | (ipu_pending ? 0x80000000u : 0u);
}

u32 ps2_ipu_read32(u32 a) {
    switch (a & 0x3Cu) {
    case 0x00: return ipu_data;
    case 0x04: return ipu_pending ? 0x80000000u : 0u;
    case 0x10: return ipu_ctrl_reg();
    case 0x14: return 0;
    case 0x20: return ipu_bp_reg();
    case 0x24: return 0;
    case 0x30: return bit_peek(32);
    case 0x34: return (ipu_pending || bit_avail() < 32u) ? 0x80000000u : 0u;
    default: return 0;
    }
}

void ps2_ipu_write32(u32 a, u32 v) {
    switch (a & 0x3Cu) {
    case 0x00: ipu_command(v); return;
    case 0x10:
        if (v & (1u << 30)) {
            st_resets++; /* rt11 fatia0: fronteiras de filme no resumo */
            in_len = 0; in_bit = 0;
            out_reset();
            ipu_scd = ipu_ecd = 0;
            ipu_cbp = 0;
            ipu_pending = 0;
            nf_pushed_bit = 0; /* v15 M2 tap: buffer resync; the video
             * bitstream continues with the next feed (see tap note). */
            /* v15 M2 lookahead: the logical stream restarts with the
             * buffer (same resync as the tap; the worker keeps its
             * decoder state and resyncs on the new sequence header,
             * exactly as the tap-fed worker did). */
            nf_log_base = 0;
            nf_log_fed = 0;
            nf_skip_a = nf_skip_b = 0;
            native_quant_pend_set = 0;
            return;
        }
        ipu_ctrl = (ipu_ctrl & ~IPU_CTRL_RW) | (v & IPU_CTRL_RW);
        return;
    default: return;
    }
}

static int sc_on = -1;
static u32 sc_carry, sc_want;
static u64 sc_pos, sc_slices, sc_pics, sc_lines;

static void sc_scan(const u8 *b, u32 n) {
    u32 i;
    if (sc_on < 0) sc_on = PS2_ENV("PS2_TRACE_MPEG") ? 1 : 0;
    if (!sc_on) { sc_pos += n; return; }
    for (i = 0; i < n; i++) {
        u32 byte = b[i];
        if (sc_want) {
            const char *nm;
            sc_want = 0;
            if (byte && byte <= 0xAFu) { sc_slices++; goto shift; }
            switch (byte) {
            case 0x00: nm = "picture";         sc_pics++; break;
            case 0xB2: nm = "user_data";                  break;
            case 0xB3: nm = "SEQUENCE_HEADER";            break;
            case 0xB5: nm = "extension";                  break;
            case 0xB7: nm = "SEQUENCE_END";               break;
            case 0xB8: nm = "GOP";                        break;
            default:   nm = "reserved";                   break;
            }
            if (sc_lines < 4000u) {
                sc_lines++;
                ps2_log("mpeg: @%llu  00 00 01 %02X  %s%s",
                        (unsigned long long)(sc_pos + i - 3u), byte, nm,
                        byte == 0xB7u ? "   <<<< the decoder's exit" : "");
            }
        }
    shift:
        sc_carry = ((sc_carry << 8) | byte) & 0xFFFFFFu;
        if (sc_carry == 0x000001u) sc_want = 1;
    }
    sc_pos += n;
}

/* v15 M2 lookahead: feed newly-arrived DMA bytes to the native worker.
 * Called from ps2_ipu_dma_in after the chunk (n qwords at in_buf[old_len])
 * has been appended; its logical range is [nf_log_base + old_len*8,
 * + n*128). The chunk is walked in logical order; each sub-range is
 * either fed to the worker (video), skipped as already-fed (BCLR
 * re-feed: its logical position is below nf_log_fed), or skipped as
 * non-video (inside the current command's skip range). The worker's ES
 * is the fed video bits concatenated: the bit-accumulator in
 * ps2_ipu_native_feed_bits joins them exactly like the tap did
 * (non-video bytes simply absent). Fed from in_buf (not the DMA source
 * pointer): feed_bits may read one byte past the fed range when the
 * start is unaligned, and in_buf has room for that; the DMA source may
 * end exactly at a mapping boundary. */
static void native_dma_feed_new(u32 old_len, u32 n) {
    const u8 *base = in_buf + old_len;
    u64 c0, c1, p;
    /* rt70: feed do worker != supply de MB. O supply segue OFF
     * padrao (rt54), mas shadow do decoder e o ring do filme
     * (cutscene serve) precisam do stream; gatear so por
     * ps2_ipu_native_enabled() deixava pushed=0/streak=0 no rt69
     * (gate de 90 nunca fechava, guest CSC ~8,35ms/frame). */
    if (!ps2_movie_direct_feed_wanted()) return;
    if (!n || !in_buf) return;
    c0 = nf_log_base + (u64)old_len * 8u;
    c1 = c0 + (u64)n * 128u;
    p = c0;
    while (p < c1) {
        u64 e;
        if (p >= nf_skip_a && p < nf_skip_b) {
            /* Inside the current non-video command's payload. */
            e = c1 < nf_skip_b ? c1 : nf_skip_b;
            nf_dma_skip_bits += e - p;
            if (e > nf_log_fed) nf_log_fed = e;
            p = e;
            continue;
        }
        if (p < nf_log_fed) {
            /* Already fed (BCLR re-feed of the discarded tail/prefix). */
            e = c1 < nf_log_fed ? c1 : nf_log_fed;
            if (e > p) {
                nf_dma_dup_bits += e - p;
                p = e;
                continue;
            }
        }
        /* Video: feed up to the chunk end or the next skip range. */
        e = c1;
        if (nf_skip_a > p && nf_skip_a < e) e = nf_skip_a;
        /* Chunk-relative bit offsets for the engine feed. */
        ps2_ipu_native_feed_bits(base, p - c0, e - c0);
        nf_dma_fed_bits += e - p;
        nf_log_fed = e;
        p = e;
    }
}

void ps2_ipu_dma_in(const void *qw, u32 n) {
    /* v15 M2 diagnostic: PS2_IPU_DUMP=<path> mirrors the raw MPEG-2
     * elementary stream the game feeds the IPU, so the native decoder
     * can be validated offline against the emulated one (picture types,
     * dimensions, per-MB output). Capped at 256 MiB; off unless set. */
    static FILE *dump_fp;
    static u64 dump_bytes;
    static int dump_tried;
    if (!dump_tried) {
        const char *p = getenv("PS2_IPU_DUMP");
        dump_tried = 1;
        if (p && *p) dump_fp = fopen(p, "wb");
    }
    if (dump_fp && dump_bytes < (256ull << 20)) {
        u64 want = (u64)n * 16u, room = (256ull << 20) - dump_bytes;
        size_t w = want < room ? (size_t)want : (size_t)room;
        if (w) { fwrite(qw, 1, w, dump_fp); dump_bytes += w; }
    }
    in_reserve(n * 16u);
    if (!in_buf) return;
    ipu_in_bytes += (u64)n * 16u;
    {   u32 old_len = in_len;
        memcpy(in_buf + in_len, qw, n * 16u);
        in_len += n * 16u;
        /* v15 M2 lookahead: hand the fresh bytes to the native worker
         * NOW (before the commands that consume them run). */
        native_dma_feed_new(old_len, n);
    }
    sc_scan((const u8 *)qw, n * 16u);
    if (ipu_in_bytes <= (u64)n * 16u) {
        const u8 *b = (const u8 *)qw;
        u32 i, k = n * 16u < 32u ? n * 16u : 32u;
        char hex[3 * 32 + 1];
        for (i = 0; i < k; i++) snprintf(hex + i * 3, 4, "%02X ", b[i]);
        ps2_log("ipu: first bytes in: %s", hex);
    }
    if (ipu_pending && !ipu_in_command) {
        stat_resume++;
        ipu_command(ipu_pending_cmd);
    }
}

void ps2_ipu_dma_out(void *dst, u32 n) {
    u32 want = n * 16u;
    u32 have = out_len > out_pos ? out_len - out_pos : 0u;
    u32 take = want < have ? want : have;
    memcpy(dst, out_buf + out_pos, take);
    if (take < want) memset((u8 *)dst + take, 0, want - take);
    out_pos += take;
}

void ps2_ipu_state_save(ps2_state_put put, void *ud) {
    struct {
        u64 in_bit;
        u32 in_len, out_len, out_pos;
        u32 ctrl, data, cbp, th0, th1, need_qw, pending_cmd;
        int scd, ecd, pending;
    } s;
    memset(&s, 0, sizeof s);
    s.in_bit = in_bit;
    s.in_len = in_len;
    s.out_len = out_len;
    s.out_pos = out_pos;
    s.ctrl = ipu_ctrl;
    s.data = ipu_data;
    s.cbp = ipu_cbp;
    s.th0 = ipu_th0;
    s.th1 = ipu_th1;
    s.need_qw = ipu_need_qw;
    s.pending_cmd = ipu_pending_cmd;
    s.scd = ipu_scd;
    s.ecd = ipu_ecd;
    s.pending = ipu_pending;
    put(ud, "ipu", &s, sizeof s);
    put(ud, "ipu_in", in_buf, in_buf ? in_len : 0u);
    put(ud, "ipu_out", out_buf, out_buf ? out_len : 0u);
    put(ud, "ipu_iqi", iq_intra_raster, sizeof iq_intra_raster);
    put(ud, "ipu_iqn", iq_noni_raster, sizeof iq_noni_raster);
}

/* v14 M0: one-line census for the movie-census line in ps2_runtime.cpp
 * (command mix, macroblocks, stalls, output fingerprint). */
void ps2_ipu_census(char *buf, size_t n) {
    static const char *nm[10] = { "BCLR", "IDEC", "BDEC", "VDEC", "FDEC",
                                  "SETIQ", "SETVQ", "CSC", "PACK", "SETTH" };
    size_t w = 0;
    int i;
    w += (size_t)snprintf(buf + w, n - w, "ipu:");
    for (i = 0; i < 10; i++)
        if (stat_cmd[i] && w < n)
            w += (size_t)snprintf(buf + w, n - w, " %s:%llu", nm[i],
                                  (unsigned long long)stat_cmd[i]);
    if (w < n)
        w += (size_t)snprintf(buf + w, n - w,
                 " | in %llu B, %llu MB, %llu err, %llu stalls, %llu resumes,"
                 " %llu retries, outhash 0x%016llx",
                 (unsigned long long)ipu_in_bytes,
                 (unsigned long long)stat_mb, (unsigned long long)stat_err,
                 (unsigned long long)stat_starve,
                 (unsigned long long)stat_resume,
                 (unsigned long long)stat_retry,
                 (unsigned long long)stat_out_hash);
    /* Milestones reached so far (v14 M1 bit-identical checkpoints). */
    if (w < n) {
        int i;
        w += (size_t)snprintf(buf + w, n - w, " | miles");
        for (i = 0; i < 4; i++)
            if (milestone_done[i] && w < n)
                w += (size_t)snprintf(buf + w, n - w, " %llu=0x%016llx",
                                      (unsigned long long)milestone_mb[i],
                                      (unsigned long long)milestone_hash[i]);
        if (w < n && !milestone_done[0])
            w += (size_t)snprintf(buf + w, n - w, " -");
    }
    /* v15 M2 tap: video bits fed to the native decoder vs non-video
     * bits skipped (SETIQ/SETVQ/CSC/PACK payloads). */
    if (w < n)
        w += (size_t)snprintf(buf + w, n - w,
                 " | tap pushes=%llu video=%lluMb skip=%lluMb",
                 (unsigned long long)nf_pushes,
                 (unsigned long long)(nf_video_bits >> 20),
                 (unsigned long long)(nf_skip_bits >> 20));
    /* v15 M2 lookahead: DMA feed to the worker (video bits fed eagerly,
     * BCLR duplicates skipped, non-video payloads skipped by range;
     * late = commits whose video bits had not reached the worker yet;
     * compact_restore = starve retries that rewound a compaction). */
    if (w < n)
        w += (size_t)snprintf(buf + w, n - w,
                 " | dma fed=%lluMb dup=%lluMb skip=%lluMb late=%llu crestore=%llu",
                 (unsigned long long)(nf_dma_fed_bits >> 20),
                 (unsigned long long)(nf_dma_dup_bits >> 20),
                 (unsigned long long)(nf_dma_skip_bits >> 20),
                 (unsigned long long)nf_dma_late,
                 (unsigned long long)nf_compact_restore);
    if (w < n) {
        int i;
        w += (size_t)snprintf(buf + w, n - w, " | milesMB");
        for (i = 0; i < 4; i++)
            if (milestone_done[i] && w < n)
                w += (size_t)snprintf(buf + w, n - w, " %llu=0x%016llx",
                                      (unsigned long long)milestone_mb[i],
                                      (unsigned long long)milestone_mb_hash[i]);
        if (w < n && !milestone_done[0])
            w += (size_t)snprintf(buf + w, n - w, " -");
    }
    /* v15 M2: native supply status (mode, BDEC index, compared/served/
     * fallback/mismatch counts, record queue depth). */
    if (w < n) {
        char nb[1536]; /* rt70: MOVIE-DIRECT why/feed nao cabia em 1024 */
        ps2_ipu_native_census(nb, sizeof nb);
        w += (size_t)snprintf(buf + w, n - w, " | %s mp1=%d", nb,
                              CTRL_MP1(ipu_ctrl) ? 1 : 0);
    }
    /* rt11 fatia0: segmento de filme ao vivo + resumo MOVIE-END.
     * Fim de filme = segmento ativo sem comando IPU ha >5 s (o
     * census roda a cada 30 s no present; skip/pausa longa tambem
     * fecha segmento, e o proximo comando abre outro). */
    if (ipu_stats_on() && w < n) {
        ipu_seg_stat cur;
        char seg[640];
        st_snapshot(&cur);
        if ((cur.dec.n > st_base.dec.n || cur.shown > st_base.shown) &&
            cur.last_us > st_base.last_us &&
            ps2_ipu_stats_now_us() - cur.last_us > 5000000u) {
            /* rt12: MOVIE-END 1x por geracao (baseline avanca,
             * nao reemite; gen distingue resumo velho de novo). */
            st_gen++;
            st_format(st_summary, sizeof st_summary, "MOVIE-END",
                      &cur, &st_base);
            ps2_log("ipu: %s", st_summary);
            st_base = cur;
            st_base.first_us = 0;
            st_first_us = 0;
            /* max_us e por segmento: zera p/ o proximo (corrida com
             * o EE so pode subestimar o max dos 1os comandos). */
            st_dec_ee.max_us = st_csc.max_us = st_drain.max_us = 0;
            st_snapshot(&cur);
        }
        /* Filme novo comecou: resumo da geracao anterior sai. */
        if (cur.dec.n > st_base.dec.n || cur.shown > st_base.shown)
            st_summary[0] = 0;
        st_format(seg, sizeof seg, "PS2X_IPU_STATS seg", &cur, &st_base);
        w += (size_t)snprintf(buf + w, n - w, " | %s", seg);
        if (st_summary[0] && w < n)
            w += (size_t)snprintf(buf + w, n - w, " | %s", st_summary);
    }
}

void ps2_ipu_report(void) {
    static const char *nm[10] = { "BCLR", "IDEC", "BDEC", "VDEC", "FDEC",
                                  "SETIQ", "SETVQ", "CSC", "PACK", "SETTH" };
    char line[256];
    int n = 0, i;
    u64 total = 0;
    for (i = 0; i < 10; i++) total += stat_cmd[i];
    if (!total) { ps2_log("ipu: idle, in %llu bytes", (unsigned long long)ipu_in_bytes); return; }
    for (i = 0; i < 10; i++)
        if (stat_cmd[i])
            n += snprintf(line + n, sizeof line - (size_t)n, " %s:%llu",
                          nm[i], (unsigned long long)stat_cmd[i]);
    ps2_log("ipu:%s | in %llu bytes, %llu macroblocks, %llu decode errors,"
            " %llu stalls, %llu resumes%s",
            line, (unsigned long long)ipu_in_bytes,
            (unsigned long long)stat_mb, (unsigned long long)stat_err,
            (unsigned long long)stat_starve, (unsigned long long)stat_resume,
            ipu_pending ? ", SUSPENDED" : "");
    cmd_log_report();
    ps2_dmac_ipu_history();
    if (sc_on > 0) {
        ps2_log("mpeg: stream fed %llu bytes: %llu pictures, %llu slices, "
                "%llu start codes named", (unsigned long long)sc_pos,
                (unsigned long long)sc_pics, (unsigned long long)sc_slices,
                (unsigned long long)sc_lines);
        ps2_dmac_ipu_out_history();
        ps2_gs_trx_history();
    }
}

int ps2_ipu_selftest(const char *path, int max_frames) {
    FILE *fp = fopen(path, "rb");
    u8 *data;
    long size;
    u32 w, h, nframes, mbx, mby, f;
    u32 *frame;
    int bad = 0;
    if (!fp) { ps2_log("ipu-test: cannot open %s", path); return 1; }
    fseek(fp, 0, SEEK_END);
    size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    data = (u8 *)malloc((size_t)size);
    if (!data || fread(data, 1, (size_t)size, fp) != (size_t)size) {
        ps2_log("ipu-test: cannot read %s", path);
        fclose(fp);
        free(data);
        return 1;
    }
    fclose(fp);
    if (memcmp(data, "ipum", 4)) {
        ps2_log("ipu-test: %s is not an .ipu stream", path);
        free(data);
        return 1;
    }
    w = (u32)data[8] | ((u32)data[9] << 8);
    h = (u32)data[10] | ((u32)data[11] << 8);
    nframes = (u32)data[12] | ((u32)data[13] << 8)
            | ((u32)data[14] << 16) | ((u32)data[15] << 24);
    mbx = w / 16u; mby = h / 16u;
    ps2_log("ipu-test: %s  %ux%u, %u frames, %ux%u macroblocks",
            path, w, h, nframes, mbx, mby);

    ps2_ipu_init();
    ps2_ipu_write32(0x10002010u, 1u << 30);
    ps2_ipu_write32(0x10002000u, 0u);
    ps2_ipu_dma_in(data + 16, (u32)((size - 16) / 16));

    frame = (u32 *)malloc((size_t)mbx * mby * 256u * 4u);
    if (!frame) { free(data); return 1; }

    if (max_frames <= 0 || (u32)max_frames > nframes) max_frames = (int)nframes;
    for (f = 0; f < (u32)max_frames; f++) {
        u32 flags, mb;
        char name[64];
        FILE *out;
        ps2_ipu_write32(0x10002000u, 0x40000000u);
        flags = (ps2_ipu_read32(0x10002000u) >> 24) & 0xFFu;
        ps2_ipu_write32(0x10002000u, 0x40000008u);
        ps2_ipu_write32(0x10002010u, (flags & ~0x04u) << 16);
        ps2_ipu_write32(0x10002000u,
                        0x10000000u | (((flags >> 2) & 1u) << 24) | (1u << 16));
        ps2_ipu_dma_out(frame, mbx * mby * 64u);
        ps2_ipu_write32(0x10002000u, 0x40000020u);

        if (f >= 3u && f != (u32)max_frames - 1u) continue;
        snprintf(name, sizeof name, "ipu_test_%03u.ppm", f);
        out = fopen(name, "wb");
        if (!out) continue;
        fprintf(out, "P6\n%u %u\n255\n", w, h);
        for (mb = 0; mb < h; mb++) {
            u32 x;
            for (x = 0; x < w; x++) {
                u32 p = frame[((mb / 16u) * mbx + (x / 16u)) * 256u
                            + (mb % 16u) * 16u + (x % 16u)];
                fputc((int)(p & 0xFFu), out);
                fputc((int)((p >> 8) & 0xFFu), out);
                fputc((int)((p >> 16) & 0xFFu), out);
            }
        }
        fclose(out);
        ps2_log("ipu-test: frame %u -> %s", f, name);
    }
    ps2_ipu_report();
    free(frame);
    free(data);
    return bad;
}
