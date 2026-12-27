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

// Where the header of a module has what.

#pragma once

#include <stdint.h>

namespace cdi {
namespace header {
enum : uint32_t {
    M_Size = 0x04,
    M_Name = 0x0c,
    M_Type = 0x12,
    M_Attributes = 0x14,
    M_Entry = 0x30,
    M_Default = 0x34,  // of a program: its routine for a TRAP that nothing is linked to
    M_Data = 0x38,
    M_Stack = 0x3c,
    M_Init = 0x40,
    M_Refs = 0x44,
    M_Start = 0x48,  // of a trap handler: the routine that is called once, by F$TLink
};
}
}  // namespace cdi
