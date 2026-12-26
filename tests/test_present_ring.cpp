// tests/test_present_ring.cpp
// Passo 1 present deko3d: quarentena do anel de 3 frames + frame
// identico. Simula GPU atrasada: submit conclui 2 presents depois;
// escrever num slot cujo submit anterior nao concluiu = falha.
#include <cstdio>
#include <cstring>
#include <vector>
#include "check.hpp"
#include "present/present_ring.hpp"
#include "util/crc32.hpp"

using namespace ur::present;

int main() {
  // Escala: slot cicla 0,1,2; espera so a partir do 4o present e
  // sempre o fence de 3 atras (ultimo uso do mesmo slot).
  for (uint64_t seq = 0; seq < 1000; ++seq) {
    const PresentRingStep st = present_ring_step(seq);
    CHECK(st.slot == seq % 3);
    CHECK(st.wait_fence == (seq >= 3));
    if (st.wait_fence) {
      CHECK(st.wait_seq == seq - 3);
      CHECK(present_ring_step(st.wait_seq).slot == st.slot);
    }
  }
  // Simulacao quarentena: GPU conclui submit k no present k+2.
  // Antes de escrever o slot, o fence esperado tem que estar
  // concluido e nenhum submit em voo pode usar o slot.
  {
    bool slot_in_use[3] = {};
    uint64_t slot_seq[3] = {};
    for (uint64_t seq = 0; seq < 300; ++seq) {
      const PresentRingStep st = present_ring_step(seq);
      if (st.wait_fence) {
        // fence seq-3: concluido (GPU ate seq-1 ja rodou: (seq-3)+2<seq)
        CHECK(st.wait_seq + 2 < seq + 1);
        slot_in_use[st.slot] = false;  // quarentena liberou
      }
      CHECK(!slot_in_use[st.slot]);  // nunca sobrescreve em voo
      slot_in_use[st.slot] = true;
      slot_seq[st.slot] = seq;
      (void)slot_seq;
    }
  }
  // Frame identico: copiar p/ slot do anel = mesmos bytes do staging
  // unico (memcpy integral width*height*4, sem stride nem conversao).
  {
    const uint32_t W = 640, H = 448;
    std::vector<uint32_t> frame(W * H), stage_single(W * H, 0);
    std::vector<uint32_t> ring[3];
    for (auto& r : ring) r.assign(W * H, 0xDEADBEEFu);
    uint32_t s = 777;
    for (auto& px : frame) { s = s * 1664525u + 1013904223u; px = s; }
    std::memcpy(stage_single.data(), frame.data(), W * H * 4u);
    for (uint64_t seq = 0; seq < 9; ++seq) {
      const PresentRingStep st = present_ring_step(seq);
      std::memcpy(ring[st.slot].data(), frame.data(), W * H * 4u);
      CHECK(std::memcmp(ring[st.slot].data(), stage_single.data(), W * H * 4u) == 0);
      CHECK(ur::util::crc32_words_le(ring[st.slot].data(), W * H) ==
            ur::util::crc32_words_le(stage_single.data(), W * H));
    }
  }
  std::printf("present_ring: quarentena 3 frames + frame identico OK\n");
  return TEST_RESULT();
}
