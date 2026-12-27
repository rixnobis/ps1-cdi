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

// The video device: I$SetStt with SS_DC (display control) and SS_GC (graphics
// cursor), and the pointing devices, SS_PT. What the functions do is in the
// Green Book, chapter VII.2.3. It does not give their numbers; the ones
// that TwBurn/cdi-debugcontrol's program passes agree with these.

#include "os/system.hh"
#include "os/text.hh"

namespace cdi {

namespace {

// Every group counts up from zero.
enum {
    DC_CrFCT, DC_RdFCT, DC_WrFCT, DC_RdFI, DC_WrFI, DC_DlFCT, DC_CrLCT, DC_RdLCT, DC_WrLCT, DC_RdLI,
    DC_WrLI, DC_DlLCT, DC_FLnk, DC_LLnk, DC_Exec, DC_Intl, DC_NOP, DC_SSig, DC_Relea, DC_SetCmp,
};
enum { GC_Pos, GC_Show, GC_Hide, GC_Ptn, GC_Col, GC_Blnk, GC_Org };
enum { PT_Coord, PT_SSig, PT_Relea, PT_Pos, PT_Org };

constexpr uint32_t c_nop = 0x10000000, c_link = 0x20000000;

}  // namespace

void System::resetVideo() {
    for (auto& t : m_tables) t = {};
    m_display = {};
    // A program that never loads the display parameters gets plain pixels.
    for (auto& p : m_display.plane) p.hold = p.repeat = 1;
    m_event = false;
    for (auto& p : m_pointers) p = {384, 280, 0, 0, 0, 0, 0};
}

System::Table* System::table(uint32_t id, bool lines) {
    id &= 0xffff;
    if (id == 0 || id > c_tables) return nullptr;
    Table& t = m_tables[id - 1];
    return t.at && t.lines == lines ? &t : nullptr;
}

// Address of the instruction at a line and column of an LCT, or 0.
uint32_t System::cell(const Table& t, uint32_t line, uint32_t column) const {
    line &= 0xffff;
    column &= 0xffff;
    if (column >= 8) return 0;
    // Lines count in high resolution. Without it, two of them share a row;
    // with it, the odd ones come after all of the even ones.
    const uint32_t row = t.high ? (line & 1) * ((t.count + 1) / 2) + line / 2 : line / 2;
    if (row >= t.count) return 0;
    return t.at + row * 32 + column * 4;
}

uint16_t System::createTable(bool lines) {
    auto& d = m_cpu.d;
    const uint32_t plane = d[3] & 0xffff, length = d[4] & 0xffff;
    if (plane > 1 || length == 0 || length > 1024) return error::IllegalParameter;
    for (unsigned i = 0; i < c_tables; i++) {
        Table& t = m_tables[i];
        if (t.at) continue;
        t.lines = lines;
        t.high = d[5] & 0xff;
        t.plane = plane;
        t.count = lines && !t.high ? (length + 1) / 2 : length;
        // An FCT has one instruction more, for the link to an LCT.
        const uint32_t size = lines ? t.count * 32 : t.count * 4 + 4;
        t.at = allocate(size);
        if (!t.at) return error::MemoryFull;
        for (uint32_t n = 0; n < size; n += 4) Guest::put32(t.at + n, c_nop);
        d[0] = i + 1;
        return 0;
    }
    return error::IllegalParameter;
}

uint16_t System::displayControl() {
    auto& d = m_cpu.d;
    const uint32_t buffer = m_cpu.a[0], function = d[2] & 0xffff;
    switch (function) {
        case DC_CrFCT:
            return createTable(false);
        case DC_CrLCT:
            return createTable(true);
        case DC_DlFCT:
        case DC_DlLCT: {
            Table* t = table(d[3], function == DC_DlLCT);
            if (!t) return error::IllegalParameter;
            for (auto& p : m_display.plane) {
                if (p.field == t->at) p.field = 0;
            }
            release(t->at);
            *t = {};
            return 0;
        }
        case DC_RdFCT:
        case DC_WrFCT: {
            Table* t = table(d[3], false);
            const uint32_t first = d[4] & 0xffff, count = d[5] & 0xffff;
            if (!t || count == 0 || first + count > t->count || (buffer & 1) || !range(buffer, count * 4)) {
                return error::IllegalParameter;
            }
            const uint32_t at = t->at + first * 4;
            for (uint32_t i = 0; i < count * 4; i += 4) {
                if (function == DC_WrFCT) {
                    Guest::put32(at + i, Guest::get32(buffer + i));
                } else {
                    Guest::put32(buffer + i, Guest::get32(at + i));
                }
            }
            return 0;
        }
        case DC_RdFI:
        case DC_WrFI: {
            Table* t = table(d[3], false);
            const uint32_t n = d[4] & 0xffff;
            if (!t || n >= t->count) return error::IllegalParameter;
            if (function == DC_WrFI) {
                Guest::put32(t->at + n * 4, d[5]);
            } else {
                d[0] = Guest::get32(t->at + n * 4);
            }
            return 0;
        }
        case DC_RdLI:
        case DC_WrLI: {
            Table* t = table(d[3], true);
            const uint32_t at = t ? cell(*t, d[4], d[5]) : 0;
            if (!at) return error::IllegalParameter;
            if (function == DC_WrLI) {
                Guest::put32(at, d[6]);
            } else {
                d[0] = Guest::get32(at);
            }
            return 0;
        }
        case DC_RdLCT:
        case DC_WrLCT:
        case DC_NOP: {
            Table* t = table(d[3], true);
            const uint32_t line = d[4] & 0xffff, column = d[5] & 0xffff;
            const uint32_t lines = d[6] & 0xffff, columns = d[7] & 0xffff;
            const uint32_t step = t && t->high ? 1 : 2, rows = (lines + step - 1) / step;
            if (!t || rows == 0 || columns == 0 || !cell(*t, line + (rows - 1) * step, column + columns - 1)) {
                return error::IllegalParameter;
            }
            if (function != DC_NOP && ((buffer & 1) || !range(buffer, rows * columns * 4))) {
                return error::IllegalParameter;
            }
            uint32_t from = buffer;
            for (uint32_t r = 0; r < rows; r++) {
                for (uint32_t c = 0; c < columns; c++, from += 4) {
                    const uint32_t at = cell(*t, line + r * step, column + c);
                    if (function == DC_NOP) {
                        Guest::put32(at, c_nop);
                    } else if (function == DC_WrLCT) {
                        Guest::put32(at, Guest::get32(from));
                    } else {
                        Guest::put32(from, Guest::get32(at));
                    }
                }
            }
            return 0;
        }
        case DC_FLnk: {
            Table *f = table(d[3], false), *l = table(d[4], true);
            const uint32_t to = l ? cell(*l, d[5], 0) : 0;
            if (!f || !to) return error::IllegalParameter;
            Guest::put32(f->at + f->count * 4, c_link | to);
            return 0;
        }
        case DC_LLnk: {
            Table *from = table(d[3], true), *l = table(d[5], true);
            const uint32_t to = l ? cell(*l, d[6], 0) : 0, at = from ? cell(*from, d[4], 7) : 0;
            if (!at || !to) return error::IllegalParameter;
            Guest::put32(at, c_link | to);
            return 0;
        }
        case DC_Exec:
            for (int i = 0; i < 2; i++) {
                Table* t = table(d[3 + i], false);
                if (!t && (d[3 + i] & 0xffff)) return error::IllegalParameter;
                m_display.plane[i].field = t ? t->at : 0;
                m_display.plane[i].fieldCount = t ? t->count + 1 : 0;
                if (t) m_shown = true;
            }
            return 0;
        case DC_Intl:
            // There is no interlace: it would show the same lines anyway.
            return 0;
        case DC_SetCmp:
            d[0] = 0;
            return 0;
        case DC_SSig:
            m_lineSignal = d[3];
            m_lineCount = d[4];
            m_lineOwner = m_self.id;
            return 0;
        case DC_Relea:
            m_lineSignal = 0;
            return 0;
    }
    stopAt("SS_DC", function);
    return 0;
}

uint16_t System::cursorControl() {
    const uint32_t function = m_cpu.d[2] & 0xffff;
    if (function == GC_Hide) return 0;
    stopAt("SS_GC", function);
    return 0;
}

uint16_t System::pointer(Path& path, bool set) {
    auto& d = m_cpu.d;
    const uint32_t function = d[2] & 0xffff;
    Pointer& p = m_pointers[path.file];
    const int16_t x = d[3] >> 16, y = d[3];
    if (!set && function == PT_Coord) {
        d[0] = 0x8000 | p.buttons;  // always active
        d[1] = (uint32_t)(p.x - p.originX) << 16 | ((p.y - p.originY) & 0xffff);
        return 0;
    }
    if (set && function == PT_Pos) {
        p.x = x + p.originX;
        p.y = y + p.originY;
        return 0;
    }
    if (set && function == PT_Org) {
        p.originX = x;
        p.originY = y;
        return 0;
    }
    if (set && (function == PT_SSig || function == PT_Relea)) {
        p.signal = function == PT_SSig ? d[3] : 0;
        p.owner = m_self.id;
        return 0;
    }
    stopAt("SS_PT", function);
    return 0;
}

void System::stopAt(const char* group, uint32_t function) {
    describe(call::SetStt);
    stop(Line<64>().text(group).text(" function ").dec(function).text(" is not there yet").c_str());
}

void System::field(Display::Sink& sink) {
    for (unsigned i = 0; i < c_pointers; i++) {
        Pointer& p = m_pointers[i];
        int dx = 0, dy = 0;
        const uint32_t before = p.buttons;
        p.buttons = m_platform.pointer(i, dx, dy);
        if (p.signal && (dx || dy || p.buttons != before)) {
            send(p.signal, p.owner);
            p.signal = 0;
        }
        // Within the full screen, in high resolution.
        p.x += dx;
        p.y += dy;
        if (p.x < 0) p.x = 0;
        if (p.y < 0) p.y = 0;
        if (p.x > 767) p.x = 767;
        if (p.y > 559) p.y = 559;
    }
    if (shown() && m_display.run(m_lines, 384, sink)) {
        m_event = true;
        if (m_lineSignal && m_lineCount-- == 0) {
            send(m_lineSignal, m_lineOwner);
            m_lineSignal = 0;
        }
    }
}

// The driver pulses "line_event" to one when the display reaches a line with
// an interrupt instruction. No other event exists.
uint16_t System::event() {
    auto& d = m_cpu.d;
    enum { Link = 0, UnLnk = 1, Wait_ = 4 };
    const uint32_t function = d[1] & 0xffff;
    switch (function) {
        case Link: {
            char name[16];
            uint32_t end;
            const char* expected = "line_event";
            if (!pathName(m_cpu.a[0], name, sizeof(name), &end)) return error::NoEvent;
            for (int i = 0;; i++) {
                if (name[i] != expected[i]) return error::NoEvent;
                if (!name[i]) break;
            }
            d[0] = c_lineEvent;
            m_cpu.a[0] = end;
            return 0;
        }
        case UnLnk:
            return d[0] == c_lineEvent ? 0 : error::BadEvent;
        case Wait_: {
            if (d[0] != c_lineEvent) return error::BadEvent;
            const int32_t low = d[2], high = d[3];
            if (low <= 0 && high >= 0) {
                d[1] = 0;
                return 0;
            }
            if (low > 1 || high < 1) {
                stop("a wait for a value that line_event never has");
                return 0;
            }
            if (alone()) return 0;
            m_event = false;
            if (signaled()) {
                m_self.awake = false;
                d[1] = 0;
                return 0;
            }
            m_self.wait = Wait::Event;
            return 0;
        }
    }
    stopAt("F$Event", function);
    return 0;
}

}  // namespace cdi
