#ifndef TELEFON_TEST_WIFI_H
#define TELEFON_TEST_WIFI_H

#include "WiFiUdp.h"

enum { WIFI_STA = 1, WL_CONNECTED = 3 };

class TestWiFi {
 public:
  bool connected = false;
  unsigned beginCalls = 0;
  std::string address = "10.0.0.2";
  void mode(int) {}
  void setSleep(bool) {}
  void setAutoReconnect(bool) {}
  void begin(const char*, const char*) { ++beginCalls; }
  int status() const { return connected ? WL_CONNECTED : 0; }
  IPAddress localIP() const {
    IPAddress ip;
    ip.fromString(address.c_str());
    return ip;
  }
};

extern TestWiFi WiFi;

#endif
