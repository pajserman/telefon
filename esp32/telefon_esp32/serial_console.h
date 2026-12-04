#ifndef TELEFON_SERIAL_CONSOLE_H
#define TELEFON_SERIAL_CONSOLE_H

#include "phone_service.h"

namespace telefon {

// Optional diagnostics/UI; the phone service works without this console.
class SerialConsole {
 public:
  explicit SerialConsole(PhoneService& service) : service_(service) {}
  void begin();
  void poll();
  static void printEvent(PhoneEvent kind, int code, const std::string& detail);

 private:
  void readCommands();
  void runCommand(const char* line);
  void printStatus();
  void printMediaStats();

  PhoneService& service_;
  uint32_t lastStats_ = 0;
  char lineBuffer_[64];
  size_t lineLength_ = 0;
  bool lineOverflow_ = false;
  bool wasOnline_ = false;
};

}  // namespace telefon

#endif
