// tests/test_cutscene_ring.cpp
// rt69 frente C: ring 3 frames + relogio de audio + drop/repeat +
// quarentena fence + gate shadow->serve + paridade CSC shader x
// guest. Relogio simulado deterministico, sem assets.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include "check.hpp"
#include "present/cutscene_ring.hpp"

using namespace ur::present;

static int64_t dur2997() { return 1001000 / 30; }  // 33366us

int main() {
  // --- CSC: valores conhecidos + paridade shader x guest +-1 ---
  {
    // Preto limited Y=16,Cb=Cr=128 -> 0,0,0; branco Y=235 -> ~255.
    Rgb8 black = csc_bt601_guest(16, 128, 128);
    CHECK(black.r == 0 && black.g == 0 && black.b == 0);
    Rgb8 white = csc_bt601_guest(235, 128, 128);
    CHECK(white.r >= 254 && white.g >= 254 && white.b >= 254);
    int maxdiff = 0;
    for (int y = 0; y <= 255; y += 7)
      for (int cb = 0; cb <= 255; cb += 11)
        for (int cr = 0; cr <= 255; cr += 13) {
          Rgb8 a = csc_bt601_guest(y, cb, cr);
          Rgb8 b = csc_bt601_shader_ref(y, cb, cr);
          auto d = [](int x, int z) { return x > z ? x - z : z - x; };
          int m = d(a.r, b.r);
          if (d(a.g, b.g) > m) m = d(a.g, b.g);
          if (d(a.b, b.b) > m) m = d(a.b, b.b);
          if (m > maxdiff) maxdiff = m;
        }
    std::printf("csc shader-vs-guest maxdiff=%d\n", maxdiff);
    CHECK(maxdiff <= 1);
  }
  // --- Aspect fit ---
  {
    auto r = cutscene_aspect_fit(640, 448, 1280, 720);
    CHECK(r.h == 720 && r.w == 1028 && r.x == 126 && r.y == 0);
    auto r2 = cutscene_aspect_fit(1280, 720, 1280, 720);
    CHECK(r2.x == 0 && r2.y == 0 && r2.w == 1280 && r2.h == 720);
    CHECK(cutscene_aspect_fit(0, 448, 1280, 720).w == 0);
  }
  // --- Steady 29,97 -> vsync 60Hz: apresenta todos, repeat ~1:1 ---
  {
    CutsceneRing ring;
    ring.set_frame_rate(30000.0 / 1001.0);
    const int64_t dur = ring.frame_dur_us;
    uint64_t next_push = 0, seq = 0;
    int64_t media = 0;
    // Produtor adiantado 2 frames; consumidor a cada 16667us.
    for (int tick = 0; tick < 600; ++tick) {
      while (next_push < 300 &&
             int64_t(next_push) * dur - media <= 2 * dur) {
        auto pr = ring.push(ring.gen, next_push, int64_t(next_push) * dur,
                            640, 448, 0xabc + next_push, media);
        if (pr == CutscenePush::Full) break;
        CHECK(pr == CutscenePush::Ok);
        ++next_push;
      }
      int slot = -1;
      ring.poll(media, seq, &slot);
      ring.fence_ack(seq);  // GPU conclui no tick
      ++seq;
      media += 16667;
    }
    std::printf("steady pushed=%llu presented=%llu repeats=%llu "
                "starved=%llu drop_old=%llu drop_late=%llu occ=%u\n",
                (unsigned long long)ring.cnt.pushed,
                (unsigned long long)ring.cnt.presented,
                (unsigned long long)ring.cnt.repeats,
                (unsigned long long)ring.cnt.starved,
                (unsigned long long)ring.cnt.drop_due_old,
                (unsigned long long)ring.cnt.drop_late, ring.occupancy());
    CHECK(ring.cnt.presented >= 290);
    CHECK(ring.cnt.drop_late == 0);
    CHECK(ring.cnt.closes(ring.ready_occupancy()));
  }
  // --- Spike de decode 150ms: repete, depois dropa atrasado e volta ---
  {
    CutsceneRing ring;
    ring.set_frame_rate(30000.0 / 1001.0);
    const int64_t dur = ring.frame_dur_us;
    int slot = -1;
    CHECK(ring.push(ring.gen, 0, 0, 640, 448, 1, 0) == CutscenePush::Ok);
    CHECK(ring.poll(0, 0, &slot) == CutscenePoll::PresentNew);
    ring.fence_ack(0);
    // 150ms sem frame novo: repeats, nunca starved (ha anterior).
    for (int i = 1; i <= 9; ++i)
      CHECK(ring.poll(i * 16667, uint64_t(i), &slot) ==
            CutscenePoll::Repeat);
    CHECK(ring.cnt.starved == 0);
    // Decode volta aos 150ms: ring enche (backpressure ate o poll),
    // poll apresenta o due mais novo e dropa due antigos.
    CHECK(ring.push(ring.gen, 1, dur, 640, 448, 2, 120000) ==
          CutscenePush::Ok);
    CHECK(ring.push(ring.gen, 2, 2 * dur, 640, 448, 3, 120000) ==
          CutscenePush::Ok);
    // rt76c anel 8: burst nao bate Full (era 3, segurava decode)
    CHECK(ring.push(ring.gen, 3, 3 * dur, 640, 448, 4, 120000) ==
          CutscenePush::Ok);
    CHECK(ring.poll(120000, 20, &slot) == CutscenePoll::PresentNew);
    CHECK(ring.slots[slot].index == 3);  // due mais novo
    ring.fence_ack(20);
    CHECK(ring.push(ring.gen, 4, 4 * dur, 640, 448, 5, 120000) ==
          CutscenePush::Ok);
    CHECK(ring.poll(120000, 21, &slot) == CutscenePoll::PresentNew);
    CHECK(ring.slots[slot].index == 4);
    CHECK(ring.cnt.drop_due_old == 2);  // 1,2 preteridos
    CHECK(ring.cnt.closes(ring.ready_occupancy()));
  }
  // --- rt72 overload: mais novo atrasado APRESENTA (nao congela);
  // atrasado com mais novo Ready dropa (sync de burst) ---
  {
    CutsceneRing ring;
    const int64_t dur = dur2997();
    int slot = -1;
    ring.push(ring.gen, 0, 0, 640, 448, 1, 0);
    CHECK(ring.poll(0, 0, &slot) == CutscenePoll::PresentNew);
    ring.fence_ack(0);
    // Frame 1 so chega aos 200ms (5 duracoes atrasado) e e o mais
    // novo: apresenta. Regra antiga dropava e congelava em repeat
    // p/ sempre no ritmo real (~5,3 pics/s do log rt70).
    ring.push(ring.gen, 1, dur, 640, 448, 2, 200000);
    CHECK(ring.poll(200000, 1, &slot) == CutscenePoll::PresentNew);
    CHECK(ring.slots[slot].index == 1);
    CHECK(ring.cnt.drop_late == 0);
    ring.fence_ack(1);
    // Burst: frame 2 due velho + frame 3 futuro Ready: best=2
    // atrasado com mais novo Ready -> drop_late + repeat; frame 3
    // apresenta no PTS dele (legenda/sync sem deriva de burst).
    ring.push(ring.gen, 2, 2 * dur, 640, 448, 3, 200000);
    ring.push(ring.gen, 3, 200000 + dur, 640, 448, 4, 200000);
    CHECK(ring.poll(200000, 2, &slot) == CutscenePoll::Repeat);
    CHECK(ring.cnt.drop_late == 1);
    CHECK(ring.poll(200000 + dur, 3, &slot) ==
          CutscenePoll::PresentNew);
    CHECK(ring.slots[slot].index == 3);
    CHECK(ring.cnt.closes(ring.ready_occupancy()));
  }
  // --- Quarentena fence: slot em voo nunca e reusado ---
  {
    CutsceneRing ring;
    int s0 = -1, s1 = -1, s2 = -1, sx = -1;
    ring.push(ring.gen, 0, 0, 640, 448, 1, 0, &s0);
    CHECK(ring.poll(0, 10, &sx) == CutscenePoll::PresentNew && sx == s0);
    ring.push(ring.gen, 1, dur2997(), 640, 448, 2, 0, &s1);
    CHECK(ring.poll(dur2997(), 11, &sx) == CutscenePoll::PresentNew &&
          sx == s1);
    // s0 segue Presenting (fence 10 nao ack): push usa o 3o slot.
    ring.push(ring.gen, 2, 2 * dur2997(), 640, 448, 3, dur2997(), &s2);
    CHECK(s2 != s0 && s2 != s1);
    // rt76c anel 8 cheio: backpressure, nunca sobrescreve.
    for (uint64_t i = 3; i < 8; ++i)
      CHECK(ring.push(ring.gen, i, int64_t(i) * dur2997(), 640,
                      448, 4 + i, 2 * dur2997()) ==
            CutscenePush::Ok);
    CHECK(ring.cnt.ahead_max == 8);
    CHECK(ring.push(ring.gen, 8, 8 * dur2997(), 640, 448, 12,
                    2 * dur2997()) == CutscenePush::Full);
    ring.fence_ack(10);  // fence do submit de s0 sinalizou
    CHECK(ring.slots[s0].state == CutsceneSlotState::Free);
    CHECK(ring.push(ring.gen, 8, 8 * dur2997(), 640, 448, 12,
                    2 * dur2997(), &sx) == CutscenePush::Ok);
    CHECK(sx == s0);
  }
  // --- Janela de avanco + dims + geracao ---
  {
    CutsceneRing ring;
    CHECK(ring.push(ring.gen, 0, 240000, 640, 448, 1, 0) ==
          CutscenePush::Ok);  // rt76c lead 240ms adiantado
    CHECK(ring.push(ring.gen, 1, 300000, 640, 448, 1, 0) ==
          CutscenePush::TooFarAhead);
    CHECK(ring.push(ring.gen, 0, 0, 1920, 1080, 1, 0) ==
          CutscenePush::BadDims);
    CHECK(ring.push(ring.gen + 1, 0, 0, 640, 448, 1, 0) ==
          CutscenePush::StaleGen);
    ring.push(ring.gen, 0, 0, 640, 448, 1, 0);
    ring.push(ring.gen, 1, dur2997(), 640, 448, 2, 0);
    ring.bump_generation();  // skip do filme
    CHECK(ring.occupancy() == 0);
    CHECK(ring.cnt.drop_gen == 3);  // incl. lead 240ms
    int slot = -1;
    CHECK(ring.poll(0, 0, &slot) == CutscenePoll::Starved);
    CHECK(ring.cnt.closes(ring.ready_occupancy()));
  }
  // --- Relogio de audio mestre + fallback mono sem salto ---
  {
    CutsceneAudioClock clk;
    clk.anchor(0, 1000000);
    bool from_audio = true;
    // Sem produtor de audio: mono ancorado.
    CHECK(clk.media_us(1000000, &from_audio) == 0 && !from_audio);
    CHECK(clk.media_us(1033333) == 33333);
    // rt76c audio comeca tarde: reancora sem salto sozinho
    // (sem anchor manual; midia nao volta p/ 0).
    clk.note_samples(48000, 48000, 1033333);
    CHECK(clk.media_us(1033333, &from_audio) == 33333 && from_audio);
    CHECK(clk.notes == 1);
    clk.note_samples(48000 + 1600, 48000, 1066666);  // +33,3ms de audio
    int64_t m = clk.media_us(1066666, &from_audio);
    CHECK(from_audio && m >= 66600 && m <= 66700);
    // Audio para >500ms: cai p/ mono contado, sem salto p/ tras.
    int64_t before = clk.media_us(1066666);
    int64_t after = clk.media_us(1066666 + 600000, &from_audio);
    CHECK(!from_audio && clk.stale_fallbacks == 1);
    CHECK(after > before);
    // Mono segue avancando dai.
    CHECK(clk.media_us(1066666 + 633333) > after);
  }
  // --- Gate shadow->serve ---
  {
    CutsceneGate gate;
    gate.shadow_flag = true;
    // rt75 prova antecipada: 4 limpos nao bastam (amostra <5),
    // o 5o prova -- amostra 10 do rt73 travava na carga do
    // log rt74 4csu (win=3/5 why=gate_window, sessao morreu
    // antes do 10o); janela cheia de 30 era o rt72.
    for (uint64_t i = 0; i < kCutsceneGateEarlyFrames - 1; ++i)
      gate.observe_frame(i, 640, 448, 0x1000 + i, 0);
    CHECK(!gate.proven && !gate.serve_on());
    gate.observe_frame(kCutsceneGateEarlyFrames - 1, 640, 448,
                       0x2000, 0);
    CHECK(gate.proven && gate.proven_at_total ==
          int64_t(kCutsceneGateEarlyFrames));
    CHECK(gate.prove_events == 1 &&
          gate.total_clean == kCutsceneGateEarlyFrames);
    CHECK(!gate.serve_on());  // sem flag serve, nunca serve
    gate.serve_flag = true;
    CHECK(gate.serve_on());
    // Serr isolado (emenda do feed): frame dropado do ring,
    // serve NAO pausa nem latcha (5/6 limpos segue provada).
    CHECK(!gate.observe_frame(kCutsceneGateEarlyFrames, 640, 448,
                              0x2001, 1));
    CHECK(gate.serve_on() && gate.proven);
    CHECK(gate.latched == CutsceneFallback::None);
    CHECK(gate.serr_events == 1 && gate.clean_streak == 0);
    CHECK(gate.window_clean == kCutsceneGateEarlyFrames);
    gate.new_movie();
    CHECK(gate.latched == CutsceneFallback::None && !gate.proven);
    CHECK(gate.serr_events == 0 && gate.proven_at_total == -1);
    CHECK(gate.total_seen == 0 && gate.prove_events == 0);
    // Kill-switch vence tudo.
    gate.kill = true;
    CHECK(!gate.shadow_on() && !gate.serve_on());
    gate.observe_frame(0, 640, 448, 1, 0);
    CHECK(gate.latched == CutsceneFallback::KillSwitch);
    // Indice pulado e dims trocadas latcham nomeados.
    CutsceneGate g2;
    g2.shadow_flag = true;
    g2.observe_frame(0, 640, 448, 7, 0);
    g2.observe_frame(2, 640, 448, 8, 0);
    CHECK(g2.latched == CutsceneFallback::IndexJump);
    CutsceneGate g3;
    g3.shadow_flag = true;
    g3.observe_frame(0, 640, 448, 7, 0);
    g3.observe_frame(1, 720, 480, 8, 0);
    CHECK(g3.latched == CutsceneFallback::BadDims);
    // rt69 tudo-combinada: auto_default (sem flag manual) shadow
    // ativo, serve SO apos gate provado; kill vence; shadow-only
    // (sem auto/serve) nunca serve mesmo provado (acima).
    CutsceneGate g4;
    g4.auto_default = true;
    CHECK(g4.shadow_on() && !g4.serve_on());
    for (uint64_t i = 0; i < kCutsceneGateEarlyFrames - 1; ++i)
      g4.observe_frame(i, 640, 448, 0x3000 + i, 0);
    CHECK(!g4.proven && !g4.serve_on());  // 4 nao basta no auto
    g4.observe_frame(kCutsceneGateEarlyFrames - 1, 640, 448,
                     0x4000, 0);
    CHECK(g4.proven && g4.serve_on());
    g4.kill = true;
    CHECK(!g4.shadow_on() && !g4.serve_on());
    // Novo filme rearma shadow: auto nao serve direto.
    CutsceneGate g5;
    g5.auto_default = true;
    for (uint64_t i = 0; i < kCutsceneGateFrames; ++i)
      g5.observe_frame(i, 640, 448, 0x5000 + i, 0);
    CHECK(g5.serve_on());
    g5.new_movie();
    CHECK(g5.shadow_on() && !g5.serve_on() && !g5.proven);
  }
  // --- Hash: estavel e sensivel ---
  {
    std::vector<uint8_t> y(640 * 448, 100), u(320 * 224, 128),
        v(320 * 224, 128);
    uint64_t h1 = cutscene_frame_hash(y.data(), u.data(), v.data(), 640, 448);
    CHECK(h1 == cutscene_frame_hash(y.data(), u.data(), v.data(), 640, 448));
    y[7000] = 101;  // multiplo do passo amostrado
    CHECK(h1 != cutscene_frame_hash(y.data(), u.data(), v.data(), 640, 448));
    CHECK(h1 != 0);
  }
  // --- rt70: feed wanted (bug pushed=0) + serr repetido + shadow
  // sem consumidor fecha o gate (drop contado, nao trava) ---
  {
    // Supply OFF + ring auto: feed TEM que rodar (era o bug rt69).
    CHECK(cutscene_feed_wanted(false, false, true, false));
    CHECK(cutscene_feed_wanted(false, true, false, false));
    CHECK(cutscene_feed_wanted(true, false, false, true));
    CHECK(!cutscene_feed_wanted(false, false, false, false));
    CHECK(!cutscene_feed_wanted(false, false, true, true));  // morto
    // rt71: serr espalhado (padrao do log rt70) NAO latcha; so
    // tempestade: 10 seguidos, ou janela <=10 limpos de 30.
    CutsceneGate gs; gs.auto_default = true;
    for (uint64_t i = 0; i < kCutsceneSerrConsecLatch - 1; ++i)
      gs.observe_frame(i, 640, 448, 9, 1);
    CHECK(gs.latched == CutsceneFallback::None);
    gs.observe_frame(kCutsceneSerrConsecLatch - 1, 640, 448, 9, 1);
    CHECK(gs.latched == CutsceneFallback::Serr && !gs.serve_on());
    CutsceneGate ge; ge.auto_default = true;
    uint64_t idx = 0;
    for (int ev = 0; ev < 31; ++ev) {  // 31 serr em 101 (log rt70)
      ge.observe_frame(idx++, 640, 448, 9, 1);
      ge.observe_frame(idx++, 640, 448, 9, 0);
      if (idx < 101) ge.observe_frame(idx++, 640, 448, 9, 0);
    }
    CHECK(ge.latched == CutsceneFallback::None);
    CHECK(ge.proven && ge.serve_on());  // rt73: prova cedo, serve
    CutsceneGate gw; gw.auto_default = true;
    for (uint64_t i = 0; i < kCutsceneGateFrames; ++i)
      gw.observe_frame(i, 640, 448, 9, (i % 3 == 2) ? 0 : 1);
    CHECK(gw.latched == CutsceneFallback::Serr);  // 10/30 limpos
    // Integridade vale tambem em frame serr: dims trocadas latcham.
    CutsceneGate gd; gd.auto_default = true;
    gd.observe_frame(0, 640, 448, 9, 1);
    gd.observe_frame(1, 720, 480, 9, 1);
    CHECK(gd.latched == CutsceneFallback::BadDims);
    // Shadow sem consumidor: ring enche (3), resto dropa contado
    // mas o gate observa todos e prova cedo (padrao do
    // movie_on_frame rt70). Antes: worker segurava o 4o frame e
    // o streak parava em ~3 p/ sempre.
    CutsceneRing ring; CutsceneGate g6; g6.auto_default = true;
    ring.set_frame_rate(30000.0 / 1001.0);
    uint64_t shadow_drop = 0;
    for (uint64_t i = 0; i < 200; ++i) {
      int64_t media = int64_t(i) * ring.frame_dur_us;
      int slot = -1;
      auto pr = ring.push(ring.gen, i, media, 640, 448, 0x9000 + i,
                          media, &slot);
      if ((pr == CutscenePush::Full ||
           pr == CutscenePush::TooFarAhead) && !g6.serve_on())
        ++shadow_drop;  // descarta contado, segue
      g6.observe_frame(i, 640, 448, 0x9000 + i, 0);
      if (i == kCutsceneGateFrames - 1) CHECK(g6.serve_on());
    }
    // rt76c anel 8: prova (5) antes de encher, shadow_drop=0
    CHECK(g6.proven && shadow_drop == 0 &&
          ring.cnt.pushed == 8);
    std::printf("rt70 shadow_drop=%llu pushed=%llu\n",
                (unsigned long long)shadow_drop,
                (unsigned long long)ring.cnt.pushed);
  }
  // --- rt71 sim do log rt70: 101 pics, 31 serr (~1/3), segmentos
  // curtos; gate janela prova, serve liga, pres cresce, serr
  // dropado vira repeat (sync pelo PTS), sem latch why=serr. ---
  {
    CutsceneRing ring; CutsceneGate g; g.auto_default = true;
    ring.set_frame_rate(30000.0 / 1001.0);
    const int64_t dur = ring.frame_dur_us;
    uint64_t serr_drop = 0, seq = 0;
    int64_t media = 0;
    uint64_t pres_at_serve = 0;
    for (uint64_t i = 0; i < 101; ++i) {
      const bool serr = (i % 3 == 0);  // 34/101: pior que o log
      const bool clean = g.observe_frame(i, 640, 448, 0x7000 + i,
                                         serr ? 1 : 0);
      if (!clean) { ++serr_drop; }
      else {
        int slot = -1;
        auto pr = ring.push(ring.gen, i, int64_t(i) * dur, 640, 448,
                            0x7000 + i, media, &slot);
        CHECK(pr == CutscenePush::Ok ||
              pr == CutscenePush::Full ||
              pr == CutscenePush::TooFarAhead);
      }
      if (g.serve_on() && !pres_at_serve)
        pres_at_serve = ring.cnt.presented + 1;
      // Consumidor 60 Hz: 2 polls por frame de filme.
      for (int t = 0; t < 2; ++t) {
        if (g.serve_on()) {
          int slot = -1;
          ring.poll(media, seq, &slot);
          ring.fence_ack(seq);
        }
        ++seq;
        media += dur / 2;
      }
    }
    std::printf("rt71 sim serve=%d proven=%d pres=%llu rep=%llu "
                "serr_drop=%llu serr_ev=%llu win=%u/%u why=%s\n",
                g.serve_on() ? 1 : 0, g.proven ? 1 : 0,
                (unsigned long long)ring.cnt.presented,
                (unsigned long long)ring.cnt.repeats,
                (unsigned long long)serr_drop,
                (unsigned long long)g.serr_events, g.window_clean,
                g.window_seen, cutscene_fallback_name(g.latched));
    CHECK(g.serve_on() && g.latched == CutsceneFallback::None);
    CHECK(ring.cnt.presented > 30);  // pres crescendo pos-gate
    CHECK(serr_drop == g.serr_events && serr_drop > 0);
    CHECK(ring.cnt.closes(ring.ready_occupancy()));
    // Kill-switch segue vencendo tudo (fallback guest livre).
    g.kill = true;
    CHECK(!g.serve_on() && !g.shadow_on());
  }
  // --- rt73 sim pior que o log rt72: pics a cada 190 ms
  // (~5,3/s), serr 4/11 sustentado (residuos 1,4,7,9: os 10
  // primeiros sao exatamente win=6/10 do census 6qiw), poll
  // 60 Hz, ordem do movie_on_frame rt74 (observe_once ->
  // action: serr fora do ring; limpo em shadow descarta; quem
  // prova empurra). Gate rt72 (30 cheios >=20): serve=0 na
  // sessao inteira curta. rt73 provava no 11o; rt75 prova
  // no 6o (4/6 limpos, corrente limpo -- no 5o o corrente
  // era serr), 1o servido fresco idx=5 (o frame que provou),
  // pres acompanha a chegada, serr repeat (PTS/sync). ---
  {
    CutsceneRing ring; CutsceneGate g; g.auto_default = true;
    CutsceneProducer prod;
    ring.set_frame_rate(30000.0 / 1001.0);
    const int64_t dur = ring.frame_dur_us;
    uint64_t serr_drop = 0, shadow_drop = 0, seq = 0;
    int64_t first_served_index = -1;
    int64_t serve_on_at_ms = -1;
    uint64_t pres_at_50 = 0;
    bool win6of10_seen = false;
    auto is_serr = [](uint64_t i) {
      const uint64_t r = i % 11;
      return r == 1 || r == 4 || r == 7 || r == 9;
    };
    int64_t next_arrival = 0;
    uint64_t i = 0;
    for (int64_t t = 0; i < 101; t += 16667) {
      if (t >= next_arrival) {
        CHECK(prod.observe_once(g, i, 640, 448, 0x7000 + i,
                                is_serr(i) ? 1 : 0,
                                100000000ull + uint64_t(t)));
        switch (prod.action(g)) {
        case CutsceneFrameAction::SerrDrop: ++serr_drop; break;
        case CutsceneFrameAction::ShadowDrop:
          ++shadow_drop;
          CHECK(ring.occupancy() == 0);  // shadow nao guarda velho
          break;
        case CutsceneFrameAction::Push: {
          int slot = -1;
          CHECK(ring.push(ring.gen, i, int64_t(i) * dur, 640, 448,
                          0x7000 + i, t, &slot) ==
                CutscenePush::Ok);
          break;
        }
        }
        prod.commit();
        if (i == 9) {  // ponto do census rt72 6qiw: rt75 ja serve
          win6of10_seen = g.window_clean == 6 &&
                          g.window_seen == 10 && g.serve_on();
          CHECK(std::strcmp(cutscene_why_name(g, true, 1),
                            "serving") == 0);
        }
        if (g.serve_on() && serve_on_at_ms < 0)
          serve_on_at_ms = t / 1000;
        if (i == 50) pres_at_50 = ring.cnt.presented;
        ++i;
        next_arrival += 190000;
      }
      if (g.serve_on()) {
        int slot = -1;
        auto pol = ring.poll(t, seq, &slot);
        if (pol == CutscenePoll::PresentNew &&
            first_served_index < 0)
          first_served_index = int64_t(ring.slots[slot].index);
        ring.fence_ack(seq);
      }
      ++seq;
    }
    std::printf("rt73 pior-que-log serve=%d prove_at=%lld "
                "serve_on_ms=%lld pres=%llu pres50=%llu rep=%llu "
                "drop_late=%llu serr_drop=%llu shadow_drop=%llu "
                "first_idx=%lld last_idx=%llu win=%u/%u "
                "seen_tot=%llu clean_tot=%llu revoke=%llu why=%s\n",
                g.serve_on() ? 1 : 0, (long long)g.proven_at_total,
                (long long)serve_on_at_ms,
                (unsigned long long)ring.cnt.presented,
                (unsigned long long)pres_at_50,
                (unsigned long long)ring.cnt.repeats,
                (unsigned long long)ring.cnt.drop_late,
                (unsigned long long)serr_drop,
                (unsigned long long)shadow_drop,
                (long long)first_served_index,
                (unsigned long long)ring.last_presented_index,
                g.window_clean, g.window_seen,
                (unsigned long long)g.total_seen,
                (unsigned long long)g.total_clean,
                (unsigned long long)g.revoke_events,
                cutscene_why_name(g, true, 1));
    CHECK(win6of10_seen);
    CHECK(g.serve_on() && g.latched == CutsceneFallback::None);
    CHECK(g.proven_at_total == 6);  // rt75: nao 11 nem 30
    CHECK(serve_on_at_ms >= 900 && serve_on_at_ms <= 1100);
    CHECK(first_served_index == 5);  // quem provou, fresco
    CHECK(ring.cnt.presented == 61);  // prova + limpos depois
    CHECK(pres_at_50 > 0 && ring.cnt.presented > pres_at_50);
    CHECK(serr_drop == 37 && shadow_drop == 3);
    CHECK(ring.cnt.drop_late == 0);
    CHECK(ring.cnt.repeats > ring.cnt.presented);  // gaps+serr
    CHECK(ring.last_presented_index == 99);
    CHECK(g.revoke_events == 0);  // 63,6% limpos nao pisca
    CHECK(ring.cnt.closes(ring.ready_occupancy()));
    CHECK(std::strcmp(cutscene_why_name(g, true, 1),
                      "serving") == 0);
  }
  // --- rt73 histerese + integridade dura + prewarm ---
  {
    // Provado, janela a 50% limpos NAO revoga; abaixo de 50%
    // revoga sem latch (guest volta, pode reprovar); tempestade
    // e falha dura seguem latchando nomeadas.
    CutsceneGate g; g.auto_default = true;
    uint64_t idx = 0;
    for (int k = 0; k < 10; ++k)
      g.observe_frame(idx++, 640, 448, 0x9000, 0);
    CHECK(g.serve_on());
    for (int k = 0; k < 10; ++k) {  // serr,limpo x10: 20/30
      g.observe_frame(idx++, 640, 448, 0x9000, 1);
      g.observe_frame(idx++, 640, 448, 0x9000, 0);
    }
    CHECK(g.window_clean == 20 && g.serve_on());
    for (int k = 0; k < 5; ++k)  // desliza p/ 15/30 = 50%
      g.observe_frame(idx++, 640, 448, 0x9000, 1);
    CHECK(g.window_clean == 15 && g.serve_on());
    CHECK(g.revoke_events == 0);
    g.observe_frame(idx++, 640, 448, 0x9000, 1);  // 14/30 <50%
    CHECK(g.window_clean == 14 && !g.serve_on() && !g.proven);
    CHECK(g.revoke_events == 1);
    CHECK(g.latched == CutsceneFallback::None);  // sem latch
    CHECK(std::strcmp(cutscene_why_name(g, true, 1),
                      "gate_low_clean") == 0);
    CHECK(!cutscene_should_push(g));  // guest apresenta (L2)
    // Hash degenerado e indice pulado em frame serr: latch duro
    // mesmo com a prova antecipada (integridade nao afrouxou).
    CutsceneGate gh; gh.auto_default = true;
    gh.observe_frame(0, 640, 448, 0, 1);
    CHECK(gh.latched == CutsceneFallback::HashDegenerate);
    CutsceneGate gi; gi.auto_default = true;
    gi.observe_frame(0, 640, 448, 9, 1);
    gi.observe_frame(2, 640, 448, 9, 1);
    CHECK(gi.latched == CutsceneFallback::IndexJump);
    // Prewarm do worker: so shadow ligado e filme nao ancorado
    // (kill-switch ja esta em shadow_on=false).
    CHECK(cutscene_prewarm_wanted(true, false));
    CHECK(!cutscene_prewarm_wanted(true, true));
    CHECK(!cutscene_prewarm_wanted(false, false));
  }
  // --- rt72 why nomeado + agenda census (sessao 14,7 s rt71) ---
  {
    CutsceneGate g; g.auto_default = true;
    CHECK(std::strcmp(cutscene_why_name(g, false, 0), "no_feed") == 0);
    CHECK(std::strcmp(cutscene_why_name(g, false, 10),
                      "no_frames") == 0);
    CHECK(std::strcmp(cutscene_why_name(g, true, 10),
                      "gate_window") == 0);
    CutsceneGate gs; gs.shadow_flag = true;
    CHECK(std::strcmp(cutscene_why_name(gs, false, 0),
                      "shadow_only") == 0);
    CutsceneGate gk; gk.auto_default = true; gk.kill = true;
    CHECK(std::strcmp(cutscene_why_name(gk, true, 1),
                      "killswitch") == 0);
    CutsceneGate gl; gl.auto_default = true;
    for (uint64_t i = 0; i < kCutsceneGateFrames; ++i)
      gl.observe_frame(i, 640, 448, 9 + i, (i % 2) ? 0 : 1);
    // 15/30 limpos: nao prova, nao latcha, why nomeia.
    CHECK(!gl.serve_on() &&
          gl.latched == CutsceneFallback::None);
    CHECK(std::strcmp(cutscene_why_name(gl, true, 1),
                      "gate_low_clean") == 0);
    CHECK(!cutscene_should_push(gl));
    // Agenda: 1o aos 2 s, depois 5 s; em 14,7 s saem 3 censuses
    // (2/7/12 s) -- rt71 com 30 s fixo saiu com zero.
    int64_t last = -1; int n = 0;
    for (int64_t t = 0; t <= 14700; t += 100)
      if (cutscene_census_due(t, last)) { last = t; ++n; }
    CHECK(n == 3);
    CHECK(!cutscene_census_due(1999, -1));
    CHECK(cutscene_census_due(2000, -1));
  }

  // --- rt74 sim ritmo real do log rt73 1qd2: 91 pics, 27 serr
  // (periodo 10, serr residuos 1/4/7: prove_at=10 como no log,
  // win final 21/30, limpos 64/91), chegada a cada 140 ms
  // (~7,1 pics/s; census rt73: pics 17->54 em 5 s), poll 60 Hz
  // com o guest_left do poll de producao a CADA tick, mono com
  // base grande (steady_clock real, nao zero). Ordem identica
  // ao movie_on_frame rt74: observe_once -> action -> push/
  // drop -> commit (rt75: prova no 6o, nao no 10o do log).
  // Bug rt73: guest_left por last_push=0 +
  // occupancy==0 latchava no 1o poll pos-prova (pushed=0
  // pres=0 why=guest_left_movie com win=24/30). rt74: frame
  // que prova empurra, pushed/pres crescem, serr vira repeat
  // (PTS/legenda), e so 2 s SEM frame novo latcha guest_left
  // (fallback guest, repeat nao prende a tela). ---
  {
    CutsceneRing ring; CutsceneGate g; g.auto_default = true;
    CutsceneProducer prod;
    ring.set_frame_rate(30000.0 / 1001.0);
    const int64_t dur = ring.frame_dur_us;
    const uint64_t mono0 = 100000000ull;  // steady_clock: base >>0
    uint64_t serr_drop = 0, shadow_drop = 0, seq = 0;
    int64_t first_served_index = -1;
    uint64_t pres_at_50 = 0, pushed_at_prove = 0;
    bool old_rule_would_latch = false;
    auto is_serr = [](uint64_t i) {
      const uint64_t r = i % 10;
      return r == 1 || r == 4 || r == 7;
    };
    int64_t next_arrival = 0;
    uint64_t i = 0;
    int64_t t = 0;
    for (; i < 91; t += 16667) {
      if (t >= next_arrival) {
        const uint64_t mono = mono0 + uint64_t(t);
        CHECK(prod.observe_once(g, i, 640, 448, 0x7000 + i,
                                is_serr(i) ? 1 : 0, mono));
        switch (prod.action(g)) {
        case CutsceneFrameAction::SerrDrop: ++serr_drop; break;
        case CutsceneFrameAction::ShadowDrop:
          ++shadow_drop;
          CHECK(ring.occupancy() == 0);  // shadow nao guarda
          break;
        case CutsceneFrameAction::Push: {
          int slot = -1;
          CHECK(ring.push(ring.gen, i, int64_t(i) * dur, 640, 448,
                          0x7000 + i, t, &slot) ==
                CutscenePush::Ok);
          break;
        }
        }
        prod.commit();
        if (g.proven && !pushed_at_prove)
          pushed_at_prove = ring.cnt.pushed;
        if (i == 50) pres_at_50 = ring.cnt.presented;
        ++i;
        next_arrival += 140000;
      }
      // Poll de producao: guest_left ANTES de apresentar.
      const uint64_t mono = mono0 + uint64_t(t);
      // Regra rt73: occupancy velha era 0 aqui (quem provou foi
      // descartado em shadow) e last_push=0: latch neste tick.
      if (g.serve_on() && mono - 0 > kCutsceneGuestLeftUs)
        old_rule_would_latch = true;
      CHECK(!prod.guest_left(g, true, mono));
      if (g.serve_on()) {
        int slot = -1;
        auto pol = ring.poll(t, seq, &slot);
        if (pol == CutscenePoll::PresentNew &&
            first_served_index < 0)
          first_served_index = int64_t(ring.slots[slot].index);
        ring.fence_ack(seq);
      }
      ++seq;
    }
    // Drena o ultimo empurrado (poll segue apos a chegada).
    for (int k = 0; k < 12; ++k) {
      t += 16667;
      CHECK(!prod.guest_left(g, true, mono0 + uint64_t(t)));
      int slot = -1;
      ring.poll(t, seq, &slot);
      ring.fence_ack(seq);
      ++seq;
    }
    std::printf("rt74 log-1qd2 serve=%d prove_at=%lld pushed=%llu "
                "pres=%llu pres50=%llu rep=%llu serr_drop=%llu "
                "shadow_drop=%llu first_idx=%lld last_idx=%llu "
                "win=%u/%u seen_tot=%llu clean_tot=%llu why=%s\n",
                g.serve_on() ? 1 : 0, (long long)g.proven_at_total,
                (unsigned long long)ring.cnt.pushed,
                (unsigned long long)ring.cnt.presented,
                (unsigned long long)pres_at_50,
                (unsigned long long)ring.cnt.repeats,
                (unsigned long long)serr_drop,
                (unsigned long long)shadow_drop,
                (long long)first_served_index,
                (long long)ring.last_presented_index,
                g.window_clean, g.window_seen,
                (unsigned long long)g.total_seen,
                (unsigned long long)g.total_clean,
                cutscene_why_name(g, true, 1));
    CHECK(old_rule_would_latch);  // reproduz a causa rt73
    CHECK(g.serve_on() && g.latched == CutsceneFallback::None);
    CHECK(g.proven_at_total == 6);        // rt75, log era 10
    CHECK(pushed_at_prove == 1);          // quem prova empurra
    CHECK(first_served_index == 5);       // fresco, sem espera
    CHECK(ring.cnt.pushed == 61);         // 64 limpos - 3 shadow
    CHECK(ring.cnt.presented == 61);      // pres acompanha
    CHECK(pres_at_50 > 0 && ring.cnt.presented > pres_at_50);
    CHECK(serr_drop == 27 && shadow_drop == 3);
    CHECK(g.total_seen == 91 && g.total_clean == 64);
    CHECK(g.window_clean == 21 && g.window_seen == 30);
    CHECK(ring.cnt.drop_late == 0);
    CHECK(ring.cnt.repeats > ring.cnt.presented);  // gaps+serr
    CHECK(ring.cnt.closes(ring.ready_occupancy()));
    // Fim/skip do filme: 2 s sem frame novo latcha guest_left
    // mesmo com slot de repeat ocupado; guest volta (L2).
    const uint64_t last_mono = prod.last_frame_mono_us;
    CHECK(ring.occupancy() > 0);
    CHECK(!prod.guest_left(g, true,
                           last_mono + kCutsceneGuestLeftUs));
    CHECK(prod.guest_left(g, true,
                          last_mono + kCutsceneGuestLeftUs + 1));
    g.latch(CutsceneFallback::GuestLeftMovie);
    CHECK(!g.serve_on() && !cutscene_should_push(g));
    CHECK(std::strcmp(cutscene_why_name(g, true, 1),
                      "guest_left_movie") == 0);
    // Filme novo rearma shadow (nunca serve direto).
    g.new_movie(); prod.reset();
    CHECK(g.shadow_on() && !g.serve_on());
    CHECK(!prod.guest_left(g, false, mono0));
  }
  // --- rt74 observe-once: retry de backpressure nao re-observa
  // (sem 2x, sem IndexJump) e nao mascara guest que saiu. ---
  {
    CutsceneGate g; g.auto_default = true;
    CutsceneProducer prod;
    for (uint64_t i = 0; i < 10; ++i) {
      CHECK(prod.observe_once(g, i, 640, 448, 0x8000 + i, 0,
                              1000000 + i * 140000));
      prod.commit();
    }
    CHECK(g.serve_on() && g.total_seen == 10);
    // Frame 10 segurado (Full): retries nao observam de novo.
    CHECK(prod.observe_once(g, 10, 640, 448, 0x8010, 0, 2400000));
    CHECK(prod.action(g) == CutsceneFrameAction::Push);
    CHECK(!prod.observe_once(g, 10, 640, 448, 0x8010, 0, 2500000));
    CHECK(!prod.observe_once(g, 10, 640, 448, 0x8010, 0, 4400001));
    CHECK(g.total_seen == 11);
    CHECK(g.latched == CutsceneFallback::None);
    // Hold >2 s: guest_left latcha; retry vira ShadowDrop e
    // destrava o worker p/ o fallback guest.
    CHECK(prod.guest_left(g, true, 4400001));
    g.latch(CutsceneFallback::GuestLeftMovie);
    CHECK(prod.action(g) == CutsceneFrameAction::ShadowDrop);
    prod.commit();
    // Serr segurado nunca vira Push, mesmo servindo.
    CutsceneGate g2; g2.auto_default = true;
    CutsceneProducer p2;
    for (uint64_t i = 0; i < 10; ++i) {
      p2.observe_once(g2, i, 640, 448, 0x9000 + i, 0, i * 140000);
      p2.commit();
    }
    p2.observe_once(g2, 10, 640, 448, 0x9010, 3, 1400000);
    CHECK(p2.action(g2) == CutsceneFrameAction::SerrDrop);
    // guest_left puro: sem serve/ancora/frame nunca latcha.
    CHECK(!cutscene_guest_left(false, true, 99999999, 1));
    CHECK(!cutscene_guest_left(true, false, 99999999, 1));
    CHECK(!cutscene_guest_left(true, true, 99999999, 0));
    CHECK(cutscene_guest_left(true, true, 3000001, 1000000));
  }
  // --- rt75 sim log rt74 4csu (carga pos-Capcom): feed so
  // ~11 s, census 12,86 s pics=6 win=3/5 seen=5 clean=3
  // serr_drop=2 shadow_drop=3 why=gate_window pushed=0
  // pres=0, sessao morreu 13,4 s. Pior ordem compativel com
  // o census (C C C S S: corrente serr no 5o) + chegada
  // 114 ms/pic (6 pics/684 ms do seg), poll 60 Hz ordem de
  // producao: rt73 (amostra 10) nao servia na sessao; rt75
  // prova no 6o (4/6), quem prova empurra, pushed/pres
  // crescem, serr fora do ring vira repeat (PTS/legenda).
  // Melhor ordem (C S C S C) prova ja no 5o (3/5). ---
  {
    auto run_4csu = [](const bool serr_seq[12], int n,
                       int64_t* prove_at, uint64_t* pushed,
                       uint64_t* pres, uint64_t* rep,
                       uint64_t* serr_drop, uint64_t* shadow_drop,
                       int64_t* first_idx) {
      CutsceneRing ring; CutsceneGate g; g.auto_default = true;
      CutsceneProducer prod;
      ring.set_frame_rate(30000.0 / 1001.0);
      const int64_t dur = ring.frame_dur_us;
      const uint64_t mono0 = 100000000ull;
      uint64_t seq = 0;
      *serr_drop = 0; *shadow_drop = 0; *first_idx = -1;
      int64_t next_arrival = 0;
      int i = 0;
      for (int64_t t = 0; i < n; t += 16667) {
        if (t >= next_arrival) {
          CHECK(prod.observe_once(g, uint64_t(i), 640, 448,
                                  0x7000 + uint64_t(i),
                                  serr_seq[i] ? 1 : 0,
                                  mono0 + uint64_t(t)));
          switch (prod.action(g)) {
          case CutsceneFrameAction::SerrDrop: ++*serr_drop; break;
          case CutsceneFrameAction::ShadowDrop:
            ++*shadow_drop;
            CHECK(ring.occupancy() == 0);
            break;
          case CutsceneFrameAction::Push: {
            int slot = -1;
            CHECK(ring.push(ring.gen, uint64_t(i),
                            int64_t(i) * dur, 640, 448,
                            0x7000 + uint64_t(i), t, &slot) ==
                  CutscenePush::Ok);
            break;
          }
          }
          prod.commit();
          ++i;
          next_arrival += 114000;
        }
        CHECK(!prod.guest_left(g, true, mono0 + uint64_t(t)));
        if (g.serve_on()) {
          int slot = -1;
          auto pol = ring.poll(t, seq, &slot);
          if (pol == CutscenePoll::PresentNew && *first_idx < 0)
            *first_idx = int64_t(ring.slots[slot].index);
          ring.fence_ack(seq);
        }
        ++seq;
      }
      for (int k = 0; k < 12; ++k) {  // drena o ultimo
        int slot = -1;
        ring.poll(next_arrival + k * 16667, seq, &slot);
        ring.fence_ack(seq);
        ++seq;
      }
      *prove_at = g.proven_at_total;
      *pushed = ring.cnt.pushed;
      *pres = ring.cnt.presented;
      *rep = ring.cnt.repeats;
      CHECK(g.serve_on() && g.latched == CutsceneFallback::None);
      CHECK(ring.cnt.drop_late == 0);
      CHECK(ring.cnt.closes(ring.ready_occupancy()));
      CHECK(std::strcmp(cutscene_why_name(g, true, 1),
                        "serving") == 0);
    };
    // Pior ordem do census + continuacao no ritmo do filme.
    const bool worst[12] = {false, false, false, true, true,
                            false, true, false, false, true,
                            false, false};
    int64_t prove_at, first_idx;
    uint64_t pushed, pres, rep, serr_drop, shadow_drop;
    run_4csu(worst, 12, &prove_at, &pushed, &pres, &rep,
             &serr_drop, &shadow_drop, &first_idx);
    std::printf("rt75 log-4csu pior prove_at=%lld pushed=%llu "
                "pres=%llu rep=%llu serr_drop=%llu "
                "shadow_drop=%llu first_idx=%lld\n",
                (long long)prove_at, (unsigned long long)pushed,
                (unsigned long long)pres, (unsigned long long)rep,
                (unsigned long long)serr_drop,
                (unsigned long long)shadow_drop,
                (long long)first_idx);
    CHECK(prove_at == 6);       // 4/6: gate_window nao trava
    CHECK(first_idx == 5);      // quem prova empurra, fresco
    CHECK(pushed == 5 && pres == 5);  // crescem ja na carga
    CHECK(serr_drop == 4 && shadow_drop == 3);
    CHECK(rep > pres);          // serr/gap = repeat, PTS segue
    // Melhor ordem compativel: prova no 5o exato do census.
    const bool best[12] = {false, true, false, true, false,
                           true, false, false, true, false,
                           false, true};
    run_4csu(best, 12, &prove_at, &pushed, &pres, &rep,
             &serr_drop, &shadow_drop, &first_idx);
    std::printf("rt75 log-4csu melhor prove_at=%lld pushed=%llu "
                "pres=%llu first_idx=%lld\n",
                (long long)prove_at, (unsigned long long)pushed,
                (unsigned long long)pres, (long long)first_idx);
    CHECK(prove_at == 5 && first_idx == 4);
    CHECK(pushed == 5 && pres == 5);
    // Amostra curta nao afrouxa: 2/5 limpos nao prova;
    // provado 3/5, 2 serr seguidos (3/7 <50%) revogam sem
    // latch (guest volta); kill/shadow-only/supply intactos.
    CutsceneGate gbad; gbad.auto_default = true;
    const bool bad[5] = {false, true, true, false, true};
    for (uint64_t i = 0; i < 5; ++i)
      gbad.observe_frame(i, 640, 448, 9 + i, bad[i] ? 1 : 0);
    CHECK(!gbad.proven && !gbad.serve_on());
    CutsceneGate grev; grev.auto_default = true;
    const bool ok5[5] = {false, true, false, true, false};
    for (uint64_t i = 0; i < 5; ++i)
      grev.observe_frame(i, 640, 448, 9 + i, ok5[i] ? 1 : 0);
    CHECK(grev.serve_on());
    grev.observe_frame(5, 640, 448, 20, 1);  // 3/6 = 50%: fica
    CHECK(grev.serve_on());
    grev.observe_frame(6, 640, 448, 21, 1);  // 3/7 <50%: revoga
    CHECK(!grev.serve_on() && !grev.proven);
    CHECK(grev.latched == CutsceneFallback::None);
    CHECK(grev.revoke_events == 1);
    CHECK(!cutscene_feed_wanted(false, false, true, true));
    CHECK(cutscene_feed_wanted(false, false, true, false));
    // Carga sem crash: planos/dims/serr/feed validados antes
    // de hashear/empurrar/enfileirar.
    CHECK(cutscene_planes_ok(640, 448, 640 * 448, 320 * 224,
                             320 * 224));
    CHECK(cutscene_planes_ok(641, 449, 641 * 449, 321 * 225,
                             321 * 225));
    CHECK(!cutscene_planes_ok(640, 448, 640 * 448 - 1,
                              320 * 224, 320 * 224));
    CHECK(!cutscene_planes_ok(640, 448, 640 * 448, 320 * 224,
                              0));
    CHECK(!cutscene_planes_ok(1920, 1080, 1920 * 1080,
                              960 * 540, 960 * 540));
    CHECK(!cutscene_planes_ok(0, 448, 0, 0, 0));
    CHECK(cutscene_serr_delta(10, 4) == 6);
    CHECK(cutscene_serr_delta(3, 10) == 3);  // sem underflow
    CHECK(!cutscene_feed_overflow(100, 100, 200));
    CHECK(cutscene_feed_overflow(100, 101, 200));
    CHECK(cutscene_feed_overflow(0, 201, 200));  // chunk sozinho
    CHECK(cutscene_feed_overflow(201, 0, 200));
  }
  // --- rt76c desacoplada: burst decode adiantado (anel 8,
  // lead 240ms) + presenter por relogio de audio (produtor
  // 48kHz), serr fora, repeat/drop nomeados. Ritmo chegada
  // 114ms/pic do log 4csu apos prova, depois burst de 8. ---
  {
    CutsceneRing ring; CutsceneGate g; g.auto_default = true;
    CutsceneProducer prod; CutsceneAudioClock clk;
    ring.set_frame_rate(30000.0 / 1001.0);
    const int64_t dur = ring.frame_dur_us;
    const uint64_t mono0 = 200000000ull;
    clk.anchor(0, mono0);
    uint64_t seq = 0; int64_t first_idx = -1;
    // 12 pics ritmo 4csu (pior ordem), poll 60Hz, audio tocando
    const bool seqserr[12] = {false,false,false,true,true,false,
                              true,false,false,true,false,false};
    int i = 0; int64_t next_arr = 0;
    for (int64_t t = 0; i < 12; t += 16667) {
      clk.note_samples(uint64_t(t) * 48ull / 1000ull, 48000,
                       mono0 + uint64_t(t));
      if (t >= next_arr) {
        prod.observe_once(g, uint64_t(i), 640, 448,
                          0x9000 + uint64_t(i), seqserr[i] ? 1 : 0,
                          mono0 + uint64_t(t));
        if (prod.action(g) == CutsceneFrameAction::Push)
          CHECK(ring.push(ring.gen, uint64_t(i), int64_t(i) * dur,
                          640, 448, 0x9000 + uint64_t(i),
                          clk.media_us(mono0 + uint64_t(t))) ==
                CutscenePush::Ok);
        prod.commit(); ++i; next_arr += 114000;
      }
      if (g.serve_on()) {
        int slot = -1;
        auto pol = ring.poll(clk.media_us(mono0 + uint64_t(t)),
                             seq, &slot);
        if (pol == CutscenePoll::PresentNew && first_idx < 0)
          first_idx = int64_t(ring.slots[slot].index);
        ring.fence_ack(seq);
      }
      ++seq;
    }
    bool fa = false;
    clk.note_samples(1400000ull * 48ull / 1000ull, 48000,
                     mono0 + 1400000);
    clk.media_us(mono0 + 1400000, &fa);
    std::printf("rt76c log-4csu+audio prove_at=%lld pushed=%llu "
                "pres=%llu rep=%llu ahead_max=%u audio_notes=%llu "
                "clock_audio=%d first_idx=%lld\n",
                (long long)g.proven_at_total,
                (unsigned long long)ring.cnt.pushed,
                (unsigned long long)ring.cnt.presented,
                (unsigned long long)ring.cnt.repeats,
                ring.cnt.ahead_max,
                (unsigned long long)clk.notes, fa ? 1 : 0,
                (long long)first_idx);
    CHECK(g.serve_on() && g.proven_at_total == 6);
    CHECK(ring.cnt.pushed >= ring.cnt.presented &&
          ring.cnt.presented > 0);
    CHECK(fa && clk.notes > 10);
    CHECK(ring.cnt.closes(ring.ready_occupancy()));
    // Burst: 7 frames adiantados de uma vez sem Full (anel 8)
    CutsceneRing burst; burst.set_frame_rate(30000.0 / 1001.0);
    for (uint64_t k = 0; k < 7; ++k)
      CHECK(burst.push(burst.gen, k, int64_t(k) * dur, 640, 448,
                       0xa000 + k, 0) == CutscenePush::Ok);
    CHECK(burst.cnt.ahead_max == 7 && burst.cnt.push_full == 0);
    int slot = -1; uint64_t bseq = 0;
    for (int64_t t = 0; t <= 7 * dur; t += 16667) {
      burst.poll(t, bseq, &slot); burst.fence_ack(bseq); ++bseq;
    }
    std::printf("rt76c burst pushed=%llu pres=%llu rep=%llu "
                "ahead_max=%u drop_late=%llu\n",
                (unsigned long long)burst.cnt.pushed,
                (unsigned long long)burst.cnt.presented,
                (unsigned long long)burst.cnt.repeats,
                burst.cnt.ahead_max,
                (unsigned long long)burst.cnt.drop_late);
    CHECK(burst.cnt.presented == 7 && burst.cnt.drop_late == 0);
    CHECK(burst.cnt.closes(burst.ready_occupancy()));
  }
  if (!urtest::fails()) std::printf("test_cutscene_ring OK\n");
  return TEST_RESULT();
}
