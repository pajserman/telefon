#ifndef TELEFON_PHONE_SERVICE_H
#define TELEFON_PHONE_SERVICE_H

#include <WiFiUdp.h>

#include "sip_phone.h"

namespace telefon {

// Owns Wi-Fi and UDP transport. Call begin once and poll on every loop iteration.
class PhoneService : private PhonePlatform {
 public:
  using EventHandler = void (&)(PhoneEvent, int, const std::string&);
  using AudioHandler = void (*)(const uint8_t*, size_t, uint16_t, uint32_t);

  PhoneService(const PhoneConfig& config, EventHandler onEvent, AudioHandler onAudio = nullptr);
  bool begin(const char* wifiSsid, const char* wifiPassword);
  void poll();

  // Call these high-level controls from loop(), never an interrupt or another task.
  SipPhone& calls() { return phone_; }
  bool online() const { return online_; }
  const std::string& localIp() const { return localIp_; }
  const std::string& number() const { return config_.number; }
  const std::string& server() const { return config_.server; }

 private:
  void updateWifi();
  void closeTransport();
  void receivePackets();

  void sendSip(const std::string& message) override;
  void sendRtp(const std::string& host, uint16_t port, const uint8_t* data,
               size_t length) override;
  uint32_t milliseconds() override;
  uint32_t randomNumber() override;
  void event(PhoneEvent kind, int code, const std::string& detail) override;
  void receivePcmu(const uint8_t* data, size_t length,
                    uint16_t sequence, uint32_t timestamp) override;

  PhoneConfig config_;
  EventHandler onEvent_;
  AudioHandler onAudio_;
  SipPhone phone_;
  WiFiUDP sipSocket_;
  WiFiUDP rtpSocket_;
  IPAddress serverAddress_;
  std::string localIp_;
  bool started_ = false;
  bool online_ = false;
  bool waitingForTransport_ = false;
  uint32_t lastTransportAttempt_ = 0;
  char sipBuffer_[4096];
  uint8_t rtpBuffer_[512];
};

}  // namespace telefon

#endif
