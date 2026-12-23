// tests/test_vram.cpp
#include <vector>

#include "check.hpp"
#include "gs/vram.hpp"

using namespace ur::gs;

int main() {
  {
    bool b[32] = {}, c[64] = {};
    for (int r = 0; r < 4; ++r)
      for (int k = 0; k < 8; ++k) b[kBlockTable32[r][k]] = true;
    for (int r = 0; r < 8; ++r)
      for (int k = 0; k < 8; ++k) c[kColumnTable32[r][k]] = true;
    for (bool v : b) CHECK(v);
    for (bool v : c) CHECK(v);
  }
  {
    std::vector<uint8_t> hit(kVramWords, 0);
    size_t dup = 0;
    for (uint32_t y = 0; y < 1024; ++y)
      for (uint32_t x = 0; x < 1024; ++x)
        if (hit[addr_ct32(0, 16, x, y)]++) ++dup;
    CHECK(dup == 0);
  }
  {
    CHECK(addr_ct32(0, 1, 0, 0) == 0);
    CHECK(addr_ct32(0, 1, 1, 0) == 1);
    CHECK(addr_ct32(0, 1, 0, 1) == 2);
    CHECK(addr_ct32(0, 1, 8, 0) == 64);
    CHECK(addr_ct32(0, 1, 0, 8) == 128);
    CHECK(addr_ct32(0, 1, 63, 31) == 2047);
    CHECK(addr_ct32(0, 1, 64, 0) == 2048);
    CHECK(addr_ct32(0, 1, 0, 32) == 2048);
  }
  {
    CHECK(addr_ct32(5, 10, 123, 77) == ((addr_ct32(0, 10, 123, 77) + 5 * 2048) & (kVramWords - 1)));
  }
  {
    for (uint32_t by = 0; by < 20; ++by)
      for (uint32_t bx = 0; bx < 20; ++bx) {
        const uint32_t base = addr_ct32(0, 10, bx * 8, by * 8) >> 6;
        uint64_t seen = 0;
        for (uint32_t y = 0; y < 8; ++y)
          for (uint32_t x = 0; x < 8; ++x) {
            const uint32_t a = addr_ct32(0, 10, bx * 8 + x, by * 8 + y);
            CHECK((a >> 6) == base);
            seen |= 1ull << (a & 63);
          }
        CHECK(seen == ~0ull);
      }
    const uint32_t pbase = addr_ct32(0, 10, 3 * 64, 2 * 32) >> 11;
    for (uint32_t y = 0; y < 32; ++y)
      for (uint32_t x = 0; x < 64; ++x) CHECK((addr_ct32(0, 10, 3 * 64 + x, 2 * 32 + y) >> 11) == pbase);
  }
  return TEST_RESULT();
}
