#ifndef TELEFON_I2S_OUTPUT_H
#define TELEFON_I2S_OUTPUT_H

#include <cstddef>
#include <cstdint>

namespace telefon {

// Shared by call playback and the standalone tone test; use only one at a time.
class I2sOutput {
 public:
  bool begin(int bitClock, int wordClock, int dataOut);
  bool write(const uint8_t* data, size_t length, size_t& written);
  void clear();
  void stop();

 private:
  bool active_ = false;
};

}  // namespace telefon

#endif
