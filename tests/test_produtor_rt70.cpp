// rt70 frente B: rastreio produtor (dual ring/histograma/
// watch/cadeia/classificacao). Reproduz a falha do log rt69:
// 381k submits expulsando a transicao do ring unico rt68.
#include "check.hpp"
#include "gs/produtor_rt70.hpp"

using namespace ur::gs::rt70;

static void test_dual_ring_survives_submit_spam() {
  DualRing<64, 192> r;
  // Transicao do quit: SIGNAL id1 fecha SIGID=3, EE limpa,
  // handler sai, ABA limpa.
  r.push(1000, kSignal, 1, 1, 3, 0x2);        // id/mask/path/antes
  r.push(1001, kEeSigWrite, 3, 0, 1, 0);      // antes/depois/busy
  r.push(1002, kHandlerOut, 0, 0, 0, 0);
  r.push(1003, kAbaClear, 0, 0x10bc38, 0, 0);
  // Spam de submit do log rt69 (381028) nao expulsa transicao.
  for (uint32_t i = 0; i < 381028u; ++i)
    r.push(1004 + i, kSubmit, 0x100u, 0xFFFFFFFFu, 0, 0);
  CHECK(r.trans_total == 4);
  CHECK(r.trans_evicted() == 0);
  CHECK(r.hot_total == 381028u);
  CHECK(r.hot_evicted() == 381028u - 64u);
  Event out[8];
  CHECK(r.snapshot_trans(out, 8) == 4);
  CHECK(out[0].kind == kSignal && out[0].a == 1 && out[3].kind == kAbaClear);
  CHECK(out[0].seq < out[3].seq);
  // Seq global ordena quente x transicao.
  Event hot[4];
  CHECK(r.snapshot_hot(hot, 4) == 4);
  CHECK(hot[3].seq == r.seq - 1);
}

static void test_transition_routing() {
  CHECK(!is_transition(kSubmit, 0));
  CHECK(!is_transition(kGifChcr, 0));
  CHECK(is_transition(kSignal, 1));
  CHECK(is_transition(kAbaSet, 1));
  // DMA GIF/VIF quente; SIF/IPU/SPR transicao (bloco perdido).
  CHECK(!is_transition(kDmaStart, 0x1000A000u));  // GIF
  CHECK(!is_transition(kDmaStart, 0x10009000u));  // VIF1
  CHECK(is_transition(kDmaStart, 0x1000C000u));   // SIF0
  CHECK(is_transition(kDmaStart, 0x1000C400u));   // SIF1
  CHECK(is_transition(kDmaStart, 0x1000B000u));   // toIPU
  CHECK(!is_transition(0, 0));
}

static void test_trans_ring_wraps_in_order() {
  DualRing<4, 8> r;
  for (uint32_t i = 0; i < 20u; ++i) r.push(i, kHandlerIn, i, 0, 0, 0);
  CHECK(r.trans_evicted() == 12);
  Event out[8];
  CHECK(r.snapshot_trans(out, 8) == 8);
  for (uint32_t i = 0; i < 8u; ++i) CHECK(out[i].a == 12u + i);
  // Pedir menos que o disponivel pega os mais recentes.
  Event tail[3];
  CHECK(r.snapshot_trans(tail, 3) == 3);
  CHECK(tail[0].a == 17 && tail[2].a == 19);
}

static void test_pc_histogram() {
  PcHistogram<8> h;
  for (int i = 0; i < 50; ++i) h.sample(4, 0x2fa728, 0x2f939c);
  for (int i = 0; i < 30; ++i) h.sample(5, 0x2e5978, 0x2e5978);
  for (int i = 0; i < 5; ++i) h.sample(4, 0x2f7690, 0x2fe310);
  h.sample(4, 0, 0);  // pc zero ignorado
  CHECK(h.total == 85);
  PcHistogram<8>::Slot top[3];
  CHECK(h.top(top, 3) == 3);
  CHECK(top[0].pc == 0x2fa728 && top[0].count == 50 && top[0].thread == 4);
  CHECK(top[1].pc == 0x2e5978 && top[1].count == 30);
  CHECK(top[2].count == 5);
  // Mesmo pc em threads distintas nao mistura.
  h.sample(5, 0x2fa728, 0x1);
  CHECK(h.top(top, 3) == 3 && top[0].count == 50);
  // Overflow contado, nao silencioso.
  PcHistogram<2> small;
  small.sample(1, 0x10, 0);
  small.sample(1, 0x20, 0);
  small.sample(1, 0x30, 0);
  CHECK(small.overflow == 1);
  h.reset();
  CHECK(h.total == 0 && h.top(top, 3) == 0);
}

static void test_watch_table() {
  WatchTable<4> w;
  // ABA parado em 0 durante o freeze: amostras sobem, mudanca 0.
  for (uint64_t ms = 0; ms < 5000; ms += 50)
    CHECK(!w.observe(0x35A27A, 0, ms));
  CHECK(w.entries[0].samples == 100);
  CHECK(w.entries[0].changes == 0);
  // Variavel viva muda e registra quando.
  CHECK(!w.observe(0x930F6A, 1, 0));
  CHECK(w.observe(0x930F6A, 0, 1200));
  CHECK(w.entries[1].changes == 1);
  CHECK(w.entries[1].last_change_ms == 1200);
  CHECK(w.entries[1].value == 0);
}

static void test_chain_table() {
  ChainTable t;
  t.latch(0x1000A000u, 0x70000145u, 0xF0002040u, 0x85B400u, 0,
          0x8001u, 0x10000000u, 87000);
  t.latch(0x1000C000u, 0x145u, 0x981D00u, 0, 0x80u, 0, 0, 86000);
  t.latch(0x1000A000u, 0x145u, 0, 0x900000u, 0, 1, 2, 88000);
  CHECK(t.slots[2].starts == 2 && t.slots[2].tadr == 0x900000u);
  CHECK(t.slots[5].channel == 0x1000C000u && t.slots[5].starts == 1);
  CHECK(channel_slot(0x10008000u) == 0);
  CHECK(channel_slot(0x1000D400u) == 9);
  CHECK(channel_slot(0x1000E000u) == -1);   // DMAC ctrl, nao canal
  CHECK(channel_slot(0x1000A010u) == -1);   // MADR, nao CHCR
  t.latch(0x1000E000u, 1, 0, 0, 0, 0, 0, 0);  // ignorado
}

static void test_classify_wait() {
  // Estado exato do log rt69 no freeze.
  CHECK(classify_wait(true, 0, 0, false, 0, 60000) ==
        Wait::kSifStaleProducer);
  CHECK(classify_wait(true, 0, 0, false, 0, 100) ==
        Wait::kProducerStopped);
  CHECK(classify_wait(false, 0, 0, false, 0, 60000) ==
        Wait::kNotFrozen);
  CHECK(classify_wait(true, 0, 2, false, 0, 0) == Wait::kSignalQueued);
  CHECK(classify_wait(true, 0, 0, true, 0, 0) == Wait::kHandlerBusy);
  CHECK(classify_wait(true, 0, 0, false, 1, 0) ==
        Wait::kCsrPendingUnmasked);
  CHECK(classify_wait(true, 1, 0, false, 0, 0) == Wait::kAbaSetNoSubmit);
  // Audio mudo + save vivo: EE parou de alimentar o IOP.
  CHECK(classify_wait(true, 0, 0, false, 0, 60000, 60000) ==
        Wait::kIopStarvedProducer);
  CHECK(classify_wait(true, 0, 0, false, 0, 60000, 100) ==
        Wait::kSifStaleProducer);
  // Nome do produtor parado preserva o wait_candidate rt69.
  CHECK(wait_name(Wait::kProducerStopped)[0] == 'f');
}

static void test_rt71_sif_flood_aggregated() {
  // Log rt70 quit2: transicao do quit seguida de inundacao
  // k17 (618596 trans, trans48 so k17). Agregacao + snapshot
  // freeze preservam SIGNAL/EE/handler/ABA.
  DualRing<64, 192> r;
  r.push(1000, kSignal, 1, 1, 0xFFFFFFFFu, 0x20003);  // id1 2->3
  r.push(1001, kEeSigWrite, 3, 0, 1, 0);              // EE 3->0
  r.push(1002, kHandlerOut, 0, 0x6100, 0x7c00, 0);
  r.push(1003, kAbaClear, 0, 0x10bc38, 0, 0);
  for (uint32_t i = 0; i < 618596u; ++i)
    r.push(1004 + i, kSifNotify, i, 0, 0, 0);
  CHECK(r.trans_total == 5);
  CHECK(r.trans_evicted() == 0);
  CHECK(r.aggregated_total == 618595u);
  Event out[8];
  CHECK(r.snapshot_trans(out, 8) == 5);
  CHECK(out[0].kind == kSignal && out[0].a == 1);
  CHECK(out[3].kind == kAbaClear);
  CHECK(out[4].kind == kSifNotify && out[4].rep == 618596u);
  CHECK(out[4].ms_last == 1004u + 618595u);
  // Snapshot freeze: inundacao posterior nao expulsa.
  r.freeze_snapshot(2000);
  for (uint32_t i = 0; i < 100000u; ++i)
    r.push(3000 + i, kDmaStart, 0x1000D000u, 0x100, 0, i);
  Event fz[8];
  CHECK(r.frozen_valid);
  CHECK(r.snapshot_frozen(fz, 8) == 5);
  CHECK(fz[0].kind == kSignal && fz[4].kind == kSifNotify);
  // DMA SIF-side agrega por canal; canal distinto nao funde.
  DualRing<4, 16> d;
  d.push(0, kDmaStart, 0x1000D000u, 0x100, 0, 1);
  d.push(1, kDmaStart, 0x1000D000u, 0x100, 0, 2);
  d.push(2, kDmaStart, 0x1000C000u, 0x100, 0, 3);
  CHECK(d.trans_total == 2 && d.aggregated_total == 1);
  // SIGNAL/handler nunca agregam (transicao core intacta).
  DualRing<4, 16> c;
  c.push(0, kSignal, 1, 1, 0, 0);
  c.push(1, kSignal, 1, 1, 0, 0);
  c.push(2, kHandlerIn, 0, 0, 0, 0);
  c.push(3, kHandlerIn, 0, 0, 0, 0);
  CHECK(c.trans_total == 4 && c.aggregated_total == 0);
  CHECK(is_aggregated(kSifNotify, 0));
  CHECK(!is_aggregated(kSignal, 1));
  CHECK(!is_aggregated(kAbaClear, 0));
}

static void test_rt71_classify_producer_sif_alive() {
  // Estado exato quit2 log rt70: ABA0, fila0, handler livre,
  // SIF vivo (age<30ms), RPC congelado (age>=5s), IOP vivo.
  CHECK(classify_wait(true, 0, 0, false, 0, 24, 0, 5111) ==
        Wait::kProducerStoppedSifAliveRpcStale);
  CHECK(classify_wait(true, 0, 0, false, 0, 24, 0, 100) ==
        Wait::kProducerStopped);
  CHECK(classify_wait(true, 0, 0, false, 0, 60000, 0, 60000) ==
        Wait::kSifStaleProducer);
}

static void test_rt72_interleaved_aggregation() {
  // Log rt70 chains: fromSPR n229757 + toSPR n74664 +
  // notify 36442 intercalados. rt71 (so ultimo slot) nao
  // fundia nada e expulsava o core; rt72 funde por chave.
  DualRing<64, 192> r;
  r.push(1000, kSignal, 1, 1, 0xFFFFFFFFu, 0x20003);
  r.push(1001, kEeSigWrite, 3, 0, 1, 0);
  r.push(1002, kHandlerOut, 0, 0x6100, 0x7c00, 0);
  r.push(1003, kAbaClear, 0, 0x10bc38, 0, 0);
  for (uint32_t i = 0; i < 200000u; ++i) {
    r.push(1004 + i, kDmaStart, 0x1000D000u, 0x100, 0, i);
    r.push(1004 + i, kDmaStart, 0x1000D400u, 0x101, 0, i);
    r.push(1004 + i, kSifNotify, i, 0, 0, 0);
    r.push(1004 + i, kRpc, i, 0, 0, 0);
  }
  CHECK(r.trans_total == 8);  // 4 core + 4 chaves agregadas
  CHECK(r.trans_evicted() == 0);
  CHECK(r.aggregated_total == 4u * 199999u);
  Event out[48];
  CHECK(r.snapshot_diag(out, 48) == 8);
  CHECK(out[0].kind == kSignal && out[3].kind == kAbaClear);
  CHECK(out[4].rep == 200000u && out[7].rep == 200000u);
  // Freeze + inundacao posterior: snapshot intacto.
  r.freeze_snapshot(5000);
  for (uint32_t i = 0; i < 50000u; ++i)
    r.push(6000 + i, kHandlerIn, i, 0, 0, 0);
  CHECK(r.snapshot_diag(out, 48) == 8);
  CHECK(out[0].kind == kSignal);
}

static void test_rt72_diag_keeps_core_behind_spam() {
  // Spam nao-agregado (ack/IMR) depois do core: trans48
  // comum perderia o SIGNAL; snapshot_diag garante core.
  DualRing<64, 192> r;
  r.push(0, kSignal, 1, 1, 0, 0x20003);
  r.push(1, kAbaClear, 0, 0x10bc38, 0, 0);
  for (uint32_t i = 0; i < 190u; ++i)
    r.push(2 + i, kAckCsr, 1, 0, 0, 0);
  Event out[48];
  CHECK(r.snapshot_diag(out, 48) == 48);
  bool sig = false, aba = false;
  for (int i = 0; i < 48; ++i) {
    sig = sig || out[i].kind == kSignal;
    aba = aba || out[i].kind == kAbaClear;
  }
  CHECK(sig && aba);
  for (int i = 1; i < 48; ++i) CHECK(out[i].seq > out[i-1].seq);
}

int main() {
  test_dual_ring_survives_submit_spam();
  test_transition_routing();
  test_trans_ring_wraps_in_order();
  test_pc_histogram();
  test_watch_table();
  test_chain_table();
  test_classify_wait();
  test_rt71_sif_flood_aggregated();
  test_rt71_classify_producer_sif_alive();
  test_rt72_interleaved_aggregation();
  test_rt72_diag_keeps_core_behind_spam();
  return TEST_RESULT();
}
