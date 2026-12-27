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

// Runs a CD-i program module on a PC: run [options] <module> [parameters]
// or the program on a disc image, of whole sectors: run [options] <image>
//   -v          print every system call
//   -p <n> <f>  after n fields, write the picture to f (PPM) and end
//   -s <file>   write the sound of the disc to it, 16-bit stereo at 37800 Hz
//   -b <n>      hold these buttons of the first controller, and move it right

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "os/dyuv.hh"
#include "os/runlength.hh"
#include "os/system.hh"

#ifdef M68K_JIT
#include "m68k/jit.hh"
#include "mips.hh"

static Mips s_mips;
void m68k::jit::hostEnter(uint32_t entry, uint32_t block) { s_mips.run(entry, block, 0); }
#endif

namespace {

struct Pc final : cdi::Platform {
    void print(const char* text, uint32_t length) override { fwrite(text, 1, length, stdout); }
    void note(const char* line) override {
        fflush(stdout);
        fprintf(stderr, "[%s]\n", line);
    }
    uint32_t ticks() override {
        if (m_counted) return m_fields * 5 / 3;
        timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        if (!m_start) m_start = t.tv_sec;
        return (t.tv_sec - m_start) * 100 + t.tv_nsec / 10000000;
    }
    uint32_t pointer(unsigned device, int& dx, int&) override {
        if (device || !m_buttons) return 0;
        dx = 8;
        return m_buttons;
    }
    // The drive: a file of whole sectors, 2352 bytes each. In a field it gets as far
    // as a real one, 5 sectors in two of them, or half of that.
    void seek(uint32_t block, bool slow) override {
        m_sector = block;
        m_quarters = 0;
        m_slow = slow;
    }
    // By the clock, or by the count of fields if nobody watches.
    void field(bool clock) {
        m_counted = !clock;
        m_fields++;
        const uint32_t now = ticks(), passed = now - m_asked;
        m_asked = now;
        m_quarters += (clock ? passed * 3 : 5) * (m_slow ? 1 : 2);
        if (m_quarters > 64) m_quarters = 64;
    }
    const uint8_t* sector() override {
        if (m_quarters < 4 || !m_disc) return nullptr;
        alignas(4) static uint8_t raw[2352];  // the sync field in front is 12 bytes
        fseek(m_disc, m_sector * 2352L, SEEK_SET);
        m_failed = fread(raw, 2352, 1, m_disc) != 1;
        return m_failed ? nullptr : raw + 12;
    }
    void next() override {
        m_sector++;
        m_quarters -= 4;
    }
    bool driveFailed() override { return !m_disc || m_failed; }
    // Decodes it, for the ears and to compare. No clock here: gaps are not in the file.
    void sound(const uint8_t* groups, uint8_t coding) override {
        if (!m_sound) return;
        static const int c_filters[4][2] = {{0, 0}, {60, 0}, {115, -52}, {98, -55}};
        const bool stereo = coding & 1, half = coding & 4, eight = coding & 0x10;
        for (int g = 0; g < 18; g++, groups += 128) {
            int16_t out[2][28 * 8];
            const int units = eight ? 4 : 8;
            for (int u = 0; u < units; u++) {
                const int c = stereo ? u & 1 : 0, at = stereo ? u / 2 : u;
                const int shift = groups[4 + u] & 15;
                const int* k = c_filters[groups[4 + u] >> 4 & 3];
                int* h = m_history[c];
                for (int i = 0; i < 28; i++) {
                    const uint8_t b = groups[16 + i * 4 + (eight ? u : u / 2)];
                    const int v = eight ? (int8_t)b * 256 : (int16_t)((u & 1 ? b >> 4 : b & 15) << 12);
                    int s = (v >> shift) + ((h[0] * k[0] + h[1] * k[1] + 32) >> 6);
                    s = s < -32768 ? -32768 : s > 32767 ? 32767 : s;
                    h[1] = h[0];
                    out[c][at * 28 + i] = h[0] = s;
                }
            }
            for (int i = 0; i < 28 * units / (stereo ? 2 : 1); i++) {
                const int16_t s[2] = {out[0][i], out[stereo][i]};
                for (int n = 0; n <= half; n++) fwrite(s, 4, 1, m_sound);
            }
        }
    }
    FILE* m_sound = nullptr;
    int m_history[2][2] = {};
    FILE* m_disc = nullptr;
    uint32_t m_sector = 0;
    bool m_slow = false, m_failed = false;
    int m_quarters = 0;
    uint32_t m_asked = 0, m_fields = 0;
    bool m_counted = false;

    time_t m_start = 0;
    uint32_t m_buttons = 0;
};

// Draws the slow and plain way, as a reference.
struct Picture final : cdi::Display::Sink {
    static constexpr int c_width = 384;
    uint8_t rgb[cdi::Display::c_maxLines][c_width][3];
    int runs = 0;
    uint8_t unpacked[2][cdi::Display::c_maxLines][c_width];
    uint8_t direct[2][cdi::Display::c_maxLines][c_width][3];  // DYUV lines
    uint32_t end[2] = {};

    uint32_t behind(int plane) override { return end[plane]; }

    void lines(const cdi::Display& d, int first, int last) override {
        runs++;
        for (int y = first; y <= last; y++) {
            for (int i = 0; i < 2; i++) {
                const uint32_t start = d.start[i][y];
                if (d.plane[i].coding == cdi::Display::Dyuv && start && cdi::Guest::ok(start)) {
                    cdi::dyuvPlain(start, direct[i][y], c_width, d.plane[i].yuv);
                    continue;
                }
                if (d.plane[i].runs != 2 || !start) continue;
                if (d.start[i][y] != cdi::Display::c_behind) end[i] = d.start[i][y];
                if (!cdi::Guest::ok(end[i])) continue;
                end[i] = cdi::unpackRunsPlain(end[i], unpacked[i][y], c_width, 1, cdi::runsLimit(end[i], c_width, 1, cdi::Guest::low + cdi::Guest::size));
            }
            // The matte flags and shares, column by column in half pixels.
            bool flag[2] = {};
            int share[2] = {d.plane[0].factor, d.plane[1].factor}, command[2] = {0, 4};
            for (int column = 0; column < c_width * 2; column++) {
                for (int row = 0; row <= (int)d.twoMattes; row++) {
                    const int end = d.twoMattes && !row ? 4 : 8;
                    while (command[row] < end) {
                        const uint32_t m = d.matte[d.matteSet[y]][command[row]], what = m >> 20 & 15;
                        if (what == 0) command[row] = 8;
                        // Those of one pixel all at its left edge.
                        if (what == 0 || (int)(m & 1022) != column) break;
                        if (what >= 8) flag[d.twoMattes ? row : m >> 16 & 1] = what % 2;
                        if (what / 4 % 2) share[what / 2 % 2] = m >> 10 & 63;
                        command[row]++;
                    }
                }
                if (column % 2) continue;
                const int x = column / 2;
                int c[3];
                const int bright = (d.backdrop & 8) ? 219 : 110;
                for (int i = 0; i < 3; i++) c[i] = (d.backdrop & (4 >> i)) ? bright : 0;
                for (int n = 0; n < 2; n++) {
                    const int back = n == 0;
                    const int i = back != d.frontB ? 1 : 0;
                    uint32_t v;
                    if (!pixel(d, i, y, x - x % d.plane[i].hold, v) || inMatte(d.plane[i].transparency, flag)) continue;
                    for (int k = 0; k < 3; k++) {
                        int s = (int)((v >> (16 - 8 * k)) & 0xff) - 16;
                        s = s * share[i] / 63;
                        c[k] = d.mix && !back ? c[k] + s : s;
                    }
                }
                for (int k = 0; k < 3; k++) {
                    const int s = c[k] * 255 / 219;
                    rgb[y][x][k] = s < 0 ? 0 : s > 255 ? 255 : s;
                }
            }
        }
    }
    void cursor(const cdi::Display::Cursor& c) override {
        const int level = (c.color & 8) ? 255 : 128;
        for (int y = 0; y < 16; y++) {
            for (int i = 0; i < 16; i++) {
                const int row = c.y + y, column = c.fine ? (c.x + i) >> 1 : (c.x >> 1) + i;
                if (!(c.rows[y] >> (15 - i) & 1) || row < 0 || row >= cdi::Display::c_maxLines || column < 0 || column >= c_width) continue;
                for (int k = 0; k < 3; k++) rgb[row][column][k] = (c.color & (4 >> k)) ? level : 0;
            }
        }
    }
    bool pixel(const cdi::Display& d, int i, int y, int x, uint32_t& v) {
        const auto& p = d.plane[i];
        const uint32_t at = d.start[i][y];
        if (!at || p.coding == cdi::Display::Off || p.transparency == 0) return false;
        if (p.coding == cdi::Display::Dyuv) {
            // No color key for these.
            const uint8_t* c = direct[i][y][x];
            v = c[0] << 16 | c[1] << 8 | c[2];
            return true;
        }
        const uint32_t index = p.runs == 2 ? unpacked[i][y][x] : cdi::Guest::get8(at + x / p.repeat);
        if (p.coding == cdi::Display::Clut4) {
            // Two pixels, and the picture here has room for one.
            uint32_t two[2];
            int seen = 0;
            for (int k = 0; k < 2; k++) {
                const uint32_t c = d.clut[(k ? index & 15 : index >> 4) | i << 7];
                if (!keyHole(p, c)) two[seen++] = c;
            }
            if (!seen) return false;
            v = two[0];
            if (seen == 2) {
                v = 0;
                for (int k = 0; k < 24; k += 8) v |= ((two[0] >> k & 255) + (two[1] >> k & 255)) / 2 << k;
            }
            return true;
        }
        v = d.clut[p.coding == cdi::Display::Clut7 ? (index & 127) | (i << 7) : index];
        return !keyHole(p, v);
    }
    // The table of V.5.7.3 in the Green Book.
    static bool keyHole(const cdi::Display::Plane& p, uint32_t color) {
        const bool key = (((color ^ p.key) & ~p.mask) & 0xfcfcfc) == 0;
        switch (p.transparency) {
            case 1:
            case 5:
            case 6:
            case 13:
            case 14:
                return key;
            case 9:
                return !key;
        }
        return false;
    }
    static bool inMatte(int how, const bool (&flag)[2]) {
        switch (how) {
            case 3:
            case 5:
                return flag[0];
            case 4:
            case 6:
                return flag[1];
            case 11:
            case 13:
                return !flag[0];
            case 12:
            case 14:
                return !flag[1];
        }
        return false;
    }
    bool save(const char* name, int height) {
        FILE* f = fopen(name, "wb");
        if (!f) return false;
        fprintf(f, "P6 %d %d 255\n", c_width, height);
        fwrite(rgb, c_width * 3, height, f);
        return fclose(f) == 0;
    }
};

}  // namespace

static void report(const cdi::System& system) {
#ifdef M68K_JIT
    const auto& t = m68k::jit::g_stats;
    fprintf(stderr, "[%u instructions, %u of them interpreted, %llu for %u blocks of %u words, room made %u times, %u returns]\n",
            system.instructions(), t.steps, (unsigned long long)s_mips.count, t.blocks, t.words, t.full, t.exits);
#endif
}

int main(int argc, char** argv) {
    int arg = 1;
    bool verbose = false;
    int fields = 0;
    const char* picture = nullptr;
    static Pc pc;
    for (; arg < argc && argv[arg][0] == '-'; arg++) {
        if (argv[arg][1] == 'v') verbose = true;
        if (argv[arg][1] == 'b' && arg + 1 < argc) pc.m_buttons = atoi(argv[++arg]);
        if (argv[arg][1] == 's' && arg + 1 < argc) pc.m_sound = fopen(argv[++arg], "wb");
        if (argv[arg][1] == 'p' && arg + 2 < argc) {
            fields = atoi(argv[++arg]);
            picture = argv[++arg];
        }
    }
    if (arg >= argc) return fprintf(stderr, "usage: run [-v] [-s <file>] [-b <buttons>] [-p <fields> <file>] <module> [parameters]\n"), 2;
    FILE* f = fopen(argv[arg], "rb");
    if (!f) return perror(argv[arg]), 2;
    static uint8_t module[1 << 20];
    const size_t size = fread(module, 1, sizeof(module), f);
    const bool disc = size > 12 && !memcmp(module, "\0\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\0", 12);
    if (disc) {
        pc.m_disc = f;
    } else {
        fclose(f);
    }

    // The same room as on a console.
    cdi::Guest::low = 0x80000;
    cdi::Guest::size = 0x170000;
    cdi::Guest::base = (uint8_t*)calloc(1, 0x200000);

    static m68k::State cpu;
    static cdi::System system(pc, cpu);
    system.trace(verbose);
    if (disc) {
        system.insert();
    } else if (const uint16_t e = system.load(module, size, arg + 1 < argc ? argv[arg + 1] : "")) {
        return fprintf(stderr, "can't load %s: error %u\n", argv[arg], e), 2;
    }
    while (true) {
        pc.field(!picture);
        const auto status = system.run(100000);
        switch (status) {
            case cdi::System::Status::Running:  // that was about a field
            case cdi::System::Status::Waiting:
                static Picture sink;
                if (!picture && status == cdi::System::Status::Waiting) usleep(16667);
                sink.runs = 0;
                system.field(sink);
#ifdef M68K_JIT
                m68k::jit::sweep();
#endif
                memset(cdi::Guest::written, 0, sizeof(cdi::Guest::written));  // as on the console
                if (picture && --fields == 0) {
                    fprintf(stderr, "[%d runs of lines, %u system calls]\n", sink.runs, system.calls());
                    report(system);
                    return !sink.save(picture, 240);
                }
                break;
            case cdi::System::Status::Exited:
                fflush(stdout);
                report(system);
                fprintf(stderr, "[exit status %u after %u system calls]\n", system.exitCode(), system.calls());
                return system.exitCode();
            case cdi::System::Status::Stopped:
                return 255;
        }
    }
}
