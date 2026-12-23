#include <cassert>
#include <cstdint>
#include <cstdio>
#include <set>
#include "gs/vram.hpp"
#include "gs/depth.hpp"

struct TestColorSink {
  uint32_t pixel = 0;
  uint32_t get(int, int) const { return pixel; }
  void put(int, int, uint32_t value) { pixel = value; }
};

int main() {
  using namespace ur::gs;

  // Address goldens for PSMZ32, base page 3, buffer width 2.
  assert(addr_zt32(3, 2, 0, 0) == 7680u);
  assert(addr_zt32(3, 2, 1, 0) == 7681u);
  assert(addr_zt32(3, 2, 0, 1) == 7682u);
  assert(addr_zt32(3, 2, 7, 7) == 7743u);
  assert(addr_zt32(3, 2, 8, 0) == 7744u);
  assert(addr_zt32(3, 2, 0, 8) == 7808u);
  assert(addr_zt32(3, 2, 63, 31) == 6655u);
  assert(addr_zt32(3, 2, 64, 0) == 9728u);
  assert(addr_zt32(3, 2, 0, 32) == 11776u);

  // Every pixel in a 64x32 Z32 page maps to a unique word.
  std::set<uint32_t> addresses;
  for (uint32_t y = 0; y < 32; ++y)
    for (uint32_t x = 0; x < 64; ++x)
      addresses.insert(addr_zt32(3, 2, x, y));
  assert(addresses.size() == 2048u);

  // VRAM is the sole backing store; adapter round-trips and respects bounds.
  Vram vram;
  VramZ32Plane z(vram, 3, 2, 128, 64);
  z.put(0, 0, 0x12345678u);
  z.put(63, 31, 0x89ABCDEFu);
  z.put(64, 32, 0xCAFEBABEu);
  assert(z.get(0, 0) == 0x12345678u);
  assert(z.get(63, 31) == 0x89ABCDEFu);
  assert(z.get(64, 32) == 0xCAFEBABEu);
  assert(z.get(-1, 0) == 0u);
  assert(z.get(128, 0) == 0u);
  z.put(128, 0, 0xFFFFFFFFu);
  assert(vram.z32_get(3, 2, 0, 0) == 0x12345678u);

  // The raster depth sink now accepts the physical VRAM-backed adapter.
  TestColorSink color;
  GsDepthSink<TestColorSink, VramZ32Plane> depth_sink{
      color, z, true, true, DepthFunc::Gequal};
  depth_sink.put(2, 2, 0xFF112233u, 100u);
  assert(color.pixel == 0xFF112233u);
  assert(z.get(2, 2) == 100u);
  depth_sink.put(2, 2, 0xFF445566u, 99u);
  assert(color.pixel == 0xFF112233u);  // rejected by GEQUAL
  assert(z.get(2, 2) == 100u);

  // Distinct pixels remain independent, including across page boundaries.
  for (uint32_t y = 0; y < 64; ++y)
    for (uint32_t x = 0; x < 128; ++x)
      vram.z32_put(3, 2, x, y, (y << 16) | x);
  for (uint32_t y = 0; y < 64; ++y)
    for (uint32_t x = 0; x < 128; ++x)
      assert(vram.z32_get(3, 2, x, y) == ((y << 16) | x));

  std::puts("Z32 host tests: 7/7 PASS; address goldens, physical depth sink, and VRAM round-trip");
}
