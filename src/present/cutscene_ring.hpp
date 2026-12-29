// src/present/cutscene_ring.hpp
// rt69 frente C: cutscene ring + CSC shader + present direto.
// Logica pura (sem deko3d/thread): ring de 3 frames YUV420, relogio
// de audio mestre (fallback monotonico), drop/repeat, quarentena por
// fence, geracao e gate shadow->serve. Prova host:
// tests/test_cutscene_ring.cpp.
//
// Por que: decoder MIT full-frame custa ~2,74 ms/frame no host
// (26/12) -- nao e o gargalo. O engasgo e a cadeia serial do guest
// CSC CPU + upload de tiles p/ VRAM + quad GS + present sem ring:
// perder um vsync dobra o intervalo. Aqui o decode (worker) produz
// p/ o ring e o present consome no ritmo do relogio, sem esperar
// decode: frame due apresenta, antigo dropa, sem due repete.
// Nivel L2 (desenho 24/12): o guest continua BDEC/CSC (estado
// integro, fallback livre a qualquer frame); so o present do filme
// sai do ring com CSC no shader. GPL/NVDEC fora.
#pragma once
#include <cstdint>
#include <cstring>

namespace ur::present {

// rt76c: anel 8 pictures YUV (RECVX MIT: filme thread propria,
// anel 8 YUV, PCM 0,5 s a frente, relogio audio, planos sobem
// 1x, conversao GPU; un5/vcs GPL so ideia: thread decode +
// anel + presenter direto, jogo mantem ritmo/skip/legenda).
// Era 3: burst de decode batia Full e o worker segurava o
// frame (backpressure no decode, nao no present).
constexpr uint32_t kCutsceneRingSlots = 8;
constexpr uint32_t kCutsceneMaxWidth = 720;
constexpr uint32_t kCutsceneMaxHeight = 480;
// Janela de avanco do decode rt76c: 240 ms (~7 frames 29,97,
// dentro do anel 8; PCM do RECVX vai 0,5 s a frente). Decode
// adiantado de verdade: quem prova empurra e o burst enche o
// anel sem Full; presenter consome por PTS x relogio (audio
// quando ha produtor, mono nomeado sem), repeat/drop nomeados
// nos contadores. Serr fora do ring (repeat cobre o PTS).
constexpr int64_t kCutsceneLeadWindowUs = 240000;
// Frame mais de 2 duracoes atrasado dropa em vez de exibir fora de
// sync (politica provada no prototipo de 24/12).
constexpr int64_t kCutsceneLateDropFrames = 2;
// Gate shadow->serve (rt71 janela, rt73 prova antecipada):
// janela deslizante de frames observados. O feed DMA online
// injeta lixo de emenda conhecido (<=128 B de YUV/matriz antes
// do comando classificar, re-feed de BCLR): serr e artefato da
// emenda, nao divergencia do decoder (offline o tap e serr=0;
// supply serviu 27970 MB com serr=46). Log rt70 real:
// serr_ev=31 em pics=101 -- exigir 90 limpos CONSECUTIVOS era
// inalcancavel (why=serr, pres=0). A janela rt71 (30 cheios,
// >=20 limpos) tambem era inalcancavel no ritmo real: log rt72
// 6qiw, pics ~5,3/s, census 12,83 s com win=6/10, shadow_drop=6
// (limpos descartados), serr_drop=4, why=gate_window, serve=0
// e a sessao acabou aos 14,9 s -- 30 observados a 5,3/s levam
// >=5,7 s de feed so p/ ENCHER a janela, e 20/30 (66,7%) fica
// acima da taxa limpa sustentada do padrao real (6/10=60% no
// rt72; sim rt73 serr 4/11 = 63,6% limpos: a janela cheia
// oscilaria 19-20/30 e o proven piscaria). rt73: prova com
// amostra minima de 10 observados (rt73), >=6 limpos E >=60% limpos
// na janela corrente, frame corrente limpo, dims/hash/indice
// integros em TODOS os observados (serr inclusive, latch
// duro); frame serr NUNCA entra no ring (repeat do anterior,
// PTS pelo indice preserva sync/legenda). rt75: amostra 10
// ainda travava na carga real (log rt74 4csu: feed so apos
// ~11 s pos-Capcom, census 12,86 s pics=6 win=3/5 seen=5
// clean=3 serr_drop=2 why=gate_window pushed=0 pres=0 e a
// sessao morreu aos 13,4 s antes do 10o observado): prova
// com amostra >=5, >=3 limpos E >=60% limpos, corrente
// limpo, mesma integridade dura em todos. No pior padrao
// compativel com o census (3 limpos + 2 serr, corrente
// serr) o proximo limpo prova em 6 (4/6); serr segue fora
// do ring e a histerese abaixo revoga se a janela cair
// <50% limpos (3/5 -> 2 serr seguidos = 3/7 revoga, sem
// latch). Amostra menor nao afrouxa integridade: dims/
// hash/indice/planos valem p/ todo frame e tempestade
// serr segue latchando. Depois de provado,
// histerese: so revoga (sem latch, guest volta, pode reprovar)
// se a janela cair abaixo de 50% limpos; latch serr so em
// tempestade: 10 seguidos ou janela cheia com <=10 limpos
// (>66% serr = decoder divergindo) -> fallback guest (L2).
constexpr uint32_t kCutsceneGateFrames = 30;
constexpr uint32_t kCutsceneGateCleanMin = 18;  // 60% de 30
constexpr uint32_t kCutsceneGateEarlyFrames = 5;   // rt75 (era 10)
constexpr uint32_t kCutsceneGateEarlyCleanMin = 3;  // rt75 (era 6)
constexpr uint32_t kCutsceneSerrConsecLatch = 10;
constexpr uint32_t kCutsceneSerrWindowCleanLatch = 10;

// ------------------------------------------------------------------
// CSC BT.601 limited, coeficientes EXATOS do CSC emulado
// (ps2_ipu.c csc_pixel/csc_combine): Y3=(149*(Y-16))>>6,
// Cr4=(204*(Cr-128))>>6, Cr5=(104*(Cr-128))>>6,
// Cb4=(50*(Cb-128))>>6, Cb5=(258*(Cb-128))>>6,
// R=(Y3+Cr4+1)>>1 etc. O shader usa as fracoes equivalentes
// (149/128, 204/128, 104/128, 50/128, 258/128); diferenca vs este
// inteiro e +-1 LSB (arredondamento), nunca outro coeficiente.
// ------------------------------------------------------------------
struct Rgb8 { uint8_t r, g, b; };
inline Rgb8 csc_bt601_guest(int y, int cb, int cr) {
  const int y3 = (149 * (y - 16)) >> 6;
  const int cr4 = (204 * (cr - 128)) >> 6;
  const int cr5 = (104 * (cr - 128)) >> 6;
  const int cb4 = (50 * (cb - 128)) >> 6;
  const int cb5 = (258 * (cb - 128)) >> 6;
  auto clamp255 = [](int v) {
    return uint8_t(v < 0 ? 0 : (v > 255 ? 255 : v));
  };
  return Rgb8{clamp255((y3 + cr4 + 1) >> 1),
              clamp255((y3 - cb4 - cr5 + 1) >> 1),
              clamp255((y3 + cb5 + 1) >> 1)};
}
// Fracoes do shader (mesma conta, float): expostas p/ o teste provar
// paridade shader x inteiro em toda a grade amostrada.
inline Rgb8 csc_bt601_shader_ref(int y, int cb, int cr) {
  const float yy = (149.0f / 128.0f) * float(y - 16);
  const float cbf = float(cb - 128), crf = float(cr - 128);
  auto q = [](float v) {
    int i = int(v + 0.5f);
    if (v < 0.0f) i = int(v - 0.5f);
    return uint8_t(i < 0 ? 0 : (i > 255 ? 255 : i));
  };
  return Rgb8{q(yy + (204.0f / 128.0f) * crf),
              q(yy - (50.0f / 128.0f) * cbf - (104.0f / 128.0f) * crf),
              q(yy + (258.0f / 128.0f) * cbf)};
}

// Hash amostrado FNV-1a dos planos (shadow: integridade/estabilidade
// do frame decodificado; nao compara com o guest -- tap do CSC do
// guest e fatia seguinte, declarado no relatorio).
inline uint64_t cutscene_frame_hash(const uint8_t* y, const uint8_t* u,
                                    const uint8_t* v, uint32_t w,
                                    uint32_t h) {
  uint64_t hash = 0xCBF29CE484222325ull ^ (uint64_t(w) << 32) ^ h;
  auto mix = [&hash](const uint8_t* p, size_t n) {
    if (!p) return;
    const size_t step = n > 4096 ? n / 4096 : 1;
    for (size_t i = 0; i < n; i += step) {
      hash ^= p[i];
      hash *= 0x100000001B3ull;
    }
  };
  mix(y, size_t(w) * h);
  mix(u, size_t((w + 1) / 2) * ((h + 1) / 2));
  mix(v, size_t((w + 1) / 2) * ((h + 1) / 2));
  return hash;
}

// rt75 carga do filme: planos validados ANTES do hash/push.
// O hash amostrado le w*h bytes de Y e cw*ch de U/V; dims de
// sequence header lixo ou plano curto do decoder liam fora do
// vetor no worker justamente na carga (pos-Capcom, sessao
// 4csu morreu com pics=6) -- e o gate so conferia dims DEPOIS
// do hash. Plano curto/dims fora do teto = nao hasheia, nao
// empurra: observe com hash=0 latcha nomeado (bad_dims se
// dims ruins, hash_degenerate se plano curto) e o guest
// segue apresentando (L2). Copia p/ o ring e exatamente
// ysz/csz/csz (layout empacotado que o present le), nunca o
// vetor inteiro com padding que deslocaria U/V.
inline bool cutscene_planes_ok(uint32_t w, uint32_t h,
                               size_t y_size, size_t u_size,
                               size_t v_size) {
  if (!w || !h || w > kCutsceneMaxWidth || h > kCutsceneMaxHeight)
    return false;
  const size_t ysz = size_t(w) * h;
  const size_t csz = size_t((w + 1) / 2) * ((h + 1) / 2);
  return y_size >= ysz && u_size >= csz && v_size >= csz;
}
// Serr delta sem underflow: total do decoder pode reiniciar
// (worker recriado) sem o last acompanhar; delta u64 gigante
// viraria serr_drop/tempestade fantasma. Total menor = conta
// do zero dele.
inline uint64_t cutscene_serr_delta(uint64_t total, uint64_t last) {
  return total >= last ? total - last : total;
}
// Feed overflow contando o chunk que entra: o check rt68/70
// so olhava a fila ANTES do append, um DMA grande na carga
// estourava o cap num append so (memoria sem teto no EE).
inline bool cutscene_feed_overflow(size_t queued, size_t incoming,
                                   size_t cap) {
  return queued > cap || incoming > cap - queued;
}

// Aspect-fit (mesma regra do present: maior retangulo com o aspecto
// da fonte dentro da tela, centrado).
struct CutsceneRect { uint32_t x, y, w, h; };
inline CutsceneRect cutscene_aspect_fit(uint32_t src_w, uint32_t src_h,
                                        uint32_t dst_w, uint32_t dst_h) {
  if (!src_w || !src_h || !dst_w || !dst_h) return {0, 0, 0, 0};
  uint32_t w = dst_w, h = uint32_t(uint64_t(dst_w) * src_h / src_w);
  if (h > dst_h) {
    h = dst_h;
    w = uint32_t(uint64_t(dst_h) * src_w / src_h);
  }
  return {(dst_w - w) / 2, (dst_h - h) / 2, w, h};
}

// ------------------------------------------------------------------
// Relogio de audio mestre. Quem nao pode engasgar e o audio; video
// dropa/repete p/ casar com ele. Produtor: amostras efetivamente
// tocadas (contador novo na saida de audio). Hoje o audio e stub
// (ps2_runtime: "no audren yet"), entao sem produtor o relogio cai
// p/ monotonico ancorado no 1o frame -- e o census diz clock=mono,
// nunca finge audio. Audio parado >500 ms tambem cai p/ mono
// (contado), sem salto: a ancora mono continua de onde o audio parou.
// ------------------------------------------------------------------
struct CutsceneAudioClock {
  bool have_audio = false;
  uint64_t anchor_samples = 0;   // amostras tocadas na ancora
  int64_t anchor_media_us = 0;   // tempo de midia na ancora
  uint32_t rate_hz = 0;
  uint64_t last_note_mono_us = 0;
  uint64_t stale_fallbacks = 0;
  bool stale_counted = false;
  uint64_t notes = 0;  // rt76c: produtor de audio ligado (census)

  void reset() { *this = CutsceneAudioClock{}; }
  // Ancora o tempo de midia (1o frame apresentado / inicio do filme).
  void anchor(int64_t media_us, uint64_t mono_us) {
    anchor_media_us = media_us;
    anchor_mono_us_ = mono_us;
    last_note_mono_us = mono_us;
    if (!have_audio) anchor_samples = 0;
  }
  void note_samples(uint64_t played, uint32_t rate, uint64_t mono_us) {
    if (!rate) return;
    ++notes;
    if (!have_audio || rate != rate_hz) {
      // rt76c primeira leitura/troca de taxa: reancora SEM salto
      // de verdade -- o tempo de midia corrente (mono ate aqui)
      // vira a ancora; antes anchor_media ficava no 1o frame e
      // a 1a nota tardia puxava a midia p/ tras (repeat/drop
      // espurio no presenter). Produtor real: frames liberados
      // pelo audout (pool.played_frames), so leitura.
      if (anchor_mono_us_ != 0 && mono_us > anchor_mono_us_)
        anchor_media_us += int64_t(mono_us - anchor_mono_us_);
      anchor_mono_us_ = mono_us;
      anchor_samples = played;
      rate_hz = rate;
      have_audio = true;
    }
    last_note_mono_us = mono_us;
    stale_counted = false;
    last_played_ = played;
  }
  // Tempo de midia agora. mono_us = relogio monotonico (us).
  int64_t media_us(uint64_t mono_us, bool* from_audio = nullptr) {
    if (have_audio && mono_us - last_note_mono_us <= 500000) {
      if (from_audio) *from_audio = true;
      const uint64_t delta = last_played_ - anchor_samples;
      return anchor_media_us +
             int64_t(delta * 1000000ull / rate_hz);
    }
    if (have_audio && !stale_counted) {
      stale_counted = true;
      ++stale_fallbacks;
      // Congela a ancora no ultimo tempo de audio e segue mono dai.
      const uint64_t delta = last_played_ - anchor_samples;
      anchor_media_us += int64_t(delta * 1000000ull / rate_hz);
      anchor_samples = last_played_;
      anchor_mono_us_ = last_note_mono_us;
    }
    if (from_audio) *from_audio = false;
    if (anchor_mono_us_ == 0) anchor_mono_us_ = mono_us;
    return anchor_media_us + int64_t(mono_us - anchor_mono_us_);
  }
  bool audio_live(uint64_t mono_us) const {
    return have_audio && mono_us - last_note_mono_us <= 500000;
  }

 private:
  uint64_t last_played_ = 0;
  uint64_t anchor_mono_us_ = 0;
};

// ------------------------------------------------------------------
// Ring de frames. Produtor (worker decode) empurra em ordem de
// exibicao com PTS sintetico (indice * duracao; o tap nao tem PTS).
// Consumidor (present) faz poll no vsync e NUNCA espera decode.
// Slot apresentado so volta a Free apos ack do fence daquele submit
// (quarentena: GPU pode ainda estar lendo os planos do slot).
// ------------------------------------------------------------------
enum class CutsceneSlotState : uint8_t { Free, Ready, Presenting };
enum class CutscenePoll : uint8_t {
  PresentNew,  // frame due novo no slot indicado
  Repeat,      // sem due novo: repete o ultimo (2:1 normal 29,97->60)
  Starved,     // sem due e sem anterior (decode atrasado no inicio)
};
enum class CutscenePush : uint8_t {
  Ok,
  Full,         // sem slot livre: produtor segura (backpressure)
  TooFarAhead,  // PTS alem da janela de 120 ms: produtor espera
  BadDims,      // fora do teto 720x480 / zero
  StaleGen,     // geracao velha (skip/reset): descarta
};

struct CutsceneSlot {
  CutsceneSlotState state = CutsceneSlotState::Free;
  uint32_t gen = 0;
  uint64_t index = 0;      // indice de exibicao na geracao
  int64_t pts_us = 0;      // PTS sintetico (tempo de midia)
  uint32_t w = 0, h = 0;
  uint64_t hash = 0;
  uint64_t present_seq = 0;  // submit que amostrou (quarentena)
};

struct CutsceneCounters {
  uint64_t pushed = 0, presented = 0, repeats = 0, starved = 0;
  uint64_t drop_due_old = 0;   // due antigo preterido por due mais novo
  uint64_t drop_late = 0;      // >2 frames atrasado
  uint64_t drop_gen = 0;       // descartado por troca de geracao
  uint64_t push_full = 0, push_ahead = 0;
  uint32_t ahead_max = 0;  // rt76c: ocupacao maxima do anel 8
  int64_t last_late_us = 0, max_late_us = 0;
  // Invariante de fechamento (census): todo frame empurrado ou foi
  // apresentado (incl. o que ainda ocupa slot Presenting p/ repeat),
  // dropado, ou ainda esta Ready esperando o poll.
  bool closes(uint32_t ready_in_ring) const {
    return pushed == presented + drop_due_old + drop_late + drop_gen +
                         ready_in_ring;
  }
};

struct CutsceneRing {
  CutsceneSlot slots[kCutsceneRingSlots];
  CutsceneCounters cnt;
  uint32_t gen = 1;
  int64_t frame_dur_us = 1001000 / 30;  // 30000/1001 default
  int last_presented_slot = -1;
  uint64_t last_presented_index = 0;
  bool have_presented = false;

  void set_frame_rate(double fps) {
    if (fps > 1.0 && fps < 240.0)
      frame_dur_us = int64_t(1000000.0 / fps + 0.5);
  }
  uint32_t occupancy() const {
    uint32_t n = 0;
    for (auto& s : slots)
      if (s.state != CutsceneSlotState::Free) ++n;
    return n;
  }
  uint32_t ready_occupancy() const {
    uint32_t n = 0;
    for (auto& s : slots)
      if (s.state == CutsceneSlotState::Ready) ++n;
    return n;
  }
  // Skip/reset/troca de sequencia: frames da geracao velha nunca
  // apresentam. Presenting espera o fence (nao libera na marra).
  void bump_generation() {
    ++gen;
    for (auto& s : slots) {
      if (s.state == CutsceneSlotState::Ready) {
        s.state = CutsceneSlotState::Free;
        ++cnt.drop_gen;
      }
    }
    have_presented = false;
    last_presented_slot = -1;
  }
  CutscenePush push(uint32_t frame_gen, uint64_t index, int64_t pts_us,
                    uint32_t w, uint32_t h, uint64_t hash,
                    int64_t media_now_us, int* out_slot = nullptr) {
    if (frame_gen != gen) return CutscenePush::StaleGen;
    if (!w || !h || w > kCutsceneMaxWidth || h > kCutsceneMaxHeight)
      return CutscenePush::BadDims;
    if (pts_us - media_now_us > kCutsceneLeadWindowUs) {
      ++cnt.push_ahead;
      return CutscenePush::TooFarAhead;
    }
    for (uint32_t i = 0; i < kCutsceneRingSlots; ++i) {
      if (slots[i].state != CutsceneSlotState::Free) continue;
      slots[i] = CutsceneSlot{CutsceneSlotState::Ready, gen, index,
                              pts_us, w, h, hash, 0};
      ++cnt.pushed;
      if (occupancy() > cnt.ahead_max) cnt.ahead_max = occupancy();
      if (out_slot) *out_slot = int(i);
      return CutscenePush::Ok;
    }
    ++cnt.push_full;
    return CutscenePush::Full;
  }
  // Poll do present. present_seq = seq do submit que vai amostrar o
  // slot (quarentena ate fence_ack(present_seq)).
  CutscenePoll poll(int64_t media_now_us, uint64_t present_seq,
                    int* out_slot) {
    // Due = PTS <= agora (+ meia duracao de tolerancia de fase).
    const int64_t due_until = media_now_us + frame_dur_us / 2;
    int best = -1;
    for (uint32_t i = 0; i < kCutsceneRingSlots; ++i) {
      const auto& s = slots[i];
      if (s.state != CutsceneSlotState::Ready || s.gen != gen) continue;
      if (s.pts_us > due_until) continue;
      if (best < 0 || s.index > slots[best].index) best = int(i);
    }
    if (best < 0) {
      if (have_presented &&
          slots[last_presented_slot].state ==
              CutsceneSlotState::Presenting) {
        ++cnt.repeats;
        if (out_slot) *out_slot = last_presented_slot;
        return CutscenePoll::Repeat;
      }
      ++cnt.starved;
      return CutscenePoll::Starved;
    }
    // Due antigos preteridos e o proprio best se estiver >2 frames
    // atrasado: dropa, nunca exibe fora de sync.
    for (uint32_t i = 0; i < kCutsceneRingSlots; ++i) {
      auto& s = slots[i];
      if (s.state != CutsceneSlotState::Ready || s.gen != gen) continue;
      if (int(i) == best) continue;
      if (s.pts_us <= due_until && s.index < slots[best].index) {
        s.state = CutsceneSlotState::Free;
        ++cnt.drop_due_old;
      }
    }
    auto& b = slots[best];
    const int64_t late = media_now_us - b.pts_us;
    // rt72: nunca dropa o frame MAIS NOVO que chegou. Log real
    // rt70: pics=62 em 11,6 s (~5,3 pics/s, guest/feed lento) com
    // PTS sintetico 29,97: todo frame chega segundos "atrasado"
    // vs relogio mono ancorado no 1o frame. A regra rt69-71
    // (late>2 dur -> drop+repeat) apresentava 1 frame e congelava
    // o serve em repeat p/ sempre (pres=1, guest nao volta pq o
    // poll "serve"). Frame mais novo atrasado e o mais fresco
    // possivel: apresenta (late_ms no census nomeia a deriva do
    // produtor), repeat cobre os gaps e o serr dropado. Drop
    // late so quando ja existe frame Ready mais novo (burst/
    // stall do consumidor): ai o best e velho de verdade e o
    // mais novo preserva sync/legenda sem congelar.
    bool newer_ready = false;
    for (uint32_t i = 0; i < kCutsceneRingSlots; ++i) {
      const auto& s = slots[i];
      if (s.state == CutsceneSlotState::Ready && s.gen == gen &&
          s.index > b.index)
        newer_ready = true;
    }
    if (late > kCutsceneLateDropFrames * frame_dur_us &&
        have_presented && newer_ready) {
      b.state = CutsceneSlotState::Free;
      ++cnt.drop_late;
      // Sem frame em sync: repete o anterior (nunca congela o poll).
      if (slots[last_presented_slot].state ==
          CutsceneSlotState::Presenting) {
        ++cnt.repeats;
        if (out_slot) *out_slot = last_presented_slot;
        return CutscenePoll::Repeat;
      }
      ++cnt.starved;
      return CutscenePoll::Starved;
    }
    // Slot anterior apresentado libera p/ reuso so via fence_ack;
    // aqui ele apenas deixa de ser o "ultimo" (segue Presenting).
    b.state = CutsceneSlotState::Presenting;
    b.present_seq = present_seq;
    last_presented_slot = best;
    last_presented_index = b.index;
    have_presented = true;
    ++cnt.presented;
    cnt.last_late_us = late;
    if (late > cnt.max_late_us) cnt.max_late_us = late;
    if (out_slot) *out_slot = best;
    return CutscenePoll::PresentNew;
  }
  // Fence do submit seq sinalizou: slots amostrados por submits
  // <= seq e que nao sao o ultimo apresentado voltam a Free. O
  // ultimo fica p/ repeat ate ser substituido (e ai o fence dele
  // ja sinalizou faz tempo -- fila serial).
  void fence_ack(uint64_t seq) {
    for (uint32_t i = 0; i < kCutsceneRingSlots; ++i) {
      auto& s = slots[i];
      if (s.state != CutsceneSlotState::Presenting) continue;
      if (int(i) == last_presented_slot) continue;
      if (s.present_seq <= seq) s.state = CutsceneSlotState::Free;
    }
  }
};

// ------------------------------------------------------------------
// Gate shadow->serve + fallback. Serve exige TODOS: caminho ativo
// (auto_default rt69 tudo-combinada, sem flag manual, ou serve_flag),
// prova rt73/rt75 (acima: >=5 observados, >=3 e >=60% limpos, frame
// corrente limpo, dims estaveis, hash nao-degenerado, indice
// monotonico em todos os observados), sem fallback latched.
// Falha dura (dims/hash/indice/kill/tempestade serr) latcha
// fallback com razao nomeada ate o proximo filme (bump de
// geracao rearma shadow, nunca serve direto); serr isolado so
// dropa aquele frame do ring, serve segue no repeat; janela
// abaixo de 50% limpos revoga a prova sem latch (guest volta).
// ------------------------------------------------------------------
enum class CutsceneFallback : uint8_t {
  None, KillSwitch, Serr, BadDims, HashDegenerate, IndexJump,
  FenceTimeout, QueueDead, GuestLeftMovie, GateNotProven, QueueOverflow,
};
inline const char* cutscene_fallback_name(CutsceneFallback f) {
  switch (f) {
    case CutsceneFallback::None: return "-";
    case CutsceneFallback::KillSwitch: return "killswitch";
    case CutsceneFallback::Serr: return "serr";
    case CutsceneFallback::BadDims: return "bad_dims";
    case CutsceneFallback::HashDegenerate: return "hash_degenerate";
    case CutsceneFallback::IndexJump: return "index_jump";
    case CutsceneFallback::FenceTimeout: return "fence_timeout";
    case CutsceneFallback::QueueDead: return "queue_dead";
    case CutsceneFallback::GuestLeftMovie: return "guest_left_movie";
    case CutsceneFallback::GateNotProven: return "gate_not_proven";
  case CutsceneFallback::QueueOverflow: return "queue_overflow";
  }
  return "?";
}

struct CutsceneGate {
  bool serve_flag = false;     // moviedirect.serve (opt-in explicito)
  bool shadow_flag = false;    // moviedirect.shadow (shadow-only)
  bool auto_default = false;   // rt69: ativo sem flag, serve so provado
  bool kill = false;           // moviedirect.off / movienative.off
  uint32_t clean_streak = 0;
  bool proven = false;
  CutsceneFallback latched = CutsceneFallback::None;
  uint64_t fallbacks = 0;
  // rt71: janela deslizante limpo/serr dos ultimos
  // kCutsceneGateFrames observados (bitmask, bit0 = mais recente).
  uint64_t serr_events = 0;
  uint32_t serr_consec = 0;
  uint32_t window_clean = 0;   // limpos na janela corrente
  uint32_t window_seen = 0;    // observados na janela (<=30)
  uint32_t window_bits = 0;    // 1=limpo por frame, bit0 recente
  // rt73: contadores do filme p/ o census provar QUANDO provou
  // (prove_at = total_seen na 1a prova; -1 = nunca) e se a
  // histerese revogou/reprovou no caminho.
  uint64_t total_seen = 0;
  uint64_t total_clean = 0;
  int64_t proven_at_total = -1;
  uint64_t prove_events = 0;
  uint64_t revoke_events = 0;
  uint32_t expect_w = 0, expect_h = 0;
  uint64_t expect_index = 0;
  bool have_expect = false;

  bool shadow_on() const {
    return !kill && (shadow_flag || serve_flag || auto_default);
  }
  bool serve_on() const {
    return !kill && (serve_flag || auto_default) && proven &&
           latched == CutsceneFallback::None;
  }
  void new_movie() {
    clean_streak = 0;
    proven = false;
    latched = CutsceneFallback::None;
    serr_events = 0;
    serr_consec = 0;
    window_clean = 0;
    window_seen = 0;
    window_bits = 0;
    total_seen = 0;
    total_clean = 0;
    proven_at_total = -1;
    prove_events = 0;
    revoke_events = 0;
    have_expect = false;
    expect_w = expect_h = 0;
  }
  void latch(CutsceneFallback why) {
    if (latched == CutsceneFallback::None) {
      latched = why;
      ++fallbacks;
    }
    proven = false;
    clean_streak = 0;
  }
  // Observa um frame decodificado em shadow. serr_delta = erros de
  // slice novos desde o frame anterior. Retorna true se o frame e
  // limpo (pode ir p/ o ring); false = serr (dropa do ring, repeat
  // do anterior cobre o PTS) ou falha dura latched. Integridade
  // (dims/hash/indice) vale p/ TODO frame, serr ou nao: emenda nao
  // explica dims trocadas nem indice pulado.
  bool observe_frame(uint64_t index, uint32_t w, uint32_t h,
                     uint64_t hash, uint64_t serr_delta) {
    if (kill) { latch(CutsceneFallback::KillSwitch); return false; }
    if (!w || !h || w > kCutsceneMaxWidth || h > kCutsceneMaxHeight) {
      latch(CutsceneFallback::BadDims);
      return false;
    }
    if (hash == 0) { latch(CutsceneFallback::HashDegenerate); return false; }
    if (have_expect) {
      if (w != expect_w || h != expect_h) {
        latch(CutsceneFallback::BadDims);
        return false;
      }
      if (index != expect_index) {
        latch(CutsceneFallback::IndexJump);
        return false;
      }
    }
    expect_w = w; expect_h = h; expect_index = index + 1;
    have_expect = true;
    const bool clean = serr_delta == 0;
    if (clean) {
      serr_consec = 0;
      ++clean_streak;
    } else {
      ++serr_events;
      ++serr_consec;
      clean_streak = 0;
    }
    // Janela deslizante: entra o frame, sai o de 30 atras.
    if (window_seen == kCutsceneGateFrames &&
        (window_bits & (1u << (kCutsceneGateFrames - 1))))
      --window_clean;
    window_bits = ((window_bits << 1) | (clean ? 1u : 0u)) &
                  ((1u << kCutsceneGateFrames) - 1u);
    if (window_seen < kCutsceneGateFrames) ++window_seen;
    if (clean) ++window_clean;
    ++total_seen;
    if (clean) ++total_clean;
    if (latched != CutsceneFallback::None) return clean;
    // Tempestade serr = divergencia real: fallback guest (L2).
    if (serr_consec >= kCutsceneSerrConsecLatch ||
        (window_seen == kCutsceneGateFrames &&
         window_clean <= kCutsceneSerrWindowCleanLatch)) {
      latch(CutsceneFallback::Serr);
      return false;
    }
    // rt73/rt75 prova antecipada + histerese (ver constantes):
    // prova com amostra >=5, >=3 limpos, >=60% na janela e o
    // frame corrente limpo; provado, so revoga abaixo de 50%
    // (sem latch: guest volta e a janela pode reprovar). Sem
    // isso o padrao real 6/10 do log rt72 nunca servia e a
    // janela cheia a 63,6% limpos piscava o proven em 19-20/30.
    if (!proven) {
      if (clean && window_seen >= kCutsceneGateEarlyFrames &&
          window_clean >= kCutsceneGateEarlyCleanMin &&
          window_clean * 5u >= window_seen * 3u) {
        proven = true;
        ++prove_events;
        if (proven_at_total < 0)
          proven_at_total = int64_t(total_seen);
      }
    } else if (window_seen >= kCutsceneGateEarlyFrames &&
               window_clean * 2u < window_seen) {
      proven = false;
      ++revoke_events;
    }
    return clean;
  }
};

// rt72: frame limpo so entra no ring quando ja esta servindo.
// Em shadow (gate provando/latched/shadow-only) o ring nao tem
// consumidor: guardar os 3 primeiros frames fazia o 1o present
// pos-gate ser um frame velho (indice ~2 com produtor no ~30,
// flash fora de sync) e copiar planos a toa (CPU/memcpy contra
// unique). Shadow observa o gate e descarta contado
// (shadow_drop). Latch pos-serve: volta a descartar sem
// backpressure (worker nunca trava, guest livre).
// rt74: a decisao e DEPOIS de observar o frame corrente, entao
// o frame limpo que prova o gate ja empurra (e o mais fresco
// que existe; descartar e esperar o proximo limpo abria a
// janela do bug do log rt73 1qd2, abaixo).
inline bool cutscene_should_push(const CutsceneGate& g) {
  return g.serve_on();
}

// rt74 causa provada (log rt73 urban__30__1_1qd2): prove_at=10
// win=24/30 pics=91 serr_drop=27, mas pushed=0 pres=0 serve=0
// why=guest_left_movie. O poll latchava guest_left quando
// occupancy==0 e mono-last_push>2 s; last_push nasce 0 e so
// muda num push que, em shadow, nunca acontece -- no 1o poll
// (60 Hz) apos a prova, antes do proximo frame limpo chegar
// (~140-190 ms no ritmo real), o serve morria latched p/ o
// filme inteiro. Guest saiu e verdade do PRODUTOR (chegada de
// frame decodificado, limpo ou serr), nao do push: 2 s sem
// frame novo servindo = fallback guest nomeado, mesmo com o
// slot de repeat ocupado (senao o repeat prendia a tela p/
// sempre apos o fim/skip do filme e a legenda/gameplay do
// guest nunca voltava). Frame chegando = guest no filme,
// occupancy/pushed irrelevantes.
constexpr uint64_t kCutsceneGuestLeftUs = 2000000;
inline bool cutscene_guest_left(bool serve_on, bool anchored,
                                uint64_t mono_us,
                                uint64_t last_frame_mono_us) {
  return serve_on && anchored && last_frame_mono_us != 0 &&
         mono_us > last_frame_mono_us &&
         mono_us - last_frame_mono_us > kCutsceneGuestLeftUs;
}

enum class CutsceneFrameAction : uint8_t {
  Push,        // limpo e servindo (incl. o frame que provou)
  ShadowDrop,  // limpo sem serve: observa e descarta contado
  SerrDrop,    // serr: nunca entra no ring, repeat cobre o PTS
};

// Produtor observe-once: o worker retenta o MESMO frame quando
// o ring da Full/TooFarAhead (backpressure). Observar de novo
// no retry contaria 2x e latcharia IndexJump (expect_index ja
// avancou). pending guarda o indice observado e se era limpo
// (serr_delta==0; falha dura de integridade aparece no latch
// do gate e vira ShadowDrop/SerrDrop, nunca Push, porque
// serve_on cai). last_frame_mono_us marca a 1a chegada de
// cada indice (retry nao mascara guest que saiu: hold >2 s
// latcha guest_left no poll e o retry seguinte descarta em
// shadow, destravando o worker p/ o fallback guest/L2).
struct CutsceneProducer {
  int64_t pending_index = -1;
  bool pending_clean = false;
  uint64_t last_frame_mono_us = 0;

  void reset() { *this = CutsceneProducer{}; }
  // true = observou agora; false = retry do mesmo indice.
  bool observe_once(CutsceneGate& gate, uint64_t index, uint32_t w,
                    uint32_t h, uint64_t hash, uint64_t serr_delta,
                    uint64_t mono_us) {
    if (pending_index == int64_t(index)) return false;
    pending_index = int64_t(index);
    pending_clean = serr_delta == 0;
    last_frame_mono_us = mono_us;
    gate.observe_frame(index, w, h, hash, serr_delta);
    return true;
  }
  CutsceneFrameAction action(const CutsceneGate& gate) const {
    if (!pending_clean) return CutsceneFrameAction::SerrDrop;
    return gate.serve_on() ? CutsceneFrameAction::Push
                           : CutsceneFrameAction::ShadowDrop;
  }
  void commit() { pending_index = -1; pending_clean = false; }
  bool guest_left(const CutsceneGate& gate, bool anchored,
                  uint64_t mono_us) const {
    return cutscene_guest_left(gate.serve_on(), anchored, mono_us,
                               last_frame_mono_us);
  }
};

// rt72 why nomeado, rt73 limiar novo: todo nao-serve nomeado.
// Ordem: kill > latch > serving > shadow-only > sem feed >
// feed sem frame > amostra pronta mas limpos abaixo de 60%
// (gate_low_clean) > ainda provando amostra (gate_window).
inline const char* cutscene_why_name(const CutsceneGate& g,
                                     bool anchored,
                                     uint64_t fed_bytes) {
  if (g.kill) return "killswitch";
  if (g.latched != CutsceneFallback::None)
    return cutscene_fallback_name(g.latched);
  if (g.serve_on()) return "serving";
  if (g.shadow_flag && !g.serve_flag && !g.auto_default)
    return "shadow_only";
  if (!anchored && fed_bytes == 0) return "no_feed";
  if (!anchored) return "no_frames";
  if (g.window_seen >= kCutsceneGateEarlyFrames &&
      g.window_clean * 5u < g.window_seen * 3u)
    return "gate_low_clean";
  return "gate_window";
}

// rt72: agenda do census MOVIE-DIRECT. Era 30 s fixo no present
// (ps2_runtime): sessao real rt71 durou 14,7 s (boot quebrado,
// CD id=65) e saiu com ZERO census -- why/serve/pres invisiveis
// justamente no log que precisava nomear o nao-serve. Primeiro
// census aos 2 s, depois a cada 5 s: linha ~1,5 KB a cada 5 s e
// desprezivel vs heartbeat e nao toca pisca/HUD/unique (sem
// custo por frame; hang-diag segue 30 s, separado).
constexpr int64_t kCutsceneCensusFirstMs = 2000;
constexpr int64_t kCutsceneCensusEveryMs = 5000;
inline bool cutscene_census_due(int64_t elapsed_ms,
                                int64_t last_census_ms) {
  if (last_census_ms < 0) return elapsed_ms >= kCutsceneCensusFirstMs;
  return elapsed_ms - last_census_ms >= kCutsceneCensusEveryMs;
}

// rt70: quem quer o feed DMA do stream PSS p/ o worker decoder.
// O supply nativo de MB (BDEC) segue gate proprio (OFF padrao desde
// rt54); shadow do decoder e o ring do filme precisam do feed mesmo
// com o supply desligado. feed_dead = fila estourou (fallback
// nomeado): para de alimentar ate o proximo filme/reset, sem
// bloquear o guest. Bug rt69: ps2_ipu.c so alimentava com o supply
// ligado -> pushed=0/streak=0 no log real, gate nunca fechava.
inline bool cutscene_feed_wanted(bool native_supply, bool decoder_shadow,
                                 bool movie_shadow, bool feed_dead) {
  if (native_supply) return true;
  return !feed_dead && (decoder_shadow || movie_shadow);
}

// rt73 feed mais cedo: pre-aquecer o worker decoder no present
// (poll) antes do 1o frame ancorar, em vez de criar a thread +
// decoder so no 1o feed DMA (latencia de spawn no caminho do
// 1o frame, justamente com o guest ja lento a ~5,3 pics/s).
// Worker pre-aquecido fica bloqueado na fila (sem CPU); kill-
// switch ja esta embutido em shadow_on. Supply MB nao muda.
inline bool cutscene_prewarm_wanted(bool shadow_on, bool anchored) {
  return shadow_on && !anchored;
}

}  // namespace ur::present
