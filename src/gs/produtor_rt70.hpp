// rt70 frente B (quit produtor): rastreio do produtor ABA,
// logica pura testavel no host. Contexto (log rt69
// urban__26__0_fl7e, quit travou igual rt68): GIF congelado
// 50 s, ABA=0 AC9=0 AB9=127, handlerBusy=0 sigQueue=0
// reassert=0, ultimo SIGNAL id=1 sig 0x2->0x3 fila vazia
// clobber=0, EE escreveu SIGLBLID ->0x0, handler 21039/21039
// equilibrado. Produtor acima do GS parou de gerar a proxima
// cadeia; correcoes STR/TADR/SIGLBLID rt69 nao destravaram.
// Falha de observacao provada nesse log: o ring rt68 (32
// eventos, um so) terminou so com submit k1 (381028 submits:
// ~7 ms de janela) -- a transicao do quit foi expulsa antes
// do primeiro hang-diag. Aqui: dois aneis (quente p/ submit,
// transicao p/ o resto), histograma de PC amostrado no
// freeze, tabela de variaveis vigiadas (mudou/parou) e ultima
// cadeia por canal DMA. So leitura/contagem: nunca escreve
// ABA, nunca fabrica SIGNAL/FINISH/vsync, watchdog nao ganha
// poder novo.
#pragma once
#include <cstddef>
#include <cstdint>

namespace ur::gs::rt70 {

// kind do evento. 1..13 compativeis com o ring rt68
// (1 submit 2 SIGNAL 3 FINISH 4 ackCSR 5 ABAset 6 ABAclear
// 7 wake 8 handlerIn 9 handlerOut 10 IMR 11 vsint 12 cdwake
// 13 gifCHCR); 14+ sao rt70.
enum Kind : uint32_t {
  kSubmit = 1,
  kSignal = 2,
  kFinish = 3,
  kAckCsr = 4,
  kAbaSet = 5,
  kAbaClear = 6,
  kWake = 7,
  kHandlerIn = 8,
  kHandlerOut = 9,
  kImr = 10,
  kVsint = 11,
  kCdWake = 12,
  kGifChcr = 13,
  kSigQueue = 14,    // SIGNAL/FINISH enfileirado (a=id|finish<<16)
  kEeSigWrite = 15,  // escrita SIGLBLID do EE (a=antes b=depois)
  kDmaStart = 16,    // CHCR.STR (a=canal b=chcr c=tadr d=madr)
  kSifNotify = 17,   // bloco SIF p/ IOP
  kRpc = 18,         // RPC IOP (a=nowait)
  kAbaSample = 19,   // transicao ABA amostrada (a=prev b=novo)
  kFreezeMark = 20,  // GIF congelado detectado (a=idade_s)
  kLabel = 21,       // LABEL/LBLID (a=id b=mask)
  kAudioCmd = 22,    // sceSdRemote (a=cmd b=core c=arg1)
};

// Transicao = tudo que nao e spam de submit/CHCR de GIF/VIF.
// DMA start so entra na transicao p/ canais SIF/IPU/SPR
// (bloco ping-pong perdido, causa PC n.5); GIF/VIF0/VIF1
// ficam no anel quente + latch por canal.
inline bool is_sif_side_channel(uint32_t channel_base) {
  return channel_base >= 0x1000B000u && channel_base < 0x1000E000u;
}
inline bool is_transition(uint32_t kind, uint32_t a) {
  if (kind == kSubmit || kind == kGifChcr) return false;
  if (kind == kDmaStart) return is_sif_side_channel(a);
  return kind != 0u;
}

struct Event {
  uint64_t seq = 0;
  uint64_t ms = 0;
  uint32_t kind = 0, a = 0, b = 0, c = 0, d = 0;
  // rt71 frente B: repeticoes agregadas neste slot (k17 SIF
  // notify do log rt70: 618596 eventos trans, trans48 so k17,
  // transicao do quit expulsa). rep=1 = evento unico;
  // ms_last = ultima repeticao agregada.
  uint32_t rep = 1;
  uint64_t ms_last = 0;
};

// rt71: kinds repetitivos que NAO sao a transicao: agregam
// no ultimo slot do mesmo kind (DMA SIF-side/audio por canal/
// comando) em vez de expulsar SIGNAL/handler/ABA do ring.
// SIGNAL/FINISH/ack/handler/IMR/ABA nunca agregam.
inline bool is_aggregated(uint32_t kind, uint32_t a) {
  if (kind == kDmaStart) return is_sif_side_channel(a);
  return kind == kSifNotify || kind == kRpc || kind == kVsint ||
         kind == kWake || kind == kCdWake || kind == kAudioCmd;
}

// Dois aneis com seq global unico: a ordem entre quente e
// transicao se reconstrói pelo seq. Evicted conta quantos
// eventos cada anel ja expulsou (janela real do log).
template <size_t HotCap = 64, size_t TransCap = 192>
struct DualRing {
  Event hot[HotCap]{};
  Event trans[TransCap]{};
  uint64_t seq = 0;         // proximo seq global
  uint64_t hot_total = 0, trans_total = 0;
  uint64_t aggregated_total = 0;  // rt71 repeticoes fundidas
  // rt71 snapshot freeze: copia do ring de transicao no
  // inicio do episodio de freeze; o diag imprime o snapshot
  // (nao o ring vivo) p/ a transicao nao ser expulsa entre
  // a deteccao (>=2 s) e o hang-diag (>=5 s, a cada 5 s).
  Event frozen[TransCap]{};
  size_t frozen_n = 0;
  uint64_t frozen_ms = 0, frozen_seq = 0, frozen_trans_total = 0;
  bool frozen_valid = false;

  // rt72 frente B: chave de agregacao. rt71 so fundia se o
  // ULTIMO slot fosse do mesmo kind/chave; intercalando
  // k16 fromSPR(0x1000D000)/k16 toSPR(0x1000D400)/k17 SIF
  // (log rt70 chains n=229757/74664 + notify 36442) nenhum
  // evento fundia e o ring de 192 expulsava a transicao do
  // quit em <192 eventos. Agora busca o slot agregado da
  // mesma chave em todo o ring vivo e funde nele (seq/ms do
  // primeiro, a..d/ms_last do ultimo): slots agregados sao
  // limitados as chaves distintas, core nunca agrega.
  static bool same_agg_key(const Event &e, uint32_t kind,
                           uint32_t a) {
    if (e.kind != kind) return false;
    if (kind == kDmaStart || kind == kAudioCmd) return e.a == a;
    return true;
  }
  void push(uint64_t ms, uint32_t kind, uint32_t a, uint32_t b,
            uint32_t c, uint32_t d) {
    if (is_transition(kind, a)) {
      if (is_aggregated(kind, a) && trans_total != 0u) {
        const uint64_t avail =
            trans_total < TransCap ? trans_total : TransCap;
        for (uint64_t i = 0; i < avail; ++i) {
          Event &e = trans[(trans_total - 1u - i) % TransCap];
          if (!same_agg_key(e, kind, a)) continue;
          ++e.rep;
          e.ms_last = ms;
          e.a = a; e.b = b; e.c = c; e.d = d;
          ++aggregated_total;
          ++seq;  // gap no seq = repeticoes agregadas
          return;
        }
      }
      Event e{seq++, ms, kind, a, b, c, d};
      e.ms_last = ms;
      trans[trans_total % TransCap] = e;
      ++trans_total;
    } else {
      Event e{seq++, ms, kind, a, b, c, d};
      e.ms_last = ms;
      hot[hot_total % HotCap] = e;
      ++hot_total;
    }
  }
  // Congela o ring de transicao (inicio do episodio).
  void freeze_snapshot(uint64_t ms) {
    frozen_n = snapshot_trans(frozen, TransCap);
    frozen_ms = ms;
    frozen_seq = seq;
    frozen_trans_total = trans_total;
    frozen_valid = true;
  }
  void clear_freeze() { frozen_valid = false; frozen_n = 0; }
  size_t snapshot_frozen(Event *out, size_t n) const {
    const size_t take = frozen_n < n ? frozen_n : n;
    // Ultimos `take` do snapshot, ordem de chegada.
    for (size_t i = 0; i < take; ++i)
      out[i] = frozen[frozen_n - take + i];
    return take;
  }
  uint64_t hot_evicted() const {
    return hot_total > HotCap ? hot_total - HotCap : 0u;
  }
  uint64_t trans_evicted() const {
    return trans_total > TransCap ? trans_total - TransCap : 0u;
  }
  // Copia os ultimos n da transicao, ordem de chegada.
  size_t snapshot_trans(Event *out, size_t n) const {
    const uint64_t avail =
        trans_total < TransCap ? trans_total : TransCap;
    const uint64_t take = avail < n ? avail : n;
    for (uint64_t i = 0; i < take; ++i)
      out[i] = trans[(trans_total - take + i) % TransCap];
    return static_cast<size_t>(take);
  }
  static bool is_core(uint32_t kind) {
    return kind == kSignal || kind == kFinish ||
           kind == kSigQueue || kind == kEeSigWrite ||
           kind == kHandlerIn || kind == kHandlerOut ||
           kind == kAbaSet || kind == kAbaClear ||
           kind == kFreezeMark;
  }
  // rt72: diag trans48 nao pode perder o core do quit atras
  // de spam nao-agregado (ack/IMR/label) anterior ao freeze:
  // ultimos n, garantindo os ultimos 16 core do snapshot
  // (frozen se valido, senao vivo), ordem de seq, sem dup.
  size_t snapshot_diag(Event *out, size_t n) const {
    Event all[TransCap];
    const size_t total = frozen_valid
        ? snapshot_frozen(all, TransCap)
        : snapshot_trans(all, TransCap);
    if (total <= n) {
      for (size_t i = 0; i < total; ++i) out[i] = all[i];
      return total;
    }
    bool keep[TransCap]{};
    for (size_t i = total - n; i < total; ++i) keep[i] = true;
    size_t core_kept = 0;
    for (size_t i = total; i-- > 0 && core_kept < 16u;) {
      if (!is_core(all[i].kind)) continue;
      ++core_kept;
      if (keep[i]) continue;
      // Troca pelo nao-core mantido mais antigo.
      for (size_t j = 0; j < total; ++j)
        if (keep[j] && !is_core(all[j].kind)) {
          keep[j] = false; keep[i] = true; break;
        }
    }
    size_t used = 0;
    for (size_t i = 0; i < total && used < n; ++i)
      if (keep[i]) out[used++] = all[i];
    return used;
  }
  size_t snapshot_hot(Event *out, size_t n) const {
    const uint64_t avail = hot_total < HotCap ? hot_total : HotCap;
    const uint64_t take = avail < n ? avail : n;
    for (uint64_t i = 0; i < take; ++i)
      out[i] = hot[(hot_total - take + i) % HotCap];
    return static_cast<size_t>(take);
  }
};

// Histograma de PC amostrado durante o freeze (present loop,
// nao caminho quente do EE): nomeia onde as threads passam o
// tempo esperando, com ra dominante por pc.
template <size_t Cap = 128>
struct PcHistogram {
  struct Slot {
    uint32_t pc = 0, ra = 0;
    int32_t thread = -1;
    uint32_t count = 0;
  };
  Slot slots[Cap]{};
  uint64_t total = 0, overflow = 0;  // overflow: pc novo sem vaga

  void reset() {
    for (auto &s : slots) s = Slot{};
    total = overflow = 0;
  }
  void sample(int32_t thread, uint32_t pc, uint32_t ra) {
    if (pc == 0u) return;
    ++total;
    for (auto &s : slots) {
      if (s.count != 0u && s.pc == pc && s.thread == thread) {
        ++s.count;
        s.ra = ra;
        return;
      }
    }
    for (auto &s : slots) {
      if (s.count == 0u) {
        s = Slot{pc, ra, thread, 1u};
        return;
      }
    }
    ++overflow;
  }
  // Top n por count (selecao simples, n pequeno).
  size_t top(Slot *out, size_t n) const {
    size_t used = 0;
    bool taken[Cap]{};
    while (used < n) {
      size_t best = Cap;
      for (size_t i = 0; i < Cap; ++i) {
        if (taken[i] || slots[i].count == 0u) continue;
        if (best == Cap || slots[i].count > slots[best].count)
          best = i;
      }
      if (best == Cap) break;
      taken[best] = true;
      out[used++] = slots[best];
    }
    return used;
  }
};

// Variaveis guest vigiadas por amostragem no freeze: valor
// atual, quantas vezes mudou e quando mudou pela ultima vez.
// Variavel da espera = amostrada muitas vezes, mudanca zero
// (ou ultima mudanca no inicio do freeze).
template <size_t Cap = 32>
struct WatchTable {
  struct Entry {
    uint32_t addr = 0, value = 0;
    uint64_t samples = 0, changes = 0;
    uint64_t first_ms = 0, last_change_ms = 0;
    bool seen = false;
  };
  Entry entries[Cap]{};
  uint64_t overflow = 0;

  void reset() {
    for (auto &e : entries) e = Entry{};
    overflow = 0;
  }
  // Retorna true se o valor mudou nesta amostra.
  bool observe(uint32_t addr, uint32_t value, uint64_t ms) {
    for (auto &e : entries) {
      if (e.seen && e.addr == addr) {
        ++e.samples;
        if (e.value != value) {
          e.value = value;
          ++e.changes;
          e.last_change_ms = ms;
          return true;
        }
        return false;
      }
    }
    for (auto &e : entries) {
      if (!e.seen) {
        e = Entry{addr, value, 1u, 0u, ms, ms, true};
        return false;
      }
    }
    ++overflow;
    return false;
  }
};

// Ultima cadeia submetida por canal DMA (latch, nao ring):
// quem submeteu por ultimo, com que tag, ha quanto tempo.
struct ChainLatch {
  uint32_t channel = 0, chcr = 0, madr = 0, tadr = 0, qwc = 0;
  uint32_t tag_lo = 0, tag_hi = 0;
  uint64_t ms = 0, starts = 0;
};
inline int channel_slot(uint32_t channel_base) {
  if (channel_base < 0x10008000u || channel_base >= 0x1000E000u)
    return -1;
  const uint32_t off = channel_base - 0x10008000u;
  if (off % 0x1000u != 0u && off % 0x400u != 0u) return -1;
  // VIF0 VIF1 GIF toIPU fromIPU SIF0 SIF1 SIF2 fromSPR toSPR
  static const uint32_t kBases[10] = {
      0x10008000u, 0x10009000u, 0x1000A000u, 0x1000B000u,
      0x1000B400u, 0x1000C000u, 0x1000C400u, 0x1000C800u,
      0x1000D000u, 0x1000D400u};
  for (int i = 0; i < 10; ++i)
    if (kBases[i] == channel_base) return i;
  return -1;
}
struct ChainTable {
  ChainLatch slots[10]{};
  void latch(uint32_t channel, uint32_t chcr, uint32_t madr,
             uint32_t tadr, uint32_t qwc, uint32_t tag_lo,
             uint32_t tag_hi, uint64_t ms) {
    const int i = channel_slot(channel);
    if (i < 0) return;
    ChainLatch &s = slots[i];
    const uint64_t starts = s.starts + 1u;
    s = ChainLatch{channel, chcr, madr, tadr, qwc,
                   tag_lo, tag_hi, ms, starts};
  }
};

// Nome da espera candidata a partir do estado (sem inventar
// causa: cada nome descreve o que esta parado, nao o porque).
enum class Wait : uint32_t {
  kNotFrozen = 0,
  kProducerStopped,       // ABA=0, nada pendente: produtor parou
  kSignalQueued,          // fila SIGNAL/FINISH com GIF parado
  kHandlerBusy,           // handler nao saiu
  kCsrPendingUnmasked,    // CSR pendente desmascarado sem handler
  kAbaSetNoSubmit,        // ABA=1 mas ninguem submete
  kSifStaleProducer,      // produtor parado + SIF/RPC velhos
  kIopStarvedProducer,    // EE parou de alimentar ciclos IOP
                          // (audio mudo; save/RPC flush revive)
  // rt71 log mesma sessao quit2: SIF notify vivo (k17 a
  // ~345/s, sif_age<30ms), CD/IOP vivos, RPC congelado
  // (sid0x80000903 fn1 mode0, rpc_age cresce), ABA=0,
  // handler equilibrado, sigQueue=0: produtor guest parou
  // acima do GS com SIF vivo -- nao e SIF/IOP morto.
  kProducerStoppedSifAliveRpcStale,
};
inline Wait classify_wait(bool gif_frozen, uint32_t aba,
                          uint64_t sig_queue, bool handler_busy,
                          uint32_t csr_pending_unmasked,
                          uint64_t sif_age_ms,
                          uint64_t iop_run_age_ms = 0,
                          uint64_t rpc_age_ms = 0) {
  if (!gif_frozen) return Wait::kNotFrozen;
  if (handler_busy) return Wait::kHandlerBusy;
  if (sig_queue != 0u) return Wait::kSignalQueued;
  if (csr_pending_unmasked != 0u) return Wait::kCsrPendingUnmasked;
  if (aba != 0u) return Wait::kAbaSetNoSubmit;
  if (iop_run_age_ms >= 5000u) return Wait::kIopStarvedProducer;
  if (sif_age_ms >= 5000u) return Wait::kSifStaleProducer;
  if (sif_age_ms < 1000u && rpc_age_ms >= 5000u)
    return Wait::kProducerStoppedSifAliveRpcStale;
  return Wait::kProducerStopped;
}
inline const char *wait_name(Wait w) {
  switch (w) {
    case Wait::kNotFrozen: return "not_frozen";
    case Wait::kProducerStopped:
      return "flagB_clear_no_producer_gif_frozen";
    case Wait::kSignalQueued: return "signal_queued_gif_frozen";
    case Wait::kHandlerBusy: return "handler_busy_gif_frozen";
    case Wait::kCsrPendingUnmasked:
      return "csr_pending_unmasked_gif_frozen";
    case Wait::kAbaSetNoSubmit: return "aba_set_no_submit_gif_frozen";
    case Wait::kSifStaleProducer:
      return "flagB_clear_sif_stale_gif_frozen";
    case Wait::kIopStarvedProducer:
      return "flagB_clear_iop_starved_gif_frozen";
    case Wait::kProducerStoppedSifAliveRpcStale:
      return "flagB_clear_producer_stopped_sif_alive_rpc_stale_gif_frozen";
  }
  return "unknown";
}

}  // namespace ur::gs::rt70
