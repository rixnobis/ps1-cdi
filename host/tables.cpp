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

// The way through the tables of the display control program that leaves out what is known from
// the last field, against one that does every command of every row, over random tables.

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "m68k/bus.hh"
#include "os/display.hh"

using m68k::GuestBus;
using cdi::Display;

uint8_t* GuestBus::base;
uint32_t GuestBus::low, GuestBus::size, GuestBus::vector;
uint8_t GuestBus::written[GuestBus::c_blocks];
bool GuestBus::guardUsed;

static uint32_t s_seed;
static uint32_t rnd(uint32_t n) {
    s_seed ^= s_seed << 13;
    s_seed ^= s_seed >> 17;
    s_seed ^= s_seed << 5;
    return (s_seed >> 3) % n;
}

static constexpr int c_lines = 240, c_width = 384, c_rows = 320, c_fct = 40;
static constexpr uint32_t c_low = 0x20000, c_size = 0x40000;
static constexpr uint32_t c_field[2] = {0x28000, 0x29000}, c_table[2] = {0x30000, 0x38040};

// All that a line looks like.
struct Line {
    uint32_t start[2], clut[256], matte[8], key[2], mask[2], yuv[2];
    uint8_t coding[2], transparency[2], factor[2], hold[2], repeat[2], runs[2], depth[2];
    uint8_t backdrop, frontB, mix, twoMattes, upperBanks;
};

struct Fast final : Display::Sink {
    Line seen[c_lines];
    int count;
    bool kept;
    void lines(const Display& d, int first, int last) override {
        for (int y = first; y <= last; y++) {
            Line& l = seen[y];
            memset(&l, 0, sizeof(l));
            for (int i = 0; i < 2; i++) {
                const auto& p = d.plane[i];
                l.start[i] = d.start[i][y];
                l.key[i] = p.key, l.mask[i] = p.mask, l.yuv[i] = p.yuv;
                l.coding[i] = p.coding, l.transparency[i] = p.transparency, l.factor[i] = p.factor;
                l.hold[i] = p.hold, l.repeat[i] = p.repeat, l.runs[i] = p.runs, l.depth[i] = p.depth;
            }
            memcpy(l.clut, d.clut, sizeof(l.clut));
            memcpy(l.matte, d.matte[d.matteSet[y]], sizeof(l.matte));
            l.backdrop = d.backdrop, l.frontB = d.frontB, l.mix = d.mix;
            l.twoMattes = d.twoMattes, l.upperBanks = d.upperBanks;
            count++;
        }
    }
    uint32_t behind(int plane) override { return 0x50000 + plane; }
    bool again(const Display&) override { return kept = true; }
};

struct Slow {
    Line now;
    Line seen[c_lines];
    uint32_t bank[2], row[2], at[2];
    bool signal;
    void one(int i, uint32_t c) {
        const uint32_t code = c >> 24, v = c & 0xffffff;
        Line& l = now;
        if (code >= 0x80 && code < 0xc0) l.clut[bank[i] * 64 + code - 0x80] = v;
        if (code >= 0xd0 && code < 0xd8) l.matte[code - 0xd0] = v;
        if (code == 0x20) row[i] = v & ~3;
        if (code == 0x40) at[i] = v;
        if (code == 0x60) signal = true;
        if (code == 0x78) {
            l.runs[i] = v & 2 ? v & 3 : 0;
            l.repeat[i] = (v & 3) == 3 ? 2 << (v >> 2 & 3) : 1;
            l.depth[i] = v >> 8 & 3;
        }
        if (code == 0xc3) bank[i] = v & 3;
        if (code == 0xc0 && !i) {
            l.coding[0] = v & 15, l.coding[1] = v >> 8 & 15;
            l.twoMattes = v >> 19 & 1, l.upperBanks = v >> 22 & 1;
        }
        if (code == 0xc1 && !i) l.transparency[0] = v & 15, l.transparency[1] = v >> 8 & 15, l.mix = !(v >> 23);
        if (code == 0xc2 && !i) l.frontB = v & 1;
        if (code == (i ? 0xc6 : 0xc4)) l.key[i] = v;
        if (code == (i ? 0xc9 : 0xc7)) l.mask[i] = v;
        if (code == (i ? 0xcb : 0xca)) l.yuv[i] = v;
        if (code == 0xd8 && !i) l.backdrop = v & 15;
        if (code == (i ? 0xda : 0xd9)) l.hold[i] = (v >> 23) && (v & 255) ? v & 255 : 1;
        if (code == (i ? 0xdc : 0xdb)) l.factor[i] = v & 63;
    }
    void run(int lines, uint32_t count) {
        signal = false;
        for (int i = 0; i < 2; i++) {
            bank[i] = row[i] = at[i] = 0;
            for (uint32_t n = 0; n < count; n++) one(i, GuestBus::get32(c_field[i] + n * 4));
        }
        for (int y = 0; y < lines; y++) {
            for (int i = 0; i < 2; i++) {
                if (const uint32_t r = row[i]) {
                    row[i] = r + 32;
                    for (int n = 0; n < 8; n++) one(i, GuestBus::get32(r + n * 4));
                }
            }
            for (int i = 0; i < 2; i++) {
                if (at[i] == Display::c_behind && now.runs[i] != 2) at[i] = 0x50000 + i;
                now.start[i] = at[i];
                if (at[i]) at[i] = now.runs[i] == 2 ? Display::c_behind : at[i] + c_width / now.repeat[i];
            }
            seen[y] = now;
        }
    }
};

static Display s_display;
static Fast s_fast;
static Slow s_slow;

static uint32_t rowAt(int i, int n) { return c_table[i] + n * 32; }

// A command. The few values make many of them set what is set already.
static uint32_t command(int i, bool rare) {
    switch (rnd(rare ? 12 : 8)) {
        case 0:
        case 1:
        case 2:
            return (0x80 + rnd(3)) << 24 | rnd(3) * 0x102030;
        case 3:
            return 0xc3000000 | rnd(3);
        case 4:
            return 0x40000000 | (0x40000 + rnd(64) * 384);
        case 5:
            return 0x20000000 | rowAt(i, rnd(c_rows - c_lines));
        case 6:
            return 0x10000000;
        case 7:
            return (0xd0 + rnd(8)) << 24 | rnd(2) << 23 | rnd(2) << 22 | rnd(300);
        case 8:
            return 0x60000000;
        case 9:
            return 0x78000000 | rnd(16) | rnd(2) << 8;
        case 10: {
            static const uint8_t codes[] = {0xc0, 0xc1, 0xc2, 0xc4, 0xc6, 0xc7, 0xc9, 0xca, 0xcb, 0xd8, 0xd9, 0xda, 0xdb, 0xdc};
            return uint32_t(codes[rnd(sizeof(codes))]) << 24 | rnd(3) * 0x800301;
        }
    }
    return 0x40000000 | (0x40000 + rnd(64) * 384);
}

// Links only lead to one of the first rows from where on there are enough of them, so a field
// with many of them stays in the table for lines - 1 rows at the most.
static void change(int i, int style) {
    const int row = rnd(c_rows), column = rnd(4) ? 0 : rnd(8);
    uint32_t c = command(i, style & 1);
    if (!(style & 2) && c >> 24 == 0x20) c = 0x10000000;
    GuestBus::put32(rowAt(i, row) + column * 4, c);
}

static bool check(uint32_t seed, bool loud) {
    s_seed = seed * 2654435761u | 1;
    for (int n = 0; n < 8; n++) rnd(2);
    memset(GuestBus::base + c_low, 0, c_size);
    for (uint32_t a = c_low; a < c_low + c_size; a += 4) GuestBus::put32(a, 0x10000000);
    memset(static_cast<void*>(&s_display), 0, sizeof(s_display));
    s_slow = Slow();
    const int style = rnd(4);
    for (int i = 0; i < 2; i++) {
        s_display.plane[i].field = c_field[i];
        s_display.plane[i].fieldCount = c_fct;
        s_display.plane[i].hold = s_display.plane[i].repeat = 1;
        s_slow.now.hold[i] = s_slow.now.repeat[i] = 1;
        for (int n = 0; n < c_fct - 2; n++) GuestBus::put32(c_field[i] + n * 4, command(i, true));
        // Most programs begin a field with all of the colors they use.
        if (style & 1) {
            for (int n = 0; n < 12; n++) {
                GuestBus::put32(c_field[i] + n * 4, n % 4 ? (0x7f + n % 4) << 24 | rnd(3) * 0x102030 : 0xc3000000 | n / 4);
            }
        }
        GuestBus::put32(c_field[i] + (c_fct - 2) * 4, 0x40040000);
        GuestBus::put32(c_field[i] + (c_fct - 1) * 4, 0x20000000 | rowAt(i, 0));
        for (int n = rnd(60); n > 0; n--) change(i, style);
    }
    for (int field = 0; field < 24; field++) {
        const int lines = rnd(40) ? c_lines : c_lines - 1 - rnd(20);
        s_fast.count = 0;
        s_fast.kept = false;
        const bool signal = s_display.run(lines, c_width, s_fast);
        s_slow.run(lines, c_fct);
        int bad = -1;
        for (int y = 0; y < lines && bad < 0; y++) {
            if (memcmp(&s_fast.seen[y], &s_slow.seen[y], sizeof(Line))) bad = y;
        }
        if (bad >= 0 || signal != s_slow.signal || (!s_fast.kept && s_fast.count != lines)) {
            if (loud) {
                printf("tables %u, field %d%s: ", seed, field, s_fast.kept ? ", the last picture again" : "");
                if (bad < 0) {
                    printf("signal %d for %d, %d lines of %d\n", signal, s_slow.signal, s_fast.count, lines);
                } else {
                    const Line &a = s_fast.seen[bad], &b = s_slow.seen[bad];
                    printf("line %d,", bad);
                    for (int i = 0; i < 2; i++) {
                        if (a.start[i] != b.start[i]) printf(" start of plane %d %x for %x", i, a.start[i], b.start[i]);
                    }
                    for (int n = 0; n < 256; n++) {
                        if (a.clut[n] != b.clut[n]) printf(" color %d %06x for %06x", n, a.clut[n], b.clut[n]);
                    }
                    if (memcmp(a.matte, b.matte, sizeof(a.matte))) printf(" mattes");
                    if (memcmp(a.key, b.key, sizeof(Line) - offsetof(Line, key))) printf(" registers");
                    printf("\n");
                }
            }
            return false;
        }
        memset(GuestBus::written, 0, sizeof(GuestBus::written));
        // Often nothing, as in a picture that stands still.
        if (rnd(3)) {
            for (int n = rnd(rnd(4) ? 4 : 40); n > 0; n--) change(rnd(2), style);
        }
        if (!rnd(6)) GuestBus::put32(c_field[rnd(2)] + (12 + rnd(c_fct - 14)) * 4, command(0, true));
    }
    return true;
}

int main(int argc, char** argv) {
    GuestBus::base = static_cast<uint8_t*>(calloc(1, 0x200000));
    GuestBus::low = c_low;
    GuestBus::size = c_size;
    const uint32_t first = argc > 1 ? atoi(argv[1]) : 1, count = argc > 2 ? atoi(argv[2]) : 10000;
    uint32_t bad = 0;
    for (uint32_t n = first; n < first + count; n++) bad += !check(n, bad < 12);
    printf("%u random tables over 24 fields, %u of them wrong\n", count, bad);
    return bad != 0;
}
