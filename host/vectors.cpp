/*

MIT License

Copyright (c) 2026 PCSX-Redux authors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

*/

// Runs the user-mode half of https://github.com/SingleStepTests/m68000 through
// the interpreter: vectors <file.json.bin>...

#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

#include "m68k/bus.hh"
#include "m68k/m68k.hh"

using namespace m68k;

namespace {

struct Reader {
    const uint8_t* p;
    uint32_t u32() {
        uint32_t v;
        memcpy(&v, p, 4);
        p += 4;
        return v;
    }
    uint32_t u16() {
        uint16_t v;
        memcpy(&v, p, 2);
        p += 2;
        return v;
    }
};

struct Snapshot {
    uint32_t r[16], ssp, sr, pc;
    std::vector<std::pair<uint32_t, uint16_t>> ram;
};

Snapshot snapshot(Reader& in) {
    Snapshot s;
    in.u32();
    in.u32();
    for (auto& r : s.r) r = in.u32();
    s.ssp = in.u32();
    s.sr = in.u32();
    s.pc = in.u32();
    in.u32();
    in.u32();
    const uint32_t n = in.u32();
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t a = in.u32();
        s.ram.push_back({a, in.u16()});
    }
    return s;
}

}  // namespace

int main(int argc, char** argv) {
    unsigned totalRun = 0, totalBad = 0, totalStop = 0;
    for (int i = 1; i < argc; i++) {
        FILE* f = fopen(argv[i], "rb");
        if (!f) return perror(argv[i]), 1;
        std::vector<uint8_t> data;
        uint8_t block[65536];
        for (size_t n; (n = fread(block, 1, sizeof(block), f)) > 0;) data.insert(data.end(), block, block + n);
        fclose(f);
        Reader in{data.data()};
        if (in.u32() != 0x1a3f5d71) return fprintf(stderr, "%s: not a test file\n", argv[i]), 1;
        const uint32_t count = in.u32();
        unsigned run = 0, bad = 0, flagsOnly = 0, stops = 0;
        std::string first;
        for (uint32_t t = 0; t < count; t++) {
            in.u32(), in.u32();
            in.u32(), in.u32();
            const uint32_t length = in.u32();
            std::string name((const char*)in.p, length);
            in.p += length;
            const Snapshot before = snapshot(in), after = snapshot(in);
            const uint8_t* block = in.p;
            const uint32_t bytes = in.u32();
            in.p = block + bytes;
            if (before.sr & 0x2000) continue;
            run++;
            for (auto [a, v] : before.ram) FlatBus::put16(a, v);
            State s = {};
            memcpy(s.d, before.r, 32);
            memcpy(s.a, before.r + 8, 32);
            s.pc = before.pc - 4;
            s.system = before.sr >> 8;
            s.ccr(before.sr);
            const Stop stop = m68k::run<FlatBus>(s, 1);
            char why[256] = "";
            const bool exception = after.sr & 0x2000;
            if ((stop != Stop::Budget) != exception) {
                snprintf(why, sizeof(why), "exception expected %d, got: %s", exception, describe(stop));
            } else if (exception) {
                stops++;
            } else {
                for (int r = 0; r < 16 && !*why; r++) {
                    const uint32_t got = r < 8 ? s.d[r] : s.a[r - 8];
                    if (got != after.r[r]) {
                        snprintf(why, sizeof(why), "%c%d %08x, expected %08x", r < 8 ? 'd' : 'a', r & 7, got,
                                 after.r[r]);
                    }
                }
                if (!*why && s.pc != after.pc - 4) {
                    snprintf(why, sizeof(why), "pc %08x, expected %08x", s.pc, after.pc - 4);
                }
                for (auto [a, v] : after.ram) {
                    if (!*why && FlatBus::get16(a) != v) {
                        snprintf(why, sizeof(why), "[%06x] %04x, expected %04x", a, FlatBus::get16(a), v);
                    }
                }
                if (!*why && s.ccr() != (after.sr & 0x1f)) {
                    snprintf(why, sizeof(why), "ccr %02x, expected %02x (was %02x)", s.ccr(), after.sr & 0x1f,
                             before.sr & 0x1f);
                    flagsOnly++;
                }
            }
            if (*why) {
                if (!bad++) first = name + ": " + why;
            }
            for (auto [a, v] : before.ram) FlatBus::put16(a, 0);
            for (auto [a, v] : after.ram) FlatBus::put16(a, 0);
        }
        const char* base = strrchr(argv[i], '/');
        if (bad) {
            printf("%-24s %5u run, %5u exceptions, %5u BAD (%u flags only)  %s\n", base ? base + 1 : argv[i], run,
                   stops, bad, flagsOnly, first.c_str());
        }
        totalRun += run;
        totalBad += bad;
        totalStop += stops;
    }
    printf("%d files, %u tests run, %u of them ending in an exception, %u bad\n", argc - 1, totalRun, totalStop,
           totalBad);
    return totalBad != 0;
}
