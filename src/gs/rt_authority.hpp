// src/gs/rt_authority.hpp
// rt69 Frente A (27/12/2026, estudo PC
// proactivity/2026-12-27-pc-estudo/RELATORIO.md; GPL so ideia,
// reimplementacao limpa deko3d): autoridade UNICA do framebuffer
// = RT residente GPU. VRAM CPU e sombra de upload/download exato,
// nunca segunda autoridade reconciliada no caminho quente.
//
// O que isto elimina do caminho quente (provado por codigo):
// 1. materialize_all antes de todo direct nao-Held (rt37):
//    readback+merge por present p/ sincronizar RT->VRAM. Sem
//    autoridade dupla nao ha o que sincronizar: present le o RT.
// 2. HUD refresh sobre held (rt24 CPU strips + rt24b GPU rects):
//    compunha HUD novo sobre cena velha = imagem que nunca
//    existiu no guest (hud_divergent). HUD entra no RT no mesmo
//    frame guest da cena e so aparece no snapshot completo
//    seguinte; held repetido e o frame completo exato.
// 3. Fallback CPU (materialize+scanout) em fase de desenho com
//    autoridade residente mesma chave: repete a autoridade
//    (mesma imagem, fonte unica) em vez de alternar
//    held<->CPU (source_switch) pagando readback+merge.
//
// Teto declarado (nao eliminado nesta frente, contado):
// - Barreira sem touch (acesso CPU desconhecido) e Materialize
//   explicito (ReadVram/present CPU) ainda materializam full:
//   quem chama precisa da VRAM CPU. Contador rt69_full_mat_*
//   por motivo nomeia a frequencia; gate exige seed+rb <5% da
//   janela rt68, nao zero absoluto.
// - Sem autoridade residente (boot/chave nova/sem snapshot) o
//   bootstrap CPU segue existindo, contado rt69_cpu_fallback.
// - Repeat da autoridade tem teto de streak: estourado, volta
//   ao bootstrap CPU (nunca congela sem nome).
#pragma once
#include <cstdint>

namespace ur::gs {

// Present fonte unica: ou o frame completo novo da autoridade,
// ou repeticao da MESMA autoridade, ou bootstrap (sem autoridade).
enum class Rt69Present : int {
  NewComplete = 0,   // snapshot completo novo (unique candidato)
  RepeatAuthority = 1,  // mesma imagem completa (nunca unique)
  BootstrapCpu = 2,  // sem autoridade: teto contado
};

// drawing_phase: guest desenhando no alvo (RT parcial).
// authority_same_key: existe frame completo residente mesma
// chave fbp/fbw/psm/w/h (held), mesmo com idade > gate rt56d.
// repeat_streak: repeats consecutivos ja exibidos.
inline constexpr uint64_t kRt69MaxRepeatStreak = 600;
inline constexpr Rt69Present rt69_present_decide(
    bool drawing_phase, bool authority_same_key,
    uint64_t repeat_streak) {
  if (!drawing_phase) return Rt69Present::NewComplete;
  if (authority_same_key && repeat_streak < kRt69MaxRepeatStreak)
    return Rt69Present::RepeatAuthority;
  return Rt69Present::BootstrapCpu;
}

// HUD mesmo frame: refresh de HUD sobre frame velho proibido.
// HUD so aparece junto da cena do mesmo frame guest completo.
inline constexpr bool rt69_hud_refresh_onto_held_allowed() {
  return false;
}
inline constexpr bool rt69_hud_same_frame(uint64_t hud_seq,
                                          uint64_t frame_seq,
                                          bool frame_complete) {
  return frame_complete && hud_seq == frame_seq;
}

// Unique honesto: so frame completo novo, conteudo mudado,
// exibido pela autoridade; repeat/bootstrap/parcial nunca.
inline constexpr bool rt69_unique_candidate(
    Rt69Present present, bool snapshot_accepted,
    bool content_changed) {
  return present == Rt69Present::NewComplete &&
         snapshot_accepted && content_changed;
}

// Barreira: o que pode sair do caminho quente e o teto.
enum class Rt69Barrier : int {
  NoFlush = 0,          // disjunto/write-only exato: agregado segue
  PartialExact = 1,     // touch exato: so rect/pagina que cruza
  FullCeiling = 2,      // sem touch/Materialize: teto contado
};
inline constexpr Rt69Barrier rt69_barrier_decide(
    bool touch_known, bool overlaps_resident) {
  if (!touch_known) return Rt69Barrier::FullCeiling;
  return overlaps_resident ? Rt69Barrier::PartialExact
                           : Rt69Barrier::NoFlush;
}

// Gate da janela (estudo itens 1+2+6): seed+rb <5% da base
// rt68 mesma cena/clock, matpartial=0, source_switch <1% dos
// presents, hud_refresh=0 (por ausencia), live parcial=0.
// baseline_kb=0 = sem base declarada: reprova (nunca passa
// sem comparacao, licao rt67 gate sintetico).
inline constexpr bool rt69_window_ok(
    uint64_t seed_kb, uint64_t rb_kb, uint64_t baseline_kb,
    uint64_t matpartial, uint64_t source_switch,
    uint64_t presents, uint64_t hud_refresh,
    uint64_t live_partial) {
  if (baseline_kb == 0 || presents == 0) return false;
  if ((seed_kb + rb_kb) * 20u >= baseline_kb) return false;
  if (matpartial != 0 || hud_refresh != 0 || live_partial != 0)
    return false;
  return source_switch * 100u < presents;
}

}  // namespace ur::gs
