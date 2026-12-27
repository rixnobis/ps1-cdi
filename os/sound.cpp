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
// Sound maps, VII.2.2.4 of the Green Book: ADPCM sound in the program's memory,
// SS_SM to make one and to have it heard, SS_SD to repeat and to mix. While one plays,
// the sound of a play from the disc is not heard.

#include "os/system.hh"

namespace cdi {

namespace {

// The numbers were looked up in a list of interface numbers. A running program has passed SM_Creat and
// SM_Info, the others are only from the list.
enum { SM_Creat, SM_Out, SM_Off, SM_Cncl, SM_Close };
enum { SM_Info, SM_Stat };
enum { SD_MMix, SD_SMix, SD_Loop };

// What the program can see of a map. It lies in front of the sound.
enum {
    SMD_Id = 0, SMD_StLoop = 2, SMD_EnLoop = 4, SMD_LpCnt = 6, SMD_LCntr = 8, SMD_SMAddr = 10, SMD_SMSize = 14,
    SMD_CurAddr = 18, SMD_ASYBlk = 22, SMD_NoGrps = 26, SMD_GrpNum = 28, SMD_Coding = 30, SMD_LpAddr = 32, SMD_Size = 48,
};

constexpr uint32_t c_group = 128, c_groups = 18, c_sector = c_group * c_groups;

// The coding byte of a subheader for each of the levels, and how long a sector of it is, in 75ths of a second.
const uint8_t c_codings[6] = {0x10, 0x11, 0x00, 0x01, 0x04, 0x05};
const uint8_t c_lengths[6] = {4, 2, 8, 4, 16, 8};

// Copies one unit of sound, 28 samples, from a group to another one. A group has eight of them with
// four bits, or four with eight.
void copyUnit(uint32_t from, unsigned a, uint32_t to, unsigned b, bool eight) {
    const uint8_t head = Guest::get8(from + 4 + a);
    if (eight) {
        for (unsigned i = 0; i < 4; i++) Guest::put8(to + i * 4 + b, head);
        for (unsigned i = 16; i < c_group; i += 4) Guest::put8(to + i + b, Guest::get8(from + i + a));
        return;
    }
    // The first four of the headers are there twice in a row, then the others.
    const unsigned at = b < 4 ? b : b + 4;
    Guest::put8(to + at, head);
    Guest::put8(to + at + 4, head);
    for (unsigned i = 16; i < c_group; i += 4) {
        const uint8_t v = Guest::get8(from + i + a / 2) >> (a & 1 ? 4 : 0) & 15, old = Guest::get8(to + i + b / 2);
        Guest::put8(to + i + b / 2, b & 1 ? (old & 15) | v << 4 : (old & 0xf0) | v);
    }
}

}  // namespace

void System::resetSound() {
    for (auto& m : m_maps) m = {};
    m_output = {};
    m_output.next = m_platform.ticks() * 75 - 600;
    m_platform.silence();
}

System::Map* System::map(uint32_t id) {
    id &= 0xffff;
    return id && id <= c_maps && m_maps[id - 1].at ? &m_maps[id - 1] : nullptr;
}

uint16_t System::createMap() {
    auto& d = m_cpu.d;
    const uint32_t level = d[3] & 7, sectors = ((d[4] & 0xffff) + c_groups - 1) / c_groups;
    if (level > 5 || !sectors) return error::BadParameter;
    for (unsigned i = 0; i < c_maps; i++) {
        Map& m = m_maps[i];
        if (m.at) continue;
        const uint32_t size = SMD_Size + sectors * c_sector, at = allocate(size);
        if (!at) return error::MemoryFull;
        for (uint32_t n = 0; n < size; n += 4) Guest::put32(at + n, 0);
        m = {};
        m.at = at;
        m.sectors = sectors;
        m.level = level;
        m.coding = c_codings[level] | (d[3] & 8 ? 0x40 : 0);
        Guest::put16(at + SMD_Id, i + 1);
        Guest::put32(at + SMD_SMAddr, at + SMD_Size);
        Guest::put32(at + SMD_SMSize, sectors * c_sector);
        Guest::put16(at + SMD_NoGrps, sectors * c_groups);
        Guest::put8(at + SMD_Coding, m.coding);
        d[0] = i + 1;
        m_cpu.a[0] = at + SMD_Size;
        return 0;
    }
    return error::IdFull;
}

// The output of the map that plays now is over.
void System::endOutput() {
    if (!m_output.map) return;
    m_output.map = nullptr;
    const uint32_t status = m_output.status;
    Guest::put16(status, 1);
    send(Guest::get16(status + 2), m_output.owner);
}

// The same at once.
void System::cutOutput() {
    if (mapHeard()) m_platform.silence();
    endOutput();
    m_output.next = m_platform.ticks() * 75 - 600;
}

uint16_t System::outputMap() {
    Map* m = map(m_cpu.d[3]);
    const uint32_t status = m_cpu.a[0];
    if (!m) return error::UnknownId;
    if ((status & 1) || !range(status, 4)) return error::IllegalParameter;
    endOutput();
    // Behind the sector that can be heard now, if it is of the same kind.
    const uint32_t now = m_platform.ticks() * 75;
    if (m->coding != m_output.coding || (int32_t)(m_output.next - now) < 0) {
        if (m->coding != m_output.coding && mapHeard()) m_platform.silence();
        m_output.next = now;
    }
    m_output.map = m;
    m_output.coding = m->coding;
    m_output.status = status;
    m_output.owner = m_self.id;
    m_output.sector = m->loops ? m->first : 0;
    m_output.loops = m->loops;
    Guest::put16(m->at + SMD_LCntr, m->loops);
    Guest::put32(m->at + SMD_ASYBlk, status);
    playMap();
    return 0;
}

// Hands on the sectors whose time has come.
void System::playMap() {
    while (Map* m = m_output.map) {
        if ((int32_t)(m_output.next - m_platform.ticks() * 75) > 0) return;
        const uint32_t from = m->at + SMD_Size + m_output.sector * c_sector;
        alignas(4) static uint8_t groups[c_sector];
        typedef uint32_t __attribute__((may_alias)) Word;
        for (uint32_t i = 0; i < c_sector; i += 4) {
            const uint32_t v = *reinterpret_cast<const Word*>(Guest::host(from + i));
            *reinterpret_cast<Word*>(groups + i) = (v & 0x00ff00ff) << 8 | (v >> 8 & 0x00ff00ff);
        }
        m_platform.sound(groups, m->coding);
        m_output.next += c_lengths[m->level] * 100;
        m_output.now = m_output.sector;
        Guest::put32(m->at + SMD_CurAddr, from);
        Guest::put16(m->at + SMD_GrpNum, m_output.sector * c_groups);
        if (m_output.loops && m_output.sector >= m->last) {
            Guest::put16(m->at + SMD_LCntr, --m_output.loops);
            if (m_output.loops) {
                m_output.sector = m->first;
            } else {
                endOutput();
            }
        } else if (++m_output.sector >= m->sectors) {
            endOutput();
        }
    }
}

// Whether maps keep the sound of the disc out. The last sector is still heard for
// a while after the end.
bool System::mapHeard() const {
    return m_output.map || (int32_t)(m_output.next + 600 - m_platform.ticks() * 75) > 0;
}

// Takes one channel from each of two maps for the left and the right of a third.
uint16_t System::mixMaps(bool stereo) {
    auto& d = m_cpu.d;
    Map* const in[2] = {map(d[3]), map(d[4])};
    Map* const out = map(d[5]);
    if (!in[0] || !in[1] || !out) return error::UnknownId;
    if (in[0]->level != in[1]->level || (in[0]->level & 1) != stereo || out->level != (in[0]->level | 1)) return error::BadParameter;
    const bool eight = out->level < 2;
    const uint32_t units = eight ? 4 : 8, perGroup = stereo ? units / 2 : units;
    const uint32_t skip = (d[6] & 0xffff) * c_groups;
    if (skip >= in[0]->sectors * c_groups) return error::BadParameter;
    uint32_t count = out->sectors * c_groups * units / 2;
    for (int i = 0; i < 2; i++) {
        const uint32_t there = (in[i]->sectors * c_groups - (i ? 0 : skip)) * perGroup;
        if (there < count) count = there;
    }
    for (int i = 0; i < 2; i++) {
        const uint32_t from = in[i]->at + SMD_Size + (i ? 0 : skip * c_group), to = out->at + SMD_Size;
        const uint32_t side = stereo ? (d[7] & 0xffff) >> (1 - i) & 1 : 0;
        for (uint32_t n = 0; n < count; n++) {
            const uint32_t a = stereo ? n % perGroup * 2 + side : n % perGroup;
            copyUnit(from + n / perGroup * c_group, a, to + n / (units / 2) * c_group, n % (units / 2) * 2 + i, eight);
        }
    }
    return 0;
}

uint16_t System::setSound(bool data) {
    auto& d = m_cpu.d;
    const uint32_t function = d[2] & 0xffff;
    if (data) {
        switch (function) {
            case SD_MMix:
                return mixMaps(false);
            case SD_SMix:
                return mixMaps(true);
            case SD_Loop: {
                Map* m = map(d[3]);
                if (!m) return error::UnknownId;
                const uint32_t first = (d[4] & 0xffff) / c_groups, last = (d[5] & 0xffff) / c_groups;
                if (first > last || first >= m->sectors) return error::BadParameter;
                m->first = first;
                m->last = last < m->sectors ? last : m->sectors - 1;
                m->loops = d[6];
                if (m_output.map == m) m_output.loops = m->loops;
                Guest::put16(m->at + SMD_StLoop, d[4]);
                Guest::put16(m->at + SMD_EnLoop, d[5]);
                Guest::put16(m->at + SMD_LpCnt, m->loops);
                Guest::put16(m->at + SMD_LCntr, m->loops);
                Guest::put32(m->at + SMD_LpAddr, m->at + SMD_Size + first * c_sector);
                return 0;
            }
        }
        return without("SS_SD", function);
    }
    switch (function) {
        case SM_Creat:
            return createMap();
        case SM_Out:
            return outputMap();
        case SM_Off:
            cutOutput();
            return 0;
        case SM_Cncl:
            return map(d[3]) ? 0 : error::UnknownId;
        case SM_Close: {
            Map* m = map(d[3]);
            if (!m) return error::UnknownId;
            if (m_output.map == m) {
                m_platform.silence();
                endOutput();
            }
            release(m->at);
            *m = {};
            return 0;
        }
    }
    stopAt("SS_SM", function);
    return 0;
}

uint16_t System::getSound() {
    const uint32_t function = m_cpu.d[2] & 0xffff, to = m_cpu.a[0];
    switch (function) {
        case SM_Info: {
            const Map* m = map(m_cpu.d[3]);
            if (!m) return error::UnknownId;
            m_cpu.a[0] = m->at;
            return 0;
        }
        case SM_Stat:
            if (!m_output.map) return error::NoPlay;
            if ((to & 1) || !range(to, 8)) return error::IllegalParameter;
            Guest::put16(to, m_output.now);
            Guest::put16(to + 2, m_output.map->sectors);
            Guest::put16(to + 4, m_output.loops);
            Guest::put16(to + 6, 0);
            return 0;
    }
    stopAt("SS_SM", function);
    return 0;
}

}  // namespace cdi
