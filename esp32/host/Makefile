CXX ?= c++
CXXFLAGS ?= -O2 -g
# The ESP32 Arduino core compiles as C++11, so the shared code must too.
WARNINGS = -std=c++11 -Wall -Wextra -Wpedantic -Werror
CORE = ../telefon_esp32/sip_phone.cpp ../telefon_esp32/md5.cpp
HEADERS = ../telefon_esp32/sip_phone.h ../telefon_esp32/md5.h
SERVICE = ../telefon_esp32/phone_service.cpp ../telefon_esp32/serial_console.cpp
SERVICE_HEADERS = ../telefon_esp32/phone_service.h ../telefon_esp32/serial_console.h
FAKES = fakes/Arduino.h fakes/WiFi.h fakes/WiFiUdp.h fakes/esp_system.h
I2S = ../telefon_esp32/i2s_output.cpp
I2S_HEADERS = ../telefon_esp32/i2s_output.h fakes/driver/i2s.h

.PHONY: all test clean
all: build/telefon-sim build/test-core build/test-service build/test-dac build/test-call-audio

build/telefon-sim: sim.cpp $(CORE) $(HEADERS)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(WARNINGS) sim.cpp $(CORE) -o $@

build/test-core: test_core.cpp $(CORE) $(HEADERS)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(WARNINGS) test_core.cpp $(CORE) -o $@

build/test-service: test_service.cpp $(SERVICE) $(CORE) $(HEADERS) $(SERVICE_HEADERS) $(FAKES)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(WARNINGS) -I fakes test_service.cpp $(SERVICE) $(CORE) -o $@

build/test-dac: test_dac.cpp ../telefon_esp32/dac_test.cpp ../telefon_esp32/dac_test.h fakes/Arduino.h $(I2S) $(I2S_HEADERS)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(WARNINGS) -I fakes test_dac.cpp ../telefon_esp32/dac_test.cpp $(I2S) -o $@

build/test-call-audio: test_call_audio.cpp ../telefon_esp32/call_audio.cpp ../telefon_esp32/call_audio.h fakes/Arduino.h $(I2S) $(I2S_HEADERS)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(WARNINGS) -I fakes test_call_audio.cpp ../telefon_esp32/call_audio.cpp $(I2S) -o $@

test: build/test-core build/test-service build/test-dac build/test-call-audio
	./build/test-core
	./build/test-service
	./build/test-dac
	./build/test-call-audio

clean:
	rm -rf build
