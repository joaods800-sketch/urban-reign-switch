// Phantom-record suppression predicate for the native IPU movie supply
// (recomp tree, ps2_ipu_native.h). Within one picture, with-blocks MB
// records arrive in strictly increasing raster order; a non-advancing
// record in the same picture is a re-decode duplicate that would shift
// every later BDEC seq by +1 (gate7: 9 dups at I slice 1; gate9/4pr0:
// +1 before seq 10761, HDR mismatch forever, 8/8 budget burned).
// The header lives in the sibling recomp tree (build picks it from
// there); include by workspace-relative path.
#include "../../proactivity/urban-reign-switch/urban-reign-recomp/runtime/ps2xRuntime/src/lib/ipu/ps2_ipu_native.h"

#include <cassert>
#include <cstdio>

int main() {
    // gate7: I picture slice 1 x0..8 queued, restart at x0 -> dup.
    assert(ps2_ipu_native_rec_dup(9, 0 * 256 + 8, 9, 0 * 256 + 0) == 1);
    assert(ps2_ipu_native_rec_dup(9, 0 * 256 + 8, 9, 0 * 256 + 8) == 1);
    assert(ps2_ipu_native_rec_dup(9, 0 * 256 + 8, 9, 0 * 256 + 9) == 0);
    // Skipped MBs (no record): forward jump is fine.
    assert(ps2_ipu_native_rec_dup(10, 3 * 256 + 0, 10, 3 * 256 + 21) == 0);
    // New picture legitimately restarts at row 3.
    assert(ps2_ipu_native_rec_dup(10, 24 * 256 + 38, 11, 3 * 256 + 0) == 0);
    // First record ever.
    assert(ps2_ipu_native_rec_dup(-1, -1, 0, 0) == 0);
    // Same picture, earlier row re-emitted (slice re-open).
    assert(ps2_ipu_native_rec_dup(10, 5 * 256 + 10, 10, 4 * 256 + 0) == 1);
    std::printf("test_ipu_native_dup OK\n");
    return 0;
}
