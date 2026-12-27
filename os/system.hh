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

// One OS-9 process and the system calls it makes, answered natively.

#pragma once

#include <stdint.h>

#include "m68k/bus.hh"
#include "m68k/m68k.hh"
#include "os/calls.hh"
#include "os/display.hh"

namespace cdi {

typedef m68k::GuestBus Guest;

// What the system needs from the machine it runs on.
struct Platform {
    // Text the program writes to its terminal. Lines end in '\n'.
    virtual void print(const char* text, uint32_t length) = 0;
    // One line of the loader's own: the call trace, and why a program stopped.
    virtual void note(const char* line) = 0;
    // Hundredths of a second since the start.
    virtual uint32_t ticks() = 0;
    // The buttons of a pointing device, button 1 in bit 0, and how far it moved
    // since the last call, in high resolution pixels (half of a normal one).
    virtual uint32_t pointer(unsigned device, int& dx, int& dy) = 0;
};

class System {
  public:
    enum class Status : uint8_t {
        Running,  // used up its instructions
        Waiting,  // blocked in a call; run() again after a field
        Exited,   // F$Exit, with exitCode()
        Stopped,  // something this system can't do; a note says what
    };

    // The registers are the caller's, who may have fast memory for them.
    System(Platform& platform, m68k::State& cpu) : m_platform(platform), m_cpu(cpu) {}

    // Guest memory is [low, low + size); it has to be set up before load().
    // Takes a program module, checks it and does what F$Fork does. Returns an
    // OS-9 error code.
    uint16_t load(const uint8_t* module, uint32_t size, const char* parameters = "");
    Status run(int32_t instructions);
    // Has to be called once for every field of video. Hands the picture to the
    // sink, if the program shows one.
    void field(Display::Sink&);
    bool shown() const { return m_display.plane[0].field || m_display.plane[1].field; }
    // Lines of the television: 280 for a 625-line one, 240 for 525. Set it
    // before load().
    void lines(int count) { m_lines = count; }

    void trace(bool on) { m_trace = on; }
    uint32_t exitCode() const { return m_exitCode; }
    const m68k::State& cpu() const { return m_cpu; }
    uint32_t calls() const { return m_calls; }
    uint32_t instructions() const { return m_instructions; }

  private:
    typedef uint16_t Error;

    struct Block {
        uint32_t at, size;
        bool used;
    };
    struct File {
        char name[29];
        bool used;
        uint32_t at, size, room;  // the contents, in guest memory
    };
    enum class Kind : uint8_t { Closed, Terminal, File, Video, Pointer };
    struct Path {
        Kind kind;
        uint8_t mode;
        uint8_t file;  // or which pointing device
        uint32_t position;
    };
    enum class Wait : uint8_t { Nothing, Until, Event };
    struct Table {
        uint32_t at;  // 0 when free
        uint16_t count;
        uint8_t plane;
        bool lines, high;
    };
    struct Pointer {
        int x, y, originX, originY;
        uint32_t buttons;
    };

    Error dispatch(uint16_t code);
    void describe(uint16_t code);
    void stop(const char* what);
    bool range(uint32_t at, uint32_t size) const { return at - Guest::low <= Guest::size && Guest::size - (at - Guest::low) >= size; }

    // memory.cpp
    void resetMemory();
    uint32_t allocate(uint32_t size);
    uint32_t largest() const;
    bool release(uint32_t at);

    // files.cpp
    void resetPaths();
    Path* path();
    Error callPath(uint16_t code);
    Error open(bool create);
    Error remove();
    Error read(bool line);
    Error write(bool line);
    Error seek();
    Error getStat();
    Error setStat();
    int findFile(const char* name) const;
    bool grow(File& file, uint32_t size);
    bool pathName(uint32_t at, char* out, unsigned size, uint32_t* end) const;

    // video.cpp
    void resetVideo();
    Table* table(uint32_t id, bool lines);
    uint32_t cell(const Table&, uint32_t line, uint32_t column) const;
    Error createTable(bool lines);
    Error displayControl();
    Error cursorControl();
    Error pointer(Path&, bool set);
    Error event();
    void stopAt(const char* group, uint32_t function);

    Error time();
    Error sleep();

    Platform& m_platform;
    m68k::State& m_cpu;
    uint32_t m_module = 0, m_calls = 0, m_instructions = 0, m_exitCode = 0, m_until = 0;
    uint32_t m_signalHandler = 0, m_signalData = 0;
    Wait m_wait = Wait::Nothing;
    bool m_trace = false, m_stopped = false, m_exited = false, m_event = false;
    int m_lines = 240;

    static constexpr unsigned c_blocks = 128, c_files = 16, c_paths = 32, c_tables = 32, c_pointers = 2;
    static constexpr uint32_t c_lineEvent = 0x10001;
    Block m_blocks[c_blocks];
    unsigned m_blockCount = 0;
    File m_files[c_files];
    Path m_paths[c_paths];
    Table m_tables[c_tables];
    Pointer m_pointers[c_pointers];
    Display m_display;
};

}  // namespace cdi
