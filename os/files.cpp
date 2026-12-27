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

// Paths: the terminal, the video and pointing devices, and the files of /nvr, which live in memory. The
// current directory is on the disc, which is in disc.cpp.

#include "os/system.hh"

namespace cdi {

namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

// Compares without regard to case. With `prefix`, b may go on after a.
bool same(const char* a, const char* b, bool prefix = false) {
    while (*a && lower(*a) == lower(*b)) a++, b++;
    return *a == 0 && (prefix || *b == 0);
}

enum : uint8_t { c_read = 1, c_write = 2, c_directory = 0x80 };
constexpr uint32_t c_header = 62;
constexpr uint32_t c_channels = 14;  // where the options of a disc path have the channel mask

}  // namespace

void System::resetPaths() {
    for (auto& p : m_open) p = {};
    for (auto& n : m_self.path) n = c_closed;
    m_open[0].kind = Kind::Terminal;
    m_open[0].mode = c_read | c_write;
    m_open[0].links = 3;
    for (int i = 0; i < 3; i++) m_self.path[i] = 0;
    for (auto& f : m_files) f = {};

    // The configuration status descriptor, which programs read to find the
    // devices. The format is in appendix VII.2.6 of the Green Book, where only
    // /nvr has a fixed name.
    const char* const csd[] = {
        "0:cdrtos:RV=\"1.1\":\r1:/cd:\r2:/ap:AD#0:\r3:/vid:LI=\"", m_lines == 280 ? "625" : "525", "\":TV:\r4:/nvr:SZ#8:\r",
        "5:/ptr1:CL=\"c\":\r5:/ptr2:CL=\"c\":\r",
    };
    File& f = m_files[0];
    f.used = true;
    for (int i = 0; i < 3; i++) f.name[i] = "csd"[i];
    f.attributes = 0x1b;
    for (const char* part : csd) {
        while (*part) m_nvr[f.size++] = *part++;
    }
    f.room = f.size;
}

System::Path* System::path() {
    const uint32_t n = m_cpu.d[0] & 0xffff;
    if (n >= c_paths || m_self.path[n] == c_closed) return nullptr;
    return &m_open[m_self.path[n]];
}

// One number less for something open.
void System::close(uint8_t n) {
    Path& p = m_open[n];
    if (--p.links) return;
    if (m_play.path == &p) {
        m_play.path = nullptr;
        if (!mapHeard()) m_platform.silence();
    }
    p.kind = Kind::Closed;
}

// The number of a path for something open, or -1.
int System::openPath(uint8_t open) {
    for (unsigned i = 0; i < c_paths; i++) {
        if (m_self.path[i] != c_closed) continue;
        m_self.path[i] = open;
        m_open[open].links++;
        return i;
    }
    return -1;
}

bool System::pathName(uint32_t at, char* out, unsigned size, uint32_t* end) const {
    unsigned n = 0;
    for (; range(at, 1); at++) {
        const char c = Guest::get8(at);
        if (c <= ' ') break;
        if (n + 1 == size) return false;
        out[n++] = c;
    }
    out[n] = 0;
    *end = at;
    return n != 0;
}

// Takes a name in the /nvr directory.
int System::findFile(const char* name) const {
    for (unsigned i = 0; i < c_files; i++) {
        if (m_files[i].used && same(m_files[i].name, name)) return i;
    }
    return -1;
}

// What the files leave of /nvr. The header of each takes 62 bytes, by the Green Book, figure VII.47.
uint32_t System::nvrFree() const {
    uint32_t used = c_header + 8;  // the free block has one too
    for (const auto& f : m_files) {
        if (f.used) used += c_header + f.room;
    }
    return used < c_nvrSize ? c_nvrSize - used : 0;
}

// Gives a file room for so many bytes, up or down.
bool System::grow(File& file, uint32_t size) {
    if (size > file.room && size - file.room > nvrFree()) return false;
    uint32_t end = 0;
    for (const auto& f : m_files) {
        if (f.used && f.at + f.room > end) end = f.at + f.room;
    }
    const uint32_t from = file.at + file.room, to = file.at + size;
    if (to > from) {
        for (uint32_t i = end; i > from; i--) m_nvr[i - 1 + to - from] = m_nvr[i - 1];
        for (uint32_t i = from; i < to; i++) m_nvr[i] = 0;
    } else {
        for (uint32_t i = from; i < end; i++) m_nvr[i + to - from] = m_nvr[i];
    }
    for (auto& f : m_files) {
        if (f.used && &f != &file && f.at >= from) f.at += to - from;
    }
    file.room = size;
    return true;
}

// The directory of /nvr as a file: 28 bytes of a name and the number of a descriptor, for each file.
uint8_t System::nvrRecord(uint32_t position) const {
    unsigned n = position / 32;
    const uint32_t at = position % 32;
    for (unsigned i = 0; i < c_files; i++) {
        if (!m_files[i].used || n--) continue;
        return at < 28 ? m_files[i].name[at] : at == 31 ? i + 1 : 0;
    }
    return 0;
}

// Attributes, owner, date, link count, size, date of creation.
uint16_t System::fileDescriptor(unsigned file) {
    const uint32_t count = m_cpu.d[2] & 0xffff, to = m_cpu.a[0];
    if (file >= c_files || !m_files[file].used || !range(to, count)) return error::IllegalParameter;
    const uint32_t size = m_files[file].size;
    const uint8_t fd[16] = {m_files[file].attributes, 0, 0, 95, 1, 1, 0, 0, 1, (uint8_t)(size >> 24), (uint8_t)(size >> 16),
                            (uint8_t)(size >> 8), (uint8_t)size, 95, 1, 1};
    for (uint32_t i = 0; i < count; i++) Guest::put8(to + i, i < 16 ? fd[i] : 0);
    return 0;
}

uint16_t System::callPath(uint16_t code) {
    switch (code) {
        case call::Open:
            return open(false);
        case call::Create:
            return open(true);
        case call::Delete:
            return remove();
        case call::MakDir:
            return error::NoAccess;
        case call::ChgDir:
            return changeDirectory();
    }
    Path* p = path();
    if (!p) return error::BadPath;
    switch (code) {
        case call::Close:
            close(p - m_open);
            m_self.path[m_cpu.d[0] & 0xffff] = c_closed;
            return 0;
        case call::Dup: {
            const int n = openPath(p - m_open);
            if (n < 0) return error::PathTableFull;
            m_cpu.d[0] = n;
            return 0;
        }
        case call::Read:
            return read(false);
        case call::ReadLn:
            return read(true);
        case call::Write:
            return write(false);
        case call::WritLn:
            return write(true);
        case call::Seek:
            p->position = m_cpu.d[1];
            p->foreign = 0;
            return 0;
        case call::GetStt:
            return getStat();
        case call::SetStt:
            return setStat();
    }
    return error::UnknownService;
}

uint16_t System::open(bool create) {
    const uint8_t mode = m_cpu.d[0];
    char name[128];
    uint32_t end;
    if (!pathName(m_cpu.a[0], name, sizeof(name), &end)) return error::BadPathName;
    if (m_progress == 0) {
        char* const known = m_names[m_named++ % 6];
        for (unsigned i = 0; i < 31; i++) known[i] = i && !known[i - 1] ? 0 : name[i];
    }
    Path fresh = {};
    fresh.mode = mode;
    if (same("/term", name) || same("/t2", name)) {
        fresh.kind = Kind::Terminal;
    } else if (same("/vid", name)) {
        fresh.kind = Kind::Video;
    } else if (same("/ap", name)) {
        fresh.kind = Kind::Audio;
    } else if (same("/ptr1", name) || same("/ptr2", name)) {
        fresh.kind = Kind::Pointer;
        fresh.file = name[4] - '1';
    } else if (same("/nvr", name) || same("/nvr/", name)) {
        if (create) return error::BadPathName;
        fresh.kind = Kind::Files;
    } else if (same("/nvr/", name, true)) {
        if (mode & c_directory) return error::PathNotFound;
        int found = findFile(name + 5);
        if (create) {
            if (found >= 0) return error::FileExists;
            unsigned length = 0;
            while (name[5 + length]) length++;
            if (length == 0 || length >= sizeof(m_files[0].name)) return error::BadPathName;
            for (unsigned i = 0; i < c_files && found < 0; i++) {
                if (!m_files[i].used) found = i;
            }
            // Bit 5 of the mode says that there is a size, for other devices. The book wants one for
            // this in any case, but it can also be what was left in d2.
            uint32_t room = m_cpu.d[2];
            if (found < 0 || !nvrFree()) return error::MemoryFull;
            if (room > nvrFree()) {
                if (mode & 0x20) return error::MemoryFull;
                room = 0;
            }
            uint32_t end = 0;
            for (const auto& f : m_files) {
                if (f.used && f.at + f.room > end) end = f.at + f.room;
            }
            m_files[found] = {};
            m_files[found].used = true;
            m_files[found].attributes = m_cpu.d[1];
            m_files[found].at = end;
            grow(m_files[found], room);
            for (unsigned i = 0; i < length; i++) m_files[found].name[i] = name[5 + i];
        }
        if (found < 0) return error::PathNotFound;
        fresh.kind = Kind::File;
        fresh.file = found;
    } else {
        if (create) return error::WriteProtect;
        if (!onDisc(name)) return error::PathNotFound;
        if (const Error e = openDisc(name, mode, fresh)) return e;
    }
    for (unsigned i = 0; i < c_open; i++) {
        if (m_open[i].kind != Kind::Closed) continue;
        m_open[i] = fresh;
        m_open[i].links = 0;
        const int n = openPath(i);
        if (n < 0) {
            m_open[i].kind = Kind::Closed;
            break;
        }
        m_cpu.d[0] = n;
        m_cpu.a[0] = end;
        return 0;
    }
    return error::PathTableFull;
}

uint16_t System::remove() {
    char name[64];
    uint32_t end;
    if (!pathName(m_cpu.a[0], name, sizeof(name), &end)) return error::BadPathName;
    if (!same("/nvr/", name, true)) return error::PathNotFound;
    const int found = findFile(name + 5);
    if (found < 0) return error::PathNotFound;
    for (const auto& p : m_open) {
        if (p.kind == Kind::File && p.file == found) return error::DeviceBusy;
    }
    grow(m_files[found], 0);
    m_files[found].used = false;
    m_cpu.a[0] = end;
    return 0;
}

uint16_t System::read(bool line) {
    Path& p = *path();
    const uint32_t to = m_cpu.a[0];
    uint32_t count = m_cpu.d[1];
    if (!range(to, count)) return error::IllegalParameter;
    if (p.kind == Kind::Disc) {
        const Error e = readDisc(p, to, count, line);
        if (!e) m_cpu.d[1] = m_progress;
        return e;
    }
    if (p.kind != Kind::File && p.kind != Kind::Files) return error::EndOfFile;  // no keyboard
    uint32_t size = 0;
    if (p.kind == Kind::File) {
        size = m_files[p.file].size;
    } else {
        for (const auto& f : m_files) size += f.used ? 32 : 0;
    }
    if (p.position >= size) return error::EndOfFile;
    if (count > size - p.position) count = size - p.position;
    uint32_t done = 0;
    while (done < count) {
        const uint8_t c = p.kind == Kind::File ? m_nvr[m_files[p.file].at + p.position] : nvrRecord(p.position);
        p.position++;
        Guest::put8(to + done++, c);
        if (line && c == '\r') break;
    }
    m_cpu.d[1] = done;
    return 0;
}

uint16_t System::write(bool line) {
    Path& p = *path();
    const uint32_t from = m_cpu.a[0];
    uint32_t count = m_cpu.d[1];
    if (!range(from, count)) return error::IllegalParameter;
    if (line) {
        for (uint32_t i = 0; i < count; i++) {
            if (Guest::get8(from + i) == '\r') count = i + 1;
        }
    }
    if (p.kind == Kind::Disc || p.kind == Kind::Files) return error::BadMode;
    if (p.kind == Kind::Video || p.kind == Kind::Pointer || p.kind == Kind::Audio) {
        m_cpu.d[1] = count;
        return without("text on the video device");
    }
    if (p.kind == Kind::Terminal) {
        char buffer[64];
        unsigned n = 0;
        for (uint32_t i = 0; i < count; i++) {
            const char c = Guest::get8(from + i);
            buffer[n++] = c == '\r' ? '\n' : c;
            if (n == sizeof(buffer) || i + 1 == count) {
                m_platform.print(buffer, n);
                n = 0;
            }
        }
    } else {
        File& f = m_files[p.file];
        if (count > c_nvrSize || p.position > c_nvrSize) return error::WriteError;
        if (p.position + count > f.room && !grow(f, p.position + count)) return error::WriteError;
        for (uint32_t i = 0; i < count; i++) m_nvr[f.at + p.position++] = Guest::get8(from + i);
        if (p.position > f.size) f.size = p.position;
    }
    m_cpu.d[1] = count;
    return 0;
}

uint16_t System::getStat() {
    Path& p = *path();
    auto& d = m_cpu.d;
    const uint32_t to = m_cpu.a[0];
    const bool file = p.kind == Kind::File, disc = p.kind == Kind::Disc;
    const uint32_t size = file ? m_files[p.file].size : p.size;
    switch (d[1] & 0xffff) {
        case stat::Free:
            if (!file && p.kind != Kind::Files) return error::UnknownService;
            d[0] = nvrFree();
            return 0;
        case stat::FDInf:
            if (!file && p.kind != Kind::Files) return error::UnknownService;
            return fileDescriptor(d[3] - 1);
        case stat::Opt:
            if (!range(to, 128)) return error::IllegalParameter;
            for (int i = 0; i < 128; i++) Guest::put8(to + i, 0);
            Guest::put8(to, file || disc ? 1 : 0);  // the device type: SCF, or disk-like
            if (disc && !(to & 1)) Guest::put32(to + c_channels, p.channels);
            return 0;
        case stat::DevNm: {
            if (!range(to, 32)) return error::IllegalParameter;
            const char* name = file || p.kind == Kind::Files ? "nvr"
                               : disc                     ? "cd"
                               : p.kind == Kind::Terminal ? "term"
                               : p.kind == Kind::Video    ? "vid"
                               : p.kind == Kind::Audio    ? "ap"
                               : p.file                   ? "ptr2"
                                                          : "ptr1";
            for (int i = 0; i < 32; i++) Guest::put8(to + i, *name ? *name++ : 0);
            return 0;
        }
        case stat::Size:
            if (!file && !disc) return error::UnknownService;
            d[2] = size;
            return 0;
        case stat::Pos:
            if (!file && !disc) return error::UnknownService;
            d[2] = p.position;
            return 0;
        case stat::EndOfFile:
            if ((file || disc) && p.position >= size) return error::EndOfFile;
            d[1] = 0;
            return 0;
        case stat::FD:
            if (!file) return error::UnknownService;
            return fileDescriptor(p.file);
        case stat::PT:
            // A path to the video device has path.file 0, the first pointer: programs ask through that too.
            if (p.kind == Kind::Pointer || p.kind == Kind::Video) return pointer(p, false);
            break;
        case stat::SM:
            if (p.kind == Kind::Audio) return getSound();
            break;
    }
    return error::UnknownService;
}

uint16_t System::setStat() {
    Path& p = *path();
    switch (m_cpu.d[1] & 0xffff) {
        case stat::Opt: {
            const uint32_t from = m_cpu.a[0] + c_channels;
            if (p.kind == Kind::Disc && !(from & 1) && range(from, 4)) p.channels = Guest::get32(from);
            return 0;
        }
        case stat::Attr:
            return 0;
        case stat::Size: {
            if (p.kind != Kind::File) return error::UnknownService;
            File& f = m_files[p.file];
            const uint32_t size = m_cpu.d[2];
            if (size > c_nvrSize || !grow(f, size)) return error::MemoryFull;
            f.size = size;
            return 0;
        }
        case stat::DC:
            if (p.kind == Kind::Video) return displayControl();
            break;
        case stat::SM:
        case stat::SD:
            if (p.kind == Kind::Audio) return setSound((m_cpu.d[1] & 0xffff) == stat::SD);
            break;
        case stat::SC:
            if (p.kind != Kind::Audio) break;
            if (m_cpu.d[2] & 0xffff) return without("SS_SC", m_cpu.d[2] & 0xffff);
            m_platform.attenuation(m_cpu.d[3]);
            return 0;
        case stat::DP:
        case stat::DR:
        case stat::CO:
            if (p.kind == Kind::Video) return without(statName(m_cpu.d[1]), m_cpu.d[2] & 0xffff);
            break;
        case stat::DM:
        case stat::RG:
            if (p.kind != Kind::Video) break;
            stopAt(statName(m_cpu.d[1]), m_cpu.d[2] & 0xffff);
            return 0;
        case stat::GC:
            if (p.kind == Kind::Video) return cursorControl();
            break;
        case stat::PT:
            if (p.kind == Kind::Pointer || p.kind == Kind::Video) return pointer(p, true);
            break;
    }
    if (p.kind == Kind::Audio) {
        if ((m_cpu.d[1] & 0xffff) == stat::Abort) {
            cutOutput();
            return 0;
        }
        return without("the audio device", m_cpu.d[1] & 0xffff);
    }
    if (p.kind == Kind::Disc) {
        switch (m_cpu.d[1] & 0xffff) {
            case stat::Play:
                return startPlay(p);
            case stat::Abort:
                if (m_play.path) endPlay(error::Aborted);
                if (!mapHeard()) m_platform.silence();
                return 0;
            case stat::Pause:
                m_play.paused = true;
                if (!mapHeard()) m_platform.silence();
                return 0;
            case stat::Disable:  // the buttons on the front of a player
            case stat::Enable:
                return 0;
            case stat::Seek: {
                const uint32_t status = m_cpu.a[0];
                if ((status & 1) || !range(status, 4)) return error::IllegalParameter;
                if (m_play.path) return error::DeviceBusy;
                p.position = m_cpu.d[2];
                p.foreign = 0;
                Guest::put16(status, 1);
                send(Guest::get16(status + 2), m_self.id);
                return 0;
            }
            case stat::CDDA: {
                // It is over at once.
                const uint32_t status = m_cpu.a[0];
                if ((status & 1) || !range(status, 4)) return error::IllegalParameter;
                Guest::put16(status, 1);
                send(Guest::get16(status + 2), m_self.id);
                return without("SS_CDDA");
            }
            case stat::Cont:
                m_play.paused = false;
                return 0;
        }
        // Buttons on the front, the door, and such things. After a change of the channels the control block
        // is looked at anyway.
        return without("the disc's SetStt", m_cpu.d[1] & 0xffff);
    }
    return error::UnknownService;
}

}  // namespace cdi
