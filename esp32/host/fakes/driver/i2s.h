#ifndef TELEFON_TEST_I2S_H
#define TELEFON_TEST_I2S_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

using esp_err_t = int;
using i2s_port_t = int;
using i2s_mode_t = int;
enum {
  ESP_OK = 0, ESP_ERR_TIMEOUT = 1, ESP_FAIL = 2,
  I2S_NUM_0 = 0, I2S_MODE_MASTER = 1, I2S_MODE_TX = 2,
  I2S_BITS_PER_SAMPLE_32BIT = 32, I2S_CHANNEL_FMT_RIGHT_LEFT = 0,
  I2S_COMM_FORMAT_STAND_I2S = 1, I2S_PIN_NO_CHANGE = -1
};

struct i2s_config_t {
  int mode;
  uint32_t sample_rate;
  int bits_per_sample;
  int channel_format;
  int communication_format;
  int dma_buf_count;
  int dma_buf_len;
  bool tx_desc_auto_clear;
};

struct i2s_pin_config_t {
  int mck_io_num;
  int bck_io_num;
  int ws_io_num;
  int data_out_num;
  int data_in_num;
};

namespace fakeI2s {
extern std::vector<uint8_t> output;
extern int pinResult;
extern int writeResult;
extern bool installed;
extern bool blocked;
extern unsigned writes;
extern bool waited;
}  // namespace fakeI2s

inline esp_err_t i2s_driver_install(i2s_port_t, const i2s_config_t*, int, void*) {
  fakeI2s::installed = true;
  return ESP_OK;
}
inline esp_err_t i2s_set_pin(i2s_port_t, const i2s_pin_config_t*) { return fakeI2s::pinResult; }
inline esp_err_t i2s_zero_dma_buffer(i2s_port_t) { return ESP_OK; }
inline esp_err_t i2s_driver_uninstall(i2s_port_t) {
  fakeI2s::installed = false;
  return ESP_OK;
}
inline esp_err_t i2s_write(i2s_port_t, const void* data, size_t size, size_t* written, int timeout) {
  ++fakeI2s::writes;
  if (timeout) fakeI2s::waited = true;
  *written = 0;
  if (fakeI2s::writeResult != ESP_OK) return fakeI2s::writeResult;
  if (fakeI2s::blocked) return ESP_ERR_TIMEOUT;
  *written = std::min(size, size_t(256));
  const uint8_t* bytes = static_cast<const uint8_t*>(data);
  fakeI2s::output.insert(fakeI2s::output.end(), bytes, bytes + *written);
  return ESP_OK;
}

#endif
