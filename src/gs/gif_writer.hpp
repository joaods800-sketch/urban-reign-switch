// src/gs/gif_writer.hpp
#pragma once
#include <cstdint>
#include <vector>
#include "gs/gs_core.hpp"
#include "gs/raster.hpp"

namespace ur::gs {

struct GifWriter {
  std::vector<uint64_t> q;

  void tag(uint32_t nloop, bool eop, bool pre, uint32_t prim, uint32_t flg, uint32_t nreg, uint64_t regs) {
    const uint64_t lo = (nloop & 0x7FFF) | (eop ? (1ull << 15) : 0) |
                        (pre ? (1ull << 46) : 0) | (static_cast<uint64_t>(prim & 0x7FF) << 47) |
                        (static_cast<uint64_t>(flg & 3) << 58) | (static_cast<uint64_t>(nreg & 0xF) << 60);
    q.push_back(lo);
    q.push_back(regs);
  }

  void ad_begin(uint32_t n) {
    uint64_t regs = 0;
    for (uint32_t i = 0; i < n && i < 16; ++i) regs |= 0xEull << (4 * i);
    tag(1, true, false, 0, 0, n, regs);
  }
  void ad(uint8_t reg, uint64_t v) {
    q.push_back(v);
    q.push_back(reg);
  }

  void rgbaq(Rgba8 c) {
    q.push_back(static_cast<uint64_t>(c.r) | (static_cast<uint64_t>(c.g) << 32));
    q.push_back(static_cast<uint64_t>(c.b) | (static_cast<uint64_t>(c.a) << 32));
  }
  void xyz2(uint32_t x, uint32_t y, uint32_t z, bool adc) {
    q.push_back(static_cast<uint64_t>(x & 0xFFFF) | (static_cast<uint64_t>(y & 0xFFFF) << 32));
    q.push_back(z | (adc ? (1ull << 47) : 0));
  }

  size_t qwords() const { return q.size() / 2; }
};

inline uint32_t prim_bits(uint32_t type, bool iip, int ctxt) {
  return type | (iip ? (1u << 3) : 0) | (static_cast<uint32_t>(ctxt & 1) << 9);
}

inline void gif_setup_frame(GifWriter& w, uint32_t fbp, uint32_t fbw, int32_t width, int32_t height,
                            uint32_t ofx, uint32_t ofy) {
  w.ad_begin(3);
  w.ad(R_FRAME_1, fbp | (static_cast<uint64_t>(fbw) << 16));
  w.ad(R_XYOFFSET_1, static_cast<uint64_t>(ofx) | (static_cast<uint64_t>(ofy) << 32));
  w.ad(R_SCISSOR_1, (static_cast<uint64_t>(static_cast<uint32_t>(width - 1)) << 16) |
                        (static_cast<uint64_t>(static_cast<uint32_t>(height - 1)) << 48));
}

} // namespace ur::gs
