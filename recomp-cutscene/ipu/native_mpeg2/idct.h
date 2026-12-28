#pragma once

#include "native_types.h"

namespace gt3r::video {

// v15 M2 (Urban Reign): 8x8 inverse DCT matching the emulated PS2 IPU's
// idct_8x8 (ps2_ipu.c) bit-for-bit: double-precision separable transform,
// sparse (skips zero coefficients, same addition order), round-half-away-
// from-zero, clamped to [lo, hi]. The stock GT3 fixed-point Loeffler IDCT
// differs by +/-1 on some coefficients, which would break the milestone
// hashes and the native/emulated compare. The caller passes the donor's
// clamps: intra blocks [0, 255], inter (residual) blocks [-256, 255].
// In-place: the row pass reads the whole input into tmp[] before the
// column pass writes the output, so in == out is safe.
void idct_8x8(s16 block[64], int lo, int hi);

// Double-precision reference transform (slow; for tests).
void idct_8x8_reference(const s16 in[64], double out[64]);

} // namespace gt3r::video
