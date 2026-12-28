// rt74 frente B (quit produtor, audio preservado): logica
// pura das causas atacadas em conjunto. Log base rt73
// urban__30__1_1qd2 (id=rt73-tudo-combinada): produtor
// congelou ~67,7 s (unique_fps=0 desde 67,17 s, gif=15215
// dma=245731 congelados, sem marcador quit), hang
// flagB_clear_no_producer ABA=0 AB9=127 handlerBusy=0
// sigQueue=0 reassert=0, SIGNAL id1 SIGLBLID 2->3, EE leu 3
// e escreveu 0, sig_hi=0 defer_pending=0
// defer_held_handler=111036, SIF vivo (notify_age=13 ms)
// RPC stale (rpc_age=20 s), sem3 wait1, thread4 rodando.
// Audio PEGOU (Joao confirmou; peak=32765 coherent=1,
// peak_win>0 em regime): NENHUM arquivo de audio tocado.
// Buraco provado no log: defer_flush=24328 > defer_set=
// 24321 -- conclusao DMA adiada emitida MAIS vezes do que
// adiada (flush roda na thread EE e no present sem lock,
// count plain). Duplicar handler e perder conclusao sao a
// mesma corrida. Sem escrever ABA, sem fabricar
// SIGNAL/FINISH/vsync, sem watchdog escrever flag.
#pragma once
#include <cstdint>

namespace ur::gs::rt74 {

// Causa defer duplicado/perdido (buraco rt73): count plain
// lido+zerado por dois flush concorrentes (EE IO + present)
// emitia a mesma conclusao 2x (flush>set no log); set entre
// a leitura e o zero perdia a conclusao nova; pending
// limpo depois do set deixava count encalhado com
// pending=0 e o flush nem entrava (early-return).
// Claim = exchange atomico: quem troca leva n, o outro leva
// 0. Encalhado = count>0 sem bit pending: flush tem que
// olhar count, nao so pending.
inline uint32_t defer_claim(uint32_t &count) {
  const uint32_t n = count;
  count = 0u;
  return n;
}
inline bool defer_stranded(uint32_t pending, uint32_t bit,
                           uint32_t count) {
  return count != 0u && (pending & bit) == 0u;
}
inline bool defer_any_work(uint32_t pending,
                           const uint32_t counts[3]) {
  return pending != 0u || counts[0] != 0u ||
         counts[1] != 0u || counts[2] != 0u;
}

// Causa gate check-then-act (buraco rt73): sigQueued/
// handlerBusy amostrados 1x antes dos 3 canais; handler
// comecando ou SIGNAL enfileirando entre a amostra e a
// conclusao soltava STR/D_STAT cedo -- exatamente o que o
// gate rt73 queria impedir. Recheck por canal, colado no
// claim: se a 1a amostra liberava e o recheck segura, e
// held de recheck (contado), nao flush.
inline bool gate_recheck_hold(bool first_sample_flush,
                              bool sig_queued_now,
                              bool handler_busy_now) {
  return first_sample_flush &&
         (sig_queued_now || handler_busy_now);
}

// Causa DMAC nivel perdido no unmask (buraco rt73): D_STAT
// status pendente com mascara desligada; guest liga a
// mascara (toggle write-one) e nada re-disparava o handler
// -- no hardware a causa e nivel (status & mask) e a
// interrupcao afirma na hora. Bits recem-habilitados com
// status setado = causas a enfileirar (conclusao real ja
// aconteceu; nao fabrica DMA novo). No hang 1qd2
// dstat=0x317 mask=0: nao dispararia la, e conjunto.
inline uint32_t dstat_unmask_dispatch(uint32_t old_mask,
                                      uint32_t new_mask,
                                      uint32_t status) {
  const uint32_t newly = new_mask & ~old_mask;
  return newly & status & 0x3FFu;
}

}  // namespace ur::gs::rt74
