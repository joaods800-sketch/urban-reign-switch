// src/gs/depth.hpp
// Logical and physical depth storage adapters for the reference GS rasterizer.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>
#include "gs/vram.hpp"

namespace ur::gs {

enum class DepthFunc : uint8_t {
  Never = 0,
  Always = 1,
  Gequal = 2,
  Greater = 3,
};

class DepthPlane {
 public:
  DepthPlane() = default;
  DepthPlane(int width, int height, uint32_t clear_value = 0)
      : width_(width), height_(height), clear_value_(clear_value),
        values_(checked_size(width, height), clear_value) {}

  void resize(int width, int height) {
    if (width == width_ && height == height_) return;
    std::vector<uint32_t> next(checked_size(width, height), clear_value_);
    const int copy_w = std::min(width_, width);
    const int copy_h = std::min(height_, height);
    for (int y = 0; y < copy_h; ++y)
      for (int x = 0; x < copy_w; ++x)
        next[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] =
            values_[static_cast<size_t>(y) * static_cast<size_t>(width_) + static_cast<size_t>(x)];
    width_ = width;
    height_ = height;
    values_.swap(next);
  }

  void clear(uint32_t value = 0) {
    clear_value_ = value;
    std::fill(values_.begin(), values_.end(), value);
  }

  uint32_t get(int x, int y) const {
    if (!inside(x, y)) return clear_value_;
    return values_[index(x, y)];
  }

  void put(int x, int y, uint32_t z) {
    if (inside(x, y)) values_[index(x, y)] = z;
  }

  int width() const { return width_; }
  int height() const { return height_; }

 private:
  static size_t checked_size(int width, int height) {
    if (width <= 0 || height <= 0) return 0;
    return static_cast<size_t>(width) * static_cast<size_t>(height);
  }
  bool inside(int x, int y) const {
    return x >= 0 && y >= 0 && x < width_ && y < height_;
  }
  size_t index(int x, int y) const {
    return static_cast<size_t>(y) * static_cast<size_t>(width_) + static_cast<size_t>(x);
  }

  int width_ = 0;
  int height_ = 0;
  uint32_t clear_value_ = 0;
  std::vector<uint32_t> values_;
};


// Physical PSMZ32 view over the GS's single VRAM allocation.
class VramZ32Plane {
 public:
  VramZ32Plane() = default;
  VramZ32Plane(Vram& vram, uint32_t zbp, uint32_t zbw, int width, int height) {
    configure(vram, zbp, zbw, width, height);
  }
  void configure(Vram& vram, uint32_t zbp, uint32_t zbw, int width, int height) {
    vram_ = &vram; zbp_ = zbp; zbw_ = zbw; width_ = width; height_ = height;
  }
  uint32_t get(int x, int y) const {
    if (!vram_ || !inside(x, y)) return 0;
    return vram_->z32_get(zbp_, zbw_, static_cast<uint32_t>(x), static_cast<uint32_t>(y));
  }
  void put(int x, int y, uint32_t z) {
    if (!vram_ || !inside(x, y)) return;
    vram_->z32_put(zbp_, zbw_, static_cast<uint32_t>(x), static_cast<uint32_t>(y), z);
  }
 private:
  bool inside(int x, int y) const {
    return x >= 0 && y >= 0 && x < width_ && y < height_;
  }
  Vram* vram_ = nullptr;
  uint32_t zbp_ = 0, zbw_ = 1;
  int width_ = 0, height_ = 0;
};

template <class ColorSink, class DepthStore = DepthPlane>
struct GsDepthSink {
  ColorSink& color;
  DepthStore& depth;
  bool test_enabled;
  bool write_enabled;
  DepthFunc func;

  uint32_t get(int x, int y) const { return color.get(x, y); }

  bool passes(uint32_t incoming, uint32_t stored) const {
    switch (func) {
      case DepthFunc::Never: return false;
      case DepthFunc::Always: return true;
      case DepthFunc::Gequal: return incoming >= stored;
      case DepthFunc::Greater: return incoming > stored;
    }
    return false;
  }

  void put(int x, int y, uint32_t rgba) { put(x, y, rgba, 0); }

  void put(int x, int y, uint32_t rgba, uint32_t z) {
    if (test_enabled && !passes(z, depth.get(x, y))) return;
    color.put(x, y, rgba);
    if (write_enabled) depth.put(x, y, z);
  }
};

}  // namespace ur::gs
