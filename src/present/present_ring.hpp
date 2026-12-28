// src/present/present_ring.hpp
// Passo 1 degraus GPU (23/12/2026): anel de upload do present deko3d
// (zlib) com quarentena de 3 frames. Logica pura, sem deko3d: decide
// slot e qual fence esperar antes de reusar staging+tex+cmd do slot.
//
// Invariante (licao GT4: reusar buffer que a GPU ainda le = bloco
// stale/tearing): o slot s=seq%3 so e reescrito depois do fence do
// submit seq-3, que foi o ultimo a usar esse slot. Fila serial =>
// fence seq-3 sinalizado implica submits <=seq-3 concluidos, logo
// nenhum trabalho em voo le o slot. VRAM do GS continua a unica
// autoridade: o anel so transporta o frame RGBA ja produzido pelo
// scanout, byte a byte identico ao caminho staging unico.
#pragma once
#include <cstdint>

namespace ur::present {

constexpr uint32_t kPresentRingSlots = 3;

struct PresentRingStep {
  uint32_t slot;       // staging/tex/cmd slot deste present
  bool wait_fence;     // esperar fence antes de reescrever o slot
  uint64_t wait_seq;   // seq do submit cujo fence esperar (se wait)
};

constexpr PresentRingStep present_ring_step(uint64_t seq) {
  return PresentRingStep{uint32_t(seq % kPresentRingSlots), seq >= kPresentRingSlots,
                         seq >= kPresentRingSlots ? seq - kPresentRingSlots : 0};
}

}  // namespace ur::present
