// Runs the ESP32 SIP core on a computer, so the firmware logic can be tested
// against a real Telefon server without hardware.
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L

#include "../telefon_esp32/sip_phone.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <random>
#include <string>

namespace {

class PosixPlatform : public telefon::PhonePlatform {
 public:
  PosixPlatform(int sipSocket, int rtpSocket, const sockaddr_in& server)
      : sip_(sipSocket), rtp_(rtpSocket), server_(server), random_(std::random_device()()) {}

  void sendSip(const std::string& message) override {
    sendto(sip_, message.data(), message.size(), 0, reinterpret_cast<const sockaddr*>(&server_),
           sizeof(server_));
  }

  void sendRtp(const std::string& host, uint16_t port, const uint8_t* data, size_t length) override {
    sockaddr_in address;
    std::memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    if (inet_pton(AF_INET, host.c_str(), &address.sin_addr) != 1) return;
    sendto(rtp_, data, length, 0, reinterpret_cast<const sockaddr*>(&address), sizeof(address));
  }

  uint32_t milliseconds() override {
    timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return static_cast<uint32_t>(static_cast<uint64_t>(time.tv_sec) * 1000 + time.tv_nsec / 1000000);
  }

  uint32_t randomNumber() override { return static_cast<uint32_t>(random_()); }

  void event(telefon::PhoneEvent event, int code, const std::string& detail) override {
    std::printf("%s code=%d %s\n", telefon::eventLabel(event), code, detail.c_str());
    std::fflush(stdout);
  }

 private:
  int sip_;
  int rtp_;
  sockaddr_in server_;
  std::mt19937 random_;
};

int bindUdp(uint16_t port) {
  int descriptor = socket(AF_INET, SOCK_DGRAM, 0);
  if (descriptor < 0) return -1;
  sockaddr_in address;
  std::memset(&address, 0, sizeof(address));
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_ANY);
  address.sin_port = htons(port);
  if (bind(descriptor, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
    close(descriptor);
    return -1;
  }
  return descriptor;
}

bool readPassword(const char* path, std::string& password) {
  int descriptor = open(path, O_RDONLY | O_NOFOLLOW);
  if (descriptor < 0) return false;
  struct stat info;
  if (fstat(descriptor, &info) != 0 || !S_ISREG(info.st_mode) || info.st_uid != geteuid() ||
      (info.st_mode & 077) != 0) {
    close(descriptor);
    std::fputs("Password file must be a regular file owned by you with mode 600 or 400.\n", stderr);
    return false;
  }
  char buffer[257];
  ssize_t length = read(descriptor, buffer, sizeof(buffer) - 1);
  close(descriptor);
  if (length <= 0) return false;
  password.assign(buffer, static_cast<size_t>(length));
  password.erase(password.find_last_not_of("\r\n") + 1);
  return !password.empty();
}

void usage(const char* name) {
  std::fprintf(stderr,
               "Usage: %s --server IP --local-ip IP --number NNNN --password-file FILE\n"
               "       [--sip-port 5062] [--rtp-port 40002] [--tone HZ]\n",
               name);
}

}  // namespace

int main(int argc, char** argv) {
  telefon::PhoneConfig config;
  config.sipPort = 5062;
  config.rtpPort = 40002;
  std::string localIp;
  const char* passwordFile = nullptr;
  for (int i = 1; i + 1 < argc; i += 2) {
    std::string option = argv[i];
    if (option == "--server") config.server = argv[i + 1];
    else if (option == "--local-ip") localIp = argv[i + 1];
    else if (option == "--number") config.number = argv[i + 1];
    else if (option == "--password-file") passwordFile = argv[i + 1];
    else if (option == "--sip-port") config.sipPort = static_cast<uint16_t>(std::atoi(argv[i + 1]));
    else if (option == "--rtp-port") config.rtpPort = static_cast<uint16_t>(std::atoi(argv[i + 1]));
    else if (option == "--tone") config.toneHz = static_cast<unsigned>(std::atoi(argv[i + 1]));
    else {
      usage(argv[0]);
      return 2;
    }
  }
  sockaddr_in server;
  std::memset(&server, 0, sizeof(server));
  server.sin_family = AF_INET;
  server.sin_port = htons(5060);
  if (argc % 2 == 0 || config.server.empty() || localIp.empty() || passwordFile == nullptr ||
      !telefon::validNumber(config.number) ||
      inet_pton(AF_INET, config.server.c_str(), &server.sin_addr) != 1) {
    usage(argv[0]);
    return 2;
  }
  if (!readPassword(passwordFile, config.password)) {
    std::fputs("Cannot read password file.\n", stderr);
    return 1;
  }
  int sip = bindUdp(config.sipPort);
  int rtp = bindUdp(config.rtpPort);
  if (sip < 0 || rtp < 0) {
    std::perror("bind UDP ports");
    return 1;
  }

  PosixPlatform platform(sip, rtp, server);
  telefon::SipPhone phone(platform, config);
  std::puts("Commands: dial NNNN, answer, decline, hangup, status, help, quit");
  std::fflush(stdout);
  phone.start(localIp);

  std::string input;
  char buffer[4096];
  uint32_t lastStats = platform.milliseconds();
  bool inputOpen = true;
  while (phone.running()) {
    pollfd descriptors[3] = {{inputOpen ? 0 : -1, POLLIN, 0}, {sip, POLLIN, 0}, {rtp, POLLIN, 0}};
    if (poll(descriptors, 3, 5) < 0 && errno != EINTR) break;
    if (descriptors[1].revents & POLLIN) {
      ssize_t length = recv(sip, buffer, sizeof(buffer), 0);
      if (length > 0) phone.receiveSip(buffer, static_cast<size_t>(length));
    }
    while (descriptors[2].revents & POLLIN) {
      ssize_t length = recv(rtp, buffer, sizeof(buffer), MSG_DONTWAIT);
      if (length <= 0) break;
      phone.receiveRtp(reinterpret_cast<uint8_t*>(buffer), static_cast<size_t>(length));
    }
    if (descriptors[0].revents & (POLLIN | POLLHUP)) {
      ssize_t length = read(0, buffer, sizeof(buffer));
      if (length <= 0) {
        inputOpen = false;
        phone.stop();
      } else {
        input.append(buffer, static_cast<size_t>(length));
        size_t end;
        while ((end = input.find('\n')) != std::string::npos) {
          std::string line = input.substr(0, end);
          input.erase(0, end + 1);
          telefon::Command result = phone.run(line);
          if (result == telefon::Command::Status) {
            telefon::MediaStats media = phone.media();
            std::printf("status registration=%s call=%s rtp sent=%lu received=%lu\n",
                        phone.registered() ? "ready" : "unavailable", phone.callState(),
                        static_cast<unsigned long>(media.sent),
                        static_cast<unsigned long>(media.received));
          } else if (result == telefon::Command::Help) {
            std::puts("Commands: dial NNNN, answer, decline, hangup, status, help, quit");
          } else if (result == telefon::Command::Unknown) {
            std::puts("Unknown command. Use dial NNNN, answer, decline, hangup, status, or quit.");
          }
          std::fflush(stdout);
        }
      }
    }
    phone.poll();
    telefon::MediaStats media = phone.media();
    uint32_t time = platform.milliseconds();
    if (!media.active) {
      lastStats = time;
    } else if (time - lastStats >= 5000) {
      lastStats = time;
      std::printf("media rtp sent=%lu received=%lu\n", static_cast<unsigned long>(media.sent),
                  static_cast<unsigned long>(media.received));
      std::fflush(stdout);
    }
  }
  close(sip);
  close(rtp);
  return 0;
}
