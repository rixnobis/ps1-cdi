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

// Checks the translator against the instruction tests and the interpreter:
//   jit vectors <file.json.bin>...
//   jit fuzz <first seed> <count>
// Built with -m32, see mips.hh, and without a C++ library.

#include "m68k/jit.hh"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "m68k/bus.hh"
#include "mips.hh"

using namespace m68k;

static Mips s_mips;
void m68k::jit::hostEnter(uint32_t entry, uint32_t block) { s_mips.run(entry, block, 0); }

namespace {

// ---- the instruction tests

const uint8_t* s_in;
uint32_t u32() {
    uint32_t v;
    memcpy(&v, s_in, 4);
    s_in += 4;
    return v;
}
uint32_t u16() {
    uint16_t v;
    memcpy(&v, s_in, 2);
    s_in += 2;
    return v;
}
struct Snapshot {
    uint32_t r[16], sr, pc, count;
    struct {
        uint32_t a;
        uint16_t v;
    } ram[256];
    void read() {
        u32(), u32();
        for (auto& x : r) x = u32();
        u32();
        sr = u32();
        pc = u32();
        u32(), u32();
        count = u32();
        if (count > 256) abort();
        for (uint32_t i = 0; i < count; i++) {
            ram[i].a = u32();
            ram[i].v = u16();
        }
    }
};

int vectors(int argc, char** argv) {
    static uint8_t data[64 << 20];
    static Snapshot was, is;
    static State s;
    unsigned run = 0, bad = 0, interpreted = 0;
    jit::g_flat = jit::g_allFlags = true;
    jit::g_threshold = 0;
    jit::g_maxInstructions = 1;
    for (int i = 0; i < argc; i++) {
        FILE* f = fopen(argv[i], "rb");
        if (!f) return perror(argv[i]), 1;
        const size_t size = fread(data, 1, sizeof(data), f);
        fclose(f);
        s_in = data;
        if (size == sizeof(data) || u32() != 0x1a3f5d71) return fprintf(stderr, "%s: not a test file\n", argv[i]), 1;
        unsigned fileRun = 0, fileBad = 0, fileSteps = 0;
        for (uint32_t t = u32(); t; t--) {
            u32(), u32(), u32(), u32();
            const uint32_t length = u32();
            const char* const name = (const char*)s_in;
            s_in += length;
            was.read();
            is.read();
            const uint8_t* const block = s_in;
            s_in = block + u32();
            if (was.sr & 0x2000) continue;
            fileRun++;
            for (uint32_t k = 0; k < was.count; k++) FlatBus::put16(was.ram[k].a, was.ram[k].v);
            memset(&s, 0, sizeof(s));
            memcpy(s.d, was.r, 32);
            memcpy(s.a, was.r + 8, 32);
            s.pc = was.pc - 4;
            s.system = was.sr >> 8;
            s.ccr(was.sr);
            jit::reset(s);
            const uint32_t steps = jit::g_stats.steps;
            const Stop stop = jit::run(s, 1);
            fileSteps += jit::g_stats.steps - steps;
            const bool exception = is.sr & 0x2000;
            char why[128] = "";
            // An odd address to jump to is only found when going there.
            if (stop == Stop::Budget && exception && (s.pc & 1)) {
                FlatBus::put32(s.a[7], 0);
            } else if ((stop != Stop::Budget) != exception) {
                snprintf(why, sizeof(why), "exception expected %d, got: %s", exception, describe(stop));
            } else if (!exception) {
                for (int r = 0; r < 16 && !*why; r++) {
                    const uint32_t got = r < 8 ? s.d[r] : s.a[r - 8];
                    if (got != is.r[r]) {
                        snprintf(why, sizeof(why), "%c%d %08x, expected %08x", r < 8 ? 'd' : 'a', r & 7, got, is.r[r]);
                    }
                }
                if (!*why && s.pc != is.pc - 4) snprintf(why, sizeof(why), "pc %08x, expected %08x", s.pc, is.pc - 4);
                for (uint32_t k = 0; k < is.count && !*why; k++) {
                    const uint32_t v = FlatBus::get16(is.ram[k].a);
                    if (v != is.ram[k].v) snprintf(why, sizeof(why), "[%06x] %04x, expected %04x", is.ram[k].a, v, is.ram[k].v);
                }
                if (!*why && s.ccr() != (is.sr & 0x1f)) {
                    snprintf(why, sizeof(why), "ccr %02x, expected %02x (was %02x)", s.ccr(), is.sr & 0x1f, was.sr & 0x1f);
                }
            }
            if (*why && fileBad++ < 3) printf("%.*s: %s\n", (int)length, name, why);
            for (uint32_t k = 0; k < was.count; k++) FlatBus::put16(was.ram[k].a, 0);
            for (uint32_t k = 0; k < is.count; k++) FlatBus::put16(is.ram[k].a, 0);
        }
        const char* base = strrchr(argv[i], '/');
        if (fileBad || fileSteps) {
            printf("%-24s %5u run, %5u interpreted, %5u bad\n", base ? base + 1 : argv[i], fileRun, fileSteps, fileBad);
        }
        run += fileRun;
        bad += fileBad;
        interpreted += fileSteps;
    }
    printf("%d files, %u tests run, %u of them through the interpreter, %u bad\n", argc, run, interpreted, bad);
    return bad != 0;
}

// ---- random programs

constexpr uint32_t c_low = 0x4000, c_size = 0x8000, c_code = c_low + 0x100;
uint8_t s_memory[2][0x10000];
uint32_t s_seed;
uint32_t rnd() {
    s_seed ^= s_seed << 13;
    s_seed ^= s_seed >> 17;
    return s_seed ^= s_seed << 5;
}

// Which numbers registers have; a program with few of them uses its results more.
uint32_t s_registers;

// One instruction, and what it needs behind it.
unsigned instruction(uint16_t* w) {
    auto size = [] { return rnd() % 3; };
    // A mode for an operand; `write` leaves out what can't be written to.
    auto mode = [](bool write, bool noReg = false) -> uint32_t {
        while (true) {
            const uint32_t k = rnd() % 16, r = rnd() & s_registers;
            if (k < 6) {
                if (!noReg) return r;
            } else if (k < 8) {
                return 0x10 | r;
            } else if (k < 10) {
                return 0x18 | r;
            } else if (k < 11) {
                return 0x20 | r;
            } else if (k < 13) {
                return 0x28 | r;
            } else if (k < 14) {
                return 0x30 | r;
            } else if (k < 15) {
                if (!write) return 0x3c;
            } else {
                const uint32_t p = rnd() % (write ? 2 : 4);
                return 0x38 | p;
            }
        }
    };
    unsigned n = 1;
    auto extend = [&](uint32_t m, uint32_t s) {
        const uint32_t near = (rnd() % 64) - 32;
        if ((m >> 3) == 5) w[n++] = rnd() % 64 ? near & ~1 : near;
        if ((m >> 3) == 6) w[n++] = (rnd() & 0xf800) | ((rnd() % 32) * 2);
        if (m == 0x38) w[n++] = c_low + 0x1000 + (rnd() % 0x800) * 2;
        if (m == 0x39) w[n++] = 0, w[n++] = c_low + 0x1000 + (rnd() % 0x800) * 2;
        if (m == 0x3a) w[n++] = rnd() % 64 * 2;
        if (m == 0x3b) w[n++] = (rnd() & 0x7800) | (rnd() % 32) * 2;
        if (m == 0x3c) {
            const uint32_t v = rnd() % 3 ? rnd() % 20 - 10 : rnd() << (rnd() % 24);
            if (s == 2) w[n++] = v >> 16;
            w[n++] = v;
        }
    };
    const uint32_t s = size(), x = (rnd() & s_registers) << 9, y = rnd() & s_registers;
    uint32_t m;
    switch (rnd() % 30) {
        case 0:
        case 1:
        case 2:
        case 3:
        case 4: {  // MOVE
            const uint32_t z = s == 0 ? 0x1000 : s == 1 ? 0x3000 : 0x2000;
            m = mode(false);
            const uint32_t to = rnd() % 6 == 0 && s ? 8 | (rnd() % 6) : mode(true);
            w[0] = z | m | ((to & 7) << 9) | ((to & 0x38) << 3);
            extend(m, s);
            extend(to, s);
            return n;
        }
        case 5:
            w[0] = 0x7000 | x | (rnd() & 0xff);
            return n;
        case 6:
        case 7: {  // immediate
            static const uint16_t what[6] = {0x000, 0x200, 0x400, 0x600, 0xa00, 0xc00};
            m = mode(true);
            w[0] = what[rnd() % 6] | s << 6 | m;
            extend(0x3c, s);
            extend(m, s);
            return n;
        }
        case 8:
        case 9:  // ADDQ, SUBQ
            m = rnd() % 4 == 0 && s ? 8 | y : mode(true);
            w[0] = 0x5000 | x | (rnd() & 0x100) | s << 6 | m;
            extend(m, s);
            return n;
        case 10:
        case 11:
        case 12:
        case 13: {  // two operands
            static const uint16_t what[5] = {0x8000, 0x9000, 0xb000, 0xc000, 0xd000};
            const bool toMemory = rnd() & 1;
            m = mode(toMemory, toMemory);
            w[0] = what[rnd() % 5] | x | s << 6 | m;
            if (toMemory) w[0] |= 0x100;
            extend(m, s);
            return n;
        }
        case 14: {  // ADDA, SUBA, CMPA
            static const uint16_t what[3] = {0x90c0, 0xb0c0, 0xd0c0};
            m = rnd() & 1 ? 0x3c : mode(false);
            w[0] = what[rnd() % 3] | (rnd() % 6) << 9 | (rnd() & 0x100) | m;
            extend(m, w[0] & 0x100 ? 2 : 1);
            return n;
        }
        case 15:
        case 16: {  // one operand
            static const uint16_t what[4] = {0x4200, 0x4400, 0x4600, 0x4a00};
            m = mode(true);
            w[0] = what[rnd() % 4] | s << 6 | m;
            extend(m, s);
            return n;
        }
        case 17:
        case 18:
        case 19:  // shifts
            w[0] = 0xe000 | x | (rnd() & 0x138) | s << 6 | y;
            return n;
        case 20: {  // bits
            const bool dynamic = rnd() & 1;
            m = mode(true);
            w[0] = (dynamic ? 0x100 | x : 0x800) | (rnd() & 0xc0) | m;
            if (!dynamic) w[n++] = rnd() & 31;
            extend(m, 0);
            return n;
        }
        case 21: {  // SWAP, EXT, EXG
            static const uint16_t what[3] = {0x4840, 0x4880, 0x48c0};
            static const uint16_t ex[3] = {0xc140, 0xc148, 0xc188};
            w[0] = rnd() & 1 ? what[rnd() % 3] | y : ex[rnd() % 3] | x | y;
            return n;
        }
        case 22:  // MUL, DIV
            m = mode(false);
            w[0] = (rnd() % 4 ? 0xc0c0 : 0x80c0) | x | (rnd() & 0x100) | m;
            extend(m, 1);
            return n;
        case 23:  // Scc
            w[0] = 0x50c0 | (rnd() & 0xf00) | y;
            return n;
        case 24:  // LEA, PEA
            m = rnd() & 1 ? 0x28 | y : 0x30 | y;
            w[0] = (rnd() & 1 ? 0x41c0 | (rnd() % 6) << 9 : 0x4840) | m;
            extend(m, 2);
            return n;
        case 25: {  // MOVEM
            static const uint16_t what[3] = {0x4880, 0x4c80, 0x4c80};
            const uint32_t k = rnd() % 3;
            m = k == 0 ? 0x20 | y : k == 1 ? 0x18 | y : 0x28 | y;
            w[0] = what[k] | (rnd() & 0x40) | m;
            w[n++] = rnd() & rnd();
            extend(m, 2);
            return n;
        }
        case 26:  // CMPM, ADDX, SUBX, ABCD, SBCD
            w[0] = (rnd() & 1 ? 0xb108 : rnd() & 1 ? 0x9100 : 0xd100) | x | s << 6 | y;
            return n;
        case 27:  // LINK, UNLK
            if (rnd() & 1) {
                w[0] = 0x4e50 | y;
                w[n++] = -(rnd() % 16) * 2;
            } else {
                w[0] = 0x4e58 | y;
            }
            return n;
        case 28:  // CCR
            w[0] = rnd() & 1 ? 0x44fc : 0x003c;
            w[n++] = rnd() & 31;
            return n;
        default:
            w[0] = 0x4e71;
            return n;
    }
}

uint32_t reg(const State& s, int i) { return i < 8 ? s.d[i] : s.a[i - 8]; }

uint64_t s_done;
unsigned s_replaced;

bool fuzz(uint32_t seed, unsigned* self) {
    s_seed = seed * 2654435761u + 1;
    for (int i = 0; i < 8; i++) rnd();
    const auto put = [](uint32_t a, uint32_t v) { *(uint16_t*)(s_memory[0] + a) = v; };
    for (uint32_t a = 0; a < sizeof(s_memory[0]); a += 2) put(a, rnd() % 4 ? rnd() : c_low + 0x1000 + (rnd() & 0xffe));
    // The program: instructions, and jumps to where some of them start.
    static uint32_t starts[256];
    const unsigned count = 10 + rnd() % 150;
    s_registers = rnd() & 1 ? 7 : 1;
    struct {
        uint32_t at, base;
        bool isLong;
    } fix[256];
    unsigned fixes = 0;
    uint32_t pc = c_code;
    for (unsigned i = 0; i < count; i++) {
        starts[i] = pc;
        if (rnd() % 6 == 0) {
            const uint32_t k = rnd() % 8;
            uint32_t op = k < 5 ? 0x6000 | (rnd() & 0xf00) : k < 7 ? 0x51c8 | (rnd() & s_registers) : 0x50c8 | (rnd() & 0xf07);
            put(pc, op);
            fix[fixes++] = {pc + 2, pc + 2, true};
            put(pc + 2, 0);
            pc += 4;
        } else if (rnd() % 60 == 0) {
            put(pc, 0x4e75);
            pc += 2;
        } else {
            uint16_t w[8];
            const unsigned n = instruction(w);
            for (unsigned k = 0; k < n; k++, pc += 2) put(pc, w[k]);
        }
    }
    put(pc, 0x4e41);
    const uint32_t end = pc + 2;
    starts[count] = pc;
    for (unsigned i = 0; i < fixes; i++) put(fix[i].at, starts[rnd() % (count + 1)] - fix[i].base);
    if (rnd() & 1) {
        // Return addresses that lead back into the program.
        for (uint32_t a = c_low + 0x5000; a < c_low + 0x6000; a += 4) put(a, 0), put(a + 2, starts[rnd() % (count + 1)]);
    }

    static State s[2];
    memset(s, 0, sizeof(s));
    for (int i = 0; i < 8; i++) {
        s[0].d[i] = rnd() % 3 ? rnd() % 100 : rnd();
        s[0].a[i] = c_low + 0x1000 + (rnd() % 0x1800) * 2;
    }
    if (rnd() % 16 == 0) s[0].a[rnd() % 7]++;
    s[0].a[7] = c_low + 0x5000 + (rnd() % 0x400) * 2;
    s[0].pc = c_code;
    s[0].ccr(rnd());
    s[1] = s[0];
    memcpy(s_memory[1], s_memory[0], sizeof(s_memory[0]));

    static uint8_t original[sizeof(s_memory[0])];
    memcpy(original, s_memory[0] + c_code, end - c_code);

    GuestBus::low = c_low - GuestBus::c_guard;
    GuestBus::size = c_size + 2 * GuestBus::c_guard;
    GuestBus::base = s_memory[1];
    jit::g_threshold = rnd() % 3;
    jit::g_maxInstructions = rnd() % 3 ? 64 : 1 + rnd() % 8;
    // Every other program has its code in memory that is not constant, and somebody replaces
    // parts of it from time to time.
    static bool s_loose;
    s_loose = seed & 1;
    jit::g_constant = [](uint32_t) { return !s_loose; };
    jit::reset(s[1]);
    for (int turn = 0; turn < 40; turn++) {
        const int32_t budget = 1 + rnd() % 120;
        GuestBus::base = s_memory[1];
        if (s_loose && rnd() % 3 == 0) {
            s[1].ccr(s[0].ccr());  // the new code may read flags that nobody would have before
            uint32_t to = starts[rnd() % count], from = starts[rnd() % count];
            for (int n = 1 + rnd() % 6; n && to < end - 2 && from < end - 2; n--, to += 2, from += 2) {
                const uint16_t v = *(uint16_t*)(s_memory[0] + from);
                put(to, v);
                GuestBus::put16(to, v);
                *(uint16_t*)(original + to - c_code) = v;
                s_replaced++;
            }
            if (rnd() & 1) {
                jit::sweep();
                memset(GuestBus::written, 0, sizeof(GuestBus::written));
            }
        }
        static uint8_t before[sizeof(s_memory[0])];
        memcpy(before, s_memory[1], sizeof(before));
        const Stop b = jit::run(s[1], budget);
        const int32_t done = executed(s[1], budget);
        s_done += done;
        GuestBus::base = s_memory[0];
        uint32_t unmarked = 0;
        for (uint32_t i = GuestBus::low; i < GuestBus::low + GuestBus::size; i++) {
            if (before[i] != s_memory[1][i] && !GuestBus::changed(i & ~1, (i & ~1) + 1)) unmarked = i;
        }
        if (!s_loose || rnd() & 1) {
            jit::sweep();
            memset(GuestBus::written, 0, sizeof(GuestBus::written));
        }
        Stop a = Stop::Budget;
        GuestBus::guardUsed = false;
        if (done) a = run<GuestBus>(s[0], done);
        if (memcmp(s_memory[0] + c_code, original, end - c_code)) {
            // A program that writes over itself says nothing.
            ++*self;
            return true;
        }
        if (GuestBus::guardUsed) {
            ++*self;
            return true;
        }
        const char* what = nullptr;
        uint32_t got = 0, expected = 0;
        const auto differ = [&](const char* name, uint32_t g, uint32_t e) {
            if (what || g == e) return;
            what = name;
            got = g;
            expected = e;
        };
        // The interpreter finds a bad jump at the jump, the translator after it.
        const bool jump = (b == Stop::BadJump || b == Stop::OddAddress) && s[1].pc == s[1].address;
        differ("a store without its mark, at", unmarked, 0);
        if (!jump) differ("stop", (uint32_t)b, (uint32_t)a);
        if (jump) return true;
        if (b == Stop::Budget && a != b && s[0].pc == s[0].address && s[1].pc == s[0].pc) return true;
        static const char* const names[16] = {"d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7",
                                              "a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7"};
        if (b == Stop::Budget || b == Stop::Trap) {
            for (int i = 0; i < 16; i++) differ(names[i], reg(s[1], i), reg(s[0], i));
            differ("pc", s[1].pc, s[0].pc);
            uint32_t live = b == Stop::Budget && GuestBus::ok(s[0].pc) ? jit::liveFlags(s[0].pc) : 31;
            if (b == Stop::Budget && live) {
                // Before an instruction that ends in an error they don't matter.
                static uint8_t memory[sizeof(s_memory[0])];
                memcpy(memory, s_memory[0], sizeof(memory));
                State next = s[0];
                if (run<GuestBus>(next, 1) != Stop::Budget) live = 0;
                memcpy(s_memory[0], memory, sizeof(memory));
            }
            if (!(live & 1)) s[1].c = s[0].c;  // may be anything then, not just 0 or 1
            differ("flags", s[1].ccr() & live, s[0].ccr() & live);
        } else {
            differ("address", s[1].address, s[0].address);
            differ("at", s[1].at, s[0].at);
        }
        for (uint32_t i = 0; i < sizeof(s_memory[0]) && !what; i++) {
            if (s_memory[0][i] != s_memory[1][i]) {
                static char name[16];
                snprintf(name, sizeof(name), "[%x]", i ^ 1);
                differ(name, s_memory[1][i], s_memory[0][i]);
            }
        }
        if (what && (s[0].at < c_code || s[0].at >= end)) {
            // It ran into its data, and that can change.
            ++*self;
            return true;
        }
        if (what) {
            printf("seed %u, turn %d, %d of %d instructions, pc %x: %s is %x, should be %x\n", seed, turn, done, budget,
                   s[0].at, what, got, expected);
            if (FILE* f = fopen("fuzz.bin", "wb")) {  // big-endian, for a disassembler, at 0x4100
                for (uint32_t a = c_code; a < end; a++) fputc(s_memory[0][a ^ 1], f);
                fclose(f);
            }
            return false;
        }
        if (b != Stop::Budget) return true;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc > 2 && !strcmp(argv[1], "vectors")) return vectors(argc - 2, argv + 2);
    if (argc == 4 && !strcmp(argv[1], "fuzz")) {
        const uint32_t first = atoi(argv[2]), count = atoi(argv[3]);
        unsigned bad = 0, self = 0;
        for (uint32_t i = 0; i < count; i++) bad += !fuzz(first + i, &self);
        printf("%u words of code replaced, %u blocks compared with theirs, %u dropped\n", s_replaced, jit::g_stats.checked, jit::g_stats.dropped);
        printf("%u programs, %u of them wrote over themselves, %u bad; %llu instructions, %u of them interpreted, %u blocks\n", count, self,
               bad, (unsigned long long)s_done, jit::g_stats.steps,
               jit::g_stats.blocks);
        return bad != 0;
    }
    fprintf(stderr, "usage: jit vectors <file>... | jit fuzz <first seed> <count>\n");
    return 2;
}
