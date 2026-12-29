// tests/test_telemetria_rt76.cpp — rt76 so telemetria.
#include "check.hpp"
#include "gs/telemetria_rt76.hpp"

using namespace ur::gs::rt76;

int main() {
  // Percentis exatos sobre o anel retido.
  IntervalRing<8> r;
  CHECK(r.percentile(50) == 0 && r.total == 0);
  for (uint32_t v : {10u, 20u, 30u, 40u, 50u, 60u, 70u, 80u})
    r.push(v);
  CHECK(r.kept == 8 && r.total == 8);
  CHECK(r.percentile(50) == 40);
  CHECK(r.percentile(95) == 80);
  CHECK(r.percentile(99) == 80);
  CHECK(r.max_ms() == 80);
  r.push(5);  // expulsa o 10 (anel limitado, total segue)
  CHECK(r.kept == 8 && r.total == 9);
  CHECK(r.percentile(50) == 40);

  // Fase: sem declaracao nunca inventa combate/menu.
  CHECK(phase_estimated(0, false) == Phase::Boot);
  CHECK(phase_estimated(29, true) == Phase::Boot);
  CHECK(phase_estimated(100, true) == Phase::Filme);
  CHECK(phase_estimated(1000, false) == Phase::Unknown);
  CHECK(phase_from_text("combate\n") == Phase::Combate);
  CHECK(phase_from_text("missao") == Phase::Missao);
  CHECK(phase_from_text("quit ") == Phase::Quit);
  CHECK(phase_from_text("pause") == Phase::Pause);
  CHECK(phase_from_text("menu") == Phase::Menu);
  CHECK(phase_from_text("logo") == Phase::Logo);
  CHECK(phase_from_text("lixo") == Phase::Unknown);
  CHECK(phase_from_text(nullptr) == Phase::Unknown);
  CHECK(phase_from_text("combateX") == Phase::Unknown);

  // Silencio esperado: abertura sim, combate nao.
  CHECK(audio_silence_expected(Phase::Boot));
  CHECK(audio_silence_expected(Phase::Filme));
  CHECK(!audio_silence_expected(Phase::Combate));
  CHECK(!audio_silence_expected(Phase::Missao));

  // Clock dwyc: pedido != efetivo; rc 0x4b59 decodificado.
  ClockReading efetivo{1785, 1600, 768};
  ClockReading pedido{1785, 1600, 460};
  CHECK(efetivo.known() && !efetivo.same(pedido));
  CHECK(efetivo.same(ClockReading{1785, 1600, 768}));
  CHECK(!ClockReading{}.known());
  CHECK(result_module(0x4b59) == 0x159);
  CHECK(result_description(0x4b59) == 0x25);
  CHECK(result_module(0) == 0 && result_description(0) == 0);

  // Atlas dwyc: 1474560 + 0 + 6914048 == 4096*2048.
  CHECK(atlas_sum_closed(1474560, 0, 6914048, 4096ull * 2048));
  CHECK(!atlas_sum_closed(1474560, 0, 6914047, 4096ull * 2048));
  CHECK(!atlas_sum_closed(0, 0, 0, 0));

  // Janela de combate: presented sozinho nunca basta.
  CHECK(combat_window_ok(true, 900, true, 400));
  CHECK(!combat_window_ok(true, 899, true, 400));
  CHECK(!combat_window_ok(false, 5000, true, 400));
  CHECK(!combat_window_ok(true, 900, false, 400));
  CHECK(!combat_window_ok(true, 900, true, 0));
  return 0;
}
