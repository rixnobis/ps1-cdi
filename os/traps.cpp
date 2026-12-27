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
// Trap handlers: modules that a program links to one of its TRAP instructions, 1 to 15, and
// whose routines run on the program's own stack and with its registers.

#include "os/module.hh"
#include "os/system.hh"
#include "os/text.hh"

namespace cdi {

using namespace header;

namespace {

constexpr uint16_t c_library = 0x0b00;

// The ones that every player has in its ROM.
bool same(const char* name, const char* known) {
    while (*name && (*name | 32) == *known) name++, known++;
    return !*name && !*known;
}

}  // namespace

uint16_t System::linkTrap() {
    const uint32_t number = m_cpu.d[0] & 0xffff;
    if (number == 0 || number >= c_traps) return error::BadTrap;
    Trap& trap = m_self.trap[number];
    if (!m_cpu.a[0] || (range(m_cpu.a[0], 1) && !Guest::get8(m_cpu.a[0]))) {
        unlinkTrap(trap);
        return 0;
    }
    if (trap.kind != Trap::None) return error::BadTrap;

    // One that the program has loaded counts more than one of the player.
    char name[64];
    uint32_t end;
    if (!pathName(m_cpu.a[0], name, sizeof(name), &end)) return error::BadPathName;
    uint32_t module = m_boot.kind == Kind::Closed && !m_progress ? findModule(name, c_library) : 0;
    if (!module) {
        trap.kind = same(name, "math") ? Trap::Math : same(name, "cio") ? Trap::Library : Trap::None;
        if (trap.kind != Trap::None) {
            if (trap.kind == Trap::Library && !(trap.data = libraryData())) {
                trap.kind = Trap::None;
                return error::MemoryFull;
            }
            m_cpu.a[0] = end;
            m_cpu.a[1] = m_cpu.a[2] = 0;
            return 0;
        }
        if (const Error e = loadFile(name, m_self.execution)) return e;
        module = m_loaded;
    }
    if (Guest::get16(module + M_Type) >> 8 != c_library >> 8 || Guest::get32(module + M_Size) < 0x50) {
        if (!fileOf(module)->links) unlink(module);
        return error::NonExecutable;
    }

    fileOf(module)->links++;
    const uint32_t own = Guest::get32(module + M_Data), more = m_cpu.d[1];
    uint32_t data = 0;
    Error e = own > Guest::size || more > Guest::size ? error::MemoryFull : 0;
    if (!e && own + more) {
        const uint32_t total = (own + more + 15) & ~15;
        data = allocate(total);
        e = data ? initialize(module, data, total) : error::MemoryFull;
    }
    if (e) {
        if (data) release(data);
        unlink(module);
        return e;
    }
    trap = {Trap::Module, module, data};
    m_cpu.a[0] = end;
    m_cpu.a[1] = module + Guest::get32(module + M_Entry);
    m_cpu.a[2] = module;
    const uint32_t first = Guest::get32(module + M_Start);
    if (!first) return 0;
    if (!push(0, m_cpu.pc)) return 0;
    m_cpu.a[6] = data ? data + 0x8000 : 0;
    m_cpu.pc = module + first;
    m_cpu.c = 0;
    if (m_trace) note(Line<64>().text("  -> its first routine, at ").hex(m_cpu.pc).c_str());
    return c_restored;
}

void System::unlinkTrap(Trap& trap) {
    if (trap.data) release(trap.data);
    if (trap.kind == Trap::Module) unlink(trap.module);
    trap = {};
}

void System::unlinkTraps(Process& p) {
    for (auto& t : p.trap) unlinkTrap(t);
}

// What the routines of a trap handler find on the stack: a6 of the program, the function and the
// number of the vector, and where the program goes on.
bool System::push(uint32_t code, uint32_t pc) {
    const uint32_t at = m_cpu.a[7] - 12;
    if ((at & 1) || !range(at, 12)) {
        stop("no stack for a trap handler");
        return false;
    }
    Guest::put32(at, m_cpu.a[6]);
    Guest::put32(at + 4, code);
    Guest::put32(at + 8, pc);
    m_cpu.a[7] = at;
    return true;
}

// The program is at a TRAP that is not a system call. A word with the number of a function follows.
void System::trapped() {
    const unsigned number = m_cpu.trap;
    const uint32_t function = Guest::get16(m_cpu.pc);
    const Trap& trap = m_self.trap[number];
    if (trap.kind == Trap::Module) {
        if (!push(function << 16 | (32 + number), m_cpu.pc + 2)) return;
        m_cpu.a[6] = trap.data ? trap.data + 0x8000 : 0;
        m_cpu.pc = trap.module + Guest::get32(trap.module + M_Entry);
        return;
    }
    if (trap.kind == Trap::Math && math(function)) {
        m_cpu.pc += 2;
        return;
    }
    if (trap.kind == Trap::Library && function < c_libraryCall) {
        m_cpu.pc += 2;
        m_self.call = c_libraryCall | function;
        m_calls++;
        if (m_trace) traceCall(m_self.call);
        record(m_self.call, m_cpu.d[0], m_cpu.d[1]);
        m_progress = m_work = 0;
        finish(library(function));
        return;
    }
    // A program can link a handler when it needs it for the first time.
    const uint32_t routine = Guest::get32(m_self.module + M_Default);
    if (trap.kind == Trap::None && routine) {
        if (push(function << 16 | (32 + number), m_cpu.pc + 2)) m_cpu.pc = m_self.module + routine;
        return;
    }
    stopTrap(function);
}

// For a function that is not there.
void System::stopTrap(uint32_t function) {
    const auto kind = m_self.trap[m_cpu.trap].kind;
    char name[12];
    libraryName(function, name);
    Line<80> line;
    line.text(kind == Trap::Math ? "the math module" : kind == Trap::Library ? "the C library module" : "a trap without a handler");
    line.text(", trap #").dec(m_cpu.trap).text(", function ").hex(function, 4);
    if (kind == Trap::Library) line.put(' ').text(name);
    stop(line.c_str());
    line = {};
    line.text("  sp");
    for (int i = 0; i < 4; i++) line.put(' ').hex(longAt(m_cpu.a[7] + i * 4), 8);
    note(line.c_str());
}

}  // namespace cdi
