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
// Reading a file in real time, SS_Play in VII.2.2.3.2 of the Green Book. The
// program gives a control block and goes on. Sectors come at the speed that the
// disc was made for, 75 in a second, and go to one of its buffers by their kind and
// channel. It learns of that by signals, or looks into the block.

#include "os/system.hh"
#include "os/text.hh"

namespace cdi {

namespace {

// The bits of a submode byte, which are the lower ones of a play's status too.
enum : uint32_t {
    c_endOfRecord = 1,
    c_video = 2,
    c_audio = 4,
    c_computer = 8,
    c_trigger = 0x10,
    c_form2 = 0x20,
    c_endOfFile = 0x80,
    c_finished = 0x100,
    c_failed = 0x8000,
};

// The control block of a play.
enum { PCB_Stat = 0, PCB_Sig = 2, PCB_Rec = 4, PCB_Chan = 8, PCB_AChan = 12, PCB_Video = 14, PCB_Audio = 18, PCB_Data = 22, PCB_Size = 26 };
// And that of a buffer.
enum { PCL_Ctrl = 0, PCL_SMode = 2, PCL_Type = 3, PCL_Sig = 4, PCL_Nxt = 6, PCL_Buf = 10, PCL_BufSz = 14, PCL_Cnt = 24, PCL_Size = 28 };

}  // namespace

uint16_t System::startPlay(Path& p) {
    const uint32_t block = m_cpu.a[0];
    if (m_play.path) return error::DeviceBusy;
    if ((block & 1) || !range(block, PCB_Size)) return error::IllegalParameter;
    if (p.position >= p.size) return error::EndOfFile;
    uint32_t n = p.position / 2048;
    if (p.keep && p.leave) n = n / p.keep * (p.keep + p.leave) + n % p.keep;
    m_play = {};
    m_play.path = &p;
    m_play.control = block;
    m_play.owner = m_self.id;
    m_play.sector = m_play.first = p.start + n + p.foreign;
    m_play.began = m_platform.ticks();
    p.foreign = 0;
    record(c_event + 1, m_play.sector, Guest::get32(block + PCB_Chan), Guest::get16(block + PCB_AChan));
    if (m_trace) {
        Line<160> line;
        line.text("  sector ").hex(m_play.sector).text(", signal ").dec(Guest::get16(block + PCB_Sig)).text(", records ").dec(Guest::get32(block + PCB_Rec));
        line.text(", channels ").hex(Guest::get32(block + PCB_Chan)).text(", to the ear ").hex(Guest::get16(block + PCB_AChan));
        line.text(", video ").hex(Guest::get32(block + PCB_Video)).text(", audio ").hex(Guest::get32(block + PCB_Audio));
        note(line.text(", data ").hex(Guest::get32(block + PCB_Data)).c_str());
    }
    return 0;
}

// Takes a sector, if the drive has one by now. Only one, as the program needs time between two of them
// to empty its buffers.
bool System::play() {
    if (!m_play.path || m_play.paused) return false;
    if (m_size && m_play.sector >= m_size) {
        endPlay(error::ReadError, 0, "the disc is at its end");
        return false;
    }
    const uint8_t* s = sector(m_play.sector, true);
    if (!s) {
        if (m_platform.driveFailed()) {
            m_streaming = false;
            endPlay(error::ReadError, 0, "the drive gives no more sectors");
            m_platform.driveTrouble();
        }
        return false;
    }
    if (hold(s)) return false;
    playSector(s);
    pass();
    m_play.sector++;
    return true;
}

// The control block of the buffer that is next for this kind and channel, or 0. It may be a wrong address.
uint32_t System::bufferFor(uint32_t channel, uint32_t submode) const {
    const uint32_t kinds = submode & c_audio ? PCB_Audio : submode & c_video ? PCB_Video : submode & c_computer ? PCB_Data : 0;
    if (!kinds) return 0;
    if (submode & c_audio) channel &= 15;
    const uint32_t list = Guest::get32(m_play.control + kinds);
    if (!list) return 0;
    if ((list & 1) || !range(list, channel * 4 + 4)) return 1;
    return Guest::get32(list + channel * 4);
}

// A disc in a player doesn't wait, so a buffer that is still full when its turn comes ends the play at once
// there. Here a program can be slower than on a player, and the disc can wait for it: that is a moment
// without new pictures or sound, and not the end of them. After two seconds it is an overrun here too.
bool System::hold(const uint8_t* s) {
    constexpr int32_t c_patience = 200;
    const uint32_t channel = s[c_subheader + 1] & 31, submode = s[c_subheader + 2];
    bool full = false;
    if (s[c_subheader] == m_play.path->number && Guest::get32(m_play.control + PCB_Chan) >> channel & 1 && !heard(channel, submode)) {
        const uint32_t b = bufferFor(channel, submode);
        full = b && !(b & 1) && range(b, PCL_Size) && Guest::get8(b + PCL_Ctrl) & 1;
    }
    const uint32_t now = m_platform.ticks();
    if (full && !m_play.held) {
        m_play.held = now | 1;
        m_holds++;
    }
    if (!m_play.held) return false;
    const int32_t took = now - m_play.held;  // -1 at first, maybe
    if (full && took < c_patience) return true;
    if (took > 0) m_heldTime += took;
    m_play.held = 0;
    return false;
}

// Whether the sound of a sector goes to the ear and not to a buffer.
bool System::heard(uint32_t channel, uint32_t submode) const {
    return submode & c_audio && !mapHeard() && Guest::get16(m_play.control + PCB_AChan) >> (channel & 15) & 1;
}

// One sector, with its header.
void System::playSector(const uint8_t* s) {
    Path& p = *m_play.path;
    const uint32_t at = m_play.control;
    const uint32_t channel = s[c_subheader + 1] & 31, submode = s[c_subheader + 2];
    const bool own = s[c_subheader] == p.number;
    // The position counts every sector that the head passes, but for a file that the
    // directory calls interleaved.
    if (own || !(p.keep && p.leave)) p.position += 2048;
    if (!own) return;

    // Triggers and the end of the file count in every channel, the end of a record only in a selected one.
    uint32_t tell = submode & (c_trigger | c_endOfFile);
    bool done = tell & c_endOfFile;
    if (Guest::get32(at + PCB_Chan) >> channel & 1) {
        if (!store(s, channel, submode)) return;
        uint32_t records = Guest::get32(at + PCB_Rec);
        if (submode & c_endOfRecord) {
            tell |= c_endOfRecord;
            if (records) Guest::put32(at + PCB_Rec, --records);
        }
        if (!records) done = true;
    } else if (!tell) {
        return;
    }
    if (done) {
        endPlay(0, submode);
        return;
    }
    Guest::put16(at + PCB_Stat, submode);
    if (tell) send(Guest::get16(at + PCB_Sig), m_play.owner);
}

// To the buffer that is next for this kind and channel, if there is one.
bool System::store(const uint8_t* s, uint32_t channel, uint32_t submode) {
    const uint32_t at = m_play.control;
    const bool audio = submode & c_audio;
    if (heard(channel, submode)) {
        m_platform.sound(s + c_data, s[c_subheader + 3]);
        return true;
    }
    const uint32_t b = bufferFor(channel, submode);
    if (!b) return true;
    if ((b & 1) || !range(b, PCL_Size)) return endPlay(error::IllegalParameter), false;
    // An overrun ends it, as the book says, but that has no name for the error.
    if (Guest::get8(b + PCL_Ctrl) & 1) {
        Line<100> why;
        why.text("the buffer at ").hex(b).text(" is still full, kind ").hex(submode, 2).text(" channel ").dec(channel);
        return endPlay(error::ReadError, 0, why.c_str()), false;
    }

    const uint32_t size = !(submode & c_form2) ? 2048 : audio ? 2304 : 2324;
    const uint32_t to = Guest::get32(b + PCL_Buf);
    uint32_t count = Guest::get32(b + PCL_Cnt);
    Guest::put8(b + PCL_SMode, submode);
    Guest::put8(b + PCL_Type, s[c_subheader + 3]);
    if (!to) return true;
    if (!range(to, count) || !range(to + count, size)) return endPlay(error::IllegalParameter), false;
    copy(to + count, s + c_data, size);
    count += size;
    Guest::put32(b + PCL_Cnt, count);
    if (count >= Guest::get32(b + PCL_BufSz) * size) {
        Guest::put8(b + PCL_Ctrl, Guest::get8(b + PCL_Ctrl) | 1);
        const uint32_t list = Guest::get32(at + (audio ? PCB_Audio : submode & c_video ? PCB_Video : PCB_Data));
        Guest::put32(list + (audio ? channel & 15 : channel) * 4, Guest::get32(b + PCL_Nxt));
        send(Guest::get16(b + PCL_Sig), m_play.owner);
    }
    return true;
}

void System::endPlay(uint16_t e, uint32_t submode, const char* why) {
    const uint32_t at = m_play.control;
    m_play.path = nullptr;
    record(c_event + 2, m_play.sector, e);
    Guest::put16(at + PCB_Stat, submode | c_finished | (e ? c_failed : 0));
    send(Guest::get16(at + PCB_Sig), m_play.owner);
    if (e) Guest::put16(at + PCB_Sig, e);
    if (m_trace || (e && e != error::Aborted)) {
        const uint32_t took = m_platform.ticks() - m_play.began;
        Line<200> line;
        line.text("  the play ends at sector ").hex(m_play.sector).text(", after ").dec(m_play.sector - m_play.first).text(" in ");
        line.dec(took / 100).put('.').dec(took / 10 % 10).dec(took % 10).text(" s");
        if (e) line.text(", error ").dec(e);
        if (why) line.text(": ").text(why);
        note(line.c_str());
    }
    // How it came to that is what somebody wants to know then. Some programs try again and again.
    if (e && e != error::Aborted && m_failedPlays++ < 3) blackBox("a play ended with an error");
}

}  // namespace cdi
