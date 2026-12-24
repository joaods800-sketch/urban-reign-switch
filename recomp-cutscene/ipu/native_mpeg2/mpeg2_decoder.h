#pragma once

// Compact MPEG-2 video decoder (ISO/IEC 13818-2), written for the FMVs on the
// GT3 disc: Main Profile, 4:2:0, frame pictures with I/P/B coding. It also
// accepts frame pictures that use field DCT (dct_type) for completeness.
// Not supported (throws FormatError): MPEG-1 streams, field pictures, field
// or dual-prime motion compensation, 4:2:2/4:4:4, scalable extensions.
// See docs/dev/MOVIES.md.
//
// Usage: push() elementary-stream bytes as they are demuxed (any chunking),
// optionally with the PES presentation timestamp that applies to the first
// picture starting in that chunk; pop() decoded frames in display order;
// flush() at end of stream to emit the last reference picture.

#include "native_types.h"

#include <deque>
#include <memory>
#include <vector>

namespace gt3r::video {

// A decoded picture in display order: planar YUV 4:2:0 (BT.601, limited
// range), each plane tightly packed at the display size.
struct Frame {
    int width = 0, height = 0;
    std::vector<u8> y, u, v; // y: width*height, u/v: ((width+1)/2)*((height+1)/2)
    s64 pts = -1;            // 90 kHz presentation time
    char type = '?';         // 'I', 'P' or 'B'
    u32 index = 0;           // display order index from 0
    bool fields_stacked = false; // deinterlace_fields() output: two full pictures, one per field

    int chroma_width() const { return (width + 1) / 2; }
    int chroma_height() const { return (height + 1) / 2; }
};

struct SequenceInfo {
    bool valid = false;
    int width = 0, height = 0;          // display size from the sequence header
    int aspect_code = 0;
    int frame_rate_code = 0;
    double frame_rate = 0;              // frames per second
    u32 bit_rate = 0;                   // bits/s
    int profile_level = 0;
    bool progressive = false;
    int chroma_format = 1;              // 1 = 4:2:0
};

class Mpeg2Decoder {
public:
    Mpeg2Decoder();
    ~Mpeg2Decoder();
    Mpeg2Decoder(const Mpeg2Decoder&) = delete;
    Mpeg2Decoder& operator=(const Mpeg2Decoder&) = delete;

    // `pts` < 0: no timestamp. Decodes every slice that is complete.
    void push(const u8* data, size_t len, s64 pts = -1);
    // Records-only mode (v15 M2): decode for MbRecords, not for frames.
    // Skips motion compensation and picture output (the IDCT records do
    // not depend on them); emit() is suppressed, so pop() yields nothing.
    // The VLC/dequant/IDCT parse and all state (pmv, dc_pred, references)
    // run exactly as in full mode, so records stay bit-identical.
    void set_records_only(bool v);
    // v15 M2 lookahead: quant matrices provided by the host (the PS2
    // IPU's SETIQ values, raster order, 64 bytes each). The ES sequence
    // header of this stream claims custom matrices but carries no matrix
    // bytes before the next start code, so the decoder's own parse reads
    // heap garbage; once the host provides matrices, the ES loads are
    // ignored and these win. Call before pushing the bytes that use
    // them; may be called again if the host reprograms the matrices.
    void set_quant_matrices(const u8* intra_raster64, const u8* nonintra_raster64);
    // End of stream: decodes the trailing unit and outputs the last reference.
    void flush();
    // Forgets pictures and buffered data but keeps the sequence parameters.
    void reset();

    bool pop(Frame& out);

    // Decodes one PS2 IPU picture (intra-only MPEG-2 macroblocks, see
    // video/ipu.h) of the given size; the frame is then available from pop().
    // Throws FormatError.
    void decode_ipu_picture(const u8* data, size_t len, int width, int height);
    size_t frames_ready() const { return out_.size(); }
    const SequenceInfo& sequence() const { return seq_; }

    struct Stats {
        u64 pictures = 0;      // decoded pictures
        u64 slices = 0;
        u64 slice_errors = 0;  // slices abandoned because of bitstream errors
        u64 skipped_pictures = 0; // B pictures without references, unsupported pictures
        u64 output = 0;
        // v15 M2: coded macroblocks actually decoded (excludes skipped MBs).
        // Counts every coded MB, INCLUDING motion-only MBs (no Pattern, no
        // blocks): those need no BDEC, so this does NOT match the BDEC
        // count. coded_mbs_blocks below is the BDEC-comparable count.
        u64 coded_mbs = 0;
        // v15 M2: coded macroblocks with blocks (Pattern or Intra). The
        // emulated IPU issues one BDEC per such MB, so this must match the
        // BDEC count for the same stream segment. Verified 10/12/2026 on
        // the 35 s tap: 775/775 for picture 3, every slice exact.
        u64 coded_mbs_blocks = 0;
    };
    const Stats& stats() const { return stats_; }

    // v15 M2 (Urban Reign): per-macroblock IDCT record for the native BDEC
    // supply. One record per coded MB WITH blocks (Pattern or Intra) — the
    // MBs the emulated IPU decodes with a BDEC command. Motion-only MBs
    // (no blocks) produce no record: the game handles them without a BDEC.
    // (The game decodes I pictures with per-MB BDEC commands, mbi=1, not
    // IDEC — IDEC is 0 for this movie — so I records are BDEC records too.)
    // y/cb/cr hold the donor's IDCT outputs (intra: pixel values clamped
    // [0,255]; inter: residuals clamped [-256,255]), in the donor's
    // put_luma layout (luma 16x16) / raster order (chroma 8x8) — exactly
    // what cmd_bdec's decode_macroblock + emit_raw16 produce. pic_type is
    // 'I', 'P' or 'B'.
    struct MbRecord {
        s16 y[256];
        s16 cb[64], cr[64];
        int cbp = 0;       // coded block pattern (6-bit; 0x3F for intra)
        bool intra = false;
        bool field_dct = false;
        char pic_type = '?';
        int mb_x = -1;     // MB coordinates (phantom-record suppression)
        int mb_y = -1;
        int pic_index = -1; // picture counter (increments per picture header)
    };
    using MbRecordFn = void (*)(const MbRecord&, void* ctx);
    // Called (in decode order) for every with-blocks MB. Null to disable.
    void set_mb_record_fn(MbRecordFn fn, void* ctx);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    SequenceInfo seq_;
    Stats stats_;
    std::deque<Frame> out_;
    std::vector<Frame> spare_; // recycled frames to avoid reallocating planes
    friend struct Impl;
};

} // namespace gt3r::video
