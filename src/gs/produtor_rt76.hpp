// rt76 frente B (quit/produtor/audio preservado). Base
// rt75 33f8e3a; Joao recusou rt75 sem o melhor dos
// projetos abertos (RELATORIO 28/12). Adocoes desta frente:
// - CTTR-NX (MIT, copiar/adaptar com aviso): contador de
//   comandos SIF/RPC sem handler por cid/sid. Aqui e
//   reimplementacao propria da ideia de instrumentacao
//   (tabela limitada + overflow contado), sem codigo
//   copiado; o aviso MIT fica neste cabecalho.
// - RECVX (MIT): wait orfao REPORTADO em vez de deadlock
//   silencioso -- todo wait com produtor esperado nomeado
//   e ultimo produtor conhecido; orfao e nomeado, nunca
//   liberado com sinal fabricado.
// - un5-nx/vcs_nx (GPL-3.0, SO ideia, reimplementacao
//   limpa, nenhum codigo/shader copiado): IOP desacoplado
//   do spin do EE (residuo velho posta mesmo com worker
//   ocupado; spin do join cede CPU p/ o worker), ordem de
//   shutdown fechar GS antes de sair (breadcrumb por
//   etapa), breadcrumb de transicao p/ o crash pos-Capcom
//   (log corta meio linha na rt74, causa NAO provada).
// Regras duras: nunca escrever ABA, nunca fabricar
// SIGNAL/FINISH/vsync, watchdog nao libera por timeout
// inventando sinal. Audio intocado (nenhum caminho de
// audio muda; so gate de regime no log).
#pragma once
#include <cstddef>
#include <cstdint>

namespace ur::gs::rt76 {

// ---- CTTR (MIT): SIF/RPC sem handler por cid/sid ----
// Tabela limitada: sid repetido soma no slot; sid novo
// alem da capacidade conta overflow_distinct (nunca
// cresce sem limite no caminho quente) e total sempre
// soma -- comando sem handler nunca some do contador.
template <size_t Cap = 16>
struct NoHandlerTable {
  struct Entry {
    uint32_t sid = 0;
    uint32_t last_fn = 0;
    uint32_t last_mode = 0;
    uint64_t count = 0;
    uint64_t last_ms = 0;
    bool used = false;
  };
  Entry entries[Cap]{};
  uint64_t total = 0;
  uint64_t overflow_distinct = 0;
  uint32_t last_sid = 0;
  uint32_t last_fn = 0;
  uint32_t last_mode = 0;
  uint64_t last_ms = 0;

  // true se ocupou slot novo.
  bool record(uint32_t sid, uint32_t fn, uint32_t mode,
              uint64_t now_ms) {
    ++total;
    last_sid = sid;
    last_fn = fn;
    last_mode = mode;
    last_ms = now_ms;
    for (auto &e : entries) {
      if (e.used && e.sid == sid) {
        ++e.count;
        e.last_fn = fn;
        e.last_mode = mode;
        e.last_ms = now_ms;
        return false;
      }
    }
    for (auto &e : entries) {
      if (!e.used) {
        e.used = true;
        e.sid = sid;
        e.last_fn = fn;
        e.last_mode = mode;
        e.count = 1;
        e.last_ms = now_ms;
        return true;
      }
    }
    ++overflow_distinct;
    return false;
  }
  size_t distinct() const {
    size_t n = 0;
    for (const auto &e : entries)
      if (e.used) ++n;
    return n;
  }
  const Entry *top() const {
    const Entry *best = nullptr;
    for (const auto &e : entries)
      if (e.used && (!best || e.count > best->count))
        best = &e;
    return best;
  }
};

// ---- RECVX (MIT): wait orfao reportado ----
// Produtor esperado de cada espera; orfao = GIF congelado
// e nenhum produtor vivo identificavel (idades velhas,
// fila vazia, sem defer pendente). Orfao NAO libera nada:
// so nomeia no hang-diag (checklist de produtor por wait,
// nao licenca p/ fabricar ABA/SIGNAL).
enum class Producer : uint32_t {
  None = 0,
  GsHandlerFlagB,   // handler GS 0x10bc38 seta ABA se gs6A
  GuestSubmit,      // 0x10c680/0x121b90 submit seta ABA
  SifRpcIop,        // completacao SIF/RPC do IOP
  IopWorker,        // batch IOP em voo / fila deferida
  DmacDefer,        // conclusao DMAC deferida pendente
  CdStream,         // stream CD/ADX avancando
};
inline const char *producer_name(Producer p) {
  switch (p) {
    case Producer::GsHandlerFlagB: return "gs_handler_10bc38_flagB";
    case Producer::GuestSubmit: return "guest_submit_10c680";
    case Producer::SifRpcIop: return "sif_rpc_iop_completion";
    case Producer::IopWorker: return "iop_worker_batch";
    case Producer::DmacDefer: return "dmac_defer_flush";
    case Producer::CdStream: return "cd_adx_stream";
    case Producer::None: return "none_named";
  }
  return "none_named";
}

struct WaitInputs {
  uint32_t flag_b = 0;
  int64_t gif_age_s = 0;
  uint64_t sif_age_ms = 999999;
  uint64_t rpc_age_ms = 999999;
  uint64_t iop_run_age_ms = 999999;
  uint64_t iop_queue_depth = 0;
  uint64_t defer_pending = 0;
  uint64_t nohandler_total = 0;
  int64_t aba_age_s = 0;
};
struct WaitVerdict {
  Producer expected = Producer::None;
  Producer last_alive = Producer::None;
  bool orphan = false;
};
// Janela de "produtor vivo": atividade nos ultimos 5 s
// (mesma escala do hang-diag) ou trabalho pendente real.
inline constexpr uint64_t kProducerAliveMs = 5000;
inline WaitVerdict classify_wait(const WaitInputs &in) {
  WaitVerdict v;
  // Esperado: flagB limpo espera o handler GS/submit
  // guest (quem seta ABA); flagB setado com GIF parado
  // espera completacao SIF/RPC/IOP acima do GS.
  v.expected = in.flag_b == 0 ? Producer::GsHandlerFlagB
                              : Producer::SifRpcIop;
  if (in.defer_pending > 0)
    v.last_alive = Producer::DmacDefer;
  else if (in.iop_queue_depth > 0)
    v.last_alive = Producer::IopWorker;
  else if (in.sif_age_ms <= kProducerAliveMs ||
           in.rpc_age_ms <= kProducerAliveMs)
    v.last_alive = Producer::SifRpcIop;
  else if (in.iop_run_age_ms <= kProducerAliveMs)
    v.last_alive = Producer::IopWorker;
  // Orfao: congelado >=5 s, nenhum produtor vivo e a
  // transicao ABA tambem velha. nohandler>0 nao salva o
  // wait (comando sem handler e causa nomeada a parte),
  // mas entra no token p/ cruzar com rt76sif.
  v.orphan = in.gif_age_s >= 5 &&
             v.last_alive == Producer::None &&
             in.aba_age_s >= 5;
  return v;
}

// ---- un5/vcs (GPL so ideia): IOP x spin do EE ----
// Residuo de ciclos EE abaixo do batch: rt73 postava so
// com worker ocioso (idade>=2 ms). EE girando esperando
// flag sem interagir + worker ocupado = residuo encalha
// e a completacao nunca e drenada. Residuo velho
// (>=50 ms) posta mesmo ocupado: o join entrega as
// completacoes reais ja produzidas (drain), sem avancar
// relogio inventando evento e sem fabricar sinal.
inline constexpr uint64_t kResidueBusyPostMs = 50;
enum class ResidueAction : uint32_t {
  Hold = 0,        // acumula mais ciclos
  PostIdle = 1,    // rt73: idade>=2 ms e worker ocioso
  PostBusyOld = 2, // rt76: idade>=50 ms mesmo ocupado
  PostBatch = 3,   // batch cheio (caminho normal)
};
inline ResidueAction residue_action(uint64_t pending_cycles,
                                    uint64_t batch_cycles,
                                    uint64_t pending_age_ms,
                                    bool worker_busy) {
  if (pending_cycles == 0) return ResidueAction::Hold;
  if (pending_cycles >= batch_cycles)
    return ResidueAction::PostBatch;
  if (pending_age_ms >= kResidueBusyPostMs)
    return ResidueAction::PostBusyOld;
  if (pending_age_ms >= 2 && !worker_busy)
    return ResidueAction::PostIdle;
  return ResidueAction::Hold;
}
// Spin do join (EE esperando batch IOP): ceder CPU p/ o
// worker em vez de girar puro -- em core compartilhado o
// spin do EE rouba o produtor que ele espera. Nunca
// libera o wait: so throttle/yield.
inline constexpr uint32_t kJoinYieldEverySpins = 1024;
inline bool join_spin_should_yield(uint32_t spins) {
  return spins != 0 &&
         (spins % kJoinYieldEverySpins) == 0;
}

// ---- un5 (GPL so ideia): ordem de shutdown ----
// Fechar GS antes de sair: IOP drenado/joinado primeiro
// (completacoes reais entregues), GS fechado antes do
// present/device morrer. Sequencia valida e prefixo
// dessa ordem; etapa fora de ordem = nomeada no log.
enum class ShutdownStep : uint32_t {
  RequestStop = 0,
  IopJoin = 1,
  GsClose = 2,
  PresentClose = 3,
  Done = 4,
};
inline const char *shutdown_step_name(ShutdownStep s) {
  switch (s) {
    case ShutdownStep::RequestStop: return "request_stop";
    case ShutdownStep::IopJoin: return "iop_join";
    case ShutdownStep::GsClose: return "gs_close";
    case ShutdownStep::PresentClose: return "present_close";
    case ShutdownStep::Done: return "done";
  }
  return "unknown";
}
inline bool shutdown_step_ok(ShutdownStep prev,
                             ShutdownStep next) {
  return static_cast<uint32_t>(next) ==
         static_cast<uint32_t>(prev) + 1u;
}

// ---- Crash breadcrumb (pos-Capcom rt74) ----
// Ultimo ponto antes do corte: anel pequeno de eventos de
// transicao (ABA set/clear amostrado, freeze/resume do
// GIF, watchdog) emitido no log na hora do evento critico
// e resumido no hang-diag. So leitura/observacao.
enum class Crumb : uint32_t {
  None = 0,
  AbaSet = 1,
  AbaClear = 2,
  GifFreeze = 3,
  GifResume = 4,
  WatchdogWake = 5,
  Rpc = 6,
  SifNotify = 7,
};
inline const char *crumb_name(Crumb c) {
  switch (c) {
    case Crumb::AbaSet: return "aba_set";
    case Crumb::AbaClear: return "aba_clear";
    case Crumb::GifFreeze: return "gif_freeze";
    case Crumb::GifResume: return "gif_resume";
    case Crumb::WatchdogWake: return "watchdog_wake";
    case Crumb::Rpc: return "rpc";
    case Crumb::SifNotify: return "sif_notify";
    case Crumb::None: return "none";
  }
  return "none";
}
// Evento critico = merece linha de log imediata (flush):
// transicao de fase (freeze/resume) e ABA mexendo com o
// GIF congelado. RPC/SIF comuns so entram no anel.
inline bool crumb_is_critical(Crumb c, bool gif_frozen) {
  if (c == Crumb::GifFreeze || c == Crumb::GifResume)
    return true;
  if (gif_frozen &&
      (c == Crumb::AbaSet || c == Crumb::AbaClear ||
       c == Crumb::WatchdogWake))
    return true;
  return false;
}
template <size_t Cap = 16>
struct CrumbRing {
  struct Slot {
    Crumb kind = Crumb::None;
    uint64_t ms = 0;
    uint32_t a = 0; // pc/sid/idade conforme o evento
    uint32_t b = 0; // thread/flagB
  };
  Slot slots[Cap]{};
  uint64_t total = 0;
  void push(Crumb kind, uint64_t ms, uint32_t a, uint32_t b) {
    slots[total % Cap] = Slot{kind, ms, a, b};
    ++total;
  }
  const Slot *last() const {
    if (total == 0) return nullptr;
    return &slots[(total - 1) % Cap];
  }
  // i=0 e o mais recente.
  const Slot *at(size_t i) const {
    if (i >= Cap || i >= total) return nullptr;
    return &slots[(total - 1 - i) % Cap];
  }
};

}  // namespace ur::gs::rt76
