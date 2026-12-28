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

// What runs for every line of a picture is kept together. The console's code cache has one
// place for each address, 4 KB, and two loops in the same place throw each other out.
#ifdef M68K_HOST
#define PICTURE_CODE
#else
#define PICTURE_CODE __attribute__((section(".text.picture")))
#endif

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

    // The one thing in front of both planes: 16 by 16 pixels of one color.
    struct Cursor {
        int16_t x, y;       // of its corner, in lines, and half pixels to the right
        bool fine;          // its pixels are half as wide
        uint8_t color;      // as the backdrop has it: intensity, red, green, blue
        uint16_t rows[16];  // bit 15 is on the left
    };

    // Gets every run of lines with the same settings, top to bottom.
    struct Sink {
        virtual void lines(const Display&, int first, int last) = 0;
        // Where the run-length lines that it got last for a plane end.
        virtual uint32_t behind(int plane) = 0;
        // Asked first if all of the tables are as they were in the last field. With
        // true it shows the picture from then again, and gets no lines.
        virtual bool again(const Display&) { return false; }
        // After the lines, in every field in which it can be seen.
        virtual void cursor(const Cursor&) {}
    };

    // A part of the lines, between two places where a matte command does something.
    struct Part {
        int16_t left, right;  // columns
        uint8_t factor[2];
        bool flag[2];
    };
    static constexpr int c_maxParts = 9;
    // Cuts the lines with this set of matte commands into such parts. Returns how many.
    int parts(uint16_t set, Part*, int width) const;

    // Whether a pixel is a hole by the color key, or by the matte flags, with one of the
    // transparency settings of V.5.7.3.
    static bool keyed(uint8_t how, bool key) { return ((key ? 0x6062 : 0x200) >> how) & 1; }
    static bool matted(uint8_t how, const bool (&flag)[2]) {
        return how == 0 || (((flag[0] ? 0x28 : 0x2800) | (flag[1] ? 0x50 : 0x5000)) >> how & 1);
    }

    Plane plane[2];
    uint32_t clut[256];
    // The matte commands. They are often different in every line, so a change of them
    // doesn't end a run: each line has the number of its set.
    uint32_t matte[c_maxLines + 1][8];
    uint16_t matteSet[c_maxLines];
    uint8_t matteFactors;  // whose share they change, bit 0 is plane A. May have one too many
    uint8_t backdrop;
    bool frontB, mix, twoMattes, upperBanks;
    uint32_t version;  // goes up with every change of a color, key or mask

    // Address of the pixels of each line, or c_behind for a run-length line
    // that starts where the one above it ends: only who unpacks that one can
    // tell where this is. Zero is for no pixels.
    static constexpr uint32_t c_behind = 1u << 31;
    uint32_t start[2][c_maxLines];

#ifdef STATS
    // Rows that had to be done one by one, and the commands that made them so, by code.
    mutable uint32_t slow, codes[256];
    // Rows of a line table in all, the ones that were read again, as somebody wrote to them or within 64 bytes, and the
    // ones of those that came out as in the last field.
    mutable uint32_t rowCount, readCount, sameCount;
#endif
    // Runs the program for a field. Returns whether it asked for a video interrupt.
    bool run(int lines, int width, Sink&);
    // The same for the last field.
    bool signaled() const { return m_signaled; }

  private:
    void execute(int plane, uint32_t instruction);
    void flush();
    void newSet();
    bool same(int lines) const;
    bool settled() const;
    uint32_t flags() const { return backdrop | frontB << 8 | mix << 9 | twoMattes << 10 | upperBanks << 11; }
    bool nothingNew(int path, uint32_t instruction) const;
    int skipPlain(int line, int lines, int width);
    int walkPlain(int path, int line, int lines, int width);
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
    uint32_t m_after[2];                    // the row behind the last one of walkPlain()
    uint32_t m_rows[2][c_maxLines];         // the address of the LCT row of each line
    uint32_t m_field[2], m_fieldCount[2];  // the tables of the last field
    int m_lines = 0;
    // For each line, the address of its row in the LCT if that one does nothing. Bit 0 says that it has the
    // address of the pixels, and bit 1 that it has a link, and no more than that.
    uint32_t m_idle[2][c_maxLines];
    uint8_t m_bank[2];
    // The last command for each of the registers, by the lower five bits of its code: programs set many of
    // them again in every line.
    uint32_t m_last[2][32];
    bool m_signal, m_signaled = false;
    uint32_t m_matte[8];     // the registers
    uint16_t m_set;          // the last set
    bool m_matteChanged;
    // The registers as the last field found them.
    struct {
        Plane plane[2];
        uint32_t flags, matte[8], clut[256];
    } m_before;
};

}  // namespace cdi
