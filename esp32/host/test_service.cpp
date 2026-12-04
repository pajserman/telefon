// Exercise the firmware adapters without an Arduino runtime or network.
#include <Arduino.h>
#include <WiFi.h>

#include "../telefon_esp32/phone_service.h"
#include "../telefon_esp32/serial_console.h"

uint32_t testTime = 1000;
TestSerial Serial;
TestWiFi WiFi;
std::vector<WiFiUDP*> WiFiUDP::sockets;
bool WiFiUDP::failBind = false;

namespace {

int failures = 0;
unsigned errors = 0;

#define CHECK(condition) \
  do { \
    if (!(condition)) { \
      std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++failures; \
    } \
  } while (0)

void onEvent(telefon::PhoneEvent event, int, const std::string&) {
  if (event == telefon::PhoneEvent::Error) ++errors;
}

telefon::PhoneConfig config() {
  telefon::PhoneConfig value;
  value.server = "10.0.0.1";
  value.number = "0101";
  value.password = "test-only";
  return value;
}

void testNetworkLifecycleWithoutConsole() {
  WiFi.connected = false;
  telefon::PhoneService service(config(), onEvent);
  CHECK(service.begin("test-wifi", "test-password"));
  CHECK(!service.online());
  service.poll();
  CHECK(!service.calls().running());
  WiFi.connected = true;
  service.poll();
  CHECK(service.online());
  CHECK(service.calls().running());
  CHECK(service.localIp() == "10.0.0.2");
  WiFiUDP* sip = WiFiUDP::sockets[0];
  CHECK(sip->sent.size() == 1);
  CHECK(sip->sent.back().find("REGISTER ") == 0);
  service.poll();
  CHECK(sip->sent.size() == 1);

  WiFi.address = "10.0.0.3";
  service.poll();
  CHECK(service.localIp() == "10.0.0.3");
  CHECK(sip->sent.back().find("sip:0101@10.0.0.3:5060") != std::string::npos);
  WiFi.connected = false;
  service.poll();
  CHECK(!service.online());
  CHECK(!service.calls().running());
  CHECK(!sip->bound);
  WiFi.connected = true;
  service.poll();
  CHECK(service.calls().running());
  CHECK(service.online());
}

void testBindFailureRetriesWithoutBlocking() {
  WiFi.connected = true;
  WiFiUDP::failBind = true;
  telefon::PhoneService service(config(), onEvent);
  CHECK(service.begin("test-wifi", "test-password"));
  unsigned before = errors;
  service.poll();
  CHECK(errors == before + 1);
  CHECK(!service.online());
  CHECK(!service.calls().running());
  WiFiUDP* sip = WiFiUDP::sockets[0];
  service.poll();
  CHECK(sip->bindAttempts == 1);
  WiFiUDP::failBind = false;
  testTime += 1000;
  service.poll();
  CHECK(sip->bindAttempts == 2);
  CHECK(service.online());
}

void testSerialBudgetAndLineRecovery() {
  Serial.input.clear();
  Serial.output.clear();
  telefon::PhoneService service(config(), onEvent);
  telefon::SerialConsole console(service);
  console.begin();
  CHECK(Serial.output.find("Commands:") != std::string::npos);
  Serial.input = std::string(200, 'a') + "\nstatus\n";
  console.poll();
  CHECK(Serial.input.size() == 144);
  CHECK(Serial.output.find("Command too long") == std::string::npos);
  while (Serial.available()) console.poll();
  CHECK(Serial.output.find("Command too long.") != std::string::npos);
  CHECK(Serial.output.find("status number=0101") != std::string::npos);
  CHECK(Serial.output.find("registration=unavailable") != std::string::npos);
  Serial.input = "statux\bs\r\n";
  console.poll();
  CHECK(Serial.output.find("Unknown command") == std::string::npos);
}

void testPacketBudgetLeavesOtherLoopWorkTime() {
  WiFi.connected = true;
  telefon::PhoneService service(config(), onEvent);
  CHECK(service.begin("test-wifi", "test-password"));
  service.poll();
  WiFiUDP* sip = WiFiUDP::sockets[0];
  WiFiUDP* rtp = WiFiUDP::sockets[1];
  sip->incoming.assign(20, "invalid packet");
  rtp->incoming.assign(30, "invalid packet");
  service.poll();
  CHECK(sip->incoming.size() == 12);
  CHECK(rtp->incoming.size() == 14);
}

}  // namespace

int main() {
  testNetworkLifecycleWithoutConsole();
  testBindFailureRetriesWithoutBlocking();
  testSerialBudgetAndLineRecovery();
  testPacketBudgetLeavesOtherLoopWorkTime();
  if (failures) return 1;
  std::puts("All phone service and serial console tests passed.");
}
