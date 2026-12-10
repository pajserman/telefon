#include <Arduino.h>
#include <driver/i2s.h>
#include <cstring>

#include "../telefon_esp32/call_audio.h"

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
}

namespace {

int failures = 0;
#define CHECK(condition) \
  do { \
    if (!(condition)) { \
      std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++failures; \
    } \
  } while (0)

int32_t sampleAt(size_t frame, unsigned channel = 0) {
  int32_t value = 0;
  std::memcpy(&value, &fakeI2s::output[frame * 8 + channel * 4], sizeof(value));
  return value;
}

void render(telefon::CallAudio& audio, size_t frames) {
  fakeI2s::output.clear();
  for (unsigned attempt = 0; fakeI2s::output.size() < frames * 8 && attempt < 10000; ++attempt)
    audio.poll();
  CHECK(fakeI2s::output.size() >= frames * 8);
}

void testDecodeStereoResamplingAndNonblockingWrites() {
  telefon::CallAudio audio;
  CHECK(audio.begin(26, 25, 22));
  std::vector<uint8_t> positive(160, 0x80), negative(160, 0x00);
  // Exercise both sequence and timestamp wraparound.
  audio.receive(positive.data(), positive.size(), 65535, 0xffffff60);
  audio.receive(negative.data(), negative.size(), 0, 0);
  fakeI2s::blocked = true;
  unsigned before = fakeI2s::writes;
  audio.poll();
  CHECK(fakeI2s::writes == before + 1);
  fakeI2s::blocked = false;
  render(audio, 320 * 6);
  for (size_t i = 0; i < 320 * 6; ++i) {
    CHECK(sampleAt(i) == (i < 160 * 6 ? 32124 : -32124) * 16384);
    CHECK(sampleAt(i, 1) == sampleAt(i));
  }
  CHECK(!fakeI2s::waited);
  CHECK(audio.playedSamples() == 320);
  audio.reset();
  render(audio, 128);
  for (size_t i = 0; i < 128; ++i) CHECK(sampleAt(i) == 0);
}

void testMissingDuplicateAndOverflowPackets() {
  telefon::CallAudio audio;
  CHECK(audio.begin(26, 25, 22));
  std::vector<uint8_t> packet(160, 0x80);
  audio.receive(packet.data(), packet.size(), 1, 0);
  audio.receive(packet.data(), packet.size(), 1, 0);
  CHECK(audio.droppedPackets() == 1);
  audio.receive(packet.data(), packet.size(), 3, 320);
  render(audio, 480 * 6);
  for (size_t i = 0; i < 480 * 6; ++i)
    CHECK(sampleAt(i) == (i >= 160 * 6 && i < 320 * 6 ? 0 : 32124 * 16384));
  audio.receive(packet.data(), packet.size(), 2, 160);
  CHECK(audio.droppedPackets() == 2);
  audio.reset();
  for (uint16_t i = 0; i < 11; ++i)
    audio.receive(packet.data(), packet.size(), i, uint32_t(i) * 160);
  CHECK(audio.droppedPackets() > 0);
  CHECK(Serial.output.find("buffer overflow") != std::string::npos);
  audio.reset();
  std::vector<uint8_t> silence(320, 0xff);
  audio.receive(silence.data(), silence.size(), 1, 0);
  render(audio, 320 * 6);
  for (size_t i = 0; i < 320 * 6; ++i) CHECK(sampleAt(i) == 0);
}

}

int main() {
  testDecodeStereoResamplingAndNonblockingWrites();
  testMissingDuplicateAndOverflowPackets();
  if (failures) return 1;
  std::puts("Call audio decode, stereo, resampling, loss, reset, and buffering tests passed.");
}
