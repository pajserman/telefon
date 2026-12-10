#include "dac_test.h"

#include <Arduino.h>
#include <cmath>

namespace telefon {
namespace {

const uint32_t kRate = 48000;
const uint32_t kPhaseStep = static_cast<uint32_t>((uint64_t(440) << 32) / kRate);
const double kAmplitude = 268435456.0;  // Approximately -18 dBFS, before amplifier gain.
const double kRadiansPerPhase = 6.283185307179586 / 4294967296.0;

}  // namespace

bool DacTest::begin(int bitClock, int wordClock, int dataOut) {
  if (active_) {
    Serial.println("error: DAC test is already running");
    return false;
  }
  if (!output_.begin(bitClock, wordClock, dataOut)) return false;
  phase_ = 0;
  offset_ = sizeof(samples_);
  active_ = true;
  Serial.printf("DAC test: 440 Hz, -18 dBFS, stereo 48000 Hz; BCK=%d LCK=%d DIN=%d\n",
                bitClock, wordClock, dataOut);
  return true;
}

void DacTest::poll() {
  if (!active_) return;
  if (offset_ == sizeof(samples_)) {
    for (size_t i = 0; i < 128; ++i) {
      int32_t sample = static_cast<int32_t>(std::sin(phase_ * kRadiansPerPhase) * kAmplitude);
      samples_[i * 2] = samples_[i * 2 + 1] = sample;
      phase_ += kPhaseStep;
    }
    offset_ = 0;
  }
  size_t written = 0;
  bool ok = output_.write(reinterpret_cast<const uint8_t*>(samples_) + offset_,
                          sizeof(samples_) - offset_, written);
  offset_ += written;
  // With a zero timeout, full DMA buffers cause normal backpressure.
  if (!ok) stop();
}

void DacTest::stop() {
  if (!active_) return;
  active_ = false;
  output_.stop();
}

}  // namespace telefon
