TARGET = runlength
TYPE = ps-exe
BUILD ?= ReleaseFast

SRCS = \
main.cpp \
../../ps1/runlength.s \
../../nugget/common/crt0/crt0cxx.s \
../../nugget/common/crt0/cxxglue.c \
../../nugget/common/crt0/memory-c.c \
../../nugget/common/crt0/memory-s.s \
../../nugget/common/syscalls/printf.s \

CPPFLAGS += -I../.. -I../../nugget
CXXFLAGS = -std=c++20
CPPFLAGS += $(EXTRA)

include ../../nugget/common.mk
