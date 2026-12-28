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

#include "os/calls.hh"

namespace cdi {

namespace {

const CallInfo c_calls[] = {
    {0x00, "F$Link", "d0w a0s"},
    {0x01, "F$Load", "d0b d1 a0s"},
    {0x02, "F$UnLink", "a2"},
    {0x03, "F$Fork", "d0w d1 d2 d3w d4w a0s a1"},
    {0x04, "F$Wait", ""},
    {0x05, "F$Chain", "d0w d1 d2 d3w d4w a0s a1"},
    {0x06, "F$Exit", "d1w"},
    {0x07, "F$Mem", "d0"},
    {0x08, "F$Send", "d0w d1w"},
    {0x09, "F$Icpt", "a0 a6"},
    {0x0a, "F$Sleep", "d0"},
    {0x0b, "F$SSpd", "d0w"},
    {0x0c, "F$ID", ""},
    {0x0d, "F$SPrior", "d0w d1w"},
    {0x0e, "F$STrap", "a0 a1"},
    {0x0f, "F$PErr", "d0w d1w"},
    {0x10, "F$PrsNam", "a0s"},
    {0x11, "F$CmpNam", "d1w a0s a1s"},
    {0x12, "F$SchBit", "d0w d1w a0 a1"},
    {0x13, "F$AllBit", "d0w d1w a0"},
    {0x14, "F$DelBit", "d0w d1w a0"},
    {0x15, "F$Time", "d0w"},
    {0x16, "F$STime", "d0 d1"},
    {0x17, "F$CRC", "d0 d1 a0"},
    {0x18, "F$GPrDsc", "d0w d1w a0"},
    {0x19, "F$GBlkMp", "d0 d1 a0"},
    {0x1a, "F$GModDr", "d1 a0"},
    {0x1b, "F$CpyMem", "d0w d1 a0 a1"},
    {0x1c, "F$SUser", "d1"},
    {0x1d, "F$UnLoad", "d0w a0s"},
    {0x1e, "F$RTE", ""},
    {0x1f, "F$GPrDBT", "d1 a0"},
    {0x20, "F$Julian", "d0 d1"},
    {0x21, "F$TLink", "d0w d1 a0s"},
    {0x22, "F$DFork", ""},
    {0x23, "F$DExec", ""},
    {0x24, "F$DExit", ""},
    {0x25, "F$DatMod", "d0 d1w d2w d3w d4 a0s"},
    {0x26, "F$SetCRC", "a0"},
    {0x27, "F$SetSys", "d0w d1 d2"},
    {0x28, "F$SRqMem", "d0"},
    {0x29, "F$SRtMem", "d0 a2"},
    {0x52, "F$SysDbg", ""},
    {0x53, "F$Event", "d1w d0 d2 d3 a0"},
    {0x54, "F$Gregor", "d0 d1"},
    {0x56, "F$Alarm", "d0 d1w d2 d3 d4"},
    {0x57, "F$SigMask", "d0 d1"},
    {0x5a, "F$CCtl", "d0"},
    {0x5c, "F$SRqCMem", "d0 d1"},
    {0x60, "F$Trans", "d0 d1 a0"},
    {0x80, "I$Attach", "d0b a0s"},
    {0x81, "I$Detach", "a2"},
    {0x82, "I$Dup", "d0w"},
    {0x83, "I$Create", "d0b d1w d2 a0s"},
    {0x84, "I$Open", "d0b a0s"},
    {0x85, "I$MakDir", "d0b d1w a0s"},
    {0x86, "I$ChgDir", "d0b a0s"},
    {0x87, "I$Delete", "d0b a0s"},
    {0x88, "I$Seek", "d0w d1"},
    {0x89, "I$Read", "d0w d1 a0"},
    {0x8a, "I$Write", "d0w d1 a0"},
    {0x8b, "I$ReadLn", "d0w d1 a0"},
    {0x8c, "I$WritLn", "d0w d1 a0"},
    {0x8d, "I$GetStt", "d0w d1c d2w d3 d4"},
    {0x8e, "I$SetStt", "d0w d1c d2w d3 d4 d5 d6 a0"},
    {0x8f, "I$Close", "d0w"},
};

const struct {
    uint8_t code;
    const char* name;
} c_stats[] = {
    {0x00, "SS_Opt"},   {0x01, "SS_Ready"}, {0x02, "SS_Size"},  {0x03, "SS_Reset"}, {0x05, "SS_Pos"},
    {0x06, "SS_EOF"},   {0x0e, "SS_DevNm"}, {0x0f, "SS_FD"},    {0x1a, "SS_SSig"},  {0x1b, "SS_Relea"},
    {0x1c, "SS_Attr"},  {0x20, "SS_FDInf"}, {0x43, "SS_Free"}, {0x2c, "SS_Path"},  {0x2d, "SS_Play"},  {0x2e, "SS_Header"},
    {0x2f, "SS_Raw"},   {0x30, "SS_Seek"},  {0x31, "SS_Abort"}, {0x34, "SS_Eject"}, {0x35, "SS_Mount"}, {0x38, "SS_Disable"}, {0x39, "SS_Enable"},
    {0x32, "SS_CDDA"},  {0x33, "SS_Pause"}, {0x36, "SS_Stop"},  {0x37, "SS_Cont"},  {0x3a, "SS_ReadToc"},
    {0x3b, "SS_SM"},    {0x3c, "SS_SD"}, {0x3d, "SS_SC"},    {0x51, "SS_DM"},    {0x52, "SS_GC"},    {0x53, "SS_RG"},
    {0x58, "SS_VIQ"},   {0x5a, "SS_SLink"}, {0x5b, "SS_KB"},
    {0x54, "SS_DP"},    {0x55, "SS_DR"},       {0x56, "SS_DC"},    {0x57, "SS_CO"},    {0x59, "SS_PT"},
};

}  // namespace

const CallInfo* callInfo(uint16_t code) {
    for (const auto& i : c_calls) {
        if (i.code == code) return &i;
    }
    return nullptr;
}

const char* statName(uint16_t code) {
    for (const auto& i : c_stats) {
        if (i.code == code) return i.name;
    }
    return nullptr;
}

}  // namespace cdi
