#include "phone_service.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_system.h>

namespace telefon {

PhoneService::PhoneService(const PhoneConfig& config, EventHandler onEvent, AudioHandler onAudio)
    : config_(config), onEvent_(onEvent), onAudio_(onAudio), phone_(*this, config) {}

bool PhoneService::begin(const char* wifiSsid, const char* wifiPassword) {
  if (started_) {
    event(PhoneEvent::Error, 0, "phone service is already started");
    return false;
  }
  if (!validNumber(config_.number) || !serverAddress_.fromString(config_.server.c_str())) {
    event(PhoneEvent::Error, 0, "phone number must be four digits and server must be an IPv4 address");
    return false;
  }
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);  // Power saving delays incoming UDP packets.
  WiFi.setAutoReconnect(true);
  WiFi.begin(wifiSsid, wifiPassword);
  started_ = true;
  return true;
}

void PhoneService::poll() {
  if (!started_) return;
  updateWifi();
  if (online_) {
    receivePackets();
    phone_.poll();
  }
}

void PhoneService::closeTransport() {
  online_ = false;
  sipSocket_.stop();
  rtpSocket_.stop();
  localIp_.clear();
}

void PhoneService::updateWifi() {
  if (WiFi.status() != WL_CONNECTED) {
    if (online_) {
      closeTransport();
      phone_.suspend("wifi disconnected; reconnecting");
    }
    return;
  }
  std::string ip = WiFi.localIP().toString().c_str();
  if (online_ && ip != localIp_) {
    closeTransport();
    phone_.suspend("wifi address changed; reconnecting");
  }
  if (online_) return;

  uint32_t time = millis();
  if (waitingForTransport_ && time - lastTransportAttempt_ < 1000) return;
  lastTransportAttempt_ = time;
  if (!sipSocket_.begin(config_.sipPort) || !rtpSocket_.begin(config_.rtpPort)) {
    closeTransport();
    waitingForTransport_ = true;
    event(PhoneEvent::Error, 0, "cannot bind phone UDP sockets; retrying");
    return;
  }
  waitingForTransport_ = false;
  online_ = true;
  localIp_ = ip;
  phone_.start(localIp_);
}

void PhoneService::receivePackets() {
  for (int i = 0; i < 8; ++i) {
    int size = sipSocket_.parsePacket();
    if (size <= 0) break;
    int length = sipSocket_.read(sipBuffer_, sizeof(sipBuffer_));
    if (size > static_cast<int>(sizeof(sipBuffer_))) continue;
    if (length > 0) phone_.receiveSip(sipBuffer_, static_cast<size_t>(length));
  }
  for (int i = 0; i < 16; ++i) {
    int size = rtpSocket_.parsePacket();
    if (size <= 0) break;
    int length = rtpSocket_.read(rtpBuffer_, sizeof(rtpBuffer_));
    if (size > static_cast<int>(sizeof(rtpBuffer_))) continue;
    if (length > 0) phone_.receiveRtp(rtpBuffer_, static_cast<size_t>(length));
  }
}

void PhoneService::sendSip(const std::string& message) {
  if (!sipSocket_.beginPacket(serverAddress_, 5060) ||
      sipSocket_.write(reinterpret_cast<const uint8_t*>(message.data()), message.size()) != message.size() ||
      !sipSocket_.endPacket())
    event(PhoneEvent::Error, 0, "cannot send SIP packet");
}

void PhoneService::sendRtp(const std::string& host, uint16_t port,
                           const uint8_t* data, size_t length) {
  IPAddress address;
  if (!address.fromString(host.c_str())) {
    event(PhoneEvent::Error, 0, "invalid remote RTP address");
    return;
  }
  if (!rtpSocket_.beginPacket(address, port) ||
      rtpSocket_.write(data, length) != length || !rtpSocket_.endPacket())
    event(PhoneEvent::Error, 0, "cannot send RTP packet");
}

uint32_t PhoneService::milliseconds() { return millis(); }
uint32_t PhoneService::randomNumber() { return esp_random(); }

void PhoneService::event(PhoneEvent kind, int code, const std::string& detail) {
  onEvent_(kind, code, detail);
}

void PhoneService::receivePcmu(const uint8_t* data, size_t length,
                               uint16_t sequence, uint32_t timestamp) {
  if (onAudio_) onAudio_(data, length, sequence, timestamp);
}

}  // namespace telefon
