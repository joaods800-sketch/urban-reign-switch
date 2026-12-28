// rt69 frente B (quit produtor + missao2): logica pura das
// decisoes do produtor ABA, testavel no host sem GPU/Switch.
// Ideia (nao codigo) do estudo PC 2026-12-27: handler ABA so
// liga com SIGLBLID=3 (SIGNAL id2 PATH2 + id1 PATH3); causas
// reais foram STR/TADR liberados cedo, SIGNAL sobrescrito no
// RMW de SIGLBLID, download VIF1 DIR=0 envenenando a cadeia e
// bloco SIF/ADX perdido. Aqui so a aritmetica dessas decisoes;
// quem aplica e ps2_memory.cpp. Nunca escreve ABA nem fabrica
// SIGNAL/FINISH.
#pragma once
#include <cstdint>

namespace ur::gs::rt69 {

// SIGNAL (GS_REG_SIGNAL): SIGID (metade baixa de SIGLBLID)
// recebe (id & mask) nos bits de mask; LBLID (alta) intocado.
inline uint64_t siglblid_apply(uint64_t before, uint32_t id,
                               uint32_t mask) {
  const uint32_t lo = static_cast<uint32_t>(before);
  const uint32_t next = (lo & ~mask) | (id & mask);
  return (before & 0xFFFFFFFF00000000ull) | next;
}

// RMW do handler guest: ele le SIGLBLID, mexe e escreve de
// volta. Se um SIGNAL aplicou bits DEPOIS da leitura do EE e a
// escrita devolve valor diferente nesses bits, o id aplicado
// foi sobrescrito sem o handler ver (causa PC n.2). Retorna a
// mascara dos bits perdidos (0 = escrita limpa). RMW legitimo
// (before == last_ee_read) nunca acusa.
inline uint32_t siglblid_ee_clobber(uint32_t last_ee_read,
                                    uint32_t before,
                                    uint32_t written) {
  const uint32_t changed_since_read = before ^ last_ee_read;
  const uint32_t overwritten = written ^ before;
  return changed_since_read & overwritten;
}

// Leitura de CHCR (STR=bit8) pelo EE.
// kind: 0 ocioso (STR real 0), 1 ocupado forcado (worker com
// trabalho: EE ve STR=1, hardware), 2 give-up (worker ocupado
// mas o EE ja esperou demais: ve 0 CONTADO, sem apagar o STR
// guardado -- a rt68 apagava na leitura e devolvia 0 como se
// fosse o real, liberando outro produtor p/ intercalar cadeia
// e sobrescrever TADR, causa PC n.1), 3 legado destrutivo
// (canais sem estado async proprio: comportamento rt68).
struct ChcrRead {
  uint32_t value;
  bool clear_stored_str;
  uint32_t kind;
};
inline bool chcr_channel_has_async_state(uint32_t channel_base) {
  return channel_base == 0x10008000u ||  // VIF0
         channel_base == 0x10009000u ||  // VIF1
         channel_base == 0x1000A000u;    // GIF
}
inline ChcrRead chcr_read(uint32_t channel_base, uint32_t stored,
                          bool worker_busy, bool gave_up) {
  constexpr uint32_t kStr = 0x100u;
  if (!chcr_channel_has_async_state(channel_base))
    return {stored & ~kStr, true, 3u};
  if (worker_busy && !gave_up)
    return {stored | kStr, false, 1u};
  if (worker_busy && gave_up)
    return {stored & ~kStr, false, 2u};
  // Ocioso: conclusao observada, STR guardado pode cair.
  return {stored & ~kStr, (stored & kStr) != 0u, 0u};
}

// VIF1 CHCR.DIR=0 = download GS->FIFO->memoria (TRXDIR=1).
// action: 0 upload (DIR=1), 1 download normal (MOD=0, caminho
// rt68), 2 download em chain/outro MOD: a rt68 caia no walk
// generico de chain e alimentava o VIF1 com o buffer destino
// como se fossem VIFcodes (envenena as cadeias seguintes,
// causa PC n.3). rt69 nao alimenta: conta e completa o canal
// sem produzir dado inventado.
inline uint32_t vif1_dir0_action(uint32_t chcr) {
  if ((chcr & 0x1u) != 0u) return 0u;             // DIR=1 upload
  if (((chcr >> 2u) & 0x3u) == 0u) return 1u;     // MOD=0 normal
  return 2u;                                      // chain/reservado
}

// Correcao do clobber: escrita do EE preserva os bits que
// mudaram depois da ultima leitura dele (SIGNAL/LABEL que no
// hardware ainda estariam stallados atras do ack). Bits que
// o EE viu e mexeu valem como escritos. Sem leitura previa
// registrada (last_read == before) e escrita pura.
inline uint64_t siglblid_ee_merge(uint64_t last_read,
                                  uint64_t before,
                                  uint64_t written) {
  const uint64_t changed = before ^ last_read;
  return (written & ~changed) | (before & changed);
}

}  // namespace ur::gs::rt69
