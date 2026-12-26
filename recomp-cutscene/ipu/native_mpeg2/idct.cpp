#include "idct.h"

#include <cmath>
#include <numbers>

namespace gt3r::video {

// v15 M2 (Urban Reign): the donor's double-precision IDCT (ps2_ipu.c),
// replacing GT3's fixed-point Loeffler version for bit-identity with the
// emulated IPU. Same terms, same addition order, same rounding.
void idct_8x8(s16 block[64], int lo, int hi) {
    static double idct_c[8][8];
    static bool init = false;
    if (!init) {
        for (int u = 0; u < 8; ++u)
            for (int x = 0; x < 8; ++x)
                idct_c[u][x] = (u ? 1.0 : 0.70710678118654752440) *
                               std::cos((2.0 * x + 1.0) * u * 3.14159265358979323846 / 16.0);
        init = true;
    }
    double tmp[64];
    int row_nz[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    for (int y = 0; y < 8; ++y) {
        // Nonzero coefficients of this row, in increasing u order: the row
        // sum then adds exactly the same terms in the same order as the
        // dense loop (which skipped zeros inline), so the result is
        // bit-identical.
        int nz[8], nnz = 0;
        for (int u = 0; u < 8; ++u)
            if (block[y * 8 + u]) nz[nnz++] = u;
        for (int x = 0; x < 8; ++x) {
            double s = 0.0;
            for (int k = 0; k < nnz; ++k) {
                int u = nz[k];
                s += idct_c[u][x] * block[y * 8 + u];
            }
            tmp[y * 8 + x] = s * 0.5;
            if (tmp[y * 8 + x] != 0.0) row_nz[y] = 1;
        }
    }
    for (int x = 0; x < 8; ++x)
        for (int y = 0; y < 8; ++y) {
            double s = 0.0;
            // Skip all-zero tmp rows: adding +0.0/-0.0 terms cannot change a
            // double sum except for a -0.0/+0.0 flip, and both convert to
            // int 0 below. Addition order is unchanged.
            for (int v = 0; v < 8; ++v)
                if (row_nz[v]) s += idct_c[v][y] * tmp[v * 8 + x];
            s *= 0.5;
            int r = (int)(s < 0 ? s - 0.5 : s + 0.5);
            if (r < lo) r = lo;
            if (r > hi) r = hi;
            block[y * 8 + x] = (s16)r;
        }
}

void idct_8x8_reference(const s16 in[64], double out[64]) {
    static double cosines[8][8];
    static bool init = false;
    if (!init) {
        for (int x = 0; x < 8; ++x)
            for (int u = 0; u < 8; ++u)
                cosines[x][u] = (u == 0 ? std::sqrt(0.125) : 0.5) * std::cos((2 * x + 1) * u * std::numbers::pi / 16.0);
        init = true;
    }
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            double s = 0;
            for (int v = 0; v < 8; ++v)
                for (int u = 0; u < 8; ++u) s += cosines[x][u] * cosines[y][v] * in[v * 8 + u];
            out[y * 8 + x] = s;
        }
}

} // namespace gt3r::video
