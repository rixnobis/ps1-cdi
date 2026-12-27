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
// The C library module that every player has in its ROM: programs that were linked for it call the
// functions of the C library with a TRAP. What each function does is in chapter 5 of the C manual
// for OS-9. The first two arguments are in d0 and d1, the others on the stack, a double as two longs.

#include "os/calendar.hh"
#include "os/real.hh"
#include "os/system.hh"
#include "os/text.hh"

namespace cdi {

namespace {

// The numbers count up from zero in this order. The manual doesn't give them, and all of them are only
// from a list of interface numbers: no log has shown a program calling the module yet, and tests/cio.s
// has the same numbers as this.
enum Function : uint8_t {
    Fopen, Fdopen, Freopen, Setbuf, Fseek, Rewind, Fread, Gets, Fgets, Getc, Ungetc, Getw,
    Printf, Fprintf, Sprintf, Fwrite, Puts, Fputs, Putc, Putw, Fflush, Fclose, Ftell, Errmsg,
    Scanf, Fscanf, Sscanf, Access, Create, Creat, Open, Mknod, Unlink, Unlinkx, Dup, Read, Readln,
    Write, Writeln, Lseek, Getstat, Setstat, Close, Tidy, Closedir, Opendir, Readdir, Rewinddir,
    Seekdir, Telldir, Os9exec, Prgname, Modloadp, Getenv, Asctime, Gmtime, Localtime, Mktime, Time,
    Malloc, Calloc, Realloc, Free, Freemin, Makdir, Lmalloc, Lfree, Lrealloc, Lcalloc, Mallocmin,
    c_count,
};

const char c_names[] =
    "fopen fdopen freopen setbuf fseek rewind fread gets fgets getc ungetc getw "
    "printf fprintf sprintf fwrite puts fputs putc putw fflush fclose ftell _errmsg "
    "scanf fscanf sscanf access create creat open mknod unlink unlinkx dup read readln "
    "write writeln lseek getstat setstat close _tidyup closedir opendir readdir rewinddir "
    "seekdir telldir os9exec _prgname modloadp getenv asctime gmtime localtime mktime time "
    "malloc calloc realloc free _freemin makdir _lmalloc _lfree _lrealloc _lcalloc _mallocmin ";

// A FILE, as stdio.h has it. Programs look at the flags with macros.
enum : uint32_t { F_Next = 0, F_Base = 4, F_End = 8, F_Flags = 12, F_Path = 14, F_Room = 18, c_file = 28 };
enum : uint16_t { c_read = 1, c_write = 2, c_unbuffered = 4, c_big = 8, c_end = 0x10, c_error = 0x20, c_own = 0x200 };

// What the module keeps for each program, in memory of its own.
enum : uint32_t {
    L_Text = 0,
    c_text = 64,
    L_Broken = L_Text + c_text,  // the struct tm
    L_Date = L_Broken + 36,      // and that as text
    L_Errno = L_Date + 28,       // where the program has its errno; 1 when that isn't known
    L_Unused = L_Errno + 4,      // the first free block, each has the next one and its size
    L_Least = L_Unused + 4,      // to ask the system for
    L_Keep = L_Least + 4,        // smaller free blocks stay here
    L_Files = L_Keep + 4,
    c_streams = 29,
    c_total = L_Files + c_streams * c_file,
};
constexpr uint32_t c_buffer = 512, c_check = 0x6d616c21;
constexpr uint32_t c_epoch = 2440587;  // January 1st, 1970, as OS-9 counts days

bool space(int c) { return c == ' ' || (c >= 9 && c <= 13); }
bool digit(int c) { return c >= '0' && c <= '9'; }

}  // namespace

// For a program that links to this module.
uint32_t System::libraryData() {
    const uint32_t at = allocate(c_total);
    for (uint32_t i = 0; at && i < c_total; i += 4) Guest::put32(at + i, 0);
    return at;
}

void System::describeLibrary(uint32_t function) {
    Line<160> line;
    char name[12];
    libraryName(function, name);
    const uint32_t now = m_platform.ticks();
    line.dec(now / 100).put('.').dec(now / 10 % 10).dec(now % 10).text(" cio ").hex(function, 2).put(' ').text(name).put('(');
    for (int i = 0; i < 2; i++) {
        const uint32_t v = m_cpu.d[i];
        const auto printable = [&](uint32_t at) { return character(at) >= ' ' && character(at) < 127; };
        line.text(i ? ", " : "").hex(v);
        if (!printable(v) || !printable(v + 1)) continue;
        line.text(" \"");
        for (uint32_t at = v; at < v + 40 && printable(at); at++) line.put(character(at));
        line.put('"');
    }
    note(line.put(')').c_str());
}

void System::libraryName(uint32_t function, char* out) {
    const char* p = function < c_count ? c_names : "? ";
    for (uint32_t i = 0; i < function && function < c_count;) i += *p++ == ' ';
    while (*p != ' ') *out++ = *p++;
    *out = 0;
}

// The third argument and those behind it are above the address that the program's call left. The
// library's own piece of code between that call and the TRAP may have put something on top of it.
uint32_t System::argument(unsigned n) {
    if (n < 2) return m_cpu.d[n];
    for (uint32_t at = m_cpu.a[7]; !m_arguments && at < m_cpu.a[7] + 20; at += 4) {
        const uint32_t back = longAt(at);
        if ((back & 1) || !constant(back) || !constant(back - 6)) continue;
        const uint16_t two = Guest::get16(back - 2), four = Guest::get16(back - 4), six = Guest::get16(back - 6);
        const bool branch = (two >> 8 == 0x61 && (two & 0xff) != 0 && (two & 0xff) != 0xff) || four == 0x6100;
        const bool jump = (two & 0xfff8) == 0x4e90 || ((four & 0xffc0) == 0x4e80 && (four & 0x3f) >= 0x28 && (four & 0x3f) != 0x39 && (four & 0x3f) < 0x3c) || six == 0x4eb9;
        if (branch || jump) m_arguments = at + 4;
    }
    if (!m_arguments) {
        stop("where the arguments of a C function are can't be seen");
        return 0;
    }
    return longAt(m_arguments + (n - 2) * 4);
}

// A system call for a function: the registers of the program stay as they are.
uint16_t System::request(uint16_t code, uint32_t d0, uint32_t d1, uint32_t a0, uint32_t d2) {
    uint32_t d[8], a[8];
    for (int i = 0; i < 8; i++) d[i] = m_cpu.d[i], a[i] = m_cpu.a[i];
    m_cpu.d[0] = d0;
    m_cpu.d[1] = d1;
    m_cpu.d[2] = d2;
    m_cpu.a[0] = a0;
    const Error e = dispatch(code);
    m_answer = {m_cpu.d[0], m_cpu.d[1], m_cpu.d[2]};
    for (int i = 0; i < 8; i++) m_cpu.d[i] = d[i], m_cpu.a[i] = a[i];
    // The next one begins at the start, but one that has to wait goes on.
    if (e != c_again) m_progress = 0;
    return e;
}

// Memory. The free blocks are in a list by address, all sizes can be divided by eight.
uint32_t System::obtain(uint32_t size) {
    if (size > Guest::size) return 0;
    size = size ? (size + 7) & ~7 : 8;
    while (true) {
        for (uint32_t link = m_library + L_Unused, at; (at = longAt(link)); link = at) {
            const uint32_t have = longAt(at + 4);
            if (have < size) continue;
            if (have == size) {
                Guest::put32(link, longAt(at));
                return at;
            }
            // From its end, so that the list stays as it is.
            Guest::put32(at + 4, have - size);
            return at + have - size;
        }
        uint32_t more = longAt(m_library + L_Least);
        if (more < 4096) more = 4096;
        if (more < size) more = size;
        more = (more + 15) & ~15;
        uint32_t at = allocate(more);
        if (!at) at = allocate(more = (size + 15) & ~15);
        if (!at) return 0;
        putBack(at, more, false);
    }
}

void System::putBack(uint32_t at, uint32_t size, bool toSystem) {
    uint32_t before = 0, link = m_library + L_Unused, next;
    while ((next = longAt(link)) && next < at) before = link = next;
    if (next && at + size == next) {
        size += longAt(next + 4);
        next = longAt(next);
    }
    if (before && before + longAt(before + 4) == at) {
        at = before;
        size += longAt(at + 4);
        link = m_library + L_Unused;
        while (longAt(link) != at) link = longAt(link);
    }
    Guest::put32(link, at);
    Guest::put32(at, next);
    Guest::put32(at + 4, size);
    int32_t keep = longAt(m_library + L_Keep);
    if (!toSystem || keep < 0) return;
    if (keep < 4096) keep = 4096;
    // Whole pieces that came from the system go back to it.
    for (unsigned i = 0; i < m_blockCount; i++) {
        const Block b = m_blocks[i];
        if (!b.used || b.at < at || b.size > size || b.at - at > size - b.size || b.size < uint32_t(keep)) continue;
        const uint32_t left = b.at - at, right = size - left - b.size;
        uint32_t rest = next;
        if (right) {
            rest = b.at + b.size;
            Guest::put32(rest, next);
            Guest::put32(rest + 4, right);
        }
        if (left) {
            Guest::put32(at, rest);
            Guest::put32(at + 4, left);
        } else {
            Guest::put32(link, rest);
        }
        release(b.at);
        return;
    }
}

uint32_t System::resizeMemory(uint32_t at, uint32_t from, uint32_t to) {
    from = (from + 7) & ~7;
    to = (to + 7) & ~7;
    if (to <= from) {
        if (to < from) putBack(at + to, from - to, true);
        return at;
    }
    const uint32_t fresh = obtain(to);
    if (!fresh) return 0;
    for (uint32_t i = 0; i < from; i++) Guest::put8(fresh + i, character(at + i));
    if (from) putBack(at, from, true);
    return fresh;
}

// A block of malloc() has its size and a mark in front.
uint32_t System::memoryOf(uint32_t at) {
    if ((at & 7) == 0 && longAt(at - 4) == c_check && range(at, longAt(at - 8) - 8)) return longAt(at - 8);
    without("free() of something that is no block");
    return 0;
}

uint32_t System::block(uint32_t size) {
    if (size > Guest::size) return 0;
    const uint32_t whole = (size + 8 + 7) & ~7, at = obtain(whole);
    if (!at) return 0;
    Guest::put32(at, whole);
    Guest::put32(at + 4, c_check);
    return at + 8;
}

// Files with a buffer.
bool System::isStream(uint32_t f) const { return (f & 1) == 0 && range(f, c_file); }

// Its path. The three that are there from the start may not have been set up by the program yet.
uint32_t System::streamPath(uint32_t f, uint32_t standard) const {
    if (!isStream(f) || !(Guest::get16(f + F_Flags) & (c_read | c_write))) return standard;
    return Guest::get16(f + F_Path);
}

void System::streamFlag(uint32_t f, uint16_t flag) {
    if (isStream(f)) Guest::put16(f + F_Flags, Guest::get16(f + F_Flags) | flag);
}

// Forgets what was read ahead, and tells how much that was.
uint32_t System::streamDrop(uint32_t f) {
    const uint32_t next = longAt(f + F_Next), end = longAt(f + F_End);
    Guest::put32(f + F_Next, longAt(f + F_Base));
    Guest::put32(f + F_End, longAt(f + F_Base));
    return end > next ? end - next : 0;
}

uint16_t System::streamFill(uint32_t f) {
    if (!isStream(f) || !(Guest::get16(f + F_Flags) & (c_read | c_write))) return error::EndOfFile;
    if (!longAt(f + F_Base)) {
        const uint32_t buffer = obtain(c_buffer);
        if (!buffer) return error::MemoryFull;
        Guest::put32(f + F_Base, buffer);
        Guest::put16(f + F_Room, c_buffer);
        streamFlag(f, c_own | c_big);
    }
    const uint32_t base = longAt(f + F_Base);
    const uint32_t room = Guest::get16(f + F_Flags) & c_unbuffered ? 1 : Guest::get16(f + F_Room);
    Error e = request(call::Read, Guest::get16(f + F_Path), room, base);
    if (e == c_again) return e;
    if (!e && !m_answer.d1) e = error::EndOfFile;
    if (e) streamFlag(f, e == error::EndOfFile ? c_end : c_error);
    Guest::put32(f + F_Next, base);
    Guest::put32(f + F_End, base + (e ? 0 : m_answer.d1));
    return e;
}

// Reads up to `count` bytes, m_work of them are already there. With `line` up to the end of one.
uint16_t System::streamRead(uint32_t f, uint32_t to, uint32_t count, bool line) {
    while (m_work < count) {
        const uint32_t next = isStream(f) ? longAt(f + F_Next) : 0, end = isStream(f) ? longAt(f + F_End) : 0;
        if (next < end) {
            const uint8_t c = character(next);
            if (!range(to + m_work, 1)) return error::IllegalParameter;
            Guest::put8(to + m_work++, c);
            Guest::put32(f + F_Next, next + 1);
            if (line && c == '\r') return 0;
            continue;
        }
        const uint16_t flags = isStream(f) ? Guest::get16(f + F_Flags) : 0;
        if (!line && count - m_work >= c_buffer && (flags & c_read) && !(flags & c_unbuffered)) {
            const Error e = request(call::Read, Guest::get16(f + F_Path), count - m_work, to + m_work);
            if (e && e != c_again) streamFlag(f, e == error::EndOfFile ? c_end : c_error);
            if (e) return e;
            m_work += m_answer.d1;
            continue;
        }
        if (const Error e = streamFill(f)) return e;
    }
    return 0;
}

// Nothing waits in a buffer, what a program writes is in the file at once.
uint16_t System::streamWrite(uint32_t f, uint32_t from, uint32_t count) {
    const uint32_t path = streamPath(f, 1);
    if (isStream(f)) {
        if (const uint32_t ahead = streamDrop(f)) seekPath(path, 0u - ahead, 1);
    }
    Error e = count ? request(call::Write, path, count, from) : 0;
    if (e) streamFlag(f, c_error);
    return e;
}

// Leaves the new position in m_answer.d2.
uint16_t System::seekPath(uint32_t path, uint32_t offset, uint32_t from) {
    if (from > 2) return error::IllegalParameter;
    m_answer.d2 = 0;
    if (from) {
        if (const Error e = request(call::GetStt, path, from == 1 ? stat::Pos : stat::Size)) return e;
    }
    const uint32_t to = m_answer.d2 + offset;
    if (to & 0x80000000) return error::IllegalParameter;
    const Error e = request(call::Seek, path, to);
    m_answer.d2 = to;
    return e;
}

// A path for one of the strings that fopen() takes. The number is in m_answer.d0.
uint16_t System::openStream(uint32_t name, uint32_t action, uint16_t& flags) {
    uint32_t mode = 0;
    const char first = character(action);
    for (uint32_t at = action + 1; character(at); at++) {
        if (character(at) == '+') mode |= c_read | c_write;
        if (character(at) == 'x') mode |= 4;
    }
    if (first == 'r') mode |= c_read;
    if (first == 'w' || first == 'a') mode |= c_write;
    if (first == 'd') mode |= c_read | 0x80;
    flags = mode & (c_read | c_write);
    if (!flags) return error::BadMode;
    if (first == 'r' || first == 'd') return request(call::Open, mode, 0, name);
    return first == 'w' ? makeFile(name, mode, 3 | (mode & 4)) : appendFile(name, mode);
}

uint16_t System::appendFile(uint32_t name, uint32_t mode) {
    if (const Error e = request(call::Open, mode, 0, name)) {
        return e == error::PathNotFound ? request(call::Create, mode, 3 | (mode & 4), name) : e;
    }
    const uint32_t path = m_answer.d0;
    const Error e = seekPath(path, 0, 2);
    m_answer.d0 = path;
    return e;
}

// A file that is there already is made empty.
uint16_t System::makeFile(uint32_t name, uint32_t mode, uint32_t attributes) {
    Error e = request(call::Create, mode, attributes, name);
    if (e != error::FileExists) return e;
    if ((e = request(call::Open, mode, 0, name))) return e;
    const uint32_t path = m_answer.d0;
    e = request(call::SetStt, path, stat::Size);
    m_answer.d0 = path;
    return e;
}

uint16_t System::closeStream(uint32_t f) {
    if (!isStream(f)) return error::IllegalParameter;
    const uint16_t flags = Guest::get16(f + F_Flags);
    if (!(flags & (c_read | c_write))) return 0;
    if (flags & c_own) putBack(longAt(f + F_Base), c_buffer, true);
    const uint32_t path = Guest::get16(f + F_Path);
    for (uint32_t i = 0; i < c_file; i += 2) Guest::put16(f + i, 0);
    return request(call::Close, path, 0);
}

// Text that goes to a file, or to the program's memory.
struct System::Printer {
    System& system;
    uint32_t file, memory;
    uint32_t path = 0;  // when it is not zero, this one and no file
    uint32_t count = 0, held = 0;
    Error failed = 0;

    void put(char c) {
        if (memory) {
            if (system.range(memory + count, 1)) Guest::put8(memory + count, c);
        } else {
            Guest::put8(system.m_library + L_Text + held++, c);
            if (held == c_text) flush();
        }
        count++;
    }
    void put(char c, int times) {
        while (times-- > 0) put(c);
    }
    void text(uint32_t at) {
        while (const char c = system.character(at++)) put(c);
    }
    void flush() {
        const Error e = path ? system.request(call::Write, path, held, system.m_library + L_Text) : system.streamWrite(file, system.m_library + L_Text, held);
        if (e) failed = e;
        held = 0;
    }
    // The end of all of it. The number of characters.
    uint32_t end() {
        if (memory) {
            put(0);
            count--;
        } else if (held) {
            flush();
        }
        return failed ? 0xffffffff : count;
    }
};

void System::print(Printer& out, uint32_t control, unsigned next) {
    // A double is always on the stack.
    const auto integer = [&]() { return argument(next++); };
    const auto real = [&]() {
        if (next < 2) next = 2;
        const uint32_t high = argument(next), low = argument(next + 1);
        next += 2;
        return Real::from(high, low);
    };
    while (char c = character(control)) {
        control++;
        if (c != '%') {
            out.put(c);
            continue;
        }
        bool left = false, zeros = false;
        char plus = 0;
        while (true) {
            c = character(control);
            if (c == '-') left = true;
            else if (c == '+' || (c == ' ' && !plus)) plus = c;
            else break;
            control++;
        }
        if (c == '0') zeros = true;
        const auto size = [&]() {
            int n = 0;
            if (character(control) == '*') {
                control++;
                return int(integer());
            }
            for (; digit(character(control)); control++) n = n < 1000 ? n * 10 + character(control) - '0' : n;
            return n;
        };
        int width = size(), precision = -1;
        if (width < 0) left = true, width = -width;
        if (width > 1000) width = 1000;
        if (character(control) == '.') {
            control++;
            precision = size();
            if (precision > 1000) precision = 1000;
        }
        while (character(control) == 'l' || character(control) == 'h') control++;
        c = character(control);
        if (!c) return;
        control++;
        char sign = 0;
        // Writes what is in front, for something of this length without the sign.
        const auto before = [&](int length) {
            const int gap = width - length - (sign ? 1 : 0);
            if (!left && !zeros) out.put(' ', gap);
            if (sign) out.put(sign);
            if (!left && zeros) out.put('0', gap);
            return left ? gap : 0;
        };
        switch (c) {
            case 'd':
            case 'i':
            case 'u':
            case 'o':
            case 'x':
            case 'X': {
                uint32_t v = integer();
                if (c == 'd' || c == 'i') {
                    sign = v & 0x80000000 ? '-' : plus;
                    if (v & 0x80000000) v = 0u - v;
                }
                const uint32_t base = c == 'o' ? 8 : (c | 32) == 'x' ? 16 : 10;
                char text[12];
                int n = 0;
                do {
                    const char one = v % base;
                    text[n++] = one < 10 ? '0' + one : c - 'x' + 'a' + one - 10;
                    v /= base;
                } while (v);
                const int more = precision > n ? precision - n : 0;
                const int gap = before(n + more);
                out.put('0', more);
                while (n) out.put(text[--n]);
                out.put(' ', gap);
                break;
            }
            case 'c': {
                const char one = integer();
                zeros = false;
                const int gap = before(1);
                out.put(one);
                out.put(' ', gap);
                break;
            }
            case 's': {
                const uint32_t at = integer();
                int n = 0;
                while (character(at + n) && !(precision > 0 && n == precision)) n++;
                const int gap = before(n);
                for (int i = 0; i < n; i++) out.put(character(at + i));
                out.put(' ', gap);
                break;
            }
            case 'f':
            case 'e':
            case 'E':
            case 'g':
            case 'G': {
                const Real r = real();
                if (precision < 0) precision = 6;
                const bool general = (c | 32) == 'g';
                if (general && !precision) precision = 1;
                char text[20];
                int point = r.text(text, c == 'f' ? 17 : general ? precision : precision + 1, c == 'f' ? precision : 1000);
                int digits = 0;
                while (text[digits]) digits++;
                if (r.zero()) point = 1;
                bool power = (c | 32) == 'e';
                if (general) {
                    while (digits && text[digits - 1] == '0') digits--;
                    power = point - 1 < -4 || point > precision;
                    precision = power ? digits - 1 : digits - point;
                    if (precision < 0) precision = 0;
                }
                const int exponent = point - 1;
                if (power) point = 1;
                const int whole = point > 0 ? point : 1;
                sign = r.negative() ? '-' : plus;
                const int gap = before(whole + (precision ? precision + 1 : 0) + (power ? 5 : 0));
                const auto one = [&](int i) { out.put(i >= 0 && i < digits ? text[i] : '0'); };
                for (int i = 0; i < whole; i++) one(point > 0 ? i : -1);
                if (precision) out.put('.');
                for (int i = 0; i < precision; i++) one(point + i);
                if (power) {
                    const int e = exponent < 0 ? -exponent : exponent;
                    out.put(general ? c - 'g' + 'e' : c);
                    out.put(exponent < 0 ? '-' : '+');
                    out.put('0' + e / 100);
                    out.put('0' + e / 10 % 10);
                    out.put('0' + e % 10);
                }
                out.put(' ', gap);
                break;
            }
            default:
                out.put(c);
        }
        if (m_stopped) return;
    }
}

// The scanf family, over the text from `at` to `end`; `at` is behind what it took then.
int System::scan(uint32_t& at, uint32_t end, uint32_t control, unsigned next) {
    int matched = 0;
    const auto here = [&]() { return at < end && range(at, 1) ? int(Guest::get8(at)) : -1; };
    const auto skip = [&]() {
        while (space(here())) at++;
    };
    const auto store = [&](uint32_t to, uint32_t v, unsigned bytes) {
        for (unsigned i = 0; i < bytes; i++) {
            if (range(to + i, 1)) Guest::put8(to + i, v >> (bytes - 1 - i) * 8);
        }
    };
    while (int f = character(control)) {
        control++;
        if (space(f)) {
            skip();
            continue;
        }
        if (f == '%') {
            f = character(control++);
        } else {
            if (here() < 0) return matched ? matched : -1;
            if (here() != f) return matched;
            at++;
            continue;
        }
        const bool assign = f != '*';
        if (!assign) f = character(control++);
        uint32_t width = 0;
        for (; digit(f); f = character(control++)) width = width < 100000 ? width * 10 + f - '0' : width;
        const int size = f == 'l' || f == 'h' ? f : 0;
        if (size) f = character(control++);
        if (!f) return matched;
        if (f != 'c' && f != '[') skip();
        if (here() < 0) return matched ? matched : -1;
        const uint32_t limit = width && width < end - at ? at + width : end;
        if (f == '%') {
            if (here() != '%') return matched;
            at++;
            continue;
        }
        const uint32_t to = assign ? argument(next++) : 0;
        if (m_stopped) return matched;
        const auto within = [&]() { return at < limit ? here() : -1; };
        switch (f | 32) {
            case 'd':
            case 'u':
            case 'o':
            case 'x': {
                const uint32_t base = (f | 32) == 'o' ? 8 : (f | 32) == 'x' ? 16 : 10;
                const bool minus = within() == '-';
                if (minus || within() == '+') at++;
                bool any = false;
                uint32_t v = 0;
                if (base == 16 && within() == '0') {
                    any = true;
                    at++;
                    if ((within() | 32) == 'x') at++;
                }
                while (true) {
                    int one = within();
                    one = digit(one) ? one - '0' : (one | 32) >= 'a' && (one | 32) <= 'f' ? (one | 32) - 'a' + 10 : 99;
                    if (one >= int(base)) break;
                    v = v * base + one;
                    any = true;
                    at++;
                }
                if (!any) return matched;
                store(to, minus ? 0u - v : v, size == 'h' ? 2 : 4);
                break;
            }
            case 'e':
            case 'f':
            case 'g': {
                Number n;
                const uint32_t a0 = m_cpu.a[0];
                m_cpu.a[0] = at;
                const Error e = number(true, true, n, limit);
                if (!e) at = m_cpu.a[0];
                m_cpu.a[0] = a0;
                if (e) return matched;
                if (size == 'l' || f < 'a') {
                    store(to, n.real.high(), 4);
                    store(to + 4, n.real.low(), 4);
                } else {
                    store(to, n.real.toFloat(), 4);
                }
                break;
            }
            case 'c':
                for (uint32_t i = 0; i < (width ? width : 1); i++) {
                    if (here() < 0) return matched ? matched : -1;
                    if (assign) store(to + i, here(), 1);
                    at++;
                }
                break;
            case 's': {
                uint32_t i = 0;
                for (; within() >= 0 && !space(within()); at++) {
                    if (assign) store(to + i++, here(), 1);
                }
                if (assign) store(to + i, 0, 1);
                break;
            }
            case '[' | 32: {
                const bool other = character(control) == '^';
                if (other) control++;
                const uint32_t set = control;
                if (character(control)) control++;  // a bracket in the first place is one of them
                while (character(control) && character(control) != ']') control++;
                const uint32_t last = control;
                if (character(control)) control++;
                uint32_t i = 0;
                for (; within() >= 0; at++) {
                    bool found = false;
                    for (uint32_t p = set; p < last && !found; p++) {
                        if (p > set && p + 1 < last && character(p) == '-') {
                            found = within() >= character(p - 1) && within() <= character(p + 1);
                        } else {
                            found = within() == character(p);
                        }
                    }
                    if (found == other) break;
                    if (assign) store(to + i, here(), 1);
                    i++;
                }
                if (!i) return matched;
                if (assign) store(to + i, 0, 1);
                break;
            }
            default:
                return matched;
        }
        if (assign) matched++;
    }
    return matched;
}

// The struct tm for a number of seconds since 1970. Returns where it is.
uint32_t System::brokenTime(int32_t t, uint32_t to) {
    int32_t day = t / 86400, rest = t % 86400;
    if (rest < 0) day--, rest += 86400;
    const uint32_t date = gregorian(day + c_epoch), year = date >> 16;
    const uint32_t v[9] = {uint32_t(rest % 60),  uint32_t(rest / 60 % 60), uint32_t(rest / 3600),
                           date & 255,           (date >> 8 & 255) - 1,    year - 1900,
                           (day + c_epoch + 2) % 7, day + c_epoch - julian(year, 1, 1), 0};
    if ((to & 1) == 0 && range(to, 36)) {
        for (int i = 0; i < 9; i++) Guest::put32(to + i * 4, v[i]);
    }
    return to;
}

int32_t System::calendarTime(uint32_t from) {
    int32_t v[6];
    for (int i = 0; i < 6; i++) v[i] = longAt(from + i * 4);
    int32_t year = v[5] + 1900 + v[4] / 12, month = v[4] % 12;
    if (month < 0) year--, month += 12;
    if (year < 1800 || year > 2200) return -1;
    return ((int32_t(julian(year, month + 1, 1)) + v[3] - 1 - int32_t(c_epoch)) * 86400) + v[2] * 3600 + v[1] * 60 + v[0];
}

uint32_t System::dateText(uint32_t from) {
    uint32_t v[7];
    for (int i = 0; i < 7; i++) v[i] = longAt(from + i * 4);
    Line<28> line;
    const auto two = [&](uint32_t n) { line.put('0' + n / 10 % 10).put('0' + n % 10); };
    const auto name = [&](const char* names, uint32_t n) {
        for (int i = 0; i < 3; i++) line.put(names[n * 3 + i]);
        line.put(' ');
    };
    name("SunMonTueWedThuFriSat", v[6] % 7);
    name("JanFebMarAprMayJunJulAugSepOctNovDec", v[4] % 12);
    two(v[3]);
    for (int i = 2; i >= 0; i--) {
        line.put(i == 2 ? ' ' : ':');
        two(v[i]);
    }
    line.put(' ').dec(v[5] + 1900).put('\r');
    const uint32_t to = m_library + L_Date;
    const char* p = line.c_str();
    for (uint32_t i = 0; i < 28; i++) {
        Guest::put8(to + i, *p);
        if (*p) p++;
    }
    return to;
}

// Where a function has failed. The code around a TRAP may do that itself, with the number in d1. If
// it doesn't: the program has a variable for it, and each of its own functions around a system call
// that can fail ends with MOVE.L D1,errno(A6) and MOVEQ #-1,D0, as in the manual's example. When all
// of those name one place, that is it.
void System::setErrno(uint16_t e) {
    for (uint32_t at = m_cpu.pc; at < m_cpu.pc + 16 && constant(at); at += 2) {
        if (Guest::get16(at) == 0x2d41) return;
    }
    uint32_t place = longAt(m_library + L_Errno);
    if (!place) {
        const uint32_t end = m_self.module + longAt(m_self.module + 4);
        for (uint32_t at = m_self.module; at + 6 <= end && place != 1; at += 2) {
            if (Guest::get16(at) != 0x2d41 || Guest::get16(at + 4) != 0x70ff) continue;
            const uint32_t one = m_cpu.a[6] + int16_t(Guest::get16(at + 2));
            place = !place || place == one ? one : 1;
        }
        if (!place || (place & 1) || !range(place, 4)) place = 1;
        Guest::put32(m_library + L_Errno, place);
    }
    if (place != 1) {
        Guest::put32(place, e);
    } else {
        without("errno of the C library");
    }
}

uint32_t System::longAt(uint32_t at) const { return (at & 1) == 0 && range(at, 4) ? Guest::get32(at) : 0; }
uint8_t System::character(uint32_t at) const { return range(at, 1) ? Guest::get8(at) : 0; }

uint16_t System::library(uint32_t function) {
    m_arguments = 0;
    m_library = 0;
    for (const auto& t : m_self.trap) {
        if (t.kind == Trap::Library) m_library = t.data;
    }
    uint32_t result = 0;
    const Error e = libraryCall(function, result);
    if (e == c_again || m_stopped) return e;
    m_cpu.d[0] = result;
    if (e) setErrno(e);
    return e;
}

uint16_t System::libraryCall(uint32_t function, uint32_t& result) {
    constexpr uint32_t c_bad = 0xffffffff;
    const uint32_t first = m_cpu.d[0], second = m_cpu.d[1];
    Error e = 0;
    // For a system call that gives back nothing.
    const auto simple = [&](Error error) {
        result = error ? c_bad : 0;
        return error;
    };
    const auto path = [&](Error error) {
        result = error ? c_bad : m_answer.d0;
        return error;
    };
    switch (function) {
        case Fopen:
        case Fdopen:
        case Freopen: {
            uint32_t f = function == Freopen ? argument(2) : 0;
            if (m_stopped) return 0;
            if (function == Freopen) {
                if (!isStream(f)) return error::IllegalParameter;
                closeStream(f);
            } else {
                for (unsigned i = 0; i < c_streams && !f; i++) {
                    const uint32_t one = m_library + L_Files + i * c_file;
                    if (!Guest::get16(one + F_Flags)) f = one;
                }
                if (!f) return error::PathTableFull;
            }
            uint16_t flags = 0;
            uint32_t number = first;
            if (function == Fdopen) {
                for (uint32_t at = second; const char c = character(at); at++) flags |= c == 'r' || c == 'd' ? c_read : c == '+' ? c_read | c_write : c == 'w' || c == 'a' ? c_write : 0;
                if (!flags) return error::BadMode;
                if (character(second) == 'a') seekPath(first, 0, 2);
            } else {
                if ((e = openStream(first, second, flags))) return e;
                number = m_answer.d0;
            }
            for (uint32_t i = 0; i < c_file; i += 2) Guest::put16(f + i, 0);
            Guest::put16(f + F_Flags, flags);
            Guest::put16(f + F_Path, number);
            result = f;
            return 0;
        }
        case Fclose:
            return simple(closeStream(first));
        case Fflush:
        case Tidy:
            return 0;
        case Setbuf:
            if (!isStream(first)) return simple(error::IllegalParameter);
            if (second) {
                for (uint32_t i = 0; i < 12; i += 4) Guest::put32(first + i, second);
                Guest::put16(first + F_Room, c_buffer);
                streamFlag(first, c_big);
            } else {
                streamFlag(first, c_unbuffered);
            }
            return 0;
        case Fseek:
        case Rewind: {
            uint32_t offset = second, from = 0;
            if (function == Rewind) offset = 0;
            else from = argument(2);
            if (!isStream(first)) return simple(error::IllegalParameter);
            const uint32_t ahead = streamDrop(first);
            if (from == 1) offset -= ahead;
            Guest::put16(first + F_Flags, Guest::get16(first + F_Flags) & ~c_end);
            return simple(seekPath(streamPath(first, 1), offset, from));
        }
        case Ftell:
            e = request(call::GetStt, streamPath(first, 1), stat::Pos);
            result = e ? c_bad : m_answer.d2;
            if (!e && isStream(first) && longAt(first + F_End) > longAt(first + F_Next)) result -= longAt(first + F_End) - longAt(first + F_Next);
            return e;
        case Fread:
        case Fwrite: {
            const uint32_t size = second, count = argument(2), f = argument(3);
            if (!size || !count) return 0;
            if (count > Guest::size / size) return error::IllegalParameter;
            if (function == Fread) {
                if ((e = streamRead(f, first, size * count, false)) == c_again) return e;
                result = m_work / size;
                return e == error::EndOfFile ? 0 : e;
            }
            e = streamWrite(f, first, size * count);
            result = e ? 0 : count;
            return e;
        }
        case Gets: {
            if ((e = request(call::ReadLn, 0, c_buffer, first)) == c_again) return e;
            if (e || !m_answer.d1) return e == error::EndOfFile ? 0 : e;
            const uint32_t last = first + m_answer.d1 - 1;
            Guest::put8(character(last) == '\r' ? last : last + 1, 0);
            result = first;
            return 0;
        }
        case Fgets:
            if (int32_t(second) < 1) return 0;
            if ((e = streamRead(argument(2), first, second - 1, true)) == c_again) return e;
            if (m_work && range(first + m_work, 1)) {
                Guest::put8(first + m_work, 0);
                result = first;
            }
            return e == error::EndOfFile ? 0 : e;
        case Getc:
        case Getw: {
            const uint32_t count = function == Getw ? 2 : 1, to = m_library + L_Text;
            if ((e = streamRead(first, to, count, false)) == c_again) return e;
            result = e ? c_bad : count == 2 ? uint32_t(int16_t(Guest::get16(to))) : Guest::get8(to);
            return e == error::EndOfFile ? 0 : e;
        }
        case Ungetc: {
            result = c_bad;
            if (first == c_bad || !isStream(second)) return 0;
            const uint32_t next = longAt(second + F_Next), base = longAt(second + F_Base);
            if (!base || next < base) return 0;
            if (next > base) {
                Guest::put32(second + F_Next, next - 1);
                Guest::put8(next - 1, first);
            } else if (longAt(second + F_End) == base) {
                Guest::put8(base, first);
                Guest::put32(second + F_End, base + 1);
            } else {
                return 0;
            }
            Guest::put16(second + F_Flags, Guest::get16(second + F_Flags) & ~c_end);
            result = first & 255;
            return 0;
        }
        case Putc:
        case Putw:
            Guest::put16(m_library + L_Text, function == Putc ? first << 8 : first);
            e = streamWrite(second, m_library + L_Text, function == Putc ? 1 : 2);
            result = e ? c_bad : first;
            return e;
        case Puts:
        case Fputs: {
            Printer out = {*this, function == Fputs ? second : 0, 0};
            out.text(first);
            if (function == Puts) out.put('\r');
            const bool bad = out.end() == c_bad;
            result = bad ? c_bad : function == Puts ? first : 0;
            return out.failed;
        }
        case Printf:
        case Fprintf:
        case Sprintf: {
            Printer out = {*this, function == Fprintf ? first : 0, function == Sprintf ? first : 0};
            print(out, function == Printf ? first : second, function == Printf ? 1 : 2);
            result = out.end();
            return out.failed;
        }
        case Errmsg: {
            Printer out = {*this, 0, 0, 2};
            out.text(m_self.module + longAt(m_self.module + 12));
            out.put(':');
            out.put(' ');
            print(out, second, 2);
            out.end();
            result = first;
            return 0;
        }
        case Sscanf: {
            uint32_t at = first, end = first;
            while (character(end)) end++;
            result = scan(at, end, second, 2);
            return 0;
        }
        case Scanf: {
            // One line. What is left of it is lost.
            uint32_t at = m_library + L_Text;
            if ((e = request(call::ReadLn, 0, c_text, at)) == c_again) return e;
            result = e ? c_bad : scan(at, at + m_answer.d1, first, 1);
            return 0;
        }
        case Fscanf: {
            // It needs a piece of the file at once.
            result = c_bad;
            if (!isStream(first)) return 0;
            uint32_t next = longAt(first + F_Next), end = longAt(first + F_End);
            const uint32_t base = longAt(first + F_Base);
            if (next == end) {
                if ((e = streamFill(first)) == c_again) return e;
            } else if (end - next < c_buffer / 2 && Guest::get16(first + F_Room) >= c_buffer) {
                if (next != base) {
                    for (uint32_t i = 0; i < end - next; i++) Guest::put8(base + i, character(next + i));
                    end = base + end - next;
                    Guest::put32(first + F_Next, base);
                    Guest::put32(first + F_End, end);
                }
                e = request(call::Read, Guest::get16(first + F_Path), base + c_buffer - end, end);
                if (e == c_again) return e;
                if (!e) Guest::put32(first + F_End, end + m_answer.d1);
            }
            next = longAt(first + F_Next);
            result = scan(next, longAt(first + F_End), second, 2);
            Guest::put32(first + F_Next, next);
            return 0;
        }

        case Access:
            if ((e = request(call::Open, second, 0, first))) return simple(e);
            return simple(request(call::Close, m_answer.d0, 0));
        case Create: {
            const uint32_t attributes = argument(2);
            return path(request(call::Create, second, attributes, first, second & 0x20 ? argument(3) : 0));
        }
        case Creat:
            return path(makeFile(first, c_write, second));
        case Open:
            return path(request(call::Open, second, 0, first));
        case Mknod:
            return simple(request(call::MakDir, c_write, second, first));
        case Makdir:
            return simple(request(call::MakDir, second, argument(2), first));
        case Unlink:
            return simple(request(call::Delete, c_write, 0, first));
        case Unlinkx:
            return simple(request(call::Delete, c_write | 4, 0, first));
        case Dup:
            return path(request(call::Dup, first, 0));
        case Close:
            return simple(request(call::Close, first, 0));
        case Read:
        case Readln:
        case Write:
        case Writeln: {
            const uint16_t code = function == Read ? call::Read : function == Readln ? call::ReadLn : function == Write ? call::Write : call::WritLn;
            if ((e = request(code, first, argument(2), second)) == c_again) return e;
            if (e == error::EndOfFile) return 0;
            result = e ? c_bad : m_answer.d1;
            return e;
        }
        case Lseek:
            e = seekPath(first, second, argument(2));
            result = e ? c_bad : m_answer.d2;
            return e;
        case Getstat: {
            const uint32_t to = first == stat::Ready || first == stat::EndOfFile ? 0 : argument(2);
            if (m_stopped) return 0;
            if (first != stat::Opt && first != stat::Ready && first != stat::Size && first != stat::Pos && first != stat::EndOfFile) return simple(error::UnknownService);
            if ((e = request(call::GetStt, second, first, to))) return simple(e);
            if (first == stat::Ready) result = m_answer.d1;
            if (first == stat::Size || first == stat::Pos) {
                if ((to & 1) || !range(to, 4)) return simple(error::IllegalParameter);
                Guest::put32(to, m_answer.d2);
            }
            return 0;
        }
        case Setstat: {
            const uint32_t value = argument(2);
            if (first != stat::Opt && first != stat::Size) return simple(error::UnknownService);
            return simple(request(call::SetStt, second, first, value, value));
        }

        case Prgname:
            result = m_self.module + longAt(m_self.module + 12);
            return 0;
        case Getenv:  // a program from a disc is given none
            return 0;
        case Time:
            if ((e = request(call::Time, 1, 0))) return simple(e);
            result = (m_answer.d1 - c_epoch) * 86400 + m_answer.d0;
            if (first && !(first & 1) && range(first, 4)) Guest::put32(first, result);
            return 0;
        case Gmtime:
        case Localtime:
            result = brokenTime(longAt(first), m_library + L_Broken);
            return 0;
        case Mktime:
            result = calendarTime(first);
            if (result != c_bad) brokenTime(result, first);
            return 0;
        case Asctime:
            result = dateText(first);
            return 0;

        case Malloc:
        case Calloc:
        case Lmalloc:
        case Lcalloc: {
            uint32_t size = first;
            const bool clear = function == Calloc || function == Lcalloc;
            if (clear) {
                if (second && first > Guest::size / second) return error::MemoryFull;
                size = first * second;
            }
            result = function == Malloc || function == Calloc ? block(size) : obtain(size);
            if (!result) return error::MemoryFull;
            for (uint32_t i = 0; clear && i < size; i++) Guest::put8(result + i, 0);
            return 0;
        }
        case Free:
            if (!first) return 0;
            if (const uint32_t size = memoryOf(first)) {
                Guest::put32(first - 4, 0);
                putBack(first - 8, size, true);
            }
            return 0;
        case Lfree:
            if (first && second && (first & 7) == 0 && range(first, second)) putBack(first, (second + 7) & ~7, true);
            return 0;
        case Realloc: {
            if (!second) return 0;
            if (!first) {
                result = block(second);
                return result ? 0 : error::MemoryFull;
            }
            const uint32_t size = memoryOf(first);
            if (!size || second > Guest::size) return error::MemoryFull;
            const uint32_t at = resizeMemory(first - 8, size, second + 8);
            if (!at) return error::MemoryFull;
            Guest::put32(at, (second + 8 + 7) & ~7);
            result = at + 8;
            return 0;
        }
        case Lrealloc: {
            const uint32_t size = argument(2);
            if (!second) return 0;
            if (second > Guest::size || (first & 7) || (first && !range(first, size))) return error::MemoryFull;
            result = resizeMemory(first, first ? size : 0, second);
            return result ? 0 : error::MemoryFull;
        }
        case Freemin:
            Guest::put32(m_library + L_Keep, first);
            return 0;
        case Mallocmin:
            Guest::put32(m_library + L_Least, first);
            return 0;
    }
    stopTrap(function);
    return 0;
}

}  // namespace cdi
