// Pool de bandas: corretude sob jobs minusculos (worker atrasado nao
// pode executar ctx velho nem travar o proximo job esperando ack).
#include "check.hpp"
#include "gs/band_pool.hpp"
#include <atomic>

using namespace ur::gs;

int main() {
  BandPool pool(2);
  std::atomic<long> total{0};
  // Jobs minusculos em sequencia: chamadora costuma fazer tudo antes
  // dos workers acordarem; total exato prova sem banda dupla/perdida.
  for (long job = 0; job < 50000; ++job) {
    struct Ctx { std::atomic<long>* t; };
    Ctx ctx{&total};
    pool.run(3, [](void* p, int) {
      static_cast<Ctx*>(p)->t->fetch_add(1);
    }, &ctx);
    CHECK(total.load() == (job + 1) * 3);
  }
  // Jobs com trabalho: workers participam.
  for (long job = 0; job < 2000; ++job) {
    struct Ctx { std::atomic<long>* t; };
    Ctx ctx{&total};
    pool.run(3, [](void* p, int) {
      volatile long s = 0;
      for (int i = 0; i < 50000; ++i) s += i;
      static_cast<Ctx*>(p)->t->fetch_add(1);
    }, &ctx);
  }
  CHECK(total.load() == 50000 * 3 + 2000 * 3);
  CHECK(pool.worker_bands() > 0);
  // Pool sem workers = serial, nunca trava.
  BandPool serial(0);
  long n = 0;
  serial.run(3, [](void* p, int) { ++*static_cast<long*>(p); }, &n);
  CHECK(n == 3);
  return TEST_RESULT();
}
