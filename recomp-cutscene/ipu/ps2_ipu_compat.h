/* What ps2_ipu.c (from the Ace Combat 5 recompilation) takes from that runtime's headers, for this runtime.
 * Its log and fatal calls are renamed (ps2_log is a namespace here); ps2_ipu_glue.c implements them and the debug
 * hooks, ps2_memory.cpp the DMA side (ps2_dmac_ipu_*). */
#ifndef PS2X_IPU_COMPAT_H
#define PS2X_IPU_COMPAT_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;

#ifndef __cplusplus
/* Only in ps2_ipu.c (C): in C++ ps2_log is the runtime's log namespace. */
#define PS2_ENV(name) (getenv(name) != NULL)
#define ps2_log ps2x_ipu_log
#define ps2_fatal ps2x_ipu_fatal
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ps2_state_put)(void *ud, const char *tag, const void *p, u64 n);

void ps2x_ipu_log(const char *fmt, ...);
void ps2x_ipu_fatal(const char *fmt, ...);
void ps2_dump_trace(const char *why);
void ps2_gs_trx_history(void);

/* DMA side (ps2_memory.cpp): toIPU (channel 4) and fromIPU (channel 3). */
void ps2_dmac_ipu_pull(void);
void ps2_dmac_ipu_drain(void);
void ps2_dmac_ipu_report(u32 *chcr, u32 *madr, u32 *qwc, u32 *tadr);
void ps2_dmac_ipu_history(void);
void ps2_dmac_ipu_out_history(void);

/* ps2_ipu.c */
void ps2_ipu_init(void);
u32 ps2_ipu_read32(u32 addr);
void ps2_ipu_write32(u32 addr, u32 value);
void ps2_ipu_dma_in(const void *qw, u32 n);
void ps2_ipu_dma_out(void *dst, u32 n);
u32 ps2_ipu_in_space(void);
u32 ps2_ipu_out_avail(void);
u32 ps2_ipu_want(void);
u32 ps2_ipu_out_pos(void);
void ps2_ipu_report(void);
void ps2_ipu_census(char *buf, size_t n);
void ps2_ipu_state_save(ps2_state_put put, void *ud);

/* ps2_ipu_native.cpp (v15 M2): native MPEG-2 decode, fed by the consumed-
 * stream tap in ps2_ipu.c. */
typedef struct {
    int16_t y[256];
    int16_t cb[64], cr[64];
    int intra;
    int cbp;
    int field_dct;
    uint64_t seq;
    int pic_type;
    int mb_x, mb_y;
    int pic_index;
} ps2_ipu_native_mb;
#define PS2_IPU_NATIVE_OFF 0
#define PS2_IPU_NATIVE_COMPARE 1
#define PS2_IPU_NATIVE_SERVE 2
void ps2_ipu_native_feed_bits(const u8 *base, u64 from_bit, u64 to_bit);
void ps2_ipu_native_tap_dump_bits(const u8 *base, u64 from_bit, u64 to_bit);
void ps2_ipu_native_set_quant(int nonintra, const u8 *matrix_raster64);
u64 ps2_ipu_native_tap_bits(void);
void ps2_ipu_native_reset(void);
void ps2_ipu_native_census(char *buf, size_t n);
int ps2_ipu_native_enabled(void);
/* rt70: 1 = alimentar o worker decoder com o stream DMA (supply
 * de MB OU shadow do decoder OU ring do filme, sem feed morto).
 * ps2_ipu_native_enabled() sozinho gateia o supply de MB. */
int ps2_movie_direct_feed_wanted(void);
int ps2_ipu_native_mode(void);
const ps2_ipu_native_mb *ps2_ipu_native_peek_mb(void);
void ps2_ipu_native_note_bdec(void);
void ps2_ipu_native_note_mismatch(void);
void ps2_ipu_native_note_mismatch_detail(
    int kind, int bdec_intra, int bdec_cbp, int bdec_field, int qsc,
    int rec_pic_type, int rec_x, int rec_y, int rec_intra, int rec_cbp,
    int rec_field, int diff_blk, int diff_idx, int diff_emu, int diff_rec);
void ps2_ipu_native_note_compare_ok(void);
void ps2_ipu_native_note_served(void);
void ps2_ipu_native_note_fallback(void);
/* rt11 fatia0/PIX: tolerancia do compare de pixel. Diff maximo de
 * +-PS2_IPU_NATIVE_PIX_TOL_MAX niveis = arredondamento de IDCT entre
 * o emulado e o nativo (DESIGN 24/12: +-1 LSB esperado), nao
 * divergencia: o MB usa a saida emulada, o nativo nao morre nem
 * ganha credito de compare limpo, e o contador pix_tol do census
 * mostra quantos MBs foram tolerados (com max/ndiff). Subir a
 * tolerancia = mudar esta constante; acima dela o mismatch segue
 * o caminho antigo (budget de 8, fallback emulado intacto). */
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
/* rt11 fatia0: relogio nomeado das estatisticas (steady_clock
 * monotonico, us) e pictures concluidas pelo worker nativo, p/ o
 * resumo shown/dropped do census. */
uint64_t ps2_ipu_stats_now_us(void);
uint64_t ps2_ipu_native_pictures(void);

#ifdef __cplusplus
}
#endif

#endif
