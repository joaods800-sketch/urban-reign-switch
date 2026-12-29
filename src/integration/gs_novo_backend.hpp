// src/gs/gs_novo_backend.hpp
#pragma once
// Entrega 10 (rev B Gemini): caminho rapido de sprite, Present com DISPFB/DISPLAY/PMODE
// e MAGH/DW, coalescencia de estado recente, captura GIF opt-in.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <vector>

#include "gs/clut.hpp"
#include "gs/gpu_sink_plan.hpp"
#include "gs/rt_authority.hpp"
#include "gs/gs_core.hpp"
#include "gs/raw_gif_batch.hpp"
#include "gs/scanout.hpp"
#include "gs/swizzle.hpp"
#include "gs/vram.hpp"
#include "runtime/gs/gs_backend.h"
#if __has_include("urban/log.h")
#include "urban/log.h"
#define UR_NOVO_HAS_LOG 1
#endif

namespace ur::gs {

struct GsNovoBackendStats {
  uint64_t raw_gif_bytes = 0;
  uint64_t raw_gif_tail_bytes = 0;
  uint64_t vsync_count = 0;
  uint64_t reset_count = 0;
  uint64_t present_count = 0;
  uint64_t read_vram_calls = 0;
  uint64_t write_vram_calls = 0;
  uint64_t unsupported_api_calls = 0;
  uint64_t gif_capture_bytes = 0;
  uint32_t last_unsupported_mask = 0;
  uint32_t last_present_psm = 0;
  uint32_t last_present_fbp = 0;
  uint64_t last_pmode = 0;
  bool last_present_used_fb0_fallback = false; // E10D: sempre false (fallback removido)
  uint64_t present_cache_hits = 0, present_reused_scanout = 0;
  uint64_t raw_qwords_fed = 0, raw_batch_flushes = 0;
  uint64_t nz_log_lines = 0; uint32_t last_nz_pixels = 0, last_nz_vram_words = 0;
  uint32_t last_presented_fbp = 0, last_presented_psm = 0;
  uint64_t present_frame_fallbacks = 0;
  // rt9 direct present: FRAME quando DISPFB=ZBP alias.
  uint64_t direct_frame = 0, direct_skip_z = 0;
  uint64_t direct_skip_incomplete = 0;
  // rt11 direct telemetria: tentativa/escolha/prepare/cb.
  uint64_t rt11_direct_attempt = 0, rt11_direct_none = 0;
  uint64_t rt11_direct_prepare_fail = 0, rt11_direct_cb_fail = 0;
  uint64_t rt11_direct_no_cb = 0;
  uint64_t nz_buf_log_lines = 0;
  // rt19: held/cache invalidados por direct sucesso (furo 1).
  uint64_t rt19_held_inv = 0, rt19_cache_inv = 0;
  // rt21 anti-flicker: alternancia de fonte, histerese direct,
  // paridade fallback FRAME, suspeito nao adotado, guard held.
  uint64_t rt21_switches = 0, rt21_to_direct = 0;
  uint64_t rt21_to_non_direct = 0, rt21_direct_gated = 0;
  uint64_t rt21_parity_frame = 0, rt21_suspect_not_adopted = 0;
  uint64_t rt21_held_guard_shown = 0;
  // rt23: fase do present direct (desenho=parcial x
  // completa), held GPU mostrado, snapshot tirado e desenho
  // sem held valido (Live parcial contado, gate do proximo log).
  uint64_t rt23_phase_drawing = 0, rt23_phase_complete = 0;
  uint64_t rt23_held_shown = 0, rt23_snapshots = 0;
  uint64_t rt23_stale_live = 0;
  uint64_t rt23_snap_invalid = 0;  // rt23b: snapshot pulado
  // rt24: idade do held GPU ao mostrar (presents desde o
  // snapshot); HUD de dano velho = idade alta na janela.
  uint64_t rt24_held_age_sum = 0, rt24_held_age_max = 0;
  uint64_t rt27_snap_black = 0;  // snapshot preto rejeitado
  // rt28b stale por motivo (390v stale1-13 sem motivo).
  uint64_t rt28_stale_expired = 0, rt28_stale_nosnap = 0;
  uint64_t rt28_stale_key = 0;
  // rt29 (log dg6p draw26/complete4, stale exp9): rajada
  // de desenho sem fase completa nomeada por janela --
  // streak > teto held (6) explica stale sem hipotese.
  uint64_t rt29_draw_streak = 0, rt29_draw_streak_max = 0;
  // rt31 pisca: graca de 1 present nao-direct no held
  // (grace=held mantido, graceinv=2o consecutivo invalidou).
  uint64_t rt32_held_grace = 0, rt32_held_grace_inv = 0;
  // rt35 pisca: direct present DESLIGADO forcado (GPU
  // desenha, apresentacao scanout CPU via materialize).
  // Joao: rt33 sink OFF pisca sumiu, rt34 GPU on shelf
  // pisca VOLTOU (guillotine morto). Separa desenho GPU
  // de apresentacao direct; atlas/held/HUD/grace intocados.
  uint64_t rt35_direct_off_skips = 0;
};

class GsNovoBackend final : public GSRasterBackend {
 public:
  GsNovoBackend() : core_(vram_) {
    // rt56d: limite do held configuravel sem rebuild:
    // URBAN_HELD_MAX_AGE=<presents> (clamp 12..600, def 180 rt68).
    if (const char* e = std::getenv("URBAN_HELD_MAX_AGE"))
      held_gate_.configure_max_age(
          uint64_t(std::strtoull(e, nullptr, 10)));
    core_.set_strict_golden_compat(false);
    core_.set_sprite_fast_enabled(true);  // fast correto (modulate /128, alpha ca); diag provou texel nz
  }

  void Initialize(uint8_t*, uint32_t) override {
    core_.reset_stats();  // materializa batch/copia antes de limpar
    core_.flush_gpu_batch(GpuFlushReason::FlagOff);  // invalida epoch
    vram_.clear(0);
    stats_ = GsNovoBackendStats{};
    raw_batch_.clear(); raw_tail_size_=0; scanout_latch_.reset(); present_gate_.reset(); source_tracker_.reset(); direct_hyst_.reset(); held_gate_.reset(); rt43_snap_content_valid_ = false; rt68_last_counted_valid_ = false; held_frame_.clear(); held_age_=0; held_w_=held_h_=0;
    gif_capture_.clear();
    has_vsync_ = false;
    latest_dispfb1_ = 0;
    latest_dispfb2_ = 0;
    latest_display1_ = 0;
    latest_display2_ = 0;
    latest_pmode_ = 0;
    content_seq_ = 0;
    dirty_ = true;
  }

  void Reset() override {
    ++stats_.reset_count;
    core_.reset_stats();
    core_.flush_gpu_batch(GpuFlushReason::FlagOff);
    vram_.clear(0);
    raw_batch_.clear(); raw_tail_size_=0; scanout_latch_.reset(); present_gate_.reset(); source_tracker_.reset(); direct_hyst_.reset(); held_gate_.reset(); rt43_snap_content_valid_ = false; rt68_last_counted_valid_ = false; held_frame_.clear(); held_age_=0; held_w_=held_h_=0;
    dirty_ = true;
  }

  void GsReset() override { Reset(); }

  bool WantsRawGif() const override { return true; }
  // feed_bytes le desalinhado: fila GS nao precisa copiar p/ alinhar.
  bool RawGifAcceptsUnaligned() const override { return true; }

  void setGifCaptureEnabled(bool enabled) {
    gif_capture_enabled_ = enabled;
    if (!enabled) gif_capture_.clear();
  }

  bool gifCaptureEnabled() const { return gif_capture_enabled_; }
  // GS-NZ diagnostico: opt-in por API, mas LIGADO por padrao nesta build
  // diagnostica (declarado) p/ Victor testar no Switch e mandar o log.
  void setNzLogEnabled(bool e) { nz_log_enabled_ = e; }
  bool nzLogEnabled() const { return nz_log_enabled_; }
  const std::vector<uint8_t>& gifCaptureBuffer() const { return gif_capture_; }

  void RawGif(const uint8_t* data, uint32_t sizeBytes) override {
    if (!data || !sizeBytes) return;
    stats_.raw_gif_bytes += sizeBytes;
    if (gif_capture_enabled_) {
      gif_capture_.insert(gif_capture_.end(), data, data + sizeBytes);
      stats_.gif_capture_bytes = gif_capture_.size();
    }
    // RawGif direto (fila 8/8, meta <=33ms): QWs inteiros vao direto
    // do payload da fila p/ core_.feed_bytes, sem copia QW a QW p/ o
    // batch de 256KB (era 1 copia cheia do stream + flush a cada
    // 16k QW no worker, segurando a fila). Batch/tail so p/ completar
    // QW partido entre callbacks; ordem preservada (flush antes).
    size_t pos = 0;
    if (raw_tail_size_) {
      const size_t take = std::min<size_t>(16u - raw_tail_size_, sizeBytes);
      std::memcpy(raw_tail_.data() + raw_tail_size_, data, take);
      raw_tail_size_ += take; pos += take;
      if (raw_tail_size_ == 16u) { append_qword(raw_tail_.data()); raw_tail_size_ = 0; }
    }
    const size_t whole = (sizeBytes - pos) & ~size_t(15u);
    if (whole) {
      flush_raw_batch();
      core_.feed_bytes(data + pos, whole / 16u);
      stats_.raw_qwords_fed += whole / 16u;
      ++stats_.raw_batch_flushes;
      stats_.last_unsupported_mask = core_.stats().unsupported_mask;
      ++content_seq_;
      dirty_ = true;
      pos += whole;
    }
    if (pos < sizeBytes) {
      raw_tail_size_ = sizeBytes - pos;
      std::memcpy(raw_tail_.data(), data + pos, raw_tail_size_);
    }
    stats_.raw_gif_tail_bytes = raw_tail_size_;
  }

  void VSync(const GSVSyncRegs& regs) override {
    flush_raw_batch();
    // Sem materializar no vsync: RT residente atravessa o frame;
    // Present decide direct (RT->swapchain) ou materialize+
    // scanout. Copia diferida pendente forca o caminho CPU.
    if (core_.pending_copy_valid()) {
      core_.flush_gpu_batch(GpuFlushReason::Materialize);
      core_.flush_pending_copy();
    }
    last_vsync_ = regs;
    has_vsync_ = true;
    if (regs.regset1[7] != 0) latest_dispfb1_ = regs.regset1[7];
    ++stats_.vsync_count;
  }

  void Submit(const GSPrimitiveBatch&) override { ++stats_.unsupported_api_calls; }
  void LoadClut(const GSTex0Reg&, const GSTexClutReg&) override { ++stats_.unsupported_api_calls; }
  void BeginTransfer(const GSTransferCommand&) override { ++stats_.unsupported_api_calls; }
  void UploadImage(const uint8_t*, uint32_t) override { ++stats_.unsupported_api_calls; }
  void Flush() override { flush_raw_batch(); core_.flush_gpu_batch(GpuFlushReason::Materialize); core_.flush_pending_copy(); }
  void TextureFlush() override {}
  void Sync(GSSyncReason) override {}

  PresentationFrame Present(const GSPresentationRequest& request) override {
    flush_raw_batch();
    // Copia opaca diferida (2602796): sem materializar aqui o scanout
    // lia VRAM pre-copia (frame velho/preto) e a copia exibida podia
    // ser dropada pela do frame seguinte -- ganho falso. Flush apos
    // o batch (que pode criar a pendente), antes de qualquer leitura.
    ++stats_.present_count;
    if (gpu_sink_owned_)  // rt76 quarentena fence+3 presents
      gpu_sink_owned_->note_present(stats_.present_count);
    rt22_note_present_pacing();  // rt22 log completo janela
    if (stats_.present_count == 1) {  // marcador: prova qual binario rodou
      const char* marker = "GS-BUILD zplane+psm_sink skipped_by_reason nz_diag=1 presented_fbp_fallback=1 nz_buf=1 sprite_fast=1 diag_light=1 tfx_fix=1 tri_tex=1 prim_diag=1\n";
#ifdef UR_NOVO_HAS_LOG
      urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, marker);
#else
      std::fprintf(stderr, "%s", marker);
#endif
    }

    // Coalesce o estado mais recente de PMODE/DISPFB/DISPLAY.
    if (request.pmode != 0) latest_pmode_ = request.pmode;
    if (request.dispfb1 != 0) latest_dispfb1_ = request.dispfb1;
    if (request.dispfb2 != 0) latest_dispfb2_ = request.dispfb2;
    if (request.display1 != 0) latest_display1_ = request.display1;
    if (request.display2 != 0) latest_display2_ = request.display2;

    const uint64_t pmode = request.pmode ? request.pmode : latest_pmode_;
    const bool rc1_en = (pmode & 0x1u) != 0;
    const bool rc2_en = (pmode & 0x2u) != 0;

    uint64_t eff_dispfb =
        (rc2_en && !rc1_en)
            ? (request.dispfb2 ? request.dispfb2 : latest_dispfb2_)
            : (request.dispfb1 ? request.dispfb1
                               : (latest_dispfb1_ ? latest_dispfb1_ : (request.dispfb2 ? request.dispfb2 : latest_dispfb2_)));
    if (!eff_dispfb && has_vsync_) eff_dispfb = last_vsync_.regset1[7];

    const uint64_t display =
        (rc2_en && !rc1_en)
            ? (request.display2 ? request.display2 : latest_display2_)
            : (request.display1 ? request.display1 : latest_display1_);

    uint32_t fbp = static_cast<uint32_t>(eff_dispfb & 0x1FFu);
    const uint32_t raw_fbw = static_cast<uint32_t>((eff_dispfb >> 9) & 0x3Fu);
    uint32_t fbw = std::max<uint32_t>(1u, raw_fbw);
    uint32_t psm = static_cast<uint32_t>((eff_dispfb >> 15) & 0x1Fu);
    uint32_t dbx = static_cast<uint32_t>((eff_dispfb >> 32) & 0x7FFu);
    uint32_t dby = static_cast<uint32_t>((eff_dispfb >> 43) & 0x7FFu);
    // E10D: snapshot invalido transitorio reaproveita ultima fonte valida
    // (ScanoutLatch), sem alternar pra CT32/FBP0. FBP=0 valido se FBW/PSM ok.
    bool forced_ct32 = false;
    {
      DispFb cand{fbp, fbw, 0, 0, psm, dbx, dby};
      DispFb pref{request.preferredSource.fbp, std::max(1u, request.preferredSource.fbw), 0, 0,
                  request.preferredSource.psm, 0, 0};
      const bool pref_ok = request.hasPreferredSource && request.preferredSource.fbw != 0u &&
                           scanout_psm_supported(request.preferredSource.psm);
      const ScanoutResolution res = scanout_latch_.resolve(cand, raw_fbw, pref_ok, pref);
      fbp = res.source.dbp; fbw = res.source.dbw; psm = res.source.psm;
      dbx = res.source.dbx; dby = res.source.dby;
      forced_ct32 = res.forced_ct32;
      if (res.reused_last_valid) ++stats_.present_reused_scanout;
    }

    // MAGH (bits 23..26) e DW (bits 32..43), DH (bits 44..54) em DISPLAY.
    const uint32_t magh = static_cast<uint32_t>((display >> 23) & 0xFu) + 1u;
    const uint32_t dw = static_cast<uint32_t>((display >> 32) & 0xFFFu);
    const uint32_t dh = static_cast<uint32_t>((display >> 44) & 0x7FFu);

    uint32_t w = 640u;
    if (dw != 0) {
      const uint32_t scaled = (dw + magh - 1u) / magh;
      w = (scaled <= 360u && fbw >= 10u) ? 640u : scaled;
    } else {
      w = fbw * 64u;
    }
    w = std::max<uint32_t>(1u, std::min<uint32_t>(1280u, w));
    const uint32_t h = std::max<uint32_t>(1u, std::min<uint32_t>(512u, dh ? (dh + 1u) : 448u));

    const bool used_fb0_fallback = false; // E10D: fallback fb0 alternante removido

    // E10C: stride fisico FBW*64 limita largura visivel apos DBX.
    { DispFb probe{fbp, fbw, static_cast<int>(w), static_cast<int>(h), psm, dbx, dby};
      const uint32_t maxw = scanout_max_width(probe);
      if (w > maxw) w = std::max<uint32_t>(1u, maxw); }
    stats_.last_present_psm = psm;
    stats_.last_present_fbp = fbp;
    stats_.last_pmode = pmode;
    stats_.last_present_used_fb0_fallback = used_fb0_fallback;
    // Present direto GPU (rt9): RT residente -> swapchain sem
    // readback/scanout CPU. DISPFB 16-bit == ZBP ativo e depth
    // alias, NUNCA exibivel (log tf5o rt8: direct fbp=140/CT16S
    // = tela branca); nesse caso apresenta o epoch do FRAME
    // real ctx (0/210 CT24 incluso) via gpu_direct_choose, ou
    // cai p/ scanout CPU (imagem correta sempre). Flag
    // gs_gpu_direct_present_off no recomp desliga (callback nulo).
    if (!direct_present_cb_) ++stats_.rt11_direct_no_cb;
    // rt35: direct OFF forcado -- nunca tenta direct; cai
    // sempre no fallback materialize+scanout CPU abaixo,
    // com o sink GPU desenhando normalmente.
    constexpr bool kRt35DirectPresentOff = false;  // rt39 direct ON
    if (kRt35DirectPresentOff && direct_present_cb_ &&
        core_.gpu_sink())
      ++stats_.rt35_direct_off_skips;
    if (!kRt35DirectPresentOff && direct_present_cb_ &&
        core_.gpu_sink() &&
        dbx == 0 && dby == 0 && !core_.pending_copy_valid()) {
      ++stats_.rt11_direct_attempt;
      // rt11: c2 fixo 0/CT32 (held do scanout) quando FRAME ctx
      // e o proprio alias 140; nunca apresenta fbp140.
      const GpuDirectChoice choice = gpu_direct_choose(
          fbp, fbw, psm, core_.active_zbp(0), core_.active_zbp(1),
          GpuDirectCand{core_.active_fbp(0), core_.active_fbw(0),
                        core_.active_psm(0)},
          GpuDirectCand{core_.active_fbp(1), core_.active_fbw(1),
                        core_.active_psm(1)},
          GpuDirectCand{0u, fbw, 0u});
      // rt21 histerese de fase: guest desenhando no FRAME alvo
      // (ctx ativo == choice) enquanto DISPFB e a copia 16-bit
      // = frame em construcao; direct logo apos fallback/held
      // espera 1 present de confirmacao (direct sustentado
      // entra no 2o e fica; fase completa/boot imediato).
      const bool drawing_phase = choice.ok && choice.cand >= 0 &&
          choice.fbp != fbp &&
          (core_.active_fbp(0) == choice.fbp ||
           core_.active_fbp(1) == choice.fbp);
      if (!choice.ok) {
        ++stats_.rt11_direct_none;
        if (choice.disp_is_z) ++stats_.direct_skip_z;
      } else if (!direct_hyst_.allow(drawing_phase,
                                     source_tracker_.last)) {
        stats_.rt21_direct_gated = direct_hyst_.gated;
        // Cai p/ fallback/held estavel neste present.
      } else {
        // rt23: fase decide o conteudo, nao so a fonte. Fase
        // de desenho = RT parcial: apresenta held GPU do
        // ultimo frame completo; fase completa tira snapshot.
        if (drawing_phase) {
          ++stats_.rt23_phase_drawing;
          if (++stats_.rt29_draw_streak >
              stats_.rt29_draw_streak_max)
            stats_.rt29_draw_streak_max = stats_.rt29_draw_streak;
        } else {
          ++stats_.rt23_phase_complete;
          stats_.rt29_draw_streak = 0;
        }
        if (gpu_rt63_held_black_guard(choice.fbp, choice.fbw)) held_gate_.invalidate(); // rt68 fbp0 legitimo
        const GpuDirectPresentMode pmode_gate39 = held_gate_.decide(
            drawing_phase, stats_.present_count, choice.fbp,
            choice.fbw, choice.psm, int(w), int(h));
        // rt39 fonte unica estavel: rt38 trans mode194/key0/
        // cand191 (alternancia Held/Snapshot mesma chave).
        // Sempre SnapshotLive: o MODO Held nunca e selecionado
        // aqui; a imagem exibida e a copia held (rt36) quando o
        // snapshot e aceito. rt42dview=held conta essa imagem
        // exibida, nao presents em modo Held. Parcial em desenho
        // e o confundidor declarado do experimento.
        // rt44 (GPT): chamador completo sem drawing_phase &&
        // externo. Decisao pura cobre os dois estados:
        // false=NormalSnapshot, true=Recapture so com todas
        // protecoes (GIF/DISPFB/held/idade), senao None sem
        // liberar parcial. Backend so aplica e conta.
        const bool rt43_held_key = held_gate_.valid &&
            held_gate_.fbp == choice.fbp &&
            held_gate_.fbw == choice.fbw &&
            held_gate_.psm == choice.psm &&
            held_gate_.w == int(w) && held_gate_.h == int(h);
        const uint64_t rt44_held_age = held_gate_.valid &&
                stats_.present_count >= held_gate_.snap_present
            ? stats_.present_count - held_gate_.snap_present : 0;
        const GpuRt43fCallerDecision rt44_decision =
            gpu_rt44_caller_decide(
                drawing_phase, pmode_gate39, rt43_held_key,
                rt43_snap_content_valid_ &&
                    content_seq_ == rt43_snap_content_,
                stats_.vsync_count > rt43_snap_vsync_,
                fbp == rt43_snap_disp_, rt44_held_age);
        GpuDirectPresentMode pmode23 = rt44_decision.mode;
        // rt69 autoridade unica: desenho com frame completo
        // residente mesma chave repete a autoridade (mesma
        // imagem), mesmo com idade alem do gate rt56d -- nunca
        // Live parcial, nunca fallback CPU materialize+scanout
        // (source_switch + readback/merge quentes). Teto de
        // streak 600: estourado, bootstrap CPU contado abaixo.
        const Rt69Present rt69_decision = rt69_present_decide(
            drawing_phase, rt43_held_key, rt69_repeat_streak_);
        if (drawing_phase &&
            pmode23 == GpuDirectPresentMode::Live &&
            rt69_decision == Rt69Present::RepeatAuthority) {
          pmode23 = GpuDirectPresentMode::Held;
          ++rt69_repeat_;
          ++rt69_repeat_streak_;
        } else if (!drawing_phase) {
          rt69_repeat_streak_ = 0;
        }
        const bool rt43_recapture_this =
            rt44_decision.kind ==
            GpuRt43fCaptureKind::Recapture;
        if (rt43_recapture_this) {
          ++rt43_recap_attempt_;
          ++rt44_menu_recap_attempt_;
        }
        if (rt44_decision.live_expired) ++rt43_live_expired_;
        if (drawing_phase &&
            pmode23 == GpuDirectPresentMode::Live) {
          ++stats_.rt23_stale_live;
          const GpuHeldStaleReason sr = gpu_held_stale_reason(
              held_gate_.valid,
              held_gate_.fbp == choice.fbp &&
                  held_gate_.fbw == choice.fbw &&
                  held_gate_.psm == choice.psm &&
                  held_gate_.w == int(w) &&
                  held_gate_.h == int(h),
              stats_.present_count, held_gate_.snap_present,
              GpuHeldFrameGate::kMaxAgePresents);
          if (sr == GpuHeldStaleReason::Expired)
            ++stats_.rt28_stale_expired;
          else if (sr == GpuHeldStaleReason::KeyMismatch)
            ++stats_.rt28_stale_key;
          else
            ++stats_.rt28_stale_nosnap;
        }
        // Held nao toca o epoch vivo: sem flush do agregado
        // parcial (pend segue p/ o frame que esta nascendo).
        if (pmode23 != GpuDirectPresentMode::Held)
          core_.flush_gpu_batch(GpuFlushReason::StateChange);
        alignas(16) unsigned char view_buf[256];
        int snap_state27 = 0;  // rt27b 0/1 copiado/2 preto
        // rt56: nunca exibir incompleto (videos camada
        // inteira). Live em desenho bloqueado -> fallback
        // CPU; Held mesma chave sem expiracao (gate).
        const bool rt56_block =
            gpu_rt56d_block_partial(drawing_phase, pmode23);
        if (rt56_block) {
          // rt56d (GPT): cpu_attempt nasce no bloqueio do Live,
          // antes de qualquer prepare/direct; resolve neste
          // mesmo present (ok materializado/cache/fail).
          ++rt56_blocked_partial_;
          ++rt68_snap_inc_blocked_;  // rt68 pisca5
          ++rt56d_cpu_fallback_attempt_;
          rt56d_cpu_fallback_pending_ = true;
        }
        if (drawing_phase &&
            pmode23 == GpuDirectPresentMode::Held)
          ++rt56_held_shown_;
        const bool prepared = !rt56_block &&
            core_.gpu_sink()->direct_present_prepare5(
                choice.fbp, choice.fbw, choice.psm, int(w), int(h),
                view_buf, pmode23, &snap_state27);
        bool prepared69 = prepared;
        if (!prepared69 &&
            pmode23 != GpuDirectPresentMode::Held &&
            rt43_held_key &&
            rt69_repeat_streak_ < kRt69MaxRepeatStreak) {
          // rt69: prepare do novo falhou mas a autoridade
          // completa existe: repete ela, nao materializa CPU.
          int snap_retry = 0;
          if (core_.gpu_sink()->direct_present_prepare5(
                  choice.fbp, choice.fbw, choice.psm, int(w),
                  int(h), view_buf, GpuDirectPresentMode::Held,
                  &snap_retry)) {
            prepared69 = true;
            pmode23 = GpuDirectPresentMode::Held;
            snap_state27 = 0;
            ++rt69_prepare_retry_;
            ++rt69_repeat_;
            ++rt69_repeat_streak_;
          }
        }
        if (!prepared69) {
          ++rt68_snap_inc_prepare_;  // rt68 pisca5
          ++stats_.rt11_direct_prepare_fail;
          direct_hyst_.note_prepare_fail();  // rt21
          // rt72: sem direct, proximo frame executa copia140
          // (scanout CPU pode apresentar o 140) e nomeia o
          // candidato que falhou (cand -1/0/1/2 -> idx+1).
          core_.set_copy140_skip_allowed(false);
          ++rt72_prepfail_cand_[choice.cand + 1];
          {
            const int r73 = core_.gpu_sink()
                ? core_.gpu_sink()->last_prepare_fail_reason()
                : 0;
            if (r73 > 0 && r73 < 14)
              ++rt73_prepfail_reason_[r73];
            rt73_lastfail_disp_ = fbp;
            rt73_lastfail_choice_ = choice.fbp;
            rt73_lastfail_psm_ = choice.psm;
            rt73_lastfail_cand_ = choice.cand;
          }
        }
        const bool rt68_unique_candidate = prepared69 &&
            rt69_unique_candidate(
                drawing_phase ? Rt69Present::RepeatAuthority
                              : Rt69Present::NewComplete,
                snap_state27 == 1 &&
                    pmode23 == GpuDirectPresentMode::SnapshotLive,
                !rt68_last_counted_valid_ ||
                    content_seq_ != rt68_last_counted_content_) &&
            gpu_rt68_unique_direct_candidate(
                drawing_phase, pmode23, rt44_decision.kind,
                snap_state27,
                !rt68_last_counted_valid_ ||
                    content_seq_ != rt68_last_counted_content_);
        const bool cb_ok = prepared69 && direct_present_cb_(
            view_buf, w, h, rt68_unique_candidate);
        if (cb_ok && rt68_unique_candidate) {
          rt68_last_counted_content_ = content_seq_;
          rt68_last_counted_valid_ = true;
        }
        if (cb_ok && drawing_phase &&
            pmode23 == GpuDirectPresentMode::Live)
          ++rt56_live_partial_;  // gate exige 0
        if (cb_ok) {  // rt38 transicao fonte/chave/epoch-cand
          const int cur38 = int(pmode23);
          if (rt68_prev_source_mode_ >= 0 &&
              rt68_prev_source_mode_ != cur38)
            ++rt68_source_switch_;  // rt68 pisca6
          rt68_prev_source_mode_ = cur38;
          if ((pmode23 == GpuDirectPresentMode::Held ||
               snap_state27 == 2) &&
              rt43_snap_content_valid_ &&
              content_seq_ != rt43_snap_content_)
            ++rt68_hud_divergent_;  // rt68 pisca7
          if (gpu_rt38_source_transition(rt38_prev_mode_, cur38))
            ++rt38_mode_trans_;
          if (rt38_prev_mode_ >= 0 &&
              (rt38_prev_fbp_ != choice.fbp ||
               rt38_prev_fbw_ != choice.fbw ||
               rt38_prev_psm_ != choice.psm))
            ++rt38_key_trans_;
          if (rt38_prev_mode_ >= 0 &&
              rt38_prev_cand_ != choice.cand)
            ++rt38_cand_trans_;
          rt38_prev_mode_ = cur38; rt38_prev_fbp_ = choice.fbp;
          rt38_prev_fbw_ = choice.fbw; rt38_prev_psm_ = choice.psm;
          rt38_prev_cand_ = choice.cand;
          // rt42d: DISPFB transicao + drawing->complete (swap
          // real do guest), SnapshotLive so fase completa,
          // capturas novas e idade maxima do held exibido.
          const bool disp42c = rt42d_prev_drawing_ >= 0 &&
              fbp != rt42d_prev_disp_;
          const bool swap42c = rt42d_prev_drawing_ == 1 &&
              !drawing_phase;
          if (disp42c) {
            ++rt42d_disp_trans_;
            rt42d_last_disp_present_ = stats_.present_count;
          }
          if (swap42c) {
            ++rt42d_swap_trans_;
            // Correlacao: DISPFB mudou neste present ou no
            // imediatamente anterior ao drawing->complete.
            if (disp42c || (rt42d_last_disp_present_ != ~0ull &&
                stats_.present_count - rt42d_last_disp_present_ <= 1))
              ++rt42d_corr_trans_;
          }
          if (pmode23 == GpuDirectPresentMode::SnapshotLive) {
            if (drawing_phase && !rt43_recapture_this)
              ++rt42d_snap_drawing_;  // rt43 recap nao e parcial
            else if (!drawing_phase) ++rt42d_snap_complete_;
            if (snap_state27 == 1) {
              ++rt42d_new_captures_;
              if (!drawing_phase) ++rt42d_new_complete_;
            }
          }
          if (held_gate_.valid) {
            const uint64_t age42c = gpu_held_age_presents(
                stats_.present_count, held_gate_.snap_present);
            if (age42c > rt42d_held_age_max_)
              rt42d_held_age_max_ = age42c;
            if (age42c > rt43_age_win_max_)
              rt43_age_win_max_ = age42c;
          }
          rt42d_prev_drawing_ = drawing_phase ? 1 : 0;
          rt42d_prev_disp_ = fbp;
        }
        if (prepared69 && !cb_ok) ++stats_.rt11_direct_cb_fail;
        if (cb_ok) {
          dirty_ = false;
          // rt19 furo 1: direct exibiu o frame atual; held/cache
          // do scanout CPU sao pre-direct e NUNCA podem voltar
          // (fallback exibia held velho/cache hit = piscando).
          if (present_gate_.note_direct_success()) {
            stats_.rt19_held_inv = present_gate_.held_invalidated;
            stats_.rt19_cache_inv = present_gate_.cache_invalidated;
            // rt20: NAO apaga held_frame_ -- vira guard stale
            // p/ fallback incompleto (log 03b0: apagar deixou
            // scanout meio-desenho ir pra tela, cenario some).
            // Cache continua invalidado; held stale nunca e
            // frame normal, so guard (held_guard_usable).
          }
          // rt20 revisao: idade do guard avanca tambem em
          // direct -- teto <=12 e tempo, nao usos; held de
          // outra cena expira mesmo em era longa de direct.
          if (!held_frame_.empty()) ++held_age_;
          note_source(GpuPresentSource::Direct);  // rt21
          if (pmode23 == GpuDirectPresentMode::SnapshotLive) {
            // rt23b (bloqueio GPT): so arma held se o sink
            // confirmou a copia; skip invalida gate antigo.
            if (snap_state27 == 1) {
              rt69_repeat_streak_ = 0;  // autoridade renovada
              held_gate_.note_snapshot(stats_.present_count,
                                       choice.fbp, choice.fbw,
                                       choice.psm, int(w), int(h));
              if (!drawing_phase) ++rt56d_renew_complete_;
              rt43_snap_content_ = content_seq_;
              rt43_snap_vsync_ = stats_.vsync_count;
              rt43_snap_disp_ = fbp;
              rt43_snap_content_valid_ = true;
              // rt44: false_ok/true_ok SO aqui, pos
              // note_snapshot, cb_ok e snap_state27==1:
              // false=snapshot normal aceito, true=
              // recaptura aceita. Preto/invalido nao contam.
              const GpuRt43fAccepted rt44_accepted =
                  gpu_rt44_capture_accepted(
                      rt44_decision.kind, cb_ok, snap_state27);
              if (rt44_accepted.false_ok) ++rt44_false_ok_;
              if (rt44_accepted.true_ok) {
                ++rt44_true_ok_;
                ++rt43_recap_ok_;
                ++rt44_menu_recap_ok_;
              }
              ++stats_.rt23_snapshots;
            } else if (snap_state27 == 2) {
              // rt27b preto rejeitado: held velho segue, idade
              // nao renova (teto 3 limita o congelamento).
              ++stats_.rt27_snap_black;
              ++rt68_snap_inc_black_;  // rt68 pisca5
            } else {
              held_gate_.invalidate();
              ++stats_.rt23_snap_invalid;
              ++rt68_snap_inc_invalid_;  // rt68 pisca5
            }
          } else if (pmode23 == GpuDirectPresentMode::Held) {
            ++stats_.rt23_held_shown;
            const uint64_t age24 = gpu_held_age_presents(
                stats_.present_count, held_gate_.snap_present);
            stats_.rt24_held_age_sum += age24;
            if (age24 > stats_.rt24_held_age_max)
              stats_.rt24_held_age_max = age24;
          }
          if (choice.cand >= 0) ++stats_.direct_frame;
          stats_.last_presented_fbp = choice.fbp;
          stats_.last_presented_psm = choice.psm;
          if (stats_.present_count <= 3 ||
              (stats_.present_count % 30u) == 0) {
            char dl[896];
            std::snprintf(dl, sizeof(dl),
              "GS-DIRECT rt11 present=%llu disp_fbp=%u disp_psm=%u fbp=%u fbw=%u psm=%u cand=%d w=%u h=%u direct_frame=%llu direct_skip_z=%llu direct_skip_incomplete=%llu div=%llu submit_prims=%llu replay=%llu rt19_inv=%llu/%llu rt21=%llu/%llu/%llu/%llu/%llu/%llu/%llu\n",
              (unsigned long long)stats_.present_count, fbp, psm,
              choice.fbp, choice.fbw, choice.psm, choice.cand, w, h,
              (unsigned long long)stats_.direct_frame,
              (unsigned long long)stats_.direct_skip_z,
              (unsigned long long)stats_.direct_skip_incomplete,
              (unsigned long long)core_.stats().gpu_diverted_tris,
              (unsigned long long)core_.stats().gpu_submit_tier_prims[3],
              (unsigned long long)core_.stats().gpu_fallback_tris,
              (unsigned long long)stats_.rt19_held_inv,
              (unsigned long long)stats_.rt19_cache_inv,
              (unsigned long long)stats_.rt21_switches,
              (unsigned long long)stats_.rt21_to_direct,
              (unsigned long long)stats_.rt21_to_non_direct,
              (unsigned long long)stats_.rt21_direct_gated,
              (unsigned long long)stats_.rt21_parity_frame,
              (unsigned long long)stats_.rt21_suspect_not_adopted,
              (unsigned long long)stats_.rt21_held_guard_shown);
#ifdef UR_NOVO_HAS_LOG
            urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, dl);
            if (gpu_sink_owned_) { char gsl[6144];  // rt16: cauda rt16_* nao trunca;
              if (gpu_sink_owned_->format_stats(gsl, sizeof(gsl)) > 0)
                urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, gsl); }
#else
            std::fprintf(stderr, "%s", dl);
#endif
          }
          // rt72: direct provado neste present: copia140 pode
          // pular no proximo frame (combate sem custo CPU).
          core_.set_copy140_skip_allowed(true);
          PresentationFrame frame;
          frame.width = w; frame.height = h;
          frame.displayFbp = fbp; frame.sourceFbp = choice.fbp;
          frame.usedPreferred = request.hasPreferredSource;
          frame.gpuPresented = true;
          frame.newContent = rt68_unique_candidate;
          frame.contentSeq = content_seq_;
          return frame;
        }
        ++stats_.direct_skip_incomplete;  // epoch ausente/invalido
      }
    }
    // rt11: GS-DIRECT tambem no fallback (30 presents): sem isso
    // direct_frame=0 nao dizia onde caia (log 77lx).
    if ((stats_.present_count % 30u) == 0) {
      char dl[896];
      std::snprintf(dl, sizeof(dl),
        "GS-DIRECT rt11 fallback present=%llu disp_fbp=%u disp_psm=%u frame0=%u/%u frame1=%u/%u zbp=%u/%u direct_frame=%llu attempt=%llu none=%llu prepare_fail=%llu cb_fail=%llu no_cb=%llu skip_z=%llu skip_incomplete=%llu rt21=%llu/%llu/%llu/%llu/%llu/%llu/%llu\n",
        (unsigned long long)stats_.present_count, fbp, psm,
        core_.active_fbp(0), core_.active_psm(0),
        core_.active_fbp(1), core_.active_psm(1),
        core_.active_zbp(0), core_.active_zbp(1),
        (unsigned long long)stats_.direct_frame,
        (unsigned long long)stats_.rt11_direct_attempt,
        (unsigned long long)stats_.rt11_direct_none,
        (unsigned long long)stats_.rt11_direct_prepare_fail,
        (unsigned long long)stats_.rt11_direct_cb_fail,
        (unsigned long long)stats_.rt11_direct_no_cb,
        (unsigned long long)stats_.direct_skip_z,
        (unsigned long long)stats_.direct_skip_incomplete,
        (unsigned long long)stats_.rt21_switches,
        (unsigned long long)stats_.rt21_to_direct,
        (unsigned long long)stats_.rt21_to_non_direct,
        (unsigned long long)stats_.rt21_direct_gated,
        (unsigned long long)stats_.rt21_parity_frame,
        (unsigned long long)stats_.rt21_suspect_not_adopted,
        (unsigned long long)stats_.rt21_held_guard_shown);
#ifdef UR_NOVO_HAS_LOG
      urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, dl);
#else
      std::fprintf(stderr, "%s", dl);
#endif
    }
    // rt23+rt31: present nao-direct consome a graca do held
    // (1 isolado mantem; 2o consecutivo invalida, cena pode
    // ter mudado no fallback; proximo completo re-snapshot).
    if (held_gate_.valid) {
      if (held_gate_.note_nondirect()) ++stats_.rt32_held_grace;
      else ++stats_.rt32_held_grace_inv;
    } else {
      held_gate_.note_nondirect();
    }
    // Fallback: materializa RT na VRAM e scanout CPU (ordem).
    // rt69 teto/bootstrap: so sem autoridade residente ou
    // prepare impossivel; contado p/ gate seed+rb.
    ++rt69_cpu_fallback_;
    core_.flush_gpu_batch(GpuFlushReason::Materialize);
    core_.flush_pending_copy();
    { // log so em transicao de tupla (sem sonda periodica)
      const uint64_t key = eff_dispfb ^ (display << 1) ^ (uint64_t(w) << 40) ^ (uint64_t(forced_ct32) << 60);  // sem tex0: mudava todo present (log/IO por present na fila)
      if (key != last_scanout_key_) { last_scanout_key_ = key;
        char line[1024]; std::snprintf(line, sizeof(line), "GS-SCANOUT present=%llu frame_fbp=%u frame_fbp1=%u frame_psm=%u z_psm=0x%x tex_psm=0x%x skipped=%llu skip_mask=0x%x skip_tme=%llu skip_abe=%llu skip_psm=%llu skip_fbmsk=%llu skip_prim=%llu skip_fge=%llu skip_aa1=%llu skip_depth=%llu skip_test=%llu fbp=%u fbw=%u raw_fbw=%u psm=%u dbx=%u dby=%u w=%u h=%u stride=%u forced_ct32=%d fb0_fallback=%d pmode=0x%llx dispfb=0x%llx display=0x%llx tex0_1=0x%llx tex0_2=0x%llx prims=%llu cache_hits=%llu reused=%llu qwords_fed=%llu flushes=%llu band_jobs=%llu band_px=%llu band_worker=%llu band_caller=%llu direct_px=%llu generic_px=%llu drej=%llu/%llu/%llu/%llu\n",
          (unsigned long long)stats_.present_count, core_.active_fbp(0), core_.active_fbp(1),
          core_.stats().last_frame_psm, core_.stats().last_z_psm, core_.stats().last_tex_psm,
          (unsigned long long)core_.stats().unsupported_prims, core_.stats().last_skip_mask,
          (unsigned long long)core_.stats().skipped_by_reason[0],
          (unsigned long long)core_.stats().skipped_by_reason[1],
          (unsigned long long)core_.stats().skipped_by_reason[2],
          (unsigned long long)core_.stats().skipped_by_reason[3],
          (unsigned long long)core_.stats().skipped_by_reason[4],
          (unsigned long long)core_.stats().skipped_by_reason[5],
          (unsigned long long)core_.stats().skipped_by_reason[6],
          (unsigned long long)core_.stats().skipped_by_reason[10],
          (unsigned long long)core_.stats().skipped_by_reason[11],
          fbp, fbw, raw_fbw, psm, dbx, dby, w, h, fbw*64u, int(forced_ct32), int(used_fb0_fallback),
          (unsigned long long)pmode, (unsigned long long)eff_dispfb, (unsigned long long)display,
          (unsigned long long)core_.tex0_raw(0), (unsigned long long)core_.tex0_raw(1),
          (unsigned long long)core_.stats().prims, (unsigned long long)stats_.present_cache_hits, (unsigned long long)stats_.present_reused_scanout, (unsigned long long)stats_.raw_qwords_fed, (unsigned long long)stats_.raw_batch_flushes,
          (unsigned long long)core_.stats().band_jobs, (unsigned long long)core_.stats().band_px,
          (unsigned long long)core_.stats().band_worker, (unsigned long long)core_.stats().band_caller,
          (unsigned long long)core_.stats().direct_px, (unsigned long long)core_.stats().generic_px,
          (unsigned long long)core_.stats().direct_reject[0], (unsigned long long)core_.stats().direct_reject[1],
          (unsigned long long)core_.stats().direct_reject[2], (unsigned long long)core_.stats().direct_reject[3]);
#ifdef UR_NOVO_HAS_LOG
        urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, line);
#else
        std::fprintf(stderr, "%s\n", line);
#endif
      } }
    // E10D PresentCoalescer: sem escrita GIF nova e mesma tupla, reusa quadro.
    // Gemini: frame_fbp (ctx0/1) na chave — se o desenho muda de buffer sem
    // DISPFB mudar, o cache nao pode segurar o quadro preto antigo.
    const uint64_t cache_key = eff_dispfb ^ (display << 1) ^ (uint64_t(w) << 40) ^ (uint64_t(h) << 52) ^ pmode
        ^ (uint64_t(core_.active_fbp(0)) << 21) ^ (uint64_t(core_.active_fbp(1)) << 30)
        ^ (uint64_t(core_.active_psm(0)) << 12) ^ (uint64_t(core_.active_psm(1)) << 17);
    if (present_gate_.cache_hit(dirty_) && cache_key == cached_key_) {
      // rt56d (GPT): cache hit resolve a tentativa mas NAO e
      // cpu_ok (sem materializacao entregue); contador proprio.
      if (rt56d_cpu_fallback_pending_) {
        if (gpu_rt56d_cpu_delivery_ok(
                cached_rgba_.size(), cached_w_, cached_h_,
                cached_rgba_.size() * 4u))
          ++rt56d_cpu_fallback_cache_;
        else
          ++rt56d_cpu_fallback_fail_;
        rt56d_cpu_fallback_pending_ = false;
      }
      ++stats_.present_cache_hits;
      note_source(GpuPresentSource::Cache);  // rt21
      PresentationFrame frame;
      frame.width = cached_w_; frame.height = cached_h_;
      frame.displayFbp = cached_fbp_; frame.sourceFbp = cached_fbp_;
      frame.usedPreferred = request.hasPreferredSource;
      frame.gpuPresented = false; frame.newContent = false;
      frame.contentSeq = cached_seq_;
      const uint8_t* cb = reinterpret_cast<const uint8_t*>(cached_rgba_.data());
      frame.pixels.assign(cb, cb + cached_rgba_.size() * 4u);
      return frame;
    }
    // Copias do Present (fila 8/8): buffers membros reusados, sem
    // alloc+fill preto de 286k px a cada present (scanout sobrescreve
    // w*h inteiro; disp_is_z sem candidato preenche preto abaixo).
    std::vector<uint32_t>& rgba = present_rgba_;
    rgba.resize(static_cast<size_t>(w) * h);
    const DispFb disp{fbp, fbw, static_cast<int>(w), static_cast<int>(h), psm, dbx, dby};
    // opt fps: DISPFB==ZBP 16-bit e depth, nunca exibivel; nao gastar
    // scanout+scan nele (combate: todo present pagava 2 scanouts+2 scans).
    const bool disp_is_z_known=(psm==sw::PSMCT16||psm==sw::PSMCT16S)&&
        (fbp==core_.active_zbp(0)||fbp==core_.active_zbp(1));
    uint32_t disp_nz_b = 0, disp_max_b = 0;
    if (!disp_is_z_known)
      scanout_banded(disp, rgba, w, h, disp_nz_b, disp_max_b, 33u,
                     psm == sw::PSMCT16 || psm == sw::PSMCT16S);
    // Gemini: DISPFB praticamente preto (nz<=32) mas desenho existe em outro
    // buffer — prova no log Switch c5d34f3: frame_fbp=0 desenhando, DISPFB
    // 210/140, nz_pixels=20 com VRAM cheia. Candidatos: FRAME ctx0 e ctx1;
    // apresenta o de maior nz se superar o DISPFB. Diagnostico declarado:
    // presented_fbp no GS-NZ mostra qual buffer foi pra tela.
    uint32_t presented_fbp = fbp, presented_psm = psm;
    // nz/max vieram fundidos no scanout bandado. disp_nz capado em
    // 33 como antes (so decide <=32 e best_nz inicial).
    uint32_t disp_nz = std::min(disp_nz_b, 33u), disp_max = disp_max_b;
    // 21/12/2026 titulo/NAME ENTRY cinza lavado+listras: DISPFB=140/CT16S
    // e o ZBUF (zbp=140, Z16S alias CT16S), nao o frame CT32 fbp=0 que o
    // jogo desenha (GS-NZ-BUF: disp max_rgb=136 cinza, frame0 max=255).
    // Snapshot privilegiado velho/backlog aponta pro depth; exibir depth
    // como cor = cinza 128 + linhas pretas a cada pagina (64px).
    // Se DISPFB == ZBP ativo em PSM 16-bit, trata como nao-exibivel e
    // apresenta o FRAME candidato de maior max_rgb.
    const bool disp_is_z = disp_is_z_known || ((psm == sw::PSMCT16 || psm == sw::PSMCT16S) &&
        disp_max <= 200u); // combate: copia 140 max sobe com HUD, frame0 max255
    // rt21 paridade FRAME: disp16 (copia 140) com zbp!=140 e
    // max>200 escapava da busca de candidato e o fallback
    // mostrava a copia parcial que o direct nunca mostra.
    const bool disp16_parity = gpu_fallback_disp16_parity(psm);
    // Vitoria por paridade (>1000 nz) so contra copia com
    // conteudo; disp vazio mantem a regra antiga (maior nz).
    const bool parity_win = disp_is_z ||
        (disp16_parity && disp_nz > 32u);
    if (disp_nz <= 32u || disp_is_z || disp16_parity) {
      uint32_t best_nz = disp_nz;
      uint32_t best_max = disp_max; // vencedor atual; candidato novo precisa superar ELE, nao o DISPFB
      // So FRAME ctx0/1. Fixos 0/210 removidos 21/12/2026: 210/CT24 tem
      // wr210=0 (nunca desenhado) mas scanout reinterpretado da VRAM da
      // nz total + max alto = clear vermelho vencendo o frame real no
      // Eden (presented_fbp=210, tela vermelha logo->titulo). FRAME real
      // e sempre fbp0/CT32 nas fases logo/filme/titulo/name entry.
      // 21/12/2026 (GPT: FRAME140=ZBP alias, verificar ZTE/ZMSK): na fase
      // de copia ctx1, FRAME ctx0/1 == 140/CT16S == DISPFB == ZBP; nenhum
      // candidato FRAME sobra e o depth cinza listrado ia pra tela
      // (eden-menu3 frame-t824). O frame real desenhado e 0/CT32
      // (wr0>>0, GS-NZ-BUF fixed0 max=248). Candidato fixo SO 0/CT32 e
      // SO quando disp_is_z; 210 continua fora (lixo vermelho).
      const uint32_t cand_fbp[3] = {core_.active_fbp(0), core_.active_fbp(1), 0u};
      const uint32_t cand_psm[3] = {core_.active_psm(0), core_.active_psm(1), sw::PSMCT32};
      const uint32_t cand_fbw[3] = {core_.active_fbw(0), core_.active_fbw(1), fbw};
      for (int ctx = 0; ctx < 3; ++ctx) {
        // Gemini boot present=3: DISPFB preto no boot tambem pode
        // apresentar o FRAME0 real (vence por nz, nao sobrescreve).
        if (ctx == 2 && !disp_is_z && disp_nz > 32u) continue;
        const uint32_t cfbp = cand_fbp[ctx];
        const uint32_t cpsm = cand_psm[ctx];
        if (!scanout_psm_supported(cpsm)) continue;
        if (cfbp == fbp && cpsm == psm) continue;
        if ((cpsm == sw::PSMCT16 || cpsm == sw::PSMCT16S) &&
            (cfbp == core_.active_zbp(0) || cfbp == core_.active_zbp(1))) continue; // depth nunca e frame
        // rt21: paridade disp16 so aceita FRAME CT32/CT24
        // (mesmo criterio do direct); outro 16-bit nao prova cena.
        if (disp16_parity && !disp_is_z &&
            (cpsm == sw::PSMCT16 || cpsm == sw::PSMCT16S)) continue;
        const DispFb cand{cfbp, cand_fbw[ctx], static_cast<int>(w), static_cast<int>(h), cpsm, 0, 0};
        std::vector<uint32_t>& tmp = present_tmp_;
        tmp.resize(rgba.size());
        uint32_t cnz = 0; uint32_t cmax = 0;
        scanout_banded(cand, tmp, w, h, cnz, cmax,
                       parity_win ? 1001u
                                                    : 0xFFFFFFFFu,
                       false);
        // depth cinza tem nz alto mas max baixo; frame real vence por max.
        // 21/12/2026 Eden e747b7d: comparar cmax com disp_max deixava o
        // ultimo candidato (fixo 210/CT24, clear vermelho) sobrescrever o
        // FRAME 0/CT32 ja escolhido (presented_fbp=210, tela vermelha).
        // Agora precisa superar best_max; empate mantem o anterior
        // (FRAME ctx tem prioridade sobre fixo).
        // DISPFB==ZBP: depth nunca e exibivel; FRAME vence sempre que tem
        // conteudo (fade-in do titulo: frame max < depth max 136 e a
        // comparacao por max apresentava o cinza listrado no Eden).
        if (parity_win ? (cnz > 1000u && presented_fbp == fbp)
                       : (cnz > best_nz)) {
          best_nz = cnz; best_max = cmax; rgba.swap(tmp);
          presented_fbp = cfbp; presented_psm = cpsm;
          // rt21: FRAME venceu a copia 16-bit por paridade.
          if (disp16_parity && !disp_is_z && disp_nz > 32u)
            ++stats_.rt21_parity_frame;
          if (parity_win) break; // primeiro FRAME com conteudo vence
        }
      }
      if (presented_fbp != fbp || presented_psm != psm) ++stats_.present_frame_fallbacks;
      else if (disp_is_z_known) std::fill(rgba.begin(), rgba.end(), 0xFF000000u);
    }
    // Gemini: segurar FRAME0 completo. O guest desenha o frame em 0/CT32
    // (fase FRAME=0) e depois copia p/ 140/CT16S (fase FRAME=140); com o
    // raster lento o Present caia no meio do desenho e mostrava NAME
    // ENTRY sem letras/quadrados pretos (eden-gpt frame-t2004). Snapshot
    // so renova na fase de copia (frame completo) ou no boot
    // (present<=3); durante o desenho segura o ultimo completo. Present
    // preto (nz<=32) tambem segura o ultimo bom em vez de piscar.
    const std::vector<uint32_t>* out = &rgba;
    bool rt68_fresh_scanout = false;
    bool frame_suspect = false;  // rt21: nunca adota held/cache
    {
      // rt21: guard vale p/ QUALQUER fonte do fallback (antes
      // so FRAME0/CT32; copia 140 parcial e FRAME 210/CT24
      // passavam sem guard e iam p/ cache). Held segue sendo
      // snapshot FRAME0/CT32: so frame0 renova o held.
      const bool is_frame0 = presented_fbp == 0u &&
                             presented_psm == sw::PSMCT32;
      const bool copy_phase = fbp == 0u ||
          (core_.active_fbp(0) != 0u && core_.active_fbp(1) != 0u);
      bool gray_uniform=false, black_uniform=false;
      bool held_has_content=false, content_collapsed=false;
      const bool held_ok = present_gate_.held_guard_usable() &&
          held_frame_.size() == rgba.size() &&
          held_w_ == w && held_h_ == h;
      {  // amostra sempre: suspeito nem no boot adota
        size_t gray=0, black=0, held_nz=0, rgba_nz=0, tot=0;
        const bool held_same = held_frame_.size() == rgba.size();
        for (size_t i=0;i<rgba.size();i+=16){ ++tot;
          if(rgba[i]==0xFF808080u) ++gray;
          if((rgba[i]&0x00FFFFFFu)==0) ++black;
          else ++rgba_nz;
          if(held_same && (held_frame_[i]&0x00FFFFFFu)) ++held_nz; }
        gray_uniform = gray*2>tot;
        black_uniform = black*10>tot*9;
        held_has_content = held_same && held_nz*10>tot;
        content_collapsed = gpu_held_content_collapsed(
            held_ok, held_has_content, held_nz, rgba_nz, held_age_);
        // Suspeito p/ adocao nao expira com o guard: apos o
        // teto 12 a cena nova aparece, mas nao envenena
        // held/cache (rt21 furo 3).
        frame_suspect = gpu_frame_suspect(
            gray_uniform, black_uniform, held_has_content,
            held_nz, rgba_nz,
            disp_nz <= 32u && presented_fbp == fbp &&
                presented_psm == psm).any();
      }
      // Guard de exibicao (teto 12): cinza/preto/colapso/vazio
      // segura o held completo; sticky pos-direct: copia
      // 16-bit sem FRAME vencedor nao arranca a tela do guard
      // stale que o direct deixou (histerese de fonte).
      const bool sticky_disp16 = present_gate_.held_stale_guard() &&
          gpu_fallback_disp16_parity(presented_psm);
      const bool guard_show = held_ok && held_age_ <= 12u &&
          ((gray_uniform) || content_collapsed ||
           (black_uniform && held_has_content) ||
           (disp_nz <= 32u && presented_fbp == fbp) ||
           sticky_disp16);
      if (guard_show) {
        out = &held_frame_; ++held_age_;
        ++stats_.rt21_held_guard_shown;
        presented_fbp = 0u; presented_psm = sw::PSMCT32;
      } else if (is_frame0 && gpu_held_adopt_ok(
                     frame_suspect, copy_phase,
                     stats_.present_count,
                     held_frame_.size() != rgba.size(),
                     held_age_)) {
        held_frame_.swap(rgba); out = &held_frame_;
        rt68_fresh_scanout = true;  // adotado completo fresco
        held_w_ = w; held_h_ = h; held_age_ = 0;
        present_gate_.note_cpu_held();
      } else if (is_frame0 && present_gate_.held_usable() &&
                 held_frame_.size() == rgba.size() &&
                 held_w_ == w && held_h_ == h && held_age_ <= 6u &&
                 !copy_phase && stats_.present_count > 3u) {
        // Fase de desenho: segura o ultimo completo (regra
        // antiga), held fresco de scanout CPU apenas.
        out = &held_frame_; ++held_age_;
      } else {
        out = &rgba;
        rt68_fresh_scanout = copy_phase;
        if (!held_frame_.empty()) ++held_age_;  // guard envelhece
      }
      if (frame_suspect) ++stats_.rt21_suspect_not_adopted;
    }
    stats_.last_presented_fbp = presented_fbp;
    stats_.last_presented_psm = presented_psm;
    const bool diag_now = nz_log_enabled_ && (stats_.present_count <= 3 || (stats_.present_count % 30u) == 0);
    if (diag_now) { // diag leve: scan VRAM/buffers a cada 30 presents, nao todo present
      uint32_t nz_px = 0; for (uint32_t px : *out) if (px & 0x00FFFFFFu) ++nz_px;
      uint32_t nz_vram = 0; const uint32_t* vd = vram_.data();
      for (size_t i = 0; i < kVramWords; ++i) if (vd[i]) ++nz_vram;
      stats_.last_nz_pixels = nz_px; stats_.last_nz_vram_words = nz_vram; ++stats_.nz_log_lines;
      char line[768]; std::snprintf(line, sizeof(line),
        "GS-NZ present=%llu frame_fbp=%u frame_fbp1=%u frame_psm=%u zbp=%u/%u zte=%d/%d zmsk=%d/%d z_psm=0x%x tex_psm=0x%x fbp=%u psm=%u presented_fbp=%u presented_psm=%u disp_nz=%u fallbacks=%llu w=%u h=%u nz_pixels=%u/%zu nz_vram_words=%u prims=%llu unsupported=%llu mask=0x%x skip_psm=%llu skip_depth=%llu skip_tme=%llu\n",
        (unsigned long long)stats_.present_count, core_.active_fbp(0), core_.active_fbp(1),
        core_.stats().last_frame_psm, core_.active_zbp(0), core_.active_zbp(1), int(core_.active_zte(0)), int(core_.active_zte(1)), int(core_.active_zmsk(0)), int(core_.active_zmsk(1)), core_.stats().last_z_psm, core_.stats().last_tex_psm, fbp, psm,
        presented_fbp, presented_psm, disp_nz, (unsigned long long)stats_.present_frame_fallbacks, w, h,
        nz_px, out->size(), nz_vram, (unsigned long long)core_.stats().prims,
        (unsigned long long)core_.stats().unsupported_prims, core_.stats().unsupported_mask,
        (unsigned long long)core_.stats().skipped_by_reason[2],
        (unsigned long long)core_.stats().skipped_by_reason[10],
        (unsigned long long)core_.stats().skipped_by_reason[0]);
#ifdef UR_NOVO_HAS_LOG
      urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, line);
#else
      std::fprintf(stderr, "%s", line);
#endif
      { const auto& pc=core_.stats().pipe; char pl[1792]; std::snprintf(pl,sizeof(pl),
        "GS-PIPE present=%llu writes=%llu rgb_nz=%llu fast=%llu fast_rgb_nz=%llu atest_rej=%llu z_rej=%llu fbmsk_px=%llu blend=%llu wr0=%llu wr140=%llu wr210=%llu wr_other=%llu sprite_fast=%llu xfers=%llu zero_skip=%llu copy140_skip=%llu timg_ms=%llu ttri_ms=%llu tspr_ms=%llu txloc_ms=%llu tfeed_ms=%llu spr_px=%llu sprd_px=%llu sprband=%llu xfer_px=%llu pal_rebuilds=%llu dedup_px=%llu linear_px=%llu rej0_ct=%llu rej0_nocl=%llu sprgen_px=%llu lin_rej=%llu/%llu/%llu/%llu/%llu/%llu sprbig_dst=%llu/%llu/%llu/%llu sprbig_src=%llu/%llu/%llu dead_copy=%llu const_fill=%llu dead_rej=%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu lin_gate=%llu/%llu/%llu/%llu/%llu defer_drop=%llu defer_flush=%llu tri_direct=%llu tri_generic=%llu band_w=%llu band_c=%llu prims=%llu xfer_band=%llu fast_direct=%llu iip_const=%llu tri_iip=%llu tri_palraw=%llu tri_blendid=%llu tri_atest=%llu tri_ct=%llu tri_tfx=%llu/%llu/%llu/%llu rt72_copy140_exec=%llu\n",
        (unsigned long long)stats_.present_count,(unsigned long long)pc.writes,(unsigned long long)pc.writes_rgb_nz,
        (unsigned long long)pc.fast_writes,(unsigned long long)pc.fast_rgb_nz,(unsigned long long)pc.atest_reject,
        (unsigned long long)pc.z_reject,(unsigned long long)pc.fbmsk_px,(unsigned long long)pc.blend_px,
        (unsigned long long)pc.wr_fbp[0],(unsigned long long)pc.wr_fbp[1],(unsigned long long)pc.wr_fbp[2],(unsigned long long)pc.wr_fbp[3],
        (unsigned long long)core_.stats().sprite_fast_paths,(unsigned long long)core_.stats().xfers,
        (unsigned long long)pc.zero_skip,(unsigned long long)pc.copy140_skip,
        (unsigned long long)(core_.stats().t_image_us/1000),(unsigned long long)(core_.stats().t_tri_us/1000),
        (unsigned long long)(core_.stats().t_sprite_us/1000),(unsigned long long)(core_.stats().t_xloc_us/1000),
        (unsigned long long)(core_.stats().t_feed_us/1000),(unsigned long long)core_.stats().sprite_px,
        (unsigned long long)core_.stats().sprite_direct_px,(unsigned long long)core_.stats().sprite_band_jobs,
        (unsigned long long)core_.stats().xfer_px,(unsigned long long)core_.stats().pal_rebuilds,(unsigned long long)core_.stats().dedup_skip_px,(unsigned long long)core_.stats().linear_copy_px,(unsigned long long)core_.stats().rej0_ct,(unsigned long long)core_.stats().rej0_nocl,(unsigned long long)core_.stats().spr_generic_px,(unsigned long long)core_.stats().lin_rej[0],(unsigned long long)core_.stats().lin_rej[1],(unsigned long long)core_.stats().lin_rej[2],(unsigned long long)core_.stats().lin_rej[3],(unsigned long long)core_.stats().lin_rej[4],(unsigned long long)core_.stats().lin_rej[5],(unsigned long long)core_.stats().spr_big_dst[0],(unsigned long long)core_.stats().spr_big_dst[1],(unsigned long long)core_.stats().spr_big_dst[2],(unsigned long long)core_.stats().spr_big_dst[3],(unsigned long long)core_.stats().spr_big_src[0],(unsigned long long)core_.stats().spr_big_src[1],(unsigned long long)core_.stats().spr_big_src[2],(unsigned long long)core_.stats().dead_copy_px,(unsigned long long)core_.stats().const_fill_px,(unsigned long long)core_.stats().dead_rej[0],(unsigned long long)core_.stats().dead_rej[1],(unsigned long long)core_.stats().dead_rej[2],(unsigned long long)core_.stats().dead_rej[3],(unsigned long long)core_.stats().dead_rej[4],(unsigned long long)core_.stats().dead_rej[5],(unsigned long long)core_.stats().dead_rej[6],(unsigned long long)core_.stats().dead_rej[7],(unsigned long long)core_.stats().dead_rej[8],(unsigned long long)core_.stats().lin_gate[0],(unsigned long long)core_.stats().lin_gate[1],(unsigned long long)core_.stats().lin_gate[2],(unsigned long long)core_.stats().lin_gate[3],(unsigned long long)core_.stats().lin_gate[4],(unsigned long long)core_.stats().defer_drop_px,(unsigned long long)core_.stats().defer_flush_px,(unsigned long long)core_.stats().direct_px,(unsigned long long)core_.stats().generic_px,(unsigned long long)core_.stats().band_worker,(unsigned long long)core_.stats().band_caller,(unsigned long long)core_.stats().prims,(unsigned long long)core_.stats().xfer_band_px,(unsigned long long)core_.stats().fast_direct_px,(unsigned long long)core_.stats().iip_const_tri,(unsigned long long)core_.stats().tri_px_iip,(unsigned long long)core_.stats().tri_px_palraw,(unsigned long long)core_.stats().tri_px_blendid,(unsigned long long)core_.stats().tri_px_atest,(unsigned long long)core_.stats().tri_px_ct,(unsigned long long)core_.stats().tri_px_tfx[0],(unsigned long long)core_.stats().tri_px_tfx[1],(unsigned long long)core_.stats().tri_px_tfx[2],(unsigned long long)core_.stats().tri_px_tfx[3],(unsigned long long)pc.rt72_copy140_exec);
#ifdef UR_NOVO_HAS_LOG
        urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, pl);
#else
        std::fprintf(stderr, "%s", pl);
#endif
      }
      { const auto& fs=core_.stats(); char fl[512]; std::snprintf(fl,sizeof(fl),
        "GS-FINE present=%llu tri_setup=%llu tri_setup_rej=%llu tri_bbox=%llu tri_cov=%llu tri_zt=%llu tri_zrej=%llu tri_arej=%llu tri_shaded=%llu tri_written=%llu tri_blend=%llu spr_try=%llu spr_written=%llu tri_sat_rej=%llu\n",
        (unsigned long long)stats_.present_count,(unsigned long long)fs.tri_setup,
        (unsigned long long)fs.tri_setup_rej,(unsigned long long)(fs.direct_px+fs.generic_px),
        (unsigned long long)fs.tri_cov,(unsigned long long)fs.tri_zt,
        (unsigned long long)fs.tri_zrej,(unsigned long long)fs.tri_arej,
        (unsigned long long)fs.tri_shaded,(unsigned long long)fs.tri_written,
        (unsigned long long)fs.tri_blend,(unsigned long long)fs.spr_try,
        (unsigned long long)fs.spr_written,(unsigned long long)fs.tri_sat_rej);
#ifdef UR_NOVO_HAS_LOG
        urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, fl);
#else
        std::fprintf(stderr, "%s", fl);
#endif
      }
      { // Passo2 tiers: survey familias/subfamilias GS->GPU + tiers
        // T1 opaco / T2 sprite / T3 tri tex+blend+fog. bbox_px =
        // proxy de custo (bbox clipado scissor; sprite cobertura).
        // Flags sempre explicitas: OFF / ON_NO_SINK / ON por tier
        // (fallback nunca silencioso).
        const auto& gs2=core_.stats(); const auto& sv=gs2.survey;
        auto flag_str=[&](bool on){ return !on ? "OFF"
            : core_.gpu_sink_present() ? "ON" : "ON_NO_SINK"; };
        char svl[2048]; std::snprintf(svl,sizeof(svl),
          "GS-SURVEY present=%llu gs_gpu_survey=%s gs_gpu_opaque_tri=%s gs_gpu_sprite=%s gs_gpu_texblend_tri=%s classify=%llu classify_us=%llu elig=%llu/%llu elig_noz=%llu/%llu tier1=%llu/%llu tier2=%llu/%llu tier3=%llu/%llu tier0=%llu/%llu opflat=%llu/%llu opiip=%llu/%llu optexidx=%llu/%llu optexct=%llu/%llu blendtri=%llu/%llu atesttri=%llu/%llu sprconst=%llu/%llu sprtexop=%llu/%llu sprother=%llu/%llu ptline=%llu/%llu other=%llu/%llu runs=%llu max_run=%llu run_ge8=%llu run_ge32=%llu run_px_ge8=%llu diverted=%llu/%llu div_tier=%llu/%llu/%llu submit=%llu/%llu fallback_replay=%llu/%llu replay_tier=%llu/%llu/%llu flag_off=%llu flag_off_tier=%llu/%llu/%llu no_sink=%llu strict=%llu flush_state=%llu flush_cpuprim=%llu flush_xfer=%llu flush_mat=%llu flush_full=%llu const_cpu=%llu\n",
          (unsigned long long)stats_.present_count,
          core_.gpu_survey_enabled() ? "ON" : "OFF",
          flag_str(core_.gpu_opaque_tri_enabled()),
          flag_str(core_.gpu_sprite_enabled()),
          flag_str(core_.gpu_texblend_tri_enabled()),
          (unsigned long long)sv.classify_calls,
          (unsigned long long)sv.classify_us_sampled,
          (unsigned long long)sv.eligible_prims,
          (unsigned long long)sv.eligible_bbox_px,
          (unsigned long long)sv.eligible_noz_prims,
          (unsigned long long)sv.eligible_noz_bbox_px,
          (unsigned long long)sv.tier_prims[1],(unsigned long long)sv.tier_bbox_px[1],
          (unsigned long long)sv.tier_prims[2],(unsigned long long)sv.tier_bbox_px[2],
          (unsigned long long)sv.tier_prims[3],(unsigned long long)sv.tier_bbox_px[3],
          (unsigned long long)sv.tier_prims[0],(unsigned long long)sv.tier_bbox_px[0],
          (unsigned long long)sv.fam_prims[0],(unsigned long long)sv.fam_bbox_px[0],
          (unsigned long long)sv.fam_prims[1],(unsigned long long)sv.fam_bbox_px[1],
          (unsigned long long)sv.fam_prims[2],(unsigned long long)sv.fam_bbox_px[2],
          (unsigned long long)sv.fam_prims[3],(unsigned long long)sv.fam_bbox_px[3],
          (unsigned long long)sv.fam_prims[4],(unsigned long long)sv.fam_bbox_px[4],
          (unsigned long long)sv.fam_prims[5],(unsigned long long)sv.fam_bbox_px[5],
          (unsigned long long)sv.fam_prims[6],(unsigned long long)sv.fam_bbox_px[6],
          (unsigned long long)sv.fam_prims[7],(unsigned long long)sv.fam_bbox_px[7],
          (unsigned long long)sv.fam_prims[8],(unsigned long long)sv.fam_bbox_px[8],
          (unsigned long long)sv.fam_prims[9],(unsigned long long)sv.fam_bbox_px[9],
          (unsigned long long)sv.fam_prims[10],(unsigned long long)sv.fam_bbox_px[10],
          (unsigned long long)sv.runs,(unsigned long long)sv.max_run,
          (unsigned long long)sv.run_prims_ge8,
          (unsigned long long)sv.run_prims_ge32,
          (unsigned long long)sv.run_bbox_px_ge8,
          (unsigned long long)gs2.gpu_diverted_tris,
          (unsigned long long)gs2.gpu_diverted_bbox_px,
          (unsigned long long)gs2.gpu_tier_diverted[1],
          (unsigned long long)gs2.gpu_tier_diverted[2],
          (unsigned long long)gs2.gpu_tier_diverted[3],
          (unsigned long long)gs2.gpu_submit_calls,
          (unsigned long long)gs2.gpu_submit_tris,
          (unsigned long long)gs2.gpu_fallback_replays,
          (unsigned long long)gs2.gpu_fallback_tris,
          (unsigned long long)gs2.gpu_tier_replay[1],
          (unsigned long long)gs2.gpu_tier_replay[2],
          (unsigned long long)gs2.gpu_tier_replay[3],
          (unsigned long long)gs2.gpu_flag_off_tris,
          (unsigned long long)gs2.gpu_tier_flag_off[1],
          (unsigned long long)gs2.gpu_tier_flag_off[2],
          (unsigned long long)gs2.gpu_tier_flag_off[3],
          (unsigned long long)gs2.gpu_no_sink_tris,
          (unsigned long long)gs2.gpu_strict_tris,
          (unsigned long long)gs2.gpu_flush[0],
          (unsigned long long)gs2.gpu_flush[1],
          (unsigned long long)gs2.gpu_flush[2],
          (unsigned long long)gs2.gpu_flush[3],
          (unsigned long long)gs2.gpu_flush[4],
          (unsigned long long)gs2.gpu_const_sprite_cpu);
#ifdef UR_NOVO_HAS_LOG
        urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, svl);
#else
        std::fprintf(stderr, "%s", svl);
#endif
        { // P0 encaminhamento: family/eligible/diverted/submit/
          // replay por tier, sempre (survey OFF nao zera mais).
          char fwl[1536]; std::snprintf(fwl,sizeof(fwl),
            "GS-FWD rt14 present=%llu fam_opflat=%llu fam_opiip=%llu fam_texidx=%llu fam_texct=%llu fam_blend=%llu fam_atest=%llu fam_sprconst=%llu fam_sprtex=%llu fam_sprother=%llu elig_tier=%llu/%llu/%llu div_tier=%llu/%llu/%llu submit_tier=%llu/%llu/%llu submit_prims=%llu/%llu/%llu replay_tier=%llu/%llu/%llu flag_off_tier=%llu/%llu/%llu const_cpu=%llu rej_blendeq=%llu rej_texfmt=%llu rej_feedback=%llu rej_clut=%llu rej_state=%llu rej_fpsm=%llu rej_z=%llu rt12_texfmt_unknown=%llu rt12_texfmt_odd_tbw=%llu rt14_dual_cpu=%llu rt14_clut_mat=%llu/%llu rt70_dual_exact=%llu rt75_sprite_dual_cpu=%llu\n",
            (unsigned long long)stats_.present_count,
            (unsigned long long)gs2.gpu_family_prims[0],
            (unsigned long long)gs2.gpu_family_prims[1],
            (unsigned long long)gs2.gpu_family_prims[2],
            (unsigned long long)gs2.gpu_family_prims[3],
            (unsigned long long)gs2.gpu_family_prims[4],
            (unsigned long long)gs2.gpu_family_prims[5],
            (unsigned long long)gs2.gpu_family_prims[6],
            (unsigned long long)gs2.gpu_family_prims[7],
            (unsigned long long)gs2.gpu_family_prims[8],
            (unsigned long long)gs2.gpu_eligible_tier[1],
            (unsigned long long)gs2.gpu_eligible_tier[2],
            (unsigned long long)gs2.gpu_eligible_tier[3],
            (unsigned long long)gs2.gpu_tier_diverted[1],
            (unsigned long long)gs2.gpu_tier_diverted[2],
            (unsigned long long)gs2.gpu_tier_diverted[3],
            (unsigned long long)gs2.gpu_submit_tier[1],
            (unsigned long long)gs2.gpu_submit_tier[2],
            (unsigned long long)gs2.gpu_submit_tier[3],
            (unsigned long long)gs2.gpu_submit_tier_prims[1],
            (unsigned long long)gs2.gpu_submit_tier_prims[2],
            (unsigned long long)gs2.gpu_submit_tier_prims[3],
            (unsigned long long)gs2.gpu_tier_replay[1],
            (unsigned long long)gs2.gpu_tier_replay[2],
            (unsigned long long)gs2.gpu_tier_replay[3],
            (unsigned long long)gs2.gpu_tier_flag_off[1],
            (unsigned long long)gs2.gpu_tier_flag_off[2],
            (unsigned long long)gs2.gpu_tier_flag_off[3],
            (unsigned long long)gs2.gpu_const_sprite_cpu,
            (unsigned long long)gs2.gpu_reject_prims[3],
            (unsigned long long)gs2.gpu_reject_prims[2],
            (unsigned long long)gs2.gpu_reject_prims[12],
            (unsigned long long)gs2.gpu_reject_prims[13],
            (unsigned long long)gs2.gpu_reject_prims[14],
            (unsigned long long)gs2.gpu_reject_prims[10],
            (unsigned long long)gs2.gpu_reject_prims[11],
            (unsigned long long)gs2.gpu_texfmt_unknown,
            (unsigned long long)gs2.gpu_texfmt_odd_tbw,
            (unsigned long long)gs2.gpu_dual_cpu_prims,
            (unsigned long long)gs2.gpu_clut_mat_flush,
            (unsigned long long)gs2.gpu_clut_mat_skip,
            (unsigned long long)gs2.gpu_dual_exact_prims,
            (unsigned long long)gs2.gpu_rt75_sprite_dual_cpu);
#ifdef UR_NOVO_HAS_LOG
          urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, fwl);
#else
          std::fprintf(stderr, "%s", fwl);
#endif
        }
        // Recusa = o que impede T1-T3 (tri+sprite, bbox_px por bit).
        char rjl[1024]; std::snprintf(rjl,sizeof(rjl),
          "GS-SURVEY-REJ present=%llu bbox_px_por_recusa ptline=%llu type=%llu texfmt=%llu blendeq=%llu atestfail=%llu fbmsk=%llu fba=%llu date=%llu aa1=%llu fix=%llu fpsm=%llu z=%llu feedback=%llu clut=%llu state=%llu tfx=%llu\n",
          (unsigned long long)stats_.present_count,
          (unsigned long long)sv.reject_px[0],(unsigned long long)sv.reject_px[1],
          (unsigned long long)sv.reject_px[2],(unsigned long long)sv.reject_px[3],
          (unsigned long long)sv.reject_px[4],(unsigned long long)sv.reject_px[5],
          (unsigned long long)sv.reject_px[6],(unsigned long long)sv.reject_px[7],
          (unsigned long long)sv.reject_px[8],(unsigned long long)sv.reject_px[9],
          (unsigned long long)sv.reject_px[10],(unsigned long long)sv.reject_px[11],
          (unsigned long long)sv.reject_px[12],(unsigned long long)sv.reject_px[13],
          (unsigned long long)sv.reject_px[14],(unsigned long long)sv.reject_px[15]);
#ifdef UR_NOVO_HAS_LOG
        urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, rjl);
#else
        std::fprintf(stderr, "%s", rjl);
#endif
        // Subfamilias 1: equacao blend A/B/C/D, tfx/tcc, formato
        // textura/CLUT (bbox_px; eq so ABE valido, tfx/tex so TME).
        char s1l[1536]; std::snprintf(s1l,sizeof(s1l),
          "GS-SURVEY-SUB1 present=%llu abe=%llu/%llu blend_id_px=%llu blend_real_px=%llu blend_bad_px=%llu eqA=%llu/%llu/%llu eqB=%llu/%llu/%llu eqC=%llu/%llu/%llu eqD=%llu/%llu/%llu tfx=%llu/%llu/%llu/%llu tcc=%llu/%llu texpsm_ct32=%llu ct24=%llu ct16=%llu ct16s=%llu t8=%llu t4=%llu t8h=%llu t4hl=%llu t4hh=%llu outra=%llu clut_cpsm=%llu/%llu/%llu/%llu clut_missing=%llu csm=%llu fst=%llu/%llu iip_tri=%llu/%llu\n",
          (unsigned long long)stats_.present_count,
          (unsigned long long)sv.abe_prims,(unsigned long long)sv.abe_px,
          (unsigned long long)sv.blend_id_px,
          (unsigned long long)sv.blend_real_px,
          (unsigned long long)sv.blend_bad_px,
          (unsigned long long)sv.eq_a_px[0],(unsigned long long)sv.eq_a_px[1],(unsigned long long)sv.eq_a_px[2],
          (unsigned long long)sv.eq_b_px[0],(unsigned long long)sv.eq_b_px[1],(unsigned long long)sv.eq_b_px[2],
          (unsigned long long)sv.eq_c_px[0],(unsigned long long)sv.eq_c_px[1],(unsigned long long)sv.eq_c_px[2],
          (unsigned long long)sv.eq_d_px[0],(unsigned long long)sv.eq_d_px[1],(unsigned long long)sv.eq_d_px[2],
          (unsigned long long)sv.tfx_px[0],(unsigned long long)sv.tfx_px[1],
          (unsigned long long)sv.tfx_px[2],(unsigned long long)sv.tfx_px[3],
          (unsigned long long)sv.tcc_px[0],(unsigned long long)sv.tcc_px[1],
          (unsigned long long)sv.tex_psm_px[0],(unsigned long long)sv.tex_psm_px[1],
          (unsigned long long)sv.tex_psm_px[2],(unsigned long long)sv.tex_psm_px[3],
          (unsigned long long)sv.tex_psm_px[4],(unsigned long long)sv.tex_psm_px[5],
          (unsigned long long)sv.tex_psm_px[6],(unsigned long long)sv.tex_psm_px[7],
          (unsigned long long)sv.tex_psm_px[8],(unsigned long long)sv.tex_psm_px[9],
          (unsigned long long)sv.clut_cpsm_px[0],(unsigned long long)sv.clut_cpsm_px[1],
          (unsigned long long)sv.clut_cpsm_px[2],(unsigned long long)sv.clut_cpsm_px[3],
          (unsigned long long)sv.clut_missing_px,(unsigned long long)sv.csm_px,
          (unsigned long long)sv.fst_px[0],(unsigned long long)sv.fst_px[1],
          (unsigned long long)sv.iip_px[0],(unsigned long long)sv.iip_px[1]);
#ifdef UR_NOVO_HAS_LOG
        urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, s1l);
#else
        std::fprintf(stderr, "%s", s1l);
#endif
        // Subfamilias 2: ztest/zmsk/ztst/zpsm, atest func/fail,
        // feedback amostrado x inteiro, fog, filtro TEX1, clamp,
        // frame psm (bbox_px).
        char s2l[1536]; std::snprintf(s2l,sizeof(s2l),
          "GS-SURVEY-SUB2 present=%llu ztest=%llu/%llu zmsk=%llu/%llu ztst=%llu/%llu/%llu/%llu zpsm_z32=%llu z24=%llu z16=%llu z16s=%llu outra=%llu atest=%llu/%llu atest_fail=%llu/%llu/%llu/%llu atest_func=%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu feedback=%llu feedback_whole=%llu feedback_whole_only=%llu fge=%llu/%llu fog_all255=%llu fog_some=%llu tex1_nearest=%llu tex1_linear=%llu tex1_mip=%llu clamp_wms=%llu/%llu/%llu/%llu clamp_wmt=%llu/%llu/%llu/%llu frame_ct32=%llu ct24=%llu ct16=%llu ct16s=%llu outra=%llu\n",
          (unsigned long long)stats_.present_count,
          (unsigned long long)sv.ztest_px[0],(unsigned long long)sv.ztest_px[1],
          (unsigned long long)sv.zmsk_px[0],(unsigned long long)sv.zmsk_px[1],
          (unsigned long long)sv.ztst_px[0],(unsigned long long)sv.ztst_px[1],
          (unsigned long long)sv.ztst_px[2],(unsigned long long)sv.ztst_px[3],
          (unsigned long long)sv.zpsm_px[0],(unsigned long long)sv.zpsm_px[1],
          (unsigned long long)sv.zpsm_px[2],(unsigned long long)sv.zpsm_px[3],
          (unsigned long long)sv.zpsm_px[4],
          (unsigned long long)sv.atest_px[0],(unsigned long long)sv.atest_px[1],
          (unsigned long long)sv.atest_fail_px[0],(unsigned long long)sv.atest_fail_px[1],
          (unsigned long long)sv.atest_fail_px[2],(unsigned long long)sv.atest_fail_px[3],
          (unsigned long long)sv.atest_func_px[0],(unsigned long long)sv.atest_func_px[1],
          (unsigned long long)sv.atest_func_px[2],(unsigned long long)sv.atest_func_px[3],
          (unsigned long long)sv.atest_func_px[4],(unsigned long long)sv.atest_func_px[5],
          (unsigned long long)sv.atest_func_px[6],(unsigned long long)sv.atest_func_px[7],
          (unsigned long long)sv.feedback_px,
          (unsigned long long)sv.feedback_whole_px,
          (unsigned long long)sv.feedback_whole_only_px,
          (unsigned long long)sv.fge_px[0],(unsigned long long)sv.fge_px[1],
          (unsigned long long)sv.fog_all255_px,(unsigned long long)sv.fog_some_px,
          (unsigned long long)sv.tex1_nearest_px,
          (unsigned long long)sv.tex1_linear_px,
          (unsigned long long)sv.tex1_mip_px,
          (unsigned long long)sv.clamp_wms_px[0],(unsigned long long)sv.clamp_wms_px[1],
          (unsigned long long)sv.clamp_wms_px[2],(unsigned long long)sv.clamp_wms_px[3],
          (unsigned long long)sv.clamp_wmt_px[0],(unsigned long long)sv.clamp_wmt_px[1],
          (unsigned long long)sv.clamp_wmt_px[2],(unsigned long long)sv.clamp_wmt_px[3],
          (unsigned long long)sv.frame_psm_px[0],(unsigned long long)sv.frame_psm_px[1],
          (unsigned long long)sv.frame_psm_px[2],(unsigned long long)sv.frame_psm_px[3],
          (unsigned long long)sv.frame_psm_px[4]);
#ifdef UR_NOVO_HAS_LOG
        urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, s2l);
#else
        std::fprintf(stderr, "%s", s2l);
#endif
      }
      if (gpu_sink_owned_) { char gsl[6144];  // rt16: cauda rt16_* nao trunca;
        if (gpu_sink_owned_->format_stats(gsl, sizeof(gsl)) > 0) {
#ifdef UR_NOVO_HAS_LOG
          urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, gsl);
#else
          std::fprintf(stderr, "%s\n", gsl);
#endif
        } }
      { const auto& st=core_.stats(); char prl[768]; std::snprintf(prl,sizeof(prl),
        "GS-PRIM present=%llu tri_tme=%llu strip_tme=%llu fan_tme=%llu sprite_tme=%llu tri=%llu sprite=%llu lt_type=%u ctx=%u abe=%u fbp=%u psm=%u texpsm=0x%x tbp=%u tfx=%u tcc=%u vert=0x%08x alpha_reg=0x%x test=0x%x xy=%d,%d-%d,%d uv=%d,%d-%d,%d ct32_samples=%llu ct32_nz=%llu big_xfers=%llu big_dbp=%u big_dpsm=0x%x big_dbw=%u big=%ux%u@%u,%u ct32_lt_type=%u ct32_lt_ctx=%u ct32_lt_fbp=%u ct32_lt_tbp=%u ct32_lt_uv=%d,%d-%d,%d clamp=0x%llx wms=%llu/%llu/%llu/%llu wmt=%llu/%llu/%llu/%llu\n",
        (unsigned long long)stats_.present_count,
        (unsigned long long)st.prim_type_tme[3][1],(unsigned long long)st.prim_type_tme[4][1],
        (unsigned long long)st.prim_type_tme[5][1],(unsigned long long)st.prim_type_tme[6][1],
        (unsigned long long)st.prim_type_tme[3][0],(unsigned long long)st.prim_type_tme[6][0],
        st.lt_type,st.lt_ctx,st.lt_abe,st.lt_fbp,st.lt_psm,st.lt_texpsm,st.lt_tbp,st.lt_tfx,st.lt_tcc,
        st.lt_vert,st.lt_alpha_reg,st.lt_test,st.lt_x0,st.lt_y0,st.lt_x1,st.lt_y1,
        st.lt_u0,st.lt_v0,st.lt_u1,st.lt_v1,
        (unsigned long long)st.ct32_samples,(unsigned long long)st.ct32_texel_nz,
        (unsigned long long)st.big_xfers,st.big_xfer_dbp,st.big_xfer_dpsm,st.big_xfer_dbw,
        st.big_xfer_w,st.big_xfer_h,st.big_xfer_dsax,st.big_xfer_dsay,
        st.ct32_lt_type,st.ct32_lt_ctx,st.ct32_lt_fbp,st.ct32_lt_tbp,
        st.ct32_lt_u0,st.ct32_lt_v0,st.ct32_lt_u1,st.ct32_lt_v1,
        (unsigned long long)st.lt_clamp,
        (unsigned long long)st.clamp_wms[0],(unsigned long long)st.clamp_wms[1],
        (unsigned long long)st.clamp_wms[2],(unsigned long long)st.clamp_wms[3],
        (unsigned long long)st.clamp_wmt[0],(unsigned long long)st.clamp_wmt[1],
        (unsigned long long)st.clamp_wmt[2],(unsigned long long)st.clamp_wmt[3]);
#ifdef UR_NOVO_HAS_LOG
        urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, prl);
#else
        std::fprintf(stderr, "%s", prl);
#endif
      }
      { // Bissecao HUD branco + sequencia copia grande (anel core)
        const auto& st2 = core_.stats();
        const uint64_t pn = st2.pix_trace_n, bn = st2.big_trace_n;
        for (uint64_t i = pn > 48 ? pn - 48 : 0; i < pn; ++i) {
          const PixTrace& t = st2.pix_trace[i & 255u];
          char l[512]; std::snprintf(l, sizeof(l),
            "GS-PIX present=%llu seq=%llu prim=0x%x ctx=%u fbp=%u psm=%u tbp0=%u texpsm=0x%x cbp=%u csa=%u cld=%u tfx=%u tcc=%u vc0=0x%08x vc1=0x%08x alpha=0x%x test=0x%x xy=%d,%d-%d,%d uv=%d,%d-%d,%d before=0x%08x after=0x%08x\n",
            (unsigned long long)stats_.present_count, (unsigned long long)t.seq,
            t.prim, t.ctx, t.fbp, t.psm, t.tbp0, t.texpsm, t.cbp,
            t.texflags & 31u, (t.texflags >> 8) & 7u, (t.texflags >> 16) & 3u,
            (t.texflags >> 24) & 1u, t.vc0, t.vc1, t.alpha_reg, t.test_reg,
            t.x0, t.y0, t.x1, t.y1, t.u0, t.v0, t.u1, t.v1, t.before, t.after);
#ifdef UR_NOVO_HAS_LOG
          urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, l);
#else
          std::fprintf(stderr, "%s", l);
#endif
        }
        for (uint64_t i = bn > 32 ? bn - 32 : 0; i < bn; ++i) {
          const BigSprTrace& t = st2.big_trace[i & 255u];
          char l[512]; std::snprintf(l, sizeof(l),
            "GS-BIGSPR present=%llu seq=%llu prim=0x%x ctx=%u fbp=%u psm=%u tbp0=%u texpsm=0x%x vc1=0x%08x alpha=0x%x test=0x%x xy=%d,%d-%d,%d uv=%d,%d-%d,%d fbw=%u fbmsk=0x%08x zbp=%u zpsm=0x%x zflags=%u tbw=%u texdim=%ux%u tfx_tcc=%u clamp=0x%llx sc=%d,%d-%d,%d\n",
            (unsigned long long)stats_.present_count, (unsigned long long)t.seq,
            t.prim, t.ctx, t.fbp, t.psm, t.tbp0, t.texpsm, t.vc1,
            t.alpha_reg, t.test_reg, t.x0, t.y0, t.x1, t.y1,
            t.u0, t.v0, t.u1, t.v1, t.fbw, t.fbmsk, t.zbp, t.zpsm,
            t.zflags, t.tbw, t.texdim & 0xFFFFu, t.texdim >> 16,
            t.tfx_tcc, (unsigned long long)t.clamp,
            t.scx0, t.scy0, t.scx1, t.scy1);
#ifdef UR_NOVO_HAS_LOG
          urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, l);
#else
          std::fprintf(stderr, "%s", l);
#endif
        }
        core_.clear_traces();
      }
      for (int tc=0;tc<2;++tc){ const auto& tx=core_.tex0(tc); const uint32_t* vd2=vram_.data();
        auto region_nz=[&](uint32_t bp_blocks,uint32_t words){ uint32_t n=0; for(uint32_t i=0;i<words;++i) if(vd2[(bp_blocks*64u+i)&(kVramWords-1u)])++n; return n; };
        uint32_t tex_words=tx.width()*tx.height(); if(tx.psm==0x13||tx.psm==0x1B) tex_words/=4; else if(tx.psm==0x14||tx.psm==0x24) tex_words/=8; else if(tx.psm==0x2||tx.psm==0xA) tex_words/=2;
        char tl[640]; std::snprintf(tl,sizeof(tl),
        "GS-TEX present=%llu ctx=%d tbp0=%u tbw=%u psm=0x%x tw=%u th=%u cbp=%u cpsm=%u csa=%u cld=%u clut_loaded=%d clut_nz=%u tex_region_nz=%u/%u cbp_region_nz=%u/256 samples=%llu texel_rgb_nz=%llu index_nz=%llu clut_miss=%llu clut_loads=%llu clut_unsup=%llu last_xfer_dbp=%u dpsm=0x%x dbw=%u %ux%u@%u,%u dir=%u xfers=%llu unsup_xfers=%llu stray=%llu\n",
        (unsigned long long)stats_.present_count,tc,tx.tbp0,tx.tbw,tx.psm,tx.tw,tx.th,tx.cbp,tx.cpsm,tx.csa,tx.cld,(int)core_.clut_loaded(tc),core_.clut_nz(tc),
        region_nz(tx.tbp0,tex_words),tex_words,region_nz(tx.cbp,256),
        (unsigned long long)core_.stats().tex_samples,(unsigned long long)core_.stats().texel_rgb_nz,(unsigned long long)core_.stats().tex_index_nz,(unsigned long long)core_.stats().tex_clut_miss,
        (unsigned long long)core_.stats().clut_loads,(unsigned long long)core_.stats().clut_unsupported,
        core_.stats().last_xfer_dbp,core_.stats().last_xfer_dpsm,core_.stats().last_xfer_dbw,core_.stats().last_xfer_w,core_.stats().last_xfer_h,core_.stats().last_xfer_dsax,core_.stats().last_xfer_dsay,core_.stats().last_xfer_dir,
        (unsigned long long)core_.stats().xfers,(unsigned long long)core_.stats().unsupported_xfers,(unsigned long long)core_.stats().stray_image_qwords);
#ifdef UR_NOVO_HAS_LOG
        urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, tl);
#else
        std::fprintf(stderr, "%s", tl);
#endif
      }
      // GS-NZ-BUF: nz_rgb/nz_alpha/max_rgb por buffer candidato — DISPFB,
      // FRAME ctx0/1 e os fixos do layout do jogo (0/140/210). Separa
      // "nada escrito" de "escrito preto (so alfa)" de "RGB fora do exibido".
      // Mesmo ritmo do GS-NZ (a cada 60 presents), so nesta build diagnostica.
      struct Cand { const char* role; uint32_t fbp, fbw, psm; };
      const uint32_t fixed_psm = scanout_psm_supported(psm) ? psm : sw::PSMCT24;
      const Cand cands[] = {
          {"disp", fbp, fbw, psm},
          {"frame0", core_.active_fbp(0), core_.active_fbw(0), core_.active_psm(0)},
          {"frame1", core_.active_fbp(1), core_.active_fbw(1), core_.active_psm(1)},
          {"fixed0", 0u, fbw, fixed_psm},
          {"fixed140", 140u, fbw, sw::PSMCT16S},
          {"fixed210", 210u, fbw, fixed_psm},
      };
      Cand seen[6]; int n_seen = 0;
      for (const Cand& c : cands) {
        if (!scanout_psm_supported(c.psm)) continue;
        bool dup = false;
        for (int i = 0; i < n_seen; ++i)
          if (seen[i].fbp == c.fbp && seen[i].fbw == c.fbw && seen[i].psm == c.psm) dup = true;
        if (dup) continue;
        seen[n_seen++] = c;
        const DispFb d{c.fbp, std::max(1u, c.fbw), static_cast<int>(w), static_cast<int>(h), c.psm, 0, 0};
        const ScanoutBufferStats bs = scanout_buffer_stats(vram_, d);
        ++stats_.nz_buf_log_lines;
        char bline[320]; std::snprintf(bline, sizeof(bline),
          "GS-NZ-BUF present=%llu role=%s fbp=%u fbw=%u psm=%u nz_rgb=%u nz_alpha=%u max_rgb=%u total=%zu prims=%llu\n",
          (unsigned long long)stats_.present_count, c.role, c.fbp, c.fbw, c.psm,
          bs.nz_rgb, bs.nz_alpha, bs.max_rgb, out->size(),
          (unsigned long long)core_.stats().prims);
#ifdef UR_NOVO_HAS_LOG
        urban::log::write(urban::log::Category::Gs, urban::log::Level::Info, bline);
#else
        std::fprintf(stderr, "%s", bline);
#endif
      }
    }

    PresentationFrame frame;
    frame.width = w;
    frame.height = h;
    frame.displayFbp = presented_fbp;
    frame.sourceFbp = presented_fbp;
    frame.usedPreferred = request.hasPreferredSource;
    frame.gpuPresented = false;
    frame.newContent = gpu_rt68_unique_software_candidate(
        rt68_fresh_scanout, frame_suspect,
        !rt68_last_counted_valid_ ||
            content_seq_ != rt68_last_counted_content_);
    if (frame.newContent) {
      rt68_last_counted_content_ = content_seq_;
      rt68_last_counted_valid_ = true;
    }
    frame.contentSeq = content_seq_;
    { const uint8_t* ob = reinterpret_cast<const uint8_t*>(out->data());
      frame.pixels.assign(ob, ob + out->size() * 4u); }
    dirty_ = false;
    // Cache sem 2a copia de 1,1MB/present: se a saida e o buffer
    // rgba, ele vira o cache por swap (rgba fica com o buffer velho
    // do cache p/ reusar); se e o held, copia (raro, held nao pode
    // ser roubado). Antes: held=rgba + memcpy frame + cache=frame
    // = 3 copias fullscreen por present no combate.
    note_source(out == &held_frame_ ? GpuPresentSource::Held
                                    : GpuPresentSource::Fallback);
    if (out == &rgba && gpu_cache_adopt_ok(frame_suspect)) {
      cached_rgba_.swap(rgba);
      cached_w_ = w; cached_h_ = h; cached_fbp_ = presented_fbp;
      cached_seq_ = content_seq_;
      cached_key_ = cache_key; present_gate_.note_cpu_cache();
    } else {
      // rt21: suspeito exibido apos o teto nunca vira cache.
      // Held: copiar 1,1MB/present p/ cache que no combate nunca
      // acerta (cache_hits=1 no log) era fila pura. Invalida: o
      // present idle seguinte recomputa o scanout, mesmo resultado.
      present_gate_.invalidate_cache();
    }
    if (rt56d_cpu_fallback_pending_) {
      // rt56d (GPT): cpu_ok so materializacao+scanout CPU
      // entregando frame valido; vazio/invalido = cpu_fail.
      if (out && gpu_rt56d_cpu_delivery_ok(
                     out->size(), w, h, frame.pixels.size()))
        ++rt56d_cpu_fallback_ok_;
      else
        ++rt56d_cpu_fallback_fail_;
      rt56d_cpu_fallback_pending_ = false;
    }
    return frame;
  }

  bool ClearFramebuffer(const GSContext&, uint32_t) override {
    ++stats_.unsupported_api_calls;
    return false;
  }

  uint32_t ConsumeLocalToHostBytes(uint8_t*, uint32_t) override {
    ++stats_.unsupported_api_calls;
    return 0;
  }

  uint32_t ReadVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const override {
    core_.flush_gpu_batch(GpuFlushReason::Materialize);  // VRAM unica
    ++stats_.read_vram_calls;
    const uint32_t eff_psm = sw::psm_known(psm) ? psm : sw::PSMCT32;
    return sw::read_px(vram_.data(), eff_psm, base, std::max<uint32_t>(1u, bw), x, y);
  }

  void WriteVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value) override {
    // Escrita externa: materializa e INVALIDA epoch (keep
    // deixaria valid stale sobre o pixel escrito, rt8).
    core_.flush_gpu_batch(GpuFlushReason::FlagOff);
    ++stats_.write_vram_calls;
    core_.invalidate_dedup();
    const uint32_t eff_psm = sw::psm_known(psm) ? psm : sw::PSMCT32;
    sw::write_px(vram_.data(), eff_psm, base, std::max<uint32_t>(1u, bw), x, y, value);
  }

  void SnapshotVram(std::vector<uint8_t>& out) const override {
    core_.flush_gpu_batch(GpuFlushReason::Materialize);
    out.resize(kVramWords * 4u);
    std::memcpy(out.data(), vram_.data(), out.size());
  }

  GSTransferSnapshot GetTransferSnapshot() const override {
    GSTransferSnapshot snap{};
    snap.direction = 3u;
    snap.localToHostPendingBytes = 0u;
    return snap;
  }

  const GsNovoBackendStats& stats() const { return stats_; }

 private:
  // Scanout bandado (fila 8/8, meta <=33ms): 286k px gather serial
  // no GS worker + 2a passada nz/max, fora do tfeed, todo present.
  // Linhas disjuntas no BandPool (chamadora + 2 workers; com a fila
  // cheia a EE esta adiantada, e o momento de gastar esse core) e
  // nz/max reduzidos por banda sobre as linhas recem-escritas.
  // Cap (fila 8/8): nz_out = min(nz real, nz_cap) e max so quando
  // need_max -- disp so decide nz<=32 (cap 33) e max<=200 em PSM16;
  // candidato disp_is_z so decide cnz>1000 (cap 1001). A reducao
  // varria 286k px/present p/ numeros que ninguem lia inteiros.
  // Caminho disp preto sem disp_is_z pede cap cheio (vencedor = maior
  // cnz entre candidatos, capar mudaria o vencedor).
  void scanout_banded(const DispFb& d, std::vector<uint32_t>& rgba,
                      uint32_t w, uint32_t h,
                      uint32_t& nz_out, uint32_t& max_out,
                      uint32_t nz_cap, bool need_max) {
    struct Ctx {
      const Vram* v; DispFb d; uint32_t* dst; uint32_t w, h;
      uint32_t nz_cap; bool need_max;
      uint32_t nz[6]{}; uint32_t mx[6]{};
    };
    const int nbands = h >= 96 ? 6 : 1;
    Ctx ctx{&vram_, d, rgba.data(), w, h, nz_cap, need_max};
    auto band = [](void* pp, int b) {
      Ctx* c = static_cast<Ctx*>(pp);
      const int nb = c->h >= 96 ? 6 : 1;
      const uint32_t y0 = c->h * uint32_t(b) / uint32_t(nb);
      const uint32_t y1 = c->h * uint32_t(b + 1) / uint32_t(nb);
      scanout_rgba_rows(*c->v, c->d, c->dst, c->w, y0, y1);
      uint32_t nz = 0, mx = 0;
      const uint32_t* px = c->dst + size_t(y0) * c->w;
      const size_t n = size_t(y1 - y0) * c->w;
      for (size_t i = 0; i < n; ++i) {
        const uint32_t p = px[i];
        if (p & 0x00FFFFFFu) ++nz;
        if (c->need_max) {
          const uint32_t m = std::max(p & 0xFFu,
              std::max((p >> 8) & 0xFFu, (p >> 16) & 0xFFu));
          if (m > mx) mx = m;
        }
        if (nz >= c->nz_cap && (!c->need_max || mx == 255u)) break;
      }
      c->nz[b] = nz; c->mx[b] = mx;
    };
    if (nbands < 2) band(&ctx, 0);
    else core_.run_bands(nbands, band, &ctx);
    nz_out = 0; max_out = 0;
    for (int b = 0; b < nbands; ++b) {
      nz_out += ctx.nz[b];
      if (ctx.mx[b] > max_out) max_out = ctx.mx[b];
    }
    if (nz_out > nz_cap) nz_out = nz_cap;
  }
 public:
  const GsCore& core() const { return core_; }
  // Sink GPU (tarefa B): quem constroi o sink deko3d (recomp, dono
  // do device/queue do present) instala aqui atras da flag
  // gs_gpu_opaque_tri (default OFF: enabled=false mantem CPU e o
  // survey loga OFF; enabled sem sink loga ON_NO_SINK e conta
  // no_sink, nunca silencioso). vram() e so p/ o sink semear/
  // materializar -- VRAM continua unica autoridade.
  Vram& vram() { return vram_; }
  // Dono do sink: morre com o backend (antes do shutdown do
  // present, contrato device/queue emprestados). Instalar tiers
  // so depois de init ok do sink; sem sink tiers ficam OFF.
  void install_gpu_sink(std::unique_ptr<GpuDrawSink> sink, bool t1,
                        bool t2, bool t3) {
    gpu_sink_owned_ = std::move(sink);
    set_gpu_draw_sink_tiers(gpu_sink_owned_.get(), t1, t2, t3);
  }
  // Callback de present direto (recomp: presentImageView com a
  // view do RT). Nulo = direct desligado, scanout CPU sempre.
  void set_direct_present_cb(
      std::function<bool(const void*, uint32_t, uint32_t, bool)> cb) {
    direct_present_cb_ = std::move(cb);
  }
  // rt42: leitura do contador cumulativo de barrier pre-blit
  // (present) p/ o gate por janela. Nulo = count 0 no log.
  void set_barrier_count_cb(std::function<uint64_t()> cb) {
    barrier_count_cb_ = std::move(cb);
  }
  void set_gpu_draw_sink(GpuDrawSink* sink, bool enabled) {
    set_gpu_draw_sink_tiers(sink, enabled, false, false);
  }
  // Tiers independentes (flags gs_gpu_* default OFF no recomp):
  // T1 opaque_tri, T2 sprite, T3 texblend_tri. Sink recusa forma
  // nao provada contado; core faz replay CPU.
  void set_gpu_draw_sink_tiers(GpuDrawSink* sink, bool t1, bool t2,
                               bool t3) {
    core_.set_gpu_draw_sink(sink);
    core_.set_gpu_opaque_tri_enabled(t1);
    core_.set_gpu_sprite_enabled(t2);
    core_.set_gpu_texblend_tri_enabled(t3);
  }

 private:
  Vram vram_;
  std::unique_ptr<GpuDrawSink> gpu_sink_owned_;
  std::function<bool(const void*, uint32_t, uint32_t, bool)> direct_present_cb_;
  mutable GsCore core_;  // flush GPU em leitura const de VRAM
  RawGifBatch raw_batch_;
  std::array<uint8_t, 16> raw_tail_{};
  size_t raw_tail_size_ = 0;
  ScanoutLatch scanout_latch_;
  std::vector<uint32_t> present_rgba_, present_tmp_, cached_rgba_;
  uint32_t cached_w_ = 0, cached_h_ = 0, cached_fbp_ = 0;
  uint64_t cached_seq_ = 0;
  uint64_t cached_key_ = 0;
  GpuPresentStaleGate present_gate_;  // rt19 furo 1
  GpuPresentSourceTracker source_tracker_;  // rt21 alternancia
  GpuDirectHysteresis direct_hyst_;         // rt21 fase direct
  GpuHeldFrameGate held_gate_;              // rt23 held completo
  int rt38_prev_mode_ = -1, rt38_prev_cand_ = -99;
  uint32_t rt38_prev_fbp_ = 0, rt38_prev_fbw_ = 0, rt38_prev_psm_ = 0;
  uint64_t rt38_mode_trans_ = 0, rt38_key_trans_ = 0, rt38_cand_trans_ = 0;
  // rt22 log completo: pacing do present (intervalo entre
  // Present() no GS worker) em histograma por janela de 30,
  // fontes direct/fallback/held/cache da janela e a linha
  // GS-LOGFULL do sink. Sem spam por frame.
  std::chrono::steady_clock::time_point rt22_last_present_{};
  bool rt22_has_last_ = false;
  uint64_t rt22_hist_[6] = {};  // <=16/33/50/100/250/>250 ms
  uint64_t rt22_max_ms_ = 0, rt22_sum_ms_ = 0, rt22_n_ = 0;
  uint64_t rt22_prev_direct_ = 0, rt22_prev_switches_ = 0;
  uint64_t rt22_prev_gated_ = 0, rt22_prev_held_ = 0;
  uint64_t rt22_prev_cache_ = 0, rt22_prev_suspect_ = 0;
  uint64_t rt22_prev_guard_ = 0, rt22_prev_parity_ = 0;
  uint64_t rt22_prev_prepare_fail_ = 0;
  uint64_t rt72_prepfail_cand_[4] = {};  // cand -1/0/1/2
  // rt73: motivo do prepare_fail (Rt73PrepareFail) + ultima
  // chave que falhou (disp/choice/frame/zbp na troca).
  uint64_t rt73_prepfail_reason_[14] = {};
  uint32_t rt73_lastfail_disp_ = 0, rt73_lastfail_choice_ = 0;
  uint32_t rt73_lastfail_psm_ = 0;
  int rt73_lastfail_cand_ = -99;
  uint64_t rt23_prev_draw_ = 0, rt23_prev_complete_ = 0;
  uint64_t rt23_prev_held_ = 0, rt23_prev_snap_ = 0;
  uint64_t rt23_prev_stale_ = 0, rt23_prev_snapinv_ = 0;
  uint64_t rt27_prev_snapblack_ = 0;
  uint64_t rt28_prev_stale_exp_ = 0, rt28_prev_stale_nosnap_ = 0;
  uint64_t rt28_prev_stale_key_ = 0;
  void rt22_note_present_pacing() {
    const auto now = std::chrono::steady_clock::now();
    if (rt22_has_last_) {
      const uint64_t ms = uint64_t(
          std::chrono::duration_cast<std::chrono::milliseconds>(
              now - rt22_last_present_).count());
      rt22_sum_ms_ += ms; ++rt22_n_;
      if (ms > rt22_max_ms_) rt22_max_ms_ = ms;
      const int b = ms <= 16 ? 0 : ms <= 33 ? 1 : ms <= 50 ? 2
                    : ms <= 100 ? 3 : ms <= 250 ? 4 : 5;
      ++rt22_hist_[b];
    }
    rt22_last_present_ = now;
    rt22_has_last_ = true;
    if ((stats_.present_count % 30u) != 0) return;
    // rt42: barrier_blit_count da janela (delta do contador
    // cumulativo do present; so leitura, sem logica nova).
    const uint64_t barrier_cum41 =
        barrier_count_cb_ ? barrier_count_cb_() : 0;
    const uint64_t barrier_win41 =
        barrier_cum41 >= rt42_prev_barrier_
            ? barrier_cum41 - rt42_prev_barrier_ : barrier_cum41;
    rt42_prev_barrier_ = barrier_cum41;
    char line[2816];  // rt69: token auth no fim nao trunca
    std::snprintf(line, sizeof(line),
      "GS-PRESENT rt76 id=rt76-tudo-combinada win presents=%llu direct_win=%llu "
      "barrier_blit_count=%llu "
      "prepare_fail_win=%llu gated_win=%llu switches_win=%llu "
      "held_win=%llu cache_win=%llu parity_win=%llu "
      "suspect_win=%llu guard_win=%llu cum direct=%llu "
      "attempt=%llu none=%llu prepare_fail=%llu cb_fail=%llu "
      "no_cb=%llu skip_z=%llu skip_incomplete=%llu "
      "pacing_ms avg=%llu max=%llu hist16/33/50/100/250/big="
      "%llu/%llu/%llu/%llu/%llu/%llu disp=%u/%u frame=%u/%u,%u/%u "
      "zbp=%u/%u held_age=%u "
      "rt23=draw%llu/complete%llu/held%llu/snap%llu/stale%llu/snapinv%llu "
      "rt24_held_age=%llu/%llu snapblack_win=%llu "
      "stale_win=%llu/%llu/%llu drawstreak_max=%llu "
      "rt68=grace%llu/graceinv%llu/directoff%llu "
      "rt68trans=mode%llu/key%llu/cand%llu "
      "rt68swap=disp%llu/swap%llu/corr%llu/snapc%llu/snapd%llu/new%llu/newc%llu/agemax%llu "
      "rt68win=snapc%llu/snapd%llu/newc%llu "
      "rt68=recap_attempt%llu/recap_ok%llu/menu_recap_attempt%llu/menu_recap_ok%llu/liveexp%llu/agewin%llu "
      "rt68win2=recap_attempt%llu/recap_ok%llu/menu_recap_attempt%llu/menu_recap_ok%llu/liveexp%llu "
      "rt68state=false_ok%llu/true_ok%llu "
      "rt68part_win=held%llu/blocked%llu/live%llu/cpu_attempt%llu/cpu_ok%llu/cpu_cache%llu/cpu_fail%llu/renew_complete%llu/max_age%llu "
      "rt68pisca_win=snap_inc_blocked%llu/snap_inc_black%llu/snap_inc_invalid%llu/snap_inc_prepare%llu/source_switch%llu/hud_divergent%llu "
      "rt68pisca2_win=live%llu/held%llu/renew%llu/source_switch%llu/hud_divergent%llu/max_age%llu "
      "rt70auth_win=repeat%llu/retry%llu/cpu_fb%llu/streak%llu "
      "rt72_prepfail_cand=%llu/%llu/%llu/%llu "
      "rt73_prepfail=noepoch%llu/wrongkey%llu/wrongpsm%llu/"
      "nofbw%llu/zalias%llu/staleempty%llu/seedfb%llu/"
      "heldkey%llu/other%llu lastfail=disp%u/choice%u/psm%u/cand%d\n",
      (unsigned long long)stats_.present_count,
      (unsigned long long)(stats_.direct_frame - rt22_prev_direct_),
      (unsigned long long)barrier_win41,
      (unsigned long long)(stats_.rt11_direct_prepare_fail -
                           rt22_prev_prepare_fail_),
      (unsigned long long)(direct_hyst_.gated - rt22_prev_gated_),
      (unsigned long long)(source_tracker_.switches -
                           rt22_prev_switches_),
      (unsigned long long)(source_tracker_.held_shown -
                           rt22_prev_held_),
      (unsigned long long)(source_tracker_.cache_shown -
                           rt22_prev_cache_),
      (unsigned long long)(stats_.rt21_parity_frame -
                           rt22_prev_parity_),
      (unsigned long long)(stats_.rt21_suspect_not_adopted -
                           rt22_prev_suspect_),
      (unsigned long long)(stats_.rt21_held_guard_shown -
                           rt22_prev_guard_),
      (unsigned long long)stats_.direct_frame,
      (unsigned long long)stats_.rt11_direct_attempt,
      (unsigned long long)stats_.rt11_direct_none,
      (unsigned long long)stats_.rt11_direct_prepare_fail,
      (unsigned long long)stats_.rt11_direct_cb_fail,
      (unsigned long long)stats_.rt11_direct_no_cb,
      (unsigned long long)stats_.direct_skip_z,
      (unsigned long long)stats_.direct_skip_incomplete,
      (unsigned long long)(rt22_n_ ? rt22_sum_ms_ / rt22_n_ : 0),
      (unsigned long long)rt22_max_ms_,
      (unsigned long long)rt22_hist_[0],
      (unsigned long long)rt22_hist_[1],
      (unsigned long long)rt22_hist_[2],
      (unsigned long long)rt22_hist_[3],
      (unsigned long long)rt22_hist_[4],
      (unsigned long long)rt22_hist_[5],
      stats_.last_present_fbp, stats_.last_present_psm,
      core_.active_fbp(0), core_.active_psm(0),
      core_.active_fbp(1), core_.active_psm(1),
      core_.active_zbp(0), core_.active_zbp(1), held_age_,
      (unsigned long long)(stats_.rt23_phase_drawing -
                           rt23_prev_draw_),
      (unsigned long long)(stats_.rt23_phase_complete -
                           rt23_prev_complete_),
      (unsigned long long)(stats_.rt23_held_shown -
                           rt23_prev_held_),
      (unsigned long long)(stats_.rt23_snapshots -
                           rt23_prev_snap_),
      (unsigned long long)(stats_.rt23_stale_live -
                           rt23_prev_stale_),
      (unsigned long long)(stats_.rt23_snap_invalid -
                           rt23_prev_snapinv_),
      (unsigned long long)stats_.rt24_held_age_sum,
      (unsigned long long)stats_.rt24_held_age_max,
      (unsigned long long)(stats_.rt27_snap_black -
                           rt27_prev_snapblack_),
      (unsigned long long)(stats_.rt28_stale_expired -
                           rt28_prev_stale_exp_),
      (unsigned long long)(stats_.rt28_stale_nosnap -
                           rt28_prev_stale_nosnap_),
      (unsigned long long)(stats_.rt28_stale_key -
                           rt28_prev_stale_key_),
      (unsigned long long)stats_.rt29_draw_streak_max,
      (unsigned long long)stats_.rt32_held_grace,
      (unsigned long long)stats_.rt32_held_grace_inv,
      (unsigned long long)stats_.rt35_direct_off_skips,
      (unsigned long long)rt38_mode_trans_,
      (unsigned long long)rt38_key_trans_,
      (unsigned long long)rt38_cand_trans_,
      (unsigned long long)rt42d_disp_trans_,
      (unsigned long long)rt42d_swap_trans_,
      (unsigned long long)rt42d_corr_trans_,
      (unsigned long long)rt42d_snap_complete_,
      (unsigned long long)rt42d_snap_drawing_,
      (unsigned long long)rt42d_new_captures_,
      (unsigned long long)rt42d_new_complete_,
      (unsigned long long)rt42d_held_age_max_,
      (unsigned long long)(rt42d_snap_complete_ - rt42d_prev_snapc_),
      (unsigned long long)(rt42d_snap_drawing_ - rt42d_prev_snapd_),
      (unsigned long long)(rt42d_new_complete_ - rt42d_prev_newc_),
      (unsigned long long)rt43_recap_attempt_,
      (unsigned long long)rt43_recap_ok_,
      (unsigned long long)rt44_menu_recap_attempt_,
      (unsigned long long)rt44_menu_recap_ok_,
      (unsigned long long)rt43_live_expired_,
      (unsigned long long)rt43_age_win_max_,
      (unsigned long long)(rt43_recap_attempt_ -
                           rt43_prev_recap_attempt_),
      (unsigned long long)(rt43_recap_ok_ -
                           rt43_prev_recap_ok_),
      (unsigned long long)(rt44_menu_recap_attempt_ -
                           rt44_prev_menu_attempt_),
      (unsigned long long)(rt44_menu_recap_ok_ -
                           rt44_prev_menu_ok_),
      (unsigned long long)(rt43_live_expired_ -
                           rt43_prev_liveexp_),
      (unsigned long long)(rt44_false_ok_ -
                           rt44_prev_false_ok_),
      (unsigned long long)(rt44_true_ok_ -
                           rt44_prev_true_ok_),
      (unsigned long long)(rt56_held_shown_ -
                           rt56_prev_held_),
      (unsigned long long)(rt56_blocked_partial_ -
                           rt56_prev_blocked_),
      (unsigned long long)(rt56_live_partial_ -
                           rt56_prev_live_),
      (unsigned long long)(rt56d_cpu_fallback_attempt_ -
                           rt56d_prev_cpu_attempt_),
      (unsigned long long)(rt56d_cpu_fallback_ok_ -
                           rt56d_prev_cpu_ok_),
      (unsigned long long)(rt56d_cpu_fallback_cache_ -
                           rt56d_prev_cpu_cache_),
      (unsigned long long)(rt56d_cpu_fallback_fail_ -
                           rt56d_prev_cpu_fail_),
      (unsigned long long)(rt56d_renew_complete_ -
                           rt56d_prev_renew_),
      (unsigned long long)held_gate_.max_age_presents,
      (unsigned long long)(rt68_snap_inc_blocked_ -
                           rt68_prev_snap_blocked_),
      (unsigned long long)(rt68_snap_inc_black_ -
                           rt68_prev_snap_black_),
      (unsigned long long)(rt68_snap_inc_invalid_ -
                           rt68_prev_snap_invalid_),
      (unsigned long long)(rt68_snap_inc_prepare_ -
                           rt68_prev_snap_prepare_),
      (unsigned long long)(rt68_source_switch_ -
                           rt68_prev_source_switch_),
      (unsigned long long)(rt68_hud_divergent_ -
                           rt68_prev_hud_divergent_),
      (unsigned long long)(rt56_live_partial_ -
                           rt56_prev_live_),
      (unsigned long long)(rt56_held_shown_ -
                           rt56_prev_held_),
      (unsigned long long)(rt56d_renew_complete_ -
                           rt56d_prev_renew_),
      (unsigned long long)(rt68_source_switch_ -
                           rt68_prev_source_switch_),
      (unsigned long long)(rt68_hud_divergent_ -
                           rt68_prev_hud_divergent_),
      (unsigned long long)held_gate_.max_age_presents,
      (unsigned long long)(rt69_repeat_ - rt69_prev_repeat_),
      (unsigned long long)(rt69_prepare_retry_ -
                           rt69_prev_retry_),
      (unsigned long long)(rt69_cpu_fallback_ -
                           rt69_prev_cpu_fb_),
      (unsigned long long)rt69_repeat_streak_,
      (unsigned long long)rt72_prepfail_cand_[0],
      (unsigned long long)rt72_prepfail_cand_[1],
      (unsigned long long)rt72_prepfail_cand_[2],
      (unsigned long long)rt72_prepfail_cand_[3],
      (unsigned long long)rt73_prepfail_reason_[6],
      (unsigned long long)rt73_prepfail_reason_[7],
      (unsigned long long)rt73_prepfail_reason_[8],
      (unsigned long long)rt73_prepfail_reason_[9],
      (unsigned long long)rt73_prepfail_reason_[10],
      (unsigned long long)rt73_prepfail_reason_[11],
      (unsigned long long)rt73_prepfail_reason_[12],
      (unsigned long long)rt73_prepfail_reason_[3],
      (unsigned long long)(rt73_prepfail_reason_[1] +
          rt73_prepfail_reason_[2] + rt73_prepfail_reason_[4] +
          rt73_prepfail_reason_[5] + rt73_prepfail_reason_[13]),
      rt73_lastfail_disp_, rt73_lastfail_choice_,
      rt73_lastfail_psm_, rt73_lastfail_cand_);
#ifdef UR_NOVO_HAS_LOG
    urban::log::write(urban::log::Category::Gs,
                      urban::log::Level::Info, line);
    if (gpu_sink_owned_) {
      char wl[8192];
      if (gpu_sink_owned_->format_window(
              wl, sizeof(wl), stats_.present_count) > 0)
        urban::log::write(urban::log::Category::Gs,
                          urban::log::Level::Info, wl);
    }
#else
    std::fprintf(stderr, "%s", line);
    if (gpu_sink_owned_) {
      char wl[8192];
      if (gpu_sink_owned_->format_window(
              wl, sizeof(wl), stats_.present_count) > 0)
        std::fprintf(stderr, "%s\n", wl);
    }
#endif
    rt42d_prev_disp_t_ = rt42d_disp_trans_;
    rt42d_prev_swap_t_ = rt42d_swap_trans_;
    rt42d_prev_corr_t_ = rt42d_corr_trans_;
    rt42d_prev_snapc_ = rt42d_snap_complete_;
    rt42d_prev_snapd_ = rt42d_snap_drawing_;
    rt42d_prev_newc_ = rt42d_new_complete_;
    rt43_prev_recap_attempt_ = rt43_recap_attempt_;
    rt43_prev_recap_ok_ = rt43_recap_ok_;
    rt44_prev_menu_attempt_ = rt44_menu_recap_attempt_;
    rt44_prev_menu_ok_ = rt44_menu_recap_ok_;
    rt44_prev_false_ok_ = rt44_false_ok_;
    rt44_prev_true_ok_ = rt44_true_ok_;
    rt43_prev_liveexp_ = rt43_live_expired_;
    rt56_prev_held_ = rt56_held_shown_;
    rt56_prev_blocked_ = rt56_blocked_partial_;
    rt56_prev_live_ = rt56_live_partial_;
    rt56d_prev_cpu_attempt_ = rt56d_cpu_fallback_attempt_;
    rt56d_prev_cpu_ok_ = rt56d_cpu_fallback_ok_;
    rt56d_prev_cpu_cache_ = rt56d_cpu_fallback_cache_;
    rt56d_prev_cpu_fail_ = rt56d_cpu_fallback_fail_;
    rt56d_prev_renew_ = rt56d_renew_complete_;
    rt68_prev_snap_blocked_ = rt68_snap_inc_blocked_;
    rt68_prev_snap_black_ = rt68_snap_inc_black_;
    rt68_prev_snap_invalid_ = rt68_snap_inc_invalid_;
    rt68_prev_snap_prepare_ = rt68_snap_inc_prepare_;
    rt68_prev_source_switch_ = rt68_source_switch_;
    rt68_prev_hud_divergent_ = rt68_hud_divergent_;
    rt69_prev_repeat_ = rt69_repeat_;
    rt69_prev_retry_ = rt69_prepare_retry_;
    rt69_prev_cpu_fb_ = rt69_cpu_fallback_;
    rt43_age_win_max_ = 0;
    rt22_prev_direct_ = stats_.direct_frame;
    rt22_prev_prepare_fail_ = stats_.rt11_direct_prepare_fail;
    rt22_prev_gated_ = direct_hyst_.gated;
    rt22_prev_switches_ = source_tracker_.switches;
    rt22_prev_held_ = source_tracker_.held_shown;
    rt22_prev_cache_ = source_tracker_.cache_shown;
    rt22_prev_parity_ = stats_.rt21_parity_frame;
    rt23_prev_draw_ = stats_.rt23_phase_drawing;
    rt23_prev_complete_ = stats_.rt23_phase_complete;
    rt23_prev_held_ = stats_.rt23_held_shown;
    rt23_prev_snap_ = stats_.rt23_snapshots;
    rt23_prev_stale_ = stats_.rt23_stale_live;
    rt23_prev_snapinv_ = stats_.rt23_snap_invalid;
    rt27_prev_snapblack_ = stats_.rt27_snap_black;
    rt28_prev_stale_exp_ = stats_.rt28_stale_expired;
    rt28_prev_stale_nosnap_ = stats_.rt28_stale_nosnap;
    rt28_prev_stale_key_ = stats_.rt28_stale_key;
    stats_.rt29_draw_streak_max = stats_.rt29_draw_streak;
    rt22_prev_suspect_ = stats_.rt21_suspect_not_adopted;
    rt22_prev_guard_ = stats_.rt21_held_guard_shown;
    for (int i = 0; i < 6; ++i) rt22_hist_[i] = 0;
    rt22_max_ms_ = rt22_sum_ms_ = rt22_n_ = 0;
  }
  void note_source(GpuPresentSource src) {
    source_tracker_.note(src);
    stats_.rt21_switches = source_tracker_.switches;
    stats_.rt21_to_direct = source_tracker_.to_direct;
    stats_.rt21_to_non_direct = source_tracker_.to_non_direct;
    stats_.rt21_direct_gated = direct_hyst_.gated;
  }
  void append_qword(const uint8_t* bytes) {
    if (raw_batch_.push_qword(bytes)) flush_raw_batch();
  }
  void flush_raw_batch() {
    if (raw_batch_.empty()) return;
    core_.feed(raw_batch_.data(), raw_batch_.size());
    stats_.raw_qwords_fed += raw_batch_.size();
    ++stats_.raw_batch_flushes;
    stats_.last_unsupported_mask = core_.stats().unsupported_mask;
    ++content_seq_;
    dirty_ = true;
    raw_batch_.clear();
  }
  std::vector<uint8_t> gif_capture_;
  bool gif_capture_enabled_ = false;
  bool nz_log_enabled_ = true; // build diagnostica: GS-NZ ligado por padrao (declarado)
  GSVSyncRegs last_vsync_{};
  bool has_vsync_ = false;
  uint64_t latest_dispfb1_ = 0;
  uint64_t latest_dispfb2_ = 0;
  uint64_t latest_display1_ = 0;
  uint64_t latest_display2_ = 0;
  uint64_t latest_pmode_ = 0;
  uint64_t content_seq_ = 0;
  uint64_t rt68_last_counted_content_ = 0;
  bool rt68_last_counted_valid_ = false;
  bool dirty_ = true;
  uint64_t last_scanout_key_ = ~0ull;
  std::vector<uint32_t> held_frame_;
  uint32_t held_w_ = 0, held_h_ = 0, held_age_ = 0;
  mutable GsNovoBackendStats stats_{};
  // rt42 (fim da classe): instrumentacao barrier por janela.
  std::function<uint64_t()> barrier_count_cb_;
  uint64_t rt42_prev_barrier_ = 0;
  // rt42d gate GPT: prova captura swap real (so leitura).
  int rt42d_prev_drawing_ = -1; uint32_t rt42d_prev_disp_ = 0;
  uint64_t rt42d_disp_trans_ = 0, rt42d_swap_trans_ = 0;
  uint64_t rt42d_snap_complete_ = 0, rt42d_snap_drawing_ = 0;
  uint64_t rt42d_new_captures_ = 0, rt42d_new_complete_ = 0;
  uint64_t rt42d_corr_trans_ = 0, rt42d_held_age_max_ = 0;
  uint64_t rt42d_last_disp_present_ = ~0ull;
  // rt42d gate por janela: prev p/ delta rt42dwin (so leitura).
  uint64_t rt42d_prev_disp_t_ = 0, rt42d_prev_swap_t_ = 0;
  uint64_t rt42d_prev_corr_t_ = 0, rt42d_prev_snapc_ = 0;
  uint64_t rt42d_prev_snapd_ = 0, rt42d_prev_newc_ = 0;
  // rt43 recaptura vsync guest/DISPFB estavel sem GIF novo.
  bool rt43_snap_content_valid_ = false;
  uint64_t rt43_snap_content_ = 0, rt43_snap_vsync_ = 0;
  uint32_t rt43_snap_disp_ = 0;
  uint64_t rt43_recap_attempt_ = 0, rt43_recap_ok_ = 0;
  uint64_t rt43_live_expired_ = 0;
  uint64_t rt56_held_shown_ = 0, rt56_blocked_partial_ = 0;
  uint64_t rt56_live_partial_ = 0;
  uint64_t rt56_prev_held_ = 0, rt56_prev_blocked_ = 0;
  // rt68 pisca5-7: motivo snapshot incompleto, troca de
  // fonte present, HUD/conteudo divergente held x snapshot.
  uint64_t rt68_snap_inc_blocked_ = 0, rt68_snap_inc_black_ = 0;
  uint64_t rt68_snap_inc_invalid_ = 0, rt68_snap_inc_prepare_ = 0;
  uint64_t rt68_source_switch_ = 0, rt68_hud_divergent_ = 0;
  uint64_t rt68_prev_snap_blocked_ = 0, rt68_prev_snap_black_ = 0;
  uint64_t rt68_prev_snap_invalid_ = 0, rt68_prev_snap_prepare_ = 0;
  uint64_t rt68_prev_source_switch_ = 0;
  uint64_t rt68_prev_hud_divergent_ = 0;
  int rt68_prev_source_mode_ = -1;
  // rt69 Frente A autoridade unica present fonte unica.
  uint64_t rt69_repeat_ = 0, rt69_prepare_retry_ = 0;
  uint64_t rt69_cpu_fallback_ = 0, rt69_repeat_streak_ = 0;
  uint64_t rt69_prev_repeat_ = 0, rt69_prev_retry_ = 0;
  uint64_t rt69_prev_cpu_fb_ = 0;
  uint64_t rt56_prev_live_ = 0;
  uint64_t rt56d_cpu_fallback_attempt_ = 0;
  uint64_t rt56d_cpu_fallback_ok_ = 0;
  uint64_t rt56d_cpu_fallback_cache_ = 0;
  uint64_t rt56d_cpu_fallback_fail_ = 0;
  uint64_t rt56d_renew_complete_ = 0;
  uint64_t rt56d_prev_cpu_attempt_ = 0, rt56d_prev_cpu_ok_ = 0;
  uint64_t rt56d_prev_cpu_cache_ = 0;
  uint64_t rt56d_prev_cpu_fail_ = 0, rt56d_prev_renew_ = 0;
  bool rt56d_cpu_fallback_pending_ = false;
  uint64_t rt43_age_win_max_ = 0;
  uint64_t rt43_prev_recap_attempt_ = 0;
  uint64_t rt43_prev_recap_ok_ = 0, rt43_prev_liveexp_ = 0;
  uint64_t rt44_menu_recap_attempt_ = 0;
  uint64_t rt44_menu_recap_ok_ = 0;
  uint64_t rt44_prev_menu_attempt_ = 0, rt44_prev_menu_ok_ = 0;
  uint64_t rt44_false_ok_ = 0, rt44_true_ok_ = 0;
  uint64_t rt44_prev_false_ok_ = 0, rt44_prev_true_ok_ = 0;
};

}  // namespace ur::gs
