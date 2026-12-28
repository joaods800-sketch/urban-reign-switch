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
    CHECK(ring.push(ring.gen, 3, 3 * dur, 640, 448, 4, 120000) ==
          CutscenePush::Full);  // ultimo apresentado segura slot p/ repeat
    CHECK(ring.poll(120000, 20, &slot) == CutscenePoll::PresentNew);
    CHECK(ring.slots[slot].index == 2);
    ring.fence_ack(20);
    CHECK(ring.push(ring.gen, 3, 3 * dur, 640, 448, 4, 120000) ==
          CutscenePush::Ok);
    CHECK(ring.push(ring.gen, 4, 4 * dur, 640, 448, 5, 120000) ==
          CutscenePush::Ok);
    CHECK(ring.poll(120000, 21, &slot) == CutscenePoll::PresentNew);
    CHECK(ring.slots[slot].index == 4);
    CHECK(ring.cnt.drop_due_old == 2);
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
    // Ring cheio: backpressure, nunca sobrescreve.
    CHECK(ring.push(ring.gen, 3, 3 * dur2997(), 640, 448, 4,
                    2 * dur2997()) == CutscenePush::Full);
    ring.fence_ack(10);  // fence do submit de s0 sinalizou
    CHECK(ring.slots[s0].state == CutsceneSlotState::Free);
    CHECK(ring.push(ring.gen, 3, 3 * dur2997(), 640, 448, 4,
                    2 * dur2997(), &sx) == CutscenePush::Ok);
    CHECK(sx == s0);
  }
  // --- Janela de avanco + dims + geracao ---
  {
    CutsceneRing ring;
    CHECK(ring.push(ring.gen, 0, 200000, 640, 448, 1, 0) ==
          CutscenePush::TooFarAhead);
    CHECK(ring.push(ring.gen, 0, 0, 1920, 1080, 1, 0) ==
          CutscenePush::BadDims);
    CHECK(ring.push(ring.gen + 1, 0, 0, 640, 448, 1, 0) ==
          CutscenePush::StaleGen);
    ring.push(ring.gen, 0, 0, 640, 448, 1, 0);
    ring.push(ring.gen, 1, dur2997(), 640, 448, 2, 0);
    ring.bump_generation();  // skip do filme
    CHECK(ring.occupancy() == 0);
    CHECK(ring.cnt.drop_gen == 2);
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
    // Audio comeca: 48000Hz, ancora sem salto no tempo corrente.
    clk.note_samples(48000, 48000, 1033333);
    clk.anchor(33333, 1033333);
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
    for (uint64_t i = 0; i < kCutsceneGateFrames - 1; ++i)
      gate.observe_frame(i, 640, 448, 0x1000 + i, 0);
    CHECK(!gate.proven && !gate.serve_on());  // 29 nao basta
    gate.observe_frame(kCutsceneGateFrames - 1, 640, 448, 0x2000, 0);
    CHECK(gate.proven);
    CHECK(!gate.serve_on());  // sem flag serve, nunca serve
    gate.serve_flag = true;
    CHECK(gate.serve_on());
    // rt71 serr isolado (emenda do feed): frame dropado do ring,
    // serve NAO pausa nem latcha (janela 29/30 limpos segue provada).
    CHECK(!gate.observe_frame(kCutsceneGateFrames, 640, 448, 0x2001, 1));
    CHECK(gate.serve_on() && gate.proven);
    CHECK(gate.latched == CutsceneFallback::None);
    CHECK(gate.serr_events == 1 && gate.clean_streak == 0);
    CHECK(gate.window_clean == kCutsceneGateFrames - 1);
    gate.new_movie();
    CHECK(gate.latched == CutsceneFallback::None && !gate.proven);
    CHECK(gate.serr_events == 0);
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
    for (uint64_t i = 0; i < kCutsceneGateFrames - 1; ++i)
      g4.observe_frame(i, 640, 448, 0x3000 + i, 0);
    CHECK(!g4.proven && !g4.serve_on());  // 29 nao basta no auto
    g4.observe_frame(kCutsceneGateFrames - 1, 640, 448, 0x4000, 0);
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
    CHECK(ge.proven && ge.serve_on());  // ~20/30 limpos: serve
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
    // mas o gate observa todos e prova nos 90 (padrao do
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
    CHECK(g6.proven && shadow_drop > 0);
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
  // --- rt72 sim ritmo REAL log rt70: pics ~5,3/s (62 em 11,6 s),
  // serr 1/3, poll 60 Hz, shadow sem push. Regra antiga: pres=1
  // congelado em repeat (drop_late em tudo). Nova: pres acompanha
  // a chegada, serr vira repeat, drop_late=0, 1o servido fresco
  // (indice >=30, nunca o frame velho do shadow), closes=1. ---
  {
    CutsceneRing ring; CutsceneGate g; g.auto_default = true;
    ring.set_frame_rate(30000.0 / 1001.0);
    const int64_t dur = ring.frame_dur_us;
    uint64_t serr_drop = 0, shadow_drop = 0, seq = 0;
    int64_t first_served_index = -1;
    // Chegada a cada 190 ms; poll a cada 16,7 ms ate 101 pics.
    int64_t next_arrival = 0;
    uint64_t i = 0;
    for (int64_t t = 0; i < 101; t += 16667) {
      if (t >= next_arrival) {
        const bool serr = (i % 3 == 0);
        if (serr) {
          g.observe_frame(i, 640, 448, 0x7000 + i, 1);
          ++serr_drop;
        } else if (!cutscene_should_push(g)) {
          g.observe_frame(i, 640, 448, 0x7000 + i, 0);
          ++shadow_drop;
          CHECK(ring.occupancy() == 0);  // shadow nao guarda velho
        } else {
          int slot = -1;
          auto pr = ring.push(ring.gen, i, int64_t(i) * dur, 640,
                              448, 0x7000 + i, t, &slot);
          CHECK(pr == CutscenePush::Ok);
          g.observe_frame(i, 640, 448, 0x7000 + i, 0);
        }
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
    std::printf("rt72 ritmo-real serve=%d pres=%llu rep=%llu "
                "drop_late=%llu serr_drop=%llu shadow_drop=%llu "
                "first_idx=%lld last_idx=%llu late_ms=%lld why=%s\n",
                g.serve_on() ? 1 : 0,
                (unsigned long long)ring.cnt.presented,
                (unsigned long long)ring.cnt.repeats,
                (unsigned long long)ring.cnt.drop_late,
                (unsigned long long)serr_drop,
                (unsigned long long)shadow_drop,
                (long long)first_served_index,
                (unsigned long long)ring.last_presented_index,
                (long long)(ring.cnt.max_late_us / 1000),
                cutscene_why_name(g, true, 1));
    CHECK(g.serve_on());
    CHECK(ring.cnt.presented > 40);  // nao congelou em pres=1
    CHECK(ring.cnt.drop_late == 0);
    CHECK(ring.cnt.repeats > ring.cnt.presented);  // gaps+serr
    CHECK(first_served_index >= 30);  // fresco, sem flash velho
    CHECK(ring.last_presented_index >= 97);  // acompanha produtor
    CHECK(ring.cnt.closes(ring.ready_occupancy()));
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
  if (!urtest::fails()) std::printf("test_cutscene_ring OK\n");
  return TEST_RESULT();
}
