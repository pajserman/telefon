// Unit tests for the portable ESP32 SIP core using a scripted fake network.
#include "../telefon_esp32/md5.h"
#include "../telefon_esp32/sip_phone.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

int failures = 0;

#define CHECK(condition)                                                        \
  do {                                                                          \
    if (!(condition)) {                                                         \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #condition); \
      ++failures;                                                               \
    }                                                                           \
  } while (0)

struct Event {
  telefon::PhoneEvent kind;
  int code;
  std::string detail;
};

class FakePlatform : public telefon::PhonePlatform {
 public:
  std::vector<std::string> sip;
  std::vector<std::string> rtpHosts;
  std::vector<std::vector<uint8_t> > rtpPackets;
  std::vector<uint8_t> receivedPcmu;
  uint16_t receivedSequence = 0;
  uint32_t receivedTimestamp = 0;
  std::vector<Event> events;
  uint32_t time = 1000;
  uint32_t counter = 0;

  void sendSip(const std::string& message) override { sip.push_back(message); }
  void sendRtp(const std::string& host, uint16_t port, const uint8_t* data, size_t length) override {
    rtpHosts.push_back(host + ":" + std::to_string(port) + "/" + std::to_string(length));
    rtpPackets.push_back(std::vector<uint8_t>(data, data + length));
  }
  uint32_t milliseconds() override { return time; }
  uint32_t randomNumber() override { return 0x12345678u + counter++ * 0x9e3779b9u; }
  void event(telefon::PhoneEvent kind, int code, const std::string& detail) override {
    events.push_back(Event{kind, code, detail});
  }
  void receivePcmu(const uint8_t* data, size_t length, uint16_t sequence,
                    uint32_t timestamp) override {
    receivedPcmu.assign(data, data + length);
    receivedSequence = sequence;
    receivedTimestamp = timestamp;
  }

  bool has(telefon::PhoneEvent kind, int code) const {
    for (size_t i = 0; i < events.size(); ++i)
      if (events[i].kind == kind && events[i].code == code) return true;
    return false;
  }
};

std::string header(const std::string& message, const std::string& name) {
  size_t start = message.find("\r\n" + name + ": ");
  if (start == std::string::npos) return std::string();
  start += name.size() + 4;
  return message.substr(start, message.find("\r\n", start) - start);
}

std::string firstLine(const std::string& message) { return message.substr(0, message.find("\r\n")); }

std::string param(const std::string& value, const std::string& name) {
  size_t start = value.find(name + "=\"");
  if (start == std::string::npos) return std::string();
  start += name.size() + 2;
  return value.substr(start, value.find('"', start) - start);
}

// Builds a server response to a request sent by the phone.
std::string reply(const std::string& request, const std::string& status, const std::string& extra,
                  const std::string& toTag = "srv", const std::string& body = std::string()) {
  std::string to = header(request, "To");
  if (!toTag.empty() && to.find(";tag=") == std::string::npos) to += ";tag=" + toTag;
  return "SIP/2.0 " + status + "\r\nVia: " + header(request, "Via") + "\r\nFrom: " +
         header(request, "From") + "\r\nTo: " + to + "\r\nCall-ID: " + header(request, "Call-ID") +
         "\r\nCSeq: " + header(request, "CSeq") + "\r\n" + extra +
         "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
}

const char kSdp[] =
    "v=0\r\no=- 1 1 IN IP4 10.0.0.1\r\ns=Asterisk\r\nc=IN IP4 10.0.0.1\r\nt=0 0\r\n"
    "m=audio 10010 RTP/AVP 0 101\r\na=rtpmap:0 PCMU/8000\r\n";

std::string invite(const std::string& callId, const std::string& cseq = "1") {
  std::string body = kSdp;
  return "INVITE sip:0101@10.0.0.2:5060 SIP/2.0\r\nVia: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bKa;rport\r\n"
         "From: \"0102\" <sip:0102@10.0.0.1>;tag=caller\r\nTo: <sip:0101@10.0.0.2>\r\n"
         "Call-ID: " + callId + "\r\nCSeq: " + cseq + " INVITE\r\nContact: <sip:10.0.0.1:5060>\r\n"
         "Content-Type: application/sdp\r\nContent-Length: " + std::to_string(body.size()) +
         "\r\n\r\n" + body;
}

std::string inDialog(const std::string& method, const std::string& callId, const std::string& toTag,
                     const std::string& cseq) {
  return method + " sip:0101@10.0.0.2:5060 SIP/2.0\r\nVia: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK" +
         method + "\r\nFrom: <sip:0102@10.0.0.1>;tag=caller\r\nTo: <sip:0101@10.0.0.2>" +
         (toTag.empty() ? "" : ";tag=" + toTag) + "\r\nCall-ID: " + callId + "\r\nCSeq: " + cseq +
         " " + method + "\r\nContent-Length: 0\r\n\r\n";
}

void deliver(telefon::SipPhone& phone, const std::string& message) {
  phone.receiveSip(message.data(), message.size());
}

telefon::PhoneConfig config() {
  telefon::PhoneConfig value;
  value.server = "10.0.0.1";
  value.number = "0101";
  value.password = "secret";
  return value;
}

// Brings a phone to registered state; returns the index after registration messages.
void registerPhone(FakePlatform& platform, telefon::SipPhone& phone) {
  phone.start("10.0.0.2");
  deliver(phone, reply(platform.sip.back(), "200 OK", "Expires: 120\r\n"));
}

void testPrimitives() {
  CHECK(telefon::md5Hex("") == "d41d8cd98f00b204e9800998ecf8427e");
  CHECK(telefon::md5Hex("abc") == "900150983cd24fb0d6963f7d28e17f72");
  CHECK(telefon::md5Hex("The quick brown fox jumps over the lazy dog") ==
        "9e107d9d372bb6826bd81d3542a419d6");
  CHECK(telefon::md5Hex(std::string(100, 'a')) == "36a92cc94a9e0fa21f625f8bfb007adf");
  // RFC 2617 section 3.5 example.
  CHECK(telefon::digestResponse("Mufasa", "testrealm@host.com", "Circle Of Life", "GET",
                                "/dir/index.html", "dcd98b7102dd2f0e8b11d0f600bfb0c093",
                                "00000001", "0a4f113b", "auth") ==
        "6629fae49393a05397450978507c4ef1");
  CHECK(telefon::linearToUlaw(0) == 0xff);
  CHECK(telefon::linearToUlaw(32767) == 0x80);
  CHECK(telefon::linearToUlaw(-32768) == 0x00);
  CHECK(telefon::validNumber("0101"));
  CHECK(!telefon::validNumber("101"));
  CHECK(!telefon::validNumber("01a1"));
}

void testRegistrationAnswersDigestChallenge() {
  FakePlatform platform;
  telefon::SipPhone phone(platform, config());
  phone.start("10.0.0.2");
  CHECK(platform.sip.size() == 1);
  CHECK(firstLine(platform.sip[0]) == "REGISTER sip:10.0.0.1 SIP/2.0");
  CHECK(header(platform.sip[0], "Contact") == "<sip:0101@10.0.0.2:5060>");
  CHECK(header(platform.sip[0], "Authorization").empty());
  deliver(phone, reply(platform.sip[0], "401 Unauthorized",
                       "WWW-Authenticate: Digest realm=\"telefon\",nonce=\"n1\",opaque=\"op\","
                       "algorithm=MD5,qop=\"auth\"\r\n",
                       ""));
  CHECK(platform.sip.size() == 2);
  std::string authorization = header(platform.sip[1], "Authorization");
  CHECK(param(authorization, "username") == "0101");
  CHECK(param(authorization, "opaque") == "op");
  CHECK(authorization.find("nc=00000001") != std::string::npos);
  CHECK(param(authorization, "response") ==
        telefon::digestResponse("0101", "telefon", "secret", "REGISTER", "sip:10.0.0.1", "n1",
                                "00000001", param(authorization, "cnonce"), "auth"));
  CHECK(header(platform.sip[1], "CSeq") == "2 REGISTER");
  CHECK(!phone.registered());
  deliver(phone, reply(platform.sip[1], "200 OK", "Expires: 120\r\n"));
  CHECK(phone.registered());
  CHECK(platform.has(telefon::PhoneEvent::Ready, 200));

  // A second rejection with the same nonce means the password is wrong.
  platform.time += 90000;
  phone.poll();
  std::string refresh = platform.sip.back();
  CHECK(firstLine(refresh) == "REGISTER sip:10.0.0.1 SIP/2.0");
  std::string challenge = "WWW-Authenticate: Digest realm=\"telefon\",nonce=\"n2\"\r\n";
  deliver(phone, reply(refresh, "401 Unauthorized", challenge, ""));
  deliver(phone, reply(platform.sip.back(), "401 Unauthorized", challenge, ""));
  CHECK(!phone.registered());
  CHECK(platform.has(telefon::PhoneEvent::Offline, 401));
}

void testRegistrationTimesOutAndRetries() {
  FakePlatform platform;
  telefon::SipPhone phone(platform, config());
  phone.start("10.0.0.2");
  for (int i = 0; i < 70; ++i) {
    platform.time += 500;
    phone.poll();
  }
  CHECK(platform.sip.size() > 5);  // retransmitted while unanswered
  CHECK(platform.has(telefon::PhoneEvent::Offline, 408));
  size_t sent = platform.sip.size();
  platform.time += 10000;
  phone.poll();
  CHECK(platform.sip.size() == sent + 1);  // retried after the delay
}

void testIncomingCallAnswerMediaAndRemoteHangup() {
  FakePlatform platform;
  telefon::SipPhone phone(platform, config());
  registerPhone(platform, phone);
  size_t before = platform.sip.size();
  deliver(phone, invite("call-1"));
  CHECK(platform.sip.size() == before + 2);
  CHECK(firstLine(platform.sip[before]) == "SIP/2.0 100 Trying");
  std::string ringing = platform.sip[before + 1];
  CHECK(firstLine(ringing) == "SIP/2.0 180 Ringing");
  CHECK(header(ringing, "To").find(";tag=") != std::string::npos);
  CHECK(platform.has(telefon::PhoneEvent::Incoming, 180));
  CHECK(std::string(phone.callState()) == "incoming");

  deliver(phone, invite("call-1"));  // retransmitted INVITE gets the same response
  CHECK(platform.sip.back() == ringing);

  CHECK(phone.answer());
  std::string ok = platform.sip.back();
  CHECK(firstLine(ok) == "SIP/2.0 200 OK");
  CHECK(ok.find("m=audio 40000 RTP/AVP 0") != std::string::npos);
  CHECK(ok.find("c=IN IP4 10.0.0.2") != std::string::npos);
  CHECK(header(ok, "To") == header(ringing, "To"));
  platform.time += 500;
  phone.poll();
  CHECK(platform.sip.back() == ok);  // 200 OK retransmitted until ACK

  std::string tag = header(ok, "To").substr(header(ok, "To").find(";tag=") + 5);
  deliver(phone, inDialog("ACK", "call-1", tag, "1"));
  CHECK(platform.has(telefon::PhoneEvent::Connected, 200));
  CHECK(std::string(phone.callState()) == "in call");
  for (int i = 0; i < 5; ++i) {
    platform.time += 20;
    phone.poll();
  }
  CHECK(platform.rtpHosts.size() >= 5);
  CHECK(platform.rtpHosts[0] == "10.0.0.1:10010/172");
  uint8_t packet[172] = {0x80, 0x00};
  phone.receiveRtp(packet, sizeof(packet));
  CHECK(phone.media().received == 1);

  size_t sentBeforeBye = platform.sip.size();
  platform.time += 600;
  phone.poll();
  CHECK(platform.sip.size() == sentBeforeBye);  // no more 200 retransmissions after ACK

  deliver(phone, inDialog("BYE", "call-1", tag, "2"));
  CHECK(firstLine(platform.sip.back()) == "SIP/2.0 200 OK");
  CHECK(header(platform.sip.back(), "CSeq") == "2 BYE");
  CHECK(platform.has(telefon::PhoneEvent::Ended, 200));
  CHECK(platform.events.back().detail.find("received=1") != std::string::npos);
  CHECK(std::string(phone.callState()) == "idle");
  CHECK(!phone.media().active);
}

void testReceivedRtpValidationAndPayloadDelivery() {
  FakePlatform platform;
  telefon::PhoneConfig settings = config();
  settings.autoAnswer = true;
  telefon::SipPhone phone(platform, settings);
  registerPhone(platform, phone);
  deliver(phone, invite("receive"));
  std::string to = header(platform.sip.back(), "To");
  deliver(phone, inDialog("ACK", "receive", to.substr(to.find(";tag=") + 5), "1"));
  // One CSRC, one 4-byte extension word, two samples, then two bytes of padding.
  const uint8_t packet[] = {
    0xb1, 0x80, 0x12, 0x34, 0x89, 0xab, 0xcd, 0xef, 0, 0, 0, 1,
    0, 0, 0, 2, 0xbe, 0xde, 0, 1, 0, 0, 0, 0, 0x80, 0xff, 0, 2
  };
  phone.receiveRtp(packet, sizeof(packet));
  CHECK(platform.receivedPcmu == std::vector<uint8_t>({0x80, 0xff}));
  CHECK(platform.receivedSequence == 0x1234);
  CHECK(platform.receivedTimestamp == 0x89abcdef);
  CHECK(phone.media().received == 1);
  for (size_t length = 0; length < 24; ++length)
    phone.receiveRtp(packet, length);
  std::vector<uint8_t> invalid(packet, packet + sizeof(packet));
  invalid[1] = 101;  // DTMF / non-PCMU payload.
  phone.receiveRtp(invalid.data(), invalid.size());
  invalid[1] = 0;
  invalid.back() = 0;  // Invalid padding.
  phone.receiveRtp(invalid.data(), invalid.size());
  invalid.back() = 20;
  phone.receiveRtp(invalid.data(), invalid.size());
  CHECK(phone.media().received == 1);
  CHECK(platform.receivedPcmu.size() == 2);
}

void testAutoAnswerAndContinuousTone() {
  FakePlatform platform;
  telefon::PhoneConfig settings = config();
  settings.autoAnswer = true;
  telefon::SipPhone phone(platform, settings);
  registerPhone(platform, phone);
  deliver(phone, invite("automatic"));
  std::string ok = platform.sip.back();
  CHECK(firstLine(ok) == "SIP/2.0 200 OK");
  CHECK(!phone.media().active);  // Media starts only after the caller's ACK.
  deliver(phone, invite("automatic"));
  CHECK(platform.sip.back() == ok);
  deliver(phone, invite("second"));
  CHECK(firstLine(platform.sip.back()) == "SIP/2.0 486 Busy Here");
  std::string tag = header(ok, "To").substr(header(ok, "To").find(";tag=") + 5);
  deliver(phone, inDialog("ACK", "automatic", tag, "1"));
  for (int i = 0; i < 50; ++i) {
    phone.poll();
    platform.time += 20;
  }
  CHECK(platform.rtpPackets.size() == 50);
  unsigned risingCrossings = 0;
  bool wasNegative = false;
  for (const auto& packet : platform.rtpPackets) {
    CHECK(packet.size() == 172);
    CHECK((packet[1] & 0x7f) == 0);  // PCMU payload type.
    for (size_t i = 12; i < packet.size(); ++i) {
      bool negative = (packet[i] & 0x80) == 0;
      if (wasNegative && !negative) ++risingCrossings;
      wasNegative = negative;
    }
  }
  CHECK(risingCrossings >= 439 && risingCrossings <= 440);
  deliver(phone, inDialog("BYE", "automatic", tag, "2"));
  CHECK(!phone.media().active);
  size_t packets = platform.rtpPackets.size();
  platform.time += 100;
  phone.poll();
  CHECK(platform.rtpPackets.size() == packets);
  deliver(phone, invite("next"));
  CHECK(firstLine(platform.sip.back()) == "SIP/2.0 200 OK");
}

void testBusyCancelAndOptions() {
  FakePlatform platform;
  telefon::SipPhone phone(platform, config());
  registerPhone(platform, phone);
  deliver(phone, invite("call-1"));
  deliver(phone, invite("call-2"));
  CHECK(firstLine(platform.sip.back()) == "SIP/2.0 486 Busy Here");

  std::string cancel = inDialog("CANCEL", "call-1", "", "1");
  deliver(phone, cancel);
  CHECK(firstLine(platform.sip[platform.sip.size() - 2]) == "SIP/2.0 200 OK");
  CHECK(firstLine(platform.sip.back()) == "SIP/2.0 487 Request Terminated");
  CHECK(header(platform.sip.back(), "CSeq") == "1 INVITE");
  CHECK(platform.has(telefon::PhoneEvent::Ended, 487));

  deliver(phone, inDialog("OPTIONS", "qualify", "", "5"));
  CHECK(firstLine(platform.sip.back()) == "SIP/2.0 200 OK");
  CHECK(header(platform.sip.back(), "CSeq") == "5 OPTIONS");
}

void testOutgoingCallWithChallengeAndLocalHangup() {
  FakePlatform platform;
  telefon::SipPhone phone(platform, config());
  CHECK(!phone.dial("0102"));  // not registered yet
  registerPhone(platform, phone);
  CHECK(!phone.dial("12"));
  CHECK(phone.dial("0102"));
  std::string first = platform.sip.back();
  CHECK(firstLine(first) == "INVITE sip:0102@10.0.0.1 SIP/2.0");
  CHECK(first.find("m=audio 40000 RTP/AVP 0") != std::string::npos);

  deliver(phone, reply(first, "401 Unauthorized",
                       "WWW-Authenticate: Digest realm=\"telefon\",nonce=\"n3\",qop=\"auth\"\r\n"));
  std::string ack = platform.sip[platform.sip.size() - 2];
  std::string second = platform.sip.back();
  CHECK(firstLine(ack) == "ACK sip:0102@10.0.0.1 SIP/2.0");
  CHECK(header(ack, "CSeq") == "1 ACK");
  CHECK(header(ack, "Via") == header(first, "Via"));
  CHECK(firstLine(second) == "INVITE sip:0102@10.0.0.1 SIP/2.0");
  CHECK(header(second, "CSeq") == "2 INVITE");
  std::string authorization = header(second, "Authorization");
  CHECK(param(authorization, "response") ==
        telefon::digestResponse("0101", "telefon", "secret", "INVITE", "sip:0102@10.0.0.1", "n3",
                                "00000001", param(authorization, "cnonce"), "auth"));

  deliver(phone, reply(second, "100 Trying", "", ""));
  deliver(phone, reply(second, "180 Ringing", "", "callee"));
  CHECK(platform.has(telefon::PhoneEvent::Ringing, 180));
  deliver(phone, reply(second, "200 OK", "Contact: <sip:10.0.0.1:5060>\r\nContent-Type: application/sdp\r\n",
                       "callee", kSdp));
  std::string ack2 = platform.sip.back();
  CHECK(firstLine(ack2) == "ACK sip:10.0.0.1:5060 SIP/2.0");
  CHECK(header(ack2, "CSeq") == "2 ACK");
  CHECK(header(ack2, "To").find(";tag=callee") != std::string::npos);
  CHECK(platform.has(telefon::PhoneEvent::Connected, 200));
  CHECK(platform.has(telefon::PhoneEvent::Media, 0));

  CHECK(phone.hangup());
  std::string bye = platform.sip.back();
  CHECK(firstLine(bye) == "BYE sip:10.0.0.1:5060 SIP/2.0");
  CHECK(header(bye, "CSeq") == "3 BYE");
  deliver(phone, reply(bye, "200 OK", ""));
  CHECK(platform.has(telefon::PhoneEvent::Ended, 200));
  CHECK(std::string(phone.callState()) == "idle");
}

void testCancelOutgoingCall() {
  FakePlatform platform;
  telefon::SipPhone phone(platform, config());
  registerPhone(platform, phone);
  phone.dial("0102");
  std::string inviteMessage = platform.sip.back();
  CHECK(phone.hangup());  // before any provisional response: CANCEL waits
  CHECK(platform.sip.back() == inviteMessage);
  deliver(phone, reply(inviteMessage, "180 Ringing", "", "callee"));
  std::string cancel = platform.sip.back();
  CHECK(firstLine(cancel) == "CANCEL sip:0102@10.0.0.1 SIP/2.0");
  CHECK(header(cancel, "Via") == header(inviteMessage, "Via"));
  CHECK(header(cancel, "CSeq") == "1 CANCEL");
  deliver(phone, reply(cancel, "200 OK", "", "callee"));
  deliver(phone, reply(inviteMessage, "487 Request Terminated", "", "callee"));
  CHECK(firstLine(platform.sip.back()) == "ACK sip:0102@10.0.0.1 SIP/2.0");
  CHECK(platform.has(telefon::PhoneEvent::Ended, 487));
}

void testCommands() {
  FakePlatform platform;
  telefon::SipPhone phone(platform, config());
  CHECK(phone.run("status") == telefon::Command::Status);
  CHECK(phone.run("help") == telefon::Command::Help);
  CHECK(phone.run("hold") == telefon::Command::Unknown);
  CHECK(phone.run("  ") == telefon::Command::Handled);
  CHECK(phone.run("decline") == telefon::Command::Handled);
  CHECK(platform.events.back().detail == "no incoming call to decline");
}

}  // namespace

int main() {
  testPrimitives();
  testRegistrationAnswersDigestChallenge();
  testRegistrationTimesOutAndRetries();
  testIncomingCallAnswerMediaAndRemoteHangup();
  testAutoAnswerAndContinuousTone();
  testReceivedRtpValidationAndPayloadDelivery();
  testBusyCancelAndOptions();
  testOutgoingCallWithChallengeAndLocalHangup();
  testCancelOutgoingCall();
  testCommands();
  if (failures != 0) {
    std::fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  std::puts("All SIP core tests passed.");
  return 0;
}
