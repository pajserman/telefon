#ifndef TELEFON_TEST_WIFI_UDP_H
#define TELEFON_TEST_WIFI_UDP_H

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

class IPAddress {
 public:
  bool fromString(const char* value) {
    unsigned a, b, c, d;
    char extra;
    if (std::sscanf(value, "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4 ||
        a > 255 || b > 255 || c > 255 || d > 255) return false;
    value_ = value;
    return true;
  }
  std::string toString() const { return value_; }

 private:
  std::string value_;
};

class WiFiUDP {
 public:
  static std::vector<WiFiUDP*> sockets;
  static bool failBind;
  std::vector<std::string> incoming;
  std::vector<std::string> sent;
  unsigned bindAttempts = 0;
  bool bound = false;
  WiFiUDP() { sockets.push_back(this); }
  ~WiFiUDP() {
    for (auto it = sockets.begin(); it != sockets.end(); ++it) {
      if (*it == this) { sockets.erase(it); break; }
    }
  }
  int begin(uint16_t) { ++bindAttempts; bound = !failBind; return bound; }
  void stop() { bound = false; }
  int beginPacket(IPAddress, uint16_t) { pending_.clear(); return bound; }
  size_t write(const uint8_t* data, size_t length) {
    pending_.append(reinterpret_cast<const char*>(data), length);
    return length;
  }
  int endPacket() { sent.push_back(pending_); return bound; }
  int parsePacket() const { return incoming.empty() ? 0 : static_cast<int>(incoming[0].size()); }
  int read(char* buffer, size_t capacity) {
    size_t length = incoming[0].size() < capacity ? incoming[0].size() : capacity;
    std::memcpy(buffer, incoming[0].data(), length);
    incoming.erase(incoming.begin());
    return static_cast<int>(length);
  }
  int read(uint8_t* buffer, size_t capacity) {
    return read(reinterpret_cast<char*>(buffer), capacity);
  }

 private:
  std::string pending_;
};

#endif
