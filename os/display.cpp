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

#include "os/display.hh"

#include "m68k/bus.hh"

namespace cdi {

typedef m68k::GuestBus Guest;
typedef uint32_t __attribute__((may_alias)) Native;

void Display::flush() {
    if (m_first < m_line) m_sink->lines(*this, m_first, m_line - 1);
    m_first = m_line;
}

void Display::execute(int path, uint32_t instruction) {
    const uint32_t code = instruction >> 24, v = instruction & 0xffffff;
    Plane& p = plane[path];
    if (code >= 0x80 && code < 0xc0) {
        version += set(clut[(m_bank[path] << 6) | (code & 63)], v);
        return;
    }
    if (code >= 0xd0 && code < 0xd8) {
        if (m_matte[code & 7] != v) {
            m_matte[code & 7] = v;
            m_matteChanged = true;
        }
        return;
    }
    switch (code) {
        case 0x10:
            return;
        case 0x20:
            m_row[path] = v & ~3;
            return;
        case 0x40:
            m_pixels[path] = v;
            return;
        case 0x60:
            m_signal = true;
            return;
        case 0x78:
            set(p.runs, (v & 2) ? v & 3 : 0);
            set(p.repeat, (v & 3) == 3 ? 2 << ((v >> 2) & 3) : 1);
            set(p.depth, (v >> 8) & 3);
            return;
        case 0xc3:
            m_bank[path] = v & 3;
            return;
    }
    // The ones that only one of the two paths may have.
    switch (code | path << 8) {
        case 0x0c0:
            version += set(plane[0].coding, v & 15);
            version += set(plane[1].coding, (v >> 8) & 15);
            set(twoMattes, (v >> 19) & 1);
            version += set(upperBanks, (v >> 22) & 1);
            return;
        case 0x0c1:
            version += set(plane[0].transparency, v & 15);
            version += set(plane[1].transparency, (v >> 8) & 15);
            set(mix, !(v >> 23));
            return;
        case 0x0c2:
            set(frontB, v & 1);
            return;
        case 0x0c4:
        case 0x1c6:
            version += set(p.key, v);
            return;
        case 0x0c7:
        case 0x1c9:
            version += set(p.mask, v);
            return;
        case 0x0ca:
        case 0x1cb:
            set(p.yuv, v);
            return;
        case 0x0d8:
            set(backdrop, v & 15);
            return;
        case 0x0d9:
        case 0x1da:
            set(p.hold, (v >> 23) && (v & 0xff) ? v & 0xff : 1);
            return;
        case 0x0db:
        case 0x1dc:
            set(p.factor, v & 63);
            return;
    }
}

// Goes on as long as the rows of the LCT do nothing and didn't do anything last
// time. That's most of them, so this keeps everything in registers. Returns the
// first line that is still to be done.
PICTURE_CODE int Display::skipIdle(int line, int lines, int width) {
    uint32_t row0 = m_row[0], row1 = m_row[1], at0 = m_pixels[0], at1 = m_pixels[1];
    if ((at0 == c_behind && plane[0].runs != 2) || (at1 == c_behind && plane[1].runs != 2)) return line;
    const uint32_t step0 = at0 && plane[0].runs != 2 ? width / plane[0].repeat : 0;
    const uint32_t step1 = at1 && plane[1].runs != 2 ? width / plane[1].repeat : 0;
    const uint32_t *idle0 = m_idle[0] + line, *idle1 = m_idle[1] + line;
    uint32_t *start0 = start[0] + line, *start1 = start[1] + line;
    // Nobody wrote to the rows below these addresses.
    uint32_t clean0 = 0, clean1 = 0;
    auto quiet = [](uint32_t row, uint32_t idle, uint32_t& clean) {
        if (row != idle) return false;
        if (!row || row < clean) return true;
        clean = ((row + 31) | 511) - 30;
        // From two bytes earlier, as translated code marks a long only where it starts.
        return !Guest::written[((row - 2) >> 9) & 4095] && !Guest::written[((row + 31) >> 9) & 4095];
    };
    const bool behind0 = at0 && plane[0].runs == 2, behind1 = at1 && plane[1].runs == 2;
    for (; line < lines && quiet(row0, *idle0, clean0) && quiet(row1, *idle1, clean1); line++) {
        idle0++;
        idle1++;
        matteSet[line] = m_set;
        // m_rows still has the other ones, from when they were not idle.
        if (row0) {
            row0 += 32;
        } else {
            m_rows[0][line] = 0;
        }
        if (row1) {
            row1 += 32;
        } else {
            m_rows[1][line] = 0;
        }
        *start0++ = at0;
        *start1++ = at1;
        at0 = behind0 ? c_behind : at0 + step0;
        at1 = behind1 ? c_behind : at1 + step1;
    }
    m_row[0] = row0;
    m_row[1] = row1;
    m_pixels[0] = at0;
    m_pixels[1] = at1;
    return line;
}

PICTURE_CODE void Display::newSet() {
    m_matteChanged = false;
    uint32_t* const to = matte[++m_set];
    const uint32_t* const from = m_matte;
    for (int i = 0; i < 8; i += 4) {
        const uint32_t a = from[i], b = from[i + 1], c = from[i + 2], d = from[i + 3];
        to[i] = a;
        to[i + 1] = b;
        to[i + 2] = c;
        to[i + 3] = d;
    }
}

PICTURE_CODE int Display::parts(uint16_t set, Part* out, int width) const {
    const uint32_t* const matte = this->matte[set];
    int left = 0, factor[2] = {plane[0].factor, plane[1].factor};
    bool flag[2] = {false, false};
    int count = 0;
    auto put = [&](int right) {
        Part& p = out[count++];
        p.left = left;
        p.right = right;
        p.factor[0] = factor[0];
        p.factor[1] = factor[1];
        p.flag[0] = flag[0];
        p.flag[1] = flag[1];
        left = right;
    };
    if (!twoMattes) {
        // One row, from left to right.
        for (int i = 0; i < 8; i++) {
            const uint32_t m = matte[i], what = m >> 20 & 15;
            const int x = (m & 1023) / 2;
            // The line is past that one, so it and the ones after it wait forever.
            if (!what || x < left || x >= width) break;
            if (x > left) put(x);
            if (what & 8) flag[m >> 16 & 1] = what & 1;
            if (what & 4) factor[what >> 1 & 1] = m >> 10 & 63;
        }
        if (left < width) put(width);
        return count;
    }
    // Two rows of four, each in its order.
    int next[2] = {0, 4};
    const int end[2] = {4, 8};
    while (true) {
        // The one that is next from the left. Positions are in half pixels.
        int row = -1, x = width;
        for (int i = 0; i < 2; i++) {
            if (next[i] >= end[i]) continue;
            const uint32_t m = matte[next[i]];
            if (m >> 20 == 0) {
                next[i] = end[i];
                continue;
            }
            const int at = (m & 1023) / 2;
            if (at < left) {
                next[i] = end[i];  // the line is past that, so this one and the ones after it wait forever
            } else if (at < x) {
                row = i;
                x = at;
            }
        }
        if (row < 0) break;
        if (x > left) put(x);
        const uint32_t m = matte[next[row]++];
        const uint32_t what = m >> 20 & 15;
        if (what & 8) flag[row] = what & 1;
        if (what & 4) factor[what >> 1 & 1] = m >> 10 & 63;
    }
    put(width);
    return count;
}

// Whether nobody wrote to the tables since the last field, and they are the same ones.
bool Display::same(int lines) const {
    // From two bytes earlier, as translated code marks a long only where it starts.
    auto clean = [](uint32_t from, uint32_t to) {
        for (uint32_t block = (from - 2) >> 9; block <= (to - 1) >> 9; block++) {
            if (Guest::written[block & 4095]) return false;
        }
        return true;
    };
    if (lines != m_lines) return false;
    for (int i = 0; i < 2; i++) {
        const Plane& p = plane[i];
        if (p.field != m_field[i] || p.fieldCount != m_fieldCount[i]) return false;
        if (p.field && !clean(p.field, p.field + p.fieldCount * 4)) return false;
        for (int y = 0; y < lines;) {
            const uint32_t row = m_rows[i][y];
            if (!row) {
                y++;
                continue;
            }
            // They mostly follow each other.
            int end = y + 1;
            while (end < lines && end - y < 64 && m_rows[i][end] == row + (end - y) * 32) end++;
            if (!clean(row, row + (end - y) * 32)) return false;
            y = end;
        }
    }
    return true;
}

PICTURE_CODE bool Display::run(int lines, int width, Sink& sink) {
    m_sink = &sink;
    m_first = m_line = 0;
    m_set = 0xffff;
    m_signal = false;
    if (lines > c_maxLines) lines = c_maxLines;
#ifdef NOAGAIN  // to measure what a picture costs that changes in every field
    if (false)
#else
    if (same(lines) && sink.again(*this))
#endif
    {
        return m_signaled;
    }
    m_lines = lines;
    for (int i = 0; i < 2; i++) {
        Plane& p = plane[i];
        m_field[i] = p.field;
        m_fieldCount[i] = p.fieldCount;
        m_row[i] = m_pixels[i] = 0;
        m_bank[i] = 0;
        if (!p.field) {
            p.coding = Off;
            continue;
        }
        for (uint32_t n = 0; n < p.fieldCount; n++) {
            const uint32_t v = Guest::get32(p.field + n * 4);
            // Mostly colors, the same ones as in the last field.
            if (v >> 30 == 2 && clut[(m_bank[i] << 6) | ((v >> 24) & 63)] == (v & 0xffffff)) continue;
            execute(i, v);
        }
    }
    newSet();
    matteFactors = 0;
    for (uint32_t m : m_matte) {
        if (m & 0x400000) matteFactors |= 1 << (m >> 21 & 1);
    }
    bool busy = false;  // the line above had something to do, so this one may too
    while (true) {
        if (!busy) m_line = skipIdle(m_line, lines, width);
        if (m_line >= lines) break;
        busy = false;
        for (int i = 0; i < 2; i++) {
            const uint32_t row = m_row[i];
            uint32_t& idle = m_idle[i][m_line];
            idle = 0;
            m_rows[i][m_line] = row;
            if (!row) continue;
            if (!Guest::ok(row) || !Guest::ok(row + 31)) {
                m_row[i] = 0;
                continue;
            }
            bool nothing = true;
            m_row[i] = row + 32;  // unless a link in the row says otherwise
            // Most of them do nothing, so look at whole words, as they are in memory.
            const Native* cell = reinterpret_cast<const Native*>(Guest::host(row));
            for (const Native* end = cell + 8; cell < end; cell++) {
                const uint32_t v = *cell;
                if ((v & 0xffff) == 0x1000) continue;
                busy = true;
                const uint32_t instruction = v << 16 | v >> 16, code = instruction >> 24;
                // These two can be in every line, the others are rare.
                if (code == 0x40) {
                    m_pixels[i] = instruction & 0xffffff;
                } else if ((code & 0xf8) == 0xd0) {
                    uint32_t& matte = m_matte[code & 7];
                    if (matte != (instruction & 0xffffff)) {
                        matte = instruction & 0xffffff;
                        m_matteChanged = true;
                        if (matte & 0x400000) matteFactors |= 1 << (matte >> 21 & 1);
                    }
                } else {
                    execute(i, instruction);
                }
                nothing = false;
            }
            if (nothing) idle = row;
        }
        if (m_matteChanged) newSet();
        matteSet[m_line] = m_set;
        for (int i = 0; i < 2; i++) {
            const Plane& p = plane[i];
            uint32_t at = m_pixels[i];
            // The change of p.runs has sent all of the run-length lines out.
            if (at == c_behind && p.runs != 2) at = sink.behind(i);
            start[i][m_line] = at;
            // A division takes longer than the rest of this.
            if (at) m_pixels[i] = p.runs == 2 ? c_behind : at + (p.repeat == 1 ? width : width / p.repeat);
        }
        m_line++;
    }
    flush();
    m_signaled = m_signal;
    return m_signal;
}

}  // namespace cdi
