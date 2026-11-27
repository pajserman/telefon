CC ?= cc
PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2 -g
WARNINGS = -std=c17 -Wall -Wextra -Wpedantic -Werror
PJ_CFLAGS = $(shell $(PKG_CONFIG) --cflags libpjproject)
PJ_LIBS = $(shell $(PKG_CONFIG) --libs --static libpjproject)

# Some prebuilt static PJSIP packages omit their crypto library search path.
ifneq ($(filter -lssl -lcrypto,$(PJ_LIBS)),)
PJ_LIBS += $(shell $(PKG_CONFIG) --libs-only-L openssl)
endif

.PHONY: all gui test-gui clean check-deps
all: build/telefon

check-deps:
	@$(PKG_CONFIG) --exists libpjproject || \
		{ echo "Missing dependency: install pjproject development files." >&2; exit 1; }

build/telefon: main.c phone.c phone.h | check-deps
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(PJ_CFLAGS) main.c phone.c -o $@ $(LDFLAGS) $(PJ_LIBS)

gui: build/Telefon.app/Contents/MacOS/telefon-gui

build/phone.o: phone.c phone.h | check-deps
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(PJ_CFLAGS) -c phone.c -o $@

build/Telefon.app/Contents/MacOS/telefon-gui: gui.m Info.plist phone.h build/phone.o
	@mkdir -p build/Telefon.app/Contents/MacOS
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -fobjc-arc gui.m build/phone.o -o $@ \
		$(LDFLAGS) $(PJ_LIBS) -framework AppKit -framework AVFoundation
	cp Info.plist build/Telefon.app/Contents/Info.plist
	codesign --force --sign - build/Telefon.app

test-gui: build/test-gui
	./build/test-gui

build/test-gui: test_gui.m gui.m phone.h
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -fobjc-arc test_gui.m -o $@ \
		-framework AppKit -framework AVFoundation

clean:
	rm -f build/telefon build/phone.o build/test-gui
	rm -rf build/Telefon.app
