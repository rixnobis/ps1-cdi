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
../os/calls.cpp \
../os/disc.cpp \
../os/display.cpp \
../os/events.cpp \
../os/files.cpp \
../os/memory.cpp \
../os/play.cpp \
../os/process.cpp \
../os/services.cpp \
../os/sound.cpp \
../os/system.cpp \
../os/video.cpp \

CPPFLAGS += -I.. -I../nugget
CXXFLAGS = -std=c++20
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

include ../nugget/psyqo/psyqo.mk

module.h: $(MODULE)
	xxd -i -n c_module $< | sed 's/^unsigned char/static const unsigned char/; s/^unsigned int/static const unsigned/' > $@

ifndef DISC
main.o main.dep: module.h
endif
