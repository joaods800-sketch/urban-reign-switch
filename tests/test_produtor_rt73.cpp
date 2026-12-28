// rt73 frente B: causas quit em conjunto (logica pura).
#include "check.hpp"
#include "gs/produtor_rt73.hpp"

using namespace ur::gs::rt73;

static void test_siglblid_half_write() {
  // EE leu SIGLBLID=0x2 (id2), SIGNAL id1 aplicou -> 0x3,
  // EE escreve metade alta LBLID=0x10: lo atual (0x3)
  // preservado, nao o lo velho da leitura (0x2).
  const uint64_t r = siglblid_half_write(0x2ull, 0x3ull, 4u, 0x10u);
  CHECK(r == 0x0000001000000003ull);
  // Escrita metade baixa apos SIGNAL novo: bit aplicado
  // depois da leitura preservado (regra rt69).
  const uint64_t r2 = siglblid_half_write(0x2ull, 0x3ull, 0u, 0x0u);
  CHECK(r2 == 0x1ull);
  // Sem mudanca desde a leitura: escrita pura nas 2 metades.
  CHECK(siglblid_half_write(0x5ull, 0x5ull, 0u, 0x7u) == 0x7ull);
  CHECK(siglblid_half_write(0x5ull, 0x5ull, 4u, 0x9u) ==
        0x0000000900000005ull);
  // LABEL aplicado na alta depois da leitura + EE escreve
  // baixa: alta nova preservada.
  const uint64_t before = 0x0000000A00000003ull;
  CHECK(siglblid_half_write(0x3ull, before, 0u, 0x0u) ==
        0x0000000A00000000ull);
}

static void test_defer_hold() {
  CHECK(defer_hold(false, false, false) == DeferHold::kFlush);
  CHECK(defer_hold(true, false, false) == DeferHold::kWorkerBusy);
  CHECK(defer_hold(false, true, false) ==
        DeferHold::kSignalQueued);
  CHECK(defer_hold(false, false, true) ==
        DeferHold::kHandlerBusy);
  // Worker ocupado domina (ordem de contagem estavel).
  CHECK(defer_hold(true, true, true) == DeferHold::kWorkerBusy);
}

static void test_iop_residue() {
  CHECK(!iop_residue_post(0, 8192, 100, false));
  CHECK(iop_residue_post(8192, 8192, 0, false));
  CHECK(!iop_residue_post(100, 8192, 1, false));   // novo: espera
  CHECK(iop_residue_post(100, 8192, 2, false));    // velho: posta
  CHECK(!iop_residue_post(100, 8192, 100, true));  // worker ocupado
}

static void test_audio_stale() {
  CHECK(!audio_flush_stale(0, 1000));
  CHECK(!audio_flush_stale(100, 149));
  CHECK(audio_flush_stale(100, 150));
}

int main() {
  test_siglblid_half_write();
  test_defer_hold();
  test_iop_residue();
  test_audio_stale();
  return TEST_RESULT();
}
