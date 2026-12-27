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

#pragma once

#include <stdint.h>

namespace cdi {

// Builds one line of text without a C library.
template <unsigned N>
class Line {
  public:
    Line& text(const char* s) {
        while (*s) put(*s++);
        return *this;
    }
    Line& put(char c) {
        if (m_length < N - 1) {
            m_text[m_length++] = c;
            m_text[m_length] = 0;
        }
        return *this;
    }
    Line& hex(uint32_t v, unsigned digits = 1) {
        for (int shift = 28; shift >= 0; shift -= 4) {
            const uint32_t nibble = (v >> shift) & 15;
            if ((v >> shift) || shift < (int)digits * 4) put(nibble < 10 ? '0' + nibble : 'a' + nibble - 10);
        }
        return *this;
    }
    Line& dec(uint32_t v) {
        char buffer[10];
        unsigned n = 0;
        do {
            buffer[n++] = '0' + v % 10;
            v /= 10;
        } while (v);
        while (n) put(buffer[--n]);
        return *this;
    }
    const char* c_str() const { return m_text; }

  private:
    char m_text[N] = {};
    unsigned m_length = 0;
};

}  // namespace cdi
