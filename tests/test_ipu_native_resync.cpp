// HDR phantom resync + OFF feed/queue gates for the native IPU movie
// supply (recomp tree, ps2_ipu_native.h). Log wwxf (b9674fdf):
// dup=0 (phantom is monotonic, rec_dup blind), mm=HDR@10769 rec
// B14,3 cbp8 vs BDEC cbp4, serr=52, lead=16, q=66407 after OFF.
// Offline tap decode is clean (213623 records, serr=0), so the +1
// shift comes from the online DMA feed, not the decoder. The fix
// drops the shifted front record on HDR mismatch (effective-seq
// offset), forces COMPARE re-verification before SERVE, stops
// feeding/decoding once disabled, and drains stale queue fronts.
// Full-path proof (real decoder + tap, resync/OFF/equivalence) was
// run host-side against ps2_ipu_native.cpp; this test pins the pure
// predicates the queue logic is built from.
#include "../../proactivity/urban-reign-switch/urban-reign-recomp/runtime/ps2xRuntime/src/lib/ipu/ps2_ipu_native.h"

#include <cassert>
#include <cstdio>
#include <deque>

int main() {
    // Effective seq: no drops = identity; one phantom drop shifts -1.
    assert(ps2_ipu_native_eff_seq(10770, 0) == 10770);
    assert(ps2_ipu_native_eff_seq(10770, 1) == 10769);

    // Stale: effective seq behind the BDEC index.
    assert(ps2_ipu_native_rec_stale(100, 0, 101) == 1);
    assert(ps2_ipu_native_rec_stale(101, 0, 101) == 0);
    assert(ps2_ipu_native_rec_stale(102, 1, 101) == 0); // eff 101
    assert(ps2_ipu_native_rec_stale(101, 1, 101) == 1); // eff 100

    // Feed gate: disabled stops the worker feed (wwxf serr 27->52
    // after OFF); A/B switch off also stops it.
    assert(ps2_ipu_native_should_feed(1, 0) == 1);
    assert(ps2_ipu_native_should_feed(1, 1) == 0);
    assert(ps2_ipu_native_should_feed(0, 0) == 0);

    // Queue scenario, phantom +1 inserted before seq 100: records
    // seq>=100 hold true[seq-1]. BDEC 100 HDR-mismatches; resync
    // drops front seq100, drops=1. Shipped trace (host-proven):
    // idx100 front seq100 -> resync pop + drops=1 -> note_bdec drain
    // eff<=100 pops seq101 (eff100, true[100], already emulated for
    // the mismatched BDEC), idx=101 -> peek front seq102 eff101 ==
    // idx. Aligned, and the
    // record served for BDEC101 is true[101] (seq102 held true[101]
    // under the +1 shift). No record is served unverified: mode is
    // COMPARE until 2000 pixel compares pass.
    std::deque<uint64_t> q;
    for (uint64_t s = 100; s < 110; s++) q.push_back(s);
    uint64_t idx = 100, drops = 0;
    q.pop_front(); // resync drop of phantom-shifted front
    drops++;
    while (!q.empty() && ps2_ipu_native_eff_seq(q.front(), drops) <= idx)
        q.pop_front(); // note_bdec drain
    idx++;
    assert(idx == 101);
    assert(!q.empty() && q.front() == 102);
    assert(ps2_ipu_native_eff_seq(q.front(), drops) == idx);

    // Stale-front drain (wwxf q=66407): front seq behind idx must
    // drain, not block the queue forever.
    std::deque<uint64_t> q2 = {50, 51, 52, 200};
    uint64_t idx2 = 100;
    while (!q2.empty() &&
           ps2_ipu_native_eff_seq(q2.front(), 0) <= idx2)
        q2.pop_front();
    assert(q2.size() == 1 && q2.front() == 200);

    // Proven-resync budget (log mkhy c92ca133: served=27970
    // resync=12 mismatch=8 OFF mm=HDR@64534 dup=0 serr=46). The
    // accounting at OFF (idx 64535 = served 27970 + fallback 22523
    // + compares ~14030 + mismatches 12) leaves ~4000 clean
    // compares among the final 8 mismatches: each resync realigned,
    // but re-earning SERVE+budget needed 2000 consecutive compares
    // and the phantom recurs every ~500, so proven resyncs
    // accumulated into OFF. Now a resync proven by 128 clean
    // compares refunds its budget unit and re-earns SERVE there.
    assert(ps2_ipu_native_serve_after(1, 1) ==
           PS2_IPU_NATIVE_RESYNC_PROVE);
    assert(ps2_ipu_native_serve_after(1, 0) ==
           PS2_IPU_NATIVE_COMPARE_FIRST); // HDR, no drop: strict
    assert(ps2_ipu_native_serve_after(2, 1) ==
           PS2_IPU_NATIVE_COMPARE_FIRST); // pixel: strict, no refund
    assert(ps2_ipu_native_refund_due(1, PS2_IPU_NATIVE_RESYNC_PROVE));
    assert(!ps2_ipu_native_refund_due(1, PS2_IPU_NATIVE_RESYNC_PROVE - 1));
    assert(!ps2_ipu_native_refund_due(0, PS2_IPU_NATIVE_RESYNC_PROVE));

    // mkhy pattern, 40 phantoms 500 compares apart: budget never
    // accumulates (each refunded at the 128 proof), SERVE re-earned
    // at 128 each time. Old rule (refund only at 2000) disabled at
    // the 8th.
    {
        int mismatch = 0, pending = 0;
        uint64_t compared = PS2_IPU_NATIVE_COMPARE_FIRST;
        for (int phantom = 0; phantom < 40; phantom++) {
            mismatch++; // HDR mismatch + resync drop
            pending = 1;
            compared = 0;
            assert(mismatch < PS2_IPU_NATIVE_MISMATCH_BUDGET);
            for (int c = 0; c < 500; c++) {
                compared++;
                if (ps2_ipu_native_refund_due(pending, compared)) {
                    pending = 0;
                    if (mismatch > 0) mismatch--;
                }
            }
            assert(compared >= ps2_ipu_native_serve_after(1, 1));
            assert(mismatch == 0 && !pending);
        }
    }
    // Phantom storm inside the proof window (every 50 compares):
    // no refund ever completes, budget burns to OFF as before.
    {
        int mismatch = 0, pending = 0;
        for (int phantom = 0; phantom < 8; phantom++) {
            mismatch++;
            pending = 1; // only the latest resync is refundable
            uint64_t compared = 0;
            for (int c = 0; c < 50; c++) {
                compared++;
                if (ps2_ipu_native_refund_due(pending, compared))
                    pending = 0;
            }
        }
        assert(mismatch == PS2_IPU_NATIVE_MISMATCH_BUDGET);
    }

    
    // rt12 PIX tol ndiff: +-1 poucas amostras tolera, shift
    // sistematico (384) nao; diff>1 nunca.
    assert(ps2_ipu_native_pix_tolerated_nd(1, 0) == 1);
    assert(ps2_ipu_native_pix_tolerated_nd(1, 128) == 1);
    assert(ps2_ipu_native_pix_tolerated_nd(1, 129) == 0);
    assert(ps2_ipu_native_pix_tolerated_nd(1, 384) == 0);
    assert(ps2_ipu_native_pix_tolerated_nd(2, 1) == 0);
    // rt12 scan start-code: skip por primeiro bit setado (replica
    // de Mpeg2Decoder::Impl::scan_skip) == scan bit a bit bruto
    // em streams aleatorios com codigos plantados desalinhados.
    {
        auto scan_skip = [](uint32_t w) -> size_t {
            if ((w >> 8) == 1u) return 0;
            if (w == 0) return 9;
            const int p = __builtin_clz(w);
            return p < 23 ? size_t(p + 1) : size_t(p - 23);
        };
        uint32_t rng = 0x12345678u;
        auto rnd = [&] { rng = rng * 1664525u + 1013904223u;
                         return rng >> 16; };
        for (int trial = 0; trial < 200; ++trial) {
            const int nbits = 4096;
            uint8_t bits[512];
            for (auto& b : bits) b = uint8_t(rnd());
            // Planta 00 00 01 xx em offsets arbitrarios.
            for (int k = 0; k < 8; ++k) {
                const int at = int(rnd() % 3800);
                for (int j = 0; j < 32; ++j) {
                    const int bit = (j == 23) ? 1
                        : (j >= 24 ? int((0xB3u >> (31 - j)) & 1u) : 0);
                    uint8_t& byte = bits[(at + j) >> 3];
                    const int sh = 7 - ((at + j) & 7);
                    byte = uint8_t((byte & ~(1u << sh)) |
                                   (unsigned(bit) << sh));
                }
            }
            auto window = [&](int i) {
                uint32_t w = 0;
                for (int j = 0; j < 32; ++j) {
                    const int p = i + j;
                    const int bit = p < nbits
                        ? (bits[p >> 3] >> (7 - (p & 7))) & 1 : 0;
                    w = (w << 1) | uint32_t(bit);
                }
                return w;
            };
            int brute[64], fast[64], nb = 0, nf = 0;
            for (int i = 0; i + 32 <= nbits;)
                if ((window(i) >> 8) == 1u) { brute[nb++] = i; i += 32; }
                else ++i;
            for (int i = 0; i + 32 <= nbits;) {
                const size_t sk = scan_skip(window(i));
                if (sk) { i += int(sk); continue; }
                fast[nf++] = i; i += 32;
            }
            assert(nb == nf);
            for (int i = 0; i < nb; ++i) assert(brute[i] == fast[i]);
        }
    }

    std::printf("test_ipu_native_resync OK\n");
    return 0;
}
