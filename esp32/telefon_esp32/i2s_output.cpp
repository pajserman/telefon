#include "i2s_output.h"

#include <Arduino.h>
#include <driver/i2s.h>

namespace telefon {
namespace {
const i2s_port_t kPort = I2S_NUM_0;
}

bool I2sOutput::begin(int bitClock, int wordClock, int dataOut) {
  if (active_) {
    Serial.println("error: DAC I2S is already running");
    return false;
  }
  i2s_config_t config = {};
  config.mode = static_cast<i2s_mode_t>(I2S_MODE_MASTER | I2S_MODE_TX);
  config.sample_rate = 48000;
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
  active_ = true;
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
    stop();
    return false;
  }
  return true;
}

bool I2sOutput::write(const uint8_t* data, size_t length, size_t& written) {
  written = 0;
  if (!active_) return false;
  esp_err_t result = i2s_write(kPort, data, length, &written, 0);
  if (result == ESP_OK || result == ESP_ERR_TIMEOUT) return true;
  Serial.printf("error: DAC I2S write failed: %d\n", result);
  stop();
  return false;
}

void I2sOutput::clear() {
  if (!active_) return;
  esp_err_t result = i2s_zero_dma_buffer(kPort);
  if (result != ESP_OK) {
    Serial.printf("error: cannot clear DAC I2S: %d\n", result);
    stop();
  }
}

void I2sOutput::stop() {
  if (!active_) return;
  active_ = false;
  esp_err_t result = i2s_driver_uninstall(kPort);
  if (result != ESP_OK) Serial.printf("error: cannot stop DAC I2S: %d\n", result);
}

}  // namespace telefon
