#ifndef TELEFON_SIP_PHONE_H
#define TELEFON_SIP_PHONE_H

// Minimal SIP/UDP phone with mock transmit audio and optional PCMU receive output.
// It has no Arduino dependencies so
// the same code runs on the ESP32 and in the host test harness.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace telefon {

enum class PhoneEvent { Ready, Offline, Incoming, Ringing, Connected, Ended, Media, Error };
enum class Command { Handled, Status, Help, Unknown };

const char* eventLabel(PhoneEvent event);
bool validNumber(const std::string& number);
std::string digestResponse(const std::string& username, const std::string& realm,
                           const std::string& password, const std::string& method,
                           const std::string& uri, const std::string& nonce,
                           const std::string& nc, const std::string& cnonce,
                           const std::string& qop);
uint8_t linearToUlaw(int sample);

class PhonePlatform {
 public:
  virtual ~PhonePlatform() {}
  // SIP is always sent to the configured server on UDP 5060.
  virtual void sendSip(const std::string& message) = 0;
  virtual void sendRtp(const std::string& host, uint16_t port, const uint8_t* data,
                       size_t length) = 0;
  virtual uint32_t milliseconds() = 0;
  virtual uint32_t randomNumber() = 0;
  virtual void event(PhoneEvent event, int code, const std::string& detail) = 0;
  // Payload is valid only during the callback; adapters without audio may ignore it.
  virtual void receivePcmu(const uint8_t*, size_t, uint16_t, uint32_t) {}
};

struct PhoneConfig {
  std::string server;
  std::string number;
  std::string password;
  uint16_t sipPort = 5060;
  uint16_t rtpPort = 40000;
  unsigned toneHz = 440;  // 0 sends silence
  bool autoAnswer = false;
};

struct MediaStats {
  bool active = false;
  uint32_t sent = 0;
  uint32_t received = 0;
};

struct SipMessage;

class SipPhone {
 public:
  SipPhone(PhonePlatform& platform, const PhoneConfig& config);

  void start(const std::string& localIp);
  void suspend(const std::string& reason);
  void stop();
  void poll();
  void receiveSip(const char* data, size_t length);
  void receiveRtp(const uint8_t* data, size_t length);

  bool dial(const std::string& number);
  bool answer();
  bool decline();
  bool hangup();
  Command run(const std::string& line);

  bool running() const { return running_; }
  bool registered() const { return registered_; }
  const char* callState() const;
  MediaStats media() const;

 private:
  enum class CallState { Idle, Calling, Incoming, Answering, Confirmed, Ending };

  struct Transaction {
    bool active = false;
    bool provisional = false;
    std::string method;
    std::string message;
    uint32_t cseq = 0;
    uint32_t interval = 0;
    uint32_t next = 0;
    uint32_t deadline = 0;
  };

  struct RequestHeaders {
    std::vector<std::string> via;
    std::string from;
    std::string to;
    std::string callId;
    std::string cseq;
  };

  void emit(PhoneEvent event, int code, const std::string& detail);
  uint32_t now();
  std::string randomHex(size_t length);
  std::string branch();
  std::string localUri() const;
  std::string contactHeader() const;
  std::string sdp() const;
  std::string request(const std::string& method, const std::string& uri,
                      const std::string& viaBranch, const std::string& from,
                      const std::string& to, const std::string& callId, uint32_t cseq,
                      const std::string& extra, const std::string& body) const;
  std::string response(const RequestHeaders& headers, int code, const std::string& reason,
                       const std::string& toTag, const std::string& extra,
                       const std::string& body) const;
  static RequestHeaders headersOf(const SipMessage& message);

  void begin(Transaction& transaction, const std::string& method, uint32_t cseq,
             const std::string& message);
  void retransmit(Transaction& transaction, uint32_t time);
  std::string authorize(const SipMessage& challenge, const std::string& method,
                        const std::string& uri);

  void sendRegister(const std::string& authorization);
  void registrationFailed(int code, const std::string& reason);
  void sendInvite(const std::string& authorization);
  void sendCancel();
  void sendBye();
  void enterEnding();
  void startAnswer(const std::string& message, uint32_t cseq);
  void startMedia();
  void sendMedia(uint32_t time);
  void sendFrame();
  void resetCall();
  void endCall(int code, const std::string& reason);
  void abandonCall();

  void onResponse(const SipMessage& message);
  void onRegisterResponse(const SipMessage& message);
  void onInviteResponse(const SipMessage& message);
  void onRequestResponse(const SipMessage& message);
  void onRequest(const SipMessage& message);
  void onInvite(const SipMessage& message);
  void onAck(const SipMessage& message);
  void onCancel(const SipMessage& message);
  void onBye(const SipMessage& message);

  PhonePlatform& platform_;
  PhoneConfig config_;
  std::string localIp_;
  int16_t sine_[256];

  bool running_ = false;
  bool registered_ = false;
  bool unregistering_ = false;
  bool refreshPending_ = false;
  bool regAuthTried_ = false;
  uint32_t refreshAt_ = 0;
  uint32_t regCseq_ = 0;
  std::string regCallId_;
  std::string regTag_;
  std::string nonce_;
  uint32_t nonceCount_ = 0;
  Transaction reg_;
  Transaction invite_;
  Transaction request_;

  CallState state_ = CallState::Idle;
  bool outgoing_ = false;
  bool answered_ = false;
  bool inviteAuthTried_ = false;
  bool cancelRequested_ = false;
  bool cancelPending_ = false;
  bool ringingReported_ = false;
  std::string callId_;
  std::string localTag_;
  std::string localHeader_;
  std::string remoteHeader_;
  std::string remoteTarget_;
  std::string inviteUri_;
  std::string inviteBranch_;
  std::string lastAck_;
  std::string lastInviteResponse_;
  uint32_t localCseq_ = 0;
  uint32_t inviteCseq_ = 0;
  uint32_t remoteInviteCseq_ = 0;
  uint32_t endingDeadline_ = 0;
  uint32_t sdpSession_ = 0;
  RequestHeaders inviteHeaders_;

  bool answerPending_ = false;
  std::string pendingAnswer_;
  uint32_t answerCseq_ = 0;
  uint32_t answerInterval_ = 0;
  uint32_t answerNext_ = 0;
  uint32_t answerDeadline_ = 0;

  // Retransmitted requests/responses for a call that has already ended.
  std::string recentCallId_;
  std::string recentInviteResponse_;
  uint32_t recentInviteCseq_ = 0;
  std::string failureAck_;
  std::string failureAckCallId_;
  uint32_t failureAckCseq_ = 0;

  bool mediaActive_ = false;
  std::string rtpHost_;
  uint16_t rtpPort_ = 0;
  uint16_t rtpSeq_ = 0;
  uint32_t rtpTimestamp_ = 0;
  uint32_t ssrc_ = 0;
  uint32_t nextFrame_ = 0;
  uint32_t phase_ = 0;
  uint32_t phaseStep_ = 0;
  uint32_t sent_ = 0;
  uint32_t received_ = 0;
};

}  // namespace telefon

#endif
