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

// Checks unpackRuns() against unpackRunsPlain() on the console, with random
// lines at even and odd addresses, and measures both. The debug output has
// the result. With PICTURE, a file of packed lines as they are in guest
// memory, it measures that one too: LINES lines, WIDTH pixels wide.

#include <stdint.h>

#include "common/hardware/counters.h"
#include "common/syscalls/syscalls.h"
#include "os/runlength.hh"

#ifdef PICTURE
#include "picture.h"
#else
#define LINES 280
#define WIDTH 384
#endif

typedef m68k::GuestBus Guest;
uint32_t Guest::low, Guest::size;
uint8_t Guest::written[Guest::c_blocks];

namespace {

alignas(16) uint8_t s_packed[256 * 1024], s_out[WIDTH * LINES + 16], s_plain[WIDTH * LINES + 16];
uint32_t s_seed = 1;
uint32_t rnd() {
    s_seed ^= s_seed << 13;
    s_seed ^= s_seed >> 17;
    return s_seed ^= s_seed << 5;
}

uint32_t s_at;
void put(uint32_t v) { s_packed[s_at++ ^ 1] = v; }
uint32_t guest(const void* p) { return reinterpret_cast<uint32_t>(p) & 0x1fffff; }

// Lines with runs of 2 to `longest`, and `single` out of 16 codes that are one pixel.
void make(uint32_t start, uint32_t lines, uint32_t width, uint32_t longest, uint32_t single, bool wrong) {
    s_at = start;
    for (; lines; lines--) {
        for (uint32_t x = 0; x < width - 1;) {
            const uint32_t left = width - x;
            if ((rnd() & 15) < single) {
                put(rnd() & 0x7f);
                x++;
                continue;
            }
            uint32_t count = 2 + rnd() % (longest - 1);
            if (count > left && !wrong) break;
            put(rnd() | 0x80);
            put(count);
            x += count;
        }
        if (wrong && (rnd() & 1)) put(rnd() & 0x7f);
        put(rnd() | 0x80);
        put(0);
    }
}

typedef uint32_t (*Unpack)(uint32_t, uint8_t*, uint32_t, uint32_t, uint32_t);
uint32_t plain(uint32_t from, uint8_t* to, uint32_t width, uint32_t lines, uint32_t limit) {
    return cdi::unpackRunsPlain(from, to, width, lines, limit);
}

void fill(uint8_t* to, uint32_t size, uint32_t v) {
    for (uint32_t i = 0; i < size; i += 4) *reinterpret_cast<uint32_t*>(to + i) = v;
}

// CPU cycles for one, by the scanlines that 32 take; counter 2 for the
// first, which has the code not in the cache yet, and wraps at 524288.
void measure(const char* name, Unpack f, uint32_t from, uint32_t limit) {
    COUNTERS[2].mode = 0x200;
    const uint16_t begin = COUNTERS[2].value;
    f(from, s_out, WIDTH, LINES, limit);
    const uint16_t first = COUNTERS[2].value - begin;
    COUNTERS[1].mode = 0x100;
    uint16_t before = COUNTERS[1].value;
    while (COUNTERS[1].value == before) {}
    before = COUNTERS[1].value;
    for (int i = 0; i < 32; i++) f(from, s_out, WIDTH, LINES, limit);
    const uint32_t lines = uint16_t(COUNTERS[1].value - before);
    // An NTSC console has 15734 lines in a second, of 33868800 cycles.
    const uint32_t cycles = lines * 21526 / 320;
    ramsyscall_printf("%s: %u lines for 32, %u cycles, %u a second; the first took %u\n", name, lines, cycles,
                      33868800 / cycles, uint32_t(first) * 8);
}

bool same(const char* what, uint32_t size) {
    for (uint32_t i = 0; i < size; i++) {
        if (s_out[i] == s_plain[i]) continue;
        ramsyscall_printf("%s: pixel %u is %x, should be %x\n", what, i, s_out[i], s_plain[i]);
        return false;
    }
    return true;
}

}  // namespace

int main() {
    enterCriticalSection();
    Guest::low = guest(s_packed);
    Guest::size = sizeof(s_packed);
    unsigned bad = 0;
    constexpr unsigned c_rounds = 600;
    for (unsigned i = 0; i < c_rounds; i++) {
        const uint32_t start = rnd() % 8, width = 4 * (1 + rnd() % (WIDTH / 4)), lines = 1 + rnd() % 24;
        const uint32_t longest = i % 3 == 0 ? 8 : i % 3 == 1 ? 60 : 255;
        make(start, lines, width, longest, rnd() % 17, rnd() % 4 == 0);
        const uint32_t from = Guest::low + start, limit = Guest::low + Guest::size, mark = rnd();
        const uint32_t size = width * lines + 16;  // a bit more, that has to stay as it is
        fill(s_out, size, mark);
        fill(s_plain, size, mark);
        const uint32_t a = cdi::unpackRuns(from, s_out, width, lines, limit), b = plain(from, s_plain, width, lines, limit);
        if (a != b || a != Guest::low + s_at) {
            ramsyscall_printf("round %u: ends at %x and %x, should be %x\n", i, a, b, Guest::low + s_at);
            bad++;
        } else if (!same("random", size)) {
            bad++;
        }
    }
    ramsyscall_printf("%u rounds of random lines, %u bad\n", c_rounds, bad);
    // Codes without an end.
    for (uint32_t i = 0; i < sizeof(s_packed); i++) s_packed[i] = 0x82;
    const uint32_t end = Guest::low + 0x8000;
    ramsyscall_printf("without an end: %u and %u, should be 0\n", cdi::unpackRuns(Guest::low, s_out, WIDTH, 1, end),
                      cdi::unpackRuns(Guest::low + 1, s_out, WIDTH, 1, end));

    const uint32_t limit = Guest::low + Guest::size;
    make(0, LINES, WIDTH, 60, 1, false);
    ramsyscall_printf("random, runs of 2 to 60, %u bytes\n", s_at);
    measure("  assembly", cdi::unpackRuns, Guest::low, limit);
    measure("  C++", plain, Guest::low, limit);
    make(0, LINES, WIDTH, 8, 8, false);
    ramsyscall_printf("random, runs of 2 to 8 and single pixels, %u bytes\n", s_at);
    measure("  assembly", cdi::unpackRuns, Guest::low, limit);
    // How the time goes up with the number of runs, with the same pixels to write.
    for (uint32_t runs = 1; runs <= 16; runs *= 2) {
        s_at = 0;
        for (uint32_t y = 0; y < LINES; y++) {
            for (uint32_t i = 1; i < runs; i++) put(0x80 | i), put(WIDTH / 16);
            put(0x81), put(0);
        }
        ramsyscall_printf("%u runs in every line\n", runs);
        measure("  assembly", cdi::unpackRuns, Guest::low, limit);
    }
#ifdef PICTURE
    const uint32_t from = guest(c_picture);
    fill(s_out, sizeof(s_out), 0);
    fill(s_plain, sizeof(s_plain), 0);
    const uint32_t a = cdi::unpackRuns(from, s_out, WIDTH, LINES, 0x200000), b = plain(from, s_plain, WIDTH, LINES, 0x200000);
    uint32_t hash = 0x811c9dc5;
    for (uint32_t i = 0; i < WIDTH * LINES; i++) hash = (hash ^ s_out[i]) * 0x01000193;
    ramsyscall_printf("the picture: %u bytes packed, %s, hash %x\n", a - from, a == b && same("picture", sizeof(s_out)) ? "right" : "WRONG", hash);
    for (int i = 0; i < 4; i++) measure("  assembly", cdi::unpackRuns, from, 0x200000);
    measure("  C++", plain, from, 0x200000);
#endif
    ramsyscall_printf("done\n");
    while (true) {}
}
