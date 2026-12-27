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

// A 68000 interpreter for user-mode code. A program on an operating system
// never sees an exception frame, so there is no supervisor mode here: anything
// that would enter one stops the interpreter and says why.
//
// Guest memory is an array of 16-bit words in the host's byte order, so a word
// is one plain load on a little-endian CPU. Byte N of the guest is byte N ^ 1
// of the array, and a long is two words.

#pragma once

#include <stdint.h>

namespace m68k {

enum class Stop : uint8_t {
    None,
    Budget,
    Trap,        // TRAP #n, with n in State::trap; pc is after the instruction
    BadRead,     // State::address is outside of guest memory
    BadWrite,
    BadJump,
    OddAddress,
    Illegal,
    LineA,
    LineF,
    Privilege,
    ZeroDivide,
    Chk,
    TrapV,
};

const char* describe(Stop);

struct State {
    uint32_t d[8];
    uint32_t a[8];
    uint32_t pc;
    // N and V are bit 31 of their word, Z is set when its word is zero, and C
    // and X are 0 or 1.
    uint32_t n, z, v, c, x;
    int32_t left;       // instructions still to run; a stop sets it to zero
    int32_t unused;     // and what it was before that
    uint32_t at;        // address of the current instruction
    uint32_t address;   // what a bad access tried to reach
    uint16_t op;
    uint16_t system;    // upper byte of SR, only ever read back
    Stop stop;
    uint8_t trap;
    uint32_t low;       // address of a read below the program's memory, and one

    uint32_t ccr() const { return (x << 4) | ((n >> 31) << 3) | ((z == 0) << 2) | ((v >> 31) << 1) | c; }
    void ccr(uint32_t f) {
        x = (f >> 4) & 1;
        n = (f << 28) & 0x80000000;
        z = ~f & 4;
        v = (f << 30) & 0x80000000;
        c = f & 1;
    }
    void halt(Stop why) {
        if (stop == Stop::None) {
            stop = why;
            unused = left;
        }
        left = 0;
    }
    void halt(Stop why, uint32_t where) {
        if (stop == Stop::None) address = where;
        halt(why);
    }
};

// Runs at most `count` instructions. Bus is one of the classes in bus.hh.
template <typename Bus>
Stop run(State&, int32_t count);
// How many it did run.
inline int32_t executed(const State& s, int32_t count) { return count - s.unused; }

}  // namespace m68k
