#ifndef TELEFON_CALL_AUDIO_H
#define TELEFON_CALL_AUDIO_H

#include "i2s_output.h"

namespace telefon {

// Bounded receive buffer for 8 kHz PCMU, rendered to both 48 kHz I2S channels.
class CallAudio {
 public:
  bool begin(int bitClock, int wordClock, int dataOut);
  void receive(const uint8_t* data, size_t length, uint16_t sequence, uint32_t timestamp);
  void poll();
  void reset();
  uint32_t playedSamples() const { return playedSamples_; }
  uint32_t droppedPackets() const { return droppedPackets_; }

 private:
  void enqueue(int16_t sample);
  static const size_t kCapacity = 1600;
  I2sOutput output_;
  bool active_ = false;
  int16_t queue_[kCapacity];
  size_t head_ = 0;
  size_t count_ = 0;
  bool buffering_ = true;
  bool havePacket_ = false;
  uint16_t lastSequence_ = 0;
  uint32_t nextTimestamp_ = 0;
  unsigned repeat_ = 0;
  int32_t sample_ = 0;
  int32_t block_[128 * 2];
  size_t offset_ = sizeof(block_);
  uint32_t playedSamples_ = 0;
  uint32_t droppedPackets_ = 0;
};

}  // namespace telefon

#endif
