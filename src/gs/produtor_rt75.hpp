// rt75 frente B (quit produtor, audio preservado). Base
// rt74 9c36869, log Joao urban__31__0_4csu: abertura pos-
// Capcom, Start 10,3 s, stream do filme (IPU FDEC, SIFDMA
// ADX ids 564..605) e o log TERMINA abrupto aos 13,41 s
// sem hang-diag -- crash, quit nao exercitado. Audio na
// abertura so peak_win=16 (ruido), nao prova regime; o
// audio que pegou (rt73/rt74, peak 32765) fica intocado:
// nenhum arquivo de audio, submit/reset/pool preservados.
// Buracos provados no codigo rt74 atacados em conjunto:
// 1) m_ioRegisters (map) sem lock: defer emit rt74 so
//    serializava emit x emit; completeDmacChannel de
//    IPU/VIF/SIF/scratchpad, escrita D_STAT do EE e flush
//    no present mexiam no mesmo map de threads distintas
//    (operator[] concorrente = UB/crash no filme).
// 2) Flush defer zerava TADR e limpava STR incondicional:
//    com o gate segurando (handler/SIGNAL/worker) e o STR
//    guard em give-up (100 ms bloqueado/5 s), o guest
//    comeca DMA novo no canal e o flush velho apagava
//    TADR/STR do DMA novo (produtor acima do GS perde a
//    cadeia; foto historica flagB ABA=0 sem produtor).
// 3) Drain IOP reentrante/sem limite: callback inner
//    (SIF/RPC) chamando flush/join reentrava no drain
//    (recursao) e posting continuo travava o EE no loop;
//    excecao atravessando join() noexcept = terminate.
// 4) Unmask DMAC rt74 re-enfileirava causa ja pendente na
//    fila de concluidas: handler rodava 2x p/ a mesma
//    conclusao real, a 2a lendo STR/TADR do DMA seguinte.
// 5) Gate rt74 aprovava o log do crash 4csu (audio
//    peak_win=16 + sem hang = OK). Gate rt75 rejeita.
// Sem escrever ABA, sem fabricar SIGNAL/FINISH/vsync.
#pragma once
#include <cstdint>

namespace ur::gs::rt75 {

// Causa 2: geracao de CHCR por canal. Defer set latches a
// geracao; qualquer escrita CHCR do guest depois disso =
// canal reutilizado, flush velho preserva STR/TADR do DMA
// novo (D_STAT + causa do DMA velho seguem emitidos: sao
// conclusao real ja acontecida, nao fabricada).
inline bool defer_preserve_channel(uint32_t gen_at_set,
                                   uint32_t gen_now) {
  return gen_now != gen_at_set;
}

// Causa 4: unmask so despacha causa que nao esteja ja na
// fila de concluidas aguardando consumo (duplicar handler
// e a mesma classe do defer_flush>set da rt73).
inline bool dstat_unmask_should_queue(bool already_pending) {
  return !already_pending;
}

// Causa 3: drain IOP. Reentrante (depth>0) nao entra: a
// volta externa recolhe o que o callback postou. Voltas
// por drain limitadas: posting continuo nao prende o EE;
// o resto fica na fila p/ o proximo join (nada se perde,
// completude adiada, nunca descartada).
inline constexpr uint32_t kIopDrainMaxRounds = 64u;
inline bool iop_drain_enter(uint32_t depth) {
  return depth == 0u;
}
inline bool iop_drain_round_ok(uint32_t rounds_done) {
  return rounds_done < kIopDrainMaxRounds;
}

// Causa 1/2 no flush: recheck do worker colado no claim
// (rt74 recheckava so SIGNAL/handler; worker comecando
// lote novo entre a amostra e o claim soltava cedo).
inline bool gate_worker_recheck_hold(bool worker_busy_now) {
  return worker_busy_now;
}

}  // namespace ur::gs::rt75
