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
// The smaller calls of the kernel, chapter 1 of the OS-9/68000 system calls manual: dates, names,
// bit maps, checksums, a look at memory, and alarms.

#include "os/calendar.hh"
#include "os/system.hh"

namespace cdi {

namespace {


uint32_t clock(uint32_t seconds) { return (seconds / 3600) << 16 | (seconds / 60 % 60) << 8 | seconds % 60; }
uint32_t seconds(uint32_t time) { return (time >> 16 & 255) * 3600 + (time >> 8 & 255) * 60 + (time & 255); }

// From a length of time as programs give it to hundredths of a second.
uint32_t ticks(uint32_t time) {
    if (!(time & 0x80000000)) return time;
    time &= 0x7fffffff;
    return time / 256 * 100 + (time % 256 * 100 + 255) / 256;
}

char lower(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

bool nameCharacter(char c) {
    return (lower(c) >= 'a' && lower(c) <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '$';
}

}  // namespace

uint32_t julian(uint32_t year, uint32_t month, uint32_t day) {
    const uint32_t a = (14 - month) / 12, y = year + 4800 - a, m = month + 12 * a - 3;
    return day + (153 * m + 2) / 5 + 365 * y + y / 4 - y / 100 + y / 400 - 32045 - 1;
}

uint32_t gregorian(uint32_t number) {
    const uint32_t a = number + 1 + 32044, b = (4 * a + 3) / 146097, c = a - 146097 * b / 4;
    const uint32_t d = (4 * c + 3) / 1461, e = c - 1461 * d / 4, m = (5 * e + 2) / 153;
    return (100 * b + d - 4800 + m / 10) << 16 | (m + 3 - 12 * (m / 10)) << 8 | (e - (153 * m + 2) / 5 + 1);
}

uint32_t System::moduleCrc(uint32_t at, uint32_t size, uint32_t crc) {
    while (size--) {
        crc ^= Guest::get8(at++) << 16;
        for (int i = 0; i < 8; i++) crc = (crc << 1) ^ ((crc & 0x800000) ? 0x800063 : 0);
        crc &= 0xffffff;
    }
    return crc;
}

// The date as OS-9 counts days, and the hundredths of a second since midnight.
uint32_t System::today(uint32_t& inDay) const {
    const uint32_t now = m_platform.ticks();
    const uint32_t time = m_firstTime + now % c_ticksInDay;
    inDay = time % c_ticksInDay;
    return m_firstDay + now / c_ticksInDay + time / c_ticksInDay;
}

uint16_t System::setTime() {
    const uint32_t date = m_cpu.d[1], month = date >> 8 & 255, time = seconds(m_cpu.d[0]);
    if (!date) return 0;  // only starts the clock of a player
    if (month < 1 || month > 12 || time >= 86400) return error::IllegalParameter;
    const uint32_t now = m_platform.ticks(), passed = now % c_ticksInDay;
    m_firstDay = julian(date >> 16, month, date & 255) - now / c_ticksInDay - (time * 100 < passed ? 1 : 0);
    m_firstTime = (time * 100 + c_ticksInDay - passed) % c_ticksInDay;
    m_tick = 0xffffffff;
    return 0;
}

uint16_t System::time() {
    auto& d = m_cpu.d;
    const uint32_t format = d[0] & 0xffff, now = m_platform.ticks();
    uint32_t inDay;
    const uint32_t day = today(inDay), second = inDay / 100;
    if (format > 3) return error::IllegalParameter;
    d[0] = format & 1 ? second : clock(second);
    d[1] = format & 1 ? day : gregorian(day);
    d[2] = (day + 2) % 7;
    if (format & 2) d[3] = 100 << 16 | now % 100;
    return 0;
}

uint16_t System::date(bool toJulian) {
    auto& d = m_cpu.d;
    if (toJulian) {
        const uint32_t month = d[1] >> 8 & 255;
        if (month < 1 || month > 12) return error::IllegalParameter;
        d[0] = seconds(d[0]);
        d[1] = julian(d[1] >> 16, month, d[1] & 255);
    } else {
        d[0] = clock(d[0]);
        d[1] = gregorian(d[1]);
    }
    return 0;
}

// F$SchBit, F$AllBit and F$DelBit. The first bit of a map is the highest one of its first byte.
uint16_t System::bitMap(uint16_t code) {
    auto& d = m_cpu.d;
    const uint32_t map = m_cpu.a[0];
    uint32_t bit = d[0] & 0xffff;
    const uint32_t count = d[1] & 0xffff;
    if (code == call::SchBit) {
        const uint32_t end = m_cpu.a[1];
        if (end < map || !range(map, end - map)) return error::IllegalParameter;
        uint32_t best = 0, where = bit, run = 0;
        for (; bit < (end - map) * 8 && best < count; bit++) {
            run = Guest::get8(map + bit / 8) >> (7 - bit % 8) & 1 ? 0 : run + 1;
            if (run > best) {
                best = run;
                where = bit + 1 - run;
            }
        }
        d[0] = (d[0] & 0xffff0000) | (where & 0xffff);
        d[1] = (d[1] & 0xffff0000) | best;
        // The carry says so, and there is no number for it.
        if (best < count) return c_carry;
        return 0;
    }
    if (count && !range(map + bit / 8, (bit % 8 + count + 7) / 8)) return error::IllegalParameter;
    for (uint32_t i = 0; i < count; i++, bit++) {
        const uint32_t at = map + bit / 8, old = Guest::get8(at), mask = 0x80 >> bit % 8;
        Guest::put8(at, code == call::AllBit ? old | mask : old & ~mask);
    }
    return 0;
}

uint16_t System::parseName() {
    auto& a = m_cpu.a;
    uint32_t from = a[0];
    if (range(from, 1) && Guest::get8(from) == '/') from++;
    uint32_t end = from;
    while (range(end, 1) && nameCharacter(Guest::get8(end))) end++;
    if (end == from || !range(end, 1)) return error::BadName;
    m_cpu.d[0] = (m_cpu.d[0] & ~255) | Guest::get8(end);
    m_cpu.d[1] = (m_cpu.d[1] & 0xffff0000) | ((end - from) & 0xffff);
    a[0] = from;
    a[1] = end;
    return 0;
}

uint16_t System::compareNames() {
    uint32_t pattern = m_cpu.a[0], target = m_cpu.a[1];
    const uint32_t end = pattern + (m_cpu.d[1] & 0xffff);
    if (!range(pattern, end - pattern)) return error::IllegalParameter;
    uint32_t star = 0, again = 0;  // behind the last asterisk, and what it has not taken yet
    while (range(target, 1)) {
        const char c = Guest::get8(target);
        const char p = pattern < end ? Guest::get8(pattern) : 0;
        if (p == '*') {
            star = ++pattern;
            again = target;
        } else if (c && pattern < end && (p == '?' || lower(p) == lower(c))) {
            pattern++;
            target++;
        } else if (!c && pattern == end) {
            return 0;
        } else if (star && c) {
            pattern = star;
            target = ++again;
        } else {
            return error::Different;
        }
    }
    return error::IllegalParameter;
}

uint16_t System::crc(bool module) {
    auto& d = m_cpu.d;
    const uint32_t at = m_cpu.a[0];
    if (!module) {
        if (!at) {
            uint32_t crc = d[1] & 0xffffff;
            for (int i = 0; i < 8; i++) crc = (crc << 1) ^ ((crc & 0x800000) ? 0x800063 : 0);
            d[1] = crc | 0xff000000;
            return 0;
        }
        if (!range(at, d[0])) return error::IllegalParameter;
        d[1] = moduleCrc(at, d[0], d[1] & 0xffffff) | 0xff000000;
        return 0;
    }
    if ((at & 1) || !range(at, 0x30) || Guest::get16(at) != 0x4afc) return error::BadModuleId;
    const uint32_t size = Guest::get32(at + 4);
    if (size < 0x34 || (size & 1) || !range(at, size)) return error::BadModuleId;
    sealModule(at, size);
    return 0;
}

// Gives a module its parity and its checksum.
void System::sealModule(uint32_t at, uint32_t size) {
    uint32_t parity = 0xffff;
    for (int i = 0; i < 0x2e; i += 2) parity ^= Guest::get16(at + i);
    Guest::put16(at + 0x2e, parity);
    Guest::put8(at + size - 4, 0);
    Guest::put32(at + size - 4, ~moduleCrc(at, size - 3, 0xffffff) & 0xffffff);
}

// F$DatMod: a module without code, for processes to share.
uint16_t System::dataModule() {
    auto& d = m_cpu.d;
    auto& a = m_cpu.a;
    char name[64];
    uint32_t end;
    if (!pathName(a[0], name, sizeof(name), &end)) return error::BadPathName;
    if (findModule(name)) return error::KnownModule;
    uint32_t length = 0;
    while (name[length++]) {}
    // Header, name, data, checksum.
    const uint32_t data = (0x34 + length + 15) & ~15;
    if (d[0] > Guest::size) return error::MemoryFull;
    const uint32_t size = (data + d[0] + 4 + 15) & ~15, type = d[3] & 0xffff ? d[3] & 0xffff : 0x0400;
    // The color is optional, and nothing says whether d4 has one.
    uint32_t at = d[4] == c_bankA || d[4] == c_bankB ? allocate(size, 0, d[4]) : 0;
    if (!at) at = allocate(size, 0);
    if (!at) return error::MemoryFull;
    for (uint32_t i = 0; i < size; i += 2) Guest::put16(at + i, 0);
    Guest::put16(at, 0x4afc);
    Guest::put16(at + 2, 1);
    Guest::put32(at + 4, size);
    Guest::put32(at + 0x0c, 0x34);
    Guest::put16(at + 0x10, d[2]);
    Guest::put16(at + 0x12, type);
    Guest::put16(at + 0x14, d[1]);
    Guest::put32(at + 0x30, data);
    for (uint32_t i = 0; i < length; i++) Guest::put8(at + 0x34 + i, name[i]);
    sealModule(at, size);
    if (const Error e = addModules(at, size)) {
        release(at);
        return e;
    }
    fileOf(at)->links = 1;
    d[0] = (d[0] & 0xffff0000) | type;
    d[1] &= 0xffff;
    a[0] = end;
    a[1] = at + data;
    a[2] = at;
    return 0;
}

uint16_t System::freeMemory() {
    auto& d = m_cpu.d;
    const uint32_t from = d[0], room = d[1] / 8;
    if (!range(m_cpu.a[0], d[1]) || (m_cpu.a[0] & 1)) return error::IllegalParameter;
    uint32_t count = 0, listed = 0, free = 0, to = m_cpu.a[0];
    for (unsigned i = 0; i < m_blockCount; i++) {
        const Block& b = m_blocks[i];
        if (b.used) continue;
        count++;
        free += b.size;
        if (b.at < from || listed == room) continue;
        Guest::put32(to, b.at);
        Guest::put32(to + 4, b.size);
        to += 8;
        listed++;
    }
    if (listed * 8 + 4 <= d[1]) Guest::put32(to, 0);
    d[0] = 16;
    d[1] = count;
    d[2] = Guest::size;
    d[3] = free;
    return 0;
}

// F$Mem. The data area only grows here, and keeps its size when it should shrink.
uint16_t System::resize() {
    auto& d = m_cpu.d;
    const uint32_t size = extend(m_self.base, d[0]);
    if (!size) return error::MemoryFull;
    d[0] = size;
    m_cpu.a[1] = m_self.base + size;
    return 0;
}

uint16_t System::copyMemory() {
    const uint32_t count = m_cpu.d[1], from = m_cpu.a[0], to = m_cpu.a[1];
    if (!range(from, count) || !range(to, count)) return error::IllegalParameter;
    for (uint32_t i = 0; i < count; i++) Guest::put8(to + i, Guest::get8(from + i));
    return 0;
}

uint16_t System::alarm() {
    auto& d = m_cpu.d;
    enum { Delete, Set, Cycle, AtDate, AtJulian };
    const uint32_t function = d[1] & 0xffff, now = m_platform.ticks();
    if (function == Delete) {
        bool found = d[0] == 0;
        for (auto& l : m_alarms) {
            if (l.owner != m_self.id || (d[0] && l.id != d[0])) continue;
            l.owner = 0;
            found = true;
        }
        return found ? 0 : error::IllegalParameter;
    }
    if (function > AtJulian || d[0]) return error::IllegalParameter;
    for (auto& l : m_alarms) {
        if (l.owner) continue;
        l.period = 0;
        if (function <= Cycle) {
            uint32_t length = ticks(d[3]);
            if (!length) length = 1;
            l.due = now + length;
            if (function == Cycle) l.period = length;
        } else {
            const uint32_t month = d[4] >> 8 & 255;
            if (function == AtDate && (month < 1 || month > 12)) return error::IllegalParameter;
            const uint32_t day = function == AtDate ? julian(d[4] >> 16, month, d[4] & 255) : d[4];
            const uint32_t second = function == AtDate ? seconds(d[3]) : d[3];
            // One that is far away never comes.
            l.due = day < m_firstDay ? now : day - m_firstDay > 200 ? now + 0x7fffffff : (day - m_firstDay) * c_ticksInDay + second * 100 - m_firstTime;
        }
        l.owner = m_self.id;
        l.signal = d[2];
        l.id = ++m_alarmId;
        d[0] = l.id;
        return 0;
    }
    return error::MemoryFull;
}

// Sends the signals of the alarms that have come.
void System::ring() {
    const uint32_t now = m_platform.ticks();
    for (auto& l : m_alarms) {
        if (!l.owner || (int32_t)(l.due - now) > 0) continue;
        const uint16_t owner = l.owner;
        if (l.period) {
            // One signal for all that a slow field has missed.
            while ((int32_t)(l.due - now) <= 0) l.due += l.period;
        } else {
            l.owner = 0;
        }
        send(l.signal, owner);
    }
}

}  // namespace cdi
