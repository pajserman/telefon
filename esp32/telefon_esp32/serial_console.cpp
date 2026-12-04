#include "serial_console.h"

#include <Arduino.h>

namespace telefon {
namespace {

void printHelp() {
  Serial.println("Commands: dial NNNN, answer, decline, hangup, status, help, quit");
}

}  // namespace

void SerialConsole::begin() { printHelp(); }

void SerialConsole::poll() {
  if (service_.online() && !wasOnline_)
    Serial.printf("wifi connected ip=%s; registering %s with %s\n",
                  service_.localIp().c_str(), service_.number().c_str(), service_.server().c_str());
  wasOnline_ = service_.online();
  readCommands();
  printMediaStats();
}

void SerialConsole::printEvent(PhoneEvent kind, int code, const std::string& detail) {
  Serial.printf("%s code=%d %s\n", eventLabel(kind), code, detail.c_str());
}

void SerialConsole::printStatus() {
  SipPhone& phone = service_.calls();
  MediaStats media = phone.media();
  Serial.printf("status number=%s server=%s wifi=%s ip=%s registration=%s call=%s",
                service_.number().c_str(), service_.server().c_str(),
                service_.online() ? "connected" : "disconnected",
                service_.online() ? service_.localIp().c_str() : "-",
                phone.registered() ? "ready" : "unavailable", phone.callState());
  if (media.active)
    Serial.printf(" rtp sent=%lu received=%lu", static_cast<unsigned long>(media.sent),
                  static_cast<unsigned long>(media.received));
  Serial.println();
}

void SerialConsole::runCommand(const char* line) {
  switch (service_.calls().run(line)) {
    case Command::Handled:
      break;
    case Command::Status:
      printStatus();
      break;
    case Command::Help:
      printHelp();
      break;
    case Command::Unknown:
      Serial.println("Unknown command. Use dial NNNN, answer, decline, hangup, status, or quit.");
      break;
  }
}

void SerialConsole::readCommands() {
  // Bound work so sustained serial input cannot starve media or hardware inputs.
  for (unsigned i = 0; i < 64 && Serial.available() > 0; ++i) {
    char c = static_cast<char>(Serial.read());
    if (c == '\r' || c == '\n') {
      if (lineOverflow_) {
        Serial.println("Command too long.");
      } else if (lineLength_ > 0) {
        lineBuffer_[lineLength_] = '\0';
        runCommand(lineBuffer_);
      }
      lineLength_ = 0;
      lineOverflow_ = false;
    } else if (c == '\b' || c == 0x7f) {
      if (lineLength_ > 0) --lineLength_;
    } else if (lineLength_ < sizeof(lineBuffer_) - 1) {
      lineBuffer_[lineLength_++] = c;
    } else {
      lineOverflow_ = true;
    }
  }
}

void SerialConsole::printMediaStats() {
  MediaStats media = service_.calls().media();
  uint32_t time = millis();
  if (!media.active) {
    lastStats_ = time;
    return;
  }
  if (time - lastStats_ < 5000) return;
  lastStats_ = time;
  Serial.printf("media rtp sent=%lu received=%lu\n", static_cast<unsigned long>(media.sent),
                static_cast<unsigned long>(media.received));
}

}  // namespace telefon
