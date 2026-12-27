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

}  // namespace

void widen(psyqo::GPU& gpu) {
    // Seven clocks for each pixel, around the same middle as the narrower modes.
    constexpr uint32_t c_middle = 0x260 + 1280, c_half = c_width * 7 / 2;
    psyqo::Hardware::GPU::Ctrl = 0x06000000 | (c_middle - c_half) | ((c_middle + c_half) << 12);
}

uint32_t* Renderer::reserve(unsigned words) {
    Node* node = &m_buffers[m_gpu.getParity()][m_node];
    if (node->count + words > 12) {
        if (m_node + 1 == c_nodes) return nullptr;
        m_node++;
        node++;
        node->count = 0;
    }
    uint32_t* p = node->words + node->count;
    node->count += words;
    return p;
}

void Renderer::begin() {
    stats = {};
    m_node = 0;
    m_clut[0] = m_clut[1] = 0;
    m_clutVersion[0] = m_clutVersion[1] = 0xffffffff;
    m_buffers[m_gpu.getParity()][0].count = 0;
    // psyqo clips to its own 368 columns.
    // The list is drawn after the next flip, into the other frame.
    const uint32_t top = m_gpu.getParity() ? 0 : 256;
    uint32_t* p = reserve(3);
    p[0] = 0xe3000000 | (top << 10);
    p[1] = 0xe4000000 | ((top + c_height - 1) << 10) | (c_width - 1);
    p[2] = 0xe5000000 | (top << 11);
}

void Renderer::end() {
    drain();
    for (unsigned i = 0; i <= m_node; i++) m_gpu.chain(m_buffers[m_gpu.getParity()][i]);
    uint32_t* w = reinterpret_cast<uint32_t*>(Guest::written);
    for (unsigned i = 0; i < sizeof(Guest::written) / 4; i++) w[i] = 0;
}

// Where the next row goes.
uint32_t* Renderer::room() { return s_rows[m_in % c_groups][m_pending]; }

// Ends the group; its last row is the one above `next`.
void Renderer::upload(int plane, int next, bool direct) {
    if (!m_pending) return;
    m_groups[m_in % c_groups] = {
        .plane = int16_t(plane), .y = int16_t(next - m_pending), .rows = int16_t(m_pending), .direct = direct};
    stats.rows += m_pending;
    m_pending = 0;
    m_in = m_in + 1;
    do {
        start();
    } while (m_in - m_out == c_groups);
}

// Sends one group, and the interrupt at its end sends the next one.
void Renderer::send() {
    const unsigned n = m_out % c_groups;
    const Group& g = m_groups[n];
    // The GPU sets bit 15 of the direct ones, or black would be a hole.
    m_gpu.waitReady();
    m_gpu.sendRaw(0xe6000000 | g.direct);
    const int x = m_right ? c_rightX : c_textureX + g.plane * c_width / 2, y = m_right ? g.plane * 256 + g.y : g.y;
    m_gpu.uploadToVRAM(
        reinterpret_cast<uint16_t*>(s_rows[n][m_right ? c_directRows : 0]),
        {.pos = {{.x = int16_t(x), .y = int16_t(y)}}, .size = {{.w = c_width / 2, .h = g.rows}}},
        [this]() {
            m_right = m_groups[m_out % c_groups].direct && !m_right;
            if (m_right) {
                send();
                return;
            }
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
    if (!m_sending && m_out == m_in) return;
    while (m_sending || m_out != m_in) start();
    m_gpu.waitReady();
    m_gpu.sendRaw(0xe6000000);
}

void Renderer::unpackRows(const Display& d, int plane, int first, int last) {
    const uint32_t limit = Guest::low + Guest::size;
    uint32_t* const shown = m_shown[plane];
    uint32_t at = m_behind[plane];
    for (int y = first, count; y <= last; y += count) {
        if (d.start[plane][y] != Display::c_behind) at = d.start[plane][y];
        for (count = 1; count < 8 && y + count <= last && d.start[plane][y + count] == Display::c_behind;) count++;
        if (!Guest::ok(at)) {
            at = 0;
            upload(plane, y);
            continue;
        }
        const uint32_t group = 0x80000000 | at;
        bool same = shown[y] == (group | count << 24);
        for (int i = 1; same && i < count; i++) same = shown[y + i] == (group | (8 + i) << 24);
        // From two bytes earlier, as in copyRows().
        for (uint32_t block = (at - 2) >> 9; same && block <= (m_end[plane][y] - 1) >> 9; block++) {
            same = !Guest::written[block & 4095];
        }
        if (same) {
            at = m_end[plane][y];
            upload(plane, y);
            continue;
        }
        if (m_pending + count > c_groupRows) upload(plane, y);
#ifdef STATS
        const uint16_t before = COUNTERS[1].value;
#endif
        at = cdi::unpackRuns(at, reinterpret_cast<uint8_t*>(room()), c_width, count, limit);
#ifdef STATS
        stats.unpacking += (uint16_t)(COUNTERS[1].value - before);
#endif
        m_pending += count;
        m_end[plane][y] = at;
        shown[y] = at ? group | count << 24 : 0;
        for (int i = 1; i < count; i++) shown[y + i] = group | (8 + i) << 24;
    }
    upload(plane, last + 1);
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

void Renderer::decodeRows(const Display& d, int plane, int first, int last) {
    const uint32_t yuv = d.plane[plane].yuv;
    bool begun = false;
    for (int y = first; y <= last; y++) {
        const uint32_t from = d.start[plane][y], shown = 0x40000000 | from;
        // From two bytes earlier, as in copyRows().
        const uint8_t* written = Guest::written + (((from - 2) >> 9) & 4095);
        const bool changed = written[0] || (((from - 2) & 511) + c_width + 2 > 512 && written[1]);
        const bool same = shown == m_shown[plane][y] && yuv == m_end[plane][y] && !changed;
        m_shown[plane][y] = shown;
        m_end[plane][y] = yuv;
        if (same || (from & 1) || !Guest::ok(from) || !Guest::ok(from + c_width + 4)) {
            upload(plane, y, true);
            continue;
        }
        if (!begun) {
            begun = true;
            beginDyuv();
        }
#ifdef STATS
        const uint16_t before = COUNTERS[1].value;
#endif
        uint16_t* const left = reinterpret_cast<uint16_t*>(room());
        constexpr unsigned c_half = c_width / 2, c_apart = c_half * (c_directRows - 1);
        uint16_t* const right = left + c_half + c_apart;
        // The rows above end there.
        const uint16_t keepLeft = left[-1], keepRight = right[-1];
        cdi::dyuvLine(from, left, c_apart * 2, yuv);
        left[c_half - 1] = right[-1];
        right[-1] = keepRight;
        left[-1] = keepLeft;
#ifdef STATS
        stats.unpacking += (uint16_t)(COUNTERS[1].value - before);
#endif
        if (++m_pending == c_directRows) upload(plane, y + 1, true);
    }
    upload(plane, last + 1, true);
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
    for (int y = first; y <= last; y++) {
        const uint32_t from = d.start[plane][y];
        // From two bytes earlier, as translated code marks a long only where it
        // starts.
        const uint8_t* written = Guest::written + (((from - 2) >> 9) & 4095);
        if (from == m_shown[plane][y] && !written[0] && !((((from - 2) & 511) + c_width + 2 > 512) && written[1])) {
            upload(plane, y);
            continue;
        }
        m_shown[plane][y] = from;
        if (!Guest::ok(from) || !Guest::ok(from + c_width)) {
            upload(plane, y);
            continue;
        }
        // The words of the program are in our byte order, so the two pixels
        // of each one have to change places.
        uint32_t* to = room();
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
        if (++m_pending == c_groupRows) upload(plane, y + 1);
    }
    upload(plane, last + 1);
}

// Returns the CLUT field of a primitive for the current colors.
uint32_t Renderer::clut(const Display& d, int plane) {
    const Display::Plane& p = d.plane[plane];
    const uint32_t base = m_gpu.getParity() ? c_cluts : 0;
    uint32_t& kept = m_clutKept[m_gpu.getParity()][plane];
    if (m_clut[plane] == 0 && kept == d.version) {
        // Still there from two frames ago.
        m_clutVersion[plane] = d.version;
        m_clut[plane] = 1;
    }
    if (m_clutVersion[plane] != d.version && m_clut[plane] < c_cluts) {
        m_clutVersion[plane] = d.version;
        if (m_clut[plane] == 0) kept = d.version;
        const int first = p.coding == Display::Clut8 ? 0 : p.coding == Display::Clut7Dual ? d.upperBanks * 128 : plane * 128;
        const int count = p.coding == Display::Clut8 ? 256 : 128;
        const uint32_t care = ~p.mask & 0xfcfcfc;
        for (int i = 0; i < count; i++) {
            const uint32_t c = d.clut[first + i];
            const bool key = ((c ^ p.key) & care) == 0;
            if ((p.transparency == 1 && key) || (p.transparency == 9 && !key)) {
                s_clut[i] = 0;
            } else {
                s_clut[i] = 0x8000 | c_levels.five[(c >> 16) & 255] | c_levels.five[(c >> 8) & 255] << 5 |
                            c_levels.five[c & 255] << 10;
            }
        }
        drain();
        m_gpu.waitChainIdle();
        m_gpu.uploadToVRAM(s_clut, {.pos = {{.x = int16_t(c_clutX + plane * 256),
                                             .y = int16_t(256 + base + m_clut[plane])}},
                                    .size = {{.w = int16_t(count), .h = 1}}});
        m_clut[plane]++;
    }
    return ((256 + base + m_clut[plane] - 1) << 6) | ((c_clutX + plane * 256) >> 4);
}

void Renderer::draw(const Display& d, int plane, int first, int last, bool blend) {
    const Display::Plane& p = d.plane[plane];
    if (!d.start[plane][first]) return;
    const bool clut7 = p.coding == Display::Clut7 || p.coding == Display::Clut7Dual;
    // The other codings are not there yet.
    const bool dyuv = p.coding == Display::Dyuv;
    const bool drawn = p.transparency && !p.depth &&
                       (p.runs == 2 ? clut7 : !p.runs && (clut7 || dyuv || p.coding == Display::Clut8));
    if (p.runs == 2) {
        if (!drawn) {
            skipRows(d, plane, first, last);
            return;
        }
        unpackRows(d, plane, first, last);
    } else {
        if (!drawn) return;
        if (dyuv) {
            decodeRows(d, plane, first, last);
        } else {
            copyRows(d, plane, first, last);
        }
    }
    const uint32_t colors = dyuv ? 0 : clut(d, plane) << 16, level = (p.factor * 128 + 31) / 63;
    const uint32_t command = (blend ? 0x66000000 : 0x64000000) | level * 0x010101;
    for (int half = 0; half < 2; half++) {
        uint32_t* w = reserve(5);
        if (!w) return;
        const int page = (c_textureX + plane * c_width / 2) / 64 + half * 2;
        if (dyuv) {
            // 15 bits per pixel, and only half as many in each.
            w[0] = 0xe1000400 | (half ? c_rightX / 64 | plane << 4 : page) | (1 << 5) | (2 << 7);
            w[1] = command;
            w[2] = first << 16 | half * c_width / 2;
            w[3] = first << 8;
            w[4] = (last - first + 1) << 16 | c_width / 2;
            continue;
        }
        w[0] = 0xe1000400 | page | (1 << 5) | (1 << 7);  // 8 bits per pixel, blending adds
        w[1] = command;
        w[2] = first << 16 | half * 256;
        w[3] = colors | first << 8;
        w[4] = (last - first + 1) << 16 | (half ? c_width - 256 : 256);
    }
}

void Renderer::lines(const Display& d, int first, int last) {
    stats.runs++;
    const uint32_t level = (d.backdrop & 8) ? 255 : 128;
    uint32_t* w = reserve(3);
    if (!w) return;
    // A fill is much quicker than a rectangle, but takes places in video memory.
    w[0] = 0x02000000 | ((d.backdrop & 4) ? level : 0) | ((d.backdrop & 2) ? level << 8 : 0) |
           ((d.backdrop & 1) ? level << 16 : 0);
    w[1] = (first + (m_gpu.getParity() ? 0 : 256)) << 16;
    w[2] = (last - first + 1) << 16 | c_width;
    draw(d, d.frontB ? 0 : 1, first, last, false);
    draw(d, d.frontB ? 1 : 0, first, last, d.mix);
}

}  // namespace video
