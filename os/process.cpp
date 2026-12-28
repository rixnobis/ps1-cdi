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
// Modules in memory, and processes. Only one process is awake at a time here: a parent goes on after
// F$Fork, and its child starts when the parent waits for it with F$Wait, which is what one does
// that wants something shown and then goes on by itself.

#include "os/module.hh"
#include "os/system.hh"
#include "os/text.hh"

#ifdef M68K_JIT
#include "m68k/jit.hh"
#endif

namespace cdi {

using namespace header;

namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

}  // namespace

// Whether there is a good module, in so much memory.
uint16_t System::check(uint32_t at, uint32_t room) {
    if (room < 0x30 || Guest::get16(at) != 0x4afc) return error::BadModuleId;
    uint32_t parity = 0;
    for (int i = 0; i < 0x30; i += 2) parity ^= Guest::get16(at + i);
    if (parity != 0xffff) return error::BadModuleHeader;
    const uint32_t size = Guest::get32(at + M_Size);
    if (size > room || size < 0x30) return error::BadModuleId;
    return moduleCrc(at, size, 0xffffff) == 0x800fe3 ? 0 : error::BadModuleCrc;
}

// Notes what is in a file that has just been read to guest memory. Of two modules with the same name
// and type only the one with the higher revision can be found by it, and the older one of equals.
uint16_t System::addModules(uint32_t at, uint32_t size) {
    if (const Error e = check(at, size)) return e;
    for (auto& f : m_modules) {
        if (f.at) continue;
        uint32_t end = 0, hidden = 0;
        unsigned count = 0;
        do {
            const uint32_t module = at + end, type = Guest::get16(module + M_Type);
            char name[64];
            uint32_t behind;
            const bool named = range(module + Guest::get32(module + M_Name), 1) && pathName(module + Guest::get32(module + M_Name), name, sizeof(name), &behind);
            if (m_trace) {
                Line<120> line;
                line.text("  module ").text(named ? name : "?").text(" at ").hex(module).text(", type ").hex(type, 4);
                note(line.text(", size ").hex(Guest::get32(module + M_Size)).c_str());
            }
            const uint32_t other = named ? findModule(name, type) : 0;
            if (other) {
                const bool newer = (Guest::get16(module + M_Attributes) & 255) > (Guest::get16(other + M_Attributes) & 255);
                if (newer) {
                    hide(other);
                } else {
                    hidden |= 1u << count;
                }
                if (m_trace) note(newer ? "  a newer one of this name" : "  the one of this name that is there already stays");
            }
            end += (Guest::get32(module + M_Size) + 1) & ~1;
        } while (++count < 32 && end < size && !check(at + end, size - end));
        f = {at, end, hidden, 0};
        if (m_trace && end < size) {
            Line<64> line;
            line.text("  then ").hex(size - end).text(" bytes, error ").dec(check(at + end, size - end));
            line.text(": ");
            for (uint32_t i = 0; i < 4 && i < size - end; i++) line.hex(Guest::get8(at + end + i), 2);
            note(line.c_str());
        }
        return 0;
    }
    return error::MemoryFull;
}

// The address of a module with this name in memory, or 0. Type and language can be zero for any.
uint32_t System::findModule(const char* name, uint32_t type) const {
    for (const auto& f : m_modules) {
        unsigned i = 0;
        for (uint32_t n = 0; f.at && n < f.size; n += (Guest::get32(f.at + n + M_Size) + 1) & ~1, i++) {
            const uint32_t has = Guest::get16(f.at + n + M_Type);
            if (f.hidden >> i & 1) continue;
            if (((type >> 8) && (type >> 8) != has >> 8) || ((type & 255) && (type & 255) != (has & 255))) continue;
            uint32_t at = f.at + n + Guest::get32(f.at + n + M_Name);
            const char* c = name;
            while (*c && range(at, 1) && lower(Guest::get8(at)) == lower(*c)) at++, c++;
            if (!*c && c != name && Guest::get8(at) == 0) return f.at + n;
        }
    }
    return 0;
}

// Nobody finds this one anymore. It stays where it is as long as it has links.
void System::hide(uint32_t module) {
    ModuleFile& f = *fileOf(module);
    unsigned i = 0;
    for (uint32_t n = f.at; n < module; n += (Guest::get32(n + M_Size) + 1) & ~1) i++;
    f.hidden |= 1u << i;
}

System::ModuleFile* System::fileOf(uint32_t module) {
    for (auto& f : m_modules) {
        if (f.at && module - f.at < f.size) return &f;
    }
    return nullptr;
}

// Whether one of its modules can be found.
bool System::news(const ModuleFile& f) const {
    unsigned i = 0;
    for (uint32_t n = 0; n < f.size; n += (Guest::get32(f.at + n + M_Size) + 1) & ~1, i++) {
        if (!(f.hidden >> i & 1)) return true;
    }
    return false;
}

// Whether one of its modules is the program of a process.
bool System::runs(const ModuleFile& f) {
    const auto in = [&f](const Process& p) { return p.id && p.module - f.at < f.size; };
    bool any = in(m_self);
    for (const auto& p : m_others) any |= in(p);
    return any;
}

// A program can unlink itself as often as it wants: its module stays until it ends. On a player that
// memory would only be free, and nobody touches it for a while.
void System::unlink(uint32_t module) {
    ModuleFile* const f = fileOf(module);
    if (!f || (f->links && --f->links) || runs(*f)) return;
    release(f->at);
#ifdef M68K_JIT
    m68k::jit::forget(f->at, f->size);
#endif
    f->at = 0;
}

// Whether an address is in a module with a program, a subroutine or a trap handler. Those don't
// change, but what is in one with data may be code too, and that can.
bool System::constant(uint32_t at) const {
    for (const auto& f : m_modules) {
        if (!f.at || at - f.at >= f.size) continue;
        uint32_t module = f.at;
        while (true) {
            const uint32_t size = (Guest::get32(module + M_Size) + 1) & ~1;
            if (at - module < size) break;
            module += size;
        }
        const uint32_t type = Guest::get8(module + M_Type);
        return type == 1 || type == 2 || type == 11;
    }
    return false;
}

// Says at the start of a disc what there wasn't enough memory for.
uint16_t System::tooLarge(const char* what, uint32_t size) {
    if (m_self.wait == Wait::Boot || m_trace) {
        // While a file is read, that piece is its own.
        const uint32_t free = m_boot.kind == Kind::Closed || m_room < largest() ? largest() : m_room;
        Line<160> line;
        line.text("Not enough memory: ").dec(size).text(" bytes for ").text(what).text(", the largest free piece has ").dec(free);
        note(line.text(", the file ").dec(m_boot.size).c_str());
    }
    return error::MemoryFull;
}

// Reads the modules at the start of a file, one after the other. Behind them it may have something
// else, which can be larger than all of the memory.
uint16_t System::readModules(uint32_t& size) {
    constexpr uint32_t c_header = 0x30;
    const uint32_t file = m_boot.size, room = file < m_room ? file : m_room;
    uint32_t end = 0;
    while (file - end >= c_header) {
        if (room - end < c_header) return tooLarge("the next module", c_header);
        Error e = readDisc(m_boot, m_loaded, end + c_header, false);
        // Sectors for real-time reading, and not a drive that gave up.
        if (e == error::ReadError && end && m_streaming) break;
        if (e) return e;
        const uint32_t module = m_loaded + end;
        uint32_t parity = 0;
        for (uint32_t i = 0; i < c_header; i += 2) parity ^= Guest::get16(module + i);
        const uint32_t has = Guest::get32(module + M_Size);
        if (Guest::get16(module) != 0x4afc || parity != 0xffff || has < c_header || has > file - end) {
            if (end) break;
            size = c_header;  // for check(), which knows what is wrong
            return 0;
        }
        if (has > room - end) return tooLarge("a module", has);
        e = readDisc(m_boot, m_loaded, end + has, false);
        if (e) return e;
        end += has;
        if (end & 1 && end < file) end++;
        if (end > room) end = room;
    }
    size = end;
    if (m_trace && end < file) note(Line<64>().text("  ").dec(file - end).text(" bytes behind the modules").c_str());
    return 0;
}

// Loads a file with modules from the disc. The first of them is at m_loaded then.
uint16_t System::loadFile(const char* name, unsigned from, uint32_t color) {
    if (m_boot.kind == Kind::Closed) {
        Path path;
        unsigned number;
        if (m_mount != Mount::Done || !onDisc(name)) return error::PathNotFound;
        if (name[0] == '/') {
            name += 3;
            from = 1;
        }
        if (const Error e = find(name, from, path, number)) return e;
        if (path.directory) return error::NoAccess;
        if (!knownColor(color)) return error::NoRam;
        const uint32_t free = largest(color);
        m_room = path.size < free ? path.size : free;
        m_loaded = allocate(m_room, 0, color);
        m_boot.size = path.size;
        if (!m_loaded) return tooLarge("a file", path.size);
        m_boot = path;
        m_progress = 0;
    }
    uint32_t size = 0;
    Error e = readModules(size);
    if (e == c_again) return e;
    if (!e) {
        trim(m_loaded, size);
        e = addModules(m_loaded, size);
    }
    if (e) {
        release(m_loaded);
    } else if (fileOf(m_loaded)->hidden & 1) {
        // The one that counts is another one.
        const uint32_t type = Guest::get16(m_loaded + M_Type);
        char known[64];
        uint32_t end;
        pathName(m_loaded + Guest::get32(m_loaded + M_Name), known, sizeof(known), &end);
        const uint32_t there = findModule(known, type);
        // What else is in the file can be found until somebody unlinks that. A file with nothing new goes.
        if (!news(*fileOf(m_loaded))) unlink(m_loaded);
        m_loaded = there;
    }
    m_boot.kind = Kind::Closed;
    return e;
}

// Clears the data of a module, and puts in what it has for the start.
uint16_t System::initialize(uint32_t module, uint32_t base, uint32_t total) {
    const uint32_t size = Guest::get32(module + M_Size);
    for (uint32_t i = 0; i < total; i += 2) Guest::put16(base + i, 0);

    // Initialized data: where it goes, how much, the bytes.
    const uint32_t init = Guest::get32(module + M_Init);
    if (init) {
        if (init > size - 8) return error::BadModuleHeader;
        const uint32_t to = Guest::get32(module + init), count = Guest::get32(module + init + 4);
        if (count > size - init - 8 || to > total || count > total - to) return error::BadModuleHeader;
        for (uint32_t i = 0; i < count; i++) Guest::put8(base + to + i, Guest::get8(module + init + 8 + i));
    }
    // Pointers in it: first the ones into the module, then the ones into the
    // data area. Each group has the upper half of its offsets, a count, and the
    // lower halves; a long zero ends a table.
    uint32_t refs = Guest::get32(module + M_Refs);
    if (refs) {
        for (int table = 0; table < 2; table++) {
            const uint32_t add = table ? base : module;
            while (true) {
                if (refs > size - 4) return error::BadModuleHeader;
                const uint32_t high = Guest::get16(module + refs), count = Guest::get16(module + refs + 2);
                refs += 4;
                if (high == 0 && count == 0) break;
                for (uint32_t i = 0; i < count; i++, refs += 2) {
                    if (refs > size - 2) return error::BadModuleHeader;
                    const uint32_t at = (high << 16) | Guest::get16(module + refs);
                    if (at > total - 4 || (at & 1)) return error::BadModuleHeader;
                    Guest::put32(base + at, Guest::get32(base + at) + add);
                }
            }
        }
    }
    return 0;
}

// Fills in a process that is to run a module. It is linked by that. The parameters are in m_parameters.
uint16_t System::start(Process& p, uint32_t module, uint32_t extra, uint32_t length, uint32_t color) {
    auto be16 = [](uint32_t at) { return Guest::get16(at); };
    auto be32 = [](uint32_t at) { return Guest::get32(at); };
    const uint32_t size = be32(module + M_Size);
    if (be16(module + M_Type) != 0x0101 || size < 0x48) return error::NonExecutable;

    // The data area, the stack above it, and the parameters on top.
    const uint32_t entry = be32(module + M_Entry), data = be32(module + M_Data), stack = be32(module + M_Stack);
    if (data > Guest::size || stack > Guest::size || extra > Guest::size) return tooLarge("data and stack", data > stack ? data : stack);
    const uint32_t total = (data + stack + extra + length + 256 + 15) & ~15;
    uint32_t base = allocate(total, p.id, color);
    if (!base) base = allocate(total, p.id);
    if (!base) return tooLarge("data and stack", total);
    if (const Error e = initialize(module, base, total)) return e;

    const uint32_t top = base + total, text = (top - length) & ~1;
    for (uint32_t i = 0; i < length; i++) Guest::put8(text + i, m_parameters[i]);

    m68k::State& cpu = p.cpu;
    cpu = {};
    cpu.d[0] = p.id;
    cpu.d[2] = p.priority;
    for (uint8_t n : p.path) cpu.d[3] += n != c_closed;
    cpu.d[5] = length;
    cpu.d[6] = total;
    cpu.a[1] = top;
    cpu.a[3] = module;
    cpu.a[5] = text;
    cpu.a[6] = base + 0x8000;  // so that signed offsets reach 64K
    cpu.a[7] = text;
    cpu.pc = module + entry;
    p.module = module;
    p.base = base;
    fileOf(module)->links++;
    return 0;
}

// Takes the parameters of F$Fork and F$Chain out of guest memory.
bool System::takeParameters() {
    const uint32_t length = m_cpu.d[2], from = m_cpu.a[1];
    if (length > sizeof(m_parameters) || !range(from, length)) {
        stop("too many parameters for a process");
        return false;
    }
    for (uint32_t i = 0; i < length; i++) m_parameters[i] = Guest::get8(from + i);
    return true;
}

// A module by its name, in memory or as a file.
uint16_t System::program(uint32_t& module, uint32_t& end) {
    char name[128];
    if (!pathName(m_cpu.a[0], name, sizeof(name), &end)) return error::BadPathName;
    module = m_boot.kind == Kind::Closed && !m_progress ? findModule(name) : 0;
    if (module) return 0;
    const Error e = loadFile(name, m_self.execution);
    module = m_loaded;
    return e;
}

uint16_t System::fork() {
    uint32_t module, end;
    Process* place = nullptr;
    for (auto& p : m_others) {
        if (!p.id) place = &p;
    }
    if (!place) return error::MemoryFull;
    if (const Error e = program(module, end)) return e;
    if (!takeParameters()) return 0;
    Process& p = *place;
    p = {};
    p.id = m_nextId;
    p.parent = m_self.id;
    p.priority = m_cpu.d[4] & 0xffff ? m_cpu.d[4] : m_self.priority;
    p.working = m_self.working;
    p.execution = m_self.execution;
    for (uint8_t& n : p.path) n = c_closed;
    for (unsigned i = 0; i < c_paths && i < (m_cpu.d[3] & 0xffff); i++) {
        p.path[i] = m_self.path[i];
        if (p.path[i] != c_closed) m_open[p.path[i]].links++;
    }
    if (const Error e = start(p, module, m_cpu.d[1], m_cpu.d[2])) {
        clear(p);
        if (!fileOf(module)->links) unlink(module);
        p.id = 0;
        return e;
    }
    m_nextId++;
    m_cpu.d[0] = p.id;
    m_cpu.a[0] = end;
    return 0;
}

// The number of a child that has ended, and how. Until there is one the caller sleeps, or until a signal.
uint16_t System::wait() {
    bool any = false;
    for (auto& p : m_others) {
        if (!p.id || p.parent != m_self.id) continue;
        any = true;
        if (p.wait != Wait::Dead) continue;
        m_cpu.d[0] = p.id;
        m_cpu.d[1] = p.status;
        p.id = 0;
        return 0;
    }
    if (!any) return error::NoChild;
    if (signaled()) {
        m_self.awake = false;
        m_cpu.d[0] = 0;
        return 0;
    }
    m_self.wait = Wait::Child;
    return c_restored;
}

// Gives back what a process has.
void System::clear(Process& p) {
    for (uint8_t& n : p.path) {
        if (n != c_closed) close(n);
        n = c_closed;
    }
    if (m_output.owner == p.id && m_output.map) {
        m_output.map = nullptr;
        m_platform.silence();
    }
    unlinkTraps(p);
    if (m_lineOwner == p.id) m_lineSignal = 0;
    for (auto& l : m_alarms) {
        if (l.owner == p.id) l.owner = 0;
    }
    for (auto& q : m_pointers) {
        if (q.owner == p.id) q.signal = 0;
    }
    if (m_cursor.owner == p.id) m_cursor.on = false;
    releaseAll(p.id);
}

void System::exit(uint16_t status) {
    if (!several()) {
        // The last picture stays.
        m_exited = true;
        m_exitCode = status;
        return;
    }
    if (m_boot.kind != Kind::Closed) {  // killed while it loaded a file
        release(m_loaded);
        m_boot.kind = Kind::Closed;
    }
    m_progress = 0;
    if (m_reader == m_self.id) m_reader = 0;
    const uint32_t module = m_self.module;
    clear(m_self);
    m_self.module = 0;
    unlink(module);
    for (auto& p : m_others) {
        if (!p.id || p.parent != m_self.id) continue;
        p.parent = 0;
        if (p.wait == Wait::Dead) p.id = 0;
    }
    if (m_trace) note(Line<48>().text("process ").dec(m_self.id).text(" is gone, status ").dec(status).c_str());
    // Its number stays until the parent has asked for it.
    m_self.wait = Wait::Dead;
    m_self.status = status;
    if (!process(m_self.parent)) m_self.id = 0;
}

uint16_t System::chain() {
    uint32_t module, end;
    if (const Error e = program(module, end)) return e;
    if (!takeParameters()) return 0;
    const uint32_t extra = m_cpu.d[1], length = m_cpu.d[2], paths = m_cpu.d[3] & 0xffff;
    fileOf(module)->links++;  // or it goes with the old one, if that is the same
    for (unsigned i = paths; i < c_paths; i++) {
        if (m_self.path[i] != c_closed) close(m_self.path[i]);
        m_self.path[i] = c_closed;
    }
    unlinkTraps(m_self);
    releaseAll(m_self.id);
    const uint32_t before = m_self.module;
    m_self.module = 0;
    unlink(before);
    m_self.handler = m_self.signals = m_self.masked = 0;
    m_self.awake = false;
    const Error e = start(m_self, module, extra, length);
    fileOf(module)->links--;
    if (e) {
        stop(Line<64>().text("F$Chain could not start the new program: error ").dec(e).c_str());
        return 0;
    }
    m_cpu = m_self.cpu;
    return c_restored;
}

// F$Link and F$Load.
uint16_t System::link(bool load) {
    auto& d = m_cpu.d;
    uint32_t module, end;
    if (load) {
        char name[128];
        if (!pathName(m_cpu.a[0], name, sizeof(name), &end)) return error::BadPathName;
        if (const Error e = loadFile(name, d[0] & 4 ? m_self.execution : m_self.working, d[0] & 0x80 ? d[1] : 0)) return e;
        module = m_loaded;
    } else {
        char name[64];
        if (!pathName(m_cpu.a[0], name, sizeof(name), &end)) return error::BadPathName;
        module = findModule(name, d[0] & 0xffff);
        if (!module) return error::ModuleNotFound;
    }
    fileOf(module)->links++;
    d[0] = Guest::get16(module + M_Type);
    d[1] = Guest::get16(module + M_Attributes);
    m_cpu.a[0] = end;
    m_cpu.a[1] = module + Guest::get32(module + M_Entry);
    m_cpu.a[2] = module;
    return 0;
}

uint16_t System::unload() {
    char name[64];
    uint32_t end;
    if (!pathName(m_cpu.a[0], name, sizeof(name), &end)) return error::BadPathName;
    const uint32_t module = findModule(name, m_cpu.d[0] & 0xffff);
    if (!module) return error::ModuleNotFound;
    unlink(module);
    m_cpu.a[0] = end;
    return 0;
}

// One that has not ended.
System::Process* System::process(uint32_t id) {
    if (!id) return nullptr;
    if (m_self.id == id) return m_self.wait == Wait::Dead ? nullptr : &m_self;
    for (auto& p : m_others) {
        if (p.id == id && p.wait != Wait::Dead) return &p;
    }
    return nullptr;
}

// Whether there is a process beside the one that runs.
bool System::several() const {
    for (const auto& p : m_others) {
        if (p.id && p.wait != Wait::Dead) return true;
    }
    return false;
}

// Whether a process could run on now.
bool System::ready(const Process& p) {
    if (!p.id || p.wait == Wait::Dead) return false;
    if (p.killed) return true;
    switch (p.wait) {
        case Wait::Until:
            return signaled(p) || (!p.forever && int32_t(p.until - m_platform.ticks()) <= 0);
        case Wait::Event:
            return signaled(p) || eventCame(p);
        case Wait::Child:
            if (signaled(p)) return true;
            for (const auto& c : m_others) {
                if (c.id && c.parent == p.id && c.wait == Wait::Dead) return true;
            }
            return &p != &m_self && m_self.id && m_self.parent == p.id && m_self.wait == Wait::Dead;
        case Wait::Call:
            // Asks for the next sector once in a tick.
            return (!m_reader || m_reader == p.id) && p.tried != m_platform.ticks();
        default:
            return true;
    }
}

bool System::anyReady() {
    if (!several()) return false;
    for (const auto& p : m_others) {
        if (ready(p)) return true;
    }
    return ready(m_self);
}

// As the OS-9 manual has it: the age of a process begins with its priority, and goes up whenever another one
// gets in line. The oldest one is next.
void System::enqueue(Process& p) {
    if (m_self.queued && m_self.age != 0xffff) m_self.age++;
    for (auto& o : m_others) {
        if (o.id && o.queued && o.age != 0xffff) o.age++;
    }
    p.age = p.priority;
    p.queued = true;
}

// Picks who runs on. Returns false if everybody waits.
bool System::schedule() {
    bool before = false;
    for (auto& p : m_others) {
        if (!ready(p)) {
            p.queued = false;
        } else if (!p.queued) {
            enqueue(p);
            before |= p.priority > m_self.priority;
        }
    }
    const uint32_t now = m_platform.ticks();
    m_self.queued = false;
    if (ready(m_self)) {
        // A slice has two ticks.
        if (m_self.wait == Wait::Nothing && !before && now - m_slice < 2) return true;
        enqueue(m_self);
    }
    Process* next = m_self.queued ? &m_self : nullptr;
    for (auto& p : m_others) {
        if (p.id && p.queued && (!next || p.age > next->age)) next = &p;
    }
    if (!next) return false;
    next->queued = false;
    m_slice = now;
    if (next != &m_self) switchTo(*next);
    return true;
}

void System::switchTo(Process& p) {
    m_self.cpu = m_cpu;
    m_self.boot = m_boot;
    m_self.progress = m_progress;
    m_self.work = m_work;
    m_self.searched = m_searched;
    m_self.loaded = m_loaded;
    m_self.room = m_room;
    typedef uint32_t __attribute__((may_alias)) Word;
    static_assert(sizeof(Process) % 4 == 0);
    Word *a = reinterpret_cast<Word*>(&m_self), *b = reinterpret_cast<Word*>(&p);
    for (unsigned i = 0; i < sizeof(Process) / 4; i++) {
        const uint32_t v = a[i];
        a[i] = b[i];
        b[i] = v;
    }
    m_cpu = m_self.cpu;
    m_boot = m_self.boot;
    m_progress = m_self.progress;
    m_work = m_self.work;
    m_searched = m_self.searched;
    m_loaded = m_self.loaded;
    m_room = m_self.room;
}

}  // namespace cdi
