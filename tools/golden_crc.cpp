// tools/golden_crc.cpp
// Imprime o CRC32 esperado da cena (oráculo linear). Deve ser IGUAL ao CRC
// mostrado no Switch (Triângulo). Só inteiros: determinístico entre host e Switch.
#include <cstdio>

#include "demo/block_test_scene.hpp"
#include "gs/sinks.hpp"
#include "util/crc32.hpp"

int main() {
  ur::gs::LinearSink ref(ur::demo::kW, ur::demo::kH);
  ur::demo::draw_block_test_scene(ref);
  std::printf("CRC esperado: %08X\n", ur::util::crc32_words_le(ref.px.data(), ref.px.size(), 0xFF000000u));
  return 0;
}
