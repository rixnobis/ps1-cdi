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

// Plays the ADPCM sectors of a CD-i disc with the sound chip. Its voices take the same
// kind of data, only packed in another order, so nothing is decoded here. A voice for
// each channel goes around a ring in sound memory, and the sectors are written ahead of it.
//
// The drive could play such sectors by itself, but then nobody sees them, and a program
// wants to know of the triggers and the ends of records in them.
//
// Samples of eight bits (level A) are split over three voices, as a decoder's output
// for a sum is the sum of the outputs: 16 a + b + 2 c.
//
// Some sound is recorded with emphasis, too bright, and a player takes that back by a
// low-pass filter. For the slower of the two rates the reverb unit does it: it has a filter
// of one pole at the start, and that fits the curve within a quarter of a decibel. A second voice
// with the volume below zero takes the direct way out again. The faster rate stays too bright.

#pragma once

#include <stdint.h>

class Sound {
  public:
    // 18 groups of 128 bytes, and the byte for the kind of sound from the subheader.
    void sector(const uint8_t* groups, uint8_t coding);
    void stop();
    // See cdi::Platform.
    void attenuation(uint32_t values);
    // Has to be called in every field.
    void field();

    struct Stats {
        uint32_t sectors, emphasis, gaps, dropped, starts, corrections, lines;
    } stats = {};

  private:
    // A block is 28 samples, in 16 bytes. The ring is 0.85 seconds at 37.8 kHz.
    static constexpr unsigned c_blocks = 1152, c_voices = 6, c_most = 144;
    static constexpr unsigned c_quiet = 96;

    void clock();
    void volumes();
    void start(uint8_t coding);
    void write(unsigned voice, unsigned at, unsigned count, const uint32_t* blocks);
    void quiet(unsigned until);
    void filter();
    void split4(const uint8_t* group, unsigned block);
    void split8(const uint8_t* group, unsigned block);

    bool m_playing = false;
    uint8_t m_coding = 0;
    uint16_t m_level[4] = {0x3fff, 0, 0x3fff, 0};  // left to left, left to right, right to right, right to left
    // How far ahead of the voices the first sector goes: 59 milliseconds. A sector comes up to
    // a field late, and the program or the picture may take longer than one.
    unsigned m_lead = 0;
    bool m_filter = false;
    unsigned m_channels = 1, m_parts = 1;  // voices are channel + part * channels
    // Blocks since the start: what the voices play now, how far there is sound, and
    // how far there is at least silence.
    unsigned m_played = 0, m_written = 0, m_silent = 0;
    uint32_t m_fraction = 0, m_step = 0;
    uint32_t m_rest = 0;
    uint16_t m_line = 0;
    uint32_t m_buffer[c_voices][c_most][4];
};
