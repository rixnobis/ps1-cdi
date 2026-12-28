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
    if (code >= 0xc0 && code < 0xe0) m_last[path][code & 31] = instruction;
    if (code == 0x78) m_last[path][31] = instruction;  // nothing has the code DFh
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

// Whether a command of a line table, not for an address or a link, leaves everything as it is.
inline __attribute__((always_inline)) bool Display::nothingNew(int path, uint32_t instruction) const {
    const uint32_t code = instruction >> 24, v = instruction & 0xffffff;
    if (code >= 0x80 && code < 0xc0) return clut[(m_bank[path] << 6) | (code & 63)] == v;
    if ((code & 0xf8) == 0xd0) return m_matte[code & 7] == v;
    if (code >= 0xc0 && code < 0xe0) return m_last[path][code & 31] == instruction;
    if (code == 0x78) return m_last[path][31] == instruction;
    return code == 0x10 || (code == 0x60 && m_signal);
}

// Goes on in one of the two tables as long as its rows do nothing, or only have the address of
// a line, a link, or what is set already. That's most of them, so this keeps everything in registers. Returns the first line
// with something else, and leaves m_row and m_pixels as they were.
PICTURE_CODE int Display::walkPlain(int path, int line, int lines, int width) {
    const Plane& p = plane[path];
    uint32_t row = m_row[path], at = m_pixels[path];
    uint32_t *idle = m_idle[path] + line, *start = this->start[path] + line, *rows = m_rows[path] + line;
    uint32_t* const end = this->start[path] + lines;
    const bool behind = p.runs == 2;
    if (at == c_behind && !behind) return line;
    const uint32_t step = p.repeat == 1 ? width : width / p.repeat;
    const auto fits = [](uint32_t row, int lines) { return Guest::ok(row) && Guest::ok(row + lines * 32 - 1); };
    if (row && !fits(row, lines - line)) return line;
    uint32_t clean = 0;  // nobody wrote to the rows below this address
    for (; start < end; start++) {
        // Also for a line at which this stops: the one above it may be looked at again in this field, and its link
        // is here.
        *rows = row;
        if (row) {
            const uint32_t known = *idle;
            uint32_t next = row + 32;
            if ((known & ~3) == row && row >= clean && !Guest::block(row - 2) && !Guest::block(row + 31)) {
                clean = ((row + 31) | (Guest::c_blockSize - 1)) - 30;
            }
#ifdef STATS
            rowCount++;
            const bool again = (known & ~3) != row || row >= clean;
            const uint32_t lastStart = *start, lastNext = rows[1];
            readCount += again;
#endif
            if ((known & ~3) != row || row >= clean) {
                // Whole words, as they are in memory.
                constexpr uint32_t c_nop = 0x1000;
                const Native* const cell = reinterpret_cast<const Native*>(Guest::host(row));
                const uint32_t first = cell[0];
                uint32_t others = (cell[1] ^ c_nop) | (cell[2] ^ c_nop) | (cell[3] ^ c_nop);
                others |= (cell[4] ^ c_nop) | (cell[5] ^ c_nop) | (cell[6] ^ c_nop) | (cell[7] ^ c_nop);
                if (!others && first == c_nop) {
                    *idle = row;
                } else if (!others && (first & 0xff00) == 0x4000) {
                    at = (first & 0xff) << 16 | first >> 16;
                    *idle = row | 1;
                } else {
                    uint32_t to = at;
                    bool only = true;
                    uint32_t has = 0;
                    const Native* c = cell;
                    for (const Native* const last = cell + 8; c < last; c++) {
                        const uint32_t v = *c;
                        if ((v & 0xffff) == c_nop) continue;
                        if ((v & 0xff00) == 0x4000) {
                            to = (v & 0xff) << 16 | v >> 16;
                            has |= 1;
                            continue;
                        }
                        if ((v & 0xff00) == 0x2000) {
                            next = ((v & 0xff) << 16 | v >> 16) & ~3;
                            has |= 2;
                            continue;
                        }
                        if (!nothingNew(path, v << 16 | v >> 16)) break;
                        only = false;
                    }
                    if (c < cell + 8) break;
                    if ((has & 2) && next && !fits(next, end - start - 1)) break;
                    at = to;
                    *idle = only ? row | has : 0;
                }
            } else {
                // From the last field, as it was the same row.
                if (known & 1) at = *start;
                if ((known & 2) && start + 1 < this->start[path] + m_lines) {
                    next = rows[1];
                    if (next && !fits(next, end - start - 1)) break;
                }
            }
#ifdef STATS
            sameCount += again && lastStart == at && (start + 1 == end || lastNext == next);
#endif
            if (next != row + 32) clean = 0;
            row = next;
        } else {
            *idle = 0;
        }
        idle++;
        rows++;
        *start = at;
        if (at) at = behind ? c_behind : at + step;
    }
    m_after[path] = row;
    return start - this->start[path];
}

// The same for both. Returns the first line that is still to be done.
int Display::skipPlain(int line, int lines, int width) {
    const int a = walkPlain(0, line, lines, width), end = walkPlain(1, line, a, width);
    if (end == line) return line;
    // One line back, and from there on as the walk does.
    for (int i = 0; i < 2; i++) {
        const uint32_t at = start[i][end - 1];
        const Plane& p = plane[i];
        // The first one may have gone further than the second.
        m_row[i] = i == 0 && end < a ? m_rows[i][end] : m_after[i];
        m_pixels[i] = !at ? 0 : p.runs == 2 ? c_behind : at + (p.repeat == 1 ? width : width / p.repeat);
    }
    for (int y = line; y < end; y++) matteSet[y] = m_set;
    return end;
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
    auto clean = [](uint32_t from, uint32_t to) { return !Guest::changed(from, to); };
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

// By words, four at a time: the C library's way with bytes takes several lines of the screen for this.
PICTURE_CODE static void copyWords(uint32_t* to, const uint32_t* from, int count) {
    for (const uint32_t* const end = from + count; from < end; from += 4, to += 4) {
        const uint32_t a = from[0], b = from[1], c = from[2], d = from[3];
        to[0] = a;
        to[1] = b;
        to[2] = c;
        to[3] = d;
    }
}
static bool equalWords(const uint32_t* a, const uint32_t* b, int count) {
    for (int i = 0; i < count; i++) {
        if (a[i] != b[i]) return false;
    }
    return true;
}

// What a field leaves in the registers is there at the start of the next one. The tables make the same picture
// again only if that's the same for both.
bool Display::settled() const {
    for (int i = 0; i < 2; i++) {
        if (__builtin_memcmp(&plane[i], &m_before.plane[i], sizeof(Plane))) return false;
    }
    if (flags() != m_before.flags) return false;
    return equalWords(m_matte, m_before.matte, 8) && equalWords(clut, m_before.clut, 256);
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
    if (same(lines) && settled() && sink.again(*this))
#endif
    {
        return m_signaled;
    }
    if (lines != m_lines) {
        // Some of them may be about rows that weren't followed to the end.
        for (auto& path : m_idle) {
            for (auto& idle : path) idle = 0;
        }
    }
    m_lines = lines;
    __builtin_memcpy(m_before.plane, plane, sizeof(plane));
    m_before.flags = flags();
    copyWords(m_before.matte, m_matte, 8);
    copyWords(m_before.clut, clut, 256);
    for (int i = 0; i < 2; i++) {
        Plane& p = plane[i];
        m_field[i] = p.field;
        m_fieldCount[i] = p.fieldCount;
        m_row[i] = m_pixels[i] = 0;
        m_bank[i] = 0;
        for (uint32_t& last : m_last[i]) last = 0;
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
        if (!busy) m_line = skipPlain(m_line, lines, width);
        if (m_line >= lines) break;
        busy = false;
#ifdef STATS
        slow++;
#endif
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
                const uint32_t instruction = v << 16 | v >> 16, code = instruction >> 24;
                // These two can be in every line, the others are rare.
                if (code == 0x40) {
                    m_pixels[i] = instruction & 0xffffff;
                    nothing = false;
                    continue;
                }
                nothing = false;
                if (code != 0x20 && nothingNew(i, instruction)) continue;
                busy = true;
#ifdef STATS
                codes[code]++;
#endif
                if ((code & 0xf8) == 0xd0) {
                    uint32_t& matte = m_matte[code & 7];
                    if (matte != (instruction & 0xffffff)) {
                        matte = instruction & 0xffffff;
                        m_matteChanged = true;
                        if (matte & 0x400000) matteFactors |= 1 << (matte >> 21 & 1);
                    }
                } else {
                    execute(i, instruction);
                }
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
