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

// The console's drive for cdi::Platform. It reads whole sectors at double speed
// into a ring, by interrupt, stops when that is full, and goes on when there is
// room again.

#pragma once

#include <stdint.h>

#include "psyqo/cdrom-device.hh"

enum class DriveState : uint8_t { IDLE, SETLOC, SETMODE, READ, READING, PAUSE, PAUSED };

class Drive final : public psyqo::CDRomDevice::Action<DriveState> {
  public:
    explicit Drive(psyqo::CDRomDevice& device) : Action("Drive"), m_device(device) {}

    // Has to be called once, before the others.
    void reset();
    // For the description of these see cdi::Platform.
    void seek(uint32_t block, bool slow);
    // Has to be called in every field.
    void field();
    const uint8_t* sector();
    void next();
    bool failed() const { return m_failed; }
    psyqo::CDRomDevice::DiscID::Kind kind() const { return m_id.kind; }
    bool unlocked() const { return m_unlocked; }
    // An image can have sectors with other addresses than their places. After it has seen
    // the same difference twice, it counts them instead.
    bool counting() const { return m_counting; }
    uint32_t wanted() const { return m_next; }
    const uint8_t* got() const { return m_got; }  // the header of the last sector

    struct Stats {
        uint32_t sectors, seeks, pauses, errors, strays, arrived;
    } stats = {};

  private:
    static constexpr unsigned c_sectors = 16, c_words = 2340 / 4;
    static constexpr unsigned c_few = 4;
    // In fields: ten seconds.
    static constexpr unsigned c_patience = 600;

    bool dataReady(const psyqo::CDRomDevice::Response&) override;
    bool acknowledge(const psyqo::CDRomDevice::Response&) override;
    bool complete(const psyqo::CDRomDevice::Response&) override;
    bool end(const psyqo::CDRomDevice::Response&) override;
    void error(const psyqo::CDRomDevice::Response&) override;

    void identify();
    void unlock(unsigned step);
    void start();
    void done(bool success);

    psyqo::CDRomDevice& m_device;
    // Counts sectors, all of them since the last seek.
    volatile unsigned m_in = 0, m_out = 0;
    volatile uint32_t m_next = 0;     // the sector that the drive reads next
    volatile bool m_restart = false;  // what is in the ring is not wanted anymore
    bool m_ready = false, m_again = false, m_busy = false, m_failed = false;
    volatile unsigned m_tries = 0;
    bool m_first = false, m_odd = false, m_counting = false;
    uint32_t m_off = 0;
    uint8_t m_got[4] = {};
    psyqo::CDRomDevice::DiscID m_id;
    unsigned m_looks = 0;
    uint8_t m_status;
    bool m_unlocked = false;
    bool m_slow = false, m_asked = false;
    unsigned m_waits = 0;  // fields that somebody waits for a sector
    alignas(4) uint32_t m_ring[c_sectors][c_words];
};
