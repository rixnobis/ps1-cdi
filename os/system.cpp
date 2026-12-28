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

#include "os/calendar.hh"
#include "os/system.hh"

#include "m68k/jit.hh"

#include "os/text.hh"

namespace cdi {

uint16_t System::load(const uint8_t* module, uint32_t size, const char* parameters) {
    reset();
    uint32_t at = allocate(size, 0, c_bankB);
    if (!at) at = allocate(size, 0);
    if (!at) return error::MemoryFull;
    for (uint32_t i = 0; i < size; i++) Guest::put8(at + i, module[i]);
    if (const Error e = addModules(at, size)) return e;
    return begin(at, parameters);
}

// The first process, with the module at that address.
uint16_t System::begin(uint32_t module, const char* parameters) {
    uint32_t length = 0;
    while (parameters[length] && length + 1 < sizeof(m_parameters)) {
        m_parameters[length] = parameters[length];
        length++;
    }
    m_parameters[length++] = '\r';
    const Error e = start(m_self, module, 0, length, c_bankB);
    m_cpu = m_self.cpu;
    listModules();
    return e;
}

void System::reset() {
    m_cpu = {};
    m_firstDay = c_firstDay;
    m_firstTime = c_firstTime;
    m_lowReads = m_mathNotes = m_calls = m_instructions = m_exitCode = 0;
    m_self = {};
    m_self.id = 2;
    m_self.working = m_self.execution = 1;
    m_self.priority = 128;
    m_nextId = 3;
    m_reader = 0;
    for (auto& p : m_others) p.id = 0;
    for (auto& f : m_modules) f.at = 0;
    m_boot.kind = Kind::Closed;
    for (auto& w : m_without) w.name = nullptr;
    for (auto& s : m_seen) s = {};
    m_hidden = m_seenCount = m_told = 0;
    m_quiet = false;
    m_platform.attenuation(0x00ff00ff);
    m_lineSignal = 0;
    for (auto& l : m_alarms) l.owner = 0;
    for (auto& e : m_events) e = {};
    m_shown = false;
    m_play = {};
    m_mount = Mount::None;
    m_stopped = m_exited = false;
    resetMemory();
    resetGlobals();
#ifdef M68K_JIT
    static System* s_this;
    s_this = this;
    m68k::jit::g_constant = [](uint32_t pc) { return s_this->constant(pc); };
    m68k::jit::reset(m_cpu);
#endif
    resetPaths();
    resetVideo();
    resetSound();
}

void System::stop(const char* what) {
    m_stopped = true;
    blackBox(what);
    Line<160> line;
    line.text("Stopped: ").text(what);
    note(line.c_str());
    if (m_without[0].name) {
        Line<200> all;
        all.text("Left out before:");
        for (const auto& w : m_without) {
            if (!w.name) break;
            all.put(' ').text(w.name);
            if (w.function != 0xffff) all.put('.').dec(w.function);
        }
        note(all.c_str());
    }
    line = {};
    line.text("  pc ").hex(m_cpu.at);
    if (m_cpu.at - m_self.module < Guest::size) line.text(" (module + ").hex(m_cpu.at - m_self.module).text(")");
    line.text(", opcode ").hex(m_cpu.op, 4);
    note(line.c_str());
    for (int half = 0; half < 4; half++) {
        line = {};
        line.text(half < 2 ? "  d" : "  a").dec((half & 1) * 4);
        const uint32_t* r = (half < 2 ? m_cpu.d : m_cpu.a) + (half & 1) * 4;
        for (int i = 0; i < 4; i++) line.put(' ').hex(r[i], 8);
        note(line.c_str());
    }
}

void System::note(const char* text) {
    if (m_hidden) {
        const uint32_t count = m_hidden;
        m_hidden = 0;
        m_platform.note(Line<48>().text("  ").dec(count).text(" more like some of the last ones").c_str());
    }
    m_platform.note(text);
}

// A number for a call with its arguments.
uint32_t System::signature(uint16_t code) const {
    const auto mix = [](uint32_t h, uint32_t v) { return (h ^ v) * 0x01000193 ^ h >> 15; };
    uint32_t h = mix(0x811c9dc5, code);
    if (code & c_libraryCall) return mix(mix(h, m_cpu.d[0]), m_cpu.d[1]);
    const CallInfo* info = callInfo(code);
    if (!info) return h;
    // What is in the other registers doesn't matter to these.
    const uint32_t group = m_cpu.d[1] & 0xffff;
    const bool few = (code == call::SetStt || code == call::GetStt) && (group == stat::DC || group == stat::PT);
    for (const char* p = info->inputs; *p;) {
        if (few && (*p == 'a' || p[1] > '4') && (m_cpu.d[2] & 0xffff) > 14) break;
        uint32_t v = (*p == 'a' ? m_cpu.a : m_cpu.d)[p[1] - '0'];
        p += 2;
        if (*p == 'b') v &= 0xff;
        if (*p == 'w' || *p == 'c') v &= 0xffff;
        while (*p && *p++ != ' ') {}
        h = mix(h, v);
    }
    return h;
}

// Before a call.
void System::traceCall(uint16_t code) {
    const uint32_t h = signature(code);
    m_same = m_seen;
    m_quiet = false;
    for (auto& s : m_seen) {
        if (s.used && s.call == h) {
            m_quiet = true;
            m_same = &s;
            break;
        }
        if (s.used < m_same->used) m_same = &s;
    }
    if (m_quiet) {
        m_hidden++;
    } else {
        describe(code);
        m_same->call = h;
        m_same->result = 0;
    }
    m_same->used = ++m_seenCount;
    for (int i = 0; i < 8; i++) {
        m_before[i] = m_cpu.d[i];
        m_before[i + 8] = m_cpu.a[i];
    }
}

// What a call has changed, if anything.
void System::describeResult(uint16_t e) {
    uint32_t h = e + 1;
    for (int i = 0; i < 16; i++) {
        const uint32_t now = i < 8 ? m_cpu.d[i] : m_cpu.a[i - 8];
        if (now != m_before[i]) h = (h ^ now ^ i << 28) * 0x01000193 ^ h >> 15;
    }
    const uint32_t last = m_same->result;
    m_same->result = h;
    if (m_quiet && last == h) return;
    if (m_quiet) {  // another answer than before
        if (m_hidden) m_hidden--;
        char name[12];
        libraryName(m_self.call & 0xfff, name);
        const CallInfo* info = callInfo(m_self.call);
        note(Line<64>().hex(m_self.call & 0xfff, 2).put(' ').text(m_self.call & c_libraryCall ? name : info ? info->name : "?").text(" as before").c_str());
    }
    Line<120> line;
    line.text("  ->");
    if (e == c_carry) {
        line.text(" carry");
    } else if (e) {
        line.text(" error ");
        if (e >> 8) line.dec(e >> 8).put(':');
        line.dec(e & 255);
    }
    bool any = e;
    for (int i = 0; i < 16; i++) {
        const uint32_t now = i < 8 ? m_cpu.d[i] : m_cpu.a[i - 8];
        if (now == m_before[i]) continue;
        line.put(' ').put(i < 8 ? 'd' : 'a').dec(i & 7).put('=').hex(now);
        any = true;
    }
    if (any) note(line.c_str());
}

uint16_t System::without(const char* name, uint32_t function) {
    for (auto& w : m_without) {
        if (w.name == name && w.function == function) return 0;
        if (w.name) continue;
        w = {name, function};
        describe(m_self.call);
        note("goes on without this");
        break;
    }
    return 0;
}

// One line with the name of a call and its arguments.
void System::describe(uint16_t code) {
    if (code & c_libraryCall) return describeLibrary(code & 0xfff);
    Line<160> line;
    const CallInfo* info = callInfo(code);
    if (!info) {
        line.hex(code, 2).text(" is no call that is known");
        note(line.c_str());
        return;
    }
    const uint32_t now = m_platform.ticks();
    if (several()) line.dec(m_self.id).text(": ");
    line.dec(now / 100).put('.').dec(now / 10 % 10).dec(now % 10).put(' ');
    line.hex(code, 2).put(' ').text(info->name).put('(');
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
                line.hex(v & 0xffff, 2);
                if (const char* name = statName(v)) line.put(' ').text(name);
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
    note(line.c_str());
}

// A system call takes about as long as this many instructions. An estimate, so
// that a program that does little else still comes back in time.
constexpr int32_t c_callCost = 10;

System::Status System::run(int32_t instructions) {
    if (m_exited) return Status::Exited;
    if (m_stopped) return Status::Stopped;
    tickGlobals();
    // In pieces, each with a sector at most.
    constexpr int32_t c_piece = 2000;
    while (true) {
        ring();
        const bool took = play();
        playMap();
        int32_t left = instructions < c_piece ? instructions : c_piece;
        instructions -= left;
        const Status status = step(left);
        instructions += left;
        if (status == Status::Running && instructions > 0) continue;
        if (status == Status::Waiting && (took || (instructions > 0 && anyReady()))) continue;
        return status;
    }
}

System::Status System::step(int32_t& instructions) {
    if (several() && !schedule()) return Status::Waiting;
    if (m_self.killed) {
        exit(0);
        return m_exited ? Status::Exited : Status::Waiting;
    }
    if (m_self.wait == Wait::Child) {
        if (!ready(m_self)) return Status::Waiting;
        m_self.wait = Wait::Nothing;
        finish(wait());
    }
    if (m_self.wait == Wait::Until) {
        const int32_t left = m_self.forever ? 0 : m_self.until - m_platform.ticks();
        if (!signaled() && (m_self.forever || left > 0)) return Status::Waiting;
        m_cpu.d[0] = left > 0 ? left : 0;
        m_self.awake = false;
        m_self.wait = Wait::Nothing;
    }
    if (m_self.wait == Wait::Event) {
        if (!waited()) return Status::Waiting;
        m_self.wait = Wait::Nothing;
    }
    if (m_self.wait == Wait::Boot) {
        const Error e = boot();
        if (e == c_again) return Status::Waiting;
        if (e) {
            m_stopped = true;
            if (e == error::ReadError) m_platform.driveTrouble();
            note(e == error::WrongType        ? "There is no CD-i track on this disc."
                            : m_mount == Mount::Search   ? "This disc has no CDI.IMG."
                            : m_mount != Mount::Done     ? "The disc can't be read."
                            : e == error::PathNotFound   ? "The program is not on the disc."
                                                         : "The program can't be started.");
            note(Line<32>().text("error ").dec(e).c_str());
            return Status::Stopped;
        }
        m_self.wait = Wait::Nothing;
    }
    if (m_self.wait == Wait::Call) {
        m_self.wait = Wait::Nothing;
        finish(m_self.call & c_libraryCall ? library(m_self.call & 0xfff) : dispatch(m_self.call));
        if (m_stopped) return Status::Stopped;
        if (m_self.wait != Wait::Nothing) return Status::Waiting;
    }
    while (instructions > 0) {
        intercept();
        if (m_exited) return Status::Exited;
        if (m_stopped) return Status::Stopped;
        if (m_self.wait != Wait::Nothing) return Status::Waiting;  // a signal has ended it
#ifdef M68K_JIT
        const m68k::Stop why = m68k::jit::run(m_cpu, instructions);
#else
        const m68k::Stop why = m68k::run<Guest>(m_cpu, instructions);
#endif
        const uint32_t count = m68k::executed(m_cpu, instructions);
        m_instructions += count;
        instructions -= count + c_callCost;
        if (m_cpu.low) {
            if (m_lowReads++ < 4) {
                Line<80> line;
                line.text("reads address ").hex(m_cpu.low - 1).text(" at ").hex(m_cpu.at);
                if (m_cpu.at - m_self.module < Guest::size) line.text(" (module + ").hex(m_cpu.at - m_self.module).text(")");
                note(line.text(", gets zero").c_str());
            }
            m_cpu.low = 0;
        }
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
            trapped();
            if (m_stopped) return Status::Stopped;
            if (m_self.wait != Wait::Nothing) return Status::Waiting;
            continue;
        }
        const uint16_t code = Guest::get16(m_cpu.pc);
        m_cpu.pc += 2;
        m_calls++;
        if (m_trace) traceCall(code);
        record(code, m_cpu.d[0], m_cpu.d[1], m_cpu.d[2], code == call::SetStt || code == call::GetStt ? m_cpu.d[3] : m_cpu.a[0]);
        m_self.call = code;
        m_progress = 0;
        m_boot.kind = Kind::Closed;
        finish(dispatch(code));
        if (m_stopped) return Status::Stopped;
        if (m_exited) return Status::Exited;
        if (m_self.wait != Wait::Nothing) return Status::Waiting;
    }
    return Status::Running;
}

void System::finish(uint16_t e) {
    if (e == c_again) {
        m_self.wait = Wait::Call;
        m_self.tried = m_platform.ticks();
        if (!m_reader) m_reader = m_self.id;
        return;
    }
    if (m_reader == m_self.id) m_reader = 0;
    switch (m_self.call) {
        case call::Link:
        case call::Load:
        case call::UnLink:
        case call::UnLoad:
        case call::DatMod:
        case call::Fork:
        case call::Wait:
        case call::Chain:
        case call::Exit:
        case call::TLink:
        case call::Icpt:
            listModules();
    }
    if (e == c_restored) return;
    if (e) m_recording->error = e;
    m_cpu.c = e != 0;
    if (m_trace) describeResult(e);
    if (e && e != c_carry) m_cpu.d[1] = (m_cpu.d[1] & 0xffff0000) | e;
}

uint16_t System::dispatch(uint16_t code) {
    auto& d = m_cpu.d;
    auto& a = m_cpu.a;
    switch (code) {
        case call::Exit:
            exit(d[1]);
            return c_restored;
        case call::Fork:
            return fork();
        case call::Wait:
            return wait();
        case call::Chain:
            return chain();
        case call::ID:
            d[0] = m_self.id;
            d[1] = 0;
            d[2] = m_self.priority;
            return 0;
        case call::Time:
            return time();
        case call::SetTime:
            return setTime();
        case call::Sleep:
            return sleep();
        case call::Icpt:
            m_self.handler = a[0];
            m_self.data = a[6];
            return 0;
        case call::Send:
            if ((d[0] & 0xffff) == 0) {  // all but this one
                for (auto& p : m_others) {
                    if (!p.id || p.wait == Wait::Dead) continue;
                    if (d[1] & 0xffff) {
                        send(d[1], p.id);
                    } else {
                        p.killed = true;
                    }
                }
                return 0;
            }
            if (!process(d[0] & 0xffff)) return error::BadProcess;
            if (d[1] & 0xffff) {
                send(d[1], d[0]);
                return 0;
            }
            if ((d[0] & 0xffff) != m_self.id) {
                process(d[0] & 0xffff)->killed = true;
                return 0;
            }
            exit(0);
            return c_restored;
        case call::SigMask:
            if (d[0]) return error::IllegalParameter;
            if (d[1] == 0) {
                m_self.masked = 0;
            } else if (d[1] == 1) {
                m_self.masked++;
            } else if (d[1] == 0xffffffff) {
                if (m_self.masked) m_self.masked--;
            } else {
                return error::IllegalParameter;
            }
            return 0;
        case call::RTE:
            return returnFromIntercept();
        case call::SRqMem:
        case call::SRqCMem: {
            const uint32_t color = code == call::SRqCMem ? d[1] : 0;
            if (!knownColor(color)) return error::NoRam;
            uint32_t size = d[0];
            if (size == 0xffffffff) size = largest(color);
            const uint32_t at = allocate(size, m_self.id, color);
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
            return systemVariable();
        case call::GModDr:
        case call::GPrDBT:
        case call::GPrDsc:
            return copySystem(code);
        case call::STrap:
            return without("F$STrap");
        case call::PErr:
            note(Line<48>().text("The program reports error ").dec((d[1] & 0xffff) >> 8).put(':').dec(d[1] & 255).c_str());
            return 0;
        case call::SetPriority: {
            Process* const p = process(d[0] & 0xffff);
            if (!p) return error::BadProcess;
            p->priority = d[1];
            return 0;
        }
        case call::SetUser:
        case call::Suspend:
        case call::Attach:
        case call::Detach:
        case call::CacheControl:
            return without(callInfo(code)->name);
        case call::TLink:
            return linkTrap();
        case call::Link:
            return link(false);
        case call::Load:
            return link(true);
        case call::UnLink:
            if (!fileOf(a[2])) return error::ModuleNotFound;
            unlink(a[2]);
            return 0;
        case call::UnLoad:
            return unload();
        case call::Mem:
            return resize();
        case call::PrsNam:
            return parseName();
        case call::CmpNam:
            return compareNames();
        case call::SchBit:
        case call::AllBit:
        case call::DelBit:
            return bitMap(code);
        case call::CRC:
        case call::SetCRC:
            return crc(code == call::SetCRC);
        case call::GBlkMp:
            return freeMemory();
        case call::CpyMem:
            return copyMemory();
        case call::Julian:
        case call::Gregor:
            return date(code == call::Julian);
        case call::DatMod:
            return dataModule();
        case call::Alarm:
            return alarm();
        case call::Trans:  // there is only one bus
            return 0;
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
    const CallInfo* const info = callInfo(code);
    stop(Line<64>().text(info ? info->name : "The system").text(", call ").hex(code, 2).text(", is not there yet").c_str());
    return 0;
}

uint16_t System::sleep() {
    auto& d = m_cpu.d;
    m_self.masked = 0;
    uint32_t ticks = d[0];
    m_self.forever = ticks == 0;
    if (ticks & 0x80000000) {  // 256ths of a second
        ticks &= 0x7fffffff;
        ticks = ticks / 256 * 100 + (ticks % 256 * 100 + 255) / 256;
    }
    if (signaled()) {
        m_self.awake = false;
        return 0;
    }
    if (m_self.forever && !wakeable()) {
        stop("F$Sleep with no end, and nothing can wake the program up");
        return 0;
    }
    m_self.until = m_platform.ticks() + ticks;
    m_self.wait = Wait::Until;
    return 0;
}

void System::send(uint16_t signal, uint16_t to) {
    if (!signal) return;  // in the blocks of the drivers that is none
    record(c_event, signal, to);
    Process* const p = process(to);
    if (!p) return;
    // The one for each field is told once.
    if (m_trace && !(signal == m_lineSignal && signal == m_told)) note(Line<32>().text("signal ").dec(signal).c_str());
    if (signal == m_lineSignal) m_told = signal;
    if (signal == 1) {
        p->awake = true;
        return;
    }
    if (p->signals == c_signals) {
        stop("too many signals that the program doesn't take");
        return;
    }
    p->queue[p->signals++] = signal;
}

// What a signal takes on the program's stack: d0 to d7, a0 to a6, pc, the
// flags, and a mark, for F$RTE to know it by. It has the size that the manual
// gives, the order is ours.
constexpr uint32_t c_frame = 70, c_mark = 0x53696721;

// Has the program's routine called for the first signal in the queue.
void System::intercept() {
    if (!m_self.signals || m_self.masked) return;
    const uint16_t signal = m_self.queue[0];
    m_self.signals--;
    for (unsigned i = 0; i < m_self.signals; i++) m_self.queue[i] = m_self.queue[i + 1];
    if (!m_self.handler) {
        exit(signal);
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
    m_self.masked = 1;
    m_cpu.a[7] = at;
    m_cpu.d[1] = signal;
    m_cpu.a[6] = m_self.data;
    m_cpu.pc = m_self.handler;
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
    m_self.masked = 0;
    return c_restored;
}

}  // namespace cdi
