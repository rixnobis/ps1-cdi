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

// Run-length lines with 7 bits per pixel (Green Book, V.4.4.6.1). A byte
// without its top bit is a pixel. With it, the next byte is how many pixels
// the color goes on for, and zero is to the end of the line; every line ends
// with that one. Pixels past the end of the line are dropped.

#pragma once

#include <stdint.h>

#include "m68k/bus.hh"

namespace cdi {

// Unpacks `lines` lines from guest address `from`, one pixel for each byte in
// the order of the screen, one line right behind the other. `to` and `width`
// have to be multiples of four. Returns the address after the last line, or 0
// if a line is full and still has no end when `limit` is reached.
inline uint32_t unpackRunsPlain(uint32_t from, uint8_t* to, uint32_t width, uint32_t lines, uint32_t limit) {
    for (; lines; lines--) {
        for (uint32_t x = 0;;) {
            if (x == width && from >= limit) return 0;
            const uint32_t code = m68k::GuestBus::get8(from++);
            uint32_t count = 1;
            bool last = false;
            if (code & 0x80) {
                count = m68k::GuestBus::get8(from++);
                last = count == 0;
                if (last) count = width;
            }
            for (; count && x < width; count--) to[x++] = code & 0x7f;
            if (last) break;
        }
        to += width;
    }
    return from;
}

// How far to look for the end of that many lines, at most. What is shown before it was read has no
// ends, and looking for one all through memory takes a third of a second.
inline uint32_t runsLimit(uint32_t from, uint32_t width, uint32_t lines, uint32_t end) {
    const uint32_t most = lines * (2 * width + 64);
    return end - from > most ? from + most : end;
}

// Only finds the end of the lines.
inline uint32_t skipRuns(uint32_t from, uint32_t width, uint32_t lines, uint32_t limit) {
    for (; lines; lines--) {
        for (uint32_t x = 0;;) {
            if (x >= width && from >= limit) return 0;
            uint32_t count = 1;
            if (m68k::GuestBus::get8(from++) & 0x80) {
                count = m68k::GuestBus::get8(from++);
                if (!count) break;
            }
            x += count;
        }
    }
    return from;
}

#ifdef M68K_HOST
inline uint32_t unpackRuns(uint32_t from, uint8_t* to, uint32_t width, uint32_t lines, uint32_t limit) {
    return unpackRunsPlain(from, to, width, lines, limit);
}
#else
// The same, in ps1/runlength.s. Up to 384 pixels wide.
extern "C" uint32_t unpackRuns(uint32_t from, uint8_t* to, uint32_t width, uint32_t lines, uint32_t limit);
#endif

}  // namespace cdi
