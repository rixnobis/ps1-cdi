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

// The CD-i disc: its label, the path table and the directories, chapter III of
// the Green Book, and reading files as in VII.2.2. Every number on it has its
// high byte first.
//
// The drive needs its time, so what is here never waits for it. It returns
// c_again instead, and is called again with the same registers in the next
// field.

#include "os/system.hh"
#include "os/text.hh"

namespace cdi {

namespace {

uint32_t be16(const uint8_t* p) { return p[0] << 8 | p[1]; }
uint32_t be32(const uint8_t* p) { return be16(p) << 16 | be16(p + 2); }
uint32_t le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }

bool starts(const uint8_t* p, const char* what) {
    while (*what) {
        if (*p++ != (uint8_t)*what++) return false;
    }
    return true;
}

char lower(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

// Whether a name on the disc is the one from `name` to `end`.
bool same(const uint8_t* on, unsigned length, const char* name, const char* end) {
    if (length != unsigned(end - name)) return false;
    for (unsigned i = 0; i < length; i++) {
        if (lower(on[i]) != lower(name[i])) return false;
    }
    return true;
}

// A field of the label, without the spaces after it.
template <unsigned N>
void trimmed(char (&to)[N], const uint8_t* from) {
    unsigned length = N - 1;
    while (length && (from[length - 1] == ' ' || from[length - 1] == 0)) length--;
    for (unsigned i = 0; i < length; i++) to[i] = from[i];
    to[length] = 0;
}

constexpr uint32_t c_label = 16;  // where the label is
constexpr uint32_t c_block = 2048;

}  // namespace

// Returns the header, the subheader and the data of a sector of the track, or
// nothing if it isn't there yet, or can't be read. For the difference see
// notYet(). It stays until pass() or another one is asked for.
const uint8_t* System::sector(uint32_t block, bool slow) {
    // One process after the other, or they would only send the drive back and forth. A play is slow.
    if (!slow && m_reader && m_reader != m_self.id) return nullptr;
    if (!m_streaming || block < m_block || block > m_block + 16 || (slow && !m_slow)) {
        m_platform.seek(m_track + block, slow);
        m_slow = slow;
        m_streaming = true;
        m_block = block;
    }
    while (const uint8_t* s = m_platform.sector()) {
        if (m_block == block) return s;
        pass();
    }
    return nullptr;
}

void System::pass() {
    m_platform.next();
    m_block++;
}

uint16_t System::notYet() {
    if ((m_reader && m_reader != m_self.id) || !m_platform.driveFailed()) return c_again;
    m_streaming = false;
    return error::ReadError;
}

// For somebody who wonders what is on that disc.
void System::noteStart(const uint8_t* s) {
    Line<64> line;
    line.text("A label should be here:");
    for (int i = 0; i < 8; i++) line.put(' ').hex(s[i], 2);
    note(line.c_str());
}

// Finds the track, and reads what is needed to open a file.
uint16_t System::mount() {
    const uint8_t* s;
    switch (m_mount) {
        case Mount::Look:
            // A CD-i disc has the track at its start. On one that starts on this
            // console too, the track is a file.
            if (!(s = sector(c_label))) return notYet();
            s += c_data;
            if (starts(s + 1, "CD001")) {
                m_table = le32(s + 158);
                m_tableSize = le32(s + 166);
                m_progress = 0;
                m_mount = Mount::Search;
            } else if (starts(s + 1, "CD-I ")) {
                m_mount = Mount::Label;
            } else {
                noteStart(s);
                m_mount = Mount::LookBehind;
            }
            return mount();
        case Mount::LookBehind:
            // An image of the disc may have the two seconds in front of the track too.
            if (!(s = sector(c_label + 150))) return m_platform.driveFailed() ? (Error)error::WrongType : c_again;
            if (!starts(s + c_data + 1, "CD-I ")) {
                noteStart(s + c_data);
                if (!s[c_data] && !s[c_data + 1]) note("Only zeros: for an image, look at its .cue.");
                return error::WrongType;
            }
            m_track = 150;
            m_streaming = false;
            m_mount = Mount::Label;
            return mount();
        case Mount::Search:
            for (; m_progress < m_tableSize / c_block; m_progress++) {
                if (!(s = sector(m_table + m_progress))) return notYet();
                s += c_data;
                for (uint32_t at = 0; at + 33 < c_block && s[at] && at + s[at] <= c_block; at += s[at]) {
                    if (s[at + 32] == 9 && starts(s + at + 33, "CDI.IMG;1")) {
                        m_track = le32(s + at + 2);
                        m_streaming = false;
                        m_mount = Mount::Label;
                        return mount();
                    }
                }
            }
            return error::PathNotFound;
        case Mount::Label:
            if (!(s = sector(c_label))) return notYet();
            s += c_data;
            if (s[0] != 1 || !starts(s + 1, "CD-I ")) return error::WrongType;
            // Every sector of a disc says there what it is.
            if (!s[(int)c_subheader + 2 - (int)c_data]) note("This image has no subheaders: no sound, no films.");
            trimmed(m_volume, s + 40);
            trimmed(m_application, s + 574);
            for (char& c : m_application) {
                if (c == ' ' || c == ';') c = 0;  // a version number, or anything else behind the name
            }
            m_size = be32(s + 84);
            m_tableSize = be32(s + 136);
            m_table = be32(s + 148);
            if (m_tableSize > sizeof(m_directories)) return error::MemoryFull;
            m_progress = 0;
            m_mount = Mount::Table;
            [[fallthrough]];
        case Mount::Table:
            while (m_progress < m_tableSize) {
                if (!(s = sector(m_table + m_progress / c_block))) return notYet();
                for (uint32_t i = 0; i < c_block && m_progress < m_tableSize; i++) m_directories[m_progress++] = s[c_data + i];
                pass();
            }
            m_mount = Mount::Done;
            m_cached = 0;
            m_self.working = m_self.execution = 1;
            [[fallthrough]];
        case Mount::Done:
        case Mount::None:
            break;
    }
    return 0;
}

// The entry of a directory in the path table. Their numbers start at one.
const uint8_t* System::directory(unsigned number) const {
    for (uint32_t at = 0; at + 8 < m_tableSize;) {
        const uint8_t* e = m_directories + at;
        if (!e[0]) break;
        if (--number == 0) return e;
        at += 8 + ((e[0] + 1) & ~1);
    }
    return nullptr;
}

// Follows `name` from a directory. The result is a path to a file, or to the
// directory itself; `number` is the one of the directory then, or else 0.
uint16_t System::find(const char* name, unsigned from, Path& path, unsigned& number) {
    number = from;
    const char* end;
    while (true) {
        while (*name == '/') name++;
        for (end = name; *end && *end != '/'; end++);
        if (end == name) break;
        const uint8_t* here = directory(number);
        if (!here) return error::PathNotFound;
        if (name[0] == '.' && (end - name == 1 || (end - name == 2 && name[1] == '.'))) {
            if (end - name == 2) number = be16(here + 6);
            name = end;
            continue;
        }
        unsigned next = 0;
        for (unsigned n = 2; const uint8_t* e = directory(n); n++) {
            if (be16(e + 6) == number && same(e + 8, e[0], name, end)) {
                next = n;
                break;
            }
        }
        if (!next) break;
        number = next;
        name = end;
    }
    const uint8_t* here = directory(number);
    if (!here) return error::PathNotFound;
    if (*end) return error::PathNotFound;
    const bool itself = end == name;

    // The first record of a directory is the one for itself.
    const uint32_t first = be32(here + 2) + here[1];
    uint32_t blocks = m_progress ? m_searched : 1;
    for (; m_progress < blocks; m_progress++) {
        const uint32_t block = first + m_progress;
        if (m_cached != block) {
            if (m_play.path) return error::DeviceBusy;
            const uint8_t* s = sector(block);
            if (!s) return notYet();
            for (uint32_t i = 0; i < c_block; i++) m_records[i] = s[c_data + i];
            m_cached = block;
            pass();
        }
        if (m_progress == 0) {
            m_searched = (be32(m_records + 14) + c_block - 1) / c_block;
        }
        blocks = m_searched;
        for (uint32_t at = 0; at + 34 < c_block && m_records[at] && at + m_records[at] <= c_block; at += m_records[at]) {
            const uint8_t* r = m_records + at;
            const unsigned length = r[32];
            // The name is followed by a zero if its length is even.
            const unsigned more = 33 + (length | 1);
            if (more + 9 > r[0]) continue;
            if (itself ? at != 0 || m_progress : (length == 1 && r[33] < 2) || !same(r + 33, length, name, end)) continue;
            const uint32_t attributes = be16(r + more + 4);
            path = {};
            path.kind = Kind::Disc;
            path.directory = attributes >> 15;
            path.start = be32(r + 6) + r[1];
            path.size = be32(r + 14);
            path.keep = r[26];
            path.leave = r[27];
            path.number = r[more + 8];
            path.channels = 0xffffffff;
            if (attributes & 0x4000) return error::NoAccess;  // CD audio is not there yet
            if (!itself) number = 0;
            return 0;
        }
    }
    return error::PathNotFound;
}

// Opens a name without a device in front of it, or with /cd.
uint16_t System::openDisc(const char* name, uint8_t mode, Path& path) {
    if (m_mount != Mount::Done) return error::PathNotFound;
    if (mode & 2) return error::BadMode;
    unsigned from = mode & 4 ? m_self.execution : m_self.working;
    if (name[0] == '/') {
        name += 3;
        if (name[0] == '@') {
            // The whole track. As on a player, only its sectors with file
            // number zero can be read, and a read ends behind an EOF bit
            // (note 3.5 of the book's list of known bugs).
            if (name[1]) return error::PathNotFound;
            path = {};
            path.kind = Kind::Disc;
            path.mode = mode;
            path.raw = true;
            path.size = m_size * c_block;
            path.channels = 0xffffffff;
            return 0;
        }
        from = 1;
    }
    unsigned number;
    const uint16_t e = find(name, from, path, number);
    if (e) return e;
    path.mode = mode;
    return path.directory == (mode >> 7) ? 0 : error::NoAccess;
}

uint16_t System::changeDirectory() {
    char name[128];
    uint32_t end;
    if (!pathName(m_cpu.a[0], name, sizeof(name), &end)) return error::BadPathName;
    if (m_mount != Mount::Done || !onDisc(name)) return error::PathNotFound;
    const uint8_t mode = m_cpu.d[0];
    Path path;
    unsigned number;
    const uint16_t e = find(name[0] == '/' ? name + 3 : name, name[0] == '/' ? 1 : m_self.working, path, number);
    if (e) return e;
    if (!number) return error::NoAccess;
    if (mode & 1) m_self.working = number;
    if (mode & 0xc) m_self.execution = number;  // bit 3 in the text, 2 for the mode of a file
    m_cpu.a[0] = end;
    return 0;
}

bool System::onDisc(const char* name) const {
    if (name[0] != '/') return true;
    return lower(name[1]) == 'c' && lower(name[2]) == 'd' && (!name[3] || name[3] == '/' || name[3] == '@');
}

// Copies up to `count` bytes from the position of a path to guest memory;
// m_progress of them are already there.
uint16_t System::readDisc(Path& p, uint32_t to, uint32_t count, bool line) {
    if (m_play.path) return error::DeviceBusy;
    if (m_progress == 0 && p.position >= p.size && count) return error::EndOfFile;
    bool last = false;
    while (!last && m_progress < count && p.position < p.size) {
        uint32_t n = p.position / c_block;
        if (p.keep && p.leave) n = n / p.keep * (p.keep + p.leave) + n % p.keep;
        const uint8_t* s = sector(p.start + n + p.foreign);
        if (!s) return notYet();
        const uint8_t number = s[c_subheader], channel = s[c_subheader + 1], submode = s[c_subheader + 2];
        if (number != p.number || !(p.channels >> (channel & 31) & 1)) {
            // Of another file in between.
            if (++p.foreign > 4096) return error::ReadError;
            pass();
            continue;
        }
        if (submode & 0x20) return error::ReadError;  // form 2 is for real-time reading only
        const uint32_t at = p.position % c_block;
        uint32_t size = c_block - at;
        if (size > count - m_progress) size = count - m_progress;
        if (size > p.size - p.position) size = p.size - p.position;
        const uint8_t* from = s + c_data + at;
        if (line) {
            for (uint32_t i = 0; i < size && !last; i++) {
                if (from[i] == '\r') {
                    size = i + 1;
                    last = true;
                }
            }
        }
        copy(to + m_progress, from, size);
        m_progress += size;
        p.position += size;
        if (at + size == c_block) {
            pass();
            if (p.raw && (submode & 0x80)) last = true;
        }
    }
    return 0;
}

// To guest memory. That has the two bytes of a word in our order.
void System::copy(uint32_t to, const uint8_t* from, uint32_t size) {
    typedef uint32_t __attribute__((may_alias)) Word;
    if (((to | (uintptr_t)from) & 3) == 0) {
        for (; size >= 4; size -= 4, to += 4, from += 4) {
            const uint32_t v = *reinterpret_cast<const Word*>(from);
            *reinterpret_cast<Word*>(Guest::host(to)) = (v & 0x00ff00ff) << 8 | (v >> 8 & 0x00ff00ff);
            Guest::mark(to);
        }
    }
    while (size--) Guest::put8(to++, *from++);
}

// Starts the program that the label of the disc names.
void System::insert(const char* program) {
    reset();
    m_program = program;
    m_mount = Mount::Look;
    m_streaming = false;
    m_track = m_progress = 0;
    m_self.wait = Wait::Boot;
}

uint16_t System::boot() {
    if (m_mount != Mount::Done) {
        if (const uint16_t e = mount()) return e;
        m_progress = 0;
        m_boot = {};
        Line<160> line;
        line.text("Disc: ").text(m_volume).text("\nProgram: ").text(m_program ? m_program : m_application).put('\n');
        unsigned length = 0;
        while (line.c_str()[length]) length++;
        m_platform.print(line.c_str(), length);
    }
    // The label has a path name, from the root. The first program goes to bank B, by appendix VII.1.4 of the
    // Green Book, and so does its data.
    const char* const name = m_program ? m_program : m_application;
    if (const uint16_t e = loadFile(name, 1, c_bankB)) return e;
    return begin(m_loaded, "");
}

}  // namespace cdi
