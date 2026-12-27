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

// The PlayStation program: runs the CD-i module built into it, with its
// terminal and its pictures on the screen. What it writes to the terminal
// goes to the debug output too.

#include <stdint.h>

#include "common/hardware/counters.h"
#include "common/syscalls/syscalls.h"
#include "m68k/jit.hh"
#ifndef DISC
#include "module.h"
#endif
#include "drive.hh"
#include "os/system.hh"
#include "os/text.hh"
#include "psyqo/advancedpad.hh"
#include "psyqo/application.hh"
#include "psyqo/font.hh"
#include "psyqo/gpu.hh"
#include "psyqo/hardware/cpu.hh"
#include "psyqo/scene.hh"
#include "sound.hh"
#include "video.hh"

#ifdef TRACK
extern "C" const uint8_t c_track[], c_trackEnd[];
#endif

namespace {

// The program's memory. Its addresses are this array's own physical ones, so
// a pointer of the program is a pointer here.
#ifndef GUEST
#ifdef TRACK
#define GUEST 0x100000
#else
// More than the megabyte of a player, whose system takes some of it.
#define GUEST 0x118000
#endif
#endif
alignas(16) uint8_t s_guest[GUEST];

class App final : public psyqo::Application {
    void prepare() override;
    void createScene() override;

  public:
    psyqo::Font<> m_font;
    psyqo::AdvancedPad m_pad;
    psyqo::CDRomDevice m_cdrom;
};

App g_app;
Drive s_drive(g_app.m_cdrom);
Sound s_sound;

// Scanlines since the start. Counter 1 counts them and wraps after four
// seconds, so this has to be called more often than that.
uint32_t scanlines() {
    static uint32_t total;
    static uint16_t last;
    const uint16_t now = COUNTERS[1].value;
    total += (uint16_t)(now - last);
    last = now;
    return total;
}
constexpr uint32_t c_linesPerSecond = 15734;

// The last lines of text, for a screen of 40 by 14.
class Terminal {
  public:
    void put(char c) {
        if (c == '\n' || m_column == c_columns) {
            m_line = (m_line + 1) % c_lines;
            m_column = 0;
            m_text[m_line][0] = 0;
            if (c == '\n') return;
        }
        m_text[m_line][m_column++] = c;
        m_text[m_line][m_column] = 0;
    }
    void draw(psyqo::GPU& gpu) {
        for (int i = 0; i < c_lines; i++) {
            const char* line = m_text[(m_line + 1 + i) % c_lines];
            if (!*line) continue;
            g_app.m_font.print(gpu, line, {{.x = 32, .y = int16_t(8 + i * 16)}},
                               {{.r = 220, .g = 220, .b = 220}});
        }
    }

  private:
    static constexpr int c_columns = 40, c_lines = 14;
    char m_text[c_lines][c_columns + 1] = {};
    int m_line = 0, m_column = 0;
} s_terminal;

struct Console final : cdi::Platform {
    void print(const char* text, uint32_t length) override {
        for (uint32_t i = 0; i < length; i++) {
            s_terminal.put(text[i]);
            syscall_putchar(text[i]);
        }
    }
    void note(const char* line) override {
        ramsyscall_printf("[%s]\n", line);
        if (hidden()) return;
        for (; *line; line++) s_terminal.put(*line);
        s_terminal.put('\n');
    }
    void log(const char* line) override { ramsyscall_printf("%s\n", line); }
    // Whether a picture of the program is in front of the text.
    static bool hidden();
    uint32_t ticks() override {
        const uint32_t now = scanlines();
        return now / c_linesPerSecond * 100 + now % c_linesPerSecond * 100 / c_linesPerSecond;
    }
    uint32_t pointer(unsigned device, int& dx, int& dy) override {
        typedef psyqo::AdvancedPad Pad;
        const auto pad = device ? psyqo::AdvancedPad::Pad::Pad2a : psyqo::AdvancedPad::Pad::Pad1a;
        auto held = [pad](Pad::Button b) { return g_app.m_pad.isButtonPressed(pad, b); };
        if (!g_app.m_pad.isPadConnected(pad)) return 0;
        constexpr int c_speed = 8;
        if (held(Pad::Button::Left)) dx -= c_speed;
        if (held(Pad::Button::Right)) dx += c_speed;
        if (held(Pad::Button::Up)) dy -= c_speed;
        if (held(Pad::Button::Down)) dy += c_speed;
        uint32_t buttons = 0;
        if (held(Pad::Button::Cross)) buttons |= 1;
        if (held(Pad::Button::Circle)) buttons |= 2;
        // The third button of a CD-i controller is the first two together.
        if (held(Pad::Button::Square) || held(Pad::Button::Triangle)) buttons |= 3;
        return buttons;
    }
#ifdef TRACK
    // As fast as from a disc, but it is there at once.
    void seek(uint32_t block, bool slow) override {
        m_first = m_sector = block;
        m_start = scanlines();
        m_rate = slow ? 75 : 150;
    }
    const uint8_t* sector() override {
        if (driveFailed() || (scanlines() - m_start) * m_rate / c_linesPerSecond <= m_sector - m_first) return nullptr;
        return c_track + 12 + m_sector * 2352;
    }
    void next() override { m_sector++; }
    bool driveFailed() override { return m_sector >= uint32_t(c_trackEnd - c_track) / 2352; }
    uint32_t m_sector = 0, m_first = 0, m_start = 0, m_rate = 150;
#else
    void seek(uint32_t block, bool slow) override { s_drive.seek(block, slow); }
    const uint8_t* sector() override { return s_drive.sector(); }
    void next() override { s_drive.next(); }
    bool driveFailed() override { return s_drive.failed(); }
    void driveTrouble() override {
        typedef psyqo::CDRomDevice::DiscID::Kind Kind;
        const auto& t = s_drive.stats;
        const Kind kind = s_drive.kind();
        cdi::Line<96> line;
        if (t.arrived) {
            const uint8_t* const h = s_drive.got();
            const psyqo::MSF msf(s_drive.wanted() + 150);
            line.text("Wanted the sector at ").dec(msf.m).put(':').dec(msf.s).put(':').dec(msf.f);
            line.text(", the last one had ").hex(h[0], 2).put(':').hex(h[1], 2).put(':').hex(h[2], 2);
            line.text(" mode ").hex(h[3], 2);
        } else if (kind == Kind::NO_DISC || kind == Kind::NOT_READY) {
            line.text("The drive sees no disc.");
        } else if (kind == Kind::AUDIO) {
            line.text("The drive sees only audio tracks.");
        } else if (t.errors) {
            line.text("The drive gives only errors. Is the image empty, or its .cue not understood?");
        } else {
            line.text("The drive gives no sectors.");
        }
        note(line.c_str());
        line = {};
        line.text("disc ").dec(unsigned(kind)).text(", ").dec(t.arrived).text(" sectors, ").dec(t.errors).text(" errors, ").dec(t.seeks).text(" seeks");
        note(line.c_str());
    }
#endif
    void sound(const uint8_t* groups, uint8_t coding) override { s_sound.sector(groups, coding); }
    void attenuation(uint32_t values) override { s_sound.attenuation(values); }
    void silence() override { s_sound.stop(); }
} s_console;

// The registers are in the scratchpad.
cdi::System s_system(s_console, *reinterpret_cast<m68k::State*>(0x1f800000));
bool Console::hidden() { return s_system.shown() && !s_system.stopped(); }
video::Renderer s_renderer(g_app.gpu());

class MainScene final : public psyqo::Scene {
    void start(StartReason) override;
    void frame() override;
    bool m_done = false, m_stopped = false;
};

MainScene s_scene;

// The program has a field's time together with the drawing. New code is
// translated only early in that, at least one block in every field, and
// interpreted after that. So it takes some fields until all of the program is
// translated, but none of them takes much longer than it should.
constexpr uint32_t c_fieldLines = 263;
uint32_t s_fieldStart, s_drew;
bool s_translated, s_refused;
#ifdef M68K_JIT
bool mayTranslate() {
    const uint32_t end = c_fieldLines - 90;  // a block, and what is left to do after it
    if (s_translated && scanlines() - s_fieldStart + s_drew > end) {
        s_refused = true;
        return false;
    }
    s_translated = true;
    return true;
}
#endif
#ifdef STATS
uint32_t s_busy;  // scanlines spent in the program and its system calls
uint32_t s_drawing, s_waiting, s_colors, s_parts[unsigned(video::Part::Count)], s_took, s_most, s_fields, s_instructions, s_rows, s_words, s_pieces, s_runs;

// Every two seconds, what the time went to. All times are scanlines.
void speed() {
    static uint32_t s_frames, s_start, s_calls, s_steps, s_blocks;
    s_frames++;
    if (s_fields < 120) return;
    const uint32_t now = scanlines(), calls = s_system.calls();
    ramsyscall_printf("speed: %u fields, %u pictures, %u lines, %u in the longest\n", s_fields, s_frames, now - s_start, s_most);
    ramsyscall_printf("  program %u lines, %u instructions, %u calls", s_busy, s_instructions, calls - s_calls);
#ifdef M68K_JIT
    auto& t = m68k::jit::g_stats;
    ramsyscall_printf(", %u interpreted, %u new blocks of %u\n  interpreted:", t.steps - s_steps, t.blocks - s_blocks, t.blocks);
    s_steps = t.steps;
    s_blocks = t.blocks;
    ramsyscall_printf(" %u words, buffer full %u times, %u blocks again:", t.words, t.full, t.repeated);
    for (int n = 0; n < 6; n++) {
        unsigned best = 0;
        for (unsigned i = 1; i < 1024; i++) {
            if (t.kinds[i] > t.kinds[best]) best = i;
        }
        if (!t.kinds[best]) break;
        ramsyscall_printf(" %04x %u", best << 6, t.kinds[best]);
        t.kinds[best] = 0;
    }
    for (auto& k : t.kinds) k = 0;
#endif
    ramsyscall_printf("\n  picture %u lines, %u of them waiting, %u rows, %u words in %u pieces, %u runs, %u color tables\n", s_drawing, s_waiting, s_rows, s_words, s_pieces, s_runs, s_colors);
    static const char* const c_parts[] = {"tables", "sweep", "moved", "look", "tiles", "unpack", "colors", "wait", "draw", "end"};
    ramsyscall_printf("  of the picture:");
    for (unsigned i = 0; i < unsigned(video::Part::Count); i++) {
        ramsyscall_printf(" %s %u", c_parts[i], s_parts[i]);
        s_parts[i] = 0;
    }
    ramsyscall_printf("\n");
    {
        auto& d = s_system.display();
        ramsyscall_printf("  tables: %u rows, %u read again, %u of them the same, %u lines by hand:", d.rowCount, d.readCount, d.sameCount, d.slow);
        d.rowCount = d.readCount = d.sameCount = 0;
        for (int n = 0; n < 6; n++) {
            unsigned best = 0;
            for (unsigned i = 1; i < 256; i++) {
                if (d.codes[i] > d.codes[best]) best = i;
            }
            if (!d.codes[best]) break;
            ramsyscall_printf(" %02x %u", best, d.codes[best]);
            d.codes[best] = 0;
        }
        for (auto& c : d.codes) c = 0;
        d.slow = 0;
        ramsyscall_printf("\n");
    }
    auto& a = s_sound.stats;
    ramsyscall_printf("  sound %u lines so far, %u sectors, %u gaps, %u dropped\n", a.lines, a.sectors, a.gaps, a.dropped);
    ramsyscall_printf("  disc: %u waits for a buffer so far, %u0 ms", s_system.holds(), s_system.heldTime());
#if defined(DISC) && !defined(TRACK)
    ramsyscall_printf(", drive: %u sectors, %u seeks, %u pauses, %u strays, %u errors", s_drive.stats.sectors, s_drive.stats.seeks,
                      s_drive.stats.pauses, s_drive.stats.strays, s_drive.stats.errors);
#endif
    ramsyscall_printf("\n");
    s_frames = s_fields = s_busy = s_drawing = s_waiting = s_colors = s_most = s_instructions = s_rows = s_words = s_pieces = s_runs = 0;
    s_start = now;
    s_calls = calls;
}
#endif

void App::prepare() {
    psyqo::GPU::Configuration config;
    config.set(psyqo::GPU::Resolution::W368)
        .set(psyqo::GPU::VideoMode::NTSC)
        .set(psyqo::GPU::ColorMode::C15BITS)
        .set(psyqo::GPU::Interlace::PROGRESSIVE);
    gpu().initialize(config);
    video::widen(gpu());
#ifdef DISC
    m_cdrom.prepare();
#endif
}

void App::createScene() {
    m_font.uploadSystemFont(gpu());
    m_pad.initialize();
    pushScene(&s_scene);
}

void MainScene::start(StartReason) {
    ramsyscall_printf("ps1-cdi %s\n", VERSION);
    cdi::Guest::low = reinterpret_cast<uint32_t>(s_guest) & 0x1fffff;
    cdi::Guest::size = sizeof(s_guest);
#ifdef M68K_JIT
    m68k::jit::g_mayTranslate = mayTranslate;
#endif
#ifdef TRACE
    s_system.trace(true);
#endif
#ifdef DISC
#ifndef TRACK
    s_drive.reset();
#endif
#ifdef PROGRAM
    s_system.insert(PROGRAM);
#else
    s_system.insert();
#endif
#else
    if (const uint16_t e = s_system.load(c_module, sizeof(c_module))) {
            s_console.note(cdi::Line<64>().text("Not a program module: error ").dec(e).c_str());
        m_done = true;
    }
#endif
}

void MainScene::frame() {
#if defined(DISC) && !defined(TRACK)
    s_drive.field();
#endif
    s_sound.field();
    {
        // Select and L1 for half a second.
        typedef psyqo::AdvancedPad Pad;
        static uint32_t s_since, s_shown, s_until;
        static bool s_done;
        const uint32_t now = scanlines();
        bool all = g_app.m_pad.isPadConnected(Pad::Pad::Pad1a);
        for (auto b : {Pad::Button::Select, Pad::Button::L1}) all = all && g_app.m_pad.isButtonPressed(Pad::Pad::Pad1a, b);
        if (!all) {
            s_since = now;
            s_done = false;
        } else if (!s_done && now - s_since > c_linesPerSecond / 2) {
            s_done = true;
            s_system.blackBox("asked for");
        }
        if (s_shown != s_system.boxes()) {
            s_shown = s_system.boxes();
            s_until = now + c_linesPerSecond * 2;
            s_renderer.sign = true;
        }
        if (s_renderer.sign && int32_t(now - s_until) > 0) s_renderer.sign = false;
    }
    if (!m_done) {
        const uint32_t start = s_fieldStart = scanlines();
        s_translated = s_refused = false;
        const uint32_t most = s_drew < 180 ? 240 - s_drew : 60;
#ifdef STATS
        const uint32_t before = s_system.instructions();
#endif
        cdi::System::Status status;
        // The fields that the last frame took too much, for a program that counts them. It gets the
        // time to answer to the one before each.
        static uint32_t s_counted;  // when the last one began, as counted
        uint32_t fields = (start - s_counted + c_fieldLines / 2) / c_fieldLines;
        if (fields > 6) {
            fields = 1;
            s_counted = start;
        } else {
            if (fields == 0) fields = 1;
            s_counted += fields * c_fieldLines;
        }
#ifdef STATS
        s_fields += fields;
#endif
        for (; fields > 1; fields--) {
            s_system.run(1000);
            s_system.missedField();
        }
        do {
            // Interpreted code is slow, so look at the time more often then.
#ifdef M68K_JIT
            const uint32_t steps = m68k::jit::g_stats.steps;
#endif
            status = s_system.run(s_refused ? 300 : 2000);
#ifdef M68K_JIT
            if (m68k::jit::g_stats.steps - steps > 100) s_refused = true;
#endif
        } while (status == cdi::System::Status::Running && scanlines() - start < most);
#ifdef STATS
        const uint32_t took = scanlines() - start, count = s_system.instructions() - before;
        s_busy += s_took = took;
        s_instructions += count;
#endif
        if (status == cdi::System::Status::Exited) {
            s_console.note(cdi::Line<64>()
                               .text("exit status ")
                               .dec(s_system.exitCode())
                               .text(" after ")
                               .dec(s_system.calls())
                               .text(" system calls")
                               .c_str());
            m_done = true;
        } else if (status == cdi::System::Status::Stopped) {
            m_done = m_stopped = true;
            s_sound.stop();
#if defined(STATS) && defined(DISC)
            const auto& t = s_drive.stats;
            ramsyscall_printf("drive: %u sectors, %u seeks, %u pauses, %u errors, %u strays, disc kind %u%s\n", t.sectors, t.seeks,
                              t.pauses, t.errors, t.strays, unsigned(s_drive.kind()), s_drive.unlocked() ? ", unlocked" : "");
#endif
        }
    }
    if (s_system.shown() && !m_stopped) {  // why it stopped can be read then
        const uint32_t began = scanlines();
        s_renderer.begin();
        s_system.field(s_renderer);
#ifdef M68K_JIT
#ifdef STATS
        s_renderer.now(video::Part::Sweep);
#endif
        m68k::jit::sweep();
#endif
        s_renderer.end();
        const uint32_t drew = scanlines() - began;
        // The program can have the time of the waiting in the next field.
        s_drew = drew - s_renderer.stats.waiting;
#ifdef STATS
        s_drawing += drew;
        s_waiting += s_renderer.stats.waiting;
        s_colors += s_renderer.stats.colors;
        for (unsigned i = 0; i < unsigned(video::Part::Count); i++) s_parts[i] += s_renderer.stats.parts[i];
        if (s_took + drew > s_most) s_most = s_took + drew;
        s_rows += s_renderer.stats.rows;
        s_words += s_renderer.stats.words;
        s_pieces += s_renderer.stats.pieces;
        s_runs += s_renderer.stats.runs;
        speed();
#endif
    } else {
        gpu().clear();
        s_terminal.draw(gpu());
    }
}

}  // namespace

// Every assert of psyqo ends here first (see -wrap in the Makefile): what led to it goes to the log.
extern "C" [[noreturn]] void __real__ZN5psyqo6Kernel8Internal5abortEPKcSt15source_location(const char*, std::source_location);
extern "C" [[noreturn]] void __wrap__ZN5psyqo6Kernel8Internal5abortEPKcSt15source_location(const char* why, std::source_location at) {
    static bool s_again = false;
    if (!s_again) {
        s_again = true;
        psyqo::Kernel::fastEnterCriticalSection();
        s_system.blackBox(why);
    }
    __real__ZN5psyqo6Kernel8Internal5abortEPKcSt15source_location(why, at);
}

int main() { return g_app.run(); }
