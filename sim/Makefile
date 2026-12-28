# BlackDeck desktop simulator.
#   make -C sim [O=build] [EXCLUDE="commons/modules/games/duel.c ..."] [SAN=1]
#
# Every .c file under app/ and the portable source tree is built; objects mirror the
# source tree under $(O)/. Sources include headers relative to commons/
# (e.g. #include "core/bd.h").
ROOT    := ..
FLAVOUR ?= tdeck
DEVICE  := flavours/$(FLAVOUR)
O       ?= $(if $(filter tdeck,$(FLAVOUR)),build,build-$(FLAVOUR))
STORAGE ?= $(if $(filter tdeck,$(FLAVOUR)),sim/root,sim/root-$(FLAVOUR))
EXCLUDE ?=
DIRS    := $(addprefix $(ROOT)/,commons/core commons/mesh commons/vm commons/hal/sim commons/modules $(DEVICE)/app)
SRCS    := $(shell find $(DIRS) -name '*.c')
SRCS    := $(filter-out $(addprefix $(ROOT)/,$(EXCLUDE)),$(SRCS))
HDRS    := $(shell find $(ROOT)/commons $(ROOT)/$(DEVICE)/app -name '*.h') $(ROOT)/$(DEVICE)/profile.h
OBJS    := $(patsubst $(ROOT)/%.c,$(O)/%.o,$(SRCS)) $(O)/stubs.o
CFLAGS  += -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers \
           -I$(ROOT) -I$(ROOT)/commons -I$(ROOT)/$(DEVICE) -DBD_SIM=1 $(shell sdl2-config --cflags)
LDLIBS  += $(shell sdl2-config --libs) -lm
ifeq ($(FLAVOUR),tab5)
LDLIBS += -ljpeg
endif
ifdef SAN
CFLAGS  += -fsanitize=address,undefined -fno-omit-frame-pointer
LDLIBS  += -fsanitize=address,undefined
endif
BIN     := $(O)/blackdeck-sim

all: $(BIN)
$(BIN): $(OBJS)
	$(CC) -o $@ $^ $(LDLIBS)
$(O)/%.o: $(ROOT)/%.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<
$(O)/stubs.o: stubs.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<
run: $(BIN)
	cd $(ROOT) && sim/$(BIN) --root $(STORAGE)
clean:
	rm -rf build build-*
.PHONY: all run clean
