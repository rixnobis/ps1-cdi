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

#include "video.hh"

#include "common/hardware/counters.h"
#include "m68k/bus.hh"
#include "os/dyuv.hh"
#include "os/runlength.hh"
#include "psyqo/gte-registers.hh"
#include "psyqo/hardware/gpu.hh"

namespace video {

namespace {

// From here to the end of the block, or to the next one within it, the time goes to this part.
#ifdef STATS
uint32_t* s_parts;
uint16_t s_since;
Part s_part = Part::Count;
Part change(Part to) {
    const uint16_t now = COUNTERS[1].value;
    const Part before = s_part;
    if (before != Part::Count) s_parts[unsigned(before)] += uint16_t(now - s_since);
    s_since = now;
    s_part = to;
    return before;
}
struct Timed {
    Timed(Part part) : m_before(change(part)) {}
    ~Timed() { change(m_before); }
    void now(Part part) { change(part); }
    const Part m_before;
};
#else
struct Timed {
    Timed(Part) {}
    void now(Part) {}
};
#endif

}  // namespace

typedef m68k::GuestBus Guest;
using cdi::Display;

namespace {

// Video memory: the two frames are on the left, 384 by 240 at 0 and 256.
constexpr int c_textureX[2] = {384, 768};  // 256 columns for each plane, rows 0 to 255
// A line with 15 bits per pixel has its left half in the place of an 8-bit one, and its
// right half here, for plane B 256 rows further down.
constexpr int c_rightX[2] = {576, 768};
constexpr int c_clutX = 384;  // 256 columns for plane A and 128 for plane B, rows 256 to 511

// With a word in front that nobody needs, see decodeRows().
alignas(4) uint32_t s_rows[Renderer::c_groups][Renderer::c_groupWords];
alignas(4) uint16_t s_clut[256];

// A level of a CD-i color, which goes from 16 to 235, as five bits.
struct Levels {
    uint8_t five[256];
    constexpr Levels() : five() {
        for (int i = 0; i < 256; i++) {
            const int v = (i - 16) * 31 * 2 / 219;
            five[i] = v < 0 ? 0 : v > 62 ? 31 : (v + 1) / 2;
        }
    }
};
constexpr Levels c_levels;

// The share of a plane in the picture, 0 to 63, as the color of a rectangle.
struct Shares {
    uint32_t level[64];
    constexpr Shares() : level() {
        for (int i = 0; i < 64; i++) level[i] = (i * 128 + 31) / 63 * 0x010101;
    }
};
constexpr Shares c_shares;

}  // namespace

void widen(psyqo::GPU& gpu) {
    // Seven clocks for each pixel, around the same middle as the narrower modes.
    constexpr uint32_t c_middle = 0x260 + 1280, c_half = c_width * 7 / 2;
    psyqo::Hardware::GPU::Ctrl = 0x06000000 | (c_middle - c_half) | ((c_middle + c_half) << 12);
}

// Room for some words in one of the lists.
PICTURE_CODE uint32_t* Renderer::reserve(unsigned list, unsigned words) {
    List& l = m_lists[m_gpu.getParity()][list];
    Node* const nodes = m_buffers[m_gpu.getParity()];
    if (l.last < 0 || nodes[l.last].count + words > c_nodeWords) {
        if (m_node == m_nodeLimit) return nullptr;
        if (l.last < 0) {
            l.first = m_node;
        } else {
            nodes[l.last].next = m_node;
        }
        l.last = m_node++;
        nodes[l.last].count = 0;
        nodes[l.last].next = -1;
    }
    Node& node = nodes[l.last];
    uint32_t* const p = node.words + node.count;
    node.count += words;
    return p;
}

void Renderer::begin() {
    m_nodeLimit = c_nodes;
    m_pieceTop = reinterpret_cast<uint32_t*>(m_buffers[m_gpu.getParity()] + c_nodes);
    m_firstPiece = m_lastPiece = nullptr;
    stats = {};
    m_same = m_resend = false;
    m_clut[0] = m_clut[1] = 0;
    m_clutVersion[0] = m_clutVersion[1] = 0xffffffff;
    m_started = m_hasCursor = false;
#ifdef STATS
    s_parts = stats.parts;
    change(Part::Tables);
#endif
}

void Renderer::startLists() {
    m_started = true;
    m_missing = false;
    m_node = 0;
    for (int i = 0; i < 2; i++) {
        m_nextRow[i] = m_base[i];
        m_used[i] = false;
    }
    for (auto& l : m_lists[m_gpu.getParity()]) l = {-1, -1, 0, nullptr};
    // psyqo clips to its own 368 columns.
    // The list is drawn after the next flip, into the other frame.
    const uint32_t top = m_gpu.getParity() ? 0 : 256;
    uint32_t* p = reserve(0, 3);
    p[0] = 0xe3000000 | (top << 10);
    p[1] = 0xe4000000 | ((top + c_height - 1) << 10) | (c_width - 1);
    p[2] = 0xe5000000 | (top << 11);
}

// If nothing changed, the lists for this frame can be sent once more.
bool Renderer::again(const Display& d) {
    m_same = !pixelsChanged(d);
    m_resend = m_same && m_settled[m_gpu.getParity()];
    return m_resend;
}

bool Renderer::pixelsChanged(const Display& d) const {
    if (m_missing) return true;
    for (int plane = 0; plane < 2; plane++) {
        for (int y = 0; y < c_height; y++) {
            const uint32_t start = d.start[plane][y];
            if (!start) continue;
            uint32_t from = start, to = start + c_width;
            const int slot = m_row[plane][y];
            const uint32_t shown = m_shown[plane][slot];
            if (shown >> 31) {
                // The first row of a run-length group has the count, up to eight.
                if ((shown >> 24 & 127) > 8) continue;
                from = shown & 0xffffff;
                to = m_end[plane][slot];
            } else if (start == Display::c_behind) {
                continue;
            }
            if (Guest::changed(from, to)) return true;
        }
    }
    return false;
}

#ifdef STATS
void Renderer::now(Part part) { change(part); }
#endif

void Renderer::end() {
#ifdef STATS
    change(Part::End);
#endif
    drain();
    if (!m_started && !m_resend) startLists();
    drawCursor();
    // Nobody looks at what is written to the lines in the other rows from here on.
    for (int i = 0; i < 2; i++) {
        if (m_used[i]) {
            for (uint8_t row = m_nextRow[i]; row != m_base[i]; row++) m_shown[i][row] = 0;
        } else if (!m_forgotten[i]) {
            for (auto& shown : m_shown[i]) shown = 0;
        }
        m_forgotten[i] = !m_used[i];
    }
    if (m_same) {
        m_settled[m_gpu.getParity()] = true;
    } else {
        m_settled[0] = m_settled[1] = false;
    }
    Node* const nodes = m_buffers[m_gpu.getParity()];
    // All linked here in one go, which is much quicker than one by one.
    Node *head = nullptr, *tail = nullptr;
    if (m_firstPiece) head = reinterpret_cast<Node*>(m_firstPiece);
    for (const auto& l : m_lists[m_gpu.getParity()]) {
        for (int n = l.first; n >= 0; n = nodes[n].next) {
            Node* const node = nodes + n;
            if (tail) {
                tail->head = tail->count << 24 | (reinterpret_cast<uintptr_t>(node) & 0xffffff);
            } else if (head) {
                *m_lastPiece = (*m_lastPiece & 0xff000000) | (reinterpret_cast<uintptr_t>(node) & 0xffffff);
            } else {
                head = node;
            }
            tail = node;
        }
    }
    m_gpu.chain(head, tail);
    // Four of them at once, in the memory that the program has.
    uint32_t* w = reinterpret_cast<uint32_t*>(&Guest::block(Guest::low & ~2047));
    uint32_t* const end = reinterpret_cast<uint32_t*>(&Guest::block(Guest::low + Guest::size - 1) + 1);
    for (; w < end; w += 4) w[0] = w[1] = w[2] = w[3] = 0;
#ifdef STATS
    change(Part::Count);
#endif
}

// Says "black box saved", four by six pixels a letter, twice as large, on black.
void Renderer::drawSign() {
    static const uint64_t c_rows[5] = {0xc846a0cea064aec0, 0xa8a8a0aaa08aa8a0, 0xc8e8c0ca404eaca0, 0xa8a8a0aaa02aa8a0, 0xcea6a0cea0ca4ec0};
    const auto box = [&](uint32_t color, int x, int y, int width, int height) {
        uint32_t* const w = reserve(c_cursor, 3);
        if (!w) return;
        w[0] = color;
        w[1] = y << 16 | x;
        w[2] = height << 16 | width;
    };
    box(0x60000000, 20, 14, 126, 18);
    for (int y = 0; y < 5; y++) {
        for (int x = 0; x < 64;) {
            const int first = x;
            while (x < 64 && (c_rows[y] >> (63 - x) & 1)) x++;
            if (x > first) box(0x6000ffff, 24 + first * 2, 18 + y * 2, (x - first) * 2, 2);
            x++;
        }
    }
}

void Renderer::drawCursor() {
    const int parity = m_gpu.getParity();
    if (m_resend) {
        m_node = m_keptNodes[parity];
    } else {
        m_keptNodes[parity] = m_node;
    }
    m_lists[parity][c_cursor] = {-1, -1, 0, nullptr};
    if (sign) drawSign();
    if (!m_hasCursor) return;
    const Display::Cursor& c = m_cursor;
    const uint32_t level = (c.color & 8) ? 255 : 128;
    const uint32_t color = 0x60000000 | ((c.color & 4) ? level : 0) | ((c.color & 2) ? level << 8 : 0) | ((c.color & 1) ? level << 16 : 0);
    const auto pixels = [&c](int y) {
        const uint32_t row = c.rows[y];
        if (!c.fine) return row;
        // Two of them are one here.
        uint32_t r = 0;
        for (int i = 0; i < 16; i++) r |= (row >> (15 - i) & 1) << (15 - ((i + (c.x & 1)) >> 1));
        return r;
    };
    for (int y = 0, rows; y < 16; y += rows) {
        const uint32_t row = pixels(y);
        for (rows = 1; y + rows < 16 && pixels(y + rows) == row; rows++) {}
        for (int x = 0; x < 16;) {
            if (!(row >> (15 - x) & 1)) {
                x++;
                continue;
            }
            const int first = x;
            while (x < 16 && (row >> (15 - x) & 1)) x++;
            uint32_t* const w = reserve(c_cursor, 3);
            if (!w) return;
            w[0] = color;
            w[1] = uint32_t(c.y + y) << 16 | (((c.x >> 1) + first) & 0xffff);
            w[2] = rows << 16 | (x - first);
        }
    }
}

// Where the next `rows` rows go, from row y of the texture, for `width` pixels from x on.
// They join the ones before them if they are right below, as every transfer costs extra. Both
// planes have a group of their own that is still open.
uint32_t* Renderer::room(int plane, int y, int rows, bool direct, int x, int width) {
    const int limit = direct ? c_directRows : c_groupWords * 4 / width;
    int n = m_open[plane];
    if (n >= 0) {
        const Group& g = m_groups[n];
        if (g.direct != direct || g.x != x || g.width != width || g.y + g.rows != y || g.rows + rows > limit) {
            close(plane);
            n = -1;
        }
    }
    if (n < 0) {
        n = 0;
        while (n < c_groups && m_groups[n].busy) n++;
        if (n == c_groups) {
            const uint16_t before = COUNTERS[1].value;
            for (n = 0; m_groups[n].busy;) {
                if (++n == c_groups) {
                    start();
                    n = 0;
                }
            }
            stats.waiting += (uint16_t)(COUNTERS[1].value - before);
        }
        Group& g = m_groups[n];
        g.plane = plane;
        g.y = y;
        g.rows = 0;
        g.x = x;
        g.width = width;
        g.direct = direct;
        g.busy = true;
        m_open[plane] = n;
    }
    uint32_t* const at = s_rows[n] + m_groups[n].rows * width / 4;
    m_groups[n].rows += rows;
    stats.rows += rows;
    stats.words += rows * width / 4;
    return at;
}

void Renderer::close(int plane) {
    if (m_open[plane] < 0) return;
    m_queue[m_in % c_groups] = m_open[plane];
    m_open[plane] = -1;
    m_in = m_in + 1;
    start();
}

// Sends one group, and the interrupt at its end sends the next one.
void Renderer::send() {
    const unsigned n = m_queue[m_out % c_groups];
    const Group& g = m_groups[n];
    // The GPU sets bit 15 of the direct ones, or black would be a hole.
    m_gpu.waitReady();
    m_gpu.sendRaw(0xe6000000 | g.direct);
    const int x = m_right ? c_rightX[g.plane] : c_textureX[g.plane] + g.x / 2, y = m_right ? g.plane * 256 + g.y : g.y;
    m_gpu.uploadToVRAM(
        reinterpret_cast<uint16_t*>(s_rows[n] + (m_right ? c_directRows * c_width / 4 : 0)),
        {.pos = {{.x = int16_t(x), .y = int16_t(y)}}, .size = {{.w = int16_t(g.width / 2), .h = g.rows}}},
        [this]() {
            Group& sent = m_groups[m_queue[m_out % c_groups]];
            m_right = sent.direct && !m_right;
            if (m_right) {
                send();
                return;
            }
            sent.busy = false;
            m_out = m_out + 1;
            if (m_out != m_in) {
                send();
            } else {
                m_sending = false;
            }
        },
        psyqo::DMA::FROM_ISR);
}

void Renderer::start() {
    if (m_sending || m_out == m_in || m_gpu.isChainTransferring()) return;
    // The GPU may still be drawing from the texture. Don't wait for it here.
    constexpr uint32_t c_ready = 0x14000000;
    if ((psyqo::Hardware::GPU::Ctrl & c_ready) != c_ready) return;
    m_sending = true;
    send();
}

void Renderer::drain() {
    close(0);
    close(1);
    if (!m_sending && m_out == m_in) return;
    Timed timed(Part::Wait);
    const uint16_t before = COUNTERS[1].value;
    while (m_sending || m_out != m_in) start();
    m_gpu.waitReady();
    stats.waiting += (uint16_t)(COUNTERS[1].value - before);
    m_gpu.sendRaw(0xe6000000);
}

namespace {

// Pixel hold, V.5.11.1.1 of the Green Book: every one of them stays for so many. A color
// is held here as its number, which looks the same.
void hold(uint8_t* row, unsigned pixels) {
    if (pixels < 2) return;
    uint8_t* const last = row + c_width;
    if (pixels == 2) {
        for (; row < last; row += 2) row[1] = row[0];
        return;
    }
    // By words, which can go up to three pixels too far. Those are written again by the
    // next ones, and the first of them has been read by then.
    for (uint32_t v = *row; row < last;) {
        uint8_t* const end = row + pixels < last ? row + pixels : last;
        const uint32_t next = end < last ? *end : 0;
        for (; uintptr_t(row) & 3; row++) *row = v;
        const uint32_t four = v * 0x01010101;
        for (; row < end; row += 4) *reinterpret_cast<uint32_t*>(row) = four;
        row = end;
        v = next;
    }
}

}  // namespace

namespace {

// Pixel repeat, V.5.11.1.2: the first pixels of a row, each so many times.
void repeat(uint8_t* row, unsigned times) {
    if (times < 2) return;
    const uint8_t* from = row + c_width / times;
    uint8_t* to = row + c_width;
    if (times == 2) {
        while (to > row) {
            to -= 2;
            *reinterpret_cast<uint16_t*>(to) = *--from * 0x0101;
        }
        return;
    }
    while (to > row) {
        const uint32_t v = *--from * 0x01010101;
        for (unsigned i = 0; i < times; i += 4) {
            to -= 4;
            *reinterpret_cast<uint32_t*>(to) = v;
        }
    }
}

}  // namespace

// In m_shown, for run-length lines that were not there.
constexpr uint32_t c_blank = 0xff000000;

PICTURE_CODE void Renderer::unpackRows(const Display& d, int plane, int first, int last) {
    const uint32_t limit = Guest::low + Guest::size;
    uint32_t* const shown = m_shown[plane];
    uint32_t at = m_behind[plane];
    for (int y = first, count; y <= last; y += count) {
        count = 1;
        // `at` is behind it then, as it was behind the line above.
        if (repeated(d, plane, first, y)) continue;
        if (d.start[plane][y] != Display::c_behind) at = d.start[plane][y];
        const int slot = m_row[plane][y];
        for (count = 1; count < 8 && y + count <= last && slot + count < c_rows && d.start[plane][y + count] == Display::c_behind;) count++;
        for (int i = 1; i < count; i++) m_row[plane][y + i] = slot + i;
        m_nextRow[plane] = slot + count;
        // Lines that are not there are black, once.
        const auto blank = [&](uint8_t* to) {
            m_missing = true;
            for (uint32_t* w = reinterpret_cast<uint32_t*>(to), *const end = w + count * c_width / 4; w < end;) *w++ = 0;
            for (int i = 0; i < count; i++) {
                shown[slot + i] = c_blank;
                m_column[plane][slot + i] = 0;
            }
        };
        if (!Guest::ok(at)) {
            at = 0;
            m_missing = true;
            bool black = true;
            for (int i = 0; i < count; i++) black = black && shown[slot + i] == c_blank;
            if (!black) blank(reinterpret_cast<uint8_t*>(room(plane, slot, count, false)));
            continue;
        }
        const uint32_t group = 0x80000000 | at;
        bool same = shown[slot] == (group | count << 24);
        for (int i = 1; same && i < count; i++) same = shown[slot + i] == (group | (8 + i) << 24);
        if (same && !Guest::changed(at, m_end[plane][slot]) && m_hold[plane][slot] == (d.plane[plane].hold | 1 << 8)) {
            at = m_end[plane][slot];
            continue;
        }
        uint8_t* const to = reinterpret_cast<uint8_t*>(room(plane, slot, count, false));
        {
            Timed timed(Part::Unpack);
            at = cdi::unpackRuns(at, to, c_width, count, cdi::runsLimit(at, c_width, count, limit));
        }
        if (!at) {
            blank(to);
            continue;
        }
        for (int i = 0; i < count; i++) {
            if (d.plane[plane].hold > 1) hold(to + i * c_width, d.plane[plane].hold);
            m_hold[plane][slot + i] = d.plane[plane].hold | 1 << 8;
            m_column[plane][slot + i] = 0;
        }
        m_end[plane][slot] = at;
        shown[slot] = group | count << 24;
        for (int i = 1; i < count; i++) shown[slot + i] = group | (8 + i) << 24;
    }
    m_behind[plane] = at;
}

namespace {

// What dyuvLine() needs: the factors, and a table in the scratchpad. The GTE
// makes red, green and blue from a vector of U << 6, (Y - 128) << 8 and V << 6, as
// five bits times 128, where 16 to 235 is 0 to 31. For the second pixel of a pair the
// vector has the sum of two U and of two V, so those factors are halves.
constexpr int32_t whole(double v) { return int32_t(v < 0 ? v - .5 : v + .5); }
constexpr uint32_t two(int32_t low, int32_t high) { return uint32_t(low & 0xffff) | uint32_t(high) << 16; }

struct Factors {
    static constexpr double c_scale = 31 * 128 / 219.;
    // V.4.4.2.2 of the Green Book.
    static constexpr double c_redV = 1.371, c_blueU = 1.733;
    static constexpr double c_greenU = -0.114 * c_blueU / 0.587, c_greenV = -0.299 * c_redV / 0.587;
    static constexpr int32_t c_y = whole(16 * c_scale);
    static constexpr int32_t chroma(double f, int parts) { return whole(64 * c_scale * f / parts); }
    // Takes the middle out of U and V, and 16 out of Y. The half is for rounding.
    static constexpr int32_t add(double f) { return whole((128 - 16 - 128 * f) * c_scale + 64); }
};

alignas(4) uint32_t s_saved[256];

void beginDyuv() {
    using namespace psyqo::GTE;
    typedef Factors F;
    write<Register::R11R12, Unsafe>(two(0, F::c_y));
    write<Register::R13R21, Unsafe>(two(F::chroma(F::c_redV, 1), F::chroma(F::c_greenU, 1)));
    write<Register::R22R23, Unsafe>(two(F::c_y, F::chroma(F::c_greenV, 1)));
    write<Register::R31R32, Unsafe>(two(F::chroma(F::c_blueU, 1), F::c_y));
    write<Register::R33, Unsafe>(0);
    write<Register::L11L12, Unsafe>(two(0, F::c_y));
    write<Register::L13L21, Unsafe>(two(F::chroma(F::c_redV, 2), F::chroma(F::c_greenU, 2)));
    write<Register::L22L23, Unsafe>(two(F::c_y, F::chroma(F::c_greenV, 2)));
    write<Register::L31L32, Unsafe>(two(F::chroma(F::c_blueU, 2), F::c_y));
    write<Register::L33, Unsafe>(0);
    write<Register::TRX, Unsafe>(F::add(F::c_redV));
    write<Register::TRY, Unsafe>(F::add(F::c_greenU + F::c_greenV));
    write<Register::TRZ, Safe>(F::add(F::c_blueU));
    // The registers of the program are in the scratchpad.
    uint32_t* const table = reinterpret_cast<uint32_t*>(0x1f800000);
    for (int i = 0; i < 256; i++) {
        s_saved[i] = table[i];
        table[i] = uint32_t(cdi::c_dyuvSteps[i & 15]) << 24 | cdi::c_dyuvSteps[i >> 4] << 6;
    }
}

void endDyuv() {
    uint32_t* const table = reinterpret_cast<uint32_t*>(0x1f800000);
    for (int i = 0; i < 256; i++) table[i] = s_saved[i];
}

}  // namespace

// Most fields change few rows or none. Goes over the ones from `first` on that the texture
// already has, and returns the first line that needs a closer look.
PICTURE_CODE int Renderer::unchanged(const Display& d, int plane, int first, int last) {
    const int slot = m_nextRow[plane];
    if (last > first + c_rows - 1 - slot) last = first + c_rows - 1 - slot;
    const uint32_t *start = d.start[plane] + first, *shown = m_shown[plane] + slot, *end = m_end[plane] + slot;
    const uint32_t yuv = d.plane[plane].yuv;
    const uint16_t* held = m_hold[plane] + slot;
    const unsigned hold = d.plane[plane].hold | 1 << 8;
    uint8_t* row = m_row[plane] + first;
    uint32_t before = 0;
    int y = first, next = slot;
    for (; y <= last; y++) {
        const uint32_t from = *start++;
        if ((from | 0x40000000) != *shown++ || from == before || *held++ != hold || *end++ != yuv) break;
        if (Guest::changed(from, from + c_width)) break;
        before = from;
        *row++ = next++;
    }
    if (y > first) m_used[plane] = true;
    m_nextRow[plane] = next;
    return y;
}

void Renderer::decodeRows(const Display& d, int plane, int first, int last) {
    const uint32_t yuv = d.plane[plane].yuv;
    bool begun = false;
    const int from = unchanged(d, plane, first, last);
    for (int y = from; y <= last; y++) {
        if (repeated(d, plane, first, y)) continue;
        const int slot = m_row[plane][y];
        const uint32_t from = d.start[plane][y], shown = 0x40000000 | from;
        const bool same = shown == m_shown[plane][slot] && yuv == m_end[plane][slot] &&
                          m_hold[plane][slot] == (d.plane[plane].hold | 1 << 8) && !Guest::changed(from, from + c_width);
        m_shown[plane][slot] = shown;
        m_end[plane][slot] = yuv;
        m_column[plane][slot] = 0;
        if (same || (from & 1) || !Guest::ok(from) || !Guest::ok(from + c_width + 4)) continue;
        if (!begun) {
            begun = true;
            beginDyuv();
        }
        Timed timed(Part::Unpack);
        uint16_t* const left = reinterpret_cast<uint16_t*>(room(plane, slot, 1, true));
        constexpr unsigned c_half = c_width / 2, c_apart = c_half * (c_directRows - 1);
        uint16_t* const right = left + c_half + c_apart;
        // The rows above end there.
        const uint16_t keepLeft = left[-1], keepRight = right[-1];
        cdi::dyuvLine(from, left, c_apart * 2, yuv);
        left[c_half - 1] = right[-1];
        right[-1] = keepRight;
        left[-1] = keepLeft;
        m_hold[plane][slot] = d.plane[plane].hold | 1 << 8;
        if (const unsigned hold = d.plane[plane].hold; hold > 1) {
            auto at = [&](unsigned x) -> uint16_t& { return x < c_half ? left[x] : right[x - c_half]; };
            for (unsigned x = 0; x < c_width; x++) {
                if (x % hold) at(x) = at(x - 1);
            }
        }
    }
    if (begun) endDyuv();
}

// For lines that nobody sees, but the ones below them may start at their end.
void Renderer::skipRows(const Display& d, int plane, int first, int last) {
    uint32_t at = m_behind[plane];
    for (int y = first; y <= last; y++) {
        if (d.start[plane][y] != Display::c_behind) at = d.start[plane][y];
        at = Guest::ok(at) ? cdi::skipRuns(at, c_width, 1, cdi::runsLimit(at, c_width, 1, Guest::low + Guest::size)) : 0;
    }
    m_behind[plane] = at;
}

namespace {

// Copies pixels into a texture. The words of the program are in our byte order, so the two
// pixels of each one have to change places. Main memory is only read in whole words, and four
// at once, as a load waits until the stores before it are done.
template <bool half, bool odd>
inline void copyWords(uint32_t* to, uint32_t from, unsigned words) {
    const uint32_t* in = reinterpret_cast<const uint32_t*>(Guest::host(from & ~3));
    constexpr uint32_t c_low = 0x00ff00ff;
    constexpr bool c_plain = !half && !odd;
    auto turn = [](uint32_t now, uint32_t next) {
        if (c_plain) return (now & c_low) << 8 | (now >> 8 & c_low);
        // The first pixel is the lowest byte of the upper half.
        if (half && odd) return (now >> 16 & 0xff) | (next & 0xff00ff00) | (next & 0xff) << 16;
        if (odd) return (now & c_low) | (now >> 16 & 0xff00) | (next & 0xff00) << 16;
        const uint32_t v = now >> 16 | next << 16;
        return (v & c_low) << 8 | (v >> 8 & c_low);
    };
    uint32_t last = c_plain ? 0 : *in++;
    for (uint32_t* const end = to + (words & ~3); to < end; to += 4) {
        uint32_t a = in[0], b = in[1], c = in[2], d = in[3];
        asm volatile("" : "+r"(a), "+r"(b), "+r"(c), "+r"(d));
        in += 4;
        if (c_plain) {
            a = turn(a, 0);
            b = turn(b, 0);
            c = turn(c, 0);
            d = turn(d, 0);
        } else {
            const uint32_t first = turn(last, a), next = d;
            a = turn(a, b);
            b = turn(b, c);
            d = turn(c, d);
            c = b;
            b = a;
            a = first;
            last = next;
        }
        asm volatile("" : "+r"(a), "+r"(b), "+r"(c), "+r"(d));
        to[0] = a;
        to[1] = b;
        to[2] = c;
        to[3] = d;
    }
    for (uint32_t* const end = to + (words & 3); to < end; to++) {
        const uint32_t v = *in++;
        *to = c_plain ? turn(v, 0) : turn(last, v);
        last = v;
    }
}

PICTURE_CODE void copyPixels(uint32_t* to, uint32_t from, unsigned words) {
    switch (from & 3) {
        case 0:
            return copyWords<false, false>(to, from, words);
        case 1:
            return copyWords<false, true>(to, from, words);
        case 2:
            return copyWords<true, false>(to, from, words);
        default:
            return copyWords<true, true>(to, from, words);
    }
}

// Whether a line is all in the program's memory.
inline bool visible(uint32_t start) { return Guest::ok(start) && Guest::ok(start + c_width); }

struct __attribute__((packed, may_alias)) Unaligned {
    uint32_t word;
};

}  // namespace

// Copies `width` pixels for each of these lines, the ones that are `offset` behind their
// start, to column x of the rows from `row` on.
PICTURE_CODE void Renderer::copyRun(int plane, int row, const uint32_t* starts, int rows, int offset, int x, int width) {
    const unsigned words = width / 4;
    stats.pieces++;
    // A node has a head and up to 14 words, which the GPU takes in one go. The first one has the
    // three of the command.
    constexpr unsigned c_most = 14;
    if (words <= c_most) {
        const unsigned each = c_most / words, nodes = (rows + each - 1) / each;
        const unsigned need = 4 + nodes + rows * words;
        uint32_t* to = m_pieceTop - need;
        const Node* const nodesHere = m_buffers[m_gpu.getParity()];
        if (to >= reinterpret_cast<const uint32_t*>(nodesHere + (m_started ? m_node : 0) + c_keptNodes)) {
            stats.rows += rows;
            stats.words += rows * words;
            m_pieceTop = to;
            m_nodeLimit = (reinterpret_cast<uintptr_t>(to) - reinterpret_cast<uintptr_t>(nodesHere)) / sizeof(Node);
            auto next = [](const uint32_t* at) { return reinterpret_cast<uintptr_t>(at) & 0xffffff; };
            if (m_lastPiece) {
                *m_lastPiece = (*m_lastPiece & 0xff000000) | next(to);
            } else {
                m_firstPiece = to;
            }
            to[0] = 3 << 24 | next(to + 4);
            to[1] = 0xa0000000;
            to[2] = row << 16 | (c_textureX[plane] + x / 2);
            to[3] = rows << 16 | width / 2;
            to += 4;
            while (rows) {
                const unsigned n = unsigned(rows) < each ? rows : each, count = n * words;
                m_lastPiece = to;
                to[0] = count << 24 | next(to + 1 + count);
                to++;
                for (const uint32_t* const end = starts + n; starts < end; to += words) copyPixels(to, *starts++ + offset, words);
                rows -= n;
            }
            return;
        }
    }
    while (rows) {
        const int most = c_groupWords / words, n = rows < most ? rows : most;
        uint32_t* to = room(plane, row, n, false, x, width);
        for (const uint32_t* const end = starts + n; starts < end; to += words) copyPixels(to, *starts++ + offset, words);
        row += n;
        rows -= n;
    }
}

// When a picture moves up or down, its lines are found in rows further down or up.
void Renderer::findBase(int plane, uint32_t start) {
    auto distance = [&](uint8_t row) -> uint32_t {
        const uint32_t shown = m_shown[plane][row];
        if (!shown || shown >> 30 || m_hold[plane][row] != 0x0101) return c_width;
        return shown > start ? shown - start : start - shown;
    };
    const uint8_t base = m_base[plane];
    uint32_t best = distance(base);
    for (int i = 1; best && i <= 32; i++) {
        for (const uint8_t row : {uint8_t(base + i), uint8_t(base - i)}) {
            if (const uint32_t d = distance(row); d < best) {
                best = d;
                m_base[plane] = row;
            }
        }
    }
    m_nextRow[plane] = m_base[plane];
}

// Plain lines.
void Renderer::copyRows(const Display& d, int plane, int first, int last) {
    if (d.plane[plane].hold > 1 || d.plane[plane].repeat > 1) {
        copyCoarseRows(d, plane, first, last);
        return;
    }
    Timed timed(Part::Moved);
    if (!m_used[plane]) findBase(plane, d.start[plane][first]);
    // First what has come into sight.
    uint32_t fresh[c_rows / 32] = {};
    const uint32_t* const starts = d.start[plane];
    uint8_t* const rowOf = m_row[plane];
    uint16_t* const holds = m_hold[plane];
    uint16_t* const columns = m_column[plane];
    uint32_t* const shown = m_shown[plane];
    int before = -1;
    auto check = [&](int column) {
        if (before >= 0 && column != before) m_repeats = true;
        before = column;
    };
    for (int y = first; y <= last; y++) {
        // Mostly nothing has moved.
        if (y > first) {
            unsigned row = m_nextRow[plane];
            for (uint32_t above = starts[y - 1]; y <= last && row < c_rows; y++, row++) {
                const uint32_t start = starts[y];
                if (start != shown[row] || start == above || columns[row] != before || holds[row] != 0x0101) break;
                rowOf[y] = row;
                above = start;
            }
            m_nextRow[plane] = row;
            if (y > last) break;
        }
        if (repeated(d, plane, first, y)) continue;
        const int row = rowOf[y];
        const uint32_t start = starts[y];
        int column = columns[row];
        if (holds[row] == 0x0101) {
            const int by = start - shown[row];
            if (!by) {
                check(column);
                continue;
            }
            if (shown[row] && !(shown[row] >> 30) && by > -c_width && by < c_width && visible(start)) {
                // The lines below mostly move by as much.
                const int old = column;
                int rows = 1;
                column = (column + by) & (c_ring - 1);
                shown[row] = start;
                columns[row] = column;
                check(column);
                for (; y + rows <= last && row + rows < c_rows; rows++) {
                    const uint32_t next = starts[y + rows];
                    const int at = row + rows;
                    if (next - shown[at] != uint32_t(by) || !shown[at] || columns[at] != old || holds[at] != 0x0101) break;
                    if (next == starts[y + rows - 1] || !visible(next)) break;
                    shown[at] = next;
                    columns[at] = column;
                    rowOf[y + rows] = at;
                }
                m_nextRow[plane] = row + rows;
                // Always whole words. The pixels too many are ones that are there already,
                // or that nobody sees.
                int x = (by > 0 ? column + c_width - by : column) & ~3;
                const int end = (by > 0 ? column + c_width + 3 : column - by + 3) & ~3;
                while (x < end) {
                    // The columns before the first one are behind the end of the ring.
                    const int right = x < c_ring && end > c_ring ? c_ring : end;
                    const int around = x < c_ring ? 0 : c_ring;
                    copyRun(plane, row, starts + y, rows, x - column, x - around, right - x);
                    x = right;
                }
                y += rows - 1;
                continue;
            }
        }
        fresh[row / 32] |= 1u << (row & 31);
        shown[row] = start;
        holds[row] = 0x0101;
        columns[row] = 0;
        check(0);
        if (visible(start)) copyRun(plane, row, starts + y, 1, 0, 0, c_width);
    }
    // Then what the program wrote to, in columns of 32 pixels, so that what is changed in
    // neighboring rows goes there together. One bit for each column.
    timed.now(Part::Look);
    uint16_t changed[c_height + 1];
    unsigned any = 0;
    uint32_t above = 0;
    for (int y = first; y <= last; y++) {
        const uint32_t start = starts[y];
        changed[y] = 0;
        if (start == above) continue;
        above = start;
        // From two bytes earlier, as translated code marks a long only where it starts.
        constexpr unsigned c_shift = Guest::c_blockShift;
        const uint32_t a = (start - 2) >> c_shift, b = (start + c_width - 1) >> c_shift;
        const uint8_t* const written = &Guest::block(start - 2);
        const int count = b - a;
        static_assert(c_width / Guest::c_blockSize == 6);  // so seven or eight of them
        const Unaligned* const four = reinterpret_cast<const Unaligned*>(written);
        if (!(four[0].word | (count < 7 ? four[1].word & 0xffffff : four[1].word))) continue;
        const int row = rowOf[y], column = columns[row];
        if ((fresh[row / 32] >> (row & 31) & 1) || !visible(start)) continue;
        unsigned bits = 0;
        for (int i = 0; i <= count; i++) {
            if (!written[i]) continue;
            int left = ((a + i) << c_shift) - start, right = ((a + i + 1) << c_shift) + 1 - start;
            if (left < 0) left = 0;
            if (right >= c_width) right = c_width - 1;
            for (int n = (column + left) / c_tile; n <= (column + right) / c_tile; n++) bits |= 1 << (n & (c_ring / c_tile - 1));
        }
        changed[y] = bits;
        any |= bits;
    }
    changed[last + 1] = 0;
    timed.now(Part::Tiles);
    for (int bit = 1, x = 0; x < c_ring; bit <<= 1, x += c_tile) {
        if (!(any & bit)) continue;
        for (int y = first; y <= last;) {
            if (!(changed[y] & bit)) {
                y++;
                continue;
            }
            const int row = rowOf[y], column = columns[row];
            int rows = 1;
            while ((changed[y + rows] & bit) && row + rows == rowOf[y + rows] && columns[row + rows] == column) rows++;
            // The ones before the first column are behind the end of the ring. There is a gap of
            // more than one between the last and the first one.
            copyRun(plane, row, starts + y, rows, x - column + (x + c_tile <= column ? c_ring : 0), x, c_tile);
            y += rows;
        }
    }
}

// Lines that are held or repeated: always whole.
void Renderer::copyCoarseRows(const Display& d, int plane, int first, int last) {
    const unsigned held = d.plane[plane].hold | d.plane[plane].repeat << 8;
    for (int y = first; y <= last; y++) {
        if (repeated(d, plane, first, y)) continue;
        const int slot = m_row[plane][y];
        const uint32_t from = d.start[plane][y];
        if (from == m_shown[plane][slot] && held == m_hold[plane][slot] && !Guest::changed(from, from + c_width)) continue;
        m_shown[plane][slot] = from;
        m_hold[plane][slot] = held;
        m_column[plane][slot] = 0;
        if (!Guest::ok(from) || !Guest::ok(from + c_width)) continue;
        uint32_t* const to = room(plane, slot, 1, false);
        copyPixels(to, from, c_width / 4);
        repeat(reinterpret_cast<uint8_t*>(to), held >> 8);
        hold(reinterpret_cast<uint8_t*>(to), held & 255);
    }
}

// Returns the CLUT field of a primitive for the current colors.
// With `unmasked` they don't have bit 15, which is the mask in drawMasked().
uint32_t Renderer::clut(const Display& d, int plane, bool unmasked) {
    const uint32_t version = d.version << 1 | unmasked;
    const Display::Plane& p = d.plane[plane];
    const uint32_t base = m_gpu.getParity() ? c_cluts : 0;
    const bool pairs = p.coding == Display::Clut4;
    const int count = pairs || p.coding == Display::Clut8 ? 256 : 128;
    // Behind the 128 colors of plane B are right halves of DYUV lines. If it has 256
    // they go to plane A's place, from the other end.
    const bool shared = plane && count == 256;
    const int x = shared ? c_clutX : c_clutX + plane * 256;
    auto row = [&](unsigned n) { return 256 + base + (shared ? c_cluts - 1 - n : n); };
    uint32_t& kept = m_clutKept[m_gpu.getParity()][plane];
    if (m_clut[plane] == 0 && kept == version) {
        // Still there from two frames ago.
        m_clutVersion[plane] = version;
        m_clut[plane] = 1;
    }
    if (m_clutVersion[plane] != version && m_clut[plane] < c_cluts) {
        Timed timed(Part::Colors);
#ifdef STATS
        stats.colors++;
#endif
        m_clutVersion[plane] = version;
        if (m_clut[plane] == 0) kept = version;
        const int first = p.coding == Display::Clut8 ? 0 : p.coding == Display::Clut7Dual ? d.upperBanks * 128 : plane * 128;
        const uint32_t care = ~p.mask & 0xfcfcfc;
        auto hole = [&](uint32_t c) { return Display::keyed(p.transparency, ((c ^ p.key) & care) == 0); };
        const uint32_t mask = unmasked ? 0 : 0x8000;
        auto color = [mask](uint32_t c) {
            const uint32_t five = c_levels.five[(c >> 16) & 255] | c_levels.five[(c >> 8) & 255] << 5 | c_levels.five[c & 255] << 10;
            return five ? five | mask : mask ? mask : 1;  // zero would be a hole
        };
        if (pairs) {
            // A byte is two pixels of half the width, and the screen here has only one
            // for them: the mean of both, or the one that is not a hole.
            for (int i = 0; i < 256; i++) {
                const uint32_t a = d.clut[first + (i >> 4)], b = d.clut[first + (i & 15)];
                const bool noA = hole(a), noB = hole(b);
                s_clut[i] = noA ? noB ? 0 : color(b) : noB ? color(a) : color((a & b) + (((a ^ b) & 0xfefefe) >> 1));
            }
        } else {
            for (int i = 0; i < count; i++) {
                const uint32_t c = d.clut[first + i];
                s_clut[i] = hole(c) ? 0 : color(c);
            }
        }
        timed.now(Part::Wait);
        drain();
        m_gpu.waitChainIdle();
        m_gpu.uploadToVRAM(s_clut, {.pos = {{.x = int16_t(x), .y = int16_t(row(m_clut[plane]))}},
                                    .size = {{.w = int16_t(count), .h = 1}}});
        m_clut[plane]++;
    }
    return row(m_clut[plane] - 1) << 6 | x >> 4;
}

bool Renderer::repeated(const Display& d, int plane, int first, int y) {
    const uint32_t start = d.start[plane][y];
    if (y > first && start != Display::c_behind && start == d.start[plane][y - 1]) {
        m_row[plane][y] = m_row[plane][y - 1];
        m_repeats = true;
        return true;
    }
    m_row[plane][y] = m_nextRow[plane]++;
    m_used[plane] = true;
    return false;
}

// Brings the texture up to date. Returns whether there is something to draw.
bool Renderer::prepare(const Display& d, int plane, int first, int last) {
    const Display::Plane& p = d.plane[plane];
    if (!d.start[plane][first]) return false;
    bool known = false;
    switch (p.coding) {
        case Display::Clut8:  // RGB in plane B
            known = !p.depth && p.runs != 2 && plane == 0;
            break;
        case Display::Clut7:
        case Display::Clut7Dual:
            known = !p.depth;
            break;
        case Display::Clut4:
            known = p.depth == 1;
            break;
        case Display::Dyuv:
            known = !p.depth && !p.runs;
            break;
        default:
            break;
    }
    const bool drawn = known && p.transparency;
    if (p.runs == 2) {
        if (drawn) {
            unpackRows(d, plane, first, last);
        } else {
            skipRows(d, plane, first, last);
        }
    } else if (drawn) {
        if (p.coding == Display::Dyuv) {
            decodeRows(d, plane, first, last);
        } else {
            copyRows(d, plane, first, last);
        }
    }
    return drawn;
}

// The columns from `left` to `right` of some lines.
PICTURE_CODE void Renderer::draw(const Layer& layer, int first, int last, int left, int right, int factor) {
    const uint32_t color = layer.color | c_shares.level[factor], rows = (last - first + 1) << 16;
    const int row = m_row[layer.plane][first];
    unsigned u = m_column[layer.plane][row] + left, half = 0;
    for (int x = left, end; x < right; u += end - x, x = end) {
        while (u >= layer.width) {
            u -= layer.width;
            half ^= 1;
        }
        end = x + layer.width - u;
        if (end > right) end = right;
        List& l = m_lists[m_gpu.getParity()][layer.list + half];
        if (l.mode != layer.texture[half]) {
            uint32_t* const w = reserve(layer.list + half, 1);
            if (!w) return;
            w[0] = l.mode = layer.texture[half];
            l.rectangle = nullptr;
        }
        const uint32_t position = first << 16 | x, width = end - x, source = layer.colors | row << 8 | u;
        // The one before it, only longer?
        uint32_t* w = l.rectangle;
        if (w && w[0] == color && w[1] + (w[3] & 0xffff0000) == position && (w[3] & 0xffff) == width &&
            w[2] + (w[3] >> 16 << 8) == source) {
            w[3] += rows;
            continue;
        }
        w = reserve(layer.list + half, 4);
        if (!w) return;
        w[0] = color;
        w[1] = position;
        w[2] = source;
        w[3] = rows | width;
        l.rectangle = w;
    }
}

// A full node of a list, and on to a new one.
bool Renderer::turn(Pen& pen) {
    if (pen.at) endNode(pen.list, pen.at);
    pen.at = newNode(pen.list);
    pen.end = pen.at + c_nodeWords;
    return pen.at;
}

PICTURE_CODE uint32_t* Renderer::newNode(unsigned list) {
    List& l = m_lists[m_gpu.getParity()][list];
    Node* const nodes = m_buffers[m_gpu.getParity()];
    if (m_node == m_nodeLimit) return nullptr;
    if (l.last < 0) {
        l.first = m_node;
    } else {
        nodes[l.last].next = m_node;
    }
    l.last = m_node++;
    nodes[l.last].count = 0;
    nodes[l.last].next = -1;
    return nodes[l.last].words;
}

PICTURE_CODE void Renderer::endNode(unsigned list, const uint32_t* end) {
    Node& node = m_buffers[m_gpu.getParity()][m_lists[m_gpu.getParity()][list].last];
    node.count = end - node.words;
}

// Whether a matte only takes parts of the front plane away, in many different lines.
// drawMasked() has half of the work for the CPU then, but more for the GPU, which has
// to draw some places twice. So it is for a picture that changes: one that stays is sent
// again without the CPU.
bool Renderer::canMask(const Display& d, int first, int last, int back, int front) const {
    const uint8_t how = d.plane[front].transparency;
#ifdef NOMASK
    return false;
#endif
    if (m_same || d.mix || d.twoMattes || d.matteSet[last] - d.matteSet[first] < 16) return false;
    if (how != 3 && how != 4 && how != 11 && how != 12) return false;
    // drawMasked() has its spans begin at column 0 of the texture.
    for (int y = first; y <= last; y++) {
        if (m_column[front][m_row[front][y]]) return false;
    }
    // The pixels of the one in the back must not have the mask bit, and DYUV ones do.
    const uint8_t behind = d.plane[back].transparency;
    return d.plane[back].coding != Display::Dyuv && (behind == 8 || behind == 1 || behind == 9) &&
           !(d.matteFactors >> back & 1);
}

// The planes as whole rectangles, with the mask bit of the GPU as a stencil. First the back
// one; then one span in each line for every hole of the front one, which changes no
// color and only sets the mask; then the parts of the front one that have another
// brightness, and last all of it. These two leave out what is masked, and mask
// themselves, as their own pixels have the bit.
PICTURE_CODE void Renderer::drawMasked(const Display& d, const Layer* layers, int first, int last) {
    const Layer& front = layers[1];
    const int base = d.plane[front.plane].factor;
    // The holes are all within this box, and nothing else of the back plane can be seen.
    int boxLeft = c_width, boxRight = 0, boxTop = -1, boxBottom = 0;
    Layer whole = front;
    whole.list = c_whole;
    draw(whole, first, last, 0, c_width, base);

    if (m_lists[m_gpu.getParity()][c_unmask].last < 0) {
        if (uint32_t* const w = reserve(c_unmask, 1)) *w = 0xe6000000;
    }
    // In the scratchpad too, behind the layers.
    struct Span {
        int16_t left, right, factor;
    };
    struct Work {
        Pen pens[3];
        Span spans[9];
    };
    Work& work = *reinterpret_cast<Work*>(0x1f800300);
    static_assert(sizeof(Work) <= 0x100);
    for (int i = 0; i < 3; i++) {
        work.pens[i] = {nullptr, nullptr, unsigned(c_holes + i)};
        if (!turn(work.pens[i])) return;
    }
    *work.pens[0].at++ = 0xe6000001;
    *work.pens[1].at++ = 0xe6000002;
    *work.pens[1].at++ = front.texture[0];
    *work.pens[2].at++ = front.texture[1];
    m_lists[m_gpu.getParity()][c_spans].mode = 0;
    m_lists[m_gpu.getParity()][c_spans + 1].mode = 0;

    const uint32_t flagBit = front.how == 4 || front.how == 12;
    const bool holeIf = front.how < 8;
    const int middle = int(front.width), plane = front.plane;
    const uint8_t* rowOf = m_row[plane] + first;
    const uint16_t* set = d.matteSet + first;
    for (int y = first; y <= last; y++) {
        const uint32_t line = y << 16;
        const uint32_t* command = d.matte[*set++];
        const uint32_t* const end = command + 8;
        Span* span = work.spans;
        int left = 0, factor = base;
        bool flag = false, joins = false;
        while (true) {
            const uint32_t m = command < end ? *command++ : 0, what = m >> 20;
            int x = (m & 1023) >> 1;
            // Without one more it goes on to the end of the line.
            const bool more = what && x >= left && x < c_width;
            if (!more) x = c_width;
            if (x > left) {
                if (flag == holeIf) {
                    Pen& p = work.pens[0];
                    if (p.at + 3 > p.end && !turn(p)) return;
                    p.at[0] = 0x62000000;
                    p.at[1] = line | left;
                    p.at[2] = 1 << 16 | (x - left);
                    p.at += 3;
                    if (left < boxLeft) boxLeft = left;
                    if (x > boxRight) boxRight = x;
                    if (boxTop < 0) boxTop = y;
                    boxBottom = y;
                } else if (factor == base) {
                    joins = false;
                } else if (joins && span[-1].factor == factor) {
                    span[-1].right = x;  // over a hole, which is masked
                } else {
                    *span++ = {int16_t(left), int16_t(x), int16_t(factor)};
                    joins = true;
                }
                left = x;
            }
            if (!more) break;
            if ((what & 8) && (m >> 16 & 1) == flagBit) flag = what & 1;
            if ((what & 4) && int(what >> 1 & 1) == plane) factor = m >> 10 & 63;
        }
        const uint32_t source = front.colors | *rowOf++ << 8;
        for (const Span* s = work.spans; s < span; s++) {
            const uint32_t color = front.color | c_shares.level[s->factor];
            for (int i = 0; i < 2; i++) {
                const int zero = i ? middle : 0;
                const int from = i && s->left < middle ? middle : s->left, to = i || s->right < middle ? s->right : middle;
                if (from >= to) continue;
                Pen& p = work.pens[1 + i];
                if (p.at + 4 > p.end && !turn(p)) return;
                p.at[0] = color;
                p.at[1] = line | from;
                p.at[2] = source | (from - zero);
                p.at[3] = 1 << 16 | (to - from);
                p.at += 4;
            }
        }
    }
    for (auto& p : work.pens) endNode(p.list, p.at);
    if (boxTop < 0) return;
    draw(layers[0], boxTop, boxBottom, boxLeft, boxRight, d.plane[layers[0].plane].factor);
}

PICTURE_CODE void Renderer::lines(const Display& d, int first, int last) {
    stats.runs++;
    Timed timed(Part::Draw);
    const uint32_t level = (d.backdrop & 8) ? 255 : 128;
    // A fill is much quicker than a rectangle, but takes places in video memory.
    const uint32_t color = 0x02000000 | ((d.backdrop & 4) ? level : 0) | ((d.backdrop & 2) ? level << 8 : 0) |
                           ((d.backdrop & 1) ? level << 16 : 0);
    const uint32_t rows = (last - first + 1) << 16;
    if (!m_started) startLists();
    List& backdrop = m_lists[m_gpu.getParity()][0];
    if (uint32_t* const w = backdrop.rectangle; w && w[0] == color) {
        w[2] += rows;
    } else if (uint32_t* const w = reserve(0, 3)) {
        w[0] = color;
        w[1] = (first + (m_gpu.getParity() ? 0 : 256)) << 16;
        w[2] = rows | c_width;
        backdrop.rectangle = w;
    }
    // In the scratchpad, behind the registers of the program. decodeRows() needs all of it,
    // but only before these have something in them.
    struct Work {
        Layer layers[2];
        Display::Part parts[Display::c_maxParts];
    };
    Work& work = *reinterpret_cast<Work*>(0x1f800200);
    static_assert(sizeof(Work) <= 0x200);
    m_repeats = false;
    Layer now[2];
    int count = 0;
    bool ready[2];
    for (int i = 0; i < 2; i++) {
        const int plane = (i == 0) == d.frontB ? 0 : 1;
        ready[i] = prepare(d, plane, first, last);
    }
    const bool masked = ready[0] && ready[1] && canMask(d, first, last, d.frontB ? 0 : 1, d.frontB ? 1 : 0);
    for (int i = 0; i < 2; i++) {
        const int plane = (i == 0) == d.frontB ? 0 : 1;
        if (!ready[i]) continue;
        Layer& l = now[count++];
        const bool dyuv = d.plane[plane].coding == Display::Dyuv;
        l.plane = plane;
        l.how = d.plane[plane].transparency;
        l.list = i ? c_front : c_back;
        l.color = 0x64000000 | (i && d.mix ? 0x02000000 : 0);
        l.colors = dyuv ? 0 : clut(d, plane, masked && !i) << 16;
        // Blending adds. Texture coordinates end at 255, and the halves of a DYUV line are apart.
        const uint32_t mode = 0xe1000400 | 1 << 5 | (dyuv ? 2 : 1) << 7;
        const uint32_t page = c_textureX[plane] / 64;
        l.width = dyuv ? c_width / 2 : c_ring / 2;
        l.texture[0] = mode | page;
        l.texture[1] = mode | (dyuv ? c_rightX[plane] / 64 | plane << 4 : page + 2);
    }
    if (!count) return;
    for (int i = 0; i < count; i++) work.layers[i] = now[i];
    if (masked) {
        drawMasked(d, work.layers, first, last);
        return;
    }
    Display::Part* const parts = work.parts;
    // Mattes can be different in every line, so what is above is not done again for them.
    for (int y = first, end; y <= last; y = end + 1) {
        const uint16_t set = d.matteSet[y];
        auto follows = [&](int next) {
            if (d.matteSet[next] != set) return false;
            if (!m_repeats) return true;
            for (int i = 0; i < count; i++) {
                const int plane = work.layers[i].plane, row = m_row[plane][next], above = m_row[plane][next - 1];
                if (row != ((above + 1) & (c_rows - 1)) || m_column[plane][row] != m_column[plane][above]) return false;
            }
            return true;
        };
        for (end = y; end < last && follows(end + 1);) end++;
        const int n = d.parts(set, parts, c_width);
        for (int i = 0; i < count; i++) {
            const Layer& l = work.layers[i];
            for (int k = 0; k < n;) {
                const Display::Part& part = parts[k++];
                if (Display::matted(l.how, part.flag)) continue;
                const int factor = part.factor[l.plane];
                int right = part.right;
                // Often a command is for the other plane only.
                for (; k < n && parts[k].factor[l.plane] == factor && !Display::matted(l.how, parts[k].flag); k++) {
                    right = parts[k].right;
                }
                draw(l, y, end, part.left, right, factor);
            }
        }
    }
}

}  // namespace video
