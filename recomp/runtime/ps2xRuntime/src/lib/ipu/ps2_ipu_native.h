/* v15 M2 — native MPEG-2/IPU movie decode (C API used from ps2_ipu.c).
 * The native decoder runs in its own thread, fed with exactly the bytes
 * the emulated IPU consumed (see the nf_pushed_bit tap in ps2_ipu.c), and
 * supplies per-macroblock IDCT output to cmd_bdec so the EE thread skips
 * the IDCT work (the dominant BDEC cost). The game's downstream path (CSC
 * -> GS upload -> present) is unchanged, so a bit-identical native output
 * is invisible to the game. See PROGRESS.md §8.76.
 *
 * Design (re:Blue fallback, COMPARE first):
 * - The worker thread decodes ahead and queues one MbRecord per P/B
 *   with-blocks MB, in decode order, tagged with a sequence number.
 * - The game issues BDECs in the same order; the BDEC index (count of
 *   committed BDECs) selects the record. Records are consumed in order;
 *   stale records (seq < index, decoder behind on a fallback MB) are
 *   dropped, so a fallback never misaligns the stream.
 * - COMPARE mode (first picture + periodic spot-checks): cmd_bdec runs
 *   the full emulated path and memcmps the IDCT output against the
 *   record. Any mismatch disables the native supply permanently for the
 *   run (log + census) and the run continues fully emulated.
 * - SERVE mode: cmd_bdec still runs the emulated VLC+dequant parse (so
 *   bit consumption is exact — no bit-length trust; the consumed stream
 *   has a few trailing bits per slice that a length-based skip would get
 *   wrong), but skips the IDCT and copies the record's output instead.
 * - A/B switch (GT4 model: one file next to the NRO disables one change):
 *   a file named `movienative.off` next to the running binary (or in the
 *   current directory) disables the native supply for the whole run; the
 *   emulated IPU then decodes everything as before. Env
 *   URBAN_MOVIE_NATIVE=0 disables it too (Linux testing only).
 */
#ifndef PS2X_IPU_NATIVE_H
#define PS2X_IPU_NATIVE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One native MB record, in the donor's layout (see Mpeg2Decoder::MbRecord):
 * y = luma 16x16 put_luma layout, cb/cr = chroma 8x8 raster order; the
 * values are the donor's IDCT outputs (intra: [0,255]; inter residual:
 * [-256,255]) — exactly what decode_macroblock + emit_raw16 produce. */
typedef struct {
    int16_t y[256];
    int16_t cb[64], cr[64];
    int intra;      /* intra macroblock (cbp is 0x3F) */
    int cbp;        /* coded block pattern (6-bit) */
    int field_dct;  /* field DCT (dct_type) */
    uint64_t seq;   /* BDEC index this record belongs to */
    int pic_type;   /* 'I' / 'P' / 'B' */
    int mb_x, mb_y; /* MB coordinates in the picture */
    int pic_index;  /* decoder picture counter */
} ps2_ipu_native_mb;

/* Phantom-record predicate: within one picture, with-blocks MB records
 * arrive in strictly increasing raster order (skipped MBs emit no
 * record). A record whose position does not advance past the previous
 * queued record of the SAME picture is a re-decode duplicate (slice
 * re-open / re-fed prefix) and must not enter the queue: one extra
 * record shifts every later seq by +1 and the header check then
 * mismatches forever (gate7: 9 duplicates at I-picture slice 1;
 * gate9/current: +1 before seq 10761). A new picture legitimately
 * restarts at (0,3)-ish, so the picture index must differ. */
static inline int ps2_ipu_native_rec_dup(int last_pic, int last_pos,
                                         int pic, int pos) {
    return pic == last_pic && pos <= last_pos;
}

/* Phantom resync (log wwxf b9674fdf: dup=0, mm=HDR@10769 rec B14,3
 * cbp8 vs BDEC cbp4, serr=52, lead=16): the online DMA feed inserts
 * ONE extra record that is monotonic in raster order (not a same-
 * picture duplicate, so rec_dup cannot see it; offline tap decode is
 * clean: 213623 records, serr=0). Every later record then sits one
 * seq ahead of its BDEC and the HDR check mismatches forever. On an
 * HDR mismatch the queue front is that phantom-shifted record:
 * dropping it and counting the drop in the effective seq realigns
 * the stream. Safety: a resync forces COMPARE (compared=0), so SERVE
 * resumes only after 2000 pixel-verified MBs; a wrong-direction drop
 * just mismatches again and the 8-mismatch budget still disables. */
static inline uint64_t ps2_ipu_native_eff_seq(uint64_t seq,
                                              uint64_t phantom_drops) {
    return seq - phantom_drops;
}
/* A queued record is stale once its effective seq is behind the BDEC
 * index (late record for a fallback MB, or post-disable leftovers):
 * it must be dropped, never left blocking the queue front (log wwxf:
 * q=66407 records ~51MB accumulated after OFF because note_bdec only
 * popped seq==idx and peek early-returned while disabled). */
static inline int ps2_ipu_native_rec_stale(uint64_t seq,
                                           uint64_t phantom_drops,
                                           uint64_t bdec_index) {
    return ps2_ipu_native_eff_seq(seq, phantom_drops) < bdec_index;
}
/* Feed gate: once disabled (mismatch budget burned) the worker must
 * stop decoding -- log wwxf serr kept growing 27->52 and decblocks
 * tracked the whole movie after OFF, burning a core against the EE
 * for records nobody consumes. Reset re-enables. */
static inline int ps2_ipu_native_should_feed(int enabled, int disabled) {
    return enabled && !disabled;
}

/* Proven-resync budget (log mkhy c92ca133: served=27970 resync=12
 * mismatch=8 OFF, mm=HDR@64534, dup=0 serr=46): the resync worked
 * -- served grew 5.3k -> 27970 -- but the budget only re-earned at
 * 2000 consecutive clean compares, and the phantom recurs sooner
 * than that late in the movie. Accounting at OFF (idx=64535 =
 * served 27970 + fallback 22523 + compares ~14030 + mismatches 12;
 * initial + 4 re-earns = 10000 compares) leaves ~4000 clean
 * compares interleaved among the final 8 mismatches (~500 per
 * phantom): every resync realigned and pixel-verified, yet the 8
 * accumulated into a permanent OFF. A resync that then passes
 * kResyncProve pixel compares is proven realignment, not decoder
 * divergence: it refunds its budget unit and re-earns SERVE at the
 * same proof (the decoder is already proven by the run's compares;
 * 128 MBs only re-prove alignment, and every served MB still gets
 * the HDR check plus periodic pixel spot-checks). Permanent desync
 * never reaches the proof, so it still burns 8 and disables; a
 * pixel mismatch gets no refund and keeps the strict 2000. */
#define PS2_IPU_NATIVE_COMPARE_FIRST 2000
#define PS2_IPU_NATIVE_RESYNC_PROVE 128
#define PS2_IPU_NATIVE_MISMATCH_BUDGET 8
/* SERVE threshold after a mismatch: short proof only when the HDR
 * resync actually dropped the shifted front record. */
static inline uint64_t ps2_ipu_native_serve_after(int kind, int resynced) {
    return (kind == 1 && resynced) ? PS2_IPU_NATIVE_RESYNC_PROVE
                                   : PS2_IPU_NATIVE_COMPARE_FIRST;
}
/* Budget refund due exactly when the post-resync proof completes. */
static inline int ps2_ipu_native_refund_due(int pending_refund,
                                            uint64_t compared) {
    return pending_refund && compared == PS2_IPU_NATIVE_RESYNC_PROVE;
}

/* Supply modes (ps2_ipu_native_mode): */
#define PS2_IPU_NATIVE_OFF 0     /* disabled (A/B switch or mismatch) */
#define PS2_IPU_NATIVE_COMPARE 1 /* run emulated AND compare with the record */
#define PS2_IPU_NATIVE_SERVE 2   /* use the record, skip the IDCT */

/* Feed video-ES bits [from_bit, to_bit) of base (MSB-first). Called on
 * the EE thread at DMA arrival time (lookahead feed, ps2_ipu_dma_in),
 * only for video bytes. Thread-safe w.r.t. the caller (EE thread only). */
void ps2_ipu_native_feed_bits(const uint8_t *base, uint64_t from_bit, uint64_t to_bit);
/* Mirror committed video-ES bits to the diagnostic tap dump only (no
 * engine feed). Called at IPU command commit time. */
void ps2_ipu_native_tap_dump_bits(const uint8_t *base, uint64_t from_bit, uint64_t to_bit);
/* Quant matrices programmed by the game via SETIQ (raster order, 64
 * bytes each; nonintra=0 intra, 1 non-intra). The worker's decoder
 * cannot trust the ES sequence header here (its load bits are set but
 * no matrix bytes follow before the next start code, so the decoder
 * reads heap garbage); the SETIQ values are the ground truth the IPU
 * dequantizes with. Called at SETIQ commit time (EE thread). */
void ps2_ipu_native_set_quant(int nonintra, const uint8_t *matrix_raster64);
/* Total bits fed to the tap so far (diagnostic; tap-file bit length). */
uint64_t ps2_ipu_native_tap_bits(void);
/* Full IPU reset (IPU_CTRL bit 30): drop all native state. */
void ps2_ipu_native_reset(void);
/* One-line status for the movie-census line (may be empty). */
void ps2_ipu_native_census(char *buf, size_t n);
/* Whether native supply is enabled (A/B switch; see .cpp). */
int ps2_ipu_native_enabled(void);
/* Current supply mode (OFF / COMPARE / SERVE). */
int ps2_ipu_native_mode(void);
/* The record for the current BDEC index, or NULL if none is available
 * (decoder behind, or native off). The pointer stays valid until the
 * next BDEC commit (ps2_ipu_native_note_bdec). */
const ps2_ipu_native_mb *ps2_ipu_native_peek_mb(void);
/* Called at BDEC commit (successful BDEC only): advances the BDEC index
 * and drops the record that was used (or skipped on fallback). */
void ps2_ipu_native_note_bdec(void);
/* Called when a COMPARE mismatch is found: disables native permanently.
 * ps2_ipu.c calls the note_* outcome functions ONLY at BDEC commit: a
 * starved attempt re-runs the whole command (snap_restore), and its
 * zero-padded decode must not count compare/served/mismatch (that
 * double-counted ~80-91 outcomes per run and could burn the 8-mismatch
 * budget on retries of a single BDEC). */
void ps2_ipu_native_note_mismatch(void);
/* Last-mismatch detail for the movie-census line (ps2_log does not reach
 * the Switch log file; the census does). kind: 1=HDR, 2=pixel compare.
 * diff_blk: 0=y 1=cb 2=cr, -1 = none (HDR). Called at BDEC commit,
 * together with ps2_ipu_native_note_mismatch(). */
void ps2_ipu_native_note_mismatch_detail(
    int kind, int bdec_intra, int bdec_cbp, int bdec_field, int qsc,
    int rec_pic_type, int rec_x, int rec_y, int rec_intra, int rec_cbp,
    int rec_field, int diff_blk, int diff_idx, int diff_emu, int diff_rec);
/* Called after a successful COMPARE (memcmp equal). */
void ps2_ipu_native_note_compare_ok(void);
/* rt11 fatia0/PIX: diff de pixel <= PS2_IPU_NATIVE_PIX_TOL_MAX
 * (arredondamento IDCT) nao e divergencia: conta, nao reseta
 * compared, nao queima budget de mismatch, e a saida emulada
 * (correta) segue usada naquele MB. Predicado puro p/ teste host;
 * a constante tambem vive em ps2_ipu_compat.h (ps2_ipu.c nao inclui
 * este header) -- manter os dois valores iguais. */
#ifndef PS2_IPU_NATIVE_PIX_TOL_MAX
#define PS2_IPU_NATIVE_PIX_TOL_MAX 1
#endif
/* rt12: credito limitado por ndiff -- diff<=1 em poucas amostras
 * e arredondamento IDCT; diff<=1 em quase todas (384/MB) e shift
 * sistematico (DC/matriz), nao tolera: mismatch/budget normal. */
#define PS2_IPU_NATIVE_PIX_TOL_NDIFF_MAX 128
static inline int ps2_ipu_native_pix_tolerated_nd(int max_abs_diff,
                                                  int n_diff) {
    return max_abs_diff <= PS2_IPU_NATIVE_PIX_TOL_MAX &&
           n_diff >= 0 && n_diff <= PS2_IPU_NATIVE_PIX_TOL_NDIFF_MAX;
}
static inline int ps2_ipu_native_pix_tolerated(int max_abs_diff) {
    return max_abs_diff <= PS2_IPU_NATIVE_PIX_TOL_MAX;
}
void ps2_ipu_native_note_pix_tol(int max_abs_diff, int n_diff);
/* rt11 fatia0: relogio nomeado (steady_clock monotonico, us) e
 * pictures concluidas pelo worker, p/ o census de filme. */
uint64_t ps2_ipu_stats_now_us(void);
uint64_t ps2_ipu_native_pictures(void);
/* Called when a BDEC is served natively (IDCT skipped). */
void ps2_ipu_native_note_served(void);
/* Called when a BDEC falls back to emulated (no record available). */
void ps2_ipu_native_note_fallback(void);

/* rt69 frente C (cutscene ring, default ATIVO gated): API present.
 * Sem flag: shadow+ring e serve so apos gate provado (90 frames
 * integros). moviedirect.shadow=shadow-only, moviedirect.serve=
 * explicito, moviedirect.off/movienative.off=kill-switch vence. Ver docs/RT69-CUTSCENE-RING.md.
 * poll: 1 = frame YUV420 do ring p/ apresentar (planos validos ate
 * present_done), 0 = nao servindo/starved (guest apresenta, L2).
 * rt70: feed_wanted separa o feed do decoder do supply de MB
 * (OFF padrao); sem ele o ring nunca era alimentado (pushed=0). */
int ps2_movie_direct_feed_wanted(void);
int ps2_movie_direct_poll(const uint8_t **y, const uint8_t **u,
                          const uint8_t **v, uint32_t *w, uint32_t *h,
                          int *is_new);
void ps2_movie_direct_present_done(int ok);
/* Relogio de audio mestre: amostras efetivamente tocadas. */
void ps2_movie_direct_note_audio_samples(uint64_t played, uint32_t rate_hz);

#ifdef __cplusplus
}
#endif

#endif
