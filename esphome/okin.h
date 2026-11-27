// Okin serial envelope used by "LP BED CONTROL" (Leggett & Platt Prodigy 2.0)
// over Bluetooth Classic SPP. See docs/protocol.md.
#pragma once

#include <cstdint>
#include <vector>

// Host -> bed: E5 FE 16 + 32-bit big-endian button word + checksum, where all
// eight bytes sum to 0xFF (mod 256). Word 0 = no button (release / status poll).
inline std::vector<uint8_t> okin_frame(uint32_t word) {
  std::vector<uint8_t> f = {0xE5, 0xFE, 0x16, (uint8_t) (word >> 24), (uint8_t) (word >> 16),
                            (uint8_t) (word >> 8), (uint8_t) word};
  uint8_t sum = 0;
  for (uint8_t b : f)
    sum += b;
  f.push_back((uint8_t) (0xFF - sum));
  return f;
}

// Bed -> host: E6 FE 16 + 5 payload bytes + checksum (nine bytes sum to 0xFF).
// The serial stream has no packet boundaries, so feed it byte by byte.
class OkinParser {
 public:
  // Returns true when a complete, checksum-valid reply has been read; its five
  // payload bytes are then in payload[].
  bool feed(uint8_t b) {
    static const uint8_t HEADER[3] = {0xE6, 0xFE, 0x16};
    if (this->len_ < 3) {
      if (b == HEADER[this->len_]) {
        this->buf_[this->len_++] = b;
      } else {
        this->len_ = (b == HEADER[0]) ? 1 : 0;
        if (this->len_)
          this->buf_[0] = b;
      }
      return false;
    }
    this->buf_[this->len_++] = b;
    if (this->len_ < 9)
      return false;
    this->len_ = 0;
    uint8_t sum = 0;
    for (uint8_t x : this->buf_)
      sum += x;
    if (sum != 0xFF)
      return false;
    for (int i = 0; i < 5; i++)
      this->payload[i] = this->buf_[3 + i];
    return true;
  }

  uint8_t payload[5] = {0, 0, 0, 0, 0xFF};

 protected:
  uint8_t buf_[9] = {};
  uint8_t len_ = 0;
};
