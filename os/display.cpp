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
        set(matte[code & 7], v);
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
int Display::skipIdle(int line, int lines, int width) {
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
        if (row0) row0 += 32;
        if (row1) row1 += 32;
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

bool Display::run(int lines, int width, Sink& sink) {
    m_sink = &sink;
    m_first = m_line = 0;
    m_signal = false;
    if (lines > c_maxLines) lines = c_maxLines;
    for (int i = 0; i < 2; i++) {
        Plane& p = plane[i];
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
    while ((m_line = skipIdle(m_line, lines, width)) < lines) {
        for (int i = 0; i < 2; i++) {
            const uint32_t row = m_row[i];
            uint32_t& idle = m_idle[i][m_line];
            idle = 0;
            if (!row) continue;
            if (!Guest::ok(row) || !Guest::ok(row + 31)) {
                m_row[i] = 0;
                continue;
            }
            idle = row;
            m_row[i] = row + 32;  // unless a link in the row says otherwise
            // Most of them do nothing, so look at whole words, as they are in memory.
            const Native* cell = reinterpret_cast<const Native*>(Guest::host(row));
            for (const Native* end = cell + 8; cell < end; cell++) {
                const uint32_t v = *cell;
                if ((v & 0xffff) == 0x1000) continue;
                idle = 0;
                execute(i, v << 16 | v >> 16);
            }
        }
        for (int i = 0; i < 2; i++) {
            const Plane& p = plane[i];
            uint32_t at = m_pixels[i];
            // The change of p.runs has sent all of the run-length lines out.
            if (at == c_behind && p.runs != 2) at = sink.behind(i);
            start[i][m_line] = at;
            if (at) m_pixels[i] = p.runs == 2 ? c_behind : at + width / p.repeat;
        }
        m_line++;
    }
    flush();
    return m_signal;
}

}  // namespace cdi
