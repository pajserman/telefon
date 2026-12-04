#include <Arduino.h>
#include <driver/i2s.h>
#include <cmath>
#include <cstring>

#include "../telefon_esp32/dac_test.h"

uint32_t testTime = 0;
TestSerial Serial;
namespace fakeI2s {
std::vector<uint8_t> output;
int pinResult = ESP_OK;
int writeResult = ESP_OK;
bool installed = false;
bool blocked = false;
unsigned writes = 0;
bool waited = false;
}  // namespace fakeI2s

namespace {

int failures = 0;
#define CHECK(condition) \
  do { \
    if (!(condition)) { \
      std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++failures; \
    } \
  } while (0)

void testContinuousToneAcrossPartialAndBlockedWrites() {
  telefon::DacTest dac;
  CHECK(dac.begin(26, 25, 22));
  // One second, including repeated nonblocking writes that cannot accept data.
  for (unsigned i = 0; fakeI2s::output.size() < 48000 * 8 && i < 3000; ++i) {
    fakeI2s::blocked = i % 5 == 0;
    unsigned before = fakeI2s::writes;
    dac.poll();
    CHECK(fakeI2s::writes == before + 1);
  }
  CHECK(fakeI2s::output.size() == 48000 * 8);
  CHECK(!fakeI2s::waited);
  double maxError = 0;
  for (size_t frame = 0; frame < fakeI2s::output.size() / 8; ++frame) {
    int32_t left, right;
    std::memcpy(&left, &fakeI2s::output[frame * 8], sizeof(left));
    std::memcpy(&right, &fakeI2s::output[frame * 8 + 4], sizeof(right));
    CHECK(left == right);
    double expected = std::sin(2 * 3.141592653589793 * 440 * frame / 48000);
    double error = std::fabs(left / 268435456.0 - expected);
    if (error > maxError) maxError = error;
  }
  CHECK(maxError < 0.0001);
  dac.stop();
  CHECK(!fakeI2s::installed);
  unsigned before = fakeI2s::writes;
  dac.poll();
  CHECK(fakeI2s::writes == before);
}

void testFailuresAreReportedAndReleaseDriver() {
  telefon::DacTest dac;
  fakeI2s::pinResult = ESP_FAIL;
  CHECK(!dac.begin(26, 25, 22));
  CHECK(!fakeI2s::installed);
  CHECK(Serial.output.find("cannot configure DAC") != std::string::npos);
  fakeI2s::pinResult = ESP_OK;
  CHECK(dac.begin(26, 25, 22));
  fakeI2s::writeResult = ESP_FAIL;
  dac.poll();
  CHECK(!fakeI2s::installed);
  CHECK(Serial.output.find("DAC I2S write failed") != std::string::npos);
  fakeI2s::writeResult = ESP_OK;
}

}  // namespace

int main() {
  testContinuousToneAcrossPartialAndBlockedWrites();
  testFailuresAreReportedAndReleaseDriver();
  if (failures) return 1;
  std::puts("All DAC tone continuity, level, stereo, and failure tests passed.");
}
