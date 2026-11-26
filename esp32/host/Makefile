CXX ?= c++
CXXFLAGS ?= -O2 -g
# The ESP32 Arduino core compiles as C++11, so the shared code must too.
WARNINGS = -std=c++11 -Wall -Wextra -Wpedantic -Werror
CORE = ../telefon_esp32/sip_phone.cpp ../telefon_esp32/md5.cpp
HEADERS = ../telefon_esp32/sip_phone.h ../telefon_esp32/md5.h

.PHONY: all test clean
all: build/telefon-sim build/test-core

build/telefon-sim: sim.cpp $(CORE) $(HEADERS)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(WARNINGS) sim.cpp $(CORE) -o $@

build/test-core: test_core.cpp $(CORE) $(HEADERS)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(WARNINGS) test_core.cpp $(CORE) -o $@

test: build/test-core
	./build/test-core

clean:
	rm -rf build
