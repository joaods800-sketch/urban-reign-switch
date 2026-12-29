// rt71 frente B: pool de saida de audio (host). Reproduz o
// caminho do log rt70: amostras chegam (sub_frames>0) e tem
// que sair (play_calls>0), nao cair em dropped_nostream.
#include "check.hpp"
#include "platform/audio_out_pool.hpp"

using namespace ur::platform::rt71;

static void test_write_ready_play_release() {
  AudioOutPool<4, 8> pool;
  int16_t src[64];
  for (int i = 0; i < 64; ++i) src[i] = static_cast<int16_t>(i);
  // 20 frames: 2 buffers cheios (8+8) + parcial de 4.
  CHECK(pool.write(src, 20) == 20);
  CHECK(pool.submitted_frames == 20);
  CHECK(pool.dropped_overflow == 0);
  const int a = pool.take_ready();
  const int b = pool.take_ready();
  CHECK(a >= 0 && b >= 0 && a != b);
  CHECK(pool.play_calls == 2);
  CHECK(pool.take_ready() == -1);  // parcial nao sai sozinho
  CHECK(pool.samples[a][0] == 0 && pool.samples[a][15] == 15);
  CHECK(pool.samples[b][0] == 16);
  // Flush do parcial entrega os 4 frames restantes.
  CHECK(pool.flush_partial());
  const int c = pool.take_ready();
  CHECK(c >= 0 && pool.fill_frames[c] == 4);
  CHECK(pool.samples[c][0] == 32 && pool.samples[c][7] == 39);
  CHECK(pool.play_calls == 3);
  // Liberacao devolve vaga; liberar de novo e recusado.
  CHECK(pool.release(a));
  CHECK(!pool.release(a));
  CHECK(pool.released == 1);
  CHECK(pool.played_frames > 0);  // rt76c relogio audio
  CHECK(pool.playing_count() == 2);
}

static void test_overflow_counted_not_blocking() {
  AudioOutPool<2, 4> pool;
  int16_t src[64]{};
  // 2 buffers x 4 = 8 frames de vaga; resto overflow.
  CHECK(pool.write(src, 20) == 8);
  CHECK(pool.dropped_overflow == 12);
  CHECK(pool.submitted_frames == 8);
  const int a = pool.take_ready();
  CHECK(a >= 0 && pool.release(a));
  // Vaga liberada aceita de novo.
  CHECK(pool.write(src, 4) == 4);
  CHECK(pool.dropped_overflow == 12);
}

static void test_reset() {
  AudioOutPool<4, 8> pool;
  int16_t src[16]{};
  pool.write(src, 8);
  CHECK(pool.take_ready() >= 0);
  pool.reset();
  CHECK(pool.playing_count() == 0);
  CHECK(pool.take_ready() == -1);
  CHECK(!pool.flush_partial());
}

static void test_rt72_peak_silent_discard() {
  AudioOutPool<4, 8> pool;
  int16_t silent[16]{};
  CHECK(pool.write(silent, 8) == 8);
  CHECK(pool.silent_frames == 8 && pool.nonzero_frames == 0);
  CHECK(pool.peak_abs == 0);  // play de silencio nomeado
  int16_t loud[16] = {-32768, 100, 0, 0, 500, -500};
  CHECK(pool.write(loud, 8) == 8);
  CHECK(pool.nonzero_frames == 2 && pool.silent_frames == 14);
  CHECK(pool.peak_abs == 32768u);
  const int a = pool.take_ready();
  const int b = pool.take_ready();
  CHECK(a >= 0 && b >= 0);
  // Append falhou: discard nao conta released.
  CHECK(pool.discard(a));
  CHECK(pool.discarded == 1 && pool.released == 0);
  CHECK(pool.release(b) && pool.released == 1);
  // Reset zera contadores (re-init nao herda numero velho).
  pool.reset();
  CHECK(pool.submitted_frames == 0 && pool.play_calls == 0);
  CHECK(pool.peak_abs == 0 && pool.discarded == 0);
  // Coerencia: submitted = nonzero + silent.
  int16_t mix[8] = {1, 0, 0, 0, 0, 2, 0, 0};
  pool.write(mix, 4);
  CHECK(pool.submitted_frames ==
        pool.nonzero_frames + pool.silent_frames);
}

static void test_rt73_window_padded() {
  AudioOutPool<4, 8> pool;
  int16_t silent[16]{};
  pool.write(silent, 8);  // abertura silenciosa
  uint32_t peak; uint64_t nz, sil;
  pool.take_window(&peak, &nz, &sil);
  CHECK(peak == 0 && nz == 0 && sil == 8);
  CHECK(!pool.ever_nonzero);
  int16_t loud[6] = {1085, -882, 0, 0, 10, 0};
  pool.write(loud, 3);  // parcial de 3 frames
  CHECK(pool.partial_frames() == 3);
  CHECK(pool.ever_nonzero);
  pool.take_window(&peak, &nz, &sil);
  CHECK(peak == 1085 && nz == 2 && sil == 1);
  // Janela zerou; acumulado nao.
  pool.take_window(&peak, &nz, &sil);
  CHECK(peak == 0 && nz == 0 && sil == 0);
  CHECK(pool.peak_abs == 1085 && pool.nonzero_frames == 2);
  // Flush padded: buffer cheio, padding contado fora do
  // submitted/silent do guest.
  const uint64_t sub = pool.submitted_frames;
  const uint64_t silentBefore = pool.silent_frames;
  CHECK(pool.flush_partial_padded());
  CHECK(pool.partial_frames() == 0);
  CHECK(pool.padded_frames == 5);
  CHECK(pool.submitted_frames == sub);
  CHECK(pool.silent_frames == silentBefore);
  int idx = -1;
  while ((idx = pool.take_ready()) >= 0) {
    if (pool.fill_frames[idx] == 8 && pool.samples[idx][0] == 1085) {
      CHECK(pool.samples[idx][6] == 0);   // padding zero
      CHECK(pool.samples[idx][15] == 0);
    }
  }
  CHECK(!pool.flush_partial_padded());  // nada parcial
}

int main() {
  test_write_ready_play_release();
  test_overflow_counted_not_blocking();
  test_reset();
  test_rt72_peak_silent_discard();
  test_rt73_window_padded();
  return TEST_RESULT();
}
