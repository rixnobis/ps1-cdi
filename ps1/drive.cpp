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

#include "drive.hh"

#include <EASTL/atomic.h>

#include "common/hardware/dma.h"
#include "psyqo/hardware/cdrom.hh"
#include "psyqo/hardware/cpu.hh"
#include "psyqo/hardware/sbus.hh"
#include "psyqo/kernel.hh"
#include "psyqo/msf.hh"

namespace {

typedef psyqo::Hardware::CDRom::CDL Command;

template <typename... Arguments>
void send(Command command, Arguments... arguments) {
    psyqo::Hardware::CDRom::Command.send(command, arguments...);
}

unsigned fromBcd(uint8_t v) { return (v >> 4) * 10 + (v & 15); }

}  // namespace

void Drive::reset() {
    m_busy = true;
    m_device.reset([this](bool success) {
        if (success) {
            identify();
        } else {
            m_busy = false;
            m_failed = true;
        }
    });
}

// A console without a modchip doesn't read a burned disc, unless it gets the commands
// that Sony left in for this. It keeps that until it is switched off.
void Drive::identify() {
    m_device.getDiscID(&m_id, [this](bool) {
        typedef psyqo::CDRomDevice::DiscID::Kind Kind;
        if (m_id.kind == Kind::NOT_READY && ++m_looks < 200) {
            identify();
        } else if (m_id.kind == Kind::UNLICENSED && !m_unlocked) {
            m_unlocked = true;
            unlock(0);
        } else {
            m_busy = false;
            m_ready = true;
            m_looks = 0;
            if (m_restart || m_again) start();
        }
    });
}

void Drive::unlock(unsigned step) {
    static const char* const c_words[] = {"", "Licensed by", "Sony", "Computer", "Entertainment", "of America", ""};
    if (step == 7) {
        identify();
        return;
    }
    psyqo::Hardware::CDRom::CDRomCommandBuffer word;
    word.size = 0;
    for (const char* c = c_words[step]; *c; c++) word.buffer[word.size++] = *c;
    // Every one of them is answered with an error, that is how it should be.
    m_device.command(0x50 + step, word, &m_status, [this, step](bool) { unlock(step + 1); });
}

void Drive::seek(uint32_t block, bool slow) {
    m_slow = slow;
    m_restart = true;
    m_next = block;
    m_tries = 0;
    m_waits = 0;
    m_failed = false;
    stats.seeks++;
    if (m_ready) {
        start();
    } else if (!m_busy) {
        reset();
    }
}

// If the drive is busy with something else, that has to end first, and its end
// comes back here.
void Drive::start() {
    if (!m_ready || m_busy) return;
    if (m_tries == 8) {
        m_failed = true;
        return;
    }
    m_tries = m_tries + 1;  // until there is a sector
    m_first = true;
    m_again = false;
    if (m_restart) {
        m_in = 0;
        m_out = 0;
        m_restart = false;
    }
    m_busy = true;
    // An interrupt in the middle of a command leaves the drive with half of it.
    using psyqo::Hardware::CPU::IMask;
    using psyqo::Hardware::CPU::IRQ;
    IMask.clear(IRQ::CDRom);
    psyqo::Hardware::CPU::flushWriteQueue();
    registerMe(&m_device);
    setCallback([this](bool success) { done(success); });
    setState(DriveState::SETLOC);
    uint8_t bcd[3];
    psyqo::MSF(m_next + 150).toBCD(bcd);
    eastl::atomic_signal_fence(eastl::memory_order_release);
    send(Command::SETLOC, bcd[0], bcd[1], bcd[2]);
    IMask.set(IRQ::CDRom);
}

void Drive::done(bool success) {
    m_busy = false;
    if (success) {
        if (m_restart) start();
        return;
    }
    // A bad sector may be readable the next time, and an open lid may be closed
    // again. The drive wants a reset after that.
    stats.errors++;
    m_again = true;
    reset();
}

const uint8_t* Drive::sector() {
    m_asked = m_in == m_out || m_restart;
    if (m_restart) return nullptr;
    // The ring was full. Start again only now that it is nearly empty, as every start
    // takes the drive some time.
    if (m_in - m_out <= c_few && !m_busy && !m_failed) start();
    if (m_in != m_out) return reinterpret_cast<const uint8_t*>(m_ring[m_out % c_sectors]);
    return nullptr;
}

void Drive::field() {
    if (m_asked && ++m_waits > c_patience) m_failed = true;
    m_asked = false;
}

void Drive::next() {
    m_out = m_out + 1;
    m_waits = 0;
}

bool Drive::acknowledge(const psyqo::CDRomDevice::Response&) {
    switch (getState()) {
        case DriveState::SETLOC:
            setState(DriveState::SETMODE);
            send(Command::SETMODE, uint8_t(m_slow ? 0x20 : 0xa0));  // whole sectors, double speed
            break;
        case DriveState::SETMODE:
            setState(DriveState::READ);
            send(Command::READN);
            break;
        case DriveState::READ:
            setState(DriveState::READING);
            break;
        case DriveState::PAUSE:
            setState(DriveState::PAUSED);
            break;
        default:
            break;
    }
    return false;
}

bool Drive::dataReady(const psyqo::CDRomDevice::Response&) {
    namespace CDRom = psyqo::Hardware::CDRom;
    const bool wanted = getState() == DriveState::READING && !m_restart && m_in - m_out < c_sectors;
    CDRom::Ctrl.throwAway();
    CDRom::DataRequest = 0;
    CDRom::InterruptControl.throwAway();
    if (wanted) {
        uint32_t* const to = m_ring[m_in % c_sectors];
        CDRom::DataRequest = 0x80;
        // As in psyqo's own reading: 32 cycles for each word.
        psyqo::Hardware::SBus::Dev5Ctrl = 0x20943;
        psyqo::Hardware::SBus::ComCtrl = 0x1323;
        DMA_CTRL[DMA_CDROM].MADR = reinterpret_cast<uintptr_t>(to);
        DMA_CTRL[DMA_CDROM].BCR = c_words | 0x10000;
        psyqo::Kernel::dmaReleaseBarrier();
        DMA_CTRL[DMA_CDROM].CHCR = 0x11000000;
        while (DMA_CTRL[DMA_CDROM].CHCR & 0x01000000);
        psyqo::Hardware::SBus::ComCtrl = 0x132c;
        psyqo::Kernel::dmaAcquireBarrier();
        const uint8_t* const header = reinterpret_cast<const uint8_t*>(to);
        const uint32_t at = (fromBcd(header[0]) * 60 + fromBcd(header[1])) * 75 + fromBcd(header[2]) - 150;
        for (unsigned i = 0; i < 4; i++) m_got[i] = header[i];
        stats.arrived++;
        bool far = false;
        if (m_first && !m_counting) {
            // A drive starts a few sectors early, but not more.
            const uint32_t off = at - m_next;
            far = off + 40 > 80;
            m_counting = far && m_odd && off == m_off;
            m_odd = far;
            m_off = off;
        }
        m_first = false;
        if (at == m_next || m_counting) {
            m_next = m_next + 1;
            m_in = m_in + 1;
            m_tries = 0;
            stats.sectors++;
        } else {
            stats.strays++;
            // Before it there may be some. Behind it means that one got lost.
            if (at < m_next && !far) return false;
        }
        if ((at < m_next || m_counting) && !far && m_in - m_out < c_sectors) return false;
    }
    if (getState() == DriveState::READING) {
        setState(DriveState::PAUSE);
        stats.pauses++;
        send(Command::PAUSE);
    }
    return false;
}

bool Drive::complete(const psyqo::CDRomDevice::Response&) {
    setSuccess(true);
    return true;
}

// The end of the disc.
bool Drive::end(const psyqo::CDRomDevice::Response&) {
    setSuccess(false);
    return true;
}

void Drive::error(const psyqo::CDRomDevice::Response&) {}
