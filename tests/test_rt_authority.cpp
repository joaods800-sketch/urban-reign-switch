// tests/test_rt_authority.cpp — rt69 Frente A autoridade unica.
#include "check.hpp"
#include "gs/rt_authority.hpp"

using namespace ur::gs;

int main() {
  // Present fonte unica.
  CHECK(rt69_present_decide(false, false, 0) ==
        Rt69Present::NewComplete);
  CHECK(rt69_present_decide(false, true, 999) ==
        Rt69Present::NewComplete);
  // Desenho com autoridade mesma chave: repete a autoridade,
  // nunca Live parcial nem fallback CPU (mesmo expirada).
  CHECK(rt69_present_decide(true, true, 0) ==
        Rt69Present::RepeatAuthority);
  CHECK(rt69_present_decide(true, true,
                            kRt69MaxRepeatStreak - 1) ==
        Rt69Present::RepeatAuthority);
  // Teto de streak: bootstrap nomeado, nunca congela sem fim.
  CHECK(rt69_present_decide(true, true, kRt69MaxRepeatStreak) ==
        Rt69Present::BootstrapCpu);
  // Sem autoridade: bootstrap (boot/chave nova), contado.
  CHECK(rt69_present_decide(true, false, 0) ==
        Rt69Present::BootstrapCpu);

  // HUD mesmo frame; refresh sobre held proibido por ausencia.
  CHECK(!rt69_hud_refresh_onto_held_allowed());
  CHECK(rt69_hud_same_frame(7, 7, true));
  CHECK(!rt69_hud_same_frame(8, 7, true));   // HUD novo/cena velha
  CHECK(!rt69_hud_same_frame(7, 7, false));  // parcial nunca

  // Unique honesto.
  CHECK(rt69_unique_candidate(Rt69Present::NewComplete, true,
                              true));
  CHECK(!rt69_unique_candidate(Rt69Present::NewComplete, true,
                               false));  // mesmo conteudo
  CHECK(!rt69_unique_candidate(Rt69Present::NewComplete, false,
                               true));  // snapshot recusado
  CHECK(!rt69_unique_candidate(Rt69Present::RepeatAuthority,
                               true, true));  // repeat nunca
  CHECK(!rt69_unique_candidate(Rt69Present::BootstrapCpu, true,
                               true));

  // Barreira: disjunto nao flusha, touch exato parcial, sem
  // touch e teto (full contado), nunca silencioso.
  CHECK(rt69_barrier_decide(true, false) ==
        Rt69Barrier::NoFlush);
  CHECK(rt69_barrier_decide(true, true) ==
        Rt69Barrier::PartialExact);
  CHECK(rt69_barrier_decide(false, false) ==
        Rt69Barrier::FullCeiling);
  CHECK(rt69_barrier_decide(false, true) ==
        Rt69Barrier::FullCeiling);

  // Gate janela: seed+rb <5% base, matpartial/hud/live zero,
  // source_switch <1%.
  CHECK(rt69_window_ok(10, 10, 1000, 0, 0, 30, 0, 0));
  CHECK(!rt69_window_ok(30, 30, 1000, 0, 0, 30, 0, 0));  // 6%
  CHECK(!rt69_window_ok(10, 10, 0, 0, 0, 30, 0, 0));  // sem base
  CHECK(!rt69_window_ok(10, 10, 1000, 1, 0, 30, 0, 0));
  CHECK(!rt69_window_ok(10, 10, 1000, 0, 0, 30, 1, 0));
  CHECK(!rt69_window_ok(10, 10, 1000, 0, 0, 30, 0, 1));
  CHECK(!rt69_window_ok(10, 10, 1000, 0, 1, 30, 0, 0));  // 3,3%
  CHECK(rt69_window_ok(10, 10, 1000, 0, 1, 300, 0, 0));  // 0,33%
  // rt70 hazard: leitura cruzando dirty e o unico hazard
  // real; escrita exata subtrai sem readback; escrita bbox
  // sem leitura nomeada (alvo zero, nao silenciosa).
  CHECK(rt70_hazard_decide(true, true, true) ==
        Rt70Hazard::ReadOverlap);
  CHECK(rt70_hazard_decide(true, false, false) ==
        Rt70Hazard::ReadOverlap);
  CHECK(rt70_hazard_decide(false, false, false) ==
        Rt70Hazard::NoOverlap);
  CHECK(rt70_hazard_decide(false, true, true) ==
        Rt70Hazard::WriteExactSub);
  CHECK(rt70_hazard_decide(false, true, false) ==
        Rt70Hazard::WriteInexact);
  // Gate rt70: matpartial=0 + seed+rb<5% base + writeonly=0.
  CHECK(rt70_window_ok(10, 10, 1000, 0, 0, 0, 0));
  CHECK(!rt70_window_ok(10, 10, 1000, 1, 0, 0, 0));
  CHECK(!rt70_window_ok(10, 10, 1000, 0, 1, 0, 0));
  CHECK(!rt70_window_ok(30, 30, 1000, 0, 0, 0, 0));
  CHECK(!rt70_window_ok(10, 10, 0, 0, 0, 0, 0));
  CHECK(!rt70_window_ok(10, 10, 1000, 0, 0, 1, 0));
  CHECK(!rt70_window_ok(10, 10, 1000, 0, 0, 0, 1));
  // rt70 dual->exact: so bloqueia sem dual E sem exact.
  CHECK(rt70_dual_divert_ok(0, 0, 0));
  CHECK(rt70_dual_divert_ok(2, 0, 0));
  CHECK(!rt70_dual_divert_ok(1, 0, 0));
  CHECK(rt70_dual_divert_ok(1, 0, 1));   // fl7e: sonda clamp, exact sim
  CHECK(rt70_dual_divert_ok(1, 0, -1));  // sink decide/recusa contado
  CHECK(rt70_dual_divert_ok(1, 1, 0));
  CHECK(rt70_dual_divert_ok(1, -1, 0));
  // rt75: sprite dual C>128 CPU (rt69 menu/HUD/Capcom);
  // tri dual segue exact; sonda ok desvia sprite.
  CHECK(rt75_dual_sprite_cpu(1, true, 0));
  CHECK(!rt75_dual_sprite_cpu(1, false, 0));  // tri combate
  CHECK(!rt75_dual_sprite_cpu(1, true, 1));
  CHECK(!rt75_dual_sprite_cpu(1, true, -1));
  CHECK(!rt75_dual_sprite_cpu(0, true, 0));
  CHECK(!rt75_dual_sprite_cpu(2, true, 0));
  CHECK(rt75_window_ok(0, 0, 0, 0));
  CHECK(!rt75_window_ok(1, 0, 0, 0));
  CHECK(!rt75_window_ok(0, 1, 0, 0));
  return TEST_RESULT();
}
