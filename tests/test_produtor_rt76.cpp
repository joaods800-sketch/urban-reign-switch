// rt76 frente B: quit/produtor (logica pura).
// CTTR MIT contador SIF sem handler por sid; RECVX MIT
// wait orfao reportado; un5/vcs GPL so ideia (IOP x spin
// EE, shutdown GS antes de sair, breadcrumb crash).
// Audio intocado; sem escrever ABA/fabricar sinal.
#include "check.hpp"
#include "gs/produtor_rt76.hpp"
#include <cstring>

using namespace ur::gs::rt76;

static void test_nohandler() {
  NoHandlerTable<4> t;
  CHECK(t.total == 0 && t.top() == nullptr);
  CHECK(t.record(0x80000701u, 3u, 1u, 100u));  // slot novo
  CHECK(!t.record(0x80000701u, 4u, 1u, 200u)); // soma
  CHECK(t.record(0x80000001u, 0u, 0u, 300u));
  CHECK(t.total == 3 && t.distinct() == 2);
  CHECK(t.top() && t.top()->sid == 0x80000701u &&
        t.top()->count == 2 && t.top()->last_fn == 4u);
  CHECK(t.last_sid == 0x80000001u && t.last_ms == 300u);
  // Capacidade: sid novo alem do limite conta overflow,
  // total nunca perde comando sem handler.
  CHECK(t.record(0x10u, 0u, 0u, 400u));
  CHECK(t.record(0x11u, 0u, 0u, 500u));
  CHECK(!t.record(0x12u, 0u, 0u, 600u));
  CHECK(!t.record(0x13u, 0u, 0u, 700u));
  CHECK(t.distinct() == 4 && t.overflow_distinct == 2);
  CHECK(t.total == 7);
  // Sid conhecido continua somando mesmo com tabela cheia.
  CHECK(!t.record(0x10u, 9u, 0u, 800u));
  CHECK(t.overflow_distinct == 2 && t.total == 8);
}

static void test_wait_orphan() {
  WaitInputs in;
  in.flag_b = 0;
  in.gif_age_s = 9;
  in.aba_age_s = 9;
  // Tudo velho, fila vazia: orfao REPORTADO, esperado
  // nomeado (handler GS que seta ABA), nada liberado.
  WaitVerdict v = classify_wait(in);
  CHECK(v.orphan);
  CHECK(v.expected == Producer::GsHandlerFlagB);
  CHECK(v.last_alive == Producer::None);
  CHECK(std::strcmp(producer_name(v.expected),
                    "gs_handler_10bc38_flagB") == 0);
  // SIF vivo recente: produtor identificavel, nao orfao.
  in.sif_age_ms = 100;
  v = classify_wait(in);
  CHECK(!v.orphan && v.last_alive == Producer::SifRpcIop);
  // Fila IOP pendente: produtor e o worker.
  in.sif_age_ms = 999999;
  in.iop_queue_depth = 3;
  v = classify_wait(in);
  CHECK(!v.orphan && v.last_alive == Producer::IopWorker);
  // Defer pendente tem prioridade de nomeacao.
  in.defer_pending = 1;
  v = classify_wait(in);
  CHECK(!v.orphan && v.last_alive == Producer::DmacDefer);
  // Congelado curto nao e orfao ainda.
  in.defer_pending = 0;
  in.iop_queue_depth = 0;
  in.gif_age_s = 3;
  v = classify_wait(in);
  CHECK(!v.orphan);
  // flagB setado: esperado e completacao SIF/RPC/IOP.
  in.gif_age_s = 9;
  in.flag_b = 1;
  v = classify_wait(in);
  CHECK(v.orphan && v.expected == Producer::SifRpcIop);
  // ABA mexeu ha pouco: produtor guest vivo, nao orfao.
  in.aba_age_s = 1;
  v = classify_wait(in);
  CHECK(!v.orphan);
}

static void test_residue_spin() {
  // Batch cheio posta sempre; vazio nunca.
  CHECK(residue_action(8192, 8192, 0, true) ==
        ResidueAction::PostBatch);
  CHECK(residue_action(0, 8192, 999, false) ==
        ResidueAction::Hold);
  // rt73 mantido: residuo >=2 ms com worker ocioso.
  CHECK(residue_action(100, 8192, 2, false) ==
        ResidueAction::PostIdle);
  CHECK(residue_action(100, 8192, 1, false) ==
        ResidueAction::Hold);
  // rt76: residuo velho posta mesmo com worker ocupado
  // (join drena completacao real; sem evento inventado).
  CHECK(residue_action(100, 8192, 49, true) ==
        ResidueAction::Hold);
  CHECK(residue_action(100, 8192, 50, true) ==
        ResidueAction::PostBusyOld);
  CHECK(residue_action(100, 8192, 5000, true) ==
        ResidueAction::PostBusyOld);
  // Yield do spin do join: periodico, nunca no zero.
  CHECK(!join_spin_should_yield(0));
  CHECK(!join_spin_should_yield(1023));
  CHECK(join_spin_should_yield(1024));
  CHECK(join_spin_should_yield(2048));
  CHECK(!join_spin_should_yield(2049));
}

static void test_shutdown_crumb() {
  CHECK(shutdown_step_ok(ShutdownStep::RequestStop,
                         ShutdownStep::IopJoin));
  CHECK(shutdown_step_ok(ShutdownStep::IopJoin,
                         ShutdownStep::GsClose));
  CHECK(shutdown_step_ok(ShutdownStep::GsClose,
                         ShutdownStep::PresentClose));
  // Pular GS ou fechar present antes do GS: fora de ordem.
  CHECK(!shutdown_step_ok(ShutdownStep::IopJoin,
                          ShutdownStep::PresentClose));
  CHECK(!shutdown_step_ok(ShutdownStep::PresentClose,
                          ShutdownStep::GsClose));
  CHECK(std::strcmp(shutdown_step_name(ShutdownStep::GsClose),
                    "gs_close") == 0);
  // Breadcrumb: critico so transicao/congelado.
  CHECK(crumb_is_critical(Crumb::GifFreeze, false));
  CHECK(crumb_is_critical(Crumb::GifResume, false));
  CHECK(crumb_is_critical(Crumb::AbaSet, true));
  CHECK(!crumb_is_critical(Crumb::AbaSet, false));
  CHECK(!crumb_is_critical(Crumb::Rpc, true));
  CrumbRing<4> r;
  CHECK(r.last() == nullptr && r.at(0) == nullptr);
  r.push(Crumb::Rpc, 10, 0x80000701u, 0);
  r.push(Crumb::GifFreeze, 20, 1, 0);
  r.push(Crumb::AbaSet, 30, 0x10bc38u, 2);
  CHECK(r.total == 3 && r.last()->kind == Crumb::AbaSet);
  CHECK(r.at(1)->kind == Crumb::GifFreeze);
  CHECK(r.at(3) == nullptr);
  // Anel sobrescreve o mais velho sem perder o ultimo.
  r.push(Crumb::SifNotify, 40, 0, 0);
  r.push(Crumb::GifResume, 50, 0, 1);
  CHECK(r.total == 5 && r.last()->kind == Crumb::GifResume);
  CHECK(r.at(3)->kind == Crumb::GifFreeze);
  CHECK(std::strcmp(crumb_name(Crumb::GifResume),
                    "gif_resume") == 0);
}

int main() {
  test_nohandler();
  test_wait_orphan();
  test_residue_spin();
  test_shutdown_crumb();
  return TEST_RESULT();
}
