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

// DYUV pictures, V.3.4 and V.4.4.2 of the Green Book: every pair of pixels is a
// word with a difference of U, one of Y, one of V, and one of the second Y.
// The missing U and V of the second pixel are halfway between its neighbors.

#pragma once

#include <stdint.h>

#include "m68k/bus.hh"

namespace cdi {

constexpr uint8_t c_dyuvSteps[16] = {0, 1, 4, 9, 16, 27, 44, 79, 128, 177, 212, 229, 240, 247, 252, 255};

// One line in the plain way, to three times 0 to 255 for each pixel. `start` is
// the word of a Load DYUV Start Value instruction.
inline void dyuvPlain(uint32_t from, uint8_t (*to)[3], uint32_t width, uint32_t start) {
    int y = start >> 16 & 255, u = start >> 8 & 255, v = start & 255;
    auto step = [&](uint32_t at, int& chroma) {
        chroma = (chroma + c_dyuvSteps[m68k::GuestBus::get8(at) >> 4]) & 255;
    };
    step(from, u);
    step(from + 1, v);
    for (uint32_t x = 0; x < width; x += 2, from += 2) {
        int nextU = u, nextV = v;
        if (x + 2 < width) {
            step(from + 2, nextU);
            step(from + 3, nextV);
        }
        for (int i = 0; i < 2; i++) {
            y = (y + c_dyuvSteps[m68k::GuestBus::get8(from + i) & 15]) & 255;
            // Twice the distance from the middle.
            const int du = (i ? u + nextU : 2 * u) - 256, dv = (i ? v + nextV : 2 * v) - 256;
            const int rgb[3] = {2000 * y + 1371 * dv, 2000 * y - 337 * du - 698 * dv, 2000 * y + 1733 * du};
            for (int k = 0; k < 3; k++) {
                const int c = (rgb[k] + 1000) / 2000;
                to[x + i][k] = rgb[k] < 0 ? 0 : c > 255 ? 255 : c;
            }
        }
        u = nextU;
        v = nextV;
    }
}

#ifndef M68K_HOST
// A line of 384 pixels, by the GTE, to 15 bits per pixel: the left half to `to`,
// the right one `apart` bytes behind the end of that. Reads four bytes more than
// the line has. The registers of the GTE and the table in the scratchpad have
// to be set up before, see ps1/video.cpp. The halfwords in front of both halves
// are written too: the one of the right half is the last pixel of the left one.
extern "C" void dyuvLine(uint32_t from, uint16_t* to, uint32_t apart, uint32_t start);
#endif

}  // namespace cdi
