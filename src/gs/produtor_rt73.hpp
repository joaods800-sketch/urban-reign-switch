// rt73 frente B (quit produtor + audio): logica pura das
// causas atacadas em conjunto (ordem Joao: resolver todos,
// nao precisa saber qual). Log base rt72 urban__29__0_6qiw:
// 14,9 s, travou na transicao, quit NAO exercitado, flagB
// equilibrado 511/511, log corta meio scanout sem shutdown;
// audio ready=1 coherent=1, silencio ate ~11 s, peak so no
// fim 882/1085 (maioria silencio = abertura ate prova em
// contrario; audivel NAO provado). Historico quit
// intermitente rt59-rt70: ABA=0 AC9=0 AB9=127 sigQueue=0
// reassert=0 (nada pendente desmascarado), produtor acima
// do GS parado, SIF vivo RPC stale. Sem escrever ABA, sem
// fabricar SIGNAL/FINISH/vsync, sem watchdog escrever flag.
#pragma once
#include <cstdint>

namespace ur::gs::rt73 {

// Causa SIGNAL sobrescrito (buraco rt72): escrita EE de 32
// bits na metade ALTA de SIGLBLID (LBLID, off=4) fazia
// *reg = (written_hi<<32)|lo_lido_sem_lock -- SIGNAL que
// aplicasse entre a leitura do lo e a escrita sumia. Idem
// caminho IO. Aqui: merge sob o mesmo mutex da aplicacao,
// preservando a outra metade ATUAL e os bits que mudaram
// depois da ultima leitura do EE (mesma regra rt69).
inline uint64_t siglblid_half_write(uint64_t last_read,
                                    uint64_t before,
                                    uint32_t off,
                                    uint32_t value) {
  uint64_t written;
  if (off == 0u)
    written = (before & 0xFFFFFFFF00000000ull) | value;
  else
    written = (before & 0xFFFFFFFFull) |
              (static_cast<uint64_t>(value) << 32u);
  const uint64_t changed = before ^ last_read;
  return (written & ~changed) | (before & changed);
}

// Causa STR/TADR cedo (buraco rt72): conclusao DMA adiada
// (rt69) soltava so com worker ocioso; com SIGNAL ainda na
// fila ou handler rodando, D_STAT+STR=0 liberavam o canal
// e outro produtor intercalava cadeia sobrescrevendo TADR
// antes do handler consumir o SIGNAL. VIF0 nem adiava.
// Gate: worker ocioso E fila vazia E handler livre. CSR
// pendente NAO segura (handler pode esperar D_STAT p/ ack;
// segurar no CSR seria deadlock novo).
enum class DeferHold : uint32_t {
  kFlush = 0,
  kWorkerBusy = 1,
  kSignalQueued = 2,
  kHandlerBusy = 3,
};
inline DeferHold defer_hold(bool worker_busy, bool sig_queued,
                            bool handler_busy) {
  if (worker_busy) return DeferHold::kWorkerBusy;
  if (sig_queued) return DeferHold::kSignalQueued;
  if (handler_busy) return DeferHold::kHandlerBusy;
  return DeferHold::kFlush;
}

// Causa SIF/ADX perdido + IOP secao critica (buraco rt72):
// ciclos EE pendentes abaixo do limiar de batch (8192)
// ficavam encalhados no runEeCyclesAsync ate a proxima
// interacao RPC/SIF; EE girando esperando flag/completacao
// ADX sem interagir = IOP nunca roda o residuo, completacao
// nunca sai. Residuo velho (>=2 ms) com worker ocioso posta
// mesmo abaixo do limiar. EE totalmente bloqueado (sem
// chamar advance) segue fora: teto honesto no doc.
inline bool iop_residue_post(uint64_t pending, uint64_t threshold,
                             uint64_t age_ms, bool worker_busy) {
  if (pending == 0u || worker_busy) return false;
  if (pending >= threshold) return true;
  return age_ms >= 2u;
}

// Causa audio: parcial preso no pool quando o stream para
// (quit/transicao): ate 4095 frames (~85 ms) nunca chegam
// ao audout e o fim do som some; flush rt72 so no
// resetAudio e com data_size nao-multiplo de 0x1000.
// Stale = sem submit ha >=150 ms com parcial esperando.
inline bool audio_flush_stale(uint64_t partial_frames,
                              uint64_t since_submit_ms) {
  return partial_frames != 0u && since_submit_ms >= 150u;
}

}  // namespace ur::gs::rt73
