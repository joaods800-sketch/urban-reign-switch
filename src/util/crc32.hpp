// src/util/crc32.hpp
#pragma once
#include <cstddef>
#include <cstdint>

namespace ur::util {

inline uint32_t crc32_step(uint32_t crc, uint8_t b) {
  crc ^= b;
  for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  return crc;
}

// Palavras serializadas em little-endian (independe da máquina). or_mask força bits (ex.: alpha).
inline uint32_t crc32_words_le(const uint32_t* p, size_t n, uint32_t or_mask = 0) {
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < n; ++i) {
    const uint32_t w = p[i] | or_mask;
    for (int k = 0; k < 4; ++k) c = crc32_step(c, static_cast<uint8_t>((w >> (8 * k)) & 0xFFu));
  }
  return ~c;
}

}  // namespace ur::util
