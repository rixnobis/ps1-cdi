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

#include "os/system.hh"

namespace cdi {

// First fit over a sorted list that covers all of guest memory. A player has two banks of 512 KB, one for
// each plane, and programs count on it: one may take all there is of a bank, and then want something in the
// other one. Here each bank is half of what there is, some more than on a player. A block that is always
// used keeps the free ones of the two apart.

void System::resetMemory() {
    const uint32_t from = Guest::low + Guest::c_guard, end = Guest::low + Guest::size - Guest::c_guard;
    m_border = (Guest::low + Guest::size / 2) & ~15;
    m_blocks[0] = {from, m_border - from, false, 0};
    m_blocks[1] = {m_border, 16, true, 0xffff};
    m_blocks[2] = {m_border + 16, end - m_border - 16, false, 0};
    m_blockCount = 3;
}

// With any color it's the bank that has more free in all, and the other one if that has no such piece.
uint32_t System::allocate(uint32_t size, uint16_t owner, uint32_t color) {
    if (color == c_bankA || color == c_bankB) return allocateIn(size, owner, color == c_bankB);
    uint32_t free[2] = {0, 0};
    for (unsigned i = 0; i < m_blockCount; i++) {
        if (!m_blocks[i].used) free[m_blocks[i].at >= m_border] += m_blocks[i].size;
    }
    const bool bank = free[1] > free[0];
    const uint32_t at = allocateIn(size, owner, bank);
    return at ? at : allocateIn(size, owner, !bank);
}

uint32_t System::allocateIn(uint32_t size, uint16_t owner, bool bank) {
    if (size == 0 || size > Guest::size) return 0;
    size = (size + 15) & ~15;
    for (unsigned i = 0; i < m_blockCount; i++) {
        Block& b = m_blocks[i];
        if (b.used || b.size < size || (b.at >= m_border) != bank) continue;
        if (b.size != size) {
            if (m_blockCount == c_blocks) return 0;
            for (unsigned j = m_blockCount++; j > i + 1; j--) m_blocks[j] = m_blocks[j - 1];
            m_blocks[i + 1] = {b.at + size, b.size - size, false};
            b.size = size;
        }
        b.used = true;
        b.owner = owner;
        return b.at;
    }
    return 0;
}

uint32_t System::largest(uint32_t color) const {
    uint32_t best = 0;
    for (unsigned i = 0; i < m_blockCount; i++) {
        if (color == (m_blocks[i].at >= m_border ? c_bankA : c_bankB)) continue;
        if (!m_blocks[i].used && m_blocks[i].size > best) best = m_blocks[i].size;
    }
    return best;
}

bool System::release(uint32_t at) {
    for (unsigned i = 0; i < m_blockCount; i++) {
        if (!m_blocks[i].used || m_blocks[i].at != at) continue;
        m_blocks[i].used = false;
        if (i + 1 < m_blockCount && !m_blocks[i + 1].used) i++;
        // Merge block i into the one before it, as long as both are free.
        while (i > 0 && !m_blocks[i].used && !m_blocks[i - 1].used) {
            m_blocks[i - 1].size += m_blocks[i].size;
            m_blockCount--;
            for (unsigned j = i; j < m_blockCount; j++) m_blocks[j] = m_blocks[j + 1];
            i--;
        }
        return true;
    }
    return false;
}

// Makes a block larger where it is, and returns how large it is then, or 0.
uint32_t System::extend(uint32_t at, uint32_t size) {
    if (size > Guest::size) return 0;
    size = (size + 15) & ~15;
    for (unsigned i = 0; i < m_blockCount; i++) {
        Block& b = m_blocks[i];
        if (!b.used || b.at != at) continue;
        if (size <= b.size) return b.size;
        const uint32_t more = size - b.size;
        if (i + 1 == m_blockCount || m_blocks[i + 1].used || m_blocks[i + 1].size <= more) return 0;
        m_blocks[i + 1].at += more;
        m_blocks[i + 1].size -= more;
        return b.size = size;
    }
    return 0;
}

// Gives the end of a block back.
void System::trim(uint32_t at, uint32_t size) {
    size = (size + 15) & ~15;
    for (unsigned i = 0; i < m_blockCount; i++) {
        Block& b = m_blocks[i];
        if (!b.used || b.at != at) continue;
        if (!size || size >= b.size) return;
        const uint32_t less = b.size - size;
        if (i + 1 < m_blockCount && !m_blocks[i + 1].used) {
            m_blocks[i + 1].at -= less;
            m_blocks[i + 1].size += less;
        } else {
            if (m_blockCount == c_blocks) return;
            for (unsigned j = m_blockCount++; j > i + 1; j--) m_blocks[j] = m_blocks[j - 1];
            m_blocks[i + 1] = {at + size, less, false};
        }
        b.size = size;
        return;
    }
}

// All that a process has, when it ends, and with that the tables and maps in it.
void System::releaseAll(uint16_t owner) {
    for (unsigned i = 0; i < m_blockCount;) {
        const Block& b = m_blocks[i];
        if (!b.used || b.owner != owner) {
            i++;
            continue;
        }
        for (auto& t : m_tables) {
            if (t.at != b.at) continue;
            for (auto& p : m_display.plane) {
                if (p.field == t.at) p.field = 0;
            }
            t = {};
        }
        for (auto& m : m_maps) {
            if (m.at == b.at) m = {};
        }
        release(b.at);
        i = 0;
    }
}

}  // namespace cdi
