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
};

class System {
  public:
    enum class Status : uint8_t {
        Running,  // used up its instructions
        Waiting,  // blocked in a call; run() again after a field
        Exited,   // F$Exit, with exitCode()
        Stopped,  // something this system can't do; a note says what
    };

    explicit System(Platform& platform) : m_platform(platform) {}

    // Guest memory is [low, low + size); it has to be set up before load().
    // Takes a program module, checks it and does what F$Fork does. Returns an
    // OS-9 error code.
    uint16_t load(const uint8_t* module, uint32_t size, const char* parameters = "");
    Status run(int32_t instructions);
    // Tells the system that a field of video has passed.
    void field() { m_fields++; }

    void trace(bool on) { m_trace = on; }
    uint32_t exitCode() const { return m_exitCode; }
    const m68k::State& cpu() const { return m_cpu; }
    uint32_t calls() const { return m_calls; }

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
    enum class Kind : uint8_t { Closed, Terminal, File };
    struct Path {
        Kind kind;
        uint8_t mode;
        uint8_t file;
        uint32_t position;
    };
    enum class Wait : uint8_t { Nothing, Until };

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

    Error time();
    Error sleep();

    Platform& m_platform;
    m68k::State m_cpu;
    uint32_t m_module = 0, m_fields = 0, m_calls = 0, m_exitCode = 0, m_until = 0;
    uint32_t m_signalHandler = 0, m_signalData = 0;
    Wait m_wait = Wait::Nothing;
    bool m_trace = false, m_stopped = false, m_exited = false;

    static constexpr unsigned c_blocks = 128, c_files = 16, c_paths = 32;
    Block m_blocks[c_blocks];
    unsigned m_blockCount = 0;
    File m_files[c_files];
    Path m_paths[c_paths];
};

}  // namespace cdi
