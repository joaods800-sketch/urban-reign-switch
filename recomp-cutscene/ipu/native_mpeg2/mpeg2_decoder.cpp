#include "mpeg2_decoder.h"

#include "bit_reader.h"
#include "idct.h"
#include "mpeg2_tables.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace gt3r::video {

namespace {

constexpr size_t kNone = size_t(-1);
constexpr size_t kUnitPad = 16; // zero bytes after each unit so BitReader can over-read
constexpr size_t kCompactThreshold = 256 * 1024;

// Start codes (the byte after 00 00 01).
constexpr u8 kPictureStart = 0x00;
constexpr u8 kSliceFirst = 0x01;
constexpr u8 kSliceLast = 0xAF;
constexpr u8 kSequenceHeader = 0xB3;
constexpr u8 kExtension = 0xB5;
constexpr u8 kSequenceEnd = 0xB7;
constexpr u8 kGroupStart = 0xB8;

enum PictureType { kI = 1, kP = 2, kB = 3 };

constexpr double kFrameRates[16] = {0, 24000.0 / 1001, 24, 25, 30000.0 / 1001, 30, 50, 60000.0 / 1001, 60,
                                    0, 0, 0, 0, 0, 0, 0};

inline u8 clamp255(int v) { return u8(v < 0 ? 0 : v > 255 ? 255 : v); }

/* rt12: TEMP-DIAG fprintf so com PS2_IPU_TEMP_DIAG=1. */
inline bool ipu_temp_diag() {
    static int on = -1;
    if (on < 0) {
        const char* e = std::getenv("PS2_IPU_TEMP_DIAG");
        on = (e && e[0] == '1' && !e[1]) ? 1 : 0;
    }
    return on != 0;
}

// A reference or B picture at the coded size (multiple of 16).
struct Picture {
    int w = 0, h = 0; // luma coded size
    std::vector<u8> y, u, v;
    s64 pts = -1;
    char type = '?';

    void alloc(int width, int height) {
        w = width;
        h = height;
        y.assign(size_t(w) * h, 16);
        u.assign(size_t(w / 2) * (h / 2), 128);
        v.assign(size_t(w / 2) * (h / 2), 128);
    }
};

// Half-pel motion compensation of a w x h block. `src` points at the integer
// sample position in the reference; `avg` averages into dst (bidirectional).
template <int HX, int HY, bool AVG>
void mc_block(const u8* src, u8* dst, int stride, int w, int h) {
    for (int r = 0; r < h; ++r, src += stride, dst += stride) {
        for (int c = 0; c < w; ++c) {
            int p;
            if constexpr (!HX && !HY) p = src[c];
            else if constexpr (HX && !HY) p = (src[c] + src[c + 1] + 1) >> 1;
            else if constexpr (!HX && HY) p = (src[c] + src[c + stride] + 1) >> 1;
            else p = (src[c] + src[c + 1] + src[c + stride] + src[c + stride + 1] + 2) >> 2;
            if constexpr (AVG) dst[c] = u8((dst[c] + p + 1) >> 1);
            else dst[c] = u8(p);
        }
    }
}

using McFn = void (*)(const u8*, u8*, int, int, int);
constexpr McFn kMc[2][4] = {
    {mc_block<0, 0, false>, mc_block<1, 0, false>, mc_block<0, 1, false>, mc_block<1, 1, false>},
    {mc_block<0, 0, true>, mc_block<1, 0, true>, mc_block<0, 1, true>, mc_block<1, 1, true>},
};

// Predicts the block at (x, y) of a plane from `ref` displaced by the vector
// (mvx, mvy) in half-sample units. Vectors that leave the picture (illegal
// in MPEG-2) are clamped instead of reading out of bounds.
void predict_plane(const u8* ref, u8* dst, int stride, int plane_h, int x, int y, int mvx, int mvy, int w, int h,
                   bool avg) {
    int hx = mvx & 1, hy = mvy & 1;
    int sx = std::clamp(x + (mvx >> 1), 0, stride - w - hx);
    int sy = std::clamp(y + (mvy >> 1), 0, plane_h - h - hy);
    kMc[avg][hx | (hy << 1)](ref + size_t(sy) * stride + sx, dst + size_t(y) * stride + x, stride, w, h);
}

} // namespace

// blk is deliberately alignas(16); MSVC warns (C4324) about the padding that implies.
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
struct Mpeg2Decoder::Impl {
    explicit Impl(Mpeg2Decoder& owner) : d(owner) {
        std::memcpy(intra_q, kDefaultIntraMatrix, 64);
        std::memset(nonintra_q, 16, 64);
    }

    Mpeg2Decoder& d;

    // --- elementary stream assembly -----------------------------------------
    // v15 M2 (Urban Reign): the consumed-stream tap concatenates video-ES
    // bits across IPU command boundaries at BIT granularity (a CSC boundary
    // can fall mid-byte, and the FDEC wait-loop skips shift the stream by
    // a few bits per picture). Start codes therefore land at ARBITRARY bit
    // offsets, not byte boundaries, so the start-code search below is
    // bit-granular. (On GT3's own PSS files the ES is byte-aligned, so a
    // byte scan works there; the bit scan is a superset — it finds
    // byte-aligned codes too.) `scan`/`unit` are BIT positions into `es`;
    // `es_base` stays a BYTE offset (pts marks are byte-based).
    // Alignment gate: within one picture, every start code sits at the
    // SAME bit offset mod 8 (the game's per-picture consumption is
    // byte-aligned; only the picture boundary drifts). The raw 24-bit
    // pattern 00 00 01 also occurs inside slice payloads at other
    // alignments (false slice starts — they truncate slice 28 and invent
    // phantom macroblocks), so slice codes are accepted only when their
    // bit offset matches the current picture start's alignment.
    // `pic_align` is the bit offset mod 8 of the current picture's start
    // code; slice codes must match it. (Stored as a bare alignment, not a
    // position, so stream compaction in compact() cannot invalidate it.)
    int pic_align = 0;
    bool have_pic_align = false;
    Bytes es;
    u64 es_base = 0;   // absolute stream offset of es[0], in bytes
    size_t scan = 0;   // next BIT position to search for a start code
    size_t unit = kNone; // BIT position of the current (incomplete) unit's start code
    struct PtsMark {
        u64 offset;
        s64 pts;
    };
    std::deque<PtsMark> marks;
    Bytes unit_buf;

    // --- sequence state ------------------------------------------------------
    bool have_seq = false;
    bool mpeg2 = false; // sequence extension seen
    int width = 0, height = 0, mb_w = 0, mb_h = 0;
    u8 intra_q[64];    // raster order
    u8 nonintra_q[64];
    // v15 M2 lookahead: host-provided quant matrices (SETIQ). When true,
    // the ES sequence-header / quant-extension matrix loads are ignored:
    // this stream's header claims custom matrices but carries no matrix
    // bytes, so the decoder's own parse reads heap garbage.
    bool quant_host = false;

    // --- picture state -------------------------------------------------------
    bool in_picture = false, started = false, decode_this = false, have_pic_ext = false;
    int pic_type = 0;
    int f_code[2][2] = {{1, 1}, {1, 1}};
    int dc_precision = 0, pic_structure = 3;
    bool frame_pred_frame_dct = true, concealment = false, q_scale_type = false, intra_vlc = false,
         alternate_scan = false;
    s64 pic_pts = -1;
    bool closed_gop = false, drop_leading_b = false;

    Picture pics[3];
    int fwd = -1, bwd = -1, cur = -1;
    bool bwd_emitted = true;
    s64 last_out_pts = -1;
    u32 out_index = 0;

    // --- slice state ---------------------------------------------------------
    int qscale = 2;
    int dc_pred[3] = {};
    int pmv[2][2] = {};  // [s][t] (frame vectors: one predictor per direction)
    int last_flags = 0;
    int last_mv[2][2] = {};
    // v15 M2 lookahead: incremental (partial-slice) decode state. The
    // worker is fed only ~128 B ahead of the EE (the IPU input FIFO),
    // far less than a slice (~1080 B), so a slice's records would only
    // appear after the EE already BDEC'd its MBs. The slice MB loop is
    // therefore resumable: it emits each MB's record as soon as that MB's
    // bits arrived and remembers where it stopped; the next push (or the
    // unit's completion) resumes mid-slice. Only used in records-only
    // mode (the worker); the full path is unchanged.
    bool slice_active_ = false; // a slice unit is open (header parsed)
    int slice_code_ = -1;       // start code of the open slice (mb_y + 1)
    size_t slice_bitpos_ = 0;   // BitReader position (payload bits) of next MB
    int slice_mb_x_ = -1;
    int slice_mb_y_ = 0;
    bool slice_first_ = true;
    // Record emission suppression: a partial attempt parses an MB
    // speculatively; its record is emitted only once the MB is confirmed
    // complete (all its bits within the available range).
    bool rec_suppress_ = false;
    alignas(16) s16 blk[64];

    // v15 M2: per-MB IDCT record for the native BDEC supply (see the
    // header). Assembled block by block as the MB decodes; emitted by
    // macroblock() for with-blocks MBs only.
    MbRecord rec_;
    MbRecordFn rec_fn_ = nullptr;
    void* rec_ctx_ = nullptr;
    // v15 M2: records-only mode (skip MC + picture output; see header).
    bool records_only_ = false;

    // Copy one IDCT block into the record, donor put_luma layout for luma
    // (field-aware), raster order for chroma — exactly decode_macroblock's
    // put_luma / memcpy in ps2_ipu.c.
    void rec_put_block(int b, bool field_dct) {
        if (b < 4) {
            for (int r = 0; r < 8; ++r)
                for (int c = 0; c < 8; ++c) {
                    int x = (b & 1) * 8 + c;
                    int line = field_dct ? (r * 2 + (b >> 1)) : ((b >> 1) * 8 + r);
                    rec_.y[line * 16 + x] = blk[r * 8 + c];
                }
        } else if (b == 4) {
            std::memcpy(rec_.cb, blk, sizeof(rec_.cb));
        } else {
            std::memcpy(rec_.cr, blk, sizeof(rec_.cr));
        }
    }

    // Emit the assembled record for the MB that just decoded (with-blocks
    // only; motion-only MBs have no blocks and no BDEC). When
    // rec_suppress_ is set (speculative partial-slice parse), the record
    // fields are filled in but the callback is NOT invoked; the caller
    // invokes it via rec_emit_manual() once the MB is confirmed complete.
    void rec_emit(bool intra, int cbp, bool field_dct) {
        rec_.intra = intra;
        rec_.cbp = cbp;
        rec_.field_dct = field_dct;
        rec_.pic_type = " IPB"[pic_type];
        rec_.pic_index = pic_index_;
        rec_.mb_x = slice_mb_x_;
        rec_.mb_y = slice_mb_y_;
        if (!rec_fn_ || rec_suppress_) return;
        rec_fn_(rec_, rec_ctx_);
    }
    void rec_emit_manual() {
        if (rec_fn_) rec_fn_(rec_, rec_ctx_);
    }

    // ======================================================================
    void push(const u8* data, size_t len, s64 pts) {
        if (pts >= 0) marks.push_back({es_base + es.size(), pts});
        es.insert(es.end(), data, data + len);
        process(false);
    }

    // Read k bits starting at bit position b (MSB-first, zero-padded past
    // the end of the stream). k <= 32.
    /* rt12: janela de bits via load de 8 bytes (era bit a bit:
     * 24 iteracoes por posicao do scan). Mesmo valor, zero-pad
     * alem do fim. k <= 32. */
    u32 es_bits(size_t b, int k) const {
        const size_t byte0 = b >> 3;
        const unsigned sh = unsigned(b & 7);
        u64 v = 0;
        for (int j = 0; j < 8; ++j) {
            const size_t idx = byte0 + size_t(j);
            v = (v << 8) | (idx < es.size() ? es[idx] : u8(0));
        }
        v <<= sh;
        return u32(v >> (64 - k));
    }
    /* rt12 scan byte-wise exato: proximo candidato a start code
     * a partir da janela w=bits[i..i+32). Padrao exige 23 bits
     * zero + bit 1 na posicao +23. Primeiro bit setado p de w:
     * p<23 -> todo inicio em (i,i+p] inclui esse 1 nos 23 zeros,
     * pula p+1; p>23 -> inicio i+p-23 e o primeiro possivel.
     * Mesma sequencia de aceitacao do scan bit a bit. */
    static size_t scan_skip(u32 w) {
        if ((w >> 8) == 1u) return 0;  // candidato aqui
        if (w == 0) return 9;          // 32 zeros: 1o possivel e +9
        // (bit +32 desconhecido; inicios <+9 tem bit+23 zero)
        const int p = __builtin_clz(w);  // primeiro bit setado
        return p < 23 ? size_t(p + 1) : size_t(p - 23);
    }

    void process(bool eof) {
        const size_t nbits = es.size() * 8;
        size_t i = scan;
        // Find 00 00 01 xx at any bit offset. Slice codes (0x01..0xAF) are
        // accepted only at the current picture's alignment (see pic_align
        // above); picture/system codes are accepted at any alignment.
        while (i + 32 <= nbits) {
            const size_t skip = scan_skip(es_bits(i, 32));
            if (skip) { i += skip; continue; }
            u8 code = (u8)es_bits(i + 24, 8);
            bool slice = code >= kSliceFirst && code <= kSliceLast;
            int need = have_pic_align ? pic_align : 0;
            if (slice && (int)(i % 8) != need) {
                ++i; // false slice start inside payload data; ignore it
                continue;
            }
            if (unit != kNone) handle_unit(unit, i);
            if (code == kPictureStart) { pic_align = (int)(i % 8); have_pic_align = true; }
            unit = i;
            i += 32;
        }
        scan = i;
        // v15 M2 lookahead: incremental slice decode (records-only mode).
        // The current incomplete slice unit's MBs are decoded as soon as
        // their bits arrived (decode_slice_partial); the MB loop resumes
        // on the next push or at the unit's completion.
        if (!eof && records_only_) decode_slice_partial();
        if (eof) {
            if (unit != kNone) handle_unit(unit, nbits);
            unit = kNone;
            scan = nbits;
        }
        compact();
    }

    void compact() {
        size_t keep_from_bit = unit != kNone ? unit : scan;
        size_t keep_from = keep_from_bit / 8; // whole bytes below the unit start
        if (keep_from < kCompactThreshold) return;
        /* TEMP-DIAG gate6: log compactions (suspect: first compact at ~256KB
         * lands right before picture 10, where slice 1 restarts). */
        if (ipu_temp_diag()) fprintf(stderr, "[ipu] NATIVE COMPACT keep=%zu es=%zu unit=%zu scan=%zu\n",
                keep_from, es.size(), unit, scan);
        es.erase(es.begin(), es.begin() + std::ptrdiff_t(keep_from));
        es_base += keep_from;
        scan -= keep_from * 8;
        if (unit != kNone) unit -= keep_from * 8;
    }

    // Re-pack the unit payload bits [begin+32, end) MSB-first into
    // unit_buf (byte-aligned, zero-padded). Returns the payload byte
    // length. Used by handle_unit (complete units) and by the incremental
    // slice decode (available prefix).
    size_t build_unit_buf(size_t begin, size_t end) {
        size_t from = begin + 32;
        size_t nbits = end - from;
        size_t len = (nbits + 7) / 8;
        size_t byte0 = from >> 3;
        unsigned sh = (unsigned)(from & 7);
        size_t j;
        unit_buf.assign(len + kUnitPad, 0);
        for (j = 0; j < len; j++) {
            u8 hi = (byte0 + j < es.size()) ? es[byte0 + j] : 0;
            u8 lo = (byte0 + j + 1 < es.size()) ? es[byte0 + j + 1] : 0;
            unit_buf[j] = sh ? (u8)((hi << sh) | (lo >> (8 - sh))) : hi;
        }
        return len;
    }

    void handle_unit(size_t begin, size_t end) {
        // begin/end are BIT positions of start codes. The unit payload is
        // the bits [begin+32, end), re-packed MSB-first into a fresh
        // byte-aligned buffer (the decoders below read byte-aligned data).
        if (end < begin + 32) return;
        u8 code = (u8)es_bits(begin + 24, 8);
        size_t len = build_unit_buf(begin, end);
        const u8* p = unit_buf.data();
        try {
            if (code >= kSliceFirst && code <= kSliceLast) {
                if (!in_picture) return;
                if (!started) begin_picture();
                if (!decode_this) return;
                ++d.stats_.slices;
                try {
                    decode_slice(code, p, len);
                } catch (const FormatError& e) {
                    ++d.stats_.slice_errors;
                }
                return;
            }
            switch (code) {
            case kPictureStart: {
                finish_picture();
                u64 abs = es_base + begin / 8; // begin is a bit position
                s64 pts = -1;
                while (!marks.empty() && marks.front().offset <= abs) {
                    pts = marks.front().pts;
                    marks.pop_front();
                }
                picture_header(p, len, pts);
                break;
            }
            case kSequenceHeader:
                finish_picture();
                sequence_header(p, len);
                break;
            case kExtension:
                extension(p, len);
                break;
            case kGroupStart: {
                finish_picture();
                BitReader br(p, len);
                br.skip(25); // time code
                closed_gop = br.get1();
                bool broken_link = br.get1();
                if (broken_link) drop_leading_b = true;
                break;
            }
            case kSequenceEnd:
                finish_picture();
                emit_pending_reference();
                break;
            default: // user data, reserved codes, stray system start codes
                break;
            }
        } catch (const FormatError&) {
            // Corrupt header: drop the current picture and resynchronise on the next header.
            in_picture = false;
            ++d.stats_.skipped_pictures;
        }
    }

    // ======================================================================
    void sequence_header(const u8* p, size_t len) {
        BitReader br(p, len);
        int w = int(br.get(12)), h = int(br.get(12));
        int aspect = int(br.get(4)), frc = int(br.get(4));
        u32 rate = br.get(18);
        br.skip(1 + 10 + 1); // marker, vbv_buffer_size, constrained_parameters_flag
        if (!quant_host && br.get1())
            for (int i = 0; i < 64; ++i) intra_q[kZigzagScan[i]] = u8(br.get(8));
        else if (!quant_host)
            std::memcpy(intra_q, kDefaultIntraMatrix, 64);
        else
            br.get1(); // consume the load bit; host matrices win
        if (!quant_host && br.get1())
            for (int i = 0; i < 64; ++i) nonintra_q[kZigzagScan[i]] = u8(br.get(8));
        else if (!quant_host)
            std::memset(nonintra_q, 16, 64);
        else
            br.get1(); // consume the load bit; host matrices win
        if (w == 0 || h == 0) throw FormatError("MPEG-2: zero picture size");
        set_size(w, h);
        SequenceInfo& s = d.seq_;
        s.valid = true;
        s.aspect_code = aspect;
        s.frame_rate_code = frc;
        s.frame_rate = kFrameRates[frc];
        s.bit_rate = rate * 400;
        have_seq = true;
        mpeg2 = false; // until a sequence extension follows
    }

    void set_size(int w, int h) {
        if (w == width && h == height) return;
        width = w;
        height = h;
        mb_w = (w + 15) / 16;
        mb_h = (h + 15) / 16;
        for (Picture& pic : pics) pic.alloc(mb_w * 16, mb_h * 16);
        fwd = bwd = -1;
        bwd_emitted = true;
        d.seq_.width = w;
        d.seq_.height = h;
    }

    void extension(const u8* p, size_t len) {
        BitReader br(p, len);
        int id = int(br.get(4));
        if (id == 1) { // sequence extension
            SequenceInfo& s = d.seq_;
            s.profile_level = int(br.get(8));
            s.progressive = br.get1();
            s.chroma_format = int(br.get(2));
            int hext = int(br.get(2)), vext = int(br.get(2));
            u32 rate_ext = br.get(12);
            br.skip(1 + 8 + 1); // marker, vbv ext, low_delay
            int frn = int(br.get(2)), frd = int(br.get(5));
            if (s.chroma_format != 1) throw FormatError("MPEG-2: only 4:2:0 is supported");
            if (hext || vext) set_size(width + (hext << 12), height + (vext << 12));
            s.bit_rate += (rate_ext << 18) * 400;
            if (s.frame_rate > 0) s.frame_rate = s.frame_rate * (frn + 1) / (frd + 1);
            mpeg2 = true;
        } else if (id == 3) { // quant matrix extension (chroma matrices unused in 4:2:0)
            // v15 M2 lookahead: host matrices (SETIQ) win; still consume
            // the load bits (and skip the matrix bytes) so the bit
            // position stays valid for the fields that follow.
            if (br.get1()) {
                if (!quant_host)
                    for (int i = 0; i < 64; ++i) intra_q[kZigzagScan[i]] = u8(br.get(8));
                else
                    br.skip(64 * 8);
            }
            if (br.get1()) {
                if (!quant_host)
                    for (int i = 0; i < 64; ++i) nonintra_q[kZigzagScan[i]] = u8(br.get(8));
                else
                    br.skip(64 * 8);
            }
        } else if (id == 8 && in_picture) { // picture coding extension
            f_code[0][0] = int(br.get(4));
            f_code[0][1] = int(br.get(4));
            f_code[1][0] = int(br.get(4));
            f_code[1][1] = int(br.get(4));
            dc_precision = int(br.get(2));
            pic_structure = int(br.get(2));
            br.skip(1); // top_field_first
            frame_pred_frame_dct = br.get1();
            concealment = br.get1();
            q_scale_type = br.get1();
            intra_vlc = br.get1();
            alternate_scan = br.get1();
            have_pic_ext = true;
        }
    }

    int pic_index_ = -1; // increments per picture header (record tagging)
    void picture_header(const u8* p, size_t len, s64 pts) {
        BitReader br(p, len);
        br.skip(10); // temporal_reference
        pic_type = int(br.get(3));
        ++pic_index_;
        in_picture = true;
        started = false;
        decode_this = false;
        have_pic_ext = false;
        pic_pts = pts;
    }

    // Called on the first slice of a picture, once all extensions are known.
    void begin_picture() {
        started = true;
        decode_this = false;
        bool ok = have_seq && mpeg2 && have_pic_ext && pic_structure == 3 &&
                  (pic_type == kI || pic_type == kP || pic_type == kB);
        if (ok && pic_type == kP && bwd < 0) ok = false; // no reference yet
        if (ok && pic_type == kB) {
            if (bwd < 0 || drop_leading_b) ok = false;
            else if (fwd < 0 && !closed_gop) ok = false;
        }
        if (!ok) {
            ++d.stats_.skipped_pictures;
            return;
        }
        cur = 0;
        while (cur == fwd || cur == bwd) ++cur;
        Picture& pic = pics[cur];
        pic.pts = pic_pts;
        pic.type = " IPB"[pic_type];
        decode_this = true;
    }

    void finish_picture() {
        if (!in_picture) return;
        in_picture = false;
        /* TEMP-DIAG gate7: log slice-state clears (find the slice-1 restart). */
        if (ipu_temp_diag()) fprintf(stderr, "[ipu] NATIVE FINISH_PIC slice_active=%d code_=%d bitpos=%zu\n",
                slice_active_ ? 1 : 0, slice_code_, slice_bitpos_);
        slice_active_ = false; // v15 M2 lookahead: slice state is per-picture
        if (!started || !decode_this) return;
        ++d.stats_.pictures;
        if (pic_type == kB) {
            if (!records_only_) emit(cur); // v15 M2: no frames in records-only mode
        } else {
            if (!records_only_) emit_pending_reference();
            fwd = bwd;
            bwd = cur;
            bwd_emitted = false;
            if (pic_type == kP) drop_leading_b = false;
        }
    }

    void emit_pending_reference() {
        if (bwd >= 0 && !bwd_emitted) {
            emit(bwd);
            bwd_emitted = true;
        }
    }

    void emit(int idx) {
        const Picture& pic = pics[idx];
        Frame f;
        if (!d.spare_.empty()) {
            f = std::move(d.spare_.back());
            d.spare_.pop_back();
        }
        f.width = width;
        f.height = height;
        int cw = f.chroma_width(), ch = f.chroma_height();
        f.y.resize(size_t(width) * height);
        f.u.resize(size_t(cw) * ch);
        f.v.resize(size_t(cw) * ch);
        for (int r = 0; r < height; ++r) std::memcpy(&f.y[size_t(r) * width], &pic.y[size_t(r) * pic.w], width);
        for (int r = 0; r < ch; ++r) {
            std::memcpy(&f.u[size_t(r) * cw], &pic.u[size_t(r) * (pic.w / 2)], cw);
            std::memcpy(&f.v[size_t(r) * cw], &pic.v[size_t(r) * (pic.w / 2)], cw);
        }
        s64 period = d.seq_.frame_rate > 0 ? s64(90000.0 / d.seq_.frame_rate + 0.5) : 3003;
        if (pic.pts >= 0) f.pts = pic.pts;
        else f.pts = last_out_pts >= 0 ? last_out_pts + period : 0;
        last_out_pts = f.pts;
        f.type = pic.type;
        f.index = out_index++;
        d.out_.push_back(std::move(f));
        ++d.stats_.output;
    }

    // ======================================================================
    int quant_scale(u32 code) const {
        if (code == 0) throw FormatError("MPEG-2: zero quantiser_scale_code");
        return q_scale_type ? kNonLinearQuantScale[code] : int(code) * 2;
    }

    void reset_dc() { dc_pred[0] = dc_pred[1] = dc_pred[2] = 1 << (dc_precision + 7); }
    void reset_pmv() { std::memset(pmv, 0, sizeof(pmv)); }

    static int read_vlc(BitReader& br, const VlcTable& t) {
        const VlcEntry& e = t.lut[br.peek(t.bits)];
        if (!e.len) throw FormatError("MPEG-2: invalid VLC");
        br.skip(e.len);
        return e.value;
    }

    // Slice header, parsed once when a slice unit opens (partial or
    // full). Returns false if the header itself runs past the available
    // bits (too few payload bytes arrived yet); the caller retries on the
    // next push. Throws FormatError on a genuinely invalid header.
    bool begin_slice(int code, const u8* p, size_t len, size_t avail_bits) {
        // v15 M2 lookahead: RE-OPEN GUARD (phantom-record fix). A slice
        // whose MBs were already decoded must never be re-opened: a failed
        // final decode (SLICE_THROW, e.g. a false start code cutting the
        // slice short) + a spurious picture end can re-run begin_slice
        // for the same slice, and resetting slice_bitpos_/slice_mb_x_
        // re-emits the already-queued MBs as duplicates, shifting the
        // record queue by +N (the HDR mismatch + milestone divergence).
        // Resume it instead: the header, qscale and prediction state are
        // already the slice's own. Safe: within a picture slices open in
        // order 1..28, so slice_code_==code with MBs decoded only happens
        // on a re-open, never on a genuine new slice (whose code differs
        // from the previous slice's). A begin_slice that failed (header
        // incomplete) leaves slice_code_ untouched, so retries still run.
        if (slice_code_ == code && slice_mb_x_ >= 0) {
            slice_active_ = true;
            return true;
        }
        /* TEMP-DIAG gate6: log every slice open (find the slice-1 restart). */
        if (ipu_temp_diag()) fprintf(stderr, "[ipu] NATIVE BEGIN_SLICE code=%d active=%d code_=%d bitpos=%zu\n",
                code, slice_active_ ? 1 : 0, slice_code_, slice_bitpos_);
        BitReader br(p, len);
        int mb_y = code - 1;
        if (height > 2800) mb_y += int(br.get(3)) << 7;
        if (mb_y >= mb_h) throw FormatError("MPEG-2: slice below picture");
        qscale = quant_scale(br.get(5));
        if (br.peek(1)) { // intra_slice_flag, intra_slice, reserved, extra information
            br.skip(9);
            while (br.get1()) br.skip(8);
        } else {
            br.skip(1);
        }
        if (br.position() > avail_bits) return false; // header not fully here yet
        reset_dc();
        reset_pmv();
        last_flags = 0;
        slice_code_ = code;
        slice_mb_x_ = -1;
        slice_mb_y_ = mb_y;
        slice_first_ = true;
        slice_bitpos_ = (size_t)br.position();
        slice_active_ = true;
        return true;
    }

    // Resumable MB loop for one slice. Parses MBs starting at
    // slice_bitpos_ from the payload bytes (p, len); avail_bits is the
    // number of TRUE payload bits (the re-packed buffer may round up to
    // whole bytes, and the padding past avail_bits is zeros). Each MB is
    // parsed speculatively (record emission suppressed) and only emitted
    // once its bits are confirmed within the available range; an MB that
    // runs past the available bits (or throws) is rolled back and the
    // loop stops, resuming on the next push (partial) or at unit
    // completion (final). final=true: a throw is re-raised (existing
    // full-slice behaviour: slice error); final=false: any throw just
    // stops the attempt.
    void decode_slice_mbs(const u8* p, size_t len, size_t avail_bits, bool final) {
        BitReader br(p, len);
        br.skip((int)slice_bitpos_);
        const VlcTable& mba = vlc_mb_address_increment();
        for (;;) {
            // v15 M2 (Urban Reign): stop BEFORE reading the next MB when
            // the following bits are a start code (or zero padding up to
            // it). The stock loop read the mba increment first and only
            // checked for the start code after decoding an MB, so trailing
            // zero padding was read as escape/stuffing codewords: the
            // increment ran past the row end ("macroblock past row end" on
            // slice 28 of every picture) and phantom MBs were counted.
            // Real MB data never has 23 leading zero bits at an MB
            // boundary (the longest codeword run is escape + a codeword,
            // < 23 zeros), so this check cannot cut a real MB short.
            if (br.peek(23) == 0) break;
            // Snapshot the MB-level state; the increment, the skipped MBs
            // and the MB parse below all mutate it, and an MB that turns
            // out incomplete must leave no trace.
            int s_dc[3] = {dc_pred[0], dc_pred[1], dc_pred[2]};
            int s_pmv[2][2] = {{pmv[0][0], pmv[0][1]}, {pmv[1][0], pmv[1][1]}};
            int s_flags = last_flags;
            int s_mv[2][2] = {{last_mv[0][0], last_mv[0][1]}, {last_mv[1][0], last_mv[1][1]}};
            int s_qscale = qscale;
            int s_mb_x = slice_mb_x_;
            bool s_first = slice_first_;
            int inc = 0;
            // v15 M2: trailing bits after the last MB of a slice (the game
            // FDEC-skips them; they do not parse as a valid increment) end
            // the slice, they do not corrupt it. An invalid VLC here ends
            // the slice cleanly instead of failing it (the game stops at
            // the row end the same way). REMOVE-before-delivery note: this
            // is the shipped behaviour, not a diagnostic.
            bool bad_inc = false;
            try {
                for (;;) {
                    int v = read_vlc(br, mba);
                    if (v == kMbaEscape) inc += 33;
                    else if (v != kMbaStuffing) {
                        inc += v;
                        break;
                    }
                    if (br.exhausted()) throw FormatError("MPEG-2: slice overrun");
                }
            } catch (const FormatError&) {
                bad_inc = true;
            }
            if (bad_inc) break;
            // The increment itself must fit in the available bits, or the
            // skipped-MB accounting that follows is unreliable.
            if (br.position() > avail_bits) break;
            if (slice_first_) {
                slice_mb_x_ = inc - 1;
                slice_first_ = false;
            } else {
                for (int k = 1; k < inc; ++k)
                    if (slice_mb_x_ + k < mb_w) skipped_macroblock(slice_mb_x_ + k, slice_mb_y_);
                slice_mb_x_ += inc;
            }
            // v15 M2: an increment that runs past the row end ends the
            // slice (the game stops there too); it is not a decode error.
            if (slice_mb_x_ >= mb_w) break;
            // Parse the MB speculatively (no record emission yet).
            rec_suppress_ = true;
            bool threw = false;
            try {
                macroblock(br, slice_mb_x_, slice_mb_y_);
            } catch (const FormatError&) {
                threw = true;
            }
            rec_suppress_ = false;
            if (threw || br.position() > avail_bits) {
                // Incomplete (or corrupt) MB: roll the state back and
                // stop; the next push (or the unit completion) retries it.
                dc_pred[0] = s_dc[0]; dc_pred[1] = s_dc[1]; dc_pred[2] = s_dc[2];
                pmv[0][0] = s_pmv[0][0]; pmv[0][1] = s_pmv[0][1];
                pmv[1][0] = s_pmv[1][0]; pmv[1][1] = s_pmv[1][1];
                last_flags = s_flags;
                last_mv[0][0] = s_mv[0][0]; last_mv[0][1] = s_mv[0][1];
                last_mv[1][0] = s_mv[1][0]; last_mv[1][1] = s_mv[1][1];
                qscale = s_qscale;
                slice_mb_x_ = s_mb_x;
                slice_first_ = s_first;
                if (threw && final) throw FormatError("MPEG-2: slice error");
                break;
            }
            // Complete MB: emit its record (with-blocks only) and count it.
            if (last_flags & (kMbPattern | kMbIntra)) {
                rec_emit_manual();
                ++d.stats_.coded_mbs_blocks;
            }
            ++d.stats_.coded_mbs; // v15 M2: one coded MB decoded
            slice_bitpos_ = (size_t)br.position();
            if (br.exhausted()) {
                if (br.bits_left() < 0) {
                    if (final) throw FormatError("MPEG-2: slice overrun");
                    break;
                }
                break;
            }
            if (br.peek(23) == 0) break; // next start code / stuffing
        }
    }

    // Full-slice entry point (called from handle_unit when the unit
    // completes): resumes the MB loop from where the partial attempts
    // left off, or parses the header first if this slice was never
    // attempted. A slice whose header never arrived intact decodes
    // nothing (as before: the loop would break immediately).
    void decode_slice(int code, const u8* p, size_t len) {
        size_t avail_bits = (size_t)len * 8;
        if (!slice_active_ || slice_code_ != code) {
            if (!begin_slice(code, p, len, avail_bits)) {
                slice_active_ = false;
                return;
            }
        }
        try {
            decode_slice_mbs(p, len, avail_bits, /*final=*/true);
        } catch (...) {
            if (ipu_temp_diag()) fprintf(stderr, "[ipu] NATIVE SLICE_THROW code=%d bitpos=%zu\n", code, slice_bitpos_);
            slice_active_ = false;
            throw;
        }
        /* TEMP-DIAG gate7: log final-decode completion (slice_active_ cleared). */
        if (ipu_temp_diag()) fprintf(stderr, "[ipu] NATIVE SLICE_DONE code=%d bitpos=%zu\n", code, slice_bitpos_);
        slice_active_ = false;
    }

    // Incremental decode of the current incomplete slice unit
    // (records-only mode). Called from process() when new bytes arrive.
    // Never throws: a truncated/corrupt partial attempt just stops and
    // waits for more bytes (the unit's completion re-tries it).
    void decode_slice_partial() {
        if (unit == kNone) return;
        u8 code = (u8)es_bits(unit + 24, 8);
        if (code < kSliceFirst || code > kSliceLast) return;
        if (!in_picture) return;
        if (!started) begin_picture();
        if (!decode_this) return;
        size_t nbits = es.size() * 8;
        if (nbits <= unit + 32) return; // no payload bytes yet
        size_t len = build_unit_buf(unit, nbits);
        size_t avail_bits = nbits - (unit + 32);
        const u8* p = unit_buf.data();
        try {
            if (!slice_active_ || slice_code_ != (int)code) {
                if (!begin_slice((int)code, p, len, avail_bits)) return;
            }
            decode_slice_mbs(p, len, avail_bits, /*final=*/false);
        } catch (const FormatError&) {
            // Truncated/corrupt partial slice: stop; completion retries.
        }
    }

    // Reference used for forward prediction (P: the newest reference).
    const Picture& forward_ref() const { return pics[pic_type == kP ? bwd : (fwd >= 0 ? fwd : bwd)]; }
    const Picture& backward_ref() const { return pics[bwd]; }

    void skipped_macroblock(int mx, int my) {
        reset_dc();
        int mv[2][2] = {};
        int flags;
        if (pic_type == kP) {
            reset_pmv();
            flags = kMbMotionForward;
        } else if (pic_type == kB) {
            flags = last_flags & (kMbMotionForward | kMbMotionBackward);
            if (!flags) throw FormatError("MPEG-2: skipped B macroblock after intra");
            std::memcpy(mv, last_mv, sizeof(mv));
        } else {
            throw FormatError("MPEG-2: skipped macroblock in I picture");
        }
        if (!records_only_) predict(mx, my, flags, mv); // v15 M2: no MC in records-only mode
    }

    void predict(int mx, int my, int flags, const int mv[2][2]) {
        Picture& dst = pics[cur];
        bool avg = false;
        for (int s = 0; s < 2; ++s) {
            if (!(flags & (s == 0 ? kMbMotionForward : kMbMotionBackward))) continue;
            const Picture& ref = s == 0 ? forward_ref() : backward_ref();
            int vx = mv[s][0], vy = mv[s][1];
            predict_plane(ref.y.data(), dst.y.data(), dst.w, dst.h, mx * 16, my * 16, vx, vy, 16, 16, avg);
            int cvx = vx / 2, cvy = vy / 2; // 4:2:0 chroma vectors, truncated toward zero
            predict_plane(ref.u.data(), dst.u.data(), dst.w / 2, dst.h / 2, mx * 8, my * 8, cvx, cvy, 8, 8, avg);
            predict_plane(ref.v.data(), dst.v.data(), dst.w / 2, dst.h / 2, mx * 8, my * 8, cvx, cvy, 8, 8, avg);
            avg = true;
        }
    }

    // Frame motion vector for direction s; updates the predictors.
    void motion_vector(BitReader& br, int s, int out[2]) {
        for (int t = 0; t < 2; ++t) {
            int code = read_vlc(br, vlc_motion_code());
            int r_size = f_code[s][t] - 1;
            if (r_size < 0 || r_size > 8) throw FormatError("MPEG-2: bad f_code");
            int delta = 0;
            if (code != 0) {
                int residual = r_size ? int(br.get(r_size)) : 0;
                delta = ((std::abs(code) - 1) << r_size) + residual + 1;
                if (code < 0) delta = -delta;
            }
            int range = 32 << r_size, low = -(16 << r_size), high = (16 << r_size) - 1;
            int v = pmv[s][t] + delta;
            if (v < low) v += range;
            else if (v > high) v -= range;
            pmv[s][t] = v;
            out[t] = v;
        }
    }

    // Destination of block b (0-3 luma, 4 Cb, 5 Cr) of macroblock (mx, my) in
    // the current picture, for frame or field DCT.
    void block_dest(int b, int mx, int my, bool field_dct, u8*& ptr, int& stride) {
        Picture& dst = pics[cur];
        if (b < 4) {
            int x = mx * 16 + (b & 1) * 8;
            int y = field_dct ? my * 16 + (b >> 1) : my * 16 + (b >> 1) * 8;
            stride = field_dct ? dst.w * 2 : dst.w;
            ptr = dst.y.data() + size_t(y) * dst.w + x;
        } else {
            stride = dst.w / 2;
            ptr = (b == 4 ? dst.u.data() : dst.v.data()) + size_t(my) * 8 * stride + mx * 8;
        }
    }

    // The six blocks of an intra macroblock, written to the current picture.
    void intra_blocks(BitReader& br, int mx, int my, bool field_dct) {
        for (int b = 0; b < 6; ++b) {
            intra_block(br, b < 4 ? 0 : b - 3);
            idct_8x8(blk, 0, 255); // v15 M2: donor clamps (intra)
            rec_put_block(b, field_dct); // v15 M2: native BDEC record
            if (records_only_) continue; // v15 M2: no picture output
            u8* ptr;
            int stride;
            block_dest(b, mx, my, field_dct, ptr, stride);
            for (int r = 0; r < 8; ++r, ptr += stride)
                for (int c = 0; c < 8; ++c) ptr[c] = clamp255(blk[r * 8 + c]);
        }
    }

    // PS2 IPU picture (see ipu.h): MPEG-2 intra macroblocks without slices.
    void ipu_picture(const u8* p, size_t len, int w, int h) {
        BitReader br(p, len);
        int flags = int(br.get(8));
        if (flags & 0x80) throw FormatError("IPU: MPEG-1 style blocks are not supported");
        set_size(w, h);
        fwd = bwd = -1;
        cur = 0;
        pics[cur].pts = 0;
        pics[cur].type = 'I';
        dc_precision = flags & 3;
        q_scale_type = flags & 0x40;
        intra_vlc = flags & 0x20;
        alternate_scan = flags & 0x10;
        bool has_dct_type = flags & 4;
        std::memcpy(intra_q, kDefaultIntraMatrix, 64);
        reset_dc();
        qscale = 1;
        for (int my = 0; my < mb_h; ++my) {
            for (int mx = 0; mx < mb_w; ++mx) {
                if ((mx || my) && !br.get1()) throw FormatError("IPU: bad macroblock address increment");
                bool quant = false;
                if (!br.get1()) {
                    if (!br.get1()) throw FormatError("IPU: bad macroblock type");
                    quant = true;
                }
                bool field_dct = has_dct_type && br.get1();
                if (quant) qscale = quant_scale(br.get(5));
                intra_blocks(br, mx, my, field_dct);
                if (br.bits_left() < 0) throw FormatError("IPU: picture data truncated");
            }
        }
        emit(cur);
    }

    void macroblock(BitReader& br, int mx, int my) {
        const VlcTable& types = pic_type == kI ? vlc_mb_type_i() : pic_type == kP ? vlc_mb_type_p() : vlc_mb_type_b();
        int flags = read_vlc(br, types);
        int motion_type = 2; // frame
        if ((flags & (kMbMotionForward | kMbMotionBackward)) && !frame_pred_frame_dct) motion_type = int(br.get(2));
        bool field_dct = false;
        if (!frame_pred_frame_dct && (flags & (kMbIntra | kMbPattern))) field_dct = br.get1();
        if (flags & kMbQuant) qscale = quant_scale(br.get(5));
        std::memset(&rec_, 0, sizeof(rec_)); // v15 M2: non-coded blocks stay 0

        if (flags & kMbIntra) {
            if (concealment) {
                int tmp[2];
                motion_vector(br, 0, tmp);
                br.skip(1); // marker
            } else {
                reset_pmv();
            }
            intra_blocks(br, mx, my, field_dct);
            last_flags = kMbIntra;
            rec_emit(true, 0x3F, field_dct); // v15 M2: native BDEC record
            return;
        }

        reset_dc();
        if (motion_type != 2) throw FormatError("MPEG-2: field/dual-prime prediction not supported");
        int mv[2][2] = {};
        if (flags & kMbMotionForward) motion_vector(br, 0, mv[0]);
        if (flags & kMbMotionBackward) motion_vector(br, 1, mv[1]);
        if (pic_type == kP && !(flags & kMbMotionForward)) {
            // P macroblock without motion compensation: zero vector, predictors reset.
            flags |= kMbMotionForward;
            reset_pmv();
        }
        if (!records_only_) predict(mx, my, flags, mv); // v15 M2: no MC in records-only mode
        last_flags = flags;
        std::memcpy(last_mv, mv, sizeof(mv));

        if (flags & kMbPattern) {
            int cbp = read_vlc(br, vlc_coded_block_pattern());
            for (int b = 0; b < 6; ++b) {
                if (!(cbp & (32 >> b))) continue;
                nonintra_block(br);
                idct_8x8(blk, -256, 255); // v15 M2: donor clamps (residual)
                rec_put_block(b, field_dct); // v15 M2: native BDEC record
                if (records_only_) continue; // v15 M2: no picture output
                u8* ptr;
                int stride;
                block_dest(b, mx, my, field_dct, ptr, stride);
                for (int r = 0; r < 8; ++r, ptr += stride)
                    for (int c = 0; c < 8; ++c) ptr[c] = clamp255(ptr[c] + blk[r * 8 + c]);
            }
            rec_emit(false, cbp, field_dct); // v15 M2: native BDEC record
        }
    }

    static inline int saturate(int v) { return v < -2048 ? -2048 : v > 2047 ? 2047 : v; }

    // Reads one run/level pair. Returns false at end of block.
    static inline bool coefficient(BitReader& br, const DctTable& t, int& run, int& level) {
        const DctEntry& e = t.lookup(br.peek(16));
        if (!e.len) throw FormatError("MPEG-2: invalid DCT code");
        if (e.run == kDctEob) {
            br.skip(e.len);
            return false;
        }
        if (e.run == kDctEscape) {
            br.skip(6);
            run = int(br.get(6));
            level = int(br.get(12));
            if (level >= 2048) level -= 4096;
            if ((level & 2047) == 0) throw FormatError("MPEG-2: invalid escape level");
            return true;
        }
        br.skip(e.len);
        run = e.run;
        level = br.get1() ? -int(e.level) : int(e.level);
        return true;
    }

    void intra_block(BitReader& br, int cc) {
        std::memset(blk, 0, sizeof(blk));
        int size = read_vlc(br, cc == 0 ? vlc_dc_size_luma() : vlc_dc_size_chroma());
        int diff = 0;
        if (size) {
            int bits = int(br.get(size));
            diff = bits < (1 << (size - 1)) ? bits - (1 << size) + 1 : bits;
        }
        dc_pred[cc] += diff;
        int sum = dc_pred[cc] << (3 - dc_precision);
        blk[0] = s16(sum);
        const DctTable& t = intra_vlc ? dct_table_one() : dct_table_zero();
        const u8* scan_order = alternate_scan ? kAlternateScan : kZigzagScan;
        int run, level;
        for (int i = 1;; ++i) {
            if (!coefficient(br, t, run, level)) break;
            i += run;
            if (i > 63) throw FormatError("MPEG-2: coefficient index overflow");
            int pos = scan_order[i];
            int f = saturate(level * 2 * intra_q[pos] * qscale / 32);
            blk[pos] = s16(f);
            sum += f;
        }
        if ((sum & 1) == 0) blk[63] ^= 1; // mismatch control
    }

    void nonintra_block(BitReader& br) {
        std::memset(blk, 0, sizeof(blk));
        const DctTable& t = dct_table_zero();
        const u8* scan_order = alternate_scan ? kAlternateScan : kZigzagScan;
        int sum = 0, run, level;
        for (int i = 0;; ++i) {
            if (i == 0 && br.peek(1)) { // first coefficient: "1s" = run 0, level +-1
                br.skip(1);
                run = 0;
                level = br.get1() ? -1 : 1;
            } else if (!coefficient(br, t, run, level)) {
                break;
            }
            i += run;
            if (i > 63) throw FormatError("MPEG-2: coefficient index overflow");
            int pos = scan_order[i];
            int k = level > 0 ? 1 : -1;
            int f = saturate((2 * level + k) * nonintra_q[pos] * qscale / 32);
            blk[pos] = s16(f);
            sum += f;
        }
        if ((sum & 1) == 0) blk[63] ^= 1;
    }
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

Mpeg2Decoder::Mpeg2Decoder() : impl_(std::make_unique<Impl>(*this)) {}
Mpeg2Decoder::~Mpeg2Decoder() = default;

void Mpeg2Decoder::push(const u8* data, size_t len, s64 pts) { impl_->push(data, len, pts); }

void Mpeg2Decoder::set_mb_record_fn(MbRecordFn fn, void* ctx) {
    impl_->rec_fn_ = fn;
    impl_->rec_ctx_ = ctx;
}

void Mpeg2Decoder::set_records_only(bool v) {
    impl_->records_only_ = v;
}

void Mpeg2Decoder::set_quant_matrices(const u8* intra_raster64, const u8* nonintra_raster64) {
    if (intra_raster64) std::memcpy(impl_->intra_q, intra_raster64, 64);
    if (nonintra_raster64) std::memcpy(impl_->nonintra_q, nonintra_raster64, 64);
    impl_->quant_host = true;
}

void Mpeg2Decoder::flush() {
    impl_->process(true);
    impl_->finish_picture();
    impl_->emit_pending_reference();
}

void Mpeg2Decoder::reset() {
    Impl& m = *impl_;
    m.es.clear();
    m.es_base = 0;
    m.scan = 0;
    m.unit = kNone;
    m.marks.clear();
    m.in_picture = false;
    m.slice_active_ = false; // v15 M2 lookahead
    m.fwd = m.bwd = -1;
    m.bwd_emitted = true;
    m.drop_leading_b = false;
    m.last_out_pts = -1;
    m.out_index = 0;
    for (Frame& f : out_) spare_.push_back(std::move(f));
    out_.clear();
}

void Mpeg2Decoder::decode_ipu_picture(const u8* data, size_t len, int width, int height) {
    Bytes buf(data, data + len);
    buf.resize(len + kUnitPad, 0);
    impl_->ipu_picture(buf.data(), len, width, height);
}

bool Mpeg2Decoder::pop(Frame& out) {
    if (out_.empty()) return false;
    if (!out.y.empty() && spare_.size() < 4) spare_.push_back(std::move(out));
    out = std::move(out_.front());
    out_.pop_front();
    return true;
}

} // namespace gt3r::video
