# BlackDeck desktop simulator.
#   make -C sim [O=build] [EXCLUDE="src/apps/games/duel.c ..."] [SAN=1]
#
# Every .c file under src/ is built except the ESP32 HAL; objects mirror the
# source tree under $(O)/. Sources include headers relative to src/
# (e.g. #include "core/bd.h").
ROOT    := ..
O       ?= build
EXCLUDE ?=
SRCS    := $(shell find $(ROOT)/src -name '*.c' -not -path '$(ROOT)/src/hal/esp/*')
SRCS    := $(filter-out $(addprefix $(ROOT)/,$(EXCLUDE)),$(SRCS))
HDRS    := $(shell find $(ROOT)/src -name '*.h')
OBJS    := $(patsubst $(ROOT)/src/%.c,$(O)/%.o,$(SRCS)) $(O)/stubs.o
CFLAGS  += -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers \
           -I$(ROOT)/src -DBD_SIM=1 $(shell sdl2-config --cflags)
LDLIBS  += $(shell sdl2-config --libs) -lm
ifdef SAN
CFLAGS  += -fsanitize=address,undefined -fno-omit-frame-pointer
LDLIBS  += -fsanitize=address,undefined
endif
BIN     := $(O)/blackdeck-sim

all: $(BIN)
$(BIN): $(OBJS)
	$(CC) -o $@ $^ $(LDLIBS)
$(O)/%.o: $(ROOT)/src/%.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<
$(O)/stubs.o: stubs.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<
run: $(BIN)
	cd $(ROOT) && sim/$(BIN) --root sim/root
clean:
	rm -rf build build-*
.PHONY: all run clean
