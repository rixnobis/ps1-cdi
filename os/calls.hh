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

// OS-9/68000 system calls: the word that follows a TRAP #0.
namespace call {
enum : uint16_t {
    Link = 0x00,
    Load = 0x01,
    UnLink = 0x02,
    Fork = 0x03,
    Wait = 0x04,
    Chain = 0x05,
    Exit = 0x06,
    Mem = 0x07,
    Send = 0x08,
    Icpt = 0x09,
    Sleep = 0x0a,
    Suspend = 0x0b,
    ID = 0x0c,
    SetPriority = 0x0d,
    STrap = 0x0e,
    PErr = 0x0f,
    PrsNam = 0x10,
    CmpNam = 0x11,
    SchBit = 0x12,
    AllBit = 0x13,
    DelBit = 0x14,
    Time = 0x15,
    SetTime = 0x16,
    CRC = 0x17,
    GPrDsc = 0x18,
    GBlkMp = 0x19,
    GModDr = 0x1a,
    CpyMem = 0x1b,
    SetUser = 0x1c,
    UnLoad = 0x1d,
    RTE = 0x1e,
    GPrDBT = 0x1f,
    Julian = 0x20,
    TLink = 0x21,
    DatMod = 0x25,
    SetCRC = 0x26,
    SetSys = 0x27,
    SRqMem = 0x28,
    SRtMem = 0x29,
    Event = 0x53,
    Gregor = 0x54,
    Alarm = 0x56,
    SigMask = 0x57,
    CacheControl = 0x5a,
    SRqCMem = 0x5c,
    Trans = 0x60,
    Attach = 0x80,
    Detach = 0x81,
    Dup = 0x82,
    Create = 0x83,
    Open = 0x84,
    MakDir = 0x85,
    ChgDir = 0x86,
    Delete = 0x87,
    Seek = 0x88,
    Read = 0x89,
    Write = 0x8a,
    ReadLn = 0x8b,
    WritLn = 0x8c,
    GetStt = 0x8d,
    SetStt = 0x8e,
    Close = 0x8f,
};
}

// Codes of I$GetStt and I$SetStt, in d1.w. The ones up to 3Bh are in cdi-sdk's os9.h. The others were
// looked up in a list of interface numbers: a running program has passed SC, GC, DC and PT, the rest
// (SD, Free, DM, RG, DP, DR, CO) are only from the list.
namespace stat {
enum : uint16_t {
    Opt = 0x00,
    Ready = 0x01,
    Size = 0x02,
    Pos = 0x05,
    EndOfFile = 0x06,
    DevNm = 0x0e,
    FD = 0x0f,
    FDInf = 0x20,
    Free = 0x43,
    Attr = 0x1c,
    Play = 0x2d,
    Seek = 0x30,
    Abort = 0x31,
    Pause = 0x33,
    Eject = 0x34,
    Mount = 0x35,
    Disable = 0x38,
    Enable = 0x39,
    Cont = 0x37,
    SM = 0x3b,  // sound maps
    CDDA = 0x32,
    Stop = 0x36,
    SC = 0x3d,  // volume
    DM = 0x51,
    RG = 0x53,
    DP = 0x54,
    DR = 0x55,
    CO = 0x57,
    SD = 0x3c,  // what is in them
    GC = 0x52,  // graphics cursor
    DC = 0x56,  // display control
    PT = 0x59,  // pointing device
};
}

namespace error {
enum : uint16_t {
    None = 0,
    BadFormat = 65,
    NoNumber = 66,
    IllegalArgument = 67,
    NoPermission = 164,
    PathTableFull = 200,
    BadPath = 201,
    BadMode = 203,
    BadModuleId = 205,
    MemoryFull = 207,
    UnknownService = 208,
    EndOfFile = 211,
    NoAccess = 214,
    BadProcess = 224,
    NoRam = 237,
    ReadError = 244,
    WriteError = 245,
    WrongType = 249,
    DeviceBusy = 250,
    // Of the file managers for video and sound.
    BadParameter = 0x0600,
    IdFull = 0x0601,
    UnknownId = 0x0604,
    NoPlay = 0x0609,
    Aborted = 0x060a,
    BadPathName = 215,
    PathNotFound = 216,
    FileExists = 218,
    ModuleNotFound = 221,
    IllegalParameter = 225,
    NoChild = 226,
    BadModuleCrc = 232,
    NonExecutable = 234,
    BadModuleHeader = 236,
    WriteProtect = 242,
    MediaFull = 248,
    NoEvent = 168,
    BadEvent = 167,
    Different = 165,
    EventBusy = 169,
    BadTrap = 227,
    KnownModule = 231,
    BadName = 235,
};
}

// The name of a call and its input registers, as in "d0w d1 a0s": w and b
// are sizes, s is a string. Returns nullptr when there is no such call.
struct CallInfo {
    uint8_t code;
    const char* name;
    const char* inputs;
};
const CallInfo* callInfo(uint16_t code);
const char* statName(uint16_t code);

}  // namespace cdi
