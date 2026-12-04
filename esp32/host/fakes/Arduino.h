#ifndef TELEFON_TEST_ARDUINO_H
#define TELEFON_TEST_ARDUINO_H

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>

extern uint32_t testTime;
inline uint32_t millis() { return testTime; }

class TestSerial {
 public:
  std::string input;
  std::string output;
  int available() const { return static_cast<int>(input.size()); }
  int read() {
    unsigned char value = input[0];
    input.erase(0, 1);
    return value;
  }
  void println(const char* line = "") { output += std::string(line) + "\n"; }
  void printf(const char* format, ...) {
    char buffer[1024];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(buffer, sizeof(buffer), format, arguments);
    va_end(arguments);
    output += buffer;
  }
};

extern TestSerial Serial;

#endif
