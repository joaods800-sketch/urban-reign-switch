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

// --- rt70 (log fl7e rt69, ordem do Joao: gate matpartial=0) ---
// Diagnostico fl7e: matpartial med1086/janela pesada =
// rt14_barrier_partial (18066 cum ~ matpartial 18086; diff 20
// feedback), rt15 CpuPrim 15038 + Xfer 3007 + Materialize 21,
// epoch_seed med15, epoch delta 0, matclip948+matfull60,
// seed med48,7MB + rb med49,5MB/janela, mat_us med320ms.
// Causa: barreira CpuPrim/Xfer materializa clip dirty que
// cruza touch (leitura dst/textura/src OU escrita nao-exata);
// merge p/ VRAM, prim CPU escreve, valid subtraido, proximo
// batch GPU semeia de volta e suja: ciclo seed<->readback por
// prim CPU intercalada, nao por epoch/present (hudrefresh=0,
// live=0 na rt69). Autoridade unica so fecha quando prim CPU
// nao precisa da VRAM: escrita exata subtrai dirty sem
// readback (rt68 wo + rt70 xfer local-local dst), leitura que
// cruza dirty e o unico hazard real restante e tem que ser
// nomeado por kind/razao (rt70haz) ate zerar -- gate exige
// matpartial=0, nao aceita "quase".
enum class Rt70Hazard : int {
  NoOverlap = 0,       // touch disjunto do dirty: nada
  WriteExactSub = 1,   // escrita retangular exata: subtrai
                       // dirty/valid, zero readback/seed
  ReadOverlap = 2,     // leitura cruza dirty: hazard real
  WriteInexact = 3,    // escrita bbox/alias cruza dirty sem
                       // leitura: mat hoje, alvo nomeado
};
inline constexpr Rt70Hazard rt70_hazard_decide(
    bool read_overlaps_dirty, bool write_overlaps_dirty,
    bool write_exact_rect) {
  if (read_overlaps_dirty) return Rt70Hazard::ReadOverlap;
  if (!write_overlaps_dirty) return Rt70Hazard::NoOverlap;
  return write_exact_rect ? Rt70Hazard::WriteExactSub
                          : Rt70Hazard::WriteInexact;
}
// Gate rt70 janela combate: matpartial=0 E seed+rb <5% da
// base rt68 mesma cena/clock E write-only mat=0 (escrita
// exata nunca materializa) E hud/live zero. Sem base reprova.
// rt70 ataque CpuPrim (log fl7e: rt14_dual_cpu=428113 prims
// blend_class1 dual C>128 jogadas p/ CPU pelo gate rt14 --
// sonda Tegra clampa Src1Alpha, dual_c128_ok=0 -- intercaladas
// com batch GPU: cada uma barreira CpuPrim que materializa o
// dirty que le (dst blend) = ciclo seed<->readback). Desde a
// rt68 o sink desenha essa familia EXATA via feedback GPU
// (gpu_rt68_blend_exact_needed: nao-amplo por definicao,
// shader calcula a equacao inteira, dual clampado nao
// participa; modelo host == gs_alpha_blend_eq). Gate rt14
// ficou obsoleto: so bloqueia desvio se NEM dual NEM exact
// disponiveis (exact=-1 desconhecido: sink decide/recusa
// contado, comportamento antigo). Pixel identico nos tres
// caminhos (CPU exata / exact feedback / dual sondado).
inline constexpr bool rt70_dual_divert_ok(int blend_class,
                                          int dual_probe,
                                          int exact_ok) {
  if (blend_class != 1) return true;
  return exact_ok != 0 || dual_probe != 0;
}
// --- rt75 frente A (log rt74 4csu + video rt73: menu/HUD/
// Capcom embaralhados desde a rt70; combate suave sem pisca).
// Causa provada por bisect + codigo: o desvio rt70 mandou o
// dual C>128 de SPRITE (menu/HUD/Capcom = SpriteOther) p/ o
// exact feedback, cujo snapshot dst e pre-segmento: prims
// sobrepostas do mesmo run blendam contra dst velho, nao
// contra as prims anteriores do run (ordem GS quebrada =
// embaralhado). Na rt69 sprite dual era replay CPU integro.
// Tri dual (BlendTri, combate) segue exact rt70 (suave, sem
// pisca no relato) -- replay pesado NAO volta p/ combate.
// Sonda dual ok (probe!=0) desvia sprite pelo dual exato.
inline constexpr bool rt75_dual_sprite_cpu(int blend_class,
                                           bool is_sprite,
                                           int dual_probe) {
  return blend_class == 1 && is_sprite && dual_probe == 0;
}
inline constexpr bool rt75_window_ok(
    uint64_t sprite_exact_segs, uint64_t matpartial,
    uint64_t hud_refresh, uint64_t live_partial) {
  return sprite_exact_segs == 0 && matpartial == 0 &&
         hud_refresh == 0 && live_partial == 0;
}
inline constexpr bool rt70_window_ok(
    uint64_t seed_kb, uint64_t rb_kb, uint64_t baseline_kb,
    uint64_t matpartial, uint64_t writeonly_mat,
    uint64_t hud_refresh, uint64_t live_partial) {
  if (baseline_kb == 0) return false;
  if ((seed_kb + rb_kb) * 20u >= baseline_kb) return false;
  return matpartial == 0 && writeonly_mat == 0 &&
         hud_refresh == 0 && live_partial == 0;
}

}  // namespace ur::gs
