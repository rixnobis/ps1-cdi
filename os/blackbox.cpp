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
// What the program did last, always kept, to be read when something looks wrong: the system calls with
// their registers, signals, plays, fields that were missed. No contents of memory, only numbers and names.

#include "os/system.hh"
#include "os/text.hh"

#ifdef M68K_JIT
#include "m68k/jit.hh"
#endif

namespace cdi {

// Before a call or for an event. The same thing again in a loop is only counted.
void System::record(uint16_t code, uint32_t d0, uint32_t d1, uint32_t d2, uint32_t more) {
    const uint32_t now = m_tick;  // new in every System::run(), and the real one takes four divisions
    if (code == call::RTE) d0 = d1 = d2 = more = 0;  // it has no arguments
    Record* one = m_box + m_recorded;
    for (unsigned i = 0; i < 10; i++) {
        one = one == m_box ? m_box + c_records - 1 : one - 1;
        Record& r = *one;
        if (r.code == code && r.d0 == d0 && r.d1 == d1 && r.d2 == d2 && r.more == more && r.count && r.process == m_self.id) {
            if (r.count != 0xffff) r.count++;
            r.last = now;
            m_recording = &r;
            return;
        }
    }
    m_recording = &m_box[m_recorded];
    m_recorded = m_recorded + 1 == c_records ? 0 : m_recorded + 1;
    *m_recording = {now, now, d0, d1, d2, more, code, 1, 0, m_self.id};
}

void System::blackBox(const char* why) {
    m_boxes++;
    const auto say = [&](const char* text) { m_platform.log(text); };
    const auto time = [](Line<160>& line, uint32_t t) { line.dec(t / 100).put('.').dec(t / 10 % 10).dec(t % 10); };
#ifdef VERSION
    say("==== ps1-cdi black box, " VERSION " ====");
#else
    say("==== ps1-cdi black box ====");
#endif
    Line<160> line;
    line.text(why).text(", at ");
    time(line, m_platform.ticks());
    line.text(", process ").dec(m_self.id).text(", pc ").hex(m_cpu.pc);
    if (m_cpu.pc - m_self.module < Guest::size) line.text(" (module + ").hex(m_cpu.pc - m_self.module).put(')');
    line.text(", ").dec(m_calls).text(" calls, largest free piece ").hex(largest());
    say(line.c_str());
    for (const auto& p : m_others) {
        if (!p.id) continue;
        static const char* const c_waits[] = {"can run", "sleeps", "waits for an event", "is in a call", "", "waits for a child", "has ended"};
        line = {};
        line.text("process ").dec(p.id).put(' ').text(c_waits[int(p.wait)]).text(", priority ").dec(p.priority).text(", pc ").hex(p.cpu.pc);
        if (p.cpu.pc - p.module < Guest::size) line.text(" (module + ").hex(p.cpu.pc - p.module).put(')');
        if (p.wait == Wait::Event) line.text(", event ").hex(p.cpu.d[0]).text(" from ").hex(p.cpu.d[2]).text(" to ").hex(p.cpu.d[3]);
        say(line.c_str());
    }
    line = {};
    line.text("without:");
    for (const auto& w : m_without) {
        if (!w.name) break;
        line.put(' ').text(w.name);
        if (w.function != 0xffff) line.put('.').dec(w.function);
    }
    say(line.c_str());
#ifdef M68K_JIT
    const auto& t = m68k::jit::g_stats;
    line = {};
    line.text("translator: ").dec(t.blocks).text(" blocks, full ").dec(t.full).text(", dropped ").dec(t.dropped).text(", interpreted ").dec(t.steps);
    say(line.c_str());
#endif
    for (int i = 0; i < 2; i++) {
        const auto& p = m_display.plane[i];
        line = {};
        line.text(i ? "plane B: coding " : "plane A: coding ").dec(p.coding).text(", runs ").dec(p.runs).text(", depth ").dec(p.depth);
        line.text(", transparency ").dec(p.transparency).text(", share ").dec(p.factor).text(", hold ").dec(p.hold).text(", repeat ").dec(p.repeat);
        say(line.text(", FCT ").hex(p.field).text(" of ").dec(p.fieldCount).text(", start of YUV ").hex(p.yuv).c_str());
        // Where its lines come from, only the ones that don't follow the one above.
        line = {};
        line.text("  lines");
        uint32_t next = 0;
        int shown = 0;
        for (int y = 0; y < m_lines && y < Display::c_maxLines && shown < 8; y++) {
            const uint32_t at = m_display.start[i][y];
            if (at != next) shown++, line.put(' ').dec(y).put(':').hex(at);
            next = at && at != Display::c_behind ? at + (p.runs == 2 ? 0 : 384) : at;
            if (p.runs == 2 && at) next = Display::c_behind;
        }
        say(line.c_str());
    }
    line = {};
    line.text("backdrop ").dec(m_display.backdrop).text(m_display.frontB ? ", B in front" : ", A in front").text(m_display.mix ? ", mixed" : "");
    line.text(", cursor ").text(m_cursor.on ? "on" : "off");
    if (m_play.path) line.text(", a play at sector ").hex(m_play.sector).text(" since ").hex(m_play.first).text(m_play.paused ? ", paused" : "");
    if (m_output.map) line.text(", a sound map");
    if (m_holds) line.text(", ").dec(m_holds).text(" waits for a buffer, ").dec(m_heldTime).text("0 ms");
    say(line.c_str());

    for (unsigned i = 0; i < c_records; i++) {
        const Record& r = m_box[(m_recorded + i) % c_records];
        if (!r.count) continue;
        line = {};
        time(line, r.time);
        line.put(' ');
        if (m_nextId > 3) line.dec(r.process).put(' ');
        char name[12];
        const CallInfo* const info = callInfo(r.code);
        libraryName(r.code & 0xfff, name);
        static const char* const c_events[] = {"signal", "play from sector, channels, to the ear", "play ends at sector, error", "missed fields"};
        if (r.code >= c_event) {
            line.text("* ").text(c_events[r.code - c_event]);
        } else {
            line.text(r.code & c_libraryCall ? name : info ? info->name : "?");
            if (const char* what = r.code == call::GetStt || r.code == call::SetStt ? statName(r.d1) : nullptr) line.put(' ').text(what);
        }
        line.put(' ').hex(r.d0).put(' ').hex(r.d1).put(' ').hex(r.d2).put(' ').hex(r.more);
        if (r.error) line.text(" error ").dec(r.error >> 8).put(':').dec(r.error & 255);
        if (r.count > 1) {
            line.text(", ").dec(r.count).text(" times until ");
            time(line, r.last);
        }
        say(line.c_str());
    }
    for (const auto& n : m_names) {
        if (n[0]) say(Line<48>().text("opened ").text(n).c_str());
    }
    say("==== end of the black box ====");
}

}  // namespace cdi
