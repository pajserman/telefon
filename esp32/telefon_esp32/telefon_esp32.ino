#include <Arduino.h>

#ifndef TELEFON_DAC_TEST
#define TELEFON_DAC_TEST 0
#endif

#if __has_include("telefon_config.h")
#include "telefon_config.h"
#elif !TELEFON_DAC_TEST
#error "Copy telefon_config.example.h to telefon_config.h and fill in your settings."
#endif

#ifndef TELEFON_DAC_BCK
#define TELEFON_DAC_BCK 26
#endif
#ifndef TELEFON_DAC_LCK
#define TELEFON_DAC_LCK 25
#endif
#ifndef TELEFON_DAC_DIN
#define TELEFON_DAC_DIN 22
#endif

#if TELEFON_DAC_TEST

#include "dac_test.h"

static telefon::DacTest dac;

void setup() {
  Serial.begin(115200);
  Serial.println("\nTelefon standalone DAC test (no Wi-Fi or calls)");
  dac.begin(TELEFON_DAC_BCK, TELEFON_DAC_LCK, TELEFON_DAC_DIN);
}

void loop() {
  dac.poll();
  delay(1);
}

#else

#include "phone_service.h"
#include "serial_console.h"
#include "call_audio.h"

#ifndef TELEFON_AUTO_ANSWER
#define TELEFON_AUTO_ANSWER true
#endif

static telefon::PhoneConfig makeConfig() {
  telefon::PhoneConfig config;
  config.server = TELEFON_SERVER_IP;
  config.number = TELEFON_NUMBER;
  config.password = TELEFON_PASSWORD;
  config.sipPort = TELEFON_SIP_PORT;
  config.rtpPort = TELEFON_RTP_PORT;
  config.toneHz = TELEFON_TEST_TONE_HZ;
  config.autoAnswer = TELEFON_AUTO_ANSWER;
  return config;
}

static telefon::CallAudio audio;

static void onPhoneEvent(telefon::PhoneEvent kind, int code, const std::string& detail);
static void onCallAudio(const uint8_t* data, size_t length, uint16_t sequence, uint32_t timestamp);

static void onPhoneEvent(telefon::PhoneEvent kind, int code, const std::string& detail) {
  if (kind == telefon::PhoneEvent::Media || kind == telefon::PhoneEvent::Ended ||
      kind == telefon::PhoneEvent::Offline)
    audio.reset();
  telefon::SerialConsole::printEvent(kind, code, detail);
}

static void onCallAudio(const uint8_t* data, size_t length, uint16_t sequence, uint32_t timestamp) {
  audio.receive(data, length, sequence, timestamp);
}

static telefon::PhoneService phone(makeConfig(), onPhoneEvent, onCallAudio);
static telefon::SerialConsole console(phone);
static uint32_t lastPlaybackStats = 0;

void setup() {
  Serial.begin(115200);
  Serial.println("\nTelefon ESP32 client (DAC receive audio, mock microphone)");
  Serial.printf("auto-answer %s; sending %u Hz test tone during calls\n",
                TELEFON_AUTO_ANSWER ? "enabled" : "disabled",
                static_cast<unsigned>(TELEFON_TEST_TONE_HZ));
  console.begin();
  if (!audio.begin(TELEFON_DAC_BCK, TELEFON_DAC_LCK, TELEFON_DAC_DIN)) {
    Serial.println("error: phone not started because DAC initialization failed");
    return;
  }
  if (phone.begin(TELEFON_WIFI_SSID, TELEFON_WIFI_PASSWORD))
    Serial.printf("connecting to wifi %s\n", TELEFON_WIFI_SSID);
}

void loop() {
  phone.poll();
  audio.poll();
  console.poll();
  uint32_t time = millis();
  if (phone.calls().media().active && time - lastPlaybackStats >= 5000) {
    lastPlaybackStats = time;
    Serial.printf("DAC playback samples=%lu dropped=%lu\n",
                  static_cast<unsigned long>(audio.playedSamples()),
                  static_cast<unsigned long>(audio.droppedPackets()));
  }
  delay(1);
}

#endif
