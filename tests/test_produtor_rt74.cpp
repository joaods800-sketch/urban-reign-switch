// rt74 frente B: quit produtor em conjunto (logica pura).
// Log base rt73 1qd2: defer_flush=24328 > defer_set=24321
// (conclusao duplicada), produtor congelado ~67,7 s sem
// marcador quit, audio pegou (peak 32765 coherent=1) e
// fica intocado.
#include "check.hpp"
#include "gs/produtor_rt74.hpp"

using namespace ur::gs::rt74;

static void test_defer_claim() {
  // Dois flush concorrentes: o 1o leva n, o 2o leva 0 --
  // nunca os dois emitem a mesma conclusao (flush<=set).
  uint32_t count = 3u;
  CHECK(defer_claim(count) == 3u);
  CHECK(count == 0u);
  CHECK(defer_claim(count) == 0u);
  // Set depois do claim: count novo, claim seguinte leva.
  count += 1u;
  CHECK(defer_claim(count) == 1u);
}

static void test_defer_stranded() {
  // Count sem bit pending = encalhado (pending limpo apos
  // o set): flush precisa entrar mesmo com pending=0.
  CHECK(defer_stranded(0u, 0x2u, 1u));
  CHECK(!defer_stranded(0x2u, 0x2u, 1u));
  CHECK(!defer_stranded(0u, 0x2u, 0u));
  const uint32_t none[3] = {0u, 0u, 0u};
  const uint32_t some[3] = {0u, 1u, 0u};
  CHECK(!defer_any_work(0u, none));
  CHECK(defer_any_work(0u, some));
  CHECK(defer_any_work(0x1u, none));
}

static void test_gate_recheck() {
  // 1a amostra liberava, handler comecou: segura.
  CHECK(gate_recheck_hold(true, false, true));
  CHECK(gate_recheck_hold(true, true, false));
  // Nada mudou: flush segue.
  CHECK(!gate_recheck_hold(true, false, false));
  // Ja estava segurado na 1a amostra: nao e recheck.
  CHECK(!gate_recheck_hold(false, true, true));
}

static void test_dstat_unmask() {
  // dstat 1qd2: status=0x317 mask=0. Ligar mascara dos
  // canais 0/1/2 com status pendente re-dispara os 3.
  CHECK(dstat_unmask_dispatch(0u, 0x7u, 0x317u) == 0x7u);
  // Mascara ja ligada: nada novo.
  CHECK(dstat_unmask_dispatch(0x7u, 0x7u, 0x317u) == 0u);
  // Ligar canal sem status: nada.
  CHECK(dstat_unmask_dispatch(0u, 0x8u, 0x317u) == 0u);
  // Desligar mascara: nada.
  CHECK(dstat_unmask_dispatch(0x7u, 0u, 0x317u) == 0u);
  // Bits fora de 0..9 ignorados.
  CHECK(dstat_unmask_dispatch(0u, 0xFFFFu, 0xFFFFu) ==
        0x3FFu);
}

int main() {
  test_defer_claim();
  test_defer_stranded();
  test_gate_recheck();
  test_dstat_unmask();
  return TEST_RESULT();
}
