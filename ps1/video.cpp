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

typedef m68k::GuestBus Guest;
using cdi::Display;

namespace {

// Video memory: the two frames are on the left, 384 by 240 at 0 and 256.
constexpr int c_textureX = 384;  // 192 columns for each plane, rows 0 to 239
// A line with 15 bits per pixel has its left half in the place of an 8-bit one,
// and its right half here, for plane B 256 rows further down.
constexpr int c_rightX = 768;
constexpr int c_clutX = 384;     // 256 columns for each plane, rows 256 to 511

// With a word in front that nobody needs, see decodeRows().
alignas(4) uint32_t s_rows[Renderer::c_groups][Renderer::c_groupRows][c_width / 4];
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
        if (m_node == c_nodes) return nullptr;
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
    stats = {};
    m_same = m_resend = false;
    m_clut[0] = m_clut[1] = 0;
    m_clutVersion[0] = m_clutVersion[1] = 0xffffffff;
    m_started = false;
}

void Renderer::startLists() {
    m_started = true;
    m_node = 0;
    m_rowsUsed[0] = m_rowsUsed[1] = 0;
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
    uint32_t seen = 0;  // the last block that was looked at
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
            for (uint32_t block = (from - 2) >> 9; block <= (to - 1) >> 9; block++) {
                if (block != seen && Guest::written[block & 4095]) return true;
                seen = block;
            }
        }
    }
    return false;
}

void Renderer::end() {
    drain();
    if (!m_started && !m_resend) startLists();
    if (m_same) {
        m_settled[m_gpu.getParity()] = true;
    } else {
        m_settled[0] = m_settled[1] = false;
    }
    Node* const nodes = m_buffers[m_gpu.getParity()];
    // All linked here in one go, which is much quicker than one by one.
    Node *head = nullptr, *tail = nullptr;
    for (const auto& l : m_lists[m_gpu.getParity()]) {
        for (int n = l.first; n >= 0; n = nodes[n].next) {
            Node* const node = nodes + n;
            if (tail) {
                tail->head = tail->count << 24 | (reinterpret_cast<uintptr_t>(node) & 0xffffff);
            } else {
                head = node;
            }
            tail = node;
        }
    }
    m_gpu.chain(head, tail);
    uint32_t* w = reinterpret_cast<uint32_t*>(Guest::written);
    for (unsigned i = 0; i < sizeof(Guest::written) / 4; i++) w[i] = 0;
}

// Where the next `rows` rows go, from row y of the texture. They join the ones
// before them if they are right below, as every transfer costs extra. Both
// planes have a group of their own that is still open.
uint32_t* Renderer::room(int plane, int y, int rows, bool direct) {
    const int limit = direct ? c_directRows : c_groupRows;
    int n = m_open[plane];
    if (n >= 0 && (m_groups[n].direct != direct || m_groups[n].y + m_groups[n].rows != y || m_groups[n].rows + rows > limit)) {
        close(plane);
        n = -1;
    }
    if (n < 0) {
        for (n = 0; m_groups[n].busy;) {
            if (++n == c_groups) {
                start();
                n = 0;
            }
        }
        m_groups[n].plane = plane;
        m_groups[n].y = y;
        m_groups[n].rows = 0;
        m_groups[n].direct = direct;
        m_groups[n].busy = true;
        m_open[plane] = n;
    }
    uint32_t* const at = s_rows[n][m_groups[n].rows];
    m_groups[n].rows += rows;
    stats.rows += rows;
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
    const int x = m_right ? c_rightX : c_textureX + g.plane * c_width / 2, y = m_right ? g.plane * 256 + g.y : g.y;
    m_gpu.uploadToVRAM(
        reinterpret_cast<uint16_t*>(s_rows[n][m_right ? c_directRows : 0]),
        {.pos = {{.x = int16_t(x), .y = int16_t(y)}}, .size = {{.w = c_width / 2, .h = g.rows}}},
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
    while (m_sending || m_out != m_in) start();
    m_gpu.waitReady();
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

PICTURE_CODE void Renderer::unpackRows(const Display& d, int plane, int first, int last) {
    const uint32_t limit = Guest::low + Guest::size;
    uint32_t* const shown = m_shown[plane];
    uint32_t at = m_behind[plane];
    for (int y = first, count; y <= last; y += count) {
        count = 1;
        // `at` is behind it then, as it was behind the line above.
        if (repeated(d, plane, first, y)) continue;
        if (d.start[plane][y] != Display::c_behind) at = d.start[plane][y];
        for (count = 1; count < 8 && y + count <= last && d.start[plane][y + count] == Display::c_behind;) count++;
        const int slot = m_row[plane][y];
        for (int i = 1; i < count; i++) m_row[plane][y + i] = slot + i;
        m_rowsUsed[plane] = slot + count;
        if (!Guest::ok(at)) {
            at = 0;
            continue;
        }
        const uint32_t group = 0x80000000 | at;
        bool same = shown[slot] == (group | count << 24);
        for (int i = 1; same && i < count; i++) same = shown[slot + i] == (group | (8 + i) << 24);
        // From two bytes earlier, as in copyRows().
        for (uint32_t block = (at - 2) >> 9; same && block <= (m_end[plane][slot] - 1) >> 9; block++) {
            same = !Guest::written[block & 4095];
        }
        if (same && m_hold[plane][slot] == (d.plane[plane].hold | 1 << 8)) {
            at = m_end[plane][slot];
            continue;
        }
        uint8_t* const to = reinterpret_cast<uint8_t*>(room(plane, slot, count, false));
#ifdef STATS
        const uint16_t before = COUNTERS[1].value;
#endif
        at = cdi::unpackRuns(at, to, c_width, count, limit);
#ifdef STATS
        stats.unpacking += (uint16_t)(COUNTERS[1].value - before);
#endif
        for (int i = 0; i < count; i++) {
            if (d.plane[plane].hold > 1) hold(to + i * c_width, d.plane[plane].hold);
            m_hold[plane][slot + i] = d.plane[plane].hold | 1 << 8;
        }
        m_end[plane][slot] = at;
        shown[slot] = at ? group | count << 24 : 0;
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
// already has, and returns the first line that needs a closer look. `flag` is what the
// kind of line adds to its address, and `extra` what m_end has to be, if that counts.
PICTURE_CODE int Renderer::unchanged(const Display& d, int plane, int first, int last, uint32_t flag,
                                     const uint32_t* extra, unsigned hold) {
    const int slot = m_rowsUsed[plane];
    const uint32_t *start = d.start[plane] + first, *shown = m_shown[plane] + slot, *end = m_end[plane] + slot;
    const uint16_t* held = m_hold[plane] + slot;
    uint8_t* row = m_row[plane] + first;
    uint32_t before = 0, clean = 1;  // the last block that nobody wrote to
    int y = first, next = slot;
    for (; y <= last; y++) {
        const uint32_t from = *start++;
        if ((from | flag) != *shown++ || from == before || *held++ != hold || (extra && *end++ != *extra)) break;
        // From two bytes earlier, as translated code marks a long only where it starts.
        const uint32_t a = (from - 2) >> 9, b = (from + c_width - 1) >> 9;
        if (a != clean && Guest::written[a & 4095]) break;
        if (b != a && Guest::written[b & 4095]) break;
        clean = b;
        before = from;
        *row++ = next++;
    }
    m_rowsUsed[plane] = next;
    return y;
}

void Renderer::decodeRows(const Display& d, int plane, int first, int last) {
    const uint32_t yuv = d.plane[plane].yuv;
    bool begun = false;
    const int from = unchanged(d, plane, first, last, 0x40000000, &yuv, d.plane[plane].hold | 1 << 8);
    for (int y = from; y <= last; y++) {
        if (repeated(d, plane, first, y)) continue;
        const int slot = m_row[plane][y];
        const uint32_t from = d.start[plane][y], shown = 0x40000000 | from;
        // From two bytes earlier, as in copyRows().
        const uint8_t* written = Guest::written + (((from - 2) >> 9) & 4095);
        const bool changed = written[0] || (((from - 2) & 511) + c_width + 2 > 512 && written[1]);
        const bool same = shown == m_shown[plane][slot] && yuv == m_end[plane][slot] && !changed &&
                          m_hold[plane][slot] == (d.plane[plane].hold | 1 << 8);
        m_shown[plane][slot] = shown;
        m_end[plane][slot] = yuv;
        if (same || (from & 1) || !Guest::ok(from) || !Guest::ok(from + c_width + 4)) continue;
        if (!begun) {
            begun = true;
            beginDyuv();
        }
#ifdef STATS
        const uint16_t before = COUNTERS[1].value;
#endif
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
#ifdef STATS
        stats.unpacking += (uint16_t)(COUNTERS[1].value - before);
#endif
    }
    if (begun) endDyuv();
}

// For lines that nobody sees, but the ones below them may start at their end.
void Renderer::skipRows(const Display& d, int plane, int first, int last) {
    uint32_t at = m_behind[plane];
    for (int y = first; y <= last; y++) {
        if (d.start[plane][y] != Display::c_behind) at = d.start[plane][y];
        at = Guest::ok(at) ? cdi::skipRuns(at, c_width, 1, Guest::low + Guest::size) : 0;
    }
    m_behind[plane] = at;
}

void Renderer::copyRows(const Display& d, int plane, int first, int last) {
    const int from = unchanged(d, plane, first, last, 0, nullptr, d.plane[plane].hold | d.plane[plane].repeat << 8);
    for (int y = from; y <= last; y++) {
        if (repeated(d, plane, first, y)) continue;
        const int slot = m_row[plane][y];
        const uint32_t from = d.start[plane][y];
        // From two bytes earlier, as translated code marks a long only where it
        // starts.
        const uint8_t* written = Guest::written + (((from - 2) >> 9) & 4095);
        const unsigned held = d.plane[plane].hold | d.plane[plane].repeat << 8;
        if (from == m_shown[plane][slot] && held == m_hold[plane][slot] && !written[0] && !((((from - 2) & 511) + c_width + 2 > 512) && written[1])) {
            continue;
        }
        m_shown[plane][slot] = from;
        m_hold[plane][slot] = held;
        if (!Guest::ok(from) || !Guest::ok(from + c_width)) continue;
        // The words of the program are in our byte order, so the two pixels
        // of each one have to change places.
        uint32_t* const row = room(plane, slot, 1, false);
        uint32_t* to = row;
        if ((from & 3) == 0) {
            const uint32_t* in = reinterpret_cast<const uint32_t*>(Guest::host(from));
            constexpr uint32_t c_even = 0x00ff00ff;
            for (int i = 0; i < c_width / 4; i++) {
                const uint32_t v = *in++;
                *to++ = ((v & c_even) << 8) | ((v >> 8) & c_even);
            }
        } else {
            for (uint32_t at = from; at < from + c_width; at += 4) {
                *to++ = Guest::get8(at) | Guest::get8(at + 1) << 8 | Guest::get8(at + 2) << 16 |
                        Guest::get8(at + 3) << 24;
            }
        }
        repeat(reinterpret_cast<uint8_t*>(row), held >> 8);
        hold(reinterpret_cast<uint8_t*>(row), held & 255);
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
    m_row[plane][y] = m_rowsUsed[plane]++;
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
    for (int half = 0; half < 2; half++) {
        const auto& s = layer.half[half];
        const int x = left > s.left ? left : s.left, end = right < s.right ? right : s.right;
        if (x >= end) continue;
        List& l = m_lists[m_gpu.getParity()][layer.list + half];
        if (l.mode != s.texture) {
            uint32_t* const w = reserve(layer.list + half, 1);
            if (!w) return;
            w[0] = l.mode = s.texture;
            l.rectangle = nullptr;
        }
        const uint32_t position = first << 16 | x, width = end - x, source = layer.colors | m_row[layer.plane][first] << 8 | (x - s.left);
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
    if (m_node == c_nodes) return nullptr;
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
    *work.pens[1].at++ = front.half[0].texture;
    *work.pens[2].at++ = front.half[1].texture;
    m_lists[m_gpu.getParity()][c_spans].mode = 0;
    m_lists[m_gpu.getParity()][c_spans + 1].mode = 0;

    const uint32_t flagBit = front.how == 4 || front.how == 12;
    const bool holeIf = front.how < 8;
    const int middle = front.half[0].right, plane = front.plane;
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
        const uint32_t page = (c_textureX + plane * c_width / 2) / 64;
        const int middle = dyuv ? c_width / 2 : 256;
        l.half[0] = {mode | page, 0, middle};
        l.half[1] = {mode | (dyuv ? c_rightX / 64 | plane << 4 : page + 2), middle, c_width};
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
                const uint8_t* const row = m_row[work.layers[i].plane] + next;
                if (row[0] != row[-1] + 1) return false;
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
