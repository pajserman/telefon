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

.PHONY: all clean check-deps
all: build/telefon

check-deps:
	@$(PKG_CONFIG) --exists libpjproject || \
		{ echo "Missing dependency: install pjproject development files." >&2; exit 1; }

build/telefon: main.c phone.c phone.h | check-deps
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(PJ_CFLAGS) main.c phone.c -o $@ $(LDFLAGS) $(PJ_LIBS)

clean:
	rm -f build/telefon
