// src/gs/band_pool.hpp
// Bandas horizontais p/ raster grande (22/12/2026, meta Eden >=10fps).
//
// Congelamento isolado (eden-bandas4): a versao anterior esperava ACK de
// TODOS os workers antes do proximo job. Worker atrasado/faminto no Eden
// (sleep de 50us vira ms+, core disputado) = run() bloqueado p/ sempre,
// GS parado, present congelado. Alem disso worker preemptado entre ler
// gen e claimar podia executar ctx de job velho (stack ja desfeita).
//
// Protocolo atual, sem ack e sem espera por worker:
//  - descritor do job (fn/ctx/nbands/next/done) so sob spinlock curto;
//  - claim valida a geracao sob o lock: worker atrasado claimo o job
//    ATUAL (fn/ctx vivos) ou nada; nunca ctx velho;
//  - quem chama tambem claimo bandas: workers mortos/famintos degradam
//    p/ serial na chamadora, nunca congelam;
//  - run() so espera bandas JA claimadas terminarem (trabalho limitado,
//    worker estava rodando quando claimou).
// Sem condition_variable (futex emulado no Eden custava mais que o ganho).
//
// SEM thread_local (crash Switch 22/12/2026, present=10, logo): libnx
// nunca inicializa TPIDR_EL0 nas threads novas (ps2_switch_tls.h do
// recomp: primeiro acesso thread_local = data abort silencioso). Eden
// inicializa TLS e rodou; no Switch anterior band_jobs=0 e nunca tocou.
// A guarda anti-nesting usa identidade de thread (hash do id), sem TLS.
#pragma once
#include <atomic>
#include <cstdint>
#include <chrono>
#include <functional>
#include <thread>
#include <vector>

namespace ur::gs {

class BandPool {
 public:
  using Fn = void (*)(void* ctx, int band);
  explicit BandPool(int workers = 2) {
    try {
      for (int i = 0; i < workers; ++i)
        threads_.emplace_back([this] { worker_loop(); });
    } catch (...) {}
  }
  ~BandPool() {
    stop_.store(true, std::memory_order_release);
    gen_.fetch_add(1, std::memory_order_release);
    for (auto& t : threads_) if (t.joinable()) t.join();
  }
  BandPool(const BandPool&) = delete;
  BandPool& operator=(const BandPool&) = delete;
  bool parallel() const { return !threads_.empty(); }
  uint64_t jobs() const { return jobs_.load(std::memory_order_relaxed); }
  uint64_t worker_bands() const { return worker_bands_.load(std::memory_order_relaxed); }
  uint64_t caller_bands() const { return caller_bands_.load(std::memory_order_relaxed); }

  // Workers quentes (meta <=33ms, 22/12): log Switch band_worker so
  // 31% das bandas -- worker dormia 50us e a chamadora claimava tudo
  // antes dele acordar. run() renova o prazo quente; worker gira sem
  // dormir ate o prazo. So no Switch: na VM/Eden girar rouba o teto
  // de CPU (motivo original do sleep).
  void keep_hot() {
#ifdef __SWITCH__
    const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    hot_until_ns_.store(now + 2000000, std::memory_order_relaxed);  // +2ms
#endif
  }

  void run(int nbands, Fn fn, void* ctx) {
    keep_hot();
    // Anti-nesting sem TLS: worker executando banda, ou a chamadora ja
    // dentro de um run() (fn chamando run de novo), roda serial.
    const uint64_t me = self_key();
    if (nbands < 2 || threads_.empty() || is_worker(me) ||
        caller_key_.load(std::memory_order_acquire) == me) {
      for (int b = 0; b < nbands; ++b) fn(ctx, b);
      return;
    }
    caller_key_.store(me, std::memory_order_release);
    uint64_t g;
    {
      Lock lk(lock_);
      fn_ = fn; ctx_ = ctx; nbands_ = nbands; next_ = 0;
      done_a_.store(0, std::memory_order_relaxed);
      g = ++gen_cur_;
      gen_.store(g, std::memory_order_release);
    }
    jobs_.fetch_add(1, std::memory_order_relaxed);
    claim_loop(g, true);
    // Espera da cauda SEM sleep (fila 8/8, 22/12 noite): sleep_for(20us)
    // no Switch acorda em granularidade de scheduler (>>20us); com
    // ~13 jobs de banda/present, a chamadora dormia a cada job e
    // acordava depois da ultima banda pronta -- latencia pura na
    // fila cheia. Bandas restantes ja foram claimadas por worker
    // rodando (trabalho limitado): spin curto + yield basta e nao
    // rouba core (yield entrega p/ quem esta terminando a banda).
    int spins = 0;
    while (done_a_.load(std::memory_order_acquire) < nbands) {
      if (++spins > 256) {
        std::this_thread::yield();
        spins = 0;
      }
    }
    caller_key_.store(0, std::memory_order_release);
  }

 private:
  struct Lock {
    std::atomic_flag& f;
    explicit Lock(std::atomic_flag& flag) : f(flag) {
      int spins = 0;
      while (f.test_and_set(std::memory_order_acquire)) {
        if (++spins > 256) { std::this_thread::yield(); spins = 0; }
      }
    }
    ~Lock() { f.clear(std::memory_order_release); }
  };
  static uint64_t self_key() {
    return uint64_t(std::hash<std::thread::id>{}(std::this_thread::get_id())) | 1u;
  }
  bool is_worker(uint64_t key) const {
    for (const auto& w : worker_keys_)
      if (w.load(std::memory_order_acquire) == key) return true;
    return false;
  }

  // Claim de 1 banda da geracao g. False = geracao avancou ou acabou.
  bool claim_one(uint64_t g, Fn& fn, void*& ctx, int& band) {
    Lock lk(lock_);
    if (gen_cur_ != g || next_ >= nbands_) return false;
    band = next_++;
    fn = fn_; ctx = ctx_;
    return true;
  }
  void finish_one(uint64_t /*g*/) {
    // Sem lock: run() so publica a proxima geracao depois de
    // done==nbands, entao todo finish e da geracao atual por
    // construcao (claim validou a geracao sob lock). Era 1 lock
    // extra por banda disputado com os claims.
    done_a_.fetch_add(1, std::memory_order_acq_rel);
  }
  void claim_loop(uint64_t g, bool is_caller) {
    Fn fn; void* ctx; int band;
    while (claim_one(g, fn, ctx, band)) {
      fn(ctx, band);
      (is_caller ? caller_bands_ : worker_bands_)
          .fetch_add(1, std::memory_order_relaxed);
      finish_one(g);
    }
  }
  void worker_loop() {
    for (auto& w : worker_keys_) {
      uint64_t expected = 0;
      if (w.compare_exchange_strong(expected, self_key(),
                                    std::memory_order_acq_rel))
        break;
    }
    uint64_t seen = 0;
    int idle = 0;
    for (;;) {
      const uint64_t g = gen_.load(std::memory_order_acquire);
      if (g != seen) {
        seen = g; idle = 0;
        if (stop_.load(std::memory_order_acquire)) return;
        claim_loop(g, false);
        continue;
      }
      // Sem ler stop_ aqui (fila 8/8): destrutor bumpa gen_ e o ramo
      // g!=seen ja checa; a leitura dividia cacheline com os
      // contadores incrementados por banda (false sharing no giro).
      // Spin curto (job seguinte costuma vir logo), depois dorme p/
      // nao roubar o teto de CPU da VM/Eden. No Switch, dentro do
      // prazo quente (feed ativo) nao dorme: wake de 50us+ custava
      // a banda inteira (worker so 31% no log).
      if (++idle > 512) {
        idle = 0;
#ifdef __SWITCH__
        const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        if (now < hot_until_ns_.load(std::memory_order_relaxed)) continue;
#endif
        std::this_thread::sleep_for(std::chrono::microseconds(50));
      }
    }
  }
  std::vector<std::thread> threads_;
  // Atomics quentes em cachelines separadas (fila 8/8): worker gira
  // lendo gen_, chamadora espera done_a_, claims disputam lock_ --
  // juntos, cada finish/claim invalidava a linha de quem girava.
  alignas(64) std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
  Fn fn_ = nullptr;      // sob lock_
  void* ctx_ = nullptr;  // sob lock_
  int nbands_ = 0;       // sob lock_
  int next_ = 0;         // sob lock_
  uint64_t gen_cur_ = 0; // sob lock_
  alignas(64) std::atomic<uint64_t> gen_{0};
  alignas(64) std::atomic<int> done_a_{0};
  alignas(64) std::atomic<bool> stop_{false};
  std::atomic<uint64_t> jobs_{0}, worker_bands_{0}, caller_bands_{0};
  std::atomic<uint64_t> worker_keys_[4]{};  // identidade dos workers
  alignas(64) std::atomic<uint64_t> caller_key_{0};  // chamadora em run()
  alignas(64) std::atomic<int64_t> hot_until_ns_{0}; // prazo workers quentes
};

}  // namespace ur::gs
