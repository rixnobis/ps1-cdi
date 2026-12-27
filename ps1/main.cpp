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
// terminal on the screen and on the debug output.

#include <stdint.h>

#include "common/hardware/counters.h"
#include "common/syscalls/syscalls.h"
#include "module.h"
#include "os/system.hh"
#include "os/text.hh"
#include "psyqo/application.hh"
#include "psyqo/font.hh"
#include "psyqo/gpu.hh"
#include "psyqo/hardware/cpu.hh"
#include "psyqo/scene.hh"

namespace {

// The program's memory. Its addresses are this array's own physical ones, so
// a pointer of the program is a pointer here.
alignas(16) uint8_t s_guest[0x160000];

class App final : public psyqo::Application {
    void prepare() override;
    void createScene() override;

  public:
    psyqo::Font<> m_font;
};

App g_app;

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
            g_app.m_font.print(gpu, line, {{.x = 0, .y = int16_t(8 + i * 16)}},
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
        if (!m_quiet) {
            for (; *line; line++) s_terminal.put(*line);
            s_terminal.put('\n');
        }
    }
    uint32_t ticks() override {
        const uint32_t now = scanlines();
        return now / c_linesPerSecond * 100 + now % c_linesPerSecond * 100 / c_linesPerSecond;
    }
    bool m_quiet = true;
} s_console;

cdi::System s_system(s_console);

class MainScene final : public psyqo::Scene {
    void start(StartReason) override;
    void frame() override;
    bool m_done = false;
};

MainScene s_scene;

void App::prepare() {
    psyqo::GPU::Configuration config;
    config.set(psyqo::GPU::Resolution::W320)
        .set(psyqo::GPU::VideoMode::NTSC)
        .set(psyqo::GPU::ColorMode::C15BITS)
        .set(psyqo::GPU::Interlace::PROGRESSIVE);
    gpu().initialize(config);
}

void App::createScene() {
    m_font.uploadSystemFont(gpu());
    pushScene(&s_scene);
}

void MainScene::start(StartReason) {
    cdi::Guest::low = reinterpret_cast<uint32_t>(s_guest) & 0x1fffff;
    cdi::Guest::size = sizeof(s_guest);
#ifdef TRACE
    s_system.trace(true);
#endif
    if (const uint16_t e = s_system.load(c_module, sizeof(c_module))) {
        s_console.m_quiet = false;
        s_console.note(cdi::Line<64>().text("Not a program module: error ").dec(e).c_str());
        m_done = true;
    }
}

void MainScene::frame() {
    if (!m_done) {
        s_system.field();
        const uint32_t start = scanlines();
        cdi::System::Status status;
        do {
            status = s_system.run(2000);
        } while (status == cdi::System::Status::Running && scanlines() - start < 200);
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
            m_done = true;
        }
    }
    gpu().clear();
    s_terminal.draw(gpu());
}

}  // namespace

int main() { return g_app.run(); }
