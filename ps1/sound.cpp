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

#include "sound.hh"

#include "common/hardware/counters.h"
#include "common/hardware/spu.h"
#include "psyqo/spu.hh"

// A video grabber may want less.
#ifndef VOLUME
#define VOLUME 0x3fff
#endif

namespace {

constexpr uint32_t c_ring = 0x1100;  // where the rings start in sound memory
constexpr uint32_t c_blockSize = 16;
constexpr unsigned c_together = 16;  // blocks of silence

// The chip plays 44100 samples a second, and a scanline is 2.80322 of them.
constexpr uint32_t blocksPerLine(uint32_t rate) { return uint32_t(2.80322 * rate / 44100 / 28 * (1 << 20)); }
// The step of a voice is a whole number of 4096ths, and the right one is between two of them. Always
// the same one would be 15 milliseconds a minute away from the disc.
constexpr uint32_t c_fullRate = 37800 * 4096 / 441, c_halfRate = 18900 * 4096 / 441;  // hundredths

// The reverb unit's memory, at the end of the sound memory. Every part of it is a short delay.
constexpr uint32_t c_work = 0x7f000;

}  // namespace

// Where the voices are. The chip doesn't tell, but it can note that something read
// the first block of the ring, and that puts the clock right once in every round.
void Sound::clock() {
    const uint16_t now = COUNTERS[1].value;
    const uint16_t lines = now - m_line;
    m_line = now;
    m_fraction += lines * m_step;
    m_played += m_fraction >> 20;
    m_fraction &= (1 << 20) - 1;
    if (!(SPU_STATUS & 0x40)) return;
    SPU_CTRL &= ~0x40;
    // It happened since the last look.
    const unsigned most = ((lines * m_step) >> 20) + 1;
    const unsigned at = m_played % c_blocks;
    if (at > c_blocks / 2) {
        m_played += c_blocks - at;
        stats.corrections++;
    } else if (at > most && m_played >= c_blocks) {
        m_played -= at - most;
        stats.corrections++;
    }
    SPU_CTRL |= 0x40;
}

void Sound::write(unsigned voice, unsigned at, unsigned count, const uint32_t* blocks) {
    at %= c_blocks;
    while (count) {
        const unsigned n = count < c_blocks - at ? count : c_blocks - at;
        psyqo::SPU::dmaWrite(c_ring + (voice * c_blocks + at) * c_blockSize, blocks, n * c_blockSize);
        if (at == 0 && voice == 0 && m_playing) {
            // Writing to the first block looks like reading it. The voices are far from there
            // at such a time, so nothing is lost.
            SPU_CTRL &= ~0x40;
            SPU_CTRL |= 0x40;
        }
        blocks += n * 4;
        count -= n;
        at = 0;
    }
}

// Silence from where there is something up to there, and a bit further. A write of one
// block takes 50 milliseconds, as psyqo waits for a flag that is gone already then. So all of them
// have at least four, and everything here counts in fours.
void Sound::quiet(unsigned until) {
    alignas(4) static uint32_t s_silence[c_together][4];
    while ((int)(until - m_silent) > 0) {
        const unsigned at = m_silent % c_blocks;
        const unsigned n = c_together < c_blocks - at ? c_together : c_blocks - at;
        // The first block of a ring has to say that it is that, and the last too.
        s_silence[0][0] = at ? 0 : 0x0400;
        if (at + n == c_blocks) s_silence[n - 1][0] = 0x0300;
        for (unsigned v = 0; v < m_channels * m_parts; v++) write(v, at, n, s_silence[0]);
        s_silence[n - 1][0] = 0;
        m_silent += n;
    }
}

// Sets the reverb unit up as nothing but that filter: 0.602 of the input and the rest of the
// last output, which is 50 to 15 microseconds at its 22050 Hz.
void Sound::filter() {
    SPU_CTRL &= ~0x80;
    volatile uint16_t* const all = reinterpret_cast<volatile uint16_t*>(SPU_REVERB);
    // Each write head gets a place of its own.
    for (unsigned i = 0; i < 10; i++) all[i] = 0;
    for (unsigned i = 10; i < 30; i++) all[i] = 16 * (i - 9);
    SPU_REVERB->vIIR = 19719;
    SPU_REVERB->vCOMB1 = 0x7fff;
    // A little older than what is written there now.
    SPU_REVERB->mLCOMB1 = SPU_REVERB->mLSAME - 2;
    SPU_REVERB->mRCOMB1 = SPU_REVERB->mRSAME - 2;
    SPU_REVERB->dAPF1 = 2;
    SPU_REVERB->dAPF2 = 2;
    SPU_REVERB->vLIN = 0x7fff;
    SPU_REVERB->vRIN = 0x7fff;
    SPU_REVERB_ADDR = c_work / 8;
    static const uint32_t s_nothing[256] = {};
    for (uint32_t at = c_work; at < 0x80000; at += sizeof(s_nothing)) psyqo::SPU::dmaWrite(at, s_nothing, sizeof(s_nothing));
    SPU_REVERB_LEFT = 0x7fff;
    SPU_REVERB_RIGHT = 0x7fff;
    SPU_CTRL |= 0x80;
}

void Sound::start(uint8_t coding) {
    stop();
    stats.starts++;
    m_coding = coding;
    m_channels = coding & 1 ? 2 : 1;
    m_parts = coding & 0x10 ? 3 : 1;
    const bool half = coding & 4;
    m_lead = half ? 40 : 80;
    m_step = half ? blocksPerLine(18900) : blocksPerLine(37800);
    m_played = m_silent = m_fraction = 0;
    quiet(m_lead + c_quiet);
    m_written = m_lead;
    m_filter = (coding & 0x44) == 0x44 && m_parts == 1;
    if (m_filter) filter();
    const unsigned count = m_channels * m_parts, all = m_filter ? 2 * count : count;
    for (unsigned v = 0; v < all; v++) {
        const uint32_t ring = (c_ring + v % count * c_blocks * c_blockSize) / 8;
        volatile SPUVoice& voice = SPU_VOICES[v];
        voice.sampleRate = (half ? c_halfRate : c_fullRate) / 100;
        voice.sampleStartAddr = ring;
        voice.sampleRepeatAddr = ring;
        voice.adsrLo = 0x000f;  // at once, and it stays
        voice.adsrHi = 0;
    }
    volumes();
    SPU_VOL_MAIN_LEFT = VOLUME;
    SPU_VOL_MAIN_RIGHT = VOLUME;
    SPU_CTRL &= ~0x40;
    SPU_IRQ_ADDR = c_ring / 8;
    SPU_REVERB_EN_LOW = m_filter ? (1 << count) - 1 : 0;
    SPU_KEY_ON_LOW = (1 << all) - 1;
    m_line = COUNTERS[1].value;
    SPU_CTRL |= 0x40;
    m_playing = true;
}

void Sound::attenuation(uint32_t values) {
    for (unsigned i = 0; i < 4; i++, values <<= 8) {
        uint32_t level = 0x3fff << 12;
        const uint32_t decibels = values >> 24;
        for (uint32_t n = 0; n < decibels; n++) level = level / 4096 * 3651 + level % 4096 * 3651 / 4096;
        m_level[i] = decibels & 0x80 ? 0 : level >> 12;
    }
    if (m_playing) volumes();
}

// A mono sound comes in on both sides.
void Sound::volumes() {
    auto sum = [](uint32_t a, uint32_t b) { return a + b > 0x3fff ? 0x3fff : a + b; };
    const unsigned count = m_channels * m_parts;
    for (unsigned v = 0; v < (m_filter ? 2 * count : count); v++) {
        const bool right = v % m_channels;
        uint32_t l = m_level[right ? 3 : 0], r = m_level[right ? 2 : 1];
        if (m_channels == 1) {
            l = sum(l, m_level[3]);
            r = sum(r, m_level[2]);
        }
        // The ones after `count` are below zero.
        SPU_VOICES[v].volumeLeft = v < count ? l : -l & 0x7fff;
        SPU_VOICES[v].volumeRight = v < count ? r : -r & 0x7fff;
    }
}

void Sound::stop() {
    if (!m_playing) return;
    m_playing = false;
    for (unsigned v = 0; v < c_voices; v++) {
        SPU_VOICES[v].volumeLeft = 0;
        SPU_VOICES[v].volumeRight = 0;
    }
    SPU_KEY_OFF_LOW = (1 << c_voices) - 1;
    SPU_CTRL &= ~0x40;
}

void Sound::field() {
    if (!m_playing) return;
    clock();
    if ((int)(m_played - m_written) > (int)c_quiet) {
        stop();
    } else {
        quiet(m_played + c_quiet);
        m_rest += m_coding & 4 ? c_halfRate : c_fullRate;
        for (unsigned v = 0; v < c_voices; v++) SPU_VOICES[v].sampleRate = m_rest / 100;
        m_rest %= 100;
    }
}

// Four bits: eight units in a group, and their samples are next to each other. A
// voice wants 28 samples of one unit in a row.
void Sound::split4(const uint8_t* group, unsigned block) {
    const uint32_t* words = reinterpret_cast<const uint32_t*>(group + 16);
    uint8_t* to[8];
    for (unsigned u = 0; u < 8; u++) {
        uint32_t* b = m_buffer[m_channels == 2 ? u & 1 : 0][block + (m_channels == 2 ? u / 2 : u)];
        b[0] = group[4 + u] & 0x3f;
        to[u] = reinterpret_cast<uint8_t*>(b) + 2;
    }
    for (unsigned i = 0; i < 14; i++) {
        const uint32_t a = *words++, b = *words++;
        uint32_t even = (a & 0x0f0f0f0f) | (b & 0x0f0f0f0f) << 4, odd = (a >> 4 & 0x0f0f0f0f) | (b & 0xf0f0f0f0);
        for (unsigned u = 0; u < 8; u += 2) {
            to[u][i] = even;
            to[u + 1][i] = odd;
            even >>= 8;
            odd >>= 8;
        }
    }
}

// Eight bits: four units. Three voices for each.
void Sound::split8(const uint8_t* group, unsigned block) {
    for (unsigned u = 0; u < 4; u++) {
        const uint32_t channel = m_channels == 2 ? u & 1 : 0;
        const uint32_t n = block + (m_channels == 2 ? u / 2 : u);
        uint8_t* part[3];
        const uint32_t filter = group[4 + u] & 0x30;
        uint32_t shift = group[4 + u] & 15;
        if (shift > 8) shift = 8;
        for (unsigned p = 0; p < 3; p++) {
            uint32_t* b = m_buffer[channel + p * m_channels][n];
            b[0] = filter | (shift + (p == 0 ? 0 : p == 1 ? 4 : 3));
            b[1] = b[2] = b[3] = 0;
            part[p] = reinterpret_cast<uint8_t*>(b) + 2;
        }
        const uint8_t* from = group + 16 + u;
        for (unsigned i = 0; i < 28; i++, from += 4) {
            const int v = int8_t(*from);
            int a = (v + 8) >> 4, b = v - a * 16;
            const unsigned half = i & 1 ? 4 : 0;
            if (a > 7) {  // 120 and more: 16 * 7 + (v - 120) + 2 * 4
                a = 7;
                b = v - 120;
                part[2][i / 2] |= 4 << half;
            }
            part[0][i / 2] = half ? part[0][i / 2] | a << 4 : a & 15;
            part[1][i / 2] = half ? part[1][i / 2] | b << 4 : b & 15;
        }
    }
}

void Sound::sector(const uint8_t* groups, uint8_t coding) {
    const uint16_t began = COUNTERS[1].value;
    stats.sectors++;
    if (coding & 0x40) stats.emphasis++;
    if (!m_playing || ((coding ^ m_coding) & 0x7f)) start(coding);
    clock();
    if ((int)(m_written - m_played) < 2) {
        m_written = (m_played + m_lead + 3) & ~3;
        quiet(m_written);
        stats.gaps++;
    }
    const bool eight = coding & 0x10;
    const unsigned units = (eight ? 4 : 8) / m_channels, count = units * 18;
    if (m_written + count + m_lead > m_played + c_blocks) {
        stats.dropped++;
        return;
    }
    for (unsigned g = 0; g < 18; g++) {
        if (eight) {
            split8(groups + g * 128, g * units);
        } else {
            split4(groups + g * 128, g * units);
        }
    }
    const unsigned at = m_written % c_blocks;
    for (unsigned v = 0; v < m_channels * m_parts; v++) {
        const unsigned first = (c_blocks - at) % c_blocks, last = c_blocks - 1 - at;
        if (first < count) m_buffer[v][first][0] |= 0x0400;
        if (last < count) m_buffer[v][last][0] |= 0x0300;
        write(v, at, count, m_buffer[v][0]);
    }
    m_written += count;
    if ((int)(m_written - m_silent) > 0) m_silent = m_written;
    quiet(m_played + c_quiet);
    stats.lines += uint16_t(COUNTERS[1].value - began);
}
