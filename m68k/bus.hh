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

#pragma once

#include <stdint.h>

namespace m68k {

typedef uint16_t __attribute__((may_alias)) Word;

// Guest memory with a fence: every access outside of [low, low + size) is
// refused. On the console `base` is zero: guest addresses are the console's own
// physical ones, so a guest pointer is a native pointer.
struct GuestBus {
#ifdef M68K_HOST
    static uint8_t* base;
#else
    static constexpr uint8_t* base = nullptr;
#endif
    static uint32_t low, size;
    // Which parts of memory were written to, 64 bytes each. The picture is
    // copied to video memory by it.
    static constexpr unsigned c_blockShift = 6, c_blockSize = 1 << c_blockShift, c_blocks = 0x200000 >> c_blockShift;
    static uint8_t written[c_blocks];
    static uint8_t& block(uint32_t a) { return written[(a >> c_blockShift) & (c_blocks - 1)]; }
    static void mark(uint32_t a) { block(a) = 1; }
    // Whether something in [from, to) was. Looks two bytes further back, as
    // translated code marks a long only where it starts.
    static bool changed(uint32_t from, uint32_t to) {
        for (uint32_t b = (from - 2) >> c_blockShift; b <= (to - 1) >> c_blockShift; b++) {
            if (written[b & (c_blocks - 1)]) return true;
        }
        return false;
    }

    // The long at address 0, where a player has the address of the system globals.
    static uint32_t vector;

    // This many bytes at both ends are not for programs. Translated code doesn't touch them, so
    // that one check of an address is good for the ones around it.
    static constexpr uint32_t c_guard = 1024;
#ifdef M68K_HOST
    static bool guardUsed;  // for the checks of the translator, which can't be right then
    static bool ok(uint32_t address) {
        if (address - low < size && address - low - c_guard >= size - 2 * c_guard) guardUsed = true;
        return address - low < size;
    }
#else
    static bool ok(uint32_t address) { return address - low < size; }
#endif
    static uint8_t* host(uint32_t address) { return base + address; }

    static uint32_t get8(uint32_t a) { return base[a ^ 1]; }
    // The console can't do this at an odd address, a PC doesn't mind.
    static uint32_t even(uint32_t a) {
#ifdef M68K_HOST
        if (a & 1) __builtin_trap();
#endif
        return a;
    }
    static uint32_t get16(uint32_t a) { return *reinterpret_cast<Word*>(base + even(a)); }
    static uint32_t get32(uint32_t a) { return (get16(a) << 16) | get16(a + 2); }
    static void put8(uint32_t a, uint32_t v) {
        mark(a);
        base[a ^ 1] = v;
    }
    static void put16(uint32_t a, uint32_t v) {
        mark(a);
        *reinterpret_cast<Word*>(base + even(a)) = v;
    }
    static void put32(uint32_t a, uint32_t v) {
        put16(a, v >> 16);
        put16(a + 2, v);
    }
};

// The whole 24-bit address space, for the instruction tests on a PC.
struct FlatBus {
    static uint8_t memory[1 << 24];
    static constexpr uint32_t vector = 0;

    static bool ok(uint32_t) { return true; }
    static uint32_t get8(uint32_t a) { return memory[(a & 0xffffff) ^ 1]; }
    static uint32_t get16(uint32_t a) { return *reinterpret_cast<Word*>(memory + (a & 0xffffff)); }
    static uint32_t get32(uint32_t a) { return (get16(a) << 16) | get16(a + 2); }
    static void put8(uint32_t a, uint32_t v) { memory[(a & 0xffffff) ^ 1] = v; }
    static void put16(uint32_t a, uint32_t v) { *reinterpret_cast<Word*>(memory + (a & 0xffffff)) = v; }
    static void put32(uint32_t a, uint32_t v) {
        put16(a, v >> 16);
        put16(a + 2, v);
    }
};

}  // namespace m68k
