# make MODULE=<file> builds cdi.ps-exe with that CD-i program module in it, and
# make DISC=1 one that starts the program on the disc in the drive. With
# TRACK=<file> too, that disc is a small CD-i track in memory, for a test on a
# console without one. After a change of TRACK, remove track.o.
# After a change of MODULE, remove module.h. INTERPRETER=1 leaves the translator out.
MODULE ?= ../tests/hello.mod
BUILD ?= ReleaseFast
TARGET = cdi
TYPE = ps-exe

SRCS = \
main.cpp \
drive.cpp \
dyuv.S \
runlength.s \
sound.cpp \
video.cpp \
../m68k/m68k.cpp \
../m68k/jit.cpp \
../os/blackbox.cpp \
../os/calls.cpp \
../os/disc.cpp \
../os/display.cpp \
../os/events.cpp \
../os/files.cpp \
../os/globals.cpp \
../os/library.cpp \
../os/memory.cpp \
../os/math.cpp \
../os/play.cpp \
../os/process.cpp \
../os/real.cpp \
../os/services.cpp \
../os/sound.cpp \
../os/system.cpp \
../os/traps.cpp \
../os/video.cpp \

CPPFLAGS += -I.. -I../nugget
CXXFLAGS = -std=c++20
# Room for translated code is worth more than speed in these.
SMALL = blackbox calls disc events files globals library math memory play process real services sound system traps video
$(SMALL:%=../os/%.o) drive.o: CPPFLAGS += -Os
../m68k/m68k.o ../m68k/jit.o main.o: CPPFLAGS += -O2
ifndef INTERPRETER
CPPFLAGS += -DM68K_JIT
endif
ifdef DISC
CPPFLAGS += -DDISC
endif
ifdef TRACK
CPPFLAGS += -DTRACK=\"$(abspath $(TRACK))\"
SRCS += track.S
endif
CPPFLAGS += $(EXTRA)
# What the log begins with. A release is built with VERSION=<tag>.
VERSION ?= $(shell git describe --tags --always --dirty 2>/dev/null)
VARIANT = $(if $(findstring STATS,$(EXTRA)), speed,$(if $(findstring TRACE,$(EXTRA)), trace))
main.o ../os/blackbox.o: CPPFLAGS += '-DVERSION="$(VERSION)$(VARIANT)"'
LDFLAGS += -Wl,--wrap=_ZN5psyqo6Kernel8Internal5abortEPKcSt15source_location

include ../nugget/psyqo/psyqo.mk

module.h: $(MODULE)
	xxd -i -n c_module $< | sed 's/^unsigned char/static const unsigned char/; s/^unsigned int/static const unsigned/' > $@

ifndef DISC
main.o main.dep: module.h
endif
