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
// What programs find when they look into the kernel's memory: the system globals, the module directory
// and the descriptor of their process. F$SetSys reads from the first one, and some programs take its
// address from the start of memory and go on from there. Only what is known has a value, the rest is
// zero. Everything here is a copy for them, the system itself doesn't read it.

#include "os/calendar.hh"
#include "os/module.hh"
#include "os/system.hh"
#include "os/text.hh"

namespace cdi {

using namespace header;

namespace {

// One behind the other, in one piece of guest memory.
constexpr uint32_t c_globals = 0x900, c_descriptor = 0x400, c_processes = 64, c_entry = 16, c_entries = 96, c_header = 0x40;

enum : uint32_t {
    D_ID = 0x000, D_Init = 0x020, D_TckSec = 0x028, D_Year = 0x02a, D_Month = 0x02c, D_Day = 0x02d, D_Julian = 0x030,
    D_Second = 0x034, D_IRQFlag = 0x03a, D_ModDir = 0x03c, D_PrcDBT = 0x044, D_Proc = 0x04c, D_Ticks = 0x054,
    D_TotRAM = 0x06c, D_MinBlk = 0x070, D_BlkSiz = 0x07c, D_MPUTyp = 0x3c8, D_AddrLim = 0x3dc, D_ProcSz = 0x3e2,
    D_Tick = 0x774, D_TSlice = 0x776, D_Slice = 0x778, D_Forks = 0x794, D_BootRAM = 0x798, D_MinPty = 0x8a6,
    D_MaxAge = 0x8a8, D_Cigar = 0x8ac,
};
const uint16_t c_known[] = {D_ID, D_Init, D_TckSec, D_Year, D_Month, D_Day, D_Julian, D_Second, D_IRQFlag, D_ModDir, D_ModDir + 4,
                            D_PrcDBT, D_Proc, D_Ticks, D_TotRAM, D_MinBlk, D_BlkSiz, D_MPUTyp, D_AddrLim, D_ProcSz, D_Tick,
                            D_TSlice, D_Slice, D_Forks, D_BootRAM, D_MinPty, D_MaxAge, D_Cigar};

// The modules that every player has, by chapter VIII of the Green Book. A header with a name is all there is
// of them, for a program that looks for one in the directory.
const struct {
    char name[10];
    uint16_t type;
} c_resident[] = {
    {"kernel", 0x0c01}, {"init", 0x0c00},  {"csdinit", 0x0c01}, {"cio", 0x0b01}, {"math", 0x0b01},   {"font8x8", 0x0400},
    {"cdfm", 0x0d01},   {"ucm", 0x0d01},   {"nrf", 0x0d01},     {"pipeman", 0x0d01}, {"nvr", 0x0f00},
};
constexpr unsigned c_residents = sizeof(c_resident) / sizeof(c_resident[0]);

}  // namespace

void System::resetGlobals() {
    const uint32_t size = c_globals + c_descriptor + c_processes * 4 + c_entries * c_entry + c_residents * c_header;
    const uint32_t at = m_globals = allocate(size, 0xffff, c_bankA);
    for (uint32_t i = 0; i < size; i += 2) Guest::put16(at + i, 0);
    m_descriptor = at + c_globals;
    m_processes = m_descriptor + c_descriptor;
    m_directory = m_processes + c_processes * 4;
    m_residents = m_directory + c_entries * c_entry;
    Guest::vector = at;

    for (unsigned i = 0; i < c_residents; i++) {
        const uint32_t module = m_residents + i * c_header;
        Guest::put32(module, 0x4afc0001);
        Guest::put32(module + M_Size, c_header);
        Guest::put32(module + M_Name, 0x30);
        Guest::put16(module + 0x10, 0x0555);
        Guest::put16(module + M_Type, c_resident[i].type);
        Guest::put16(module + M_Attributes, 0x8001);
        Guest::put16(module + 0x16, 1);  // the edition
        for (int n = 0; c_resident[i].name[n]; n++) Guest::put8(module + 0x30 + n, c_resident[i].name[n]);
        sealModule(module, c_header);
    }

    Guest::put16(at + D_ID, 0x4afc);
    Guest::put32(at + D_Init, m_residents + c_header);
    Guest::put16(at + D_TckSec, 100);
    Guest::put8(at + D_IRQFlag, 0xff);
    Guest::put32(at + D_ModDir, m_directory);
    Guest::put32(at + D_ModDir + 4, m_directory + c_entries * c_entry);
    Guest::put32(at + D_PrcDBT, m_processes);
    Guest::put32(at + D_Proc, m_descriptor);
    Guest::put32(at + D_TotRAM, 0x100000);
    Guest::put32(at + D_BootRAM, 0x100000);
    Guest::put32(at + D_MinBlk, 16);
    Guest::put32(at + D_BlkSiz, 256);
    Guest::put32(at + D_MPUTyp, 68070);
    Guest::put32(at + D_AddrLim, Guest::low + Guest::size);
    Guest::put16(at + D_ProcSz, 2048);
    Guest::put16(at + D_TSlice, 2);
    Guest::put16(at + D_Slice, 2);
    Guest::put32(at + D_Cigar, 0x01010101);
    Guest::put16(m_processes, c_processes);
    Guest::put16(m_processes + 2, 2048);
    m_tick = 0xffffffff;
}

// The clock in there.
void System::tickGlobals() {
    const uint32_t now = m_platform.ticks();
    if (now == m_tick) return;
    const bool newSecond = now / 100 != m_tick / 100;
    m_tick = now;
    Guest::put32(m_globals + D_Ticks, now);
    Guest::put16(m_globals + D_Tick, 100 - now % 100);
    if (!newSecond) return;
    uint32_t inDay;
    const uint32_t day = today(inDay), second = inDay / 100, date = gregorian(day);
    Guest::put32(m_globals + D_Second, 86400 - second);
    Guest::put32(m_globals + D_Julian, day);
    Guest::put16(m_globals + D_Year, date >> 16);
    Guest::put16(m_globals + D_Month, date);
}

// After a call that can change something about modules or processes.
void System::listModules() {
    uint32_t to = m_directory;
    const uint32_t end = m_directory + c_entries * c_entry;
    const auto put = [&](uint32_t module, uint32_t group, uint32_t size, uint16_t links) {
        if (to == end) return;
        Guest::put32(to, module);
        Guest::put32(to + 4, group);
        Guest::put32(to + 8, size);
        Guest::put16(to + 12, links);
        Guest::put16(to + 14, Guest::get16(module + 0x2e));
        to += c_entry;
    };
    for (unsigned i = 0; i < c_residents; i++) put(m_residents + i * c_header, m_residents, c_residents * c_header, 1);
    for (const auto& f : m_modules) {
        unsigned i = 0;
        for (uint32_t n = 0; f.at && n < f.size; n += (Guest::get32(f.at + n + M_Size) + 1) & ~1, i++) {
            if (!(f.hidden >> i & 1)) put(f.at + n, f.at, f.size, f.links);
        }
    }
    for (; to < end; to += c_entry) {
        if (Guest::get32(to)) Guest::put32(to, 0);
    }
    describeProcess();
}

// The awake one is the only one that has a descriptor.
void System::describeProcess() {
    const uint32_t at = m_descriptor;
    for (unsigned i = 1; i < c_processes; i++) Guest::put32(m_processes + i * 4, i == m_self.id ? at : 0);
    uint32_t count = 1, child = 0;
    for (const auto& p : m_others) {
        if (p.id && p.parent == m_self.id) child = p.id;
        count += p.id != 0;
    }
    Guest::put32(m_globals + D_Forks, count);
    Guest::put16(at, m_self.id);
    Guest::put16(at + 0x02, m_self.parent ? m_self.parent : 1);
    Guest::put16(at + 0x06, child);
    Guest::put16(at + 0x18, m_self.priority);
    Guest::put8(at + 0x20, '*');   // the queue: none, it runs
    Guest::put16(at + 0x26, m_self.signals ? m_self.queue[0] : 0);
    Guest::put32(at + 0x28, m_self.handler);
    Guest::put32(at + 0x2c, m_self.data);
    Guest::put32(at + 0x38, m_self.module);
    for (unsigned i = 1; i < c_traps; i++) {
        const auto& t = m_self.trap[i];
        const uint32_t resident = t.kind == Trap::Library ? 3 : 4;
        Guest::put32(at + 0x8c + (i - 1) * 4, t.kind == Trap::None ? 0 : t.kind == Trap::Module ? t.module : m_residents + resident * c_header);
        Guest::put32(at + 0xc8 + (i - 1) * 4, t.data);
    }
    for (unsigned i = 0; i < c_paths; i++) Guest::put16(at + 0x168 + i * 2, m_self.path[i] == c_closed ? 0 : m_self.path[i] + 1);
    unsigned n = 0;
    for (unsigned i = 0; i < m_blockCount && n < 32; i++) {
        const Block& b = m_blocks[i];
        if (!b.used || b.owner != m_self.id) continue;
        Guest::put32(at + 0x1a8 + n * 4, b.at);
        Guest::put32(at + 0x228 + n++ * 4, b.size);
        if (b.at == m_self.base) Guest::put32(at + 0x330, b.size);
    }
    for (; n < 32; n++) {
        Guest::put32(at + 0x1a8 + n * 4, 0);
        Guest::put32(at + 0x228 + n * 4, 0);
    }
    Guest::put32(at + 0x32c, m_self.base);
}

uint16_t System::systemVariable() {
    auto& d = m_cpu.d;
    const uint32_t offset = d[0] & 0xffff, size = d[1] & 0x7fffffff;
    if ((size != 1 && size != 2 && size != 4) || offset + size > c_globals || (size > 1 && (offset & 1))) return error::IllegalParameter;
    tickGlobals();
    const uint32_t at = m_globals + offset;
    const uint32_t value = size == 1 ? Guest::get8(at) : size == 2 ? Guest::get16(at) : Guest::get32(at);
    if (!(d[1] & 0x80000000)) {
        if ((offset != D_MinPty && offset != D_MaxAge) || size != 2) return error::NoPermission;
        Guest::put16(at, d[2]);
    } else {
        bool known = false;
        for (uint16_t k : c_known) known = known || k == offset;
        if (!known) without("F$SetSys", offset);
    }
    d[2] = value;
    return 0;
}

// F$GModDr, F$GPrDBT and F$GPrDsc: the same for a program that asks for a copy.
uint16_t System::copySystem(uint16_t code) {
    auto& d = m_cpu.d;
    const uint32_t to = m_cpu.a[0];
    uint32_t from = m_directory, size = c_entries * c_entry, count = d[1];
    if (code == call::GPrDBT) from = m_processes, size = c_processes * 4;
    if (code == call::GPrDsc) {
        if ((d[0] & 0xffff) != m_self.id) return error::BadProcess;
        describeProcess();
        from = m_descriptor;
        size = c_descriptor;
        count &= 0xffff;
    }
    if (!range(to, count)) return error::IllegalParameter;
    if (code != call::GPrDsc) d[1] = count < size ? count : size;
    for (uint32_t i = 0; i < count && (i < size || code == call::GPrDsc); i++) Guest::put8(to + i, i < size ? Guest::get8(from + i) : 0);
    return 0;
}

}  // namespace cdi
