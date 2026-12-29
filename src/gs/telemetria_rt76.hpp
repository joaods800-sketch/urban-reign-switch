// rt76-telemetria (28/12/2026, log rt75 dwyc crash 13,2s
// sem combate): nucleo PURO de telemetria. So contadores,
// aneis limitados e decisoes de nomeacao -- nenhum
// comportamento grafico/audio/quit/cutscene muda aqui.
// Host prova a aritmetica; Switch so o log da sessao prova.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>

namespace ur::gs::rt76 {

// --- Percentis exatos em anel limitado ---------------------
// Retem as ultimas N amostras (ms inteiros); percentil e
// exato sobre o retido, nao sobre a sessao inteira. O log
// nomeia n_retido/n_total p/ ninguem ler como sessao toda.
template <int N = 1024>
struct IntervalRing {
  uint32_t buf[N] = {};
  uint64_t total = 0;
  int head = 0, kept = 0;
  void push(uint32_t ms) {
    buf[head] = ms;
    head = (head + 1) % N;
    if (kept < N) ++kept;
    ++total;
  }
  // p em [0,100]; 0 se vazio. Ordena copia (log 1/s, barato).
  uint32_t percentile(int p) const {
    if (kept == 0) return 0;
    uint32_t tmp[N];
    for (int i = 0; i < kept; ++i) tmp[i] = buf[i];
    std::sort(tmp, tmp + kept);
    int idx = (p * kept + 99) / 100 - 1;  // nearest-rank
    if (idx < 0) idx = 0;
    if (idx >= kept) idx = kept - 1;
    return tmp[idx];
  }
  uint32_t max_ms() const {
    uint32_t m = 0;
    for (int i = 0; i < kept; ++i) m = std::max(m, buf[i]);
    return m;
  }
};

// --- Fase ---------------------------------------------------
// Sinais reais disponiveis no present: total de presents,
// present de filme recente e declaracao externa (arquivo de
// fase escrito pelo pai/Joao, lido 1/s). Menu/combate/
// missao/pause NAO sao distinguiveis com certeza pelos
// sinais versionados: sem declaracao, fase_estimada=unknown
// (nunca inventar combate). Filme = present do ring de
// filme nos ultimos 2 s. Boot = primeiros 30 presents.
enum class Phase : int {
  Unknown = 0, Boot, Logo, Menu, Filme, Combate, Pause,
  Quit, Missao
};
inline const char* phase_name(Phase p) {
  switch (p) {
    case Phase::Boot: return "boot";
    case Phase::Logo: return "logo";
    case Phase::Menu: return "menu";
    case Phase::Filme: return "filme";
    case Phase::Combate: return "combate";
    case Phase::Pause: return "pause";
    case Phase::Quit: return "quit";
    case Phase::Missao: return "missao";
    default: return "unknown";
  }
}
// Texto do arquivo de fase -> Phase (Unknown se invalido).
inline Phase phase_from_text(const char* s) {
  if (!s) return Phase::Unknown;
  struct E { const char* n; Phase p; };
  static const E kE[] = {
      {"boot", Phase::Boot}, {"logo", Phase::Logo},
      {"menu", Phase::Menu}, {"filme", Phase::Filme},
      {"combate", Phase::Combate}, {"combat", Phase::Combate},
      {"pause", Phase::Pause}, {"quit", Phase::Quit},
      {"missao", Phase::Missao}, {"mission", Phase::Missao}};
  for (const E& e : kE) {
    const size_t n = std::strlen(e.n);
    if (std::strncmp(s, e.n, n) == 0 &&
        (s[n] == '\0' || s[n] == '\n' || s[n] == '\r' ||
         s[n] == ' ' || s[n] == '\t'))
      return e.p;
  }
  return Phase::Unknown;
}
inline Phase phase_estimated(uint64_t presents_total,
                             bool movie_recent) {
  if (presents_total < 30) return Phase::Boot;
  if (movie_recent) return Phase::Filme;
  return Phase::Unknown;
}
// Silencio de audio esperado por fase (estimada/declarada):
// boot/logo/menu/filme carregando pode ser mudo sem ser
// falha; combate/missao mudo e sinal, nao prova.
inline bool audio_silence_expected(Phase p) {
  return p == Phase::Boot || p == Phase::Logo ||
         p == Phase::Menu || p == Phase::Filme ||
         p == Phase::Unknown;
}

// --- Clock --------------------------------------------------
// Tentativa (pcvSetClockRate) x efetivo (clkrstGetClockRate)
// sao coisas distintas (dwyc: pedido GPU460.8/CPU1785 com
// rc 0x4b59, efetivo GPU768/CPU1785/MEM1600). Divergencia
// pedido x efetivo reprova comparacao salvo declaracao do
// clock congelado pelo pai (gate --clock-declarado).
struct ClockReading {
  uint32_t cpu_mhz = 0, mem_mhz = 0, gpu_mhz = 0;
  bool known() const {
    return cpu_mhz != 0 && mem_mhz != 0 && gpu_mhz != 0;
  }
  bool same(const ClockReading& o) const {
    return cpu_mhz == o.cpu_mhz && mem_mhz == o.mem_mhz &&
           gpu_mhz == o.gpu_mhz;
  }
};
// Result libnx: modulo nos 9 bits baixos, descricao acima.
inline uint32_t result_module(uint32_t rc) { return rc & 0x1FFu; }
inline uint32_t result_description(uint32_t rc) {
  return (rc >> 9) & 0x1FFFu;
}

// --- Atlas: soma fechada ------------------------------------
// live + free_rep + unrep == total. free_rep e so o livre
// REPRESENTADO por slot (dwyc: free=0 com 82,4% nao
// representado; o nome antigo free_px induzia ao erro).
inline bool atlas_sum_closed(uint64_t live_px,
                             uint64_t free_rep_px,
                             uint64_t unrep_px,
                             uint64_t total_px) {
  return total_px != 0 &&
         live_px + free_rep_px + unrep_px == total_px;
}

// --- Barreiras ----------------------------------------------
// barrier_skip (43858 no dwyc) NAO e barreira de GPU: e
// chamada de coerencia fina com touch que provou disjuncao
// e nao materializou. Barreira de GPU de verdade e a
// chamada dkCmdBufBarrier emitida no command buffer
// (Full/Fragments), contada a parte.
enum class BarrierOutcome : int {
  SkipDisjoint = 0,   // touch disjunto: sem materializar
  SkipWriteOnly,      // write-only exato: subtract sem rb
  SkipReadDisjoint,   // leitura exata disjunta (rt74)
  MatPartial,         // materializou parcial (touch)
  MatFull,            // materializou full (sem touch)
  NotReal,            // StateChange/BatchFull: agrega segue
};
inline const char* barrier_outcome_name(BarrierOutcome o) {
  switch (o) {
    case BarrierOutcome::SkipDisjoint: return "skip_disjoint";
    case BarrierOutcome::SkipWriteOnly: return "skip_writeonly";
    case BarrierOutcome::SkipReadDisjoint:
      return "skip_read_disjoint";
    case BarrierOutcome::MatPartial: return "mat_partial";
    case BarrierOutcome::MatFull: return "mat_full";
    default: return "not_real";
  }
}

// --- Janela de combate valida (gate) ------------------------
// Unique e o indicador principal; presented sozinho nunca
// declara sucesso. Combate exige fase declarada/estimada
// combate + >=900 presents na fase + gravacao da mesma
// sessao declarada pelo pai/Joao.
inline bool combat_window_ok(bool phase_combat,
                             uint64_t presents_in_phase,
                             bool recording_declared,
                             uint64_t unique_in_phase) {
  return phase_combat && presents_in_phase >= 900 &&
         recording_declared && unique_in_phase > 0;
}

}  // namespace ur::gs::rt76
