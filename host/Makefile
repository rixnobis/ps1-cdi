# The loader on a PC, and its checks. VECTORS is a checkout of
# https://github.com/SingleStepTests/m68000 (MIT).
OUT = out
CXXFLAGS = -std=c++20 -Wall -O2 -fno-exceptions -fno-rtti -DM68K_HOST -I..
CORE = ../m68k/m68k.cpp
OS = $(wildcard ../os/*.cpp)
HEADERS = $(wildcard ../m68k/*.hh ../os/*.hh)

all: $(OUT)/vectors $(OUT)/run

$(OUT)/vectors: vectors.cpp $(CORE) $(HEADERS)
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -o $@ vectors.cpp $(CORE)
$(OUT)/run: run.cpp $(CORE) $(OS) $(HEADERS)
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -o $@ run.cpp $(CORE) $(OS)

check: all
	$(OUT)/vectors $(VECTORS)/v1/*.json.bin

.PHONY: all check
