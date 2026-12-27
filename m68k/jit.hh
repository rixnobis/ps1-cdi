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
// Runs 68000 user-mode code by translating it to the console's own CPU. It
// does the same as m68k::run() in m68k.hh, which it uses for every instruction
// that it can't translate, and for the ones that end in an error, so that the
// error is described in one place only.
//
// Code can be replaced by other code. Program modules are constant by the rules of the system, so
// what is in one is translated for good, and forget() is there for when one goes. Everywhere else,
// a program may load or write code: a block of that looks first whether something
// was written there, by GuestBus::written, and is compared with what it was made from then. Not
// handled: a block that changes itself while it runs.

#pragma once

#include <stdint.h>

#include "m68k/m68k.hh"

namespace m68k::jit {

// Drops every translation. Has to be called once before run(), after the
// fence of GuestBus was set, and always with the State that run() gets.
void reset(State&);

// Runs `count` instructions, and up to a block more. executed() works on the
// result as it does for the interpreter. The flags in the State that nothing
// reads anymore may be wrong.
Stop run(State&, int32_t count);

// Asked before every translation, which takes one or two milliseconds on the
// console. With false, the code is interpreted until it is reached again.
// Without a function there is no limit.
extern bool (*g_mayTranslate)();

// Whether the code at an address stays as it is until forget(). Without a function, all of it does.
extern bool (*g_constant)(uint32_t pc);
// The constant code from `from` on can become something else.
void forget(uint32_t from, uint32_t size);
// Has to be called before the marks in GuestBus::written are taken away.
void sweep();

struct Stats {
    uint32_t blocks, words, resets, links;
    uint32_t full;      // so often the oldest blocks had to go, because there was no room for more
    uint32_t repeated;  // blocks at addresses that had one before, roughly, with STATS
    uint32_t steps;  // instructions that went through the interpreter
    uint32_t exits;  // returns from translated code
    uint32_t checked, dropped;  // blocks that were compared with their code, and the ones that didn't fit anymore
#ifdef STATS
    uint32_t kinds[1024];  // the ones that were interpreted, by the upper ten bits
#endif
};
extern Stats g_stats;

#ifdef M68K_HOST
// For the checks on a PC. Blocks are cut at maxInstructions; threshold is how
// often a place is reached before it is translated; flat uses FlatBus.
extern unsigned g_maxInstructions, g_threshold;
extern bool g_flat, g_allFlags;
// The flags that code at pc can still read, as in the CCR.
uint32_t liveFlags(uint32_t pc);
// What kind of address the instruction in a word of code uses: 0 is one of
// this program, 1 is guest memory, 2 is GuestBus::written.
uint8_t addressKind(uint32_t at);
// Runs the code at `entry` until it returns.
void hostEnter(uint32_t entry, uint32_t block);
#endif

}  // namespace m68k::jit
