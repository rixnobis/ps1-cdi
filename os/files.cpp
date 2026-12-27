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
// current directory is the disc, which nothing can be opened on yet.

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
constexpr uint32_t c_nvrSize = 8192;

}  // namespace

void System::resetPaths() {
    for (auto& p : m_paths) p = {};
    for (int i = 0; i < 3; i++) m_paths[i] = {Kind::Terminal, c_read | c_write, 0, 0};
    for (auto& f : m_files) f = {};

    // The configuration status descriptor, which programs read to find the
    // devices. The format is in appendix VII.2.6 of the Green Book, where only
    // /nvr has a fixed name.
    const char* const csd[] = {
        "0:cdrtos:RV=\"1.1\":\r3:/vid:LI=\"", m_lines == 280 ? "625" : "525", "\":TV:\r4:/nvr:SZ#8:\r",
        "5:/ptr1:CL=\"c\":\r5:/ptr2:CL=\"c\":\r",
    };
    File& f = m_files[0];
    f.used = true;
    for (int i = 0; i < 3; i++) f.name[i] = "csd"[i];
    f.room = 256;
    f.at = allocate(f.room);
    if (!f.at) return;
    for (const char* part : csd) {
        while (*part) Guest::put8(f.at + f.size++, *part++);
    }
}

System::Path* System::path() {
    const uint32_t n = m_cpu.d[0] & 0xffff;
    if (n >= c_paths || m_paths[n].kind == Kind::Closed) return nullptr;
    return &m_paths[n];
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

bool System::grow(File& file, uint32_t size) {
    if (size <= file.room) return true;
    uint32_t total = size;
    for (const auto& f : m_files) {
        if (f.used && &f != &file) total += f.size;
    }
    if (total > c_nvrSize) return false;
    const uint32_t room = (size + 255) & ~255, at = allocate(room);
    if (!at) return false;
    for (uint32_t i = 0; i < room; i += 2) Guest::put16(at + i, i < file.size ? Guest::get16(file.at + i) : 0);
    if (file.at) release(file.at);
    file.at = at;
    file.room = room;
    return true;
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
            return error::PathNotFound;
    }
    Path* p = path();
    if (!p) return error::BadPath;
    switch (code) {
        case call::Close:
            p->kind = Kind::Closed;
            return 0;
        case call::Dup:
            for (unsigned i = 0; i < c_paths; i++) {
                if (m_paths[i].kind != Kind::Closed) continue;
                m_paths[i] = *p;
                m_cpu.d[0] = i;
                return 0;
            }
            return error::PathTableFull;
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
    char name[64];
    uint32_t end;
    if (!pathName(m_cpu.a[0], name, sizeof(name), &end)) return error::BadPathName;
    Path fresh = {Kind::Closed, mode, 0, 0};
    if (same("/term", name) || same("/t2", name)) {
        fresh.kind = Kind::Terminal;
    } else if (same("/vid", name)) {
        fresh.kind = Kind::Video;
    } else if (same("/ptr1", name) || same("/ptr2", name)) {
        fresh.kind = Kind::Pointer;
        fresh.file = name[4] - '1';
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
            if (found < 0) return error::MediaFull;
            m_files[found] = {};
            m_files[found].used = true;
            for (unsigned i = 0; i < length; i++) m_files[found].name[i] = name[5 + i];
        }
        if (found < 0) return error::PathNotFound;
        fresh.kind = Kind::File;
        fresh.file = found;
    } else {
        return create ? error::WriteProtect : error::PathNotFound;
    }
    for (unsigned i = 0; i < c_paths; i++) {
        if (m_paths[i].kind != Kind::Closed) continue;
        m_paths[i] = fresh;
        m_cpu.d[0] = i;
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
    if (m_files[found].at) release(m_files[found].at);
    m_files[found].used = false;
    m_cpu.a[0] = end;
    return 0;
}

uint16_t System::read(bool line) {
    Path& p = *path();
    const uint32_t to = m_cpu.a[0];
    uint32_t count = m_cpu.d[1];
    if (!range(to, count)) return error::IllegalParameter;
    if (p.kind != Kind::File) return error::EndOfFile;  // no keyboard
    const File& f = m_files[p.file];
    if (p.position >= f.size) return error::EndOfFile;
    if (count > f.size - p.position) count = f.size - p.position;
    uint32_t done = 0;
    while (done < count) {
        const uint8_t c = Guest::get8(f.at + p.position++);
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
    if (p.kind == Kind::Video || p.kind == Kind::Pointer) {
        stop("text on the video device is not there yet");
        return 0;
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
        if (count > c_nvrSize || p.position > c_nvrSize || !grow(f, p.position + count)) return error::MediaFull;
        for (uint32_t i = 0; i < count; i++) Guest::put8(f.at + p.position++, Guest::get8(from + i));
        if (p.position > f.size) f.size = p.position;
    }
    m_cpu.d[1] = count;
    return 0;
}

uint16_t System::getStat() {
    Path& p = *path();
    auto& d = m_cpu.d;
    const uint32_t to = m_cpu.a[0];
    const bool file = p.kind == Kind::File;
    switch (d[1] & 0xffff) {
        case stat::Opt:
            if (!range(to, 128)) return error::IllegalParameter;
            for (int i = 0; i < 128; i++) Guest::put8(to + i, 0);
            Guest::put8(to, file ? 1 : 0);  // the device type: SCF, or disk-like
            return 0;
        case stat::DevNm: {
            if (!range(to, 32)) return error::IllegalParameter;
            const char* name = file                       ? "nvr"
                               : p.kind == Kind::Terminal ? "term"
                               : p.kind == Kind::Video    ? "vid"
                               : p.file                   ? "ptr2"
                                                          : "ptr1";
            for (int i = 0; i < 32; i++) Guest::put8(to + i, *name ? *name++ : 0);
            return 0;
        }
        case stat::Size:
            if (!file) return error::UnknownService;
            d[2] = m_files[p.file].size;
            return 0;
        case stat::Pos:
            if (!file) return error::UnknownService;
            d[2] = p.position;
            return 0;
        case stat::EndOfFile:
            return file && p.position >= m_files[p.file].size ? error::EndOfFile : 0;
        case stat::FD: {
            // Attributes, owner, date, link count, size, date of creation.
            if (!file) return error::UnknownService;
            const uint32_t size = m_files[p.file].size, count = d[2] & 0xffff;
            if (!range(to, count)) return error::IllegalParameter;
            const uint8_t fd[16] = {0x1b, 0, 0, 95, 1, 1, 0, 0, 1, (uint8_t)(size >> 24), (uint8_t)(size >> 16),
                                    (uint8_t)(size >> 8), (uint8_t)size, 95, 1, 1};
            for (uint32_t i = 0; i < count; i++) Guest::put8(to + i, i < 16 ? fd[i] : 0);
            return 0;
        }
        case stat::PT:
            if (p.kind == Kind::Pointer) return pointer(p, false);
            break;
    }
    return error::UnknownService;
}

uint16_t System::setStat() {
    Path& p = *path();
    switch (m_cpu.d[1] & 0xffff) {
        case stat::Opt:
        case stat::Attr:
            return 0;
        case stat::Size: {
            if (p.kind != Kind::File) return error::UnknownService;
            File& f = m_files[p.file];
            const uint32_t size = m_cpu.d[2];
            if (size > c_nvrSize || !grow(f, size)) return error::MediaFull;
            f.size = size;
            return 0;
        }
        case stat::DC:
            if (p.kind == Kind::Video) return displayControl();
            break;
        case stat::GC:
            if (p.kind == Kind::Video) return cursorControl();
            break;
        case stat::PT:
            if (p.kind == Kind::Pointer) return pointer(p, true);
            break;
    }
    return error::UnknownService;
}

}  // namespace cdi
