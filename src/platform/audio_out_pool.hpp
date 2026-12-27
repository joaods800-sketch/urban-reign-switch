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

  void reset() {
    for (size_t i = 0; i < Buffers; ++i) {
      state[i] = State::kFree;
      fill_frames[i] = 0;
    }
    filling = -1;
  }

  int free_index() const {
    for (size_t i = 0; i < Buffers; ++i)
      if (state[i] == State::kFree) return static_cast<int>(i);
    return -1;
  }

  // Aceita ate `frames` frames stereo; retorna aceitos.
  // Buffer cheio vira kReady (take_ready entrega a saida).
  size_t write(const int16_t *src, size_t frames) {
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
    fill_frames[idx] = 0;
    ++released;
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
