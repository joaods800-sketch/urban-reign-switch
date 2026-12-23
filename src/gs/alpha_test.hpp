#pragma once
#include <cstdint>

namespace ur::gs {

enum class AlphaTestFunc : uint8_t {
  Never = 0, Always = 1, Less = 2, Lequal = 3,
  Equal = 4, Gequal = 5, Greater = 6, Notequal = 7,
};

enum class AlphaFailAction : uint8_t {
  Keep = 0, FbOnly = 1, ZbOnly = 2, RgbOnly = 3,
};

struct AlphaTestConfig {
  bool enabled = false;
  AlphaTestFunc func = AlphaTestFunc::Always;
  uint8_t ref = 0;
  AlphaFailAction fail_action = AlphaFailAction::Keep;
};

constexpr AlphaTestConfig decode_alpha_test(uint64_t test_reg) {
  return AlphaTestConfig{
      (test_reg & 1u) != 0,
      static_cast<AlphaTestFunc>((test_reg >> 1) & 0x7u),
      static_cast<uint8_t>((test_reg >> 4) & 0xFFu),
      static_cast<AlphaFailAction>((test_reg >> 12) & 0x3u),
  };
}

constexpr bool alpha_test_passes(AlphaTestFunc func, uint8_t alpha, uint8_t ref) {
  switch (func) {
    case AlphaTestFunc::Never:    return false;
    case AlphaTestFunc::Always:   return true;
    case AlphaTestFunc::Less:     return alpha < ref;
    case AlphaTestFunc::Lequal:   return alpha <= ref;
    case AlphaTestFunc::Equal:    return alpha == ref;
    case AlphaTestFunc::Gequal:   return alpha >= ref;
    case AlphaTestFunc::Greater:  return alpha > ref;
    case AlphaTestFunc::Notequal: return alpha != ref;
  }
  return false;
}

template <class Sink>
struct GsAlphaTestSink {
  Sink& target;
  AlphaTestConfig cfg;

  uint32_t get(int x, int y) const { return target.get(x, y); }
  void put(int x, int y, uint32_t rgba) { put(x, y, rgba, 0); }
  void put(int x, int y, uint32_t rgba, uint32_t z) {
    const uint8_t alpha = static_cast<uint8_t>(rgba >> 24);
    if (!cfg.enabled || alpha_test_passes(cfg.func, alpha, cfg.ref)) {
      target.put(x, y, rgba, z);
      return;
    }
    switch (cfg.fail_action) {
      case AlphaFailAction::Keep: return;
      case AlphaFailAction::FbOnly: target.put(x, y, rgba); return;
      case AlphaFailAction::ZbOnly: target.put(x, y, target.get(x, y), z); return;
      case AlphaFailAction::RgbOnly: {
        const uint32_t dst = target.get(x, y);
        target.put(x, y, (dst & 0xFF000000u) | (rgba & 0x00FFFFFFu));
        return;
      }
    }
  }
};

}  // namespace ur::gs
