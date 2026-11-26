// Telefon ESP32 test client: registers with the Telefon server over Wi-Fi and
// is controlled through the serial monitor. Audio is mocked: a test tone (or
// silence) is sent and received RTP packets are only counted.

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <esp_system.h>

#if __has_include("telefon_config.h")
#include "telefon_config.h"
#else
#error "Copy telefon_config.example.h to telefon_config.h in the telefon_esp32 folder and fill in your settings."
#endif

#include "sip_phone.h"

// Arduino generates function prototypes for .ino files, so helpers use static
// linkage instead of an anonymous namespace.
static const uint32_t kStatsIntervalMs = 5000;

static WiFiUDP sipSocket;
static WiFiUDP rtpSocket;
static IPAddress serverAddress;

class EspPlatform : public telefon::PhonePlatform {
 public:
  void sendSip(const std::string& message) override {
    sipSocket.beginPacket(serverAddress, 5060);
    sipSocket.write(reinterpret_cast<const uint8_t*>(message.data()), message.size());
    sipSocket.endPacket();
  }

  void sendRtp(const std::string& host, uint16_t port, const uint8_t* data, size_t length) override {
    IPAddress address;
    if (!address.fromString(host.c_str())) return;
    rtpSocket.beginPacket(address, port);
    rtpSocket.write(data, length);
    rtpSocket.endPacket();
  }

  uint32_t milliseconds() override { return millis(); }
  uint32_t randomNumber() override { return esp_random(); }

  void event(telefon::PhoneEvent event, int code, const std::string& detail) override {
    Serial.printf("%s code=%d %s\n", telefon::eventLabel(event), code, detail.c_str());
  }
};

static telefon::PhoneConfig makeConfig() {
  telefon::PhoneConfig config;
  config.server = TELEFON_SERVER_IP;
  config.number = TELEFON_NUMBER;
  config.password = TELEFON_PASSWORD;
  config.sipPort = TELEFON_SIP_PORT;
  config.rtpPort = TELEFON_RTP_PORT;
  config.toneHz = TELEFON_TEST_TONE_HZ;
  return config;
}

static EspPlatform platform;
static telefon::SipPhone phone(platform, makeConfig());
static bool online = false;
static bool configValid = false;
static uint32_t lastStats = 0;
static char lineBuffer[64];
static size_t lineLength = 0;
static bool lineOverflow = false;

static void printHelp() {
  Serial.println("Commands: dial NNNN, answer, decline, hangup, status, help, quit");
}

static void printStatus() {
  telefon::MediaStats media = phone.media();
  Serial.printf("status number=%s server=%s wifi=%s ip=%s registration=%s call=%s",
                TELEFON_NUMBER, TELEFON_SERVER_IP, online ? "connected" : "disconnected",
                online ? WiFi.localIP().toString().c_str() : "-",
                phone.registered() ? "ready" : "unavailable", phone.callState());
  if (media.active)
    Serial.printf(" rtp sent=%lu received=%lu", static_cast<unsigned long>(media.sent),
                  static_cast<unsigned long>(media.received));
  Serial.println();
}

static void runCommand(const char* line) {
  switch (phone.run(line)) {
    case telefon::Command::Handled:
      break;
    case telefon::Command::Status:
      printStatus();
      break;
    case telefon::Command::Help:
      printHelp();
      break;
    case telefon::Command::Unknown:
      Serial.println("Unknown command. Use dial NNNN, answer, decline, hangup, status, or quit.");
      break;
  }
}

static void readSerial() {
  while (Serial.available() > 0) {
    char c = static_cast<char>(Serial.read());
    if (c == '\r' || c == '\n') {
      if (lineOverflow) {
        Serial.println("Command too long.");
      } else if (lineLength > 0) {
        lineBuffer[lineLength] = '\0';
        runCommand(lineBuffer);
      }
      lineLength = 0;
      lineOverflow = false;
    } else if (c == '\b' || c == 0x7f) {
      if (lineLength > 0) --lineLength;
    } else if (lineLength < sizeof(lineBuffer) - 1) {
      lineBuffer[lineLength++] = c;
    } else {
      lineOverflow = true;
    }
  }
}

static void updateWifi() {
  bool connected = WiFi.status() == WL_CONNECTED;
  if (connected && !online) {
    online = true;
    sipSocket.begin(TELEFON_SIP_PORT);
    rtpSocket.begin(TELEFON_RTP_PORT);
    String ip = WiFi.localIP().toString();
    Serial.printf("wifi connected ip=%s; registering %s with %s\n", ip.c_str(), TELEFON_NUMBER,
                  TELEFON_SERVER_IP);
    phone.start(ip.c_str());
  } else if (!connected && online) {
    online = false;
    sipSocket.stop();
    rtpSocket.stop();
    phone.suspend("wifi disconnected; reconnecting");
  }
}

static void receivePackets() {
  static char sipBuffer[4096];
  static uint8_t rtpBuffer[512];
  for (int i = 0; i < 8; ++i) {
    int size = sipSocket.parsePacket();
    if (size <= 0) break;
    int length = sipSocket.read(sipBuffer, sizeof(sipBuffer));
    if (size > static_cast<int>(sizeof(sipBuffer))) continue;  // oversized; dropped
    if (length > 0) phone.receiveSip(sipBuffer, static_cast<size_t>(length));
  }
  for (int i = 0; i < 16; ++i) {
    int size = rtpSocket.parsePacket();
    if (size <= 0) break;
    int length = rtpSocket.read(rtpBuffer, sizeof(rtpBuffer));
    if (length > 0) phone.receiveRtp(rtpBuffer, static_cast<size_t>(length));
  }
}

static void printMediaStats() {
  telefon::MediaStats media = phone.media();
  if (!media.active) {
    lastStats = millis();
    return;
  }
  if (millis() - lastStats < kStatsIntervalMs) return;
  lastStats = millis();
  Serial.printf("media rtp sent=%lu received=%lu\n", static_cast<unsigned long>(media.sent),
                static_cast<unsigned long>(media.received));
}


void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println();
  Serial.println("Telefon ESP32 test client (mock audio)");
  configValid = telefon::validNumber(TELEFON_NUMBER) && serverAddress.fromString(TELEFON_SERVER_IP);
  if (!configValid) {
    Serial.println("error: TELEFON_NUMBER must be four digits and TELEFON_SERVER_IP an IPv4 address.");
    return;
  }
  printHelp();
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);  // Wi-Fi power saving delays incoming UDP packets.
  WiFi.setAutoReconnect(true);
  WiFi.begin(TELEFON_WIFI_SSID, TELEFON_WIFI_PASSWORD);
  Serial.printf("connecting to wifi %s\n", TELEFON_WIFI_SSID);
}

void loop() {
  if (!configValid) {
    delay(1000);
    return;
  }
  updateWifi();
  if (online) {
    receivePackets();
    phone.poll();
    printMediaStats();
  }
  readSerial();
  delay(1);
}
