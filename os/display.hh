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

// The display control program: what a CD-i player's video hardware reads from
// memory. There is one table of instructions for the start of a field (the
// FCT) and one with a row of eight for every line (the LCT), for each of the
// two image planes. The instructions are the ones of chapters V.4 and V.5 of
// the Green Book.

#pragma once

#include <stdint.h>

namespace cdi {

struct Display {
    enum Coding : uint8_t { Off = 0, Clut8 = 1, Clut7 = 3, Clut7Dual = 4, Dyuv = 5, Clut4 = 11, Qhy = 15 };
    static constexpr int c_maxLines = 280;

    struct Plane {
        uint32_t field;       // guest address of the FCT, 0 for a plane that is off
        uint32_t fieldCount;  // instructions in it
        // What the instructions set:
        uint32_t key, mask, yuv;
        uint8_t coding;
        uint8_t transparency;
        uint8_t factor;  // share in the picture, 0 to 63
        uint8_t hold;    // width of a mosaic pixel, 1 for none
        uint8_t repeat;  // times every pixel is shown
        uint8_t runs;    // 0 plain, 2 run-length, 3 mosaic
        uint8_t depth;   // 0 for 8 bits per pixel, 1 for 4
    };

    // Gets every run of lines with the same settings, top to bottom.
    struct Sink {
        virtual void lines(const Display&, int first, int last) = 0;
        // Where the run-length lines that it got last for a plane end.
        virtual uint32_t behind(int plane) = 0;
    };

    Plane plane[2];
    uint32_t clut[256];
    uint32_t matte[8];
    uint8_t backdrop;
    bool frontB, mix, twoMattes, upperBanks;
    uint32_t version;  // goes up with every change of a color, key or mask

    // Address of the pixels of each line, or c_behind for a run-length line
    // that starts where the one above it ends: only who unpacks that one can
    // tell where this is. Zero is for no pixels.
    static constexpr uint32_t c_behind = 1u << 31;
    uint32_t start[2][c_maxLines];

    // Runs the program for a field. Returns whether it asked for a video interrupt.
    bool run(int lines, int width, Sink&);

  private:
    void execute(int plane, uint32_t instruction);
    void flush();
    int skipIdle(int line, int lines, int width);
    template <typename T>
    bool set(T& where, uint32_t value) {
        if (where == value) return false;
        flush();
        where = value;
        return true;
    }

    Sink* m_sink;
    int m_first, m_line;
    uint32_t m_row[2], m_pixels[2];
    // For each line, the address of its row in the LCT if that one does nothing.
    uint32_t m_idle[2][c_maxLines];
    uint8_t m_bank[2];
    bool m_signal;
};

}  // namespace cdi
