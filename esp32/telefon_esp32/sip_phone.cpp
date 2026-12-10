#include "sip_phone.h"

#include "md5.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace telefon {

struct SipMessage {
  bool request = false;
  int status = 0;
  std::string method;
  std::string uri;
  std::string reason;
  std::string body;
  std::vector<std::pair<std::string, std::string> > headers;

  std::string get(const char* name) const {
    for (size_t i = 0; i < headers.size(); ++i)
      if (headers[i].first == name) return headers[i].second;
    return std::string();
  }

  std::vector<std::string> all(const char* name) const {
    std::vector<std::string> values;
    for (size_t i = 0; i < headers.size(); ++i)
      if (headers[i].first == name) values.push_back(headers[i].second);
    return values;
  }
};

namespace {

const uint32_t kT1 = 500;
const uint32_t kT2 = 4000;
const uint32_t kTimeout = 32000;
const uint32_t kRetryDelay = 10000;
const uint32_t kRegisterExpires = 120;
const uint32_t kFrameMs = 20;
const size_t kFrameSamples = 160;
const char kAllow[] = "Allow: INVITE, ACK, CANCEL, BYE, OPTIONS\r\n";

bool due(uint32_t time, uint32_t at) { return static_cast<int32_t>(time - at) >= 0; }

std::string lower(std::string text) {
  for (size_t i = 0; i < text.size(); ++i)
    text[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(text[i])));
  return text;
}

std::string trim(const std::string& text) {
  size_t first = text.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return std::string();
  size_t last = text.find_last_not_of(" \t\r\n");
  return text.substr(first, last - first + 1);
}

std::string canonical(const std::string& name) {
  std::string value = lower(trim(name));
  if (value == "v") return "via";
  if (value == "f") return "from";
  if (value == "t") return "to";
  if (value == "i") return "call-id";
  if (value == "m") return "contact";
  if (value == "l") return "content-length";
  if (value == "c") return "content-type";
  return value;
}

bool parseMessage(const char* data, size_t length, SipMessage& message) {
  std::string text(data, length);
  size_t split = text.find("\r\n\r\n");
  if (split == std::string::npos) return false;
  std::string head = text.substr(0, split);
  message.body = text.substr(split + 4);

  size_t position = 0;
  bool first = true;
  while (position <= head.size()) {
    size_t end = head.find("\r\n", position);
    if (end == std::string::npos) end = head.size();
    std::string line = head.substr(position, end - position);
    position = end + 2;
    if (first) {
      first = false;
      if (line.compare(0, 8, "SIP/2.0 ") == 0) {
        message.status = std::atoi(line.c_str() + 8);
        size_t space = line.find(' ', 8);
        message.reason = space == std::string::npos ? std::string() : line.substr(space + 1);
        if (message.status < 100 || message.status > 699) return false;
      } else {
        size_t a = line.find(' ');
        size_t b = line.rfind(' ');
        if (a == std::string::npos || a == b || line.substr(b + 1) != "SIP/2.0") return false;
        message.request = true;
        message.method = line.substr(0, a);
        message.uri = line.substr(a + 1, b - a - 1);
      }
      continue;
    }
    if (line.empty()) continue;
    if ((line[0] == ' ' || line[0] == '\t') && !message.headers.empty()) {
      message.headers.back().second += " " + trim(line);
      continue;
    }
    size_t colon = line.find(':');
    if (colon == std::string::npos) return false;
    message.headers.push_back(std::make_pair(canonical(line.substr(0, colon)), trim(line.substr(colon + 1))));
  }
  if (first) return false;
  std::string contentLength = message.get("content-length");
  if (!contentLength.empty()) {
    long size = std::strtol(contentLength.c_str(), nullptr, 10);
    if (size < 0 || static_cast<size_t>(size) > message.body.size()) return false;
    message.body.resize(static_cast<size_t>(size));
  }
  return true;
}

// Parameter outside the URI, such as ;tag= or ;expires=.
std::string headerParam(const std::string& value, const std::string& name) {
  size_t start = value.find('>');
  if (start == std::string::npos) start = 0;
  std::string key = ";" + name + "=";
  size_t position = lower(value).find(key, start);
  if (position == std::string::npos) return std::string();
  position += key.size();
  size_t end = value.find_first_of(";,> \t", position);
  return value.substr(position, end == std::string::npos ? std::string::npos : end - position);
}

std::string uriOf(const std::string& value) {
  size_t open = value.find('<');
  if (open != std::string::npos) {
    size_t close = value.find('>', open);
    return close == std::string::npos ? std::string() : value.substr(open + 1, close - open - 1);
  }
  return trim(value.substr(0, value.find(';')));
}

std::string userOf(const std::string& value) {
  std::string uri = uriOf(value);
  size_t colon = uri.find(':');
  size_t at = uri.find('@');
  if (colon == std::string::npos || at == std::string::npos || at < colon) return uri;
  return uri.substr(colon + 1, at - colon - 1);
}

bool parseCseq(const std::string& value, uint32_t& number, std::string& method) {
  char* end = nullptr;
  unsigned long parsed = std::strtoul(value.c_str(), &end, 10);
  if (end == value.c_str()) return false;
  number = static_cast<uint32_t>(parsed);
  method = trim(std::string(end));
  return !method.empty();
}

std::vector<std::pair<std::string, std::string> > parseChallenge(const std::string& value) {
  std::vector<std::pair<std::string, std::string> > params;
  size_t position = value.find(' ');
  if (position == std::string::npos) return params;
  while (position < value.size()) {
    while (position < value.size() &&
           (value[position] == ' ' || value[position] == ',' || value[position] == '\t'))
      ++position;
    size_t equals = value.find('=', position);
    if (equals == std::string::npos) break;
    std::string key = lower(trim(value.substr(position, equals - position)));
    position = equals + 1;
    std::string item;
    if (position < value.size() && value[position] == '"') {
      size_t close = value.find('"', position + 1);
      if (close == std::string::npos) break;
      item = value.substr(position + 1, close - position - 1);
      position = close + 1;
    } else {
      size_t comma = value.find(',', position);
      item = trim(value.substr(position, comma == std::string::npos ? std::string::npos : comma - position));
      position = comma == std::string::npos ? value.size() : comma;
    }
    params.push_back(std::make_pair(key, item));
  }
  return params;
}

bool lookup(const std::vector<std::pair<std::string, std::string> >& params, const char* key,
            std::string& value) {
  for (size_t i = 0; i < params.size(); ++i) {
    if (params[i].first == key) {
      value = params[i].second;
      return true;
    }
  }
  return false;
}

bool parseSdp(const std::string& body, std::string& host, uint16_t& port) {
  std::string sessionHost;
  std::string mediaHost;
  long audioPort = -1;
  bool pcmu = false;
  bool seenMedia = false;
  bool inAudio = false;
  size_t position = 0;
  while (position < body.size()) {
    size_t end = body.find('\n', position);
    if (end == std::string::npos) end = body.size();
    std::string line = trim(body.substr(position, end - position));
    position = end + 1;
    if (line.compare(0, 2, "m=") == 0) {
      seenMedia = true;
      inAudio = false;
      if (audioPort < 0 && line.compare(0, 8, "m=audio ") == 0) {
        std::vector<std::string> tokens;
        size_t start = 2;
        while (start < line.size()) {
          size_t space = line.find(' ', start);
          if (space == std::string::npos) space = line.size();
          if (space > start) tokens.push_back(line.substr(start, space - start));
          start = space + 1;
        }
        if (tokens.size() >= 4 && tokens[2] == "RTP/AVP") {
          audioPort = std::strtol(tokens[1].c_str(), nullptr, 10);
          for (size_t i = 3; i < tokens.size(); ++i)
            if (tokens[i] == "0") pcmu = true;
          inAudio = true;
        }
      }
    } else if (line.compare(0, 9, "c=IN IP4 ") == 0) {
      std::string address = trim(line.substr(9));
      address = address.substr(0, address.find('/'));
      if (!seenMedia)
        sessionHost = address;
      else if (inAudio)
        mediaHost = address;
    }
  }
  std::string chosen = mediaHost.empty() ? sessionHost : mediaHost;
  if (audioPort <= 0 || audioPort > 65535 || !pcmu || chosen.empty() || chosen == "0.0.0.0")
    return false;
  host = chosen;
  port = static_cast<uint16_t>(audioPort);
  return true;
}

}  // namespace

const char* eventLabel(PhoneEvent event) {
  switch (event) {
    case PhoneEvent::Ready: return "registration ready";
    case PhoneEvent::Offline: return "registration unavailable";
    case PhoneEvent::Incoming: return "call incoming";
    case PhoneEvent::Ringing: return "call ringing";
    case PhoneEvent::Connected: return "call connected";
    case PhoneEvent::Ended: return "call ended";
    case PhoneEvent::Media: return "media active";
    case PhoneEvent::Error: return "error";
  }
  return "event";
}

bool validNumber(const std::string& number) {
  if (number.size() != 4) return false;
  for (size_t i = 0; i < number.size(); ++i)
    if (number[i] < '0' || number[i] > '9') return false;
  return true;
}

std::string digestResponse(const std::string& username, const std::string& realm,
                           const std::string& password, const std::string& method,
                           const std::string& uri, const std::string& nonce,
                           const std::string& nc, const std::string& cnonce,
                           const std::string& qop) {
  std::string ha1 = md5Hex(username + ":" + realm + ":" + password);
  std::string ha2 = md5Hex(method + ":" + uri);
  if (qop.empty()) return md5Hex(ha1 + ":" + nonce + ":" + ha2);
  return md5Hex(ha1 + ":" + nonce + ":" + nc + ":" + cnonce + ":" + qop + ":" + ha2);
}

uint8_t linearToUlaw(int sample) {
  const int bias = 0x84;
  const int clip = 32635;
  int sign = 0;
  if (sample < 0) {
    sign = 0x80;
    sample = -sample;
  }
  if (sample > clip) sample = clip;
  sample += bias;
  int exponent = 7;
  for (int mask = 0x4000; (sample & mask) == 0 && exponent > 0; mask >>= 1) --exponent;
  int mantissa = (sample >> (exponent + 3)) & 0x0f;
  return static_cast<uint8_t>(~(sign | (exponent << 4) | mantissa));
}

SipPhone::SipPhone(PhonePlatform& platform, const PhoneConfig& config)
    : platform_(platform), config_(config) {
  for (int i = 0; i < 256; ++i)
    sine_[i] = static_cast<int16_t>(6000.0 * std::sin(2.0 * 3.14159265358979 * i / 256.0));
  phaseStep_ = static_cast<uint32_t>((static_cast<uint64_t>(config_.toneHz) << 32) / 8000);
}

void SipPhone::emit(PhoneEvent event, int code, const std::string& detail) {
  platform_.event(event, code, detail);
}

uint32_t SipPhone::now() { return platform_.milliseconds(); }

std::string SipPhone::randomHex(size_t length) {
  static const char kHex[] = "0123456789abcdef";
  std::string result;
  while (result.size() < length) {
    uint32_t value = platform_.randomNumber();
    for (int i = 0; i < 8 && result.size() < length; ++i, value >>= 4) result.push_back(kHex[value & 0x0f]);
  }
  return result;
}

std::string SipPhone::branch() { return "z9hG4bK" + randomHex(16); }

std::string SipPhone::localUri() const { return "sip:" + config_.number + "@" + config_.server; }

std::string SipPhone::contactHeader() const {
  return "Contact: <sip:" + config_.number + "@" + localIp_ + ":" + std::to_string(config_.sipPort) + ">\r\n";
}

std::string SipPhone::sdp() const {
  std::string session = std::to_string(sdpSession_);
  return "v=0\r\no=- " + session + " " + session + " IN IP4 " + localIp_ +
         "\r\ns=telefon\r\nc=IN IP4 " + localIp_ + "\r\nt=0 0\r\nm=audio " +
         std::to_string(config_.rtpPort) +
         " RTP/AVP 0\r\na=rtpmap:0 PCMU/8000\r\na=ptime:20\r\na=sendrecv\r\n";
}

std::string SipPhone::request(const std::string& method, const std::string& uri,
                              const std::string& viaBranch, const std::string& from,
                              const std::string& to, const std::string& callId, uint32_t cseq,
                              const std::string& extra, const std::string& body) const {
  std::string message = method + " " + uri + " SIP/2.0\r\n";
  message += "Via: SIP/2.0/UDP " + localIp_ + ":" + std::to_string(config_.sipPort) +
             ";branch=" + viaBranch + ";rport\r\n";
  message += "Max-Forwards: 70\r\n";
  message += "From: " + from + "\r\nTo: " + to + "\r\nCall-ID: " + callId + "\r\n";
  message += "CSeq: " + std::to_string(cseq) + " " + method + "\r\n";
  message += "User-Agent: telefon-esp32\r\n" + extra;
  if (!body.empty()) message += "Content-Type: application/sdp\r\n";
  message += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
  return message;
}

std::string SipPhone::response(const RequestHeaders& headers, int code, const std::string& reason,
                               const std::string& toTag, const std::string& extra,
                               const std::string& body) const {
  std::string message = "SIP/2.0 " + std::to_string(code) + " " + reason + "\r\n";
  for (size_t i = 0; i < headers.via.size(); ++i) message += "Via: " + headers.via[i] + "\r\n";
  std::string to = headers.to;
  if (!toTag.empty() && headerParam(to, "tag").empty()) to += ";tag=" + toTag;
  message += "From: " + headers.from + "\r\nTo: " + to + "\r\nCall-ID: " + headers.callId +
             "\r\nCSeq: " + headers.cseq + "\r\nUser-Agent: telefon-esp32\r\n" + extra;
  if (!body.empty()) message += "Content-Type: application/sdp\r\n";
  message += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
  return message;
}

SipPhone::RequestHeaders SipPhone::headersOf(const SipMessage& message) {
  RequestHeaders headers;
  headers.via = message.all("via");
  headers.from = message.get("from");
  headers.to = message.get("to");
  headers.callId = message.get("call-id");
  headers.cseq = message.get("cseq");
  return headers;
}

void SipPhone::begin(Transaction& transaction, const std::string& method, uint32_t cseq,
                     const std::string& message) {
  uint32_t time = now();
  transaction.active = true;
  transaction.provisional = false;
  transaction.method = method;
  transaction.message = message;
  transaction.cseq = cseq;
  transaction.interval = kT1;
  transaction.next = time + kT1;
  transaction.deadline = time + kTimeout;
  platform_.sendSip(message);
}

void SipPhone::retransmit(Transaction& transaction, uint32_t time) {
  if (!transaction.active || transaction.provisional || !due(time, transaction.next)) return;
  platform_.sendSip(transaction.message);
  transaction.interval = transaction.interval * 2 > kT2 ? kT2 : transaction.interval * 2;
  transaction.next = time + transaction.interval;
}

std::string SipPhone::authorize(const SipMessage& challenge, const std::string& method,
                                const std::string& uri) {
  bool proxy = challenge.status == 407;
  std::vector<std::string> offers = challenge.all(proxy ? "proxy-authenticate" : "www-authenticate");
  for (size_t i = 0; i < offers.size(); ++i) {
    if (lower(offers[i]).compare(0, 7, "digest ") != 0) continue;
    std::vector<std::pair<std::string, std::string> > params = parseChallenge(offers[i]);
    std::string realm, nonce, algorithm, qopOptions, opaque;
    lookup(params, "algorithm", algorithm);
    if (!algorithm.empty() && lower(algorithm) != "md5") continue;
    if (!lookup(params, "realm", realm) || !lookup(params, "nonce", nonce)) continue;
    std::string qop;
    if (lookup(params, "qop", qopOptions)) {
      std::string options = "," + lower(qopOptions) + ",";
      for (size_t c = 0; c < options.size(); ++c)
        if (options[c] == ' ') options.erase(c--, 1);
      if (options.find(",auth,") == std::string::npos) continue;
      qop = "auth";
    }
    if (nonce != nonce_) {
      nonce_ = nonce;
      nonceCount_ = 0;
    }
    char nc[9];
    std::snprintf(nc, sizeof(nc), "%08lx", static_cast<unsigned long>(++nonceCount_));
    std::string cnonce = randomHex(16);
    std::string header = std::string(proxy ? "Proxy-Authorization" : "Authorization") +
                         ": Digest username=\"" + config_.number + "\", realm=\"" + realm +
                         "\", nonce=\"" + nonce + "\", uri=\"" + uri + "\", response=\"" +
                         digestResponse(config_.number, realm, config_.password, method, uri,
                                        nonce, nc, cnonce, qop) +
                         "\", algorithm=MD5";
    if (!qop.empty()) header += ", qop=auth, nc=" + std::string(nc) + ", cnonce=\"" + cnonce + "\"";
    if (lookup(params, "opaque", opaque)) header += ", opaque=\"" + opaque + "\"";
    return header + "\r\n";
  }
  emit(PhoneEvent::Error, challenge.status, "unsupported authentication challenge");
  return std::string();
}

void SipPhone::start(const std::string& localIp) {
  abandonCall();
  reg_ = Transaction();
  localIp_ = localIp;
  running_ = true;
  registered_ = false;
  unregistering_ = false;
  refreshPending_ = false;
  regAuthTried_ = false;
  regCallId_ = randomHex(20) + "@telefon";
  regTag_ = randomHex(8);
  sendRegister(std::string());
}

void SipPhone::suspend(const std::string& reason) {
  abandonCall();
  bool wasRunning = running_;
  reg_ = Transaction();
  running_ = false;
  registered_ = false;
  unregistering_ = false;
  refreshPending_ = false;
  if (wasRunning) emit(PhoneEvent::Offline, 0, reason);
}

void SipPhone::stop() {
  if (!running_) {
    emit(PhoneEvent::Error, 0, "phone is not running");
    return;
  }
  abandonCall();
  unregistering_ = true;
  refreshPending_ = false;
  regAuthTried_ = false;
  sendRegister(std::string());
}

void SipPhone::sendRegister(const std::string& authorization) {
  ++regCseq_;
  std::string extra = contactHeader() + "Expires: " +
                      std::to_string(unregistering_ ? 0 : kRegisterExpires) + "\r\n" + kAllow +
                      authorization;
  std::string from = "<" + localUri() + ">;tag=" + regTag_;
  begin(reg_, "REGISTER", regCseq_,
        request("REGISTER", "sip:" + config_.server, branch(), from, "<" + localUri() + ">",
                regCallId_, regCseq_, extra, std::string()));
}

void SipPhone::registrationFailed(int code, const std::string& reason) {
  reg_.active = false;
  registered_ = false;
  if (unregistering_) {
    unregistering_ = false;
    running_ = false;
    emit(PhoneEvent::Offline, code, "stopped; reset the board to start again");
    return;
  }
  emit(PhoneEvent::Offline, code, reason.empty() ? "unavailable" : reason);
  refreshAt_ = now() + kRetryDelay;
  refreshPending_ = true;
}

void SipPhone::onRegisterResponse(const SipMessage& message) {
  if (message.status < 200) {
    reg_.provisional = true;
    return;
  }
  reg_.active = false;
  bool challenged = message.status == 401 || message.status == 407;
  if (challenged && (!regAuthTried_ || lower(message.get(message.status == 407 ? "proxy-authenticate" : "www-authenticate")).find("stale=true") != std::string::npos)) {
    std::string authorization = authorize(message, "REGISTER", "sip:" + config_.server);
    if (!authorization.empty()) {
      regAuthTried_ = true;
      sendRegister(authorization);
      return;
    }
  }
  regAuthTried_ = false;
  if (message.status >= 300) {
    registrationFailed(message.status, challenged ? "authentication failed; check number and password" : message.reason);
    return;
  }
  if (unregistering_) {
    unregistering_ = false;
    running_ = false;
    registered_ = false;
    emit(PhoneEvent::Offline, message.status, "unregistered; reset the board to start again");
    return;
  }
  uint32_t expires = kRegisterExpires;
  std::string value = message.get("expires");
  if (value.empty()) value = headerParam(message.get("contact"), "expires");
  if (!value.empty()) {
    unsigned long parsed = std::strtoul(value.c_str(), nullptr, 10);
    if (parsed > 0) expires = static_cast<uint32_t>(parsed);
  }
  if (expires < 20) expires = 20;
  refreshAt_ = now() + expires * 750;
  refreshPending_ = true;
  if (!registered_) {
    registered_ = true;
    emit(PhoneEvent::Ready, message.status, "ready");
  }
}

bool SipPhone::dial(const std::string& number) {
  if (!validNumber(number) || !registered_ || state_ != CallState::Idle) {
    emit(PhoneEvent::Error, 0, "dial requires a four-digit number, ready registration, and no active call");
    return false;
  }
  resetCall();
  outgoing_ = true;
  state_ = CallState::Calling;
  callId_ = randomHex(20) + "@telefon";
  localTag_ = randomHex(8);
  inviteUri_ = "sip:" + number + "@" + config_.server;
  localHeader_ = "<" + localUri() + ">;tag=" + localTag_;
  remoteHeader_ = "<" + inviteUri_ + ">";
  remoteTarget_ = inviteUri_;
  localCseq_ = 1;
  sdpSession_ = platform_.randomNumber() & 0x7fffffff;
  sendInvite(std::string());
  return true;
}

void SipPhone::sendInvite(const std::string& authorization) {
  inviteCseq_ = localCseq_++;
  inviteBranch_ = branch();
  begin(invite_, "INVITE", inviteCseq_,
        request("INVITE", inviteUri_, inviteBranch_, localHeader_, "<" + inviteUri_ + ">", callId_,
                inviteCseq_, contactHeader() + kAllow + authorization, sdp()));
}

void SipPhone::sendCancel() {
  cancelPending_ = false;
  begin(request_, "CANCEL", inviteCseq_,
        request("CANCEL", inviteUri_, inviteBranch_, localHeader_, "<" + inviteUri_ + ">", callId_,
                inviteCseq_, std::string(), std::string()));
}

void SipPhone::sendBye() {
  uint32_t cseq = localCseq_++;
  begin(request_, "BYE", cseq,
        request("BYE", remoteTarget_, branch(), localHeader_, remoteHeader_, callId_, cseq,
                std::string(), std::string()));
  enterEnding();
}

void SipPhone::enterEnding() {
  state_ = CallState::Ending;
  endingDeadline_ = now() + kTimeout;
}

void SipPhone::onInviteResponse(const SipMessage& message) {
  if (message.status < 200) {
    if (answered_ || !invite_.active) return;
    invite_.provisional = true;
    if (cancelPending_) sendCancel();
    if (message.status >= 180 && !ringingReported_ && !cancelRequested_) {
      ringingReported_ = true;
      emit(PhoneEvent::Ringing, message.status, "ringing");
    }
    return;
  }
  if (message.status < 300) {
    if (answered_) {
      if (!lastAck_.empty()) platform_.sendSip(lastAck_);
      return;
    }
    answered_ = true;
    invite_.active = false;
    remoteHeader_ = message.get("to");
    std::string target = uriOf(message.get("contact"));
    if (!target.empty()) remoteTarget_ = target;
    lastAck_ = request("ACK", remoteTarget_, branch(), localHeader_, remoteHeader_, callId_,
                       inviteCseq_, std::string(), std::string());
    platform_.sendSip(lastAck_);
    if (cancelRequested_) {
      sendBye();
      return;
    }
    std::string host;
    uint16_t port = 0;
    if (!parseSdp(message.body, host, port)) {
      emit(PhoneEvent::Error, 488, "audio negotiation failed");
      sendBye();
      return;
    }
    rtpHost_ = host;
    rtpPort_ = port;
    state_ = CallState::Confirmed;
    emit(PhoneEvent::Connected, message.status, "connected");
    startMedia();
    return;
  }
  if (answered_) return;
  invite_.active = false;
  failureAck_ = request("ACK", inviteUri_, inviteBranch_, localHeader_, message.get("to"), callId_,
                        inviteCseq_, std::string(), std::string());
  failureAckCallId_ = callId_;
  failureAckCseq_ = inviteCseq_;
  platform_.sendSip(failureAck_);
  if ((message.status == 401 || message.status == 407) && !inviteAuthTried_ && !cancelRequested_) {
    std::string authorization = authorize(message, "INVITE", inviteUri_);
    if (!authorization.empty()) {
      inviteAuthTried_ = true;
      sendInvite(authorization);
      return;
    }
  }
  endCall(message.status, message.reason);
}

void SipPhone::onRequestResponse(const SipMessage& message) {
  if (message.status < 200) return;
  request_.active = false;
  // A CANCEL is complete only after the INVITE receives its final response.
  if (request_.method == "BYE") endCall(200, "Normal call clearing");
}

void SipPhone::onResponse(const SipMessage& message) {
  uint32_t cseq = 0;
  std::string method;
  if (!parseCseq(message.get("cseq"), cseq, method)) return;
  std::string callId = message.get("call-id");
  if (method == "INVITE" && message.status >= 300 && !failureAck_.empty() &&
      callId == failureAckCallId_ && cseq == failureAckCseq_ &&
      !(invite_.active && callId == callId_ && cseq == inviteCseq_)) {
    platform_.sendSip(failureAck_);
    return;
  }
  if (method == "REGISTER") {
    if (reg_.active && callId == regCallId_ && cseq == reg_.cseq) onRegisterResponse(message);
    return;
  }
  if (callId_.empty() || callId != callId_) return;
  if (method == "INVITE") {
    if (outgoing_ && cseq == inviteCseq_) onInviteResponse(message);
    return;
  }
  if (request_.active && method == request_.method && cseq == request_.cseq) onRequestResponse(message);
}

void SipPhone::onRequest(const SipMessage& message) {
  if (message.method == "INVITE") return onInvite(message);
  if (message.method == "ACK") return onAck(message);
  if (message.method == "CANCEL") return onCancel(message);
  if (message.method == "BYE") return onBye(message);
  RequestHeaders headers = headersOf(message);
  if (message.method == "OPTIONS") {
    platform_.sendSip(response(headers, 200, "OK", randomHex(8),
                               std::string(kAllow) + "Accept: application/sdp\r\n", std::string()));
    return;
  }
  platform_.sendSip(response(headers, 501, "Not Implemented", randomHex(8), kAllow, std::string()));
}

void SipPhone::onInvite(const SipMessage& message) {
  RequestHeaders headers = headersOf(message);
  std::string callId = headers.callId;
  uint32_t cseq = 0;
  std::string method;
  if (!parseCseq(headers.cseq, cseq, method)) return;

  if (!callId_.empty() && callId == callId_) {
    if (!outgoing_ && cseq == remoteInviteCseq_) {
      if (!lastInviteResponse_.empty()) platform_.sendSip(lastInviteResponse_);
      return;
    }
    if (answerPending_ && cseq == answerCseq_) {
      platform_.sendSip(pendingAnswer_);
      return;
    }
    if (state_ == CallState::Confirmed && !headerParam(headers.to, "tag").empty()) {
      std::string host = rtpHost_;
      uint16_t port = rtpPort_;
      if (!message.body.empty() && !parseSdp(message.body, host, port)) {
        platform_.sendSip(response(headers, 488, "Not Acceptable Here", std::string(), std::string(), std::string()));
        return;
      }
      rtpHost_ = host;
      rtpPort_ = port;
      startAnswer(response(headers, 200, "OK", std::string(), contactHeader() + kAllow, sdp()), cseq);
      return;
    }
    platform_.sendSip(response(headers, 491, "Request Pending", std::string(), std::string(), std::string()));
    return;
  }
  if (!recentCallId_.empty() && callId == recentCallId_ && cseq == recentInviteCseq_) {
    if (!recentInviteResponse_.empty()) platform_.sendSip(recentInviteResponse_);
    return;
  }
  if (state_ != CallState::Idle) {
    platform_.sendSip(response(headers, 486, "Busy Here", randomHex(8), std::string(), std::string()));
    return;
  }
  if (!registered_) {
    platform_.sendSip(response(headers, 480, "Temporarily Unavailable", randomHex(8), std::string(), std::string()));
    return;
  }
  if (!headerParam(headers.to, "tag").empty()) {
    platform_.sendSip(response(headers, 481, "Call/Transaction Does Not Exist", std::string(), std::string(), std::string()));
    return;
  }
  std::string host;
  uint16_t port = 0;
  if (!parseSdp(message.body, host, port)) {
    platform_.sendSip(response(headers, 488, "Not Acceptable Here", randomHex(8), std::string(), std::string()));
    return;
  }

  resetCall();
  outgoing_ = false;
  callId_ = callId;
  localTag_ = randomHex(8);
  remoteInviteCseq_ = cseq;
  inviteHeaders_ = headers;
  localHeader_ = headers.to + ";tag=" + localTag_;
  remoteHeader_ = headers.from;
  remoteTarget_ = uriOf(message.get("contact"));
  if (remoteTarget_.empty()) remoteTarget_ = uriOf(headers.from);
  rtpHost_ = host;
  rtpPort_ = port;
  localCseq_ = 1;
  sdpSession_ = platform_.randomNumber() & 0x7fffffff;
  state_ = CallState::Incoming;
  platform_.sendSip(response(headers, 100, "Trying", std::string(), std::string(), std::string()));
  lastInviteResponse_ = response(headers, 180, "Ringing", localTag_, contactHeader(), std::string());
  platform_.sendSip(lastInviteResponse_);
  emit(PhoneEvent::Incoming, 180, "from " + userOf(headers.from) +
       (config_.autoAnswer ? "; answering automatically" : "; use answer or decline"));
  if (config_.autoAnswer) answer();
}

void SipPhone::onAck(const SipMessage& message) {
  if (callId_.empty() || message.get("call-id") != callId_ || !answerPending_) return;
  uint32_t cseq = 0;
  std::string method;
  if (!parseCseq(message.get("cseq"), cseq, method) || cseq != answerCseq_) return;
  answerPending_ = false;
  if (state_ == CallState::Answering) {
    state_ = CallState::Confirmed;
    emit(PhoneEvent::Connected, 200, "connected");
    startMedia();
  }
}

void SipPhone::onCancel(const SipMessage& message) {
  RequestHeaders headers = headersOf(message);
  uint32_t cseq = 0;
  std::string method;
  parseCseq(headers.cseq, cseq, method);
  if (!callId_.empty() && headers.callId == callId_ && !outgoing_) {
    platform_.sendSip(response(headers, 200, "OK", localTag_, std::string(), std::string()));
    if (state_ == CallState::Incoming && cseq == remoteInviteCseq_) {
      lastInviteResponse_ = response(inviteHeaders_, 487, "Request Terminated", localTag_, std::string(), std::string());
      platform_.sendSip(lastInviteResponse_);
      endCall(487, "Request Terminated");
    }
    return;
  }
  platform_.sendSip(response(headers, 481, "Call/Transaction Does Not Exist", randomHex(8), std::string(), std::string()));
}

void SipPhone::onBye(const SipMessage& message) {
  RequestHeaders headers = headersOf(message);
  if (!callId_.empty() && headers.callId == callId_) {
    platform_.sendSip(response(headers, 200, "OK", localTag_, std::string(), std::string()));
    endCall(200, "Normal call clearing");
    return;
  }
  if (!recentCallId_.empty() && headers.callId == recentCallId_) {
    platform_.sendSip(response(headers, 200, "OK", std::string(), std::string(), std::string()));
    return;
  }
  platform_.sendSip(response(headers, 481, "Call/Transaction Does Not Exist", randomHex(8), std::string(), std::string()));
}

bool SipPhone::answer() {
  if (state_ != CallState::Incoming) {
    emit(PhoneEvent::Error, 0, "no incoming call to answer");
    return false;
  }
  lastInviteResponse_ = response(inviteHeaders_, 200, "OK", localTag_, contactHeader() + kAllow, sdp());
  state_ = CallState::Answering;
  startAnswer(lastInviteResponse_, remoteInviteCseq_);
  return true;
}

bool SipPhone::decline() {
  if (state_ != CallState::Incoming) {
    emit(PhoneEvent::Error, 0, "no incoming call to decline");
    return false;
  }
  lastInviteResponse_ = response(inviteHeaders_, 603, "Decline", localTag_, std::string(), std::string());
  platform_.sendSip(lastInviteResponse_);
  endCall(603, "Decline");
  return true;
}

bool SipPhone::hangup() {
  switch (state_) {
    case CallState::Idle:
      emit(PhoneEvent::Error, 0, "no call to hang up");
      return false;
    case CallState::Calling:
      cancelRequested_ = true;
      enterEnding();
      if (invite_.provisional)
        sendCancel();
      else
        cancelPending_ = true;
      return true;
    case CallState::Incoming:
      return decline();
    case CallState::Answering:
    case CallState::Confirmed:
      sendBye();
      return true;
    case CallState::Ending:
      emit(PhoneEvent::Error, 0, "call is already ending");
      return false;
  }
  return false;
}

void SipPhone::startAnswer(const std::string& message, uint32_t cseq) {
  uint32_t time = now();
  pendingAnswer_ = message;
  answerCseq_ = cseq;
  answerPending_ = true;
  answerInterval_ = kT1;
  answerNext_ = time + kT1;
  answerDeadline_ = time + kTimeout;
  platform_.sendSip(message);
}

void SipPhone::startMedia() {
  mediaActive_ = true;
  rtpSeq_ = static_cast<uint16_t>(platform_.randomNumber());
  rtpTimestamp_ = platform_.randomNumber();
  ssrc_ = platform_.randomNumber();
  nextFrame_ = now();
  phase_ = 0;
  sent_ = 0;
  received_ = 0;
  emit(PhoneEvent::Media, 0, config_.toneHz ? "RTP/PCMU mock tone" : "RTP/PCMU mock silence");
}

void SipPhone::sendMedia(uint32_t time) {
  if (!mediaActive_) return;
  // After a stall, resynchronise instead of sending a burst of old frames.
  if (static_cast<int32_t>(time - nextFrame_) > 200) nextFrame_ = time;
  for (int i = 0; i < 3 && due(time, nextFrame_); ++i) {
    sendFrame();
    nextFrame_ += kFrameMs;
  }
}

void SipPhone::sendFrame() {
  uint8_t packet[12 + kFrameSamples];
  packet[0] = 0x80;
  packet[1] = sent_ == 0 ? 0x80 : 0x00;
  packet[2] = static_cast<uint8_t>(rtpSeq_ >> 8);
  packet[3] = static_cast<uint8_t>(rtpSeq_);
  for (int i = 0; i < 4; ++i) {
    packet[4 + i] = static_cast<uint8_t>(rtpTimestamp_ >> (24 - 8 * i));
    packet[8 + i] = static_cast<uint8_t>(ssrc_ >> (24 - 8 * i));
  }
  for (size_t i = 0; i < kFrameSamples; ++i) {
    int sample = 0;
    if (config_.toneHz) {
      sample = sine_[phase_ >> 24];
      phase_ += phaseStep_;
    }
    packet[12 + i] = linearToUlaw(sample);
  }
  platform_.sendRtp(rtpHost_, rtpPort_, packet, sizeof(packet));
  ++rtpSeq_;
  rtpTimestamp_ += kFrameSamples;
  ++sent_;
}

void SipPhone::receiveRtp(const uint8_t* data, size_t length) {
  if (!mediaActive_ || length < 12 || (data[0] >> 6) != 2 || (data[1] & 0x7f) != 0) return;
  size_t offset = 12 + (data[0] & 0x0f) * 4;
  if (offset > length) return;
  if (data[0] & 0x10) {
    if (length - offset < 4) return;
    size_t extension = 4 + ((size_t(data[offset + 2]) << 8) | data[offset + 3]) * 4;
    if (extension > length - offset) return;
    offset += extension;
  }
  size_t end = length;
  if (data[0] & 0x20) {
    size_t padding = data[length - 1];
    if (!padding || padding > length - offset) return;
    end -= padding;
  }
  if (end <= offset || end - offset > 320) return;
  uint16_t sequence = static_cast<uint16_t>((uint16_t(data[2]) << 8) | data[3]);
  uint32_t timestamp = (uint32_t(data[4]) << 24) | (uint32_t(data[5]) << 16) |
                       (uint32_t(data[6]) << 8) | data[7];
  ++received_;
  platform_.receivePcmu(data + offset, end - offset, sequence, timestamp);
}

void SipPhone::resetCall() {
  state_ = CallState::Idle;
  outgoing_ = false;
  answered_ = false;
  inviteAuthTried_ = false;
  cancelRequested_ = false;
  cancelPending_ = false;
  ringingReported_ = false;
  callId_.clear();
  localTag_.clear();
  localHeader_.clear();
  remoteHeader_.clear();
  remoteTarget_.clear();
  inviteUri_.clear();
  inviteBranch_.clear();
  lastAck_.clear();
  lastInviteResponse_.clear();
  inviteHeaders_ = RequestHeaders();
  invite_ = Transaction();
  request_ = Transaction();
  answerPending_ = false;
  pendingAnswer_.clear();
  mediaActive_ = false;
}

void SipPhone::endCall(int code, const std::string& reason) {
  if (state_ == CallState::Idle) return;
  std::string detail = reason;
  if (mediaActive_)
    detail += " (rtp sent=" + std::to_string(sent_) + " received=" + std::to_string(received_) + ")";
  recentCallId_ = callId_;
  recentInviteCseq_ = outgoing_ ? 0 : remoteInviteCseq_;
  recentInviteResponse_ = outgoing_ ? std::string() : lastInviteResponse_;
  resetCall();
  emit(PhoneEvent::Ended, code, detail);
}

// Best-effort hang-up used when stopping or when the network changes.
void SipPhone::abandonCall() {
  switch (state_) {
    case CallState::Idle:
      return;
    case CallState::Incoming:
      platform_.sendSip(response(inviteHeaders_, 603, "Decline", localTag_, std::string(), std::string()));
      break;
    case CallState::Calling:
      if (invite_.provisional)
        platform_.sendSip(request("CANCEL", inviteUri_, inviteBranch_, localHeader_, "<" + inviteUri_ + ">",
                                  callId_, inviteCseq_, std::string(), std::string()));
      break;
    case CallState::Answering:
    case CallState::Confirmed:
      platform_.sendSip(request("BYE", remoteTarget_, branch(), localHeader_, remoteHeader_, callId_,
                                localCseq_++, std::string(), std::string()));
      break;
    case CallState::Ending:
      break;
  }
  endCall(200, "Normal call clearing");
}

void SipPhone::poll() {
  if (!running_) return;
  uint32_t time = now();
  retransmit(reg_, time);
  retransmit(invite_, time);
  retransmit(request_, time);
  if (reg_.active && due(time, reg_.deadline)) registrationFailed(408, "Request Timeout");
  if (invite_.active && !invite_.provisional && due(time, invite_.deadline)) {
    invite_.active = false;
    endCall(408, "Request Timeout");
  }
  if (request_.active && due(time, request_.deadline)) {
    request_.active = false;
    endCall(408, "Request Timeout");
  }
  if (answerPending_) {
    if (due(time, answerDeadline_)) {
      answerPending_ = false;
      if (state_ == CallState::Answering) {
        emit(PhoneEvent::Error, 408, "caller did not acknowledge the answer");
        sendBye();
      }
    } else if (due(time, answerNext_)) {
      platform_.sendSip(pendingAnswer_);
      answerInterval_ = answerInterval_ * 2 > kT2 ? kT2 : answerInterval_ * 2;
      answerNext_ = time + answerInterval_;
    }
  }
  if (state_ == CallState::Ending && due(time, endingDeadline_)) endCall(408, "Request Timeout");
  if (running_ && refreshPending_ && !reg_.active && due(time, refreshAt_)) {
    refreshPending_ = false;
    regAuthTried_ = false;
    sendRegister(std::string());
  }
  sendMedia(time);
}

void SipPhone::receiveSip(const char* data, size_t length) {
  if (!running_) return;
  SipMessage message;
  if (!parseMessage(data, length, message)) return;
  if (message.get("call-id").empty() || message.get("cseq").empty() || message.get("from").empty() ||
      message.get("to").empty() || message.all("via").empty())
    return;
  if (message.request)
    onRequest(message);
  else
    onResponse(message);
}

Command SipPhone::run(const std::string& input) {
  std::string line = trim(input);
  if (line.empty()) return Command::Handled;
  if (line.compare(0, 5, "dial ") == 0) {
    dial(trim(line.substr(5)));
    return Command::Handled;
  }
  if (line == "answer") {
    answer();
    return Command::Handled;
  }
  if (line == "decline") {
    decline();
    return Command::Handled;
  }
  if (line == "hangup") {
    hangup();
    return Command::Handled;
  }
  if (line == "quit") {
    stop();
    return Command::Handled;
  }
  if (line == "status") return Command::Status;
  if (line == "help") return Command::Help;
  return Command::Unknown;
}

const char* SipPhone::callState() const {
  switch (state_) {
    case CallState::Idle: return "idle";
    case CallState::Calling: return "calling";
    case CallState::Incoming: return "incoming";
    case CallState::Answering: return "answering";
    case CallState::Confirmed: return "in call";
    case CallState::Ending: return "ending";
  }
  return "unknown";
}

MediaStats SipPhone::media() const {
  MediaStats stats;
  stats.active = mediaActive_;
  stats.sent = sent_;
  stats.received = received_;
  return stats;
}

}  // namespace telefon
