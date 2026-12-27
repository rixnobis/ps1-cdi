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
// Dates. OS-9 lets a Julian day begin at the midnight before the astronomers' noon, so its numbers are
// one less.

#pragma once

#include <stdint.h>

namespace cdi {

// A PlayStation has no clock, so this one always starts at noon of October 10th, 1995. That is a Tuesday
// on which nobody has anything to celebrate, as some programs do.
constexpr uint32_t c_firstDay = 2450000, c_firstTime = 12 * 360000, c_ticksInDay = 8640000;

uint32_t julian(uint32_t year, uint32_t month, uint32_t day);
// The year in the upper half, then the month and the day.
uint32_t gregorian(uint32_t number);

}  // namespace cdi
