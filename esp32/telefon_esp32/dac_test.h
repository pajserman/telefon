#ifndef TELEFON_DAC_TEST_H
#define TELEFON_DAC_TEST_H

#include <cstddef>
#include <cstdint>
#include "i2s_output.h"

namespace telefon {

// Standalone I2S wiring test; independent of Wi-Fi, SIP, and future call audio.
class DacTest {
 public:
  bool begin(int bitClock, int wordClock, int dataOut);
  void poll();
  void stop();

 private:
  bool active_ = false;
  I2sOutput output_;
  uint32_t phase_ = 0;
  int32_t samples_[128 * 2];
  size_t offset_ = sizeof(samples_);
};

}  // namespace telefon

#endif
