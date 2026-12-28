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
// Events. "line_event" belongs to the video driver: it goes to one for a moment when the display
// reaches a line with an interrupt instruction. The others are made by programs.

#include "os/system.hh"

namespace cdi {

namespace {

int32_t add(int32_t a, int32_t b) {
    const int64_t sum = (int64_t)a + b;
    return sum < -0x7fffffff - 1 ? -0x7fffffff - 1 : sum > 0x7fffffff ? 0x7fffffff : sum;
}

}  // namespace

System::Event* System::eventOf(uint32_t id) {
    const uint32_t n = (id & 0xffff) - 2;
    if (n >= c_events || !m_events[n].used || m_events[n].serial != id >> 16) return nullptr;
    return &m_events[n];
}

// Whether something can still wake up a program that sleeps without an end.
bool System::wakeable() const {
    if (several()) return true;
    for (const auto& l : m_alarms) {
        if (l.owner == m_self.id) return true;
    }
    return m_play.path || m_output.map || m_lineSignal || m_pointers[0].signal || m_pointers[1].signal;
}

// An event has a new value: who waits for it goes on, and changes it for the next one.
void System::wakeFor(Event& e, bool all) {
    for (auto& p : m_others) {
        if (!p.id || p.wait != Wait::Event || eventOf(p.cpu.d[0]) != &e) continue;
        if (e.value < (int32_t)p.cpu.d[2] || e.value > (int32_t)p.cpu.d[3]) continue;
        p.cpu.d[1] = e.value;
        p.wait = Wait::Nothing;
        e.value = add(e.value, e.onWait);
        if (!all) return;
    }
}

bool System::eventCame(const Process& p) {
    const auto& d = &p == &m_self ? m_cpu.d : p.cpu.d;
    if (d[0] == c_lineEvent) return p.line;
    const Event* const e = eventOf(d[0]);
    return !e || (e->value >= (int32_t)d[2] && e->value <= (int32_t)d[3]);
}

// Goes on with a wait. Returns whether it is over.
bool System::waited() {
    auto& d = m_cpu.d;
    if (d[0] == c_lineEvent) {
        // A signal ends this too, and the value of the event is still a zero then.
        if (!m_self.line && !signaled()) return false;
        d[1] = m_self.line;
    } else {
        Event* const e = eventOf(d[0]);
        const int32_t value = e ? e->value : 0;
        const bool there = !e || (value >= (int32_t)d[2] && value <= (int32_t)d[3]);
        if (!there && !signaled()) return false;
        d[1] = value;
        if (e && there) e->value = add(value, e->onWait);
        if (there) return true;
    }
    m_self.awake = false;
    return true;
}

uint16_t System::event() {
    auto& d = m_cpu.d;
    enum { Link, UnLnk, Creat, Delet, Wait_, WaitR, Read, Info, Signl, Pulse, Set, SetR };
    const uint32_t function = d[1] & 0x7fff;
    if (function == Link || function == Creat || function == Delet) {
        char name[12];
        uint32_t end;
        if (!pathName(m_cpu.a[0], name, sizeof(name), &end)) return error::BadName;
        const auto same = [&name](const char* other) {
            int i = 0;
            while (name[i] && name[i] == other[i]) i++;
            return name[i] == other[i];
        };
        const bool line = same("line_event");
        Event *found = nullptr, *free = nullptr;
        for (auto& e : m_events) {
            if (e.used && same(e.name)) found = &e;
            if (!e.used && !free) free = &e;
        }
        if (function == Creat) {
            if (line || found) return error::EventBusy;
            if (!free) return error::MemoryFull;
            found = free;
            const uint16_t serial = found->serial + 1;
            *found = {};
            for (int i = 0; name[i]; i++) found->name[i] = name[i];
            found->used = true;
            found->serial = serial;
            found->value = d[0];
            found->onWait = d[2];
            found->onSignal = d[3];
            found->links = 1;
        } else if (line) {
            if (function == Delet) return error::EventBusy;
        } else if (!found) {
            return error::NoEvent;
        } else if (function == Delet) {
            if (found->links) return error::EventBusy;
            found->used = false;
        } else {
            found->links++;
        }
        if (function != Delet) d[0] = line ? c_lineEvent : (uint32_t)found->serial << 16 | (found - m_events + 2);
        m_cpu.a[0] = end;
        return 0;
    }
    if (function > SetR || function == Info) {
        stopAt("F$Event", function);
        return 0;
    }
    Event* const e = eventOf(d[0]);
    if (d[0] == c_lineEvent) {
        if (function > Read) {
            stopAt("F$Event for line_event", function);
            return 0;
        }
    } else if (!e) {
        return error::BadEvent;
    }
    const int32_t old = e ? e->value : 0;
    switch (function) {
        case UnLnk:
            if (e && e->links) e->links--;
            return 0;
        case Read:
            d[1] = old;
            return 0;
        case WaitR:
            d[2] = add(old, d[2]);
            d[3] = add(old, d[3]);
            [[fallthrough]];
        case Wait_: {
            const int32_t low = d[2], high = d[3];
            if (old >= low && old <= high) {
                d[1] = old;
                if (e) e->value = add(old, e->onWait);
                return 0;
            }
            if (!e && (low > 1 || high < 1)) {
                stop("a wait for a value that line_event never has");
                return 0;
            }
            if (signaled()) {
                m_self.awake = false;
                d[1] = old;
                return 0;
            }
            if (e && !wakeable()) {
                stop("a wait for an event, and nothing can bring it");
                return 0;
            }
            m_self.line = false;
            m_self.wait = Wait::Event;
            return 0;
        }
        // Bit 15 is for all that wait for the value, or else only one of them goes on.
        case Signl:
            e->value = add(old, e->onSignal);
            wakeFor(*e, d[1] & 0x8000);
            return 0;
        case Pulse:
            e->value = d[2];
            wakeFor(*e, d[1] & 0x8000);
            e->value = old;
            return 0;
        case Set:
        case SetR: {
            const bool all = d[1] & 0x8000;
            e->value = function == Set ? d[2] : add(old, d[2]);
            d[1] = old;
            wakeFor(*e, all);
            return 0;
        }
    }
    return 0;
}

}  // namespace cdi
