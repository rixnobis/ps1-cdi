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

#include "m68k/bus.hh"
#include "psyqo/hardware/gpu.hh"

namespace video {

typedef m68k::GuestBus Guest;
using cdi::Display;

namespace {

// Video memory: the two frames are on the left, 384 by 240 at 0 and 256.
constexpr int c_textureX = 384;  // 192 columns for each plane, rows 0 to 239
constexpr int c_clutX = 384;     // 256 columns for each plane, rows 256 to 511

alignas(4) uint32_t s_rows[8][c_width / 4];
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
    m_gpu.waitChainIdle();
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
    for (unsigned i = 0; i <= m_node; i++) m_gpu.chain(m_buffers[m_gpu.getParity()][i]);
    uint32_t* w = reinterpret_cast<uint32_t*>(Guest::written);
    for (unsigned i = 0; i < sizeof(Guest::written) / 4; i++) w[i] = 0;
}

void Renderer::copyRows(const Display& d, int plane, int first, int last) {
    int pending = 0;
    auto flush = [&](int next) {
        if (!pending) return;
        m_gpu.uploadToVRAM(reinterpret_cast<uint16_t*>(s_rows),
                           {.pos = {{.x = int16_t(c_textureX + plane * c_width / 2), .y = int16_t(next - pending)}},
                            .size = {{.w = c_width / 2, .h = int16_t(pending)}}});
        stats.rows += pending;
        pending = 0;
    };
    for (int y = first; y <= last; y++) {
        const uint32_t from = d.start[plane][y];
        // From two bytes earlier, as translated code marks a long only where it
        // starts.
        const uint8_t* written = Guest::written + (((from - 2) >> 9) & 4095);
        if (from == m_shown[plane][y] && !written[0] && !((((from - 2) & 511) + c_width + 2 > 512) && written[1])) {
            flush(y);
            continue;
        }
        m_shown[plane][y] = from;
        if (!Guest::ok(from) || !Guest::ok(from + c_width)) continue;
        // The words of the program are in our byte order, so the two pixels
        // of each one have to change places.
        uint32_t* to = s_rows[pending];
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
        if (++pending == 8) flush(y + 1);
    }
    flush(last + 1);
}

// Returns the CLUT field of a primitive for the current colors.
uint32_t Renderer::clut(const Display& d, int plane) {
    const Display::Plane& p = d.plane[plane];
    const uint32_t base = m_gpu.getParity() ? c_cluts : 0;
    if (m_clutVersion[plane] != d.version && m_clut[plane] < c_cluts) {
        m_clutVersion[plane] = d.version;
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
        m_gpu.uploadToVRAM(s_clut, {.pos = {{.x = int16_t(c_clutX + plane * 256),
                                             .y = int16_t(256 + base + m_clut[plane])}},
                                    .size = {{.w = int16_t(count), .h = 1}}});
        m_clut[plane]++;
    }
    return ((256 + base + m_clut[plane] - 1) << 6) | ((c_clutX + plane * 256) >> 4);
}

void Renderer::draw(const Display& d, int plane, int first, int last, bool blend) {
    const Display::Plane& p = d.plane[plane];
    if (p.transparency == 0 || !d.start[plane][first]) return;
    switch (p.coding) {
        case Display::Clut8:
        case Display::Clut7:
        case Display::Clut7Dual:
            break;
        default:
            return;  // the other codings are not there yet
    }
    if (p.runs || p.depth) return;
    copyRows(d, plane, first, last);
    const uint32_t colors = clut(d, plane) << 16, level = (p.factor * 128 + 31) / 63;
    const uint32_t command = (blend ? 0x66000000 : 0x64000000) | level * 0x010101;
    for (int half = 0; half < 2; half++) {
        uint32_t* w = reserve(5);
        if (!w) return;
        const int page = (c_textureX + plane * c_width / 2) / 64 + half * 2;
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
    w[0] = 0x60000000 | ((d.backdrop & 4) ? level : 0) | ((d.backdrop & 2) ? level << 8 : 0) |
           ((d.backdrop & 1) ? level << 16 : 0);
    w[1] = first << 16;
    w[2] = (last - first + 1) << 16 | c_width;
    draw(d, d.frontB ? 0 : 1, first, last, false);
    draw(d, d.frontB ? 1 : 0, first, last, d.mix);
}

}  // namespace video
