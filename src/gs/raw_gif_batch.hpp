#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace ur::gs {

// Stores complete GIF QWs as two consecutive uint64_t words. The indexing is
// deliberately QW*2: indexing the uint64_t array by QW alone overlaps adjacent
// QWs and corrupts the GIF stream.
class RawGifBatch {
 public:
  static constexpr size_t kCapacityQwords=16384;
  bool push_qword(const uint8_t* bytes) {
    if (!bytes || count_>=kCapacityQwords) return false;
    std::memcpy(words_.data()+count_*2u,bytes,16u);
    ++count_;
    return count_==kCapacityQwords;
  }
  const uint64_t* data() const { return words_.data(); }
  size_t size() const { return count_; }
  bool empty() const { return count_==0; }
  void clear() { count_=0; }
 private:
  std::array<uint64_t,kCapacityQwords*2u> words_{};
  size_t count_=0;
};

} // namespace ur::gs
