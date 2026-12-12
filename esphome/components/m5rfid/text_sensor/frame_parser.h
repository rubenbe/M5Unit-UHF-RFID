#pragma once

// Framing for the JRD-4035 (M100) UHF reader. Deliberately free of ESPHome dependencies so it can
// be tested on the host (see tests/frame_parser_test.cpp).
//
// Frame: BB | type | command | length (2, big endian) | parameters | checksum | 7E
// The checksum is the low byte of the sum of type through the last parameter.
//
// The resynchronisation approach follows M5Stack's M5Unit-RFID (MIT).

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace esphome {
namespace m5rfid {

static const uint8_t FRAME_HEADER = 0xBB;
static const uint8_t FRAME_END = 0x7E;
static const size_t FRAME_OVERHEAD = 7;
// Longest parameter accepted. The frames we care about are at most 17 bytes plus a longer EPC; keeping
// this small limits how long a stray header byte can hold up the frames behind it.
static const size_t FRAME_MAX_PARAM = 64;

struct Frame {
  uint8_t type;
  uint8_t command;
  size_t length;
  uint8_t param[FRAME_MAX_PARAM];
};

inline uint8_t frame_checksum(const uint8_t *data, size_t len) {
  uint8_t sum = 0;
  for (size_t i = 0; i < len; i++)
    sum += data[i];
  return sum;
}

/// Collects bytes into frames. Feed one byte with push(), then call next() until it returns false.
class FrameParser {
 public:
  void push(uint8_t byte) {
    // Cannot happen while next() is drained after every push: an incomplete frame is always smaller
    // than the buffer. Kept so that misuse loses data instead of corrupting memory.
    if (this->size_ == sizeof(this->buffer_))
      this->drop_(1);
    this->buffer_[this->size_++] = byte;
  }

  bool next(Frame &out) {
    for (;;) {
      size_t start = 0;
      while (start < this->size_ && this->buffer_[start] != FRAME_HEADER)
        start++;
      this->discard_(start);

      // 0xBB also occurs inside EPCs, so a header only counts once everything else agrees. On any
      // mismatch drop just that byte and search on; nothing that follows it is lost.
      if (this->size_ >= 2 && this->buffer_[1] > 0x02) {
        this->discard_(1);
        continue;
      }
      if (this->size_ < 5)
        return false;
      const size_t length = (size_t(this->buffer_[3]) << 8) | this->buffer_[4];
      if (length > FRAME_MAX_PARAM) {
        this->discard_(1);
        continue;
      }
      const size_t total = length + FRAME_OVERHEAD;
      if (this->size_ < total)
        return false;
      if (this->buffer_[total - 1] != FRAME_END ||
          this->buffer_[total - 2] != frame_checksum(this->buffer_ + 1, length + 4)) {
        this->discard_(1);
        continue;
      }
      out.type = this->buffer_[1];
      out.command = this->buffer_[2];
      out.length = length;
      memcpy(out.param, this->buffer_ + 5, length);
      this->drop_(total);
      return true;
    }
  }

  /// Number of bytes thrown away since the last call.
  uint32_t take_discarded() {
    const uint32_t count = this->discarded_;
    this->discarded_ = 0;
    return count;
  }

 protected:
  void drop_(size_t count) {
    this->size_ -= count;
    memmove(this->buffer_, this->buffer_ + count, this->size_);
  }
  void discard_(size_t count) {
    if (count == 0)
      return;
    this->discarded_ += count;
    this->drop_(count);
  }

  uint8_t buffer_[FRAME_MAX_PARAM + FRAME_OVERHEAD];
  size_t size_{0};
  uint32_t discarded_{0};
};

/// Builds a command frame in out, which must hold len + FRAME_OVERHEAD bytes. Returns the frame size.
inline size_t build_command(uint8_t *out, uint8_t command, const uint8_t *param, size_t len) {
  out[0] = FRAME_HEADER;
  out[1] = 0x00;
  out[2] = command;
  out[3] = len >> 8;
  out[4] = len & 0xFF;
  for (size_t i = 0; i < len; i++)
    out[5 + i] = param[i];
  out[5 + len] = frame_checksum(out + 1, len + 4);
  out[6 + len] = FRAME_END;
  return len + FRAME_OVERHEAD;
}

}  // namespace m5rfid
}  // namespace esphome
