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
            m_row[path] = v;
            return;
        case 0x40:
            m_pixels[path] = v;
            return;
        case 0x60:
            m_signal = true;
            return;
        case 0x78:
            set(p.runs, v & 3);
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
        for (uint32_t n = 0; n < p.fieldCount; n++) execute(i, Guest::get32(p.field + n * 4));
    }
    for (; m_line < lines; m_line++) {
        for (int i = 0; i < 2; i++) {
            const uint32_t row = m_row[i];
            if (!row) continue;
            if (!Guest::ok(row) || !Guest::ok(row + 31)) {
                m_row[i] = 0;
                continue;
            }
            m_row[i] = row + 32;  // unless a link in the row says otherwise
            for (uint32_t at = row; at < row + 32; at += 4) {
                if (Guest::get16(at) != 0x1000) execute(i, Guest::get32(at));
            }
        }
        for (int i = 0; i < 2; i++) {
            const Plane& p = plane[i];
            uint32_t at = m_pixels[i];
            start[i][m_line] = at;
            if (!at) continue;
            if (p.runs == 2) {
                // A run-length line ends with a run of length zero.
                for (int n = 0; n < width && Guest::ok(at + 1); n++) {
                    const uint32_t b = Guest::get8(at++);
                    if ((b & 0x80) && Guest::get8(at++) == 0) break;
                }
            } else {
                at += width / p.repeat;
            }
            m_pixels[i] = at;
        }
    }
    flush();
    return m_signal;
}

}  // namespace cdi
