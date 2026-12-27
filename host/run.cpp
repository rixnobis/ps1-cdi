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

// Runs a CD-i program module on a PC: run [-v] <module> [parameters]
// -v prints every system call.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "os/system.hh"

namespace {

struct Pc final : cdi::Platform {
    void print(const char* text, uint32_t length) override { fwrite(text, 1, length, stdout); }
    void note(const char* line) override {
        fflush(stdout);
        fprintf(stderr, "[%s]\n", line);
    }
    uint32_t ticks() override {
        timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        if (!m_start) m_start = t.tv_sec;
        return (t.tv_sec - m_start) * 100 + t.tv_nsec / 10000000;
    }
    time_t m_start = 0;
};

}  // namespace

int main(int argc, char** argv) {
    int arg = 1;
    const bool verbose = argc > 1 && !strcmp(argv[1], "-v");
    if (verbose) arg++;
    if (arg >= argc) return fprintf(stderr, "usage: run [-v] <module> [parameters]\n"), 2;
    FILE* f = fopen(argv[arg], "rb");
    if (!f) return perror(argv[arg]), 2;
    static uint8_t module[1 << 20];
    const size_t size = fread(module, 1, sizeof(module), f);
    fclose(f);

    // The same room as on a console.
    cdi::Guest::low = 0x80000;
    cdi::Guest::size = 0x170000;
    cdi::Guest::base = (uint8_t*)calloc(1, 0x200000);

    static Pc pc;
    static cdi::System system(pc);
    system.trace(verbose);
    if (const uint16_t e = system.load(module, size, arg + 1 < argc ? argv[arg + 1] : "")) {
        return fprintf(stderr, "can't load %s: error %u\n", argv[arg], e), 2;
    }
    while (true) {
        switch (system.run(100000)) {
            case cdi::System::Status::Running:
                break;
            case cdi::System::Status::Waiting:
                usleep(20000);
                system.field();
                break;
            case cdi::System::Status::Exited:
                fflush(stdout);
                fprintf(stderr, "[exit status %u after %u system calls]\n", system.exitCode(), system.calls());
                return system.exitCode();
            case cdi::System::Status::Stopped:
                return 255;
        }
    }
}
