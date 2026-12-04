#include "dac_test.h"

#include <Arduino.h>
#include <driver/i2s.h>
#include <cmath>

namespace telefon {
namespace {

const i2s_port_t kPort = I2S_NUM_0;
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
  i2s_config_t config = {};
  config.mode = static_cast<i2s_mode_t>(I2S_MODE_MASTER | I2S_MODE_TX);
  config.sample_rate = kRate;
  config.bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT;
  config.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  config.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  config.dma_buf_count = 4;
  config.dma_buf_len = 128;
  config.tx_desc_auto_clear = true;
  esp_err_t result = i2s_driver_install(kPort, &config, 0, nullptr);
  if (result != ESP_OK) {
    Serial.printf("error: cannot initialize DAC I2S: %d\n", result);
    return false;
  }
  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  pins.bck_io_num = bitClock;
  pins.ws_io_num = wordClock;
  pins.data_out_num = dataOut;
  pins.data_in_num = I2S_PIN_NO_CHANGE;
  result = i2s_set_pin(kPort, &pins);
  if (result == ESP_OK) result = i2s_zero_dma_buffer(kPort);
  if (result != ESP_OK) {
    Serial.printf("error: cannot configure DAC I2S pins/buffers: %d\n", result);
    esp_err_t cleanup = i2s_driver_uninstall(kPort);
    if (cleanup != ESP_OK) Serial.printf("error: cannot release DAC I2S: %d\n", cleanup);
    return false;
  }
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
  esp_err_t result = i2s_write(kPort, reinterpret_cast<const uint8_t*>(samples_) + offset_,
                             sizeof(samples_) - offset_, &written, 0);
  offset_ += written;
  // With a zero timeout, full DMA buffers cause normal backpressure.
  if (result != ESP_OK && result != ESP_ERR_TIMEOUT) {
    Serial.printf("error: DAC I2S write failed: %d\n", result);
    stop();
  }
}

void DacTest::stop() {
  if (!active_) return;
  active_ = false;
  esp_err_t result = i2s_driver_uninstall(kPort);
  if (result != ESP_OK) Serial.printf("error: cannot stop DAC I2S: %d\n", result);
}

}  // namespace telefon
