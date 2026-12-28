// rt75 frente B: quit produtor em conjunto (logica pura).
// Log base rt74 4csu: crash abrupto 13,41 s no stream da
// abertura (IPU/SIFDMA), quit nao exercitado, audio so
// peak_win=16. Audio que pegou fica intocado.
#include "check.hpp"
#include "gs/produtor_rt75.hpp"

using namespace ur::gs::rt75;

static void test_defer_preserve() {
  // Sem escrita CHCR desde o set: flush normal zera/limpa.
  CHECK(!defer_preserve_channel(7u, 7u));
  // Guest reutilizou o canal (give-up do STR guard):
  // preserva STR/TADR do DMA novo.
  CHECK(defer_preserve_channel(7u, 8u));
  CHECK(defer_preserve_channel(7u, 9u));
}

static void test_unmask_dup() {
  CHECK(dstat_unmask_should_queue(false));
  CHECK(!dstat_unmask_should_queue(true));
}

static void test_iop_drain() {
  CHECK(iop_drain_enter(0u));
  CHECK(!iop_drain_enter(1u));
  CHECK(!iop_drain_enter(3u));
  CHECK(iop_drain_round_ok(0u));
  CHECK(iop_drain_round_ok(kIopDrainMaxRounds - 1u));
  CHECK(!iop_drain_round_ok(kIopDrainMaxRounds));
  CHECK(!iop_drain_round_ok(kIopDrainMaxRounds + 5u));
}

static void test_worker_recheck() {
  CHECK(gate_worker_recheck_hold(true));
  CHECK(!gate_worker_recheck_hold(false));
}

int main() {
  test_defer_preserve();
  test_unmask_dup();
  test_iop_drain();
  test_worker_recheck();
  return TEST_RESULT();
}
