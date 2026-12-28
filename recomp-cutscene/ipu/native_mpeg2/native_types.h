// Minimal replacement for GT3 Revisited's base/bytes.h, for the vendored
// MPEG-2 decoder (MIT, see LICENSE-GT3-REVISITED-MIT.txt). Only what the
// decoder uses: integer aliases, Bytes, FormatError.
#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace gt3r {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using s8 = std::int8_t;
using s16 = std::int16_t;
using s32 = std::int32_t;
using s64 = std::int64_t;

using Bytes = std::vector<u8>;

// Thrown by the decoder on malformed syntax; callers treat it as "skip
// this unit/picture and resynchronise".
struct FormatError : std::runtime_error {
    explicit FormatError(const std::string& m) : std::runtime_error(m) {}
    explicit FormatError(const char* m) : std::runtime_error(m) {}
};

} // namespace gt3r
