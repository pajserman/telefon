#ifndef TELEFON_TEST_ESP_SYSTEM_H
#define TELEFON_TEST_ESP_SYSTEM_H

#include <cstdint>

inline uint32_t esp_random() {
  static uint32_t next = 0;
  return ++next;
}

#endif
