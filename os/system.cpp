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

#include "os/system.hh"

#include "m68k/jit.hh"

#include "os/text.hh"

namespace cdi {

namespace {

uint32_t moduleCrc(uint32_t at, uint32_t size) {
    uint32_t crc = 0xffffff;
    while (size--) {
        crc ^= Guest::get8(at++) << 16;
        for (int i = 0; i < 8; i++) crc = (crc << 1) ^ ((crc & 0x800000) ? 0x800063 : 0);
        crc &= 0xffffff;
    }
    return crc;
}

}  // namespace

uint16_t System::load(const uint8_t* module, uint32_t size, const char* parameters) {
    reset();
    m_module = allocate(size);
    if (!m_module) return error::MemoryFull;
    for (uint32_t i = 0; i < size; i++) Guest::put8(m_module + i, module[i]);
    return start(size, parameters);
}

void System::reset() {
    m_cpu = {};
    m_calls = m_instructions = m_exitCode = 0;
    m_signalHandler = 0;
    m_signals = m_masked = m_lineSignal = 0;
    m_awake = m_forever = false;
    m_play = {};
    m_wait = Wait::Nothing;
    m_mount = Mount::None;
    m_stopped = m_exited = false;
    resetMemory();
    resetPaths();
    resetVideo();
    resetSound();
}

// Makes a process of the module at m_module.
uint16_t System::start(uint32_t fileSize, const char* parameters) {
    const uint32_t module = m_module;
    auto be16 = [](uint32_t at) { return Guest::get16(at); };
    auto be32 = [](uint32_t at) { return Guest::get32(at); };
    if (fileSize < 0x48 || be16(module) != 0x4afc) return error::BadModuleId;
    uint32_t parity = 0;
    for (int i = 0; i < 0x30; i += 2) parity ^= be16(module + i);
    if (parity != 0xffff) return error::BadModuleHeader;
    const uint32_t size = be32(module + 4);
    if (size > fileSize || size < 0x48) return error::BadModuleId;
    if (moduleCrc(module, size) != 0x800fe3) return error::BadModuleCrc;
    if (be16(module + 0x12) != 0x0101) return error::NonExecutable;

#ifdef M68K_JIT
    m68k::jit::reset(m_cpu);
#endif

    // The data area, the stack above it, and the parameters on top.
    const uint32_t entry = be32(module + 0x30), data = be32(module + 0x38), stack = be32(module + 0x3c);
    uint32_t length = 0;
    while (parameters[length]) length++;
    length++;  // a carriage return ends them
    const uint32_t total = (data + stack + length + 256 + 15) & ~15;
    const uint32_t base = allocate(total);
    if (!base) return error::MemoryFull;
    for (uint32_t i = 0; i < total; i += 2) Guest::put16(base + i, 0);

    // Initialized data: where it goes, how much, the bytes.
    const uint32_t init = be32(module + 0x40);
    if (init) {
        if (init > size - 8) return error::BadModuleHeader;
        const uint32_t to = be32(module + init), count = be32(module + init + 4);
        if (count > size - init - 8 || to > total || count > total - to) return error::BadModuleHeader;
        for (uint32_t i = 0; i < count; i++) Guest::put8(base + to + i, Guest::get8(module + init + 8 + i));
    }
    // Pointers in it: first the ones into the module, then the ones into the
    // data area. Each group has the upper half of its offsets, a count, and the
    // lower halves; a long zero ends a table.
    uint32_t refs = be32(module + 0x44);
    if (refs) {
        for (int table = 0; table < 2; table++) {
            const uint32_t add = table ? base : m_module;
            while (true) {
                if (refs > size - 4) return error::BadModuleHeader;
                const uint32_t high = be16(module + refs), count = be16(module + refs + 2);
                refs += 4;
                if (high == 0 && count == 0) break;
                for (uint32_t i = 0; i < count; i++, refs += 2) {
                    if (refs > size - 2) return error::BadModuleHeader;
                    const uint32_t at = (high << 16) | be16(module + refs);
                    if (at > total - 4 || (at & 1)) return error::BadModuleHeader;
                    Guest::put32(base + at, Guest::get32(base + at) + add);
                }
            }
        }
    }

    const uint32_t top = base + total, text = (top - length) & ~1;
    for (uint32_t i = 0; i + 1 < length; i++) Guest::put8(text + i, parameters[i]);
    Guest::put8(text + length - 1, '\r');

    m_cpu.d[0] = 2;  // process
    m_cpu.d[2] = 128;  // priority
    m_cpu.d[3] = 3;  // paths
    m_cpu.d[5] = length;
    m_cpu.d[6] = total;
    m_cpu.a[1] = top;
    m_cpu.a[3] = m_module;
    m_cpu.a[5] = text;
    m_cpu.a[6] = base + 0x8000;  // so that signed offsets reach 64K
    m_cpu.a[7] = text;
    m_cpu.pc = m_module + entry;
    return error::None;
}

void System::stop(const char* what) {
    m_stopped = true;
    Line<160> line;
    line.text("Stopped: ").text(what);
    m_platform.note(line.c_str());
    line = {};
    line.text("  pc ").hex(m_cpu.at);
    if (m_cpu.at - m_module < Guest::size) line.text(" (module + ").hex(m_cpu.at - m_module).text(")");
    line.text(", opcode ").hex(m_cpu.op, 4);
    m_platform.note(line.c_str());
    for (int half = 0; half < 4; half++) {
        line = {};
        line.text(half < 2 ? "  d" : "  a").dec((half & 1) * 4);
        const uint32_t* r = (half < 2 ? m_cpu.d : m_cpu.a) + (half & 1) * 4;
        for (int i = 0; i < 4; i++) line.put(' ').hex(r[i], 8);
        m_platform.note(line.c_str());
    }
}

// One line with the name of a call and its arguments.
void System::describe(uint16_t code) {
    Line<160> line;
    const CallInfo* info = callInfo(code);
    if (!info) {
        line.text("call ").hex(code, 2);
        m_platform.note(line.c_str());
        return;
    }
    line.text(info->name).put('(');
    const char* p = info->inputs;
    while (*p) {
        const bool address = p[0] == 'a';
        const uint32_t v = (address ? m_cpu.a : m_cpu.d)[p[1] - '0'];
        line.put(p[0]).put(p[1]).put('=');
        p += 2;
        switch (*p) {
            case 'b':
                line.hex(v & 0xff);
                p++;
                break;
            case 'w':
                line.hex(v & 0xffff);
                p++;
                break;
            case 'c':
                if (const char* name = statName(v)) {
                    line.text(name);
                } else {
                    line.hex(v & 0xffff);
                }
                p++;
                break;
            case 's':
                line.put('"');
                for (uint32_t at = v; range(at, 1) && at < v + 40; at++) {
                    const char c = Guest::get8(at);
                    if (c < 32) break;
                    line.put(c);
                }
                line.put('"');
                p++;
                break;
            default:
                line.hex(v);
        }
        if (*p == ' ') {
            line.text(", ");
            p++;
        }
    }
    line.put(')');
    m_platform.note(line.c_str());
}

// A system call takes about as long as this many instructions. An estimate, so
// that a program that does little else still comes back in time.
constexpr int32_t c_callCost = 10;

System::Status System::run(int32_t instructions) {
    if (m_exited) return Status::Exited;
    if (m_stopped) return Status::Stopped;
    play();
    playMap();
    if (m_wait == Wait::Until) {
        const int32_t left = m_forever ? 0 : m_until - m_platform.ticks();
        if (!signaled() && (m_forever || left > 0)) return Status::Waiting;
        m_cpu.d[0] = left > 0 ? left : 0;
        m_awake = false;
        m_wait = Wait::Nothing;
    }
    if (m_wait == Wait::Event) {
        // A signal ends this too, and the value of the event is still a zero then.
        if (!m_event && !signaled()) return Status::Waiting;
        m_cpu.d[1] = m_event;
        m_awake = false;
        m_wait = Wait::Nothing;
    }
    if (m_wait == Wait::Boot) {
        const Error e = boot();
        if (e == c_again) return Status::Waiting;
        if (e) {
            m_stopped = true;
            m_platform.note(Line<64>().text("Can't start a program from the disc: error ").dec(e).c_str());
            return Status::Stopped;
        }
        m_wait = Wait::Nothing;
    }
    if (m_wait == Wait::Call) {
        m_wait = Wait::Nothing;
        finish(dispatch(m_call));
        if (m_stopped) return Status::Stopped;
        if (m_wait != Wait::Nothing) return Status::Waiting;
    }
    while (instructions > 0) {
        intercept();
        if (m_exited) return Status::Exited;
        if (m_stopped) return Status::Stopped;
#ifdef M68K_JIT
        const m68k::Stop why = m68k::jit::run(m_cpu, instructions);
#else
        const m68k::Stop why = m68k::run<Guest>(m_cpu, instructions);
#endif
        const uint32_t count = m68k::executed(m_cpu, instructions);
        m_instructions += count;
        instructions -= count + c_callCost;
        if (why == m68k::Stop::Budget) return Status::Running;
        if (why != m68k::Stop::Trap) {
            Line<96> line;
            line.text(m68k::describe(why));
            if (why == m68k::Stop::BadRead || why == m68k::Stop::BadWrite || why == m68k::Stop::BadJump ||
                why == m68k::Stop::OddAddress) {
                line.text(", address ").hex(m_cpu.address);
            }
            stop(line.c_str());
            return Status::Stopped;
        }
        if (m_cpu.trap != 0) {
            Line<64> line;
            line.text("trap #").dec(m_cpu.trap).text(" has no handler");
            stop(line.c_str());
            return Status::Stopped;
        }
        const uint16_t code = Guest::get16(m_cpu.pc);
        m_cpu.pc += 2;
        m_calls++;
        if (m_trace) describe(code);
        m_call = code;
        m_progress = 0;
        finish(dispatch(code));
        if (m_stopped) return Status::Stopped;
        if (m_exited) return Status::Exited;
        if (m_wait != Wait::Nothing) return Status::Waiting;
    }
    return Status::Running;
}

void System::finish(uint16_t e) {
    if (e == c_again) {
        m_wait = Wait::Call;
        return;
    }
    if (e == c_restored) return;
    m_cpu.c = e != 0;
    if (!e) return;
    m_cpu.d[1] = (m_cpu.d[1] & 0xffff0000) | e;
    if (m_trace) m_platform.note(Line<32>().text("  -> error ").dec(e).c_str());
}

uint16_t System::dispatch(uint16_t code) {
    auto& d = m_cpu.d;
    auto& a = m_cpu.a;
    switch (code) {
        case call::Exit:
            m_exited = true;
            m_exitCode = d[1] & 0xffff;
            return 0;
        case call::ID:
            d[0] = 2;
            d[1] = 0;
            d[2] = 128;
            return 0;
        case call::Time:
            return time();
        case call::Sleep:
            return sleep();
        case call::Icpt:
            m_signalHandler = a[0];
            m_signalData = a[6];
            return 0;
        case call::Send:
            // There is only this one process. Zero means all the others.
            if ((d[0] & 0xffff) > 2 || (d[0] & 0xffff) == 1) return error::BadProcess;
            if (d[0] & 0xffff) {
                if (d[1] & 0xffff) {
                    send(d[1]);
                } else {
                    m_exited = true;
                    m_exitCode = 0;
                }
            }
            return 0;
        case call::SigMask:
            if (d[0]) return error::IllegalParameter;
            if (d[1] == 0) {
                m_masked = 0;
            } else if (d[1] == 1) {
                m_masked++;
            } else if (d[1] == 0xffffffff) {
                if (m_masked) m_masked--;
            } else {
                return error::IllegalParameter;
            }
            return 0;
        case call::RTE:
            return returnFromIntercept();
        case call::SRqMem:
        case call::SRqCMem: {
            // The two video banks have a color of their own on a CD-i player.
            // Here all of memory is the same.
            uint32_t size = d[0];
            if (size == 0xffffffff) size = largest();
            const uint32_t at = allocate(size);
            if (!at) return error::MemoryFull;
            d[0] = (size + 15) & ~15;
            a[2] = at;
            return 0;
        }
        case call::SRtMem:
            return release(a[2]) ? 0 : error::IllegalParameter;
        case call::Event:
            return event();
        case call::SetSys:
            // Variables of the kernel, by offset. The C library's malloc reads
            // this one and rounds it up to a count of its blocks: it has to be
            // the smallest size of an allocation.
            if ((d[0] & 0xffff) == 0x7c && (d[1] & 0x80000000)) {
                d[2] = 16;
                return 0;
            }
            break;
        case call::Link:
            return error::ModuleNotFound;
        case call::Dup:
        case call::Create:
        case call::Open:
        case call::MakDir:
        case call::ChgDir:
        case call::Delete:
        case call::Seek:
        case call::Read:
        case call::Write:
        case call::ReadLn:
        case call::WritLn:
        case call::GetStt:
        case call::SetStt:
        case call::Close:
            return callPath(code);
    }
    describe(code);
    stop("this system call is not there yet");
    return 0;
}

// The clock starts at midnight of January 1st, 1995, a Sunday.
uint16_t System::time() {
    auto& d = m_cpu.d;
    constexpr uint32_t c_julian = 2449719, c_weekday = 0;
    const uint32_t format = d[0] & 0xffff, now = m_platform.ticks(), seconds = now / 100;
    const uint32_t days = seconds / 86400, second = seconds % 86400;
    if (format > 3) return error::IllegalParameter;
    if (format & 1) {
        d[0] = second;
        d[1] = c_julian + days;
    } else {
        // A PlayStation is not left on for a month.
        d[0] = (second / 3600) << 16 | (second / 60 % 60) << 8 | second % 60;
        d[1] = 1995 << 16 | 1 << 8 | (1 + days);
    }
    d[2] = (c_weekday + days) % 7;
    if (format & 2) d[3] = 100 << 16 | now % 100;
    return 0;
}

uint16_t System::sleep() {
    auto& d = m_cpu.d;
    m_masked = 0;
    uint32_t ticks = d[0];
    m_forever = ticks == 0;
    if (ticks & 0x80000000) {  // 256ths of a second
        ticks &= 0x7fffffff;
        ticks = ticks / 256 * 100 + (ticks % 256 * 100 + 255) / 256;
    }
    if (signaled()) {
        m_awake = false;
        return 0;
    }
    if (m_forever && !m_play.path && !m_output.map && !m_lineSignal && !m_pointers[0].signal && !m_pointers[1].signal) {
        stop("F$Sleep with no end, and nothing can wake the program up");
        return 0;
    }
    m_until = m_platform.ticks() + ticks;
    m_wait = Wait::Until;
    return 0;
}

void System::send(uint16_t signal) {
    if (!signal) return;  // in the blocks of the drivers that is none
    if (m_trace) m_platform.note(Line<32>().text("signal ").dec(signal).c_str());
    if (signal == 1) {
        m_awake = true;
        return;
    }
    if (m_signals == c_signals) {
        stop("too many signals that the program doesn't take");
        return;
    }
    m_queue[m_signals++] = signal;
}

// What a signal takes on the program's stack: d0 to d7, a0 to a6, pc, the
// flags, and a mark, for F$RTE to know it by. It has the size that the manual
// gives, the order is ours.
constexpr uint32_t c_frame = 70, c_mark = 0x53696721;

// Has the program's routine called for the first signal in the queue.
void System::intercept() {
    if (!m_signals || m_masked) return;
    const uint16_t signal = m_queue[0];
    m_signals--;
    for (unsigned i = 0; i < m_signals; i++) m_queue[i] = m_queue[i + 1];
    if (!m_signalHandler) {
        m_exited = true;
        m_exitCode = signal;
        return;
    }
    const uint32_t at = m_cpu.a[7] - c_frame;
    if ((at & 1) || !range(at, c_frame)) {
        stop("no stack for a signal");
        return;
    }
    for (int i = 0; i < 8; i++) Guest::put32(at + i * 4, m_cpu.d[i]);
    for (int i = 0; i < 7; i++) Guest::put32(at + 32 + i * 4, m_cpu.a[i]);
    // A flag that nobody reads anymore can hold anything.
    const uint32_t flags = (m_cpu.x & 1) << 4 | m_cpu.n >> 31 << 3 | (m_cpu.z == 0) << 2 | m_cpu.v >> 31 << 1 | (m_cpu.c & 1);
    Guest::put32(at + 60, m_cpu.pc);
    Guest::put16(at + 64, flags);
    Guest::put32(at + 66, c_mark);
    m_masked = 1;
    m_cpu.a[7] = at;
    m_cpu.d[1] = signal;
    m_cpu.a[6] = m_signalData;
    m_cpu.pc = m_signalHandler;
}

uint16_t System::returnFromIntercept() {
    const uint32_t at = m_cpu.a[7];
    if ((at & 1) || !range(at, c_frame) || Guest::get32(at + 66) != c_mark) {
        stop("F$RTE without a signal");
        return 0;
    }
    for (int i = 0; i < 8; i++) m_cpu.d[i] = Guest::get32(at + i * 4);
    for (int i = 0; i < 7; i++) m_cpu.a[i] = Guest::get32(at + 32 + i * 4);
    m_cpu.pc = Guest::get32(at + 60);
    m_cpu.ccr(Guest::get16(at + 64));
    m_cpu.a[7] = at + c_frame;
    m_masked = 0;
    return c_restored;
}

}  // namespace cdi
