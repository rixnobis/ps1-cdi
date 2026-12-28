# The loader on a PC, and its checks. VECTORS is a checkout of
# https://github.com/SingleStepTests/m68000 (MIT).
OUT = out
CXXFLAGS = -std=c++20 -Wall -O2 -fno-exceptions -fno-rtti -DM68K_HOST -I.. -I../nugget
CORE = ../m68k/m68k.cpp
JIT = ../m68k/jit.cpp
OS = $(wildcard ../os/*.cpp)
HEADERS = $(wildcard *.hh ../m68k/*.hh ../os/*.hh)
# Translated code has 32-bit addresses in it. Works without a 32-bit libstdc++.
CC32 = gcc -m32 -no-pie -nostdinc++ -fno-threadsafe-statics -x c++
.DEFAULT_GOAL = all

# With little room for translations, so that they have to give way all the time.
$(OUT)/runtight: run.cpp $(CORE) $(JIT) $(OS) $(HEADERS)
	@mkdir -p $(OUT)
	$(CC32) $(CXXFLAGS) -DM68K_JIT -DARENA=14336 -o $@ run.cpp $(CORE) $(JIT) $(OS)

all: $(OUT)/vectors $(OUT)/run $(OUT)/jit $(OUT)/runjit $(OUT)/real $(OUT)/runtight $(OUT)/tables

$(OUT)/vectors: vectors.cpp $(CORE) $(HEADERS)
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -o $@ vectors.cpp $(CORE)
$(OUT)/run: run.cpp $(CORE) $(OS) $(HEADERS)
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -o $@ run.cpp $(CORE) $(OS)
$(OUT)/jit: jit.cpp $(CORE) $(JIT) $(HEADERS)
	@mkdir -p $(OUT)
	$(CC32) $(CXXFLAGS) -o $@ jit.cpp $(CORE) $(JIT)
$(OUT)/runjit: run.cpp $(CORE) $(JIT) $(OS) $(HEADERS)
	@mkdir -p $(OUT)
	$(CC32) $(CXXFLAGS) -DM68K_JIT -o $@ run.cpp $(CORE) $(JIT) $(OS)

$(OUT)/real: real.cpp ../os/real.cpp ../os/real.hh
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -o $@ real.cpp ../os/real.cpp

$(OUT)/tables: tables.cpp ../os/display.cpp $(HEADERS)
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -o $@ tables.cpp ../os/display.cpp

check: all
	$(OUT)/tables
	$(OUT)/real
	$(OUT)/vectors $(VECTORS)/v1/*.json.bin
	$(OUT)/jit vectors $(VECTORS)/v1/*.json.bin
	$(OUT)/jit fuzz 1 20000
	$(OUT)/runtight ../tests/phases.mod
	$(OUT)/runtight -p 300 $(OUT)/tight.ppm ../tests/walkcode.mod
	$(OUT)/run -p 300 $(OUT)/right.ppm ../tests/walkcode.mod
	cmp $(OUT)/tight.ppm $(OUT)/right.ppm

.PHONY: all check
