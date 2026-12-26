// tests/test_xfer.cpp
// Upload IMAGE por PSM, LOCAL->LOCAL, CLUT e TEXA.
#include <algorithm>
#include <vector>

#include "check.hpp"
#include "gs/clut.hpp"
#include "gs/vram.hpp"
#include "gs/xfer.hpp"
#include "util/crc32.hpp"

using namespace ur::gs;
using ur::util::crc32_words_le;

static uint32_t pv(uint32_t x, uint32_t y) {
  uint32_t h = (x * 2654435761u) ^ (y * 40503u) ^ 0x9E3779B9u;
  h = (h ^ (h >> 13)) * 0x5bd1e995u;
  return h ^ (h >> 15);
}

// serializa os pixels (raster) no fluxo IMAGE
static std::vector<uint8_t> stream(uint32_t psm, uint32_t w, uint32_t h) {
  const uint32_t bpp = sw::psm_stream_bpp(psm);
  std::vector<uint8_t> bytes;
  for (uint32_t y = 0; y < h; ++y)
    for (uint32_t x = 0; x < w; ++x) {
      const uint32_t val = pv(x, y);
      if (bpp == 4) {
        if ((x & 1u) == 0)
          bytes.push_back(static_cast<uint8_t>(val & 0xF));
        else
          bytes.back() |= static_cast<uint8_t>((val & 0xF) << 4);
      } else {
        for (uint32_t k = 0; k < bpp / 8; ++k) bytes.push_back(static_cast<uint8_t>(val >> (8 * k)));
      }
    }
  return bytes;
}

// stream contínuo (nibble do T4/T4H sem padding por linha: vale p/ w ímpar)
static std::vector<uint8_t> stream_lin(uint32_t psm, uint32_t w, uint32_t h) {
  const uint32_t bpp = sw::psm_stream_bpp(psm);
  std::vector<uint8_t> bytes((size_t(w) * h * bpp + 7) / 8, 0);
  size_t px = 0;
  for (uint32_t y = 0; y < h; ++y)
    for (uint32_t x = 0; x < w; ++x, ++px) {
      const uint32_t val = pv(x, y);
      if (bpp == 4)
        bytes[px >> 1] |= static_cast<uint8_t>((val & 0xF) << ((px & 1) * 4));
      else
        for (uint32_t k = 0; k < bpp / 8; ++k)
          bytes[px * (bpp / 8) + k] = static_cast<uint8_t>(val >> (8 * k));
    }
  return bytes;
}

static std::vector<uint32_t> vram_pattern() {
  std::vector<uint32_t> v(kVramWords);
  for (uint32_t i = 0; i < kVramWords; ++i) v[i] = pv(i & 0xFFFFu, i >> 16) ^ 0xA5A5A5A5u;
  return v;
}
static size_t vram_diff(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
  size_t bad = 0;
  for (uint32_t i = 0; i < kVramWords; ++i)
    if (a[i] != b[i]) ++bad;
  return bad;
}

// push_span/push_span_bytes (bulk IMAGE em bloco) == push_qword, todos
// os PSM, incl CT24/Z24 24bpp (regressao 22/12: bulk assumia 4B/px e
// corrompia textura CT24), offset x/y, wrap VRAM, spans partidos no
// meio da linha, fonte desalinhada, head parcial via push_byte e
// excesso alem do retangulo.
static void test_push_span_equiv() {
  const uint32_t psms[] = {sw::PSMCT32, sw::PSMCT24, sw::PSMCT16, sw::PSMCT16S,
                           sw::PSMT8,   sw::PSMT4,   sw::PSMT8H,  sw::PSMT4HL,
                           sw::PSMT4HH, sw::PSMZ32,  sw::PSMZ24,  sw::PSMZ16,
                           sw::PSMZ16S};
  const XferRect rects[] = {
      {0, 2, 0, 0, 128, 64, 0},                    // alinhado
      {3, 4, 13, 7, 200, 150, 0},                  // offset x/y
      {kVramWords / 64 - 2, 2, 0, 0, 128, 64, 0},  // wrap no fim da VRAM
      {5, 4, 61, 33, 127, 63, 0},                  // w impar, cruza paginas
      {7, 4, 100, 60, 37, 29, 0},                  // pequeno com offset
  };
  const size_t chunks[] = {1, 3, 7, 16, 5, 1, 64, 2};
  for (uint32_t psm : psms) {
    for (XferRect rect : rects) {
      rect.psm = psm;
      auto bytes = stream_lin(psm, rect.w, rect.h);
      bytes.resize(((bytes.size() + 15) / 16 + 4) * 16, 0xEE);  // padding + excesso
      const size_t nqw = bytes.size() / 16;
      std::vector<uint64_t> qw(nqw * 2);
      for (size_t i = 0; i < bytes.size(); ++i)
        qw[i >> 3] |= uint64_t(bytes[i]) << (8 * (i & 7));
      const auto base = vram_pattern();

      // referencia: push_qword
      auto ref = base;
      {
        HostToLocal h;
        CHECK(h.begin(ref.data(), rect));
        for (size_t i = 0; i < nqw; ++i) h.push_qword(qw[2 * i], qw[2 * i + 1]);
        CHECK(!h.active());
      }
      // span unico
      {
        auto v = base;
        HostToLocal h;
        CHECK(h.begin(v.data(), rect));
        h.push_span(qw.data(), nqw);
        CHECK(!h.active());
        CHECK(vram_diff(ref, v) == 0);
      }
      // spans partidos (remaining confere a cada pedaco)
      {
        auto v = base, vr = base;
        HostToLocal h, hr;
        CHECK(h.begin(v.data(), rect));
        CHECK(hr.begin(vr.data(), rect));
        size_t done = 0, ci = 0;
        while (done < nqw) {
          const size_t take = std::min(chunks[ci++ % 8], nqw - done);
          h.push_span(qw.data() + 2 * done, take);
          for (size_t i = 0; i < take; ++i) hr.push_qword(qw[2 * (done + i)], qw[2 * (done + i) + 1]);
          CHECK(h.remaining() == hr.remaining());
          done += take;
        }
        CHECK(vram_diff(ref, v) == 0);
      }
      // push_span_bytes desalinhado (+1), partido
      {
        std::vector<uint8_t> buf(bytes.size() + 1, 0x5A);
        std::copy(bytes.begin(), bytes.end(), buf.begin() + 1);
        auto v = base;
        HostToLocal h;
        CHECK(h.begin(v.data(), rect));
        size_t done = 0, ci = 0;
        while (done < nqw) {
          const size_t take = std::min(chunks[(ci++ + 3) % 8], nqw - done);
          h.push_span_bytes(buf.data() + 1 + 16 * done, take);
          done += take;
        }
        CHECK(!h.active());
        CHECK(vram_diff(ref, v) == 0);
      }
      // head parcial via push_byte (acc pendente) + span_bytes + cauda
      for (size_t head : {size_t(5), size_t(2)}) {
        auto v = base;
        HostToLocal h;
        CHECK(h.begin(v.data(), rect));
        for (size_t i = 0; i < head; ++i) h.push_byte(bytes[i]);
        const size_t span_qw = (bytes.size() - head) / 16;
        h.push_span_bytes(bytes.data() + head, span_qw);
        for (size_t i = head + span_qw * 16; i < bytes.size(); ++i) h.push_byte(bytes[i]);
        CHECK(!h.active());
        CHECK(vram_diff(ref, v) == 0);
      }
    }
  }
}

// LOCAL->LOCAL em bloco == snapshot pixel a pixel (read_px/write_px)
static void l2l_ref(uint32_t* m, const XferRect& src, const XferRect& dst) {
  std::vector<uint32_t> tmp(size_t(dst.w) * dst.h);
  for (uint32_t y = 0; y < dst.h; ++y)
    for (uint32_t x = 0; x < dst.w; ++x)
      tmp[size_t(y) * dst.w + x] = sw::read_px(m, src.psm, src.bp, src.bw, src.x + x, src.y + y);
  for (uint32_t y = 0; y < dst.h; ++y)
    for (uint32_t x = 0; x < dst.w; ++x)
      sw::write_px(m, dst.psm, dst.bp, dst.bw, dst.x + x, dst.y + y, tmp[size_t(y) * dst.w + x]);
}
static void test_local_to_local_equiv() {
  const uint32_t psms[] = {sw::PSMCT32, sw::PSMCT24, sw::PSMCT16, sw::PSMCT16S,
                           sw::PSMT8,   sw::PSMT4,   sw::PSMT8H,  sw::PSMT4HL,
                           sw::PSMT4HH, sw::PSMZ32,  sw::PSMZ24,  sw::PSMZ16,
                           sw::PSMZ16S};
  const auto base = vram_pattern();
  for (uint32_t psm : psms) {
    // offset dos dois lados, com overlap de VRAM (snapshot)
    auto a = base, b = base;
    const XferRect src{0, 4, 13, 7, 200, 150, psm}, dst{300, 4, 61, 33, 200, 150, psm};
    CHECK(local_to_local(a.data(), src, dst));
    l2l_ref(b.data(), src, dst);
    CHECK(vram_diff(a, b) == 0);
    // identico = no-op
    auto c = base;
    CHECK(local_to_local(c.data(), src, src));
    CHECK(vram_diff(c, base) == 0);
  }
  // paginas inteiras CT32/Z32 (memmove), incl overlap destrutivo
  for (uint32_t psm : {sw::PSMCT32, sw::PSMZ32}) {
    auto a = base, b = base;
    const XferRect src{0, 4, 0, 32, 256, 64, psm}, dst{64, 4, 0, 64, 256, 64, psm};
    CHECK(local_to_local(a.data(), src, dst));
    l2l_ref(b.data(), src, dst);
    CHECK(vram_diff(a, b) == 0);
    auto c = base, d = base;
    const XferRect osrc{0, 4, 0, 0, 256, 128, psm}, odst{32, 4, 0, 32, 256, 128, psm};
    CHECK(local_to_local(c.data(), osrc, odst));
    l2l_ref(d.data(), osrc, odst);
    CHECK(vram_diff(c, d) == 0);
  }
  auto v = base;
  CHECK(local_to_local(v.data(), XferRect{0, 2, 0, 0, 0, 64, sw::PSMT8},
                       XferRect{64, 2, 0, 0, 0, 64, sw::PSMT8}));
  CHECK(!local_to_local(v.data(), XferRect{0, 2, 0, 0, 64, 64, sw::PSMT8},
                        XferRect{64, 2, 0, 0, 64, 64, sw::PSMCT32}));
}

// Upload bandado (linhas disjuntas, familia palavra) == serial,
// incl. span partido em fronteira de linha (2a metade banda) e
// bw estreito demais (nao banda, segue serial correto).
static void test_push_span_banded() {
  BandPool pool(2);
  for (uint32_t psm : {sw::PSMCT32, sw::PSMCT24, sw::PSMT8H, sw::PSMZ32}) {
    const XferRect rect{10, 4, 0, 0, 256, 192, psm};
    auto bytes = stream_lin(psm, rect.w, rect.h);
    bytes.resize(((bytes.size() + 15) / 16) * 16, 0xEE);
    const size_t nqw = bytes.size() / 16;
    std::vector<uint64_t> qw(nqw * 2);
    for (size_t i = 0; i < bytes.size(); ++i)
      qw[i >> 3] |= uint64_t(bytes[i]) << (8 * (i & 7));
    const auto base = vram_pattern();
    auto ref = base;
    {
      HostToLocal h;
      CHECK(h.begin(ref.data(), rect));
      h.push_span(qw.data(), nqw);
      CHECK(h.banded_px() == 0);
    }
    auto v = base;
    {
      HostToLocal h;
      h.set_bands(&pool);
      CHECK(h.begin(v.data(), rect));
      h.push_span(qw.data(), nqw);
      CHECK(!h.active());
      CHECK(h.banded_px() == uint64_t(rect.w) * rect.h);
      CHECK(vram_diff(ref, v) == 0);
    }
    // partido: metade das linhas, depois o resto (banda na 2a)
    auto v2 = base;
    {
      HostToLocal h;
      h.set_bands(&pool);
      CHECK(h.begin(v2.data(), rect));
      const size_t half = nqw / 2;
      h.push_span(qw.data(), half);
      h.push_span(qw.data() + 2 * half, nqw - half);
      CHECK(!h.active());
      CHECK(h.banded_px() > 0);
      CHECK(vram_diff(ref, v2) == 0);
    }
  }
  // bw nao cobre a largura: sem banda, resultado serial identico
  const XferRect narrow{10, 2, 0, 0, 256, 192, sw::PSMCT32};
  auto bytes = stream_lin(sw::PSMCT32, narrow.w, narrow.h);
  const size_t nqw = bytes.size() / 16;
  std::vector<uint64_t> qw(nqw * 2);
  for (size_t i = 0; i < bytes.size(); ++i)
    qw[i >> 3] |= uint64_t(bytes[i]) << (8 * (i & 7));
  const auto base = vram_pattern();
  auto ref = base, v = base;
  { HostToLocal h; CHECK(h.begin(ref.data(), narrow)); h.push_span(qw.data(), nqw); }
  { HostToLocal h; h.set_bands(&pool); CHECK(h.begin(v.data(), narrow));
    h.push_span(qw.data(), nqw); CHECK(h.banded_px() == 0); }
  CHECK(vram_diff(ref, v) == 0);
}

int main() {
  test_push_span_equiv();
  test_push_span_banded();
  test_local_to_local_equiv();
  const struct {
    uint32_t psm;
    uint32_t golden;
  } up[] = {
      {sw::PSMCT32, 0x93E280F2u}, {sw::PSMCT24, 0xB0280DAEu}, {sw::PSMCT16, 0x42F7D1F0u},
      {sw::PSMCT16S, 0x0754AF25u}, {sw::PSMT8, 0xD3801029u},   {sw::PSMT4, 0xE828A7A8u},
      {sw::PSMT8H, 0x8B4ABB32u},  {sw::PSMT4HL, 0xBD24DEBFu}, {sw::PSMT4HH, 0x17251757u},
      {sw::PSMZ32, 0x66C6530Fu},  {sw::PSMZ24, 0xE3A60D8Au},  {sw::PSMZ16, 0x35691EA5u},
      {sw::PSMZ16S, 0x74F7C2A7u},
  };
  for (const auto& c : up) {
    Vram v;
    v.clear(0);
    HostToLocal h;
    CHECK(h.begin(v.data(), XferRect{0, 2, 0, 0, 128, 64, c.psm}));
    const auto bytes = stream(c.psm, 128, 64);
    for (size_t i = 0; i + 16 <= bytes.size(); i += 16) {
      uint64_t lo = 0, hi = 0;
      for (int k = 0; k < 8; ++k) lo |= uint64_t(bytes[i + k]) << (8 * k);
      for (int k = 0; k < 8; ++k) hi |= uint64_t(bytes[i + 8 + k]) << (8 * k);
      h.push_qword(lo, hi);
    }
    CHECK(!h.active());
    CHECK(crc32_words_le(v.data(), 4096) == c.golden);
  }

  // LOCAL->LOCAL T8 com deslocamento
  {
    Vram v;
    v.clear(0);
    for (uint32_t y = 0; y < 64; ++y)
      for (uint32_t x = 0; x < 128; ++x) sw::write_px(v.data(), sw::PSMT8, 0, 2, x, y, pv(x, y));
    CHECK(local_to_local(v.data(), XferRect{0, 2, 5, 3, 100, 40, sw::PSMT8},
                         XferRect{64, 2, 9, 7, 100, 40, sw::PSMT8}));
    size_t bad = 0;
    for (uint32_t y = 0; y < 40; ++y)
      for (uint32_t x = 0; x < 100; ++x)
        if (sw::read_px(v.data(), sw::PSMT8, 64, 2, 9 + x, 7 + y) != (pv(5 + x, 3 + y) & 0xFFu)) ++bad;
    CHECK(bad == 0);
  }

  // T4HH preserva o resto da palavra
  {
    Vram v;
    v.clear(0x11223344u);
    sw::write_px(v.data(), sw::PSMT4HH, 0, 1, 2, 2, 0x7u);
    CHECK(v.data()[sw::ct32_word(0, 1, 2, 2)] == 0x71223344u);
  }

  // CLUT 8 bits (CT32) e 4 bits com CSA
  {
    Vram v;
    v.clear(0);
    const uint32_t cbp = 32;  // bloco 32 = página 1
    for (uint32_t i = 0; i < 256; ++i)
      v.data()[(cbp * 64u + clut32_i8_off(i)) & (kVramWords - 1u)] = pv(i, 7);
    Clut c;
    CHECK(clut_load_csm1(c, v.data(), cbp, 0, 0, true, Texa{}));
    CHECK(crc32_words_le(c.e, 256) == 0x586BA2E9u);
    Clut c4;
    CHECK(clut_load_csm1(c4, v.data(), cbp, 0, 2, false, Texa{}));
    CHECK(c4.e[32] == v.data()[sw::ct32_word(cbp, 1, 0, 0)]);
    CHECK(c4.e[47] == v.data()[sw::ct32_word(cbp, 1, 7, 1)]);
    CHECK(c4.e[0] == 0);  // grupos antes do CSA não são carregados
  }

  // TEXA / expand16
  {
    Texa t;
    t.ta0 = 0x10;
    t.ta1 = 0x80;
    t.aem = false;
    CHECK(expand16(0x7FFFu, t) == 0x10F8F8F8u);
    CHECK(expand16(0xFFFFu, t) == 0x80F8F8F8u);
    t.aem = true;
    CHECK(expand16(0x0000u, t) == 0x00000000u);
    CHECK(expand16(0x8000u, t) == 0x80000000u);
  }
  return TEST_RESULT();
}
