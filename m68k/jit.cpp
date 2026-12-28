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

#include "m68k/jit.hh"

#include <stddef.h>
#ifdef M68K_HOST
#include <stdio.h>
#include <stdlib.h>
#endif

#include "common/util/encoder.hh"
#include "m68k/bus.hh"

#ifndef M68K_HOST
extern "C" void flushCache();
#endif

namespace m68k::jit {

Stats g_stats;
bool (*g_mayTranslate)();
bool (*g_constant)(uint32_t);

#ifdef M68K_HOST
unsigned g_maxInstructions = 64, g_threshold = 4;
bool g_flat, g_allFlags;
#endif

namespace {

using namespace Mips::Encoder;

// ---- registers

// The guest's sixteen live in registers as long as translated code runs.
constexpr Reg c_guest[16] = {Reg::T0, Reg::T1, Reg::T2, Reg::T3, Reg::T4, Reg::T5, Reg::T6, Reg::T7,
                             Reg::S0, Reg::S1, Reg::S2, Reg::S3, Reg::S4, Reg::S5, Reg::S6, Reg::S7};
// The flags, as they are in State. X stays in memory. An instruction that sets
// all four may use these as scratch first.
constexpr Reg rN = Reg::A0, rZ = Reg::A1, rV = Reg::A2, rC = Reg::A3;
constexpr Reg rLow = Reg::T8, rSize = Reg::T9;  // the fence
constexpr Reg rWritten = Reg::S8;               // GuestBus::written + 1, so it is never a multiple of 256
constexpr Reg rLeft = Reg::RA;                  // instructions left to run
// Scratch: usually an address, a value, and something short-lived.
constexpr Reg rAt = Reg::V0, rVal = Reg::V1, rTmp = Reg::AT;
constexpr Reg r0 = Reg::R0;

// ---- flags, as sets of bits

// The last three are conditions rather than flags: LT is N != V, GT is
// neither LT nor Z, HI is neither C nor Z. A comparison can leave one
// of those in a register for less than what the flags cost.
enum : uint32_t { C = 1, V = 2, Z = 4, N = 8, X = 16, LT = 32, GT = 64, HI = 128, NZVC = 15, All = 31 };

constexpr uint32_t toFlags(uint32_t f) {
    return (f & All) | ((f & LT) ? N | V : 0) | ((f & GT) ? N | V | Z : 0) | ((f & HI) ? C | Z : 0);
}
// What has to be there before an instruction that sets `kills`, if `after`
// has to be there after it.
constexpr uint32_t before(uint32_t after, uint32_t kills) {
    uint32_t r = after & All & ~kills;
    for (uint32_t f = LT; f <= HI; f <<= 1) {
        if (!(after & f)) continue;
        const uint32_t base = toFlags(f);
        if ((base & kills) == base) continue;
        r |= (base & kills) ? base & ~kills : f;
    }
    return r;
}
// What an instruction has to leave: the conditions that it doesn't fully
// decide itself are turned into flags.
constexpr uint32_t wanted(uint32_t after, uint32_t kills) {
    uint32_t r = after;
    for (uint32_t f = LT; f <= HI; f <<= 1) {
        const uint32_t base = toFlags(f);
        if ((after & f) && (base & kills) && (base & kills) != base) r = (r & ~f) | base;
    }
    return r;
}
constexpr uint32_t c_conditionReads[8] = {0, HI, C, Z, V, N, LT, GT};

// ---- decoding

uint32_t code16(uint32_t a) {
#ifdef M68K_HOST
    if (g_flat) return FlatBus::get16(a);
#endif
    return GuestBus::get16(a);
}
bool okCode(uint32_t a) {
#ifdef M68K_HOST
    if (g_flat) return !(a & 1);
#endif
    return !(a & 1) && GuestBus::ok(a) && GuestBus::ok(a + 10);
}
constexpr uint32_t sext8(uint32_t v) { return (uint32_t)(int32_t)(int8_t)v; }
constexpr uint32_t sext16(uint32_t v) { return (uint32_t)(int32_t)(int16_t)v; }

enum class Kind : uint8_t {
    Plain,
    Branch,   // to `target`, or on
    Goto,     // to `target`
    Call,     // to `target`
    Dynamic,  // to an address that is computed
    Unknown,  // left to the interpreter
};
struct Insn {
    uint32_t pc, next, target;
    uint16_t op;
    Kind kind;
    uint8_t reads, kills;
};

// Sets of addressing modes, one bit each in the order of the encoding.
enum : uint32_t {
    DataReg = 1,
    AddressReg = 2,
    Post = 8,
    Pre = 16,
    Memory = 0x1fc,  // what can be written to
    PcRelative = 0x600,
    Immediate = 0x800,
    Control = 0x7e4,  // has an address, and no side effect
    Data = 0xffd,
    Any = 0xfff,
};
uint32_t modeBit(uint32_t mode) {
    const uint32_t m = (mode >> 3) & 7, r = mode & 7;
    if (m < 7) return 1 << m;
    return r < 5 ? 0x80 << r : 0;
}
uint32_t modeBytes(uint32_t mode, int size) {
    switch (modeBit(mode)) {
        case 0x20:
        case 0x40:
        case 0x80:
        case 0x200:
        case 0x400:
            return 2;
        case 0x100:
            return 4;
        case 0x800:
            return size == 4 ? 4 : 2;
    }
    return 0;
}

void decode(uint32_t pc, Insn& i) {
    const uint32_t op = code16(pc), mode = op & 0x3f, bits = (op >> 6) & 3;
    const int size = bits == 0 ? 1 : bits == 1 ? 2 : 4;
    i.pc = pc;
    i.next = pc + 2;
    i.target = 0;
    i.op = op;
    i.kind = Kind::Unknown;
    i.reads = i.kills = 0;
    auto plain = [&](uint32_t modes, int s, uint32_t kills, uint32_t extra = 0) {
        if (!(modeBit(mode) & modes)) return;
        if (s == 1 && (mode >> 3) == 1) return;
        i.next = pc + 2 + extra + modeBytes(mode, s);
        i.kills = kills;
        i.kind = Kind::Plain;
    };
    // A jump with its address in the code.
    auto jump = [&](Kind known) {
        if (!(modeBit(mode) & Control)) return;
        i.next = pc + 2 + modeBytes(mode, 4);
        i.kind = known == Kind::Call ? Kind::Dynamic : known;
        switch (modeBit(mode)) {
            case 0x80:
                i.target = sext16(code16(pc + 2));
                break;
            case 0x100:
                i.target = (code16(pc + 2) << 16) | code16(pc + 4);
                break;
            case 0x200:
                i.target = pc + 2 + sext16(code16(pc + 2));
                break;
            default:
                i.kind = Kind::Dynamic;
                return;
        }
        i.kind = okCode(i.target) ? known : Kind::Unknown;
    };
    switch (op >> 12) {
        case 0: {
            if (op & 0x100) {
                if ((mode >> 3) == 1) return;  // MOVEP
                return plain(bits == 0 ? Data : DataReg | Memory, 1, Z);
            }
            const uint32_t what = (op >> 9) & 7;
            if (what == 4) return plain(bits == 0 ? Data & ~Immediate : DataReg | Memory, 1, Z, 2);
            if (what == 7 || bits == 3) return;
            return plain(DataReg | Memory, size, what == 2 || what == 3 ? All : NZVC, size == 4 ? 4 : 2);
        }
        case 1:
        case 2:
        case 3: {
            const int s = (op >> 12) == 1 ? 1 : (op >> 12) == 2 ? 4 : 2;
            const uint32_t to = ((op >> 3) & 0x38) | ((op >> 9) & 7);
            if (!(modeBit(to) & (Memory | DataReg | (s == 1 ? 0 : AddressReg)))) return;
            return plain(Any, s, (to >> 3) == 1 ? 0 : NZVC, modeBytes(to, s));
        }
        case 4:
            if ((op & 0x1c0) == 0x1c0) return plain(Control, 4, 0);  // LEA
            if (op & 0x100) return;
            switch ((op >> 6) & 0x3f) {
                case 0x08:  // CLR, NEG, NOT, TST
                case 0x09:
                case 0x0a:
                case 0x18:
                case 0x19:
                case 0x1a:
                    return plain(DataReg | Memory, size, NZVC);
                case 0x10:
                case 0x11:
                case 0x12:
                    return plain(DataReg | Memory, size, All);
                case 0x28:
                case 0x29:
                case 0x2a:
                    return plain(DataReg | Memory, size, NZVC);
                case 0x21:  // SWAP, PEA
                    return plain(DataReg | Control, 4, mode < 8 ? NZVC : 0);
                case 0x22:  // EXT, MOVEM
                case 0x23:
                    if (mode < 8) return plain(DataReg, 2, NZVC);
                    return plain((Control & ~PcRelative) | Pre, 2, 0, 2);
                case 0x32:
                case 0x33:
                    return plain(Control | Post, 2, 0, 2);
                case 0x3a:
                    return jump(Kind::Call);
                case 0x3b:
                    return jump(Kind::Goto);
                case 0x39:
                    if ((op & 0x38) == 0x10) i.next = pc + 4;                          // LINK
                    if ((op & 0x30) == 0x10 || op == 0x4e71) i.kind = Kind::Plain;     // and UNLK, NOP
                    if (op == 0x4e75) i.kind = Kind::Dynamic;                          // RTS
                    return;
            }
            return;
        case 5:
            if (bits != 3) {
                return plain(DataReg | AddressReg | Memory, size, (mode >> 3) == 1 ? 0 : All);
            }
            if ((mode >> 3) == 1) {  // DBcc
                i.next = pc + 4;
                i.target = pc + 2 + sext16(code16(pc + 2));
                if (okCode(i.target)) i.kind = Kind::Branch;
            } else if (mode < 8) {
                i.kind = Kind::Plain;
            }
            i.reads = c_conditionReads[(op >> 9) & 7];
            return;
        case 6: {
            uint32_t by = sext8(op);
            if (by == 0) {
                by = sext16(code16(pc + 2));
                i.next = pc + 4;
            }
            i.target = pc + 2 + by;
            const uint32_t cc = (op >> 8) & 15;
            if (!okCode(i.target)) return;
            i.kind = cc == 0 ? Kind::Goto : cc == 1 ? Kind::Call : Kind::Branch;
            i.reads = cc < 2 ? 0 : c_conditionReads[cc >> 1];
            return;
        }
        case 7:
            if (op & 0x100) return;
            i.kind = Kind::Plain;
            i.kills = NZVC;
            return;
        case 8:
        case 12:
            if (bits == 3) {
                if (op & 0x4000) plain(Data, 2, NZVC);  // MULU, MULS
                return;
            }
            if ((op & 0x130) == 0x100) {
                const uint32_t what = op & 0xf1f8;
                if (what == 0xc140 || what == 0xc148 || what == 0xc188) i.kind = Kind::Plain;  // EXG
                return;
            }
            return plain((op & 0x100) ? Memory : Data, size, NZVC);
        case 9:
        case 13:
            if (bits == 3) return plain(Any, (op & 0x100) ? 4 : 2, 0);
            if ((op & 0x130) == 0x100) return;  // ADDX, SUBX
            return plain((op & 0x100) ? Memory : Any, size, All);
        case 11:
            if (bits == 3) return plain(Any, (op & 0x100) ? 4 : 2, NZVC);
            if (!(op & 0x100)) return plain(Any, size, NZVC);
            if ((mode >> 3) == 1) {  // CMPM
                i.kind = Kind::Plain;
                i.kills = NZVC;
                return;
            }
            return plain(DataReg | Memory, size, NZVC);
        case 14:
            if (bits == 3) return;
            switch ((op >> 3) & 3) {
                case 0:
                case 1:
                    i.kind = Kind::Plain;
                    // A count of zero leaves X alone.
                    i.kills = (op & 0x20) ? NZVC : All;
                    return;
                case 3:
                    if (op & 0x20) return;
                    i.kind = Kind::Plain;
                    i.kills = NZVC;
                    return;
            }
            return;
    }
}

// Which flags the code at pc may still read. The deeper it looks, the less
// has to be computed for nobody.
uint32_t liveAt(uint32_t pc, uint32_t need, int& effort) {
    uint32_t live = 0;
    while (need) {
        if (effort-- <= 0 || !okCode(pc)) return live | need;
        Insn i;
        decode(pc, i);
        live |= toFlags(i.reads) & need;
        need &= ~live;
        switch (i.kind) {
            case Kind::Plain:
                need &= ~i.kills;
                pc = i.next;
                break;
            case Kind::Branch:
                live |= liveAt(i.target, need, effort);
                need &= ~live;
                pc = i.next;
                break;
            case Kind::Goto:
            case Kind::Call:
                pc = i.target;
                break;
            default:
                return live | need;
        }
    }
    return live;
}
uint32_t liveAt(uint32_t pc) {
#ifdef M68K_HOST
    if (g_allFlags) return All;
#endif
    int effort = 48;
    return liveAt(pc, All, effort);
}

// ---- memory for code, and how to find it

// What the rest of the loader leaves. ARENA is for tests, with less.
#ifdef ARENA
constexpr uint32_t c_arenaWords = ARENA;
#elif !defined(DISC) || defined(TRACK)
constexpr uint32_t c_arenaWords = 56 * 1024;  // the program is in it too
#elif defined(STATS)
constexpr uint32_t c_arenaWords = 56 * 1024;
#else
constexpr uint32_t c_arenaWords = 58 * 1024;
#endif
constexpr uint32_t c_insnWords = 64;     // more than an instruction takes, with its part of what is around it
constexpr uint32_t c_coldWords = 16, c_lastWords = 512;
constexpr uint32_t c_leastWords = 1024;  // a block is only begun with that much room
constexpr uint32_t c_room = 8192;        // so much is given up at once, or a bit more
constexpr unsigned c_table = 1024;       // one block for each address modulo this
struct Entry {
    uint32_t pc;
    uint32_t code;  // where its translation is, or 0 for a place where there can't be one
};
alignas(16) uint32_t s_arena[c_arenaWords];
Entry s_table[c_table];
uint8_t s_seen[c_table];
uint32_t* s_free;
uint32_t* s_end;    // and where the next block that is still there begins
uint32_t* s_first;  // the first word after the common code
uint32_t s_ran;     // instructions since a piece was cut off the last time
uint32_t s_pictures;  // and pictures
uint32_t s_saved, s_saving;  // so many pieces may be given up without a look, and the time to the next one
uint32_t s_links;   // the last jump from one block to another, see chain()
uint32_t s_made;    // so often was a piece given up
uint32_t s_enter, s_exit, s_fault, s_dispatch;
#ifdef M68K_HOST
uint8_t s_kinds[c_arenaWords];
#endif
State* s_state;

// Why translated code came back: 0 for no reason, 1 to have one instruction
// interpreted, or the address of a jump that can go to the next block directly.
volatile uint32_t s_reason;

Entry& entry(uint32_t pc) { return s_table[(pc >> 1) % c_table]; }

// Two places in the program can have the same entry in the table. So every block can be
// found by a list too: two words before each one, its address and the block before it in the
// same list. Bit 0 of the address says that there is no translation.
constexpr unsigned c_lists = 256;
uint32_t* s_lists[c_lists];
uint32_t*& list(uint32_t pc) { return s_lists[(pc >> 1 ^ pc >> 9) % c_lists]; }
const uint32_t* listed(uint32_t pc);

// There are three more words before those. The blocks of code that may be replaced use them, and are in a list
// for the 4 KB they start in.
constexpr unsigned c_loose = 3;
struct Loose {
    uint32_t sum;           // of the code
    uint16_t bytes, after;  // how much code, and the next one in the list, or 0
    uint32_t body;          // the translation without the look at the marks, or 0
};
static_assert(sizeof(Loose) == c_loose * 4);
constexpr unsigned c_pageShift = 12, c_pages = 0x200000 >> c_pageShift;
uint16_t s_pages[c_pages];
Loose& loose(uint32_t* block) { return *reinterpret_cast<Loose*>(block - c_loose); }
bool isConstant(uint32_t pc) { return !g_constant || g_constant(pc); }

uint32_t addressOf(const volatile void* p) { return (uint32_t)(uintptr_t)p; }
constexpr uint32_t upper(uint32_t a) { return (a + 0x8000) >> 16; }
constexpr int16_t lower(uint32_t a) { return (int16_t)a; }

const uint32_t* listed(uint32_t pc) {
    for (const uint32_t* b = list(pc); b; b = b[1] ? s_arena + b[1] : nullptr) {
        if ((b[0] & ~1) == pc) return b;
    }
    return nullptr;
}
bool known(uint32_t pc) {
    const uint32_t* const b = listed(pc);
    return b && !(b[0] & 1);
}

void flush() {
#ifndef M68K_HOST
    flushCache();
#endif
}

uint32_t sumOf(uint32_t from, uint32_t bytes) {
    typedef uint32_t __attribute__((may_alias)) Long;
    uint32_t sum = bytes;
    const auto add = [&](uint32_t v) { sum += (sum << 5) + v; };
    if ((from & 2) && bytes) {
        add(GuestBus::get16(from));
        from += 2;
        bytes -= 2;
    }
    const Long* w = reinterpret_cast<const Long*>(GuestBus::host(from));
    for (; bytes >= 4; bytes -= 4) add(*w++);
    if (bytes) add(*reinterpret_cast<const Word*>(w));
    return sum;
}

// Takes a block out of the lists, and has everybody who still jumps to it come back.
void drop(uint32_t* block) {
    const uint32_t pc = block[0] & ~1;
    const uint32_t index = block - s_arena;
    uint32_t** l = &list(pc);
    if (*l == block) {
        *l = block[1] ? s_arena + block[1] : nullptr;
    } else {
        for (uint32_t* b = *l; b; b = b[1] ? s_arena + b[1] : nullptr) {
            if (b[1] != index) continue;
            b[1] = block[1];
            break;
        }
    }
    uint16_t* at = &s_pages[pc >> c_pageShift & (c_pages - 1)];
    while (*at && *at != index) at = &loose(s_arena + *at).after;
    if (*at) *at = loose(block).after;
    Entry& e = entry(pc);
    if (e.pc == pc) e = {0xffffffff, 0};
    s_seen[(pc >> 1) % c_table] = 0;
    g_stats.dropped++;
    if (block[0] & 1) return;
    // At least five words are there, see translate().
    uint32_t* const p = block + 2;
    p[0] = lui(Reg::V0, pc >> 16);
    p[1] = ori(Reg::V0, Reg::V0, pc & 0xffff);
    p[2] = j(s_exit);
    p[3] = move(Reg::V1, Reg::R0);
#ifdef M68K_HOST
    for (int i = 0; i < 4; i++) s_kinds[p - s_arena + i] = 0;
#endif
}

bool fits(uint32_t* block) {
    g_stats.checked++;
    const Loose& l = loose(block);
    return sumOf(block[0] & ~1, l.bytes) == l.sum;
}

void link(uint32_t* site, uint32_t code) {
    site[0] = j(code);
    site[2] = lui(Reg::R0, s_links);
    s_links = site - s_arena;
}

// Blocks are made one behind the other, up to s_end. When that is full, some of the oldest ones have to go,
// but only if the program doesn't need them anymore: one that takes more room than there is would only ever
// be translated otherwise. So a piece of the memory is cut off first, and every block in it that the program
// comes back to is counted. This is the cutting, or with `take`, the piece is given up.
#ifdef M68K_HOST
uint32_t s_ends[c_arenaWords];  // for each block, where it ends
#endif
struct Piece {
    uint32_t from, to;     // where its blocks begin
    uint32_t end;          // and the first one that isn't in it
    unsigned blocks, used;
    unsigned refused;      // so many in a row are in use
    bool open;             // it is being watched
} s_piece;

void cut(bool take) {
    Piece& p = s_piece;
    p.blocks = p.used = 0;
    p.end = c_arenaWords;
    for (auto*& first : s_lists) {
        uint32_t* before = nullptr;
        for (uint32_t* b = first; b;) {
            const uint32_t at = b - s_arena;
            uint32_t* const next = b[1] ? s_arena + b[1] : nullptr;
            const bool in = at >= p.from && at < p.to;
            if (in) {
                const uint32_t pc = b[0] & ~1;
                Entry& e = entry(pc);
                if (e.pc == pc) e = {0xffffffff, 0};
                if (take) s_seen[(pc >> 1) % c_table] = 0;
                p.blocks++;
            } else if (at >= p.to && at - c_loose < p.end) {
                p.end = at - c_loose;
            }
            if (!in || !take) {
                before = b;
            } else if (before) {
                before[1] = b[1];
            } else {
                first = next;
            }
            b = next;
        }
    }
    if (take) {
        for (auto& first : s_pages) {
            for (uint16_t* at = &first; *at;) {
                uint16_t& after = loose(s_arena + *at).after;
                if (*at >= p.from && *at < p.to) {
                    *at = after;
                } else {
                    at = &after;
                }
            }
        }
    }
    // Who jumps there has to come back again, and what is taken away jumps no more.
    uint32_t kept = 0;
    for (uint32_t n = s_links; n;) {
        uint32_t* const site = s_arena + n;
        const uint32_t next = site[2] & 0xffff;
        const uint32_t target = (((site[0] << 2) - addressOf(s_arena)) & 0x0fffffff) / 4;
        if (!take || n < p.from || n >= p.end) {
            if (target >= p.from && target < p.end) {
                site[0] = j(addressOf(site + 2));
            } else {
                site[2] = lui(Reg::R0, kept);
                kept = n;
            }
        }
        n = next;
    }
    s_links = kept;
    s_pictures = s_ran = 0;
    flush();
}

// Called for every picture, and after many instructions.
void save(uint32_t instructions) {
    s_saving += instructions;
    if (s_saving < 150 * 32000) return;
    s_saving = 0;
    if (s_saved < 4) s_saved++;
}

// At the end it goes on at the start. No piece is much smaller than the others.
void begin(uint32_t from) {
    if (from + c_room / 2 > c_arenaWords) from = s_first - s_arena;
    s_piece.from = from;
    s_piece.to = from + c_room * 3 / 2 > c_arenaWords ? c_arenaWords : from + c_room;
}

void watch(uint32_t from) {
    begin(from);
    s_piece.open = true;
    cut(false);
}

// Called when there is no room for another block, and that is not in a hurry: the program goes on with the
// interpreter where it has no translation. Returns whether there is a piece that can go.
bool findPiece() {
    Piece& p = s_piece;
    const auto passed = [](unsigned pictures) { return s_pictures >= pictures || s_ran >= pictures * 32000; };
    // When nobody asked for a while, this is probably something new, and then the oldest go at once.
    if (s_saved) {
        s_saved--;
        begin(s_end - s_arena);
        return true;
    }
    if (!p.open) {
        // All of it is in use, so look again only after a while.
        if (p.refused && !passed(60)) return false;
        p.refused = 0;
        watch(s_end - s_arena);
        return false;
    }
    // Enough of it is in use when half of the blocks were asked for, and that can show at once. That it is not in use
    // takes longer: figures that move have several pictures of code, and take turns with them.
    const bool used = p.used * 2 >= p.blocks && p.blocks;
    if (!used && !passed(16)) return false;
    if (!used) return true;
    p.refused++;
    if (p.refused * c_room >= c_arenaWords) {
        p.open = false;
        s_pictures = s_ran = 0;
    } else {
        watch(p.end);
    }
    return false;
}

void takePiece() {
    cut(true);
    s_free = s_arena + s_piece.from;
    s_end = s_arena + s_piece.end;
#ifdef M68K_HOST
    for (const uint32_t* l : s_lists) {
        for (const uint32_t* b = l; b; b = b[1] ? s_arena + b[1] : nullptr) {
            const uint32_t at = b - s_arena;
            if (at < s_piece.end && s_ends[at] > s_piece.from) {
                fprintf(stderr, "the block for %x loses its last %u words\n", b[0], s_ends[at] - s_piece.from);
                abort();
            }
        }
    }
#endif
    s_piece.open = false;
    s_piece.refused = 0;
    s_made++;
    g_stats.full++;
}

// ---- the translator

// A value: a constant, or a register of which the upper bits are zero from
// `bits` on. With 32, nothing is known about them.
struct Value {
    bool constant;
    Reg r;
    uint32_t c;
    int bits;
};
Value reg(Reg r, int bits = 32) { return {false, r, 0, bits}; }
Value constant(uint32_t c) { return {true, r0, c, 32}; }

// A place in guest memory: r + d. If it is relative to an address register, an
// is its number, and what is known about that one applies.
struct Place {
    Reg r;
    int32_t d;
    int an;
    int odd;  // 0 or 1, or -1 if not known
};

struct Condition {
    enum Test : uint8_t { Always, Zero, NotZero, Negative, NotNegative } test;
    Reg r;
    Condition inverted() const { return {test == Always ? Always : Test(((test - 1) ^ 1) + 1), r}; }
};

class Translator {
  public:
    // Without a block, the code is constant.
    uint32_t translate(uint32_t start, uint32_t* block);
    void common();

  private:
    static constexpr unsigned c_most = 64;

    uint32_t* p;
    uint32_t* m_head;     // where the block's own loop goes back to
    bool m_back;          // it already went back somewhere on the way
    uint32_t* m_fence;    // nothing before this may be moved behind a branch
    uint32_t* m_hole;     // an empty delay slot, if it was the last thing written
    Reg m_loading;        // what the last instruction loads
    uint32_t m_start;
    uint32_t m_ext;       // the next extension word
    const Insn* m_now;
    int m_count;          // instructions done, and not yet taken off rLeft
    bool m_failed;
    bool m_lt, m_gt, m_hi;  // these conditions are in rV, rN, rC
    uint32_t m_live;      // flags wanted after this instruction
    int m_known[8];       // bits of the data registers that may be set, as in Value

    // What was checked about an address register: from lo to hi around it is
    // inside of the fence.
    struct Fact {
        bool range;
        int32_t lo, hi;
        int odd;
    } m_fact[8];

    // Stores that are not in GuestBus::written yet, for each address register the first and
    // the last place of them. Only MOVE, MOVEQ and CLR leave them open for what comes next.
    struct Marks {
        bool any;
        int32_t lo, hi;
    } m_marks[8];

    // Code out of the way: what a branch at `at` leads to.
    struct Cold {
        enum Type : uint8_t { Fault, Chain } type;
        uint32_t* at;
        uint32_t pc;
        int32_t count;
        bool budget;
        struct {
            int an;
            int32_t by;
        } undo[2];
    } m_cold[c_most * 3];
    unsigned m_colds;
    int m_undoAn[2];
    int32_t m_undoBy[2];
    int m_undos;

    // ---- writing instructions
    static uint32_t rs(uint32_t w) { return (w >> 21) & 31; }
    static uint32_t rt(uint32_t w) { return (w >> 16) & 31; }
    static uint32_t rd(uint32_t w) { return (w >> 11) & 31; }
    static bool isLoad(uint32_t w) { return (w >> 29) == 4; }
    static bool isBranch(uint32_t w) {
        const uint32_t op = w >> 26;
        return (op >= 1 && op <= 7) || (op == 0 && ((w & 63) == 8 || (w & 63) == 9));
    }
    // Reads or writes that register; a write in the slot of a load is no good either.
    static bool touches(uint32_t w, Reg r) {
        const uint32_t n = uint32_t(r), op = w >> 26;
        if (n == 0 || op == 2 || op == 3) return false;
        if (op == 0) return rs(w) == n || rt(w) == n || rd(w) == n;
        return rs(w) == n || (op != 1 && rt(w) == n);
    }
    static uint32_t writes(uint32_t w) {
        const uint32_t op = w >> 26;
        if (op == 0) return rd(w);
        if (op >= 8 && op < 0x28) return rt(w);
        return 0;
    }
    void raw(uint32_t w, int kind = 0) {
#ifdef M68K_HOST
        s_kinds[p - s_arena] = kind;
#else
        (void)kind;
#endif
        *p++ = w;
    }
    void emit(uint32_t w, int kind = 0) {
        if (touches(w, m_loading)) raw(nop());
        raw(w, kind);
        m_loading = isLoad(w) ? Reg(rt(w)) : r0;
        m_hole = nullptr;
    }
    void label() { m_fence = p; }
    // A branch; its offset is set later. The instruction before it goes to
    // its delay slot if it can. Returns where the branch is.
    uint32_t* branch(uint32_t w) {
        if (touches(w, m_loading)) raw(nop());
        uint32_t* const before = p - 1;
        const uint32_t b = before >= m_fence ? *before : nop();
        const bool earlier = before - 1 >= m_fence;
        bool swap = b != nop() && !isLoad(b) && !isBranch(b) && !(writes(b) && touches(w, Reg(writes(b))));
        if ((b >> 26) == 0 && (b & 0x3c) == 0x18) swap = false;  // a multiplication; keep its distances
        if (swap && earlier && isLoad(before[-1]) && touches(w, Reg(rt(before[-1])))) swap = false;
        uint32_t* at;
        if (swap) {
            at = before;
#ifdef M68K_HOST
            s_kinds[p - s_arena] = s_kinds[before - s_arena];
            s_kinds[before - s_arena] = 0;
#endif
            *before = w;
            *p++ = b;
            m_hole = nullptr;
        } else {
            raw(w);
            at = p - 1;
            raw(nop());
            m_hole = p - 1;
        }
        m_loading = r0;
        m_fence = p;
        return at;
    }
    static void aim(uint32_t* at, const uint32_t* to) {
        *at = (*at & 0xffff0000) | uint16_t(to - at - 1);
    }
    void li(Reg r, uint32_t v) {
        if (v == 0) {
            emit(move(r, r0));
        } else if ((int32_t)v == (int16_t)v) {
            emit(addiu(r, r0, (int16_t)v));
        } else if (v < 0x10000) {
            emit(ori(r, r0, v));
        } else {
            emit(lui(r, v >> 16));
            if (v & 0xffff) emit(ori(r, v & 0xffff));
        }
    }
    void copy(Reg to, Reg from) {
        if (to != from) emit(move(to, from));
    }
    void addConstant(Reg to, Reg from, int32_t by) {
        if (by == (int16_t)by) {
            if (by || to != from) emit(addiu(to, from, by));
        } else if (to != from) {
            li(to, by);
            emit(addu(to, to, from));
        } else {
            li(rTmp, by);
            emit(addu(to, from, rTmp));
        }
    }
    // Something that does no harm if the branch just written is taken.
    void intoHole(uint32_t w) {
        if (m_hole && m_hole == p - 1) {
            *m_hole = w;
            m_hole = nullptr;
        } else {
            emit(w);
        }
    }

    // ---- leaving
    void cold(typename Cold::Type type, uint32_t* at, uint32_t pc, int32_t count) {
        if (m_colds == c_most * 3) {
            m_failed = true;
            return;
        }
        Cold& c = m_cold[m_colds++];
        c.type = type;
        c.at = at;
        c.pc = pc;
        c.count = count;
        c.budget = m_back || pc <= m_now->pc;
        for (int i = 0; i < 2; i++) {
            c.undo[i].an = i < m_undos ? m_undoAn[i] : -1;
            c.undo[i].by = i < m_undos ? m_undoBy[i] : 0;
        }
    }
    uint32_t* look(uint32_t from, uint32_t to);
    void leave(uint32_t pc, uint32_t reason, int32_t count);
    void fault(uint32_t pc, int32_t count);
    void chain(uint32_t pc, int32_t count, bool budget);

    // ---- memory
    Reg a(int n) const { return c_guest[8 + n]; }
    Reg d(int n) const { return c_guest[n]; }
    uint32_t ext16() {
        const uint32_t v = code16(m_ext);
        m_ext += 2;
        return v;
    }
    uint32_t ext32() {
        const uint32_t v = ext16();
        return (v << 16) | ext16();
    }
    uint32_t immediate(int size) {
        if (size == 4) return ext32();
        return ext16() & (size == 1 ? 0xff : 0xffff);
    }
    // Adds a constant to an address register; an error later in the same
    // instruction takes it back.
    void bump(int n, int32_t by) {
        const uint32_t w = addiu(a(n), a(n), by);
        if (m_hole && m_hole == p - 1 && m_colds && m_undos < 2 && m_cold[m_colds - 1].at == p - 2 &&
            m_cold[m_colds - 1].type == Cold::Fault) {
            Cold& c = m_cold[m_colds - 1];
            c.undo[m_undos].an = n;
            c.undo[m_undos].by = -by;
            intoHole(w);
        } else {
            emit(w);
        }
        if (m_undos == 2) {
            m_failed = true;
        } else {
            m_undoAn[m_undos] = n;
            m_undoBy[m_undos++] = -by;
        }
        moved(n, by);
    }
    void moved(int n, int32_t by) {
        Fact& f = m_fact[n];
        f.lo -= by;
        f.hi -= by;
        if (f.odd >= 0) f.odd ^= by & 1;
        if (f.lo < -0x4000 || f.hi > 0x4000) f.range = false;
        m_marks[n].lo -= by;
        m_marks[n].hi -= by;
    }
    void forget(int n) { m_fact[n] = {false, 0, 0, -1}; }

    Place at(uint32_t mode, int size);
    Place indexed(Reg base, uint32_t constant);
    void check(Place&, int size);
    void check(uint32_t* branch) { cold(Cold::Fault, branch, m_now->pc, m_count); }
    void load(Reg to, const Place&, int size, bool extend = false);
    void store(Reg from, const Place&, int size, bool mark = true);
    void markWritten(const Place&, bool now = false);
    void flushMarks(int n);
    void flushMarks();

    Value read(uint32_t mode, int size, Reg want, bool extend = false);
    // A word, extended to a long.
    Value readLong(uint32_t mode, Reg want) {
        const Value v = read(mode, 2, want, true);
        if (v.constant) return constant(sext16(v.c));
        if (mode < 16) extend16(want, v);
        return reg(want);
    }
    void write(uint32_t mode, int size, Value v);
    Reg inRegister(const Value& v, Reg want) {
        if (!v.constant) return v.r;
        if (v.c == 0) return r0;
        li(want, v.c);
        return want;
    }
    void extend16(Reg to, const Value& v) {
        if (v.constant) return li(to, sext16(v.c));
        if (v.bits < 16) return copy(to, v.r);
        emit(sll(to, v.r, 16));
        emit(sra(to, to, 16));
    }
    void zero(Reg to, const Value& v, int size) {
        if (v.constant) return li(to, v.c & (size == 1 ? 0xff : 0xffff));
        if (size == 4 || v.bits <= size * 8) return copy(to, v.r);
        emit(andi(to, v.r, size == 1 ? 0xff : 0xffff));
    }
    void setD(int n, const Value& v, int size);
    void setA(int n, const Value& v);

    // ---- flags
    void saveX(Reg r) {
        const uint32_t x = addressOf(&s_state->x);
        emit(lui(rTmp, upper(x)));
        emit(sw(r, lower(x), rTmp));
    }
    void noConditions() { m_lt = m_gt = m_hi = false; }
    uint32_t settle(uint32_t live, bool can);
    void topFlags(Reg top, uint32_t live) {
        if (live & Z) copy(rZ, top);
        if (live & N) copy(rN, top);
    }
    void logic(const Value& v, int size);
    Value arithmetic(bool sub, int size, const Value& s, Reg dst, Reg out, bool compare);
    Condition condition(uint32_t cc);
    uint32_t* branchIf(const Condition&);
    void truth(Reg to, const Condition&);

    // ---- instructions
    template <typename F>
    void modify(uint32_t mode, int size, F&& f);
    void one(const Insn&);
    void bitOp(uint32_t op, const Value& bit);
    void group4(uint32_t op);
    void movem(uint32_t op);
    void shift(uint32_t op);
    void branchOut(const Insn&);
    void push(const Value&);
    Reg pop();
};

// Branches away if there is a mark at the code from `from` to `to`, two bytes earlier included, as
// GuestBus::changed() does it. It takes five words or more.
uint32_t* Translator::look(uint32_t from, uint32_t to) {
    const uint32_t first = (from - 2) >> GuestBus::c_blockShift, last = (to - 1) >> GuestBus::c_blockShift;
    const uint32_t marks = addressOf(GuestBus::written);
    const uint32_t base = marks + (first & (GuestBus::c_blocks - 1) & ~3);
    // The address of the last word has to have the same upper half: 11 marks at most, for 64 instructions.
    int low = lower(base);
    if (low > 0x7fff - 16) {
        li(rTmp, base);
        low = 0;
    } else {
        emit(lui(rTmp, upper(base)));
    }
    bool any = false;
    for (uint32_t w = first & ~3; w <= last; w += 4) {
        uint32_t mask = 0xffffffff;
        if (w < first) mask <<= (first - w) * 8;
        if (w + 3 > last) mask &= 0xffffffff >> (w + 3 - last) * 8;
        const Reg to = any ? rVal : rAt;
        emit(lw(to, low + int(w - (first & ~3)), rTmp), 2);
        if (mask != 0xffffffff) {
            // Other marks than those out, by shifts.
            const unsigned right = w < first ? (first - w) * 8 : 0, left = w + 3 > last ? (w + 3 - last) * 8 : 0;
            if (right) emit(srl(to, to, right));
            if (left) emit(sll(to, to, left + right));
        }
        if (any) emit(orr(rAt, rAt, rVal));
        any = true;
    }
    emit(bne(rAt, r0, 0));
    uint32_t* const at = p - 1;
    raw(nop());
    label();
    return at;
}

void Translator::leave(uint32_t pc, uint32_t reason, int32_t count) {
    li(rAt, pc);
    li(rVal, reason);
    emit(j(s_exit));
    raw(count ? addiu(rLeft, rLeft, -count) : nop());
    m_loading = r0;
    label();
}

// The same as leave(pc, 1, count), in three words, as there are so many of them.
void Translator::fault(uint32_t pc, int32_t count) {
    const uint32_t both = uint32_t(count) << 24 | pc;
    emit(lui(rAt, both >> 16));
    emit(j(s_fault));
    raw(ori(rAt, rAt, both & 0xffff));
    m_loading = r0;
    label();
}

// Goes on with the block at pc.
void Translator::chain(uint32_t pc, int32_t count, bool budget) {
    uint32_t* empty = nullptr;
    if (budget) {
        // Every loop has a jump back, so that is where the budget is checked.
        if (count) emit(addiu(rLeft, rLeft, -count));
        count = 0;
        emit(blez(rLeft, 0));
        empty = p - 1;
        raw(nop());
    }
    uint32_t* const site = p;
    const uint32_t* const b = listed(pc);
    const bool known = b && !(b[0] & 1);
    raw(known ? j(addressOf(b + 2)) : j(addressOf(p + 2)));
    raw(count ? addiu(rLeft, rLeft, -count) : nop());
    m_loading = r0;
    label();
    // The way back to run(), for as long as there is no block for pc, and again when it is taken away. The
    // first word does nothing: the jumps that go to a block are in a list, and it has the next one.
    raw(lui(r0, known ? s_links : 0));
    if (known) s_links = site - s_arena;
    leave(pc, addressOf(site), 0);
    if (empty) {
        aim(empty, p);
        leave(pc, 0, 0);
    }
}

// ---- memory

// r + constant + the register and offset of an index word
Place Translator::indexed(Reg base, uint32_t c) {
    const uint32_t ext = ext16();
    const int n = (ext >> 12) & 7;
    const Reg x = (ext & 0x8000) ? a(n) : d(n);
    c += sext8(ext);
    if (ext & 0x800) {
        if (base != r0) {
            emit(addu(rAt, x, base));
        } else {
            copy(rAt, x);
        }
    } else {
        extend16(rAt, reg(x, (ext & 0x8000) ? 32 : m_known[n]));
        if (base != r0) emit(addu(rAt, rAt, base));
    }
    if ((int32_t)c != (int16_t)c) {
        li(rTmp, c);
        emit(addu(rAt, rAt, rTmp));
        c = 0;
    }
    return {rAt, (int32_t)c, -1, -1};
}

// The place an addressing mode means. Address registers are changed here, but
// for -(An) and (An)+, where check() and the caller do it.
Place Translator::at(uint32_t mode, int size) {
    const int n = mode & 7;
    uint32_t c;
    switch (modeBit(mode)) {
        case 0x04:
        case 0x08:
            return {a(n), 0, n, m_fact[n].odd};
        case 0x10:
            bump(n, size == 1 && n == 7 ? -2 : -size);
            return {a(n), 0, n, m_fact[n].odd};
        case 0x20: {
            const int32_t by = (int16_t)ext16();
            const int odd = m_fact[n].odd;
            return {a(n), by, n, odd < 0 ? -1 : odd ^ (by & 1)};
        }
        case 0x40:
            return indexed(a(n), 0);
        case 0x80:
            c = sext16(ext16());
            break;
        case 0x100:
            c = ext32();
            break;
        case 0x200:
            c = m_ext;
            c += sext16(ext16());
            break;
        case 0x400:
            return indexed(r0, m_ext);
        default:
            m_failed = true;
            return {r0, 0, -1, 0};
    }
    // An address in the code itself.
#ifdef M68K_HOST
    const bool ok = g_flat || GuestBus::ok(c);
#else
    const bool ok = GuestBus::ok(c);
#endif
    if (!ok || (size != 1 && (c & 1))) m_failed = true;
    emit(lui(rAt, upper(c)));
    return {rAt, lower(c), -2, int(c & 1)};
}

// Leaves for the interpreter if the place is outside of the fence, or odd.
void Translator::check(Place& w, int size) {
    if (w.an == -2) return;  // known when translating
    const bool parity = size != 1 && w.odd != 0;
    Fact* const f = w.an >= 0 ? &m_fact[w.an] : nullptr;
    const bool range = !(f && f->range && w.d >= f->lo && w.d <= f->hi);
    if (parity || range) flushMarks();
    if (parity) {
        emit(andi(rTmp, w.r, 1));
        check(branch((w.d & 1) ? beq(rTmp, r0, 0) : bne(rTmp, r0, 0)));
    }
    if (range) {
        if (w.d) {
            intoHole(addiu(rTmp, w.r, w.d));
            emit(subu(rTmp, rTmp, rLow));
        } else {
            intoHole(subu(rTmp, w.r, rLow));
        }
        emit(sltu(rTmp, rTmp, rSize));
        check(branch(beq(rTmp, r0, 0)));
    }
    if (parity) w.odd = 0;
    if (f) {
        // rLow and rSize leave out GuestBus::c_guard bytes at both ends, so this far around it is fine too.
        if (range) {
            const int32_t lo = w.d - int32_t(GuestBus::c_guard), hi = w.d + int32_t(GuestBus::c_guard) - 4;
            if (!f->range || lo < f->lo) f->lo = lo;
            if (!f->range || hi > f->hi) f->hi = hi;
            f->range = true;
        }
        if (parity) f->odd = w.d & 1;
    }
}

// The bytes of a word are swapped in memory.
void Translator::load(Reg to, const Place& w, int size, bool extend) {
    if (size == 1) {
        if (w.odd >= 0) {
            emit(lbu(to, w.d + (w.odd ? -1 : 1), w.r), 1);
        } else {
            if (w.d) emit(addiu(rTmp, w.r, w.d));
            emit(xori(rTmp, w.d ? rTmp : w.r, 1));
            emit(lbu(to, 0, rTmp), 1);
        }
    } else if (size == 2) {
        emit(extend ? lh(to, w.d, w.r) : lhu(to, w.d, w.r), 1);
    } else {
        emit(lhu(rTmp, w.d, w.r), 1);
        emit(lhu(to, w.d + 2, w.r), 1);
        emit(sll(rTmp, rTmp, 16));
        emit(orr(to, to, rTmp));
    }
}
void Translator::markWritten(const Place& w, bool now) {
    if (w.an >= 0 && !now) {
        // Many stores through one register are near each other. The first and the last of them
        // are in all the blocks that the ones in between are in, up to a block's size apart.
        Marks& m = m_marks[w.an];
        if (m.any) {
            const int32_t lo = w.d < m.lo ? w.d : m.lo, hi = w.d > m.hi ? w.d : m.hi;
            if (hi - lo <= int32_t(GuestBus::c_blockSize)) {
                m.lo = lo;
                m.hi = hi;
                return;
            }
            flushMarks(w.an);
        }
        m = {true, w.d, w.d};
        return;
    }
    if (w.d) {
        emit(addiu(rTmp, w.r, w.d));
        emit(srl(rTmp, rTmp, GuestBus::c_blockShift));
    } else {
        intoHole(srl(rTmp, w.r, GuestBus::c_blockShift));
    }
    emit(addu(rTmp, rTmp, rWritten));
    emit(sb(rWritten, -1, rTmp), 2);
}
void Translator::flushMarks(int n) {
    Marks& m = m_marks[n];
    if (!m.any) return;
    m.any = false;
    markWritten({a(n), m.lo, n, -1}, true);
    if (m.hi != m.lo) markWritten({a(n), m.hi, n, -1}, true);
}
void Translator::flushMarks() {
    for (int n = 0; n < 8; n++) flushMarks(n);
}
// Marks only where it starts. A long can reach two bytes further than that.
void Translator::store(Reg from, const Place& w, int size, bool mark) {
    if (mark) markWritten(w);
    if (size == 1) {
        if (w.odd >= 0) {
            emit(sb(from, w.d + (w.odd ? -1 : 1), w.r), 1);
        } else {
            if (w.d) emit(addiu(rTmp, w.r, w.d));
            emit(xori(rTmp, w.d ? rTmp : w.r, 1));
            emit(sb(from, 0, rTmp), 1);
        }
    } else if (size == 2) {
        emit(sh(from, w.d, w.r), 1);
    } else {
        if (from != r0) emit(srl(rTmp, from, 16));
        emit(sh(from, w.d + 2, w.r), 1);
        emit(sh(from != r0 ? rTmp : r0, w.d, w.r), 1);
    }
}

// Reads an operand. What comes from memory goes to `want`.
Value Translator::read(uint32_t mode, int size, Reg want, bool extend) {
    const int n = mode & 7;
    if (mode < 8) return reg(d(n), m_known[n]);
    if (mode < 16) return reg(a(n));
    if (mode == 0x3c) return constant(immediate(size));
    Place w = at(mode, size);
    check(w, size);
    if ((mode >> 3) == 3) {
        const int step = size == 1 && n == 7 ? 2 : size;
        bump(n, step);
        w.d -= step;
    }
    load(want, w, size, extend);
    return reg(want, extend ? 32 : size * 8);
}

// Sets the lower bits of a data register. Overwrites rVal and rTmp.
void Translator::setD(int n, const Value& v, int size) {
    const Reg to = d(n);
    const int bits = size * 8;
    if (size == 4) {
        if (v.constant) {
            li(to, v.c);
            m_known[n] = v.c < 0x100 ? 8 : v.c < 0x10000 ? 16 : 32;
        } else {
            copy(to, v.r);
            m_known[n] = v.bits;
        }
        return;
    }
    const uint32_t mask = size == 1 ? 0xff : 0xffff;
    if (m_known[n] <= bits) {
        zero(to, v, size);
        m_known[n] = v.constant ? bits : v.bits < bits ? v.bits : bits;
        return;
    }
    if (v.constant) {
        const uint32_t c = v.c & mask;
        if (c == mask) {
            emit(ori(to, to, c));
        } else {
            emit(ori(to, to, mask));
            emit(xori(to, to, c ^ mask));
        }
        return;
    }
    if (v.r == to) return;
    emit(xorr(rTmp, v.r, to));
    emit(andi(rTmp, rTmp, mask));
    emit(xorr(to, to, rTmp));
}
void Translator::setA(int n, const Value& v) {
    if (v.constant) {
        li(a(n), v.c);
        forget(n);
        m_fact[n].odd = v.c & 1;
        return;
    }
    copy(a(n), v.r);
    const int from = int(v.r) - int(a(0));
    if (from >= 0 && from < 8) {
        m_fact[n] = m_fact[from];
    } else {
        forget(n);
    }
}

// ---- flags

// Decides which conditions an instruction leaves in a register. The rest is
// wanted as flags, which is what this returns.
uint32_t Translator::settle(uint32_t live, bool can) {
    m_lt = can && (live & LT);
    m_gt = can && (live & GT);
    m_hi = can && (live & HI);
    if (!can) return toFlags(live);
    uint32_t flags = live & All;
    for (bool again = true; again;) {
        again = false;
        if (m_lt && (flags & V)) m_lt = false, again = true, flags |= N | V;
        if (m_gt && (flags & N)) m_gt = false, again = true, flags |= N | V | Z;
        if (m_hi && (flags & (C | X))) m_hi = false, again = true, flags |= C | Z;
    }
    return flags;
}

// The flags of a value that was moved or put together from bits.
void Translator::logic(const Value& v, int size) {
    const uint32_t live = settle(m_live & ~X, true);
    const uint32_t k = 32 - 8 * size;
    if (v.constant) {
        const int32_t c = (int32_t)(v.c << k);
        if (live & Z) li(rZ, c != 0);
        if (live & N) emit(c < 0 ? lui(rN, 0x8000) : move(rN, r0));
        if (m_lt) li(rV, c < 0);
        if (m_gt) li(rN, c > 0);
        if (m_hi) li(rC, c != 0);
    } else {
        Reg top = v.r;
        if (((live & Z) || m_hi) && !(live & N) && !m_lt && !m_gt && v.bits <= size * 8) {
            // Zero is zero wherever it is.
        } else if (k && ((live & (N | Z)) || m_lt || m_gt || m_hi)) {
            emit(sll(rZ, v.r, k));
            top = rZ;
        }
        if (m_hi) emit(sltu(rC, r0, top));
        if (m_lt) emit(slt(rV, top, r0));
        if (m_gt) emit(slt(rN, r0, top));
        topFlags(top, live);
    }
    if (live & V) li(rV, 0);
    if (live & C) li(rC, 0);
}

// dst + s or dst - s, and the flags. The result is in `out`, or nowhere for a
// comparison, and what is above its size is undefined unless bits says more.
Value Translator::arithmetic(bool sub, int size, const Value& s, Reg dst, Reg out, bool compare) {
    const uint32_t k = 32 - 8 * size;
    const uint32_t live = settle(compare ? m_live & ~X : m_live, sub);
    if (!(live & (C | X | V)) && !m_lt && !m_gt && !m_hi) {
        if (compare) {
            if (!(live & (N | Z))) return reg(r0);
            out = rZ;
        }
        int32_t c = s.c << k;
        c >>= k;
        if (s.constant && (sub ? -c : c) == (int16_t)(sub ? -c : c)) {
            emit(addiu(out, dst, sub ? -c : c));
        } else {
            const Reg r = inRegister(s, rTmp);
            emit(sub ? subu(out, dst, r) : addu(out, dst, r));
        }
        if (live & (N | Z)) {
            Reg top = out;
            if (k) {
                emit(sll(rZ, out, k));
                top = rZ;
            }
            topFlags(top, live);
        }
        return reg(out);
    }
    Reg S = s.r, D = dst;
    if (s.constant) {
        S = inRegister(constant(s.c << k), rC);
    } else if (k) {
        emit(sll(rC, s.r, k));
        S = rC;
    }
    if (k && dst != r0) {
        emit(sll(rV, dst, k));
        D = rV;
    }
    const Reg R = rZ;
    if (!compare || (live & (N | Z | V)) || (!sub && (live & (C | X)))) emit(sub ? subu(R, D, S) : addu(R, D, S));
    // rV may still be needed as D.
    const bool later = D == rV && (m_gt || m_hi || (live & (C | X)));
    const Reg over = later ? rTmp : rV;
    if (live & V) {
        emit(xorr(rN, D, R));
        emit(sub ? xorr(over, D, S) : xorr(over, S, R));
        emit(andd(over, over, rN));
    }
    if (m_lt) emit(slt(over, D, S));
    if (m_gt) emit(slt(rN, S, D));
    if (live & (C | X)) emit(sub ? sltu(rC, D, S) : sltu(rC, R, S));
    if (m_hi) emit(sltu(rC, S, D));
    if (later && ((live & V) || m_lt)) copy(rV, over);
    if (live & X) saveX(rC);
    if (live & N) copy(rN, R);
    if (compare) return reg(r0);
    if (k) {
        emit(srl(out, R, k));
    } else {
        copy(out, R);
    }
    return reg(out, size * 8);
}

// Overwrites rAt.
Condition Translator::condition(uint32_t cc) {
    Condition r = {Condition::Always, r0};
    switch (cc >> 1) {
        case 1:  // HI
            if (m_hi) {
                r = {Condition::NotZero, rC};
            } else {
                emit(sltiu(rAt, rZ, 1));
                emit(orr(rAt, rAt, rC));
                r = {Condition::Zero, rAt};
            }
            break;
        case 2:
            r = {Condition::Zero, rC};
            break;
        case 3:
            r = {Condition::NotZero, rZ};
            break;
        case 4:
            r = {Condition::NotNegative, rV};
            break;
        case 5:
            r = {Condition::NotNegative, rN};
            break;
        case 6:  // GE
            if (m_lt) {
                r = {Condition::Zero, rV};
            } else {
                emit(xorr(rAt, rN, rV));
                r = {Condition::NotNegative, rAt};
            }
            break;
        case 7:  // GT
            if (m_gt) {
                r = {Condition::NotZero, rN};
            } else {
                emit(xorr(rAt, rN, rV));
                emit(srl(rAt, rAt, 31));
                emit(sltiu(rTmp, rZ, 1));
                emit(orr(rAt, rAt, rTmp));
                r = {Condition::Zero, rAt};
            }
            break;
    }
    return (cc & 1) ? r.inverted() : r;
}
uint32_t* Translator::branchIf(const Condition& c) {
    switch (c.test) {
        case Condition::Always:
            return branch(beq(r0, r0, 0));
        case Condition::Zero:
            return branch(beq(c.r, r0, 0));
        case Condition::NotZero:
            return branch(bne(c.r, r0, 0));
        case Condition::Negative:
            return branch(bltz(c.r, 0));
        case Condition::NotNegative:
            return branch(bgez(c.r, 0));
    }
    return p;
}
// 1 or 0
void Translator::truth(Reg to, const Condition& c) {
    switch (c.test) {
        case Condition::Always:
            return li(to, 1);
        case Condition::Zero:
            emit(sltiu(to, c.r, 1));
            return;
        case Condition::NotZero:
            emit(sltu(to, r0, c.r));
            return;
        case Condition::Negative:
            emit(srl(to, c.r, 31));
            return;
        case Condition::NotNegative:
            emit(nott(to, c.r));
            emit(srl(to, to, 31));
            return;
    }
}

// ---- instructions

// Reads a destination, has f compute the new value from it, and writes that
// back. f gets the old value and a register for the new one; with memory, only
// rTmp and the flags are free for it.
template <typename F>
void Translator::modify(uint32_t mode, int size, F&& f) {
    const int n = mode & 7;
    if (mode < 8) {
        setD(n, f(reg(d(n), m_known[n]), size == 4 ? d(n) : rVal), size);
        return;
    }
    Place w = at(mode, size);
    check(w, size);
    if ((mode >> 3) == 3) {
        const int step = size == 1 && n == 7 ? 2 : size;
        bump(n, step);
        w.d -= step;
    }
    load(rVal, w, size);
    const Value v = f(reg(rVal, size * 8), rVal);
    store(inRegister(v, rVal), w, size);
}

// Only Z is set, so of the flags' registers only rZ is free here.
void Translator::bitOp(uint32_t op, const Value& bit) {
    const uint32_t mode = op & 0x3f, kind = (op >> 6) & 3;
    const uint32_t c = 1u << (bit.c & (mode < 8 ? 31 : 7));
    const bool live = toFlags(m_live) & Z;
    auto test = [&](const Value& v) {
        if (!live) return;
        if (v.constant) return li(rZ, v.c);
        if (c < 0x10000) {
            emit(andi(rZ, v.r, c));
        } else {
            emit(lui(rZ, c >> 16));
            emit(andd(rZ, rZ, v.r));
        }
    };
    // The bit alone, from a register that has its number.
    auto mask = [&] {
        Reg number = bit.r;
        if (mode >= 8) {
            emit(andi(rTmp, number, 7));
            number = rTmp;
        }
        emit(addiu(rZ, r0, 1));
        emit(sllv(rZ, rZ, number));
    };
    if (kind == 0) {
        const Value v = read(mode, 1, rVal);
        if (bit.constant) return test(v.constant ? constant(v.c & c) : v);
        if (!live) return;
        mask();
        const Reg from = inRegister(v, rVal);
        emit(andd(rZ, rZ, from));
        return;
    }
    modify(mode, mode < 8 ? 4 : 1, [&](const Value& v, Reg out) {
        if (!bit.constant) {
            mask();
            emit(andd(rTmp, rZ, v.r));
            emit(kind == 1 ? xorr(out, v.r, rZ) : orr(out, v.r, rZ));
            if (kind == 2) emit(xorr(out, out, rZ));
            emit(move(rZ, rTmp));
            return reg(out);
        }
        test(v);
        if (c < 0x10000 && kind != 2) {
            emit(kind == 1 ? xori(out, v.r, c) : ori(out, v.r, c));
            return reg(out, v.bits > 16 ? 32 : c < 0x100 ? v.bits < 8 ? 8 : v.bits : 16);
        }
        li(rTmp, kind == 2 ? ~c : c);
        emit(kind == 1 ? xorr(out, v.r, rTmp) : kind == 2 ? andd(out, v.r, rTmp) : orr(out, v.r, rTmp));
        return reg(out, kind == 2 ? v.bits : 32);
    });
}

// To memory. What the value is made of must not be changed by the addressing.
void Translator::write(uint32_t mode, int size, Value v) {
    const int n = mode & 7;
    Place w = at(mode, size);
    check(w, size);
    if (v.constant && size == 4 && v.c) {
        // Half by half, as they are often zero or the same.
        markWritten(w);
        const uint32_t high = v.c >> 16, low = v.c & 0xffff;
        auto half = [&](uint32_t c, int32_t d) {
            if (c) li(rVal, c);
            emit(sh(c ? rVal : r0, d, w.r), 1);
        };
        half(low, w.d + 2);
        if (high == low) {
            emit(sh(rVal, w.d, w.r), 1);
        } else {
            half(high, w.d);
        }
    } else {
        store(inRegister(v, rVal), w, size);
    }
    if ((mode >> 3) == 3) {
        const int step = size == 1 && n == 7 ? 2 : size;
        emit(addiu(a(n), a(n), step));
        moved(n, step);
    }
}

void Translator::push(const Value& v) {
    bump(7, -4);
    Place w = {a(7), 0, 7, m_fact[7].odd};
    check(w, 4);
    store(inRegister(v, rVal), w, 4);
}
// Into rAt.
Reg Translator::pop() {
    Place w = {a(7), 0, 7, m_fact[7].odd};
    check(w, 4);
    bump(7, 4);
    w.d = -4;
    load(rAt, w, 4);
    return rAt;
}

void Translator::movem(uint32_t op) {
    const uint32_t list = ext16(), mode = op & 0x3f;
    const int size = (op & 0x40) ? 4 : 2, n = mode & 7;
    const bool toRegisters = op & 0x400, pre = (mode >> 3) == 4, post = (mode >> 3) == 3;
    int count = 0;
    for (uint32_t l = list; l; l >>= 1) count += l & 1;
    const uint32_t mine = pre ? 0x80 >> n : 0x100 << n;
    if (count == 0 || ((pre || post) && (list & mine))) {
        m_failed = true;
        return;
    }
    const int bytes = count * size;
    Place w;
    if (pre) {
        bump(n, -bytes);
        w = {a(n), 0, n, m_fact[n].odd};
    } else {
        w = at(mode, size);
        if (toRegisters && w.an >= 0 && (list & mine)) {
            // This register is overwritten on the way.
            check(w, size);
            emit(addiu(rAt, w.r, w.d));
            w = {rAt, 0, -1, 0};
        }
    }
    if (w.an == -2) {
#ifdef M68K_HOST
        if (!g_flat)
#endif
        {
            // at() looked at the first address only.
            Place last = w;
            last.an = -1;
            last.d += bytes - size;
            if (last.d != (int16_t)last.d) m_failed = true;
            check(last, size);
        }
    } else {
        check(w, size);
        Place last = w;
        last.d += bytes - size;
        if (last.d != (int16_t)last.d) m_failed = true;
        check(last, size);
    }
    if (post) {
        bump(n, bytes);
        w.d -= bytes;
    }
    if (w.d + bytes > 0x7fff) m_failed = true;
    if (!toRegisters) {
        markWritten(w);
        Place last = w;
        last.d += bytes - size;
        markWritten(last);
    }
    for (int i = 0; i < 16; i++) {
        if (!(list & (pre ? 0x8000 >> i : 1 << i))) continue;
        if (toRegisters) {
            load(c_guest[i], w, size, true);
            if (i < 8) {
                m_known[i] = 32;
            } else {
                forget(i - 8);
            }
        } else {
            store(c_guest[i], w, size, false);
        }
        w.d += size;
    }
}

void Translator::group4(uint32_t op) {
    const uint32_t mode = op & 0x3f;
    const int n = op & 7, bits = (op >> 6) & 3, size = bits == 0 ? 1 : bits == 1 ? 2 : 4;
    if ((op & 0x1c0) == 0x1c0) {  // LEA
        const int to = (op >> 9) & 7;
        const Place w = at(mode, 1);
        if (w.an >= 0) {
            const Fact f = m_fact[w.an];
            addConstant(a(to), w.r, w.d);
            m_fact[to] = f;
            moved(to, w.d);
        } else {
            addConstant(a(to), w.r, w.d);
            forget(to);
            m_fact[to].odd = w.odd;
        }
        return;
    }
    switch ((op >> 6) & 0x3f) {
        case 0x08:  // CLR
        case 0x09:
        case 0x0a:
            logic(constant(0), size);
            if (mode >= 8) return write(mode, size, constant(0));
            setD(n, constant(0), size);
            return;
        case 0x10:  // NEG
        case 0x11:
        case 0x12:
            modify(mode, size, [&](const Value& v, Reg out) { return arithmetic(true, size, v, r0, out, false); });
            return;
        case 0x18:  // NOT
        case 0x19:
        case 0x1a:
            modify(mode, size, [&](const Value& v, Reg out) {
                emit(nott(out, v.r));
                logic(reg(out), size);
                return reg(out);
            });
            return;
        case 0x28:  // TST
        case 0x29:
        case 0x2a:
            logic(read(mode, size, rVal), size);
            return;
        case 0x21:
            if (mode < 8) {  // SWAP
                emit(srl(rTmp, d(n), 16));
                emit(sll(d(n), d(n), 16));
                emit(orr(d(n), d(n), rTmp));
                m_known[n] = 32;
                logic(reg(d(n)), 4);
            } else {  // PEA
                const Place w = at(mode, 1);
                addConstant(rVal, w.r, w.d);
                push(reg(rVal));
            }
            return;
        case 0x22:
        case 0x23:
            if (mode >= 8) return movem(op);
            if (op & 0x40) {  // EXT.L
                extend16(d(n), reg(d(n), m_known[n]));
                if (m_known[n] > 15) m_known[n] = 32;
                logic(reg(d(n)), 4);
            } else {
                if (m_known[n] < 8) return logic(reg(d(n), m_known[n]), 2);
                emit(sll(rVal, d(n), 24));
                emit(sra(rVal, rVal, 24));
                logic(reg(rVal), 2);
                setD(n, reg(rVal), 2);
            }
            return;
        case 0x32:
        case 0x33:
            return movem(op);
        case 0x39:
            if (op == 0x4e71) return;
            if ((op & 0x38) == 0x10) {  // LINK
                const int32_t by = (int16_t)ext16();
                // A7 itself is stored as it was before.
                copy(rVal, a(n));
                push(reg(rVal));
                setA(n, reg(a(7)));
                if (by) {
                    addConstant(a(7), a(7), by);
                    moved(7, by);
                }
            } else {  // UNLK
                if (n == 7) {
                    m_failed = true;
                    return;
                }
                Place w = {a(n), 0, n, m_fact[n].odd};
                check(w, 4);
                load(rVal, w, 4);
                emit(addiu(a(7), a(n), 4));
                m_fact[7] = m_fact[n];
                moved(7, 4);
                setA(n, reg(rVal, 32));
            }
            return;
    }
    m_failed = true;
}

void Translator::shift(uint32_t op) {
    const int n = op & 7, bits = (op >> 6) & 3, size = bits == 0 ? 1 : bits == 1 ? 2 : 4;
    const uint32_t kind = (op >> 3) & 3, k = 32 - 8 * size;
    const bool left = op & 0x100, arithmeticShift = kind == 0;
    const uint32_t live = settle(m_live, false);
    const bool carry = live & (C | X);
    const Reg to = d(n), out = size == 4 ? to : rVal;
    if (op & 0x20) {
        if (left && arithmeticShift && (live & V)) {
            m_failed = true;
            return;
        }
        // Shifts by one less first, for the bit that falls out last.
        const Reg count = rAt;
        emit(andi(count, d((op >> 9) & 7), 63));
        Reg v = to;
        if (k) {
            if (left) {
                emit(sll(rVal, to, k));
            } else if (arithmeticShift) {
                emit(sll(rVal, to, k));
                emit(sra(rVal, rVal, k));
            } else {
                zero(rVal, reg(to, m_known[n]), size);
            }
            v = rVal;
        } else {
            copy(rVal, to);
            v = rVal;
        }
        if (carry) li(rC, 0);
        uint32_t* const none = branch(beq(count, r0, 0));
        // Counts are 0 to 62 from here on, and the CPU only looks at five bits.
        emit(addiu(count, count, -1));
        emit(sltiu(rTmp, count, 32));
        if (!left && arithmeticShift) {
            uint32_t* const small = branch(bne(rTmp, r0, 0));
            li(count, 31);
            aim(small, p);
            label();
            emit(srav(v, v, count));
        } else {
            emit(subu(rTmp, r0, rTmp));
            emit(left ? sllv(v, v, count) : srlv(v, v, count));
            emit(andd(v, v, rTmp));
        }
        if (carry) emit(left ? srl(rC, v, 31) : andi(rC, v, 1));
        if (live & X) saveX(rC);
        emit(left ? sll(v, v, 1) : arithmeticShift ? sra(v, v, 1) : srl(v, v, 1));
        aim(none, p);
        label();
        if (live & (N | Z)) {
            if (left || !k) {
                topFlags(v, live);
            } else {
                emit(sll(rZ, v, k));
                topFlags(rZ, live);
            }
        }
        if (live & V) li(rV, 0);
        if (left && k) emit(srl(v, v, k));
        setD(n, reg(v), size);
        return;
    }
    uint32_t count = (op >> 9) & 7;
    if (count == 0) count = 8;
    const uint32_t width = 8 * size;
    Value r = reg(out);
    if (kind == 3) {  // ROL, ROR
        const uint32_t by = (left ? count : width - count) & (width - 1);
        zero(rVal, reg(to, m_known[n]), size);
        if (by) {
            emit(sll(rTmp, rVal, by));
            emit(srl(rVal, rVal, width - by));
            emit(orr(rVal, rVal, rTmp));
        }
        if (live & C) {
            if (left) {
                emit(andi(rC, rVal, 1));
            } else {
                emit(srl(rC, rVal, width - 1));
                if (k) emit(andi(rC, rC, 1));
            }
        }
        r = reg(rVal);
        if (live & V) li(rV, 0);
    } else if (left) {
        if (carry) {
            emit(srl(rC, to, width - count));
            emit(andi(rC, rC, 1));
        }
        if (live & V) {
            if (arithmeticShift) {
                // Overflow unless the bits that become the sign are all the same.
                if (count < width) {
                    emit(sll(rV, to, k));
                    emit(sra(rV, rV, 31 - count));
                    emit(addiu(rV, rV, 1));
                    emit(sltiu(rV, rV, 2));
                } else {
                    emit(andi(rV, to, 0xff));
                    emit(sltiu(rV, rV, 1));
                }
                emit(xori(rV, rV, 1));
                emit(sll(rV, rV, 31));
            } else {
                li(rV, 0);
            }
        }
        if (live & X) saveX(rC);
        emit(sll(out, to, count));
        const int sum = m_known[n] + (int)count;
        r.bits = sum < 32 ? sum : 32;
        if (r.bits > (int)width) r.bits = 32;
    } else {
        Reg v = to;
        if (k) {
            v = rVal;
            if (arithmeticShift) {
                emit(sll(v, to, k));
                emit(sra(v, v, k));
            } else {
                zero(v, reg(to, m_known[n]), size);
            }
        }
        if (carry) {
            if (count > 1) {
                emit(srl(rC, v, count - 1));
                emit(andi(rC, rC, 1));
            } else {
                emit(andi(rC, v, 1));
            }
        }
        if (live & X) saveX(rC);
        emit(arithmeticShift ? sra(out, v, count) : srl(out, v, count));
        if (!arithmeticShift && size != 4) r.bits = width;
        if (size == 4 && m_known[n] <= 16) r.bits = m_known[n];
        if (live & V) li(rV, 0);
    }
    if (live & (N | Z)) {
        Reg top = r.r;
        if (k) {
            emit(sll(rZ, r.r, k));
            top = rZ;
        }
        topFlags(top, live);
    }
    setD(n, r, size);
}

void Translator::one(const Insn& i) {
    const uint32_t op = i.op, mode = op & 0x3f, bits = (op >> 6) & 3, x = (op >> 9) & 7;
    const int size = bits == 0 ? 1 : bits == 1 ? 2 : 4;
    // The bitwise ones: 0 is OR, 1 is AND, 5 is EOR.
    auto combine = [&](uint32_t what, const Value& s, const Value& v, Reg out) {
        Value r = reg(out);
        const uint32_t c = s.constant ? s.c : 0;
        if (s.constant && c < 0x10000) {
            emit(what == 0 ? ori(out, v.r, c) : what == 1 ? andi(out, v.r, c) : xori(out, v.r, c));
            const int have = c < 0x100 ? 8 : 16;
            r.bits = what == 1 ? (v.bits < have ? v.bits : have) : (v.bits > have ? v.bits : have);
        } else {
            const Reg o = inRegister(s, rTmp);
            emit(what == 0 ? orr(out, v.r, o) : what == 1 ? andd(out, v.r, o) : xorr(out, v.r, o));
            const int other = s.constant ? 32 : s.bits;
            r.bits = what == 1 ? (v.bits < other ? v.bits : other) : (v.bits > other ? v.bits : other);
        }
        logic(r, size);
        return r;
    };
    switch (op >> 12) {
        case 0: {
            if (op & 0x100) return bitOp(op, reg(d(x)));
            if (x == 4) return bitOp(op, constant(ext16()));
            const Value s = constant(immediate(size));
            if (x == 6) {
                arithmetic(true, size, s, read(mode, size, rVal).r, r0, true);
            } else if (x == 2 || x == 3) {
                modify(mode, size, [&](const Value& v, Reg out) { return arithmetic(x == 2, size, s, v.r, out, false); });
            } else {
                modify(mode, size, [&](const Value& v, Reg out) { return combine(x, s, v, out); });
            }
            return;
        }
        case 1:
        case 2:
        case 3: {
            const int s = (op >> 12) == 1 ? 1 : (op >> 12) == 2 ? 4 : 2;
            const uint32_t to = ((op >> 3) & 0x38) | x;
            if (to < 8) {
                // Straight into the register if nothing in it is to be kept.
                const bool direct = m_known[x] <= s * 8 || s == 4;
                const Value v = read(mode, s, direct ? d(x) : rVal);
                logic(v, s);
                setD(x, v, s);
            } else if (to < 16) {
                const Value v = s == 2 ? readLong(mode, a(x)) : read(mode, 4, a(x));
                if (s == 4 && mode < 16) {
                    setA(x, v);
                } else if (v.constant) {
                    setA(x, v);
                } else {
                    forget(x);
                }
            } else {
                Value v = read(mode, s, rVal);
                if (!v.constant && v.r == a(x) && (modeBit(to) & (Pre | Post))) {
                    copy(rVal, v.r);
                    v.r = rVal;
                }
                logic(v, s);
                write(to, s, v);
            }
            return;
        }
        case 4:
            return group4(op);
        case 5:
            if (bits != 3) {
                const Value by = constant(x ? x : 8);
                const bool sub = op & 0x100;
                if ((mode >> 3) == 1) {
                    const int32_t c = sub ? -(int32_t)by.c : by.c;
                    emit(addiu(a(mode & 7), a(mode & 7), c));
                    moved(mode & 7, c);
                } else {
                    modify(mode, size, [&](const Value& v, Reg out) { return arithmetic(sub, size, by, v.r, out, false); });
                }
            } else {  // Scc
                const uint32_t cc = (op >> 8) & 15;
                if (cc < 2) {
                    setD(mode, constant(cc == 0 ? 0xff : 0), 1);
                } else {
                    truth(rVal, condition(cc));
                    emit(subu(rVal, r0, rVal));
                    setD(mode, reg(rVal), 1);
                }
            }
            return;
        case 7:
            logic(constant(sext8(op)), 4);
            setD(x, constant(sext8(op)), 4);
            return;
        case 8:
        case 12: {
            const uint32_t what = (op & 0x4000) ? 1 : 0;
            if (bits == 3) {  // MULU, MULS
                const bool isSigned = op & 0x100;
                const Reg l = rVal, r = rTmp;
                const Value by = isSigned ? readLong(mode, l) : read(mode, 2, l);
                if (isSigned) {
                    if (by.constant) li(l, by.c);
                    extend16(r, reg(d(x), m_known[x]));
                } else {
                    zero(l, by, 2);
                    zero(r, reg(d(x), m_known[x]), 2);
                }
                emit(isSigned ? mult(r, l) : multu(r, l));
                emit(mflo(d(x)));
                m_known[x] = 32;
                logic(reg(d(x)), 4);
                // The multiplier must not be started again right after that.
                emit(nop());
                emit(nop());
                return;
            }
            if ((op & 0x130) == 0x100) {  // EXG
                const uint32_t how = (op >> 3) & 0x1f;
                const int l = how == 9 ? 8 + x : x, r = how == 8 ? (op & 7) : 8 + (op & 7);
                emit(move(rVal, c_guest[l]));
                copy(c_guest[l], c_guest[r]);
                copy(c_guest[r], rVal);
                if (l < 8 && r < 8) {
                    const int t = m_known[l];
                    m_known[l] = m_known[r];
                    m_known[r] = t;
                } else if (l >= 8) {
                    const Fact t = m_fact[l - 8];
                    m_fact[l - 8] = m_fact[r - 8];
                    m_fact[r - 8] = t;
                } else {
                    m_known[l] = 32;
                    forget(r - 8);
                }
                return;
            }
            if (op & 0x100) {
                modify(mode, size, [&](const Value& v, Reg out) { return combine(what, reg(d(x), m_known[x]), v, out); });
            } else {
                const Value s = read(mode, size, rVal);
                setD(x, combine(what, s, reg(d(x), m_known[x]), size == 4 ? d(x) : rVal), size);
            }
            return;
        }
        case 9:
        case 13: {
            const bool sub = !(op & 0x4000);
            if (bits == 3) {  // to an address register
                const Value v = (op & 0x100) ? read(mode, 4, rVal) : readLong(mode, rVal);
                if (v.constant) {
                    const int32_t by = sub ? 0 - v.c : v.c;
                    addConstant(a(x), a(x), by);
                    if (by == (int16_t)by) {
                        moved(x, by);
                    } else {
                        forget(x);
                    }
                    return;
                }
                emit(sub ? subu(a(x), a(x), v.r) : addu(a(x), a(x), v.r));
                forget(x);
                return;
            }
            if (op & 0x100) {
                modify(mode, size, [&](const Value& v, Reg out) { return arithmetic(sub, size, reg(d(x)), v.r, out, false); });
            } else {
                const Value s = read(mode, size, rVal);
                setD(x, arithmetic(sub, size, s, d(x), size == 4 ? d(x) : rVal, false), size);
            }
            return;
        }
        case 11:
            if (bits == 3) {
                const Value v = (op & 0x100) ? read(mode, 4, rVal) : readLong(mode, rVal);
                arithmetic(true, 4, v, a(x), r0, true);
            } else if (!(op & 0x100)) {
                arithmetic(true, size, read(mode, size, rVal), d(x), r0, true);
            } else if ((mode >> 3) == 1) {  // CMPM
                read(0x18 | (op & 7), size, rVal);
                read(0x18 | x, size, rAt);
                arithmetic(true, size, reg(rVal), rAt, r0, true);
            } else {
                modify(mode, size, [&](const Value& v, Reg out) { return combine(5, reg(d(x), m_known[x]), v, out); });
            }
            return;
        case 14:
            return shift(op);
    }
    m_failed = true;
}

// The end of an instruction that may or does go somewhere else.
void Translator::branchOut(const Insn& i) {
    const uint32_t op = i.op;
    if (i.kind == Kind::Call || i.kind == Kind::Dynamic) {
        if (op == 0x4e75) {
            pop();
        } else if (i.kind == Kind::Dynamic) {
            const Place w = at(op & 0x3f, 1);
            // The push may change the register the address comes from.
            addConstant(rAt, w.r, w.d);
        }
        if (i.kind == Kind::Call || (op & 0xffc0) == 0x4e80) push(constant(i.next));
        flushMarks();
        if (m_failed) return;
        if (i.kind == Kind::Call) return chain(i.target, m_count + 1, m_back || i.target <= i.pc);
        emit(j(s_dispatch));
        raw(addiu(rLeft, rLeft, -(m_count + 1)));
        m_loading = r0;
        label();
        return;
    }
    Condition c;
    uint32_t* skip = nullptr;
    if ((op >> 12) == 5) {  // DBcc
        const int n = op & 7;
        const uint32_t cc = (op >> 8) & 15;
        if (cc == 0) return;
        if (cc != 1) skip = branchIf(condition(cc));
        // Goes on as long as the counter was not zero.
        zero(rVal, reg(d(n), m_known[n]), 2);
        emit(addiu(rAt, rVal, -1));
        if (m_known[n] <= 16) {
            emit(andi(d(n), rAt, 0xffff));
            m_known[n] = 16;
        } else {
            setD(n, reg(rAt), 2);
        }
        c = {Condition::NotZero, rVal};
    } else {
        c = condition((op >> 8) & 15);
    }
    if (i.target == m_start) {
        // Taken off in both cases, so that the rest of the block starts at zero.
        const int32_t count = m_count + 1;
        emit(addiu(rLeft, rLeft, -count));
        uint32_t* const out = branchIf(c.inverted());
        m_count = -1;
        emit(bgtz(rLeft, 0));
        aim(p - 1, m_head);
        raw(nop());
        label();
        leave(i.target, 0, 0);
        aim(out, p);
        label();
        if (skip) {
            // Not taken off on that way yet.
            uint32_t* const over = branch(beq(r0, r0, 0));
            aim(skip, p);
            emit(addiu(rLeft, rLeft, -count));
            aim(over, p);
            label();
        }
    } else {
        cold(Cold::Chain, branchIf(c), i.target, m_count + 1);
        if (skip) {
            aim(skip, p);
            label();
        }
    }
}

// Code that all blocks share.
void Translator::common() {
    p = m_fence = s_arena;
    m_hole = nullptr;
    m_loading = r0;
    const uint32_t state = addressOf(s_state);
    constexpr Reg saved[10] = {Reg::S0, Reg::S1, Reg::S2, Reg::S3, Reg::S4,
                               Reg::S5, Reg::S6, Reg::S7, Reg::S8, Reg::RA};
    const auto each = [&](auto&& f) {
        for (int i = 0; i < 16; i++) f(c_guest[i], offsetof(State, d) + i * 4);
        f(rN, offsetof(State, n));
        f(rZ, offsetof(State, z));
        f(rV, offsetof(State, v));
        f(rC, offsetof(State, c));
        f(rLeft, offsetof(State, left));
    };
    static_assert(offsetof(State, a) == offsetof(State, d) + 32);

    s_enter = addressOf(p);  // a C function that gets the address of a block
    emit(addiu(Reg::SP, Reg::SP, -48));
    for (int i = 0; i < 10; i++) emit(sw(saved[i], i * 4, Reg::SP));
    emit(move(rAt, Reg::A0));
    li(rTmp, state);
    each([&](Reg r, int at) { emit(lw(r, at, rTmp)); });
    li(rLow, GuestBus::low + GuestBus::c_guard);
    li(rSize, GuestBus::size - 2 * GuestBus::c_guard);
#ifdef M68K_HOST
    if (g_flat) {
        li(rLow, 0);
        li(rSize, 0xffffffff);
    }
#endif
    li(rWritten, addressOf(GuestBus::written) + 1);
    emit(jr(rAt));
    raw(nop());

    s_exit = addressOf(p);  // with the address to go on at in rAt, and s_reason in rVal
    m_loading = r0;
    li(rTmp, state);
    each([&](Reg r, int at) { emit(sw(r, at, rTmp)); });
    emit(sw(rAt, offsetof(State, pc), rTmp));
    emit(lui(rTmp, upper(addressOf(&s_reason))));
    emit(sw(rVal, lower(addressOf(&s_reason)), rTmp));
    for (int i = 0; i < 10; i++) emit(lw(saved[i], i * 4, Reg::SP));
    emit(nop());
    emit(jr(Reg::RA));
    raw(addiu(Reg::SP, Reg::SP, 48));

    s_fault = addressOf(p);  // see fault()
    label();
    emit(srl(rTmp, rAt, 24));
    emit(subu(rLeft, rLeft, rTmp));
    emit(sll(rAt, rAt, 8));
    emit(srl(rAt, rAt, 8));
    emit(j(s_exit));
    raw(addiu(rVal, r0, 1));

    s_dispatch = addressOf(p);  // to the block for the address in rAt
    static_assert(sizeof(Entry) == 8 && c_table == 1024);
    const uint32_t table = addressOf(s_table);
    label();
    emit(andi(rTmp, rAt, 0x7fe));
    uint32_t* const empty = branch(blez(rLeft, 0));
    emit(sll(rTmp, rTmp, 2));
    emit(lui(rVal, upper(table)));
    emit(addu(rTmp, rTmp, rVal));
    emit(lw(rVal, lower(table), rTmp));
    uint32_t* const other = branch(bne(rVal, rAt, 0));
    emit(lw(rVal, lower(table) + 4, rTmp));
    uint32_t* const nothing = branch(beq(rVal, r0, 0));
    emit(jr(rVal));
    raw(nop());
    aim(empty, p);
    aim(other, p);
    aim(nothing, p);
    li(rVal, 0);
    emit(j(s_exit));
    raw(nop());
    s_first = s_free = p;
}

// Returns the address of the translation, or 0 if the instruction at `start`
// has to be interpreted.
uint32_t Translator::translate(uint32_t start, uint32_t* block) {
    // What follows code that can be replaced may be something else later.
    const auto liveAfter = [&](uint32_t pc) { return block || !isConstant(pc) ? uint32_t(All) : liveAt(pc); };
    static Insn list[c_most];
    static uint8_t live[c_most], exits[c_most];
    unsigned most = (s_end - s_free) / c_insnWords;
    if (most > c_most) most = c_most;
#ifdef M68K_HOST
    if (g_maxInstructions < most) most = g_maxInstructions;
#endif
    bool interpret = false;  // what follows the block
    uint32_t pc = start;
    unsigned n = 0;
    while (n < most) {
        // There is one from here on already.
        if (n && known(pc)) break;
        if (!okCode(pc)) {
            interpret = true;
            break;
        }
        Insn& i = list[n];
        decode(pc, i);
        if (i.kind == Kind::Unknown) {
            interpret = true;
            break;
        }
        n++;
        pc = i.kind == Kind::Goto ? i.target : i.next;
        if (i.kind == Kind::Call || i.kind == Kind::Dynamic) break;
        exits[n - 1] = i.kind == Kind::Branch && i.target != start ? liveAfter(i.target) : 0;
        if (block && i.kind == Kind::Goto) break;  // so that it is one piece
        if (i.kind == Kind::Goto) {
            bool again = false;
            for (unsigned k = 0; k < n; k++) again |= list[k].pc == pc;
            if (again) break;
        }
    }
    m_start = start;
    const uint32_t links = s_links;
    while (n) {
        s_links = links;
        const Insn& end = list[n - 1];
        const bool jumps = end.kind == Kind::Call || end.kind == Kind::Dynamic;
        pc = end.kind == Kind::Goto ? end.target : end.next;
        const uint32_t out = end.kind == Kind::Dynamic ? uint32_t(All) : liveAfter(end.kind == Kind::Call ? end.target : pc);
        // Twice, as the block may go back to its start: what is live there has
        // to be known first.
        uint32_t head = All;
        for (int pass = 0; pass < 2; pass++) {
            uint32_t l = out;
            for (unsigned k = n; k-- > 0;) {
                const Insn& i = list[k];
                if (i.kind == Kind::Branch) l |= i.target == start ? head : exits[k];
                live[k] = wanted(l, i.kills);
                l = before(l, i.kills) | i.reads;
            }
            head = toFlags(l);
        }

        uint32_t* const first = s_free;
        p = m_fence = m_head = first;
        m_hole = nullptr;
        m_loading = r0;
        m_count = 0;
        m_colds = 0;
        m_failed = m_back = false;
        noConditions();
        for (int i = 0; i < 8; i++) {
            m_known[i] = 32;
            forget(i);
            m_marks[i].any = false;
        }
        uint32_t* written = nullptr;
        if (block) {
            loose(block).bytes = end.next - start;
            written = look(start, end.next);
            m_head = p;
        }
        unsigned k = 0;
        bool full = false;
        for (; k < n; k++) {
            const Insn& i = list[k];
            m_now = &i;
            m_live = live[k];
            m_ext = i.pc + 2;
            m_undos = 0;
            // Everything else may change address registers in other ways, or leave.
            const uint32_t group = i.op >> 12;
            const bool move = group >= 1 && group <= 3 && (i.op >> 6 & 7) != 1;
            if (i.kind != Kind::Plain || !(move || group == 7 || ((i.op & 0xff00) == 0x4200 && (i.op & 0x3f) >= 8))) flushMarks();
            if (i.kind == Kind::Plain) {
                one(i);
            } else if (i.kind != Kind::Goto) {
                branchOut(i);
            } else if (i.target <= i.pc) {
                m_back = true;
            }
            if (m_failed) break;
            m_count++;
            // What is left has to be enough for the ways out, and for one more instruction.
            if (k + 1 < n && p + m_colds * c_coldWords + c_lastWords > s_end) {
                k++;
                full = true;
                break;
            }
        }
        if (full) {
            n = k;
            interpret = false;
            continue;
        }
        if (m_failed) {
            // Without that instruction, then.
            n = k;
            interpret = true;
            continue;
        }
        flushMarks();
        if (interpret) {
            leave(pc, 1, m_count);
        } else if (!jumps) {
            chain(pc, m_count, m_back || pc <= m_now->pc);
        }
        for (unsigned c = 0; c < m_colds; c++) {
            const Cold& x = m_cold[c];
            aim(x.at, p);
            label();
            if (x.type == Cold::Chain) {
                chain(x.pc, x.count, x.budget);
                continue;
            }
            for (const auto& u : x.undo) {
                if (u.an >= 0) emit(addiu(a(u.an), a(u.an), u.by));
            }
            fault(x.pc, x.count);
        }
        if (block) {
            aim(written, p);
            label();
            leave(start, addressOf(block) | 2, 0);
            loose(block).body = addressOf(m_head);
        }
        s_free = p;
#ifdef M68K_HOST
        if (s_free > s_end) {
            fprintf(stderr, "a block of %u instructions at %x is %u words too long\n", n, start, unsigned(s_free - s_end));
            abort();
        }
#endif
        // What comes next without a jump is as busy as this was, so it doesn't have to show that first.
        if (!jumps) {
            if (interpret && okCode(pc)) {
                Insn i;
                decode(pc, i);
                pc = i.next;
            }
            s_seen[(pc >> 1) % c_table] = 255;
        }
        g_stats.blocks++;
        g_stats.words += p - first;
        return addressOf(first);
    }
    return 0;
}

Translator s_translator;

// The translation for pc, which is made if there is none. Returns 0 if there
// can't be one, or not yet.
uint32_t find(uint32_t pc) {
    Entry& e = entry(pc);
    if (e.pc == pc) return e.code;
    if (const uint32_t* const b = listed(pc)) {
        e = {pc, b[0] & 1 ? 0 : addressOf(b + 2)};
        const uint32_t at = b - s_arena;
        if (s_piece.open && at >= s_piece.from && at < s_piece.to) s_piece.used++;
        return e.code;
    }
#ifdef M68K_HOST
    const unsigned threshold = g_threshold;
#else
    // Code that runs only a few times is done sooner without.
    constexpr unsigned threshold = 4;
#endif
    uint8_t& seen = s_seen[(pc >> 1) % c_table];
    if (seen < threshold) {
        seen++;
        return 0;
    }
    const bool full = s_free + c_leastWords > s_end;
    if (full && !findPiece()) {
        s_saving = 0;
        return 0;
    }
    if (g_mayTranslate && !g_mayTranslate()) return 0;
    if (full) takePiece();
    const bool constant = isConstant(pc);
    s_free += c_loose;  // for all of them, so that everybody knows where a block begins
    uint32_t* const block = s_free;
    s_free += 2;
    if (!constant) loose(block).bytes = 10;  // the longest instruction
    e.code = s_translator.translate(pc, constant ? nullptr : block);
    if (!constant) {
        Loose& l = loose(block);
        uint16_t& first = s_pages[pc >> c_pageShift & (c_pages - 1)];
        l.sum = sumOf(pc, l.bytes);
        l.after = first;
        first = block - s_arena;
    }
#ifdef M68K_HOST
    s_ends[block - s_arena] = s_free - s_arena;
#endif
    e.pc = pc;
    uint32_t*& before = list(pc);
    block[0] = pc | !e.code;
    block[1] = before ? before - s_arena : 0;
    before = block;
#ifdef STATS
    static uint32_t s_ever[256];  // one bit for each address that had a block, roughly
    const uint32_t h = (pc >> 1) * 0x9e3779b1u >> 19;
    if (s_ever[h >> 5] >> (h & 31) & 1) g_stats.repeated++;
    s_ever[h >> 5] |= 1u << (h & 31);
#endif
    // Soon there will be no more room, so begin to look for some now.
    if (!s_saved && !s_piece.open && s_free + c_room / 2 > s_end) {
        const uint32_t code = e.code;
        s_piece.refused = 0;
        watch(s_end - s_arena);
        return code;
    }
    if (e.code) flush();
    return e.code;
}

Stop interpret(State& s) {
    const int32_t left = s.left - 1;
    g_stats.steps++;
#ifdef M68K_HOST
    const Stop why = g_flat ? m68k::run<FlatBus>(s, 1) : m68k::run<GuestBus>(s, 1);
#else
    const Stop why = m68k::run<GuestBus>(s, 1);
#endif
#ifdef STATS
    g_stats.kinds[(s.op >> 6) & 1023]++;
#endif
    if (why == Stop::Budget) {
        s.left = left;
        s.stop = Stop::None;
    } else {
        s.unused = left;
        s.left = 0;
    }
    return why;
}

}  // namespace

void reset(State& s) {
    s_state = &s;
    for (auto& e : s_table) e = {0xffffffff, 0};
    for (auto& e : s_seen) e = 0;
    for (auto& l : s_lists) l = nullptr;
    for (auto& p : s_pages) p = 0;
    s_ran = s_links = 0;
    s_pictures = 0;
    s_end = s_arena + c_arenaWords;
    s_piece = {};
    s_translator.common();
    g_stats.resets++;
    flush();
}

void sweep() {
    s_pictures++;
    save(32000);
    // The marks of 4 KB are 64 bytes.
    constexpr unsigned c_words = (1 << c_pageShift) / GuestBus::c_blockSize / 4;
    typedef uint32_t __attribute__((may_alias)) Four;
    const auto any = [](unsigned page) {
        if (page >= c_pages) return false;
        const Four* w = reinterpret_cast<const Four*>(GuestBus::written) + page * c_words;
        uint32_t all = 0;
        for (unsigned i = 0; i < c_words; i += 4) all |= w[i] | w[i + 1] | w[i + 2] | w[i + 3];
        return all != 0;
    };
    const uint32_t before = g_stats.dropped;
    for (unsigned page = 0; page < c_pages; page++) {
        // A long that begins in the one before has its mark there.
        if (!s_pages[page] || !(any(page) || any(page + 1) || (page && any(page - 1)))) continue;
        for (unsigned index = s_pages[page]; index;) {
            uint32_t* const block = s_arena + index;
            index = loose(block).after;
            const uint32_t pc = block[0] & ~1;
            if (GuestBus::changed(pc, pc + loose(block).bytes) && !fits(block)) drop(block);
        }
    }
    if (before != g_stats.dropped) flush();
}

void forget(uint32_t from, uint32_t size) {
    for (uint32_t* l : s_lists) {
        for (uint32_t* b = l; b; b = b[1] ? s_arena + b[1] : nullptr) {
            const uint32_t pc = b[0] & ~1;
            if (pc - from < size && isConstant(pc)) return reset(*s_state);
        }
    }
}

Stop run(State& s, int32_t count) {
    s.stop = Stop::None;
    s.left = count;
    s.unused = 0;
    uint32_t site = 0;   // a jump that can go directly to what comes next
    uint32_t again = 0;  // a block that was found to be right, for one time
    while (s.left > 0) {
        const uint32_t pc = s.pc;
        if ((pc & 1) || !okCode(pc)) {
            const bool odd = pc & 1;
            if (odd || !GuestBus::ok(pc)) {
                s.at = pc;
                s.halt(odd ? Stop::OddAddress : Stop::BadJump, pc);
                return s.stop;
            }
        }
        const uint32_t resets = g_stats.resets, made = s_made;
        const uint32_t code = again ? again : okCode(pc) ? find(pc) : 0;
        again = 0;
        if (!code) {
            // Up to the next jump, as that is where a block can start.
            while (true) {
                const uint32_t at = s.pc;
                const Stop why = interpret(s);
                if (why != Stop::Budget) return why;
                if (s.left <= 0 || s.pc - at > 10 || !okCode(s.pc)) break;
                const Entry& e = entry(s.pc);
                if (e.pc == s.pc && e.code) break;
            }
            site = 0;
            continue;
        }
        if (site && resets == g_stats.resets && made == s_made) {
            link(reinterpret_cast<uint32_t*>(uintptr_t(site)), code);
            g_stats.links++;
            flush();
        }
        g_stats.exits++;
#ifdef M68K_HOST
        hostEnter(s_enter, code);
#else
        reinterpret_cast<void (*)(uint32_t)>(s_enter)(code);
#endif
        site = 0;
        if ((s_reason & 3) == 2) {
            // Something was written at the code of this block, or near it.
            uint32_t* const block = reinterpret_cast<uint32_t*>(uintptr_t(s_reason & ~3));
            if (fits(block)) {
                again = loose(block).body;
            } else {
                drop(block);
                flush();
            }
        } else if (s_reason == 1) {
            if (s.left <= 0) break;
            const Stop why = interpret(s);
            if (why != Stop::Budget) return why;
        } else {
            site = s_reason;
        }
    }
    s.unused = s.left;
    s_ran += count - s.left;
    save(count - s.left);
    return Stop::Budget;
}

#ifdef M68K_HOST
uint32_t liveFlags(uint32_t pc) {
    int effort = 5000;
    const uint32_t live = liveAt(pc, All, effort);
    // Running out of that is going around in a loop that doesn't care.
    return effort > 0 ? live : 0;
}
uint8_t addressKind(uint32_t at) {
    const uint32_t i = (at - addressOf(s_arena)) / 4;
    return i < c_arenaWords ? s_kinds[i] : 0;
}
#endif

}  // namespace m68k::jit
