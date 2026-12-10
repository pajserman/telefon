#include "call_audio.h"

#include <Arduino.h>

namespace telefon {
namespace {

int16_t decodeUlaw(uint8_t value) {
  value = static_cast<uint8_t>(~value);
  int magnitude = ((value & 0x0f) << 3) + 0x84;
  magnitude <<= (value & 0x70) >> 4;
  return static_cast<int16_t>((value & 0x80) ? 0x84 - magnitude : magnitude - 0x84);
}

}  // namespace

bool CallAudio::begin(int bitClock, int wordClock, int dataOut) {
  if (!output_.begin(bitClock, wordClock, dataOut)) return false;
  active_ = true;
  reset();
  Serial.printf("Call audio: PCMU -> I2S stereo 48000 Hz; BCK=%d LCK=%d DIN=%d\n",
                bitClock, wordClock, dataOut);
  return true;
}

void CallAudio::reset() {
  head_ = count_ = 0;
  buffering_ = true;
  havePacket_ = false;
  repeat_ = 0;
  sample_ = 0;
  offset_ = sizeof(block_);
  playedSamples_ = droppedPackets_ = 0;
  output_.clear();
}

void CallAudio::enqueue(int16_t sample) {
  queue_[(head_ + count_) % kCapacity] = sample;
  ++count_;
}

void CallAudio::receive(const uint8_t* data, size_t length,
                        uint16_t sequence, uint32_t timestamp) {
  if (!active_) return;
  if (!length || length > 320) {
    ++droppedPackets_;
    Serial.println("error: call audio packet must contain 1-320 PCMU samples");
    return;
  }
  if (havePacket_ && (sequence == lastSequence_ ||
      static_cast<uint16_t>(sequence - lastSequence_) >= 0x8000)) {
    ++droppedPackets_;
    return;
  }
  uint32_t gap = havePacket_ ? timestamp - nextTimestamp_ : 0;
  if (gap > 640 || count_ + gap + length > kCapacity) {
    // Resync after a long gap, stream restart, or overrun rather than add latency.
    reset();
    ++droppedPackets_;
    Serial.println("error: call audio discontinuity or buffer overflow; resynchronizing");
    gap = 0;
  }
  while (gap--) enqueue(0);
  for (size_t i = 0; i < length; ++i) enqueue(decodeUlaw(data[i]));
  havePacket_ = true;
  lastSequence_ = sequence;
  nextTimestamp_ = timestamp + static_cast<uint32_t>(length);
}

void CallAudio::poll() {
  if (!active_) return;
  // Two bounded writes per loop keep DMA fed without waiting for free space.
  for (unsigned attempt = 0; attempt < 2; ++attempt) {
    if (offset_ == sizeof(block_)) {
      for (size_t frame = 0; frame < 128; ++frame) {
        if (repeat_ == 0) {
          if (buffering_ && count_ >= 320) buffering_ = false;
          sample_ = 0;
          if (!buffering_ && count_) {
            // Quarter-scale gain; multiply instead of left-shifting negative PCM.
            sample_ = static_cast<int32_t>(queue_[head_]) * 16384;
            head_ = (head_ + 1) % kCapacity;
            --count_;
            ++playedSamples_;
          } else {
            buffering_ = true;
          }
          repeat_ = 6;
        }
        block_[frame * 2] = block_[frame * 2 + 1] = sample_;
        --repeat_;
      }
      offset_ = 0;
    }
    size_t written = 0;
    if (!output_.write(reinterpret_cast<const uint8_t*>(block_) + offset_,
                       sizeof(block_) - offset_, written)) {
      active_ = false;
      return;
    }
    offset_ += written;
    if (offset_ != sizeof(block_)) return;
  }
}

}  // namespace telefon
