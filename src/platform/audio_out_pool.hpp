// rt71 frente B (audio mudo estrutural): pool puro de
// buffers de saida de audio do host. Log rt70 mesma sessao:
// audio ready=0 em 105 heartbeats, sub_frames=3453440 ==
// dropped_nostream, play_calls=0 -- o SPU2/IOP produz
// amostras (submitAudio) e o host descarta tudo porque o
// Switch nunca inicializou saida (audren/audout stub).
// Aqui: maquina de estados testavel no host (livre ->
// enchendo -> cheio p/ append -> tocando -> liberado),
// sem libnx. O caminho Switch (ps2_runtime.cpp) liga os
// buffers a audout (48 kHz, stereo, int16: formato do
// SPU2 e do audout). Overflow conta e descarta o excedente
// (nunca bloqueia o IOP); underrun nao fabrica amostra.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace ur::platform::rt71 {

// Buffers x FramesPerBuffer frames stereo int16.
// Padrao Switch: 4 x 4096 frames = 4 x 16 KiB (multiplo de
// 0x1000 exigido pelo audout), ~85 ms por buffer.
template <size_t Buffers = 4, size_t FramesPerBuffer = 4096>
struct AudioOutPool {
  static constexpr size_t kChannels = 2;
  static constexpr size_t kBufferBytes =
      FramesPerBuffer * kChannels * sizeof(int16_t);

  enum class State : uint8_t { kFree, kFilling, kReady, kPlaying };

  int16_t samples[Buffers][FramesPerBuffer * kChannels]{};
  State state[Buffers]{};
  size_t fill_frames[Buffers]{};  // frames validos no buffer
  int filling = -1;               // indice enchendo, -1 nenhum

  uint64_t submitted_frames = 0;  // frames aceitos
  uint64_t dropped_overflow = 0;  // frames descartados sem vaga
  uint64_t play_calls = 0;        // buffers entregues a saida
  uint64_t released = 0;          // buffers liberados pela saida
  // rt76c: frames efetivamente tocados (liberados pela
  // saida) = relogio de audio mestre do filme (RECVX/un5
  // ideia). So leitura p/ o presenter; submit intocado.
  uint64_t played_frames = 0;
  // rt72: play/released nao provam som (log rt71 play101
  // released100 submitted413696 sem dizer se era silencio).
  // peak/nonzero/silent nomeiam a amostra aceita; audivel
  // continua so o ouvido do Joao.
  uint64_t nonzero_frames = 0;  // frames aceitos com amostra != 0
  uint64_t silent_frames = 0;   // frames aceitos L==R==0
  uint32_t peak_abs = 0;        // maior |amostra| aceita
  uint64_t discarded = 0;       // buffers descartados (append falhou)
  // rt73: janela (heartbeat) separa abertura silenciosa de
  // stream mudo em regime: peak/nonzero/silent da janela,
  // zerados na leitura do diag. padded = silencio de
  // preenchimento do flush (data_size multiplo de 0x1000).
  uint64_t nonzero_win = 0, silent_win = 0, padded_frames = 0;
  uint32_t peak_win = 0;
  bool ever_nonzero = false;

  void reset() {
    for (size_t i = 0; i < Buffers; ++i) {
      state[i] = State::kFree;
      fill_frames[i] = 0;
    }
    filling = -1;
    submitted_frames = dropped_overflow = play_calls = released = 0;
    played_frames = 0;
    nonzero_frames = silent_frames = discarded = 0;
    nonzero_win = silent_win = padded_frames = 0;
    peak_abs = peak_win = 0;
    ever_nonzero = false;
  }

  int free_index() const {
    for (size_t i = 0; i < Buffers; ++i)
      if (state[i] == State::kFree) return static_cast<int>(i);
    return -1;
  }

  // Aceita ate `frames` frames stereo; retorna aceitos.
  // Buffer cheio vira kReady (take_ready entrega a saida).
  size_t write(const int16_t *src, size_t frames) {
    if (!src) { dropped_overflow += frames; return 0; }
    size_t done = 0;
    while (done < frames) {
      if (filling < 0) {
        filling = free_index();
        if (filling < 0) break;  // sem vaga: overflow contado
        state[filling] = State::kFilling;
        fill_frames[filling] = 0;
      }
      const size_t room = FramesPerBuffer - fill_frames[filling];
      const size_t n = room < frames - done ? room : frames - done;
      std::memcpy(&samples[filling][fill_frames[filling] * kChannels],
                  src + done * kChannels,
                  n * kChannels * sizeof(int16_t));
      fill_frames[filling] += n;
      done += n;
      if (fill_frames[filling] == FramesPerBuffer) {
        state[filling] = State::kReady;
        filling = -1;
      }
    }
    for (size_t i = 0; i < done; ++i) {
      const int32_t l = src[i * kChannels], r = src[i * kChannels + 1];
      if (l == 0 && r == 0) { ++silent_frames; ++silent_win; continue; }
      ++nonzero_frames; ++nonzero_win; ever_nonzero = true;
      const uint32_t al = static_cast<uint32_t>(l < 0 ? -l : l);
      const uint32_t ar = static_cast<uint32_t>(r < 0 ? -r : r);
      if (al > peak_abs) peak_abs = al;
      if (ar > peak_abs) peak_abs = ar;
      if (al > peak_win) peak_win = al;
      if (ar > peak_win) peak_win = ar;
    }
    submitted_frames += done;
    dropped_overflow += frames - done;
    return done;
  }

  // Fecha o buffer parcial (fim de stream/reset): vira
  // kReady com fill_frames < FramesPerBuffer. Sem amostra
  // fabricada: data_size do audout = fill_frames*4.
  bool flush_partial() {
    if (filling < 0 || fill_frames[filling] == 0) return false;
    state[filling] = State::kReady;
    filling = -1;
    return true;
  }

  size_t partial_frames() const {
    return filling < 0 ? 0u : fill_frames[filling];
  }

  // rt73: flush com padding de silencio ate o buffer cheio:
  // audout exige tamanho multiplo de 0x1000 e o parcial
  // rt72 ia com data_size quebrado (append pode recusar e
  // o fim do som some no quit/transicao). Padding contado,
  // nunca entra em submitted/nonzero/silent (nao e amostra
  // do guest).
  bool flush_partial_padded() {
    if (filling < 0 || fill_frames[filling] == 0) return false;
    const size_t pad = FramesPerBuffer - fill_frames[filling];
    std::memset(&samples[filling][fill_frames[filling] * kChannels],
                0, pad * kChannels * sizeof(int16_t));
    padded_frames += pad;
    fill_frames[filling] = FramesPerBuffer;
    state[filling] = State::kReady;
    filling = -1;
    return true;
  }

  // Le e zera a janela (diag heartbeat).
  void take_window(uint32_t *peak, uint64_t *nonzero,
                   uint64_t *silent) {
    *peak = peak_win; *nonzero = nonzero_win;
    *silent = silent_win;
    peak_win = 0; nonzero_win = silent_win = 0;
  }

  // Proximo buffer cheio p/ append na saida; -1 nenhum.
  // Marca kPlaying e conta play_calls (so na entrega real).
  int take_ready() {
    for (size_t i = 0; i < Buffers; ++i) {
      if (state[i] == State::kReady) {
        state[i] = State::kPlaying;
        ++play_calls;
        return static_cast<int>(i);
      }
    }
    return -1;
  }

  // Saida liberou o buffer (audoutGetReleasedAudioOutBuffer).
  bool release(int idx) {
    if (idx < 0 || static_cast<size_t>(idx) >= Buffers) return false;
    if (state[idx] != State::kPlaying) return false;
    state[idx] = State::kFree;
    played_frames += fill_frames[idx];  // rt76c tocado de verdade
    fill_frames[idx] = 0;
    ++released;
    return true;
  }

  // rt72: append falhou -- buffer volta sem contar released
  // (released e so liberacao real da saida; rt71 contava).
  bool discard(int idx) {
    if (idx < 0 || static_cast<size_t>(idx) >= Buffers) return false;
    if (state[idx] != State::kPlaying) return false;
    state[idx] = State::kFree;
    fill_frames[idx] = 0;
    ++discarded;
    return true;
  }

  size_t playing_count() const {
    size_t n = 0;
    for (size_t i = 0; i < Buffers; ++i)
      if (state[i] == State::kPlaying) ++n;
    return n;
  }
};

}  // namespace ur::platform::rt71
