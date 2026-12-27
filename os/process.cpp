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

#include "os/system.hh"
#include "os/text.hh"

#ifdef M68K_JIT
#include "m68k/jit.hh"
#endif

namespace cdi {

namespace {

enum { M_Size = 4, M_Name = 0x0c, M_Type = 0x12, M_Attributes = 0x14, M_Entry = 0x30, M_Data = 0x38, M_Stack = 0x3c, M_Init = 0x40, M_Refs = 0x44 };

char lower(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

uint32_t moduleCrc(uint32_t at, uint32_t size) {
    uint32_t crc = 0xffffff;
    while (size--) {
        crc ^= Guest::get8(at++) << 16;
        for (int i = 0; i < 8; i++) crc = (crc << 1) ^ ((crc & 0x800000) ? 0x800063 : 0);
        crc &= 0xffffff;
    }
    return crc;
}

// Whether there is a good module, in so much memory.
uint16_t check(uint32_t at, uint32_t room) {
    if (room < 0x30 || Guest::get16(at) != 0x4afc) return error::BadModuleId;
    uint32_t parity = 0;
    for (int i = 0; i < 0x30; i += 2) parity ^= Guest::get16(at + i);
    if (parity != 0xffff) return error::BadModuleHeader;
    const uint32_t size = Guest::get32(at + M_Size);
    if (size > room || size < 0x30) return error::BadModuleId;
    return moduleCrc(at, size) == 0x800fe3 ? 0 : error::BadModuleCrc;
}

}  // namespace

// Notes what is in a file that has just been read to guest memory.
uint16_t System::addModules(uint32_t at, uint32_t size) {
    if (const Error e = check(at, size)) return e;
    for (auto& f : m_modules) {
        if (f.at) continue;
        f.at = at;
        f.links = 0;
        uint32_t end = 0;
        do {
            if (m_trace) {
                Line<96> line;
                line.text("  module ");
                for (uint32_t n = at + end + Guest::get32(at + end + M_Name); range(n, 1) && Guest::get8(n) > 32; n++) line.put(Guest::get8(n));
                line.text(" at ").hex(at + end).text(", type ").hex(Guest::get16(at + end + M_Type), 4);
                m_platform.note(line.text(", size ").hex(Guest::get32(at + end + M_Size)).c_str());
            }
            end += (Guest::get32(at + end + M_Size) + 1) & ~1;
        } while (end < size && !check(at + end, size - end));
        f.size = end;
        if (m_trace && end < size) {
            Line<64> line;
            line.text("  then ").hex(size - end).text(" bytes, error ").dec(check(at + end, size - end));
            line.text(": ");
            for (uint32_t i = 0; i < 4 && i < size - end; i++) line.hex(Guest::get8(at + end + i), 2);
            m_platform.note(line.c_str());
        }
#ifdef M68K_JIT
        m68k::jit::reset(m_cpu);  // there may have been other code in that place
#endif
        return 0;
    }
    return error::MemoryFull;
}

// The address of a module with this name in memory, or 0.
uint32_t System::findModule(const char* name) const {
    for (const auto& f : m_modules) {
        for (uint32_t n = 0; f.at && n < f.size; n += (Guest::get32(f.at + n + M_Size) + 1) & ~1) {
            uint32_t at = f.at + n + Guest::get32(f.at + n + M_Name);
            const char* c = name;
            while (*c && range(at, 1) && lower(Guest::get8(at)) == lower(*c)) at++, c++;
            if (!*c && c != name && Guest::get8(at) == 0) return f.at + n;
        }
    }
    return 0;
}

System::ModuleFile* System::fileOf(uint32_t module) {
    for (auto& f : m_modules) {
        if (f.at && module - f.at < f.size) return &f;
    }
    return nullptr;
}

void System::unlink(uint32_t module) {
    ModuleFile* const f = fileOf(module);
    if (!f || (f->links && --f->links)) return;
    release(f->at);
    f->at = 0;
}

// Reads a file with modules from the disc. The first of them is at m_loaded then.
uint16_t System::loadFile(const char* name, unsigned from) {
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
        m_loaded = allocate(path.size, 0);
        if (!m_loaded) return error::MemoryFull;
        m_boot = path;
        m_progress = 0;
    }
    Error e = readDisc(m_boot, m_loaded, m_boot.size, false);
    if (e == c_again) return e;
    if (!e) e = addModules(m_loaded, m_boot.size);
    if (e) release(m_loaded);
    m_boot.kind = Kind::Closed;
    return e;
}

// Fills in a process that is to run a module. It is linked by that. The parameters are in m_parameters.
uint16_t System::start(Process& p, uint32_t module, uint32_t extra, uint32_t length) {
    auto be16 = [](uint32_t at) { return Guest::get16(at); };
    auto be32 = [](uint32_t at) { return Guest::get32(at); };
    const uint32_t size = be32(module + M_Size);
    if (be16(module + M_Type) != 0x0101 || size < 0x48) return error::NonExecutable;

    // The data area, the stack above it, and the parameters on top.
    const uint32_t entry = be32(module + M_Entry), data = be32(module + M_Data), stack = be32(module + M_Stack);
    if (data > Guest::size || stack > Guest::size || extra > Guest::size) return error::MemoryFull;
    const uint32_t total = (data + stack + extra + length + 256 + 15) & ~15;
    const uint32_t base = allocate(total, p.id);
    if (!base) return error::MemoryFull;
    for (uint32_t i = 0; i < total; i += 2) Guest::put16(base + i, 0);

    // Initialized data: where it goes, how much, the bytes.
    const uint32_t init = be32(module + M_Init);
    if (init) {
        if (init > size - 8) return error::BadModuleHeader;
        const uint32_t to = be32(module + init), count = be32(module + init + 4);
        if (count > size - init - 8 || to > total || count > total - to) return error::BadModuleHeader;
        for (uint32_t i = 0; i < count; i++) Guest::put8(base + to + i, Guest::get8(module + init + 8 + i));
    }
    // Pointers in it: first the ones into the module, then the ones into the
    // data area. Each group has the upper half of its offsets, a count, and the
    // lower halves; a long zero ends a table.
    uint32_t refs = be32(module + M_Refs);
    if (refs) {
        for (int table = 0; table < 2; table++) {
            const uint32_t add = table ? base : module;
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
    for (uint32_t i = 0; i < length; i++) Guest::put8(text + i, m_parameters[i]);

    m68k::State& cpu = p.cpu;
    cpu = {};
    cpu.d[0] = p.id;
    cpu.d[2] = 128;  // priority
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
    if (m_child.id) {
        stop("a second child before the first one was waited for");
        return 0;
    }
    if (m_depth == c_depth) return error::MemoryFull;
    if (const Error e = program(module, end)) return e;
    if (!takeParameters()) return 0;
    Process& p = m_child;
    p = {};
    p.id = m_nextId;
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

uint16_t System::wait() {
    if (!m_child.id) return error::NoChild;
    m_self.cpu = m_cpu;
    m_parents[m_depth++] = m_self;
    m_self = m_child;
    m_cpu = m_self.cpu;
    m_child.id = 0;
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
    if (m_lineOwner == p.id) m_lineSignal = 0;
    for (auto& q : m_pointers) {
        if (q.owner == p.id) q.signal = 0;
    }
    releaseAll(p.id);
}

void System::exit(uint16_t status) {
    if (!m_depth && !m_child.id) {
        // The last picture stays.
        m_exited = true;
        m_exitCode = status;
        return;
    }
    if (m_child.id && m_depth) {
        stop("a process ends that has not waited for its child");
        return;
    }
    const uint16_t id = m_self.id;
    clear(m_self);
    unlink(m_self.module);
    if (m_child.id) {
        m_self = m_child;
        m_child.id = 0;
        m_cpu = m_self.cpu;
        return;
    }
    m_self = m_parents[--m_depth];
    m_cpu = m_self.cpu;
    m_cpu.d[0] = id;
    m_cpu.d[1] = status;
    m_cpu.c = 0;
    if (m_trace) m_platform.note(Line<48>().text("process ").dec(id).text(" is gone, back in ").dec(m_self.id).c_str());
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
    releaseAll(m_self.id);
    unlink(m_self.module);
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
        if (const Error e = loadFile(name, d[0] & 4 ? m_self.execution : m_self.working)) return e;
        module = m_loaded;
    } else {
        char name[64];
        if (!pathName(m_cpu.a[0], name, sizeof(name), &end)) return error::BadPathName;
        module = findModule(name);
        if (!module) return error::ModuleNotFound;
        const uint32_t type = Guest::get16(module + M_Type), wanted = d[0] & 0xffff;
        if (((wanted >> 8) && (wanted >> 8) != type >> 8) || ((wanted & 255) && (wanted & 255) != (type & 255))) return error::ModuleNotFound;
    }
    fileOf(module)->links++;
    d[0] = Guest::get16(module + M_Type);
    d[1] = Guest::get16(module + M_Attributes);
    m_cpu.a[0] = end;
    m_cpu.a[1] = module + Guest::get32(module + M_Entry);
    m_cpu.a[2] = module;
    return 0;
}

// The one that is awake, one that waits for it, or the one that is still to start.
System::Process* System::process(uint32_t id) {
    if (m_self.id == id) return &m_self;
    if (id && m_child.id == id) return &m_child;
    for (unsigned i = 0; i < m_depth; i++) {
        if (m_parents[i].id == id) return &m_parents[i];
    }
    return nullptr;
}

}  // namespace cdi
