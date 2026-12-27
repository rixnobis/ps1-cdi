# make MODULE=<file> builds cdi.ps-exe with that CD-i program module in it.
# After a change of MODULE, remove module.h.
MODULE ?= ../tests/hello.mod
BUILD ?= ReleaseFast
TARGET = cdi
TYPE = ps-exe

SRCS = \
main.cpp \
video.cpp \
../m68k/m68k.cpp \
../os/calls.cpp \
../os/display.cpp \
../os/files.cpp \
../os/memory.cpp \
../os/system.cpp \
../os/video.cpp \

CPPFLAGS += -I.. -I../nugget
CXXFLAGS = -std=c++20
CPPFLAGS += $(EXTRA)

include ../nugget/psyqo/psyqo.mk

module.h: $(MODULE)
	xxd -i -n c_module $< | sed 's/^unsigned char/static const unsigned char/; s/^unsigned int/static const unsigned/' > $@

main.o main.dep: module.h
