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

#include "m68k/m68k.hh"

#include "m68k/bus.hh"

namespace m68k {

const char* describe(Stop stop) {
    switch (stop) {
        case Stop::None:
            return "running";
        case Stop::Budget:
            return "out of instructions";
        case Stop::Trap:
            return "trap";
        case Stop::BadRead:
            return "read outside of the program's memory";
        case Stop::BadWrite:
            return "write outside of the program's memory";
        case Stop::BadJump:
            return "jump outside of the program's memory";
        case Stop::OddAddress:
            return "word access at an odd address";
        case Stop::Illegal:
            return "illegal instruction";
        case Stop::LineA:
            return "line-A instruction";
        case Stop::LineF:
            return "line-F instruction";
        case Stop::Privilege:
            return "supervisor instruction in a user program";
        case Stop::ZeroDivide:
            return "divide by zero";
        case Stop::Chk:
            return "CHK out of bounds";
        case Stop::TrapV:
            return "TRAPV on overflow";
    }
    return "?";
}

namespace {

constexpr uint32_t sext8(uint32_t v) { return (uint32_t)(int32_t)(int8_t)v; }
constexpr uint32_t sext16(uint32_t v) { return (uint32_t)(int32_t)(int16_t)v; }

template <int SZ>
constexpr uint32_t c_shift = 32 - 8 * SZ;
template <int SZ>
constexpr uint32_t c_mask = 0xffffffffu >> c_shift<SZ>;

// The vectors are there on a player, and programs do read through a pointer that is null. What
// they find there is not known, but for the first one; here it is zero.
__attribute__((noinline)) uint32_t outside(State& s, uint32_t a, uint32_t vector) {
    if (a < 4) return vector << 8 * a;
    if (a < 0x400) {
        s.low = a + 1;
    } else {
        s.halt(Stop::BadRead, a);
    }
    return 0;
}

template <typename Bus>
struct Core {
    State& s;

    // ---- memory
    template <int SZ>
    uint32_t load(uint32_t a) {
        if (SZ != 1 && (a & 1)) {
            s.halt(Stop::OddAddress, a);
            return 0;
        }
        if (!Bus::ok(a)) {
            return outside(s, a, Bus::vector) >> c_shift<SZ>;
        }
        if constexpr (SZ == 1) return Bus::get8(a);
        if constexpr (SZ == 2) return Bus::get16(a);
        return Bus::get32(a);
    }
    template <int SZ>
    void store(uint32_t a, uint32_t v) {
        if (SZ != 1 && (a & 1)) {
            s.halt(Stop::OddAddress, a);
            return;
        }
        if (!Bus::ok(a)) {
            s.halt(Stop::BadWrite, a);
            return;
        }
        if constexpr (SZ == 1) Bus::put8(a, v);
        if constexpr (SZ == 2) Bus::put16(a, v);
        if constexpr (SZ == 4) Bus::put32(a, v);
    }
    uint32_t fetch() {
        const uint32_t v = Bus::get16(s.pc);
        s.pc += 2;
        return v;
    }
    uint32_t fetch32() {
        const uint32_t hi = fetch();
        return (hi << 16) | fetch();
    }
    template <int SZ>
    uint32_t immediate() {
        if constexpr (SZ == 4) return fetch32();
        return fetch() & c_mask<SZ>;
    }
    void jump(uint32_t to) {
        if (to & 1) {
            s.halt(Stop::OddAddress, to);
        } else if (!Bus::ok(to)) {
            s.halt(Stop::BadJump, to);
        }
        s.pc = to;
    }
    void push32(uint32_t v) {
        s.a[7] -= 4;
        store<4>(s.a[7], v);
    }
    uint32_t pop32() {
        const uint32_t v = load<4>(s.a[7]);
        s.a[7] += 4;
        return v;
    }
    void illegal() { s.halt(Stop::Illegal); }

    // ---- effective addresses
    uint32_t indexed(uint32_t base) {
        const uint32_t ext = fetch();
        uint32_t index = (ext & 0x8000) ? s.a[(ext >> 12) & 7] : s.d[(ext >> 12) & 7];
        if (!(ext & 0x800)) index = sext16(index);
        return base + index + sext8(ext);
    }
    // Address of a memory operand; `mode` is the low six bits of an opcode.
    template <int SZ>
    uint32_t ea(uint32_t mode) {
        const uint32_t reg = mode & 7;
        const uint32_t step = (SZ == 1 && reg == 7) ? 2 : SZ;
        switch ((mode >> 3) & 7) {
            case 2:
                return s.a[reg];
            case 3: {
                const uint32_t at = s.a[reg];
                s.a[reg] = at + step;
                return at;
            }
            case 4:
                return s.a[reg] -= step;
            case 5: {
                const uint32_t base = s.a[reg];
                return base + sext16(fetch());
            }
            case 6:
                return indexed(s.a[reg]);
            case 7:
                switch (reg) {
                    case 0:
                        return sext16(fetch());
                    case 1:
                        return fetch32();
                    case 2: {
                        const uint32_t base = s.pc;
                        return base + sext16(fetch());
                    }
                    case 3:
                        return indexed(s.pc);
                }
        }
        illegal();
        return 0;
    }
    template <int SZ>
    uint32_t read(uint32_t mode) {
        if (mode < 8) return s.d[mode] & c_mask<SZ>;
        if (mode < 16) {
            if (SZ == 1) illegal();
            return s.a[mode & 7] & c_mask<SZ>;
        }
        if (mode == 0x3c) return immediate<SZ>();
        return load<SZ>(ea<SZ>(mode));
    }
    template <int SZ>
    void setD(uint32_t reg, uint32_t v) {
        if constexpr (SZ == 1) *reinterpret_cast<uint8_t*>(&s.d[reg]) = v;
        if constexpr (SZ == 2) *reinterpret_cast<Word*>(&s.d[reg]) = v;
        if constexpr (SZ == 4) s.d[reg] = v;
    }
    template <int SZ>
    void write(uint32_t mode, uint32_t v) {
        if (mode < 8) {
            setD<SZ>(mode, v);
        } else if (mode >= 0x3a) {
            illegal();
        } else {
            store<SZ>(ea<SZ>(mode), v);
        }
    }
    // Reads a destination, passes it through f and writes the result back.
    template <int SZ, typename F>
    void modify(uint32_t mode, F&& f) {
        if (mode < 8) {
            setD<SZ>(mode, f(s.d[mode] & c_mask<SZ>));
        } else if (mode >= 0x3a) {
            illegal();
        } else {
            const uint32_t at = ea<SZ>(mode);
            const uint32_t v = load<SZ>(at);
            if (s.stop != Stop::None) return;
            store<SZ>(at, f(v));
        }
    }

    // ---- arithmetic; operands are moved to the top of a word for the flags
    template <int SZ>
    void logic(uint32_t v) {
        s.n = s.z = v << c_shift<SZ>;
        s.v = s.c = 0;
    }
    template <int SZ>
    uint32_t add(uint32_t src, uint32_t dst) {
        const uint32_t S = src << c_shift<SZ>, D = dst << c_shift<SZ>, R = S + D;
        s.n = s.z = R;
        s.v = (S ^ R) & (D ^ R);
        s.x = s.c = R < S;
        return R >> c_shift<SZ>;
    }
    template <int SZ>
    uint32_t cmp(uint32_t src, uint32_t dst) {
        const uint32_t S = src << c_shift<SZ>, D = dst << c_shift<SZ>, R = D - S;
        s.n = s.z = R;
        s.v = (D ^ S) & (D ^ R);
        s.c = D < S;
        return R >> c_shift<SZ>;
    }
    template <int SZ>
    uint32_t sub(uint32_t src, uint32_t dst) {
        const uint32_t r = cmp<SZ>(src, dst);
        s.x = s.c;
        return r;
    }
    template <int SZ>
    uint32_t addx(uint32_t src, uint32_t dst) {
        const uint32_t S = src << c_shift<SZ>, D = dst << c_shift<SZ>, R = S + D + (s.x << c_shift<SZ>);
        s.n = R;
        s.z |= R;
        s.v = (S ^ R) & (D ^ R);
        s.x = s.c = ((S & D) | ((S | D) & ~R)) >> 31;
        return R >> c_shift<SZ>;
    }
    template <int SZ>
    uint32_t subx(uint32_t src, uint32_t dst) {
        const uint32_t S = src << c_shift<SZ>, D = dst << c_shift<SZ>, R = D - S - (s.x << c_shift<SZ>);
        s.n = R;
        s.z |= R;
        s.v = (D ^ S) & (D ^ R);
        s.x = s.c = ((S & ~D) | ((S | ~D) & R)) >> 31;
        return R >> c_shift<SZ>;
    }
    // Decimal. N and V are officially undefined; these are what the chip does.
    uint32_t abcd(uint32_t src, uint32_t dst) {
        const uint32_t bin = src + dst + s.x;
        uint32_t fix = 0;
        if (((src & 15) + (dst & 15) + s.x) > 9) fix = 6;
        if (bin + fix > 0x9f) fix += 0x60;
        const uint32_t r = bin + fix;
        s.x = s.c = r > 0xff;
        s.z |= r & 0xff;
        s.n = r << 24;
        s.v = (~bin & r) << 24;
        return r & 0xff;
    }
    uint32_t sbcd(uint32_t src, uint32_t dst) {
        const uint32_t bin = dst - src - s.x;
        const bool half = (dst & 15) < (src & 15) + s.x;
        const bool borrow = bin & 0x100;
        const uint32_t r = bin - (half ? 6 : 0) - (borrow ? 0x60 : 0);
        s.x = s.c = borrow || ((bin & 0xff) < (half ? 6u : 0u));
        s.z |= r & 0xff;
        s.n = r << 24;
        s.v = (bin & ~r) << 24;
        return r & 0xff;
    }

    template <int SZ>
    uint32_t shift(uint32_t kind, bool left, uint32_t v, uint32_t count) {
        constexpr uint32_t bits = SZ * 8;
        uint32_t r = v, c = 0, over = 0;
        switch (kind) {
            case 0:  // arithmetic
                if (left) {
                    if (count == 0) break;
                    if (count < bits) {
                        const int32_t top = (int32_t)(v << c_shift<SZ>) >> (31 - count);
                        over = top != 0 && top != -1;
                        r = (v << count) & c_mask<SZ>;
                        c = (v >> (bits - count)) & 1;
                    } else {
                        over = v != 0;
                        r = 0;
                        c = count == bits ? v & 1 : 0;
                    }
                } else {
                    if (count == 0) break;
                    const int32_t sv = (int32_t)(v << c_shift<SZ>) >> c_shift<SZ>;
                    if (count < bits) {
                        r = (uint32_t)(sv >> count) & c_mask<SZ>;
                        c = (sv >> (count - 1)) & 1;
                    } else {
                        r = (uint32_t)(sv >> 31) & c_mask<SZ>;
                        c = r & 1;
                    }
                }
                s.x = c;
                break;
            case 1:  // logical
                if (count == 0) break;
                if (count > bits) {
                    r = 0;
                } else if (left) {
                    c = (v >> (bits - count)) & 1;
                    r = count == bits ? 0 : (v << count) & c_mask<SZ>;
                } else {
                    c = (v >> (count - 1)) & 1;
                    r = count == bits ? 0 : v >> count;
                }
                s.x = c;
                break;
            case 2:  // rotate through X
                c = s.x;
                for (; count; count--) {
                    if (left) {
                        const uint32_t out = (r >> (bits - 1)) & 1;
                        r = ((r << 1) | c) & c_mask<SZ>;
                        c = out;
                    } else {
                        const uint32_t out = r & 1;
                        r = (r >> 1) | (c << (bits - 1));
                        c = out;
                    }
                }
                s.x = c;
                break;
            case 3: {  // rotate
                if (count == 0) break;
                const uint32_t by = count & (bits - 1);
                if (left) {
                    if (by) r = ((v << by) | (v >> (bits - by))) & c_mask<SZ>;
                    c = r & 1;
                } else {
                    if (by) r = ((v >> by) | (v << (bits - by))) & c_mask<SZ>;
                    c = r >> (bits - 1);
                }
                break;
            }
        }
        s.n = s.z = r << c_shift<SZ>;
        s.c = c;
        s.v = over << 31;
        return r;
    }

    bool condition(uint32_t cc) {
        bool r = false;
        switch (cc >> 1) {
            case 0:
                r = true;
                break;
            case 1:  // HI
                r = !s.c && s.z;
                break;
            case 2:  // CC
                r = !s.c;
                break;
            case 3:  // NE
                r = s.z != 0;
                break;
            case 4:  // VC
                r = !(s.v >> 31);
                break;
            case 5:  // PL
                r = !(s.n >> 31);
                break;
            case 6:  // GE
                r = !((s.n ^ s.v) >> 31);
                break;
            case 7:  // GT
                r = !((s.n ^ s.v) >> 31) && s.z;
                break;
        }
        return r != (cc & 1);
    }

    // ---- instruction groups
    template <int SZ>
    void immediateGroup(uint32_t op) {
        const uint32_t mode = op & 0x3f, src = immediate<SZ>();
        switch ((op >> 9) & 7) {
            case 0:
                modify<SZ>(mode, [&](uint32_t v) { return logic<SZ>(v |= src), v; });
                break;
            case 1:
                modify<SZ>(mode, [&](uint32_t v) { return logic<SZ>(v &= src), v; });
                break;
            case 2:
                modify<SZ>(mode, [&](uint32_t v) { return sub<SZ>(src, v); });
                break;
            case 3:
                modify<SZ>(mode, [&](uint32_t v) { return add<SZ>(src, v); });
                break;
            case 5:
                modify<SZ>(mode, [&](uint32_t v) { return logic<SZ>(v ^= src), v; });
                break;
            case 6:
                cmp<SZ>(src, read<SZ>(mode));
                break;
            default:
                illegal();
        }
    }
    void bitOp(uint32_t op, uint32_t bit) {
        const uint32_t mode = op & 0x3f, kind = (op >> 6) & 3;
        auto change = [&](uint32_t v, uint32_t m) {
            s.z = v & m;
            return kind == 1 ? v ^ m : kind == 2 ? v & ~m : v | m;
        };
        if (mode < 8) {
            const uint32_t m = 1u << (bit & 31);
            const uint32_t v = change(s.d[mode], m);
            if (kind) s.d[mode] = v;
        } else if (kind == 0) {
            s.z = read<1>(mode) & (1u << (bit & 7));
        } else {
            modify<1>(mode, [&](uint32_t v) { return change(v, 1u << (bit & 7)); });
        }
    }
    void movep(uint32_t op) {
        const uint32_t reg = (op >> 9) & 7;
        uint32_t at = s.a[op & 7];
        at += sext16(fetch());
        const int bytes = (op & 0x40) ? 4 : 2;
        if (op & 0x80) {
            for (int i = bytes - 1; i >= 0; i--, at += 2) store<1>(at, (s.d[reg] >> (8 * i)) & 0xff);
        } else {
            uint32_t v = 0;
            for (int i = 0; i < bytes; i++, at += 2) v = (v << 8) | load<1>(at);
            if (bytes == 4) {
                s.d[reg] = v;
            } else {
                setD<2>(reg, v);
            }
        }
    }
    void group0(uint32_t op) {
        if (op & 0x100) {
            if ((op & 0x38) == 8) return movep(op);
            return bitOp(op, s.d[(op >> 9) & 7]);
        }
        if ((op & 0xf00) == 0x800) return bitOp(op, fetch());
        if ((op & 0xbf) == 0x3c && (op & 0xf00) != 0xc00) {  // to CCR or SR
            if (op & 0x40) return s.halt(Stop::Privilege);
            const uint32_t v = fetch() & 0x1f;
            switch ((op >> 9) & 7) {
                case 0:
                    return s.ccr(s.ccr() | v);
                case 1:
                    return s.ccr(s.ccr() & v);
                case 5:
                    return s.ccr(s.ccr() ^ v);
            }
            return illegal();
        }
        switch ((op >> 6) & 3) {
            case 0:
                return immediateGroup<1>(op);
            case 1:
                return immediateGroup<2>(op);
            case 2:
                return immediateGroup<4>(op);
        }
        illegal();
    }
    template <int SZ>
    void move(uint32_t op) {
        const uint32_t v = read<SZ>(op & 0x3f);
        const uint32_t reg = (op >> 9) & 7, mode = (op >> 6) & 7;
        if (mode == 1) {  // MOVEA
            if (SZ == 1) return illegal();
            s.a[reg] = SZ == 2 ? sext16(v) : v;
            return;
        }
        if (s.stop != Stop::None) return;
        logic<SZ>(v);
        write<SZ>((mode << 3) | reg, v);
    }
    template <int SZ>
    void movem(uint32_t op) {
        uint32_t list = fetch();
        const uint32_t mode = op & 0x3f, reg = op & 7;
        uint32_t* const regs = s.d;  // d[] and a[] are next to each other
        if ((mode >> 3) == 4) {
            uint32_t at = s.a[reg];
            for (int i = 15; list; i--, list >>= 1) {
                if (list & 1) store<SZ>(at -= SZ, regs[i]);
            }
            s.a[reg] = at;
            return;
        }
        const bool toRegisters = op & 0x400;
        const bool post = (mode >> 3) == 3;
        uint32_t at = post ? s.a[reg] : ea<SZ>(mode);
        for (int i = 0; list; i++, list >>= 1) {
            if (!(list & 1)) continue;
            if (toRegisters) {
                const uint32_t v = load<SZ>(at);
                regs[i] = SZ == 2 ? sext16(v) : v;
            } else {
                store<SZ>(at, regs[i]);
            }
            at += SZ;
        }
        if (post) s.a[reg] = at;
    }
    template <int SZ>
    void unary(uint32_t op) {
        const uint32_t mode = op & 0x3f;
        switch ((op >> 8) & 15) {
            case 0:
                return modify<SZ>(mode, [&](uint32_t v) { return subx<SZ>(v, 0); });
            case 2:
                return modify<SZ>(mode, [&](uint32_t) { return logic<SZ>(0), 0; });
            case 4:
                return modify<SZ>(mode, [&](uint32_t v) { return sub<SZ>(v, 0); });
            case 6:
                return modify<SZ>(mode, [&](uint32_t v) { return logic<SZ>(v = ~v & c_mask<SZ>), v; });
            case 10:
                return logic<SZ>(read<SZ>(mode));
        }
        illegal();
    }
    void group4(uint32_t op) {
        const uint32_t mode = op & 0x3f, reg = op & 7;
        if ((op & 0x1c0) == 0x1c0) {  // LEA
            if (mode < 16 || (mode >> 3) == 3 || (mode >> 3) == 4) return illegal();
            s.a[(op >> 9) & 7] = ea<4>(mode);
            return;
        }
        if ((op & 0x1c0) == 0x180) {  // CHK
            const int32_t bound = (int16_t)read<2>(mode), v = (int16_t)s.d[(op >> 9) & 7];
            s.n = (uint32_t)v;
            s.z = (uint32_t)v & 0xffff;
            s.v = s.c = 0;
            if (v < 0 || v > bound) s.halt(Stop::Chk);
            return;
        }
        if (op & 0x100) return illegal();
        if ((op & 0xc0) != 0xc0 && ((op & 0xf00) < 0x800 || (op & 0xf00) == 0xa00)) {
            switch ((op >> 6) & 3) {
                case 0:
                    return unary<1>(op);
                case 1:
                    return unary<2>(op);
                case 2:
                    return unary<4>(op);
            }
        }
        switch ((op >> 6) & 0x3f) {
            case 0x03:  // MOVE from SR
                return write<2>(mode, (uint32_t)s.system << 8 | s.ccr());
            case 0x0b:  // MOVE from CCR, which a 68000 has not, but a player
                return write<2>(mode, s.ccr());
            case 0x13:  // MOVE to CCR
                return s.ccr(read<2>(mode));
            case 0x1b:  // MOVE to SR
                return s.halt(Stop::Privilege);
            case 0x20:  // NBCD
                return modify<1>(mode, [&](uint32_t v) { return sbcd(v, 0); });
            case 0x21:
                if (mode < 8) {  // SWAP
                    logic<4>(s.d[reg] = (s.d[reg] << 16) | (s.d[reg] >> 16));
                    return;
                }
                if (mode < 16 || (mode >> 3) == 3 || (mode >> 3) == 4) return illegal();
                return push32(ea<4>(mode));  // PEA
            case 0x22:
                if (mode < 8) {  // EXT.W
                    const uint32_t v = sext8(s.d[reg]) & 0xffff;
                    setD<2>(reg, v);
                    return logic<2>(v);
                }
                return movem<2>(op);
            case 0x23:
                if (mode < 8) return logic<4>(s.d[reg] = sext16(s.d[reg]));  // EXT.L
                return movem<4>(op);
            case 0x2b:  // TAS
                if (op == 0x4afc) return illegal();
                return modify<1>(mode, [&](uint32_t v) { return logic<1>(v), v | 0x80; });
            case 0x32:
                return movem<2>(op);
            case 0x33:
                return movem<4>(op);
            case 0x39:
                break;
            case 0x3a: {  // JSR
                if (mode < 16 || (mode >> 3) == 3 || (mode >> 3) == 4) return illegal();
                const uint32_t to = ea<4>(mode), back = s.pc;
                jump(to);
                if (s.stop == Stop::None) push32(back);
                return;
            }
            case 0x3b:  // JMP
                if (mode < 16 || (mode >> 3) == 3 || (mode >> 3) == 4) return illegal();
                return jump(ea<4>(mode));
            default:
                return illegal();
        }
        switch (mode >> 3) {
            case 0:
            case 1:
                s.trap = op & 15;
                return s.halt(Stop::Trap);
            case 2: {  // LINK
                const uint32_t by = sext16(fetch());
                push32(uint32_t(s.a[reg]));
                s.a[reg] = s.a[7];
                s.a[7] += by;
                return;
            }
            case 3: {  // UNLK
                const uint32_t at = s.a[reg];
                s.a[7] = at + 4;
                s.a[reg] = load<4>(at);
                return;
            }
            case 6:
                switch (reg) {
                    case 1:  // NOP
                        return;
                    case 0:
                    case 2:
                    case 3:
                        return s.halt(Stop::Privilege);
                    case 5:
                        return jump(pop32());
                    case 6:
                        if (s.v >> 31) s.halt(Stop::TrapV);
                        return;
                    case 7: {
                        const uint32_t f = load<2>(s.a[7]);
                        s.a[7] += 2;
                        s.ccr(f);
                        return jump(pop32());
                    }
                }
                return illegal();
            case 4:
            case 5:
                return s.halt(Stop::Privilege);  // MOVE USP
        }
        illegal();
    }
    template <int SZ>
    void quick(uint32_t op) {
        const uint32_t mode = op & 0x3f;
        uint32_t by = (op >> 9) & 7;
        if (by == 0) by = 8;
        if ((mode >> 3) == 1) {  // whole register, no flags
            if (SZ == 1) return illegal();
            s.a[mode & 7] += (op & 0x100) ? 0 - by : by;
            return;
        }
        if (op & 0x100) {
            modify<SZ>(mode, [&](uint32_t v) { return sub<SZ>(by, v); });
        } else {
            modify<SZ>(mode, [&](uint32_t v) { return add<SZ>(by, v); });
        }
    }
    void group5(uint32_t op) {
        switch ((op >> 6) & 3) {
            case 0:
                return quick<1>(op);
            case 1:
                return quick<2>(op);
            case 2:
                return quick<4>(op);
        }
        const bool yes = condition((op >> 8) & 15);
        if ((op & 0x38) == 8) {  // DBcc
            const uint32_t base = s.pc, by = sext16(fetch());
            if (yes) return;
            const uint32_t v = (s.d[op & 7] - 1) & 0xffff;
            // The counter is written after the jump is found to be possible.
            if (v != 0xffff) jump(base + by);
            if (s.stop == Stop::None) setD<2>(op & 7, v);
            return;
        }
        modify<1>(op & 0x3f, [&](uint32_t) { return yes ? 0xff : 0; });
    }
    void branch(uint32_t op) {
        const uint32_t base = s.pc;
        uint32_t by = sext8(op);
        if (by == 0) by = sext16(fetch());
        const uint32_t cc = (op >> 8) & 15;
        if (cc == 1) {
            const uint32_t back = s.pc;
            jump(base + by);
            if (s.stop == Stop::None) push32(back);
        } else if (condition(cc)) {
            jump(base + by);
        }
    }
    void divide(uint32_t op) {
        const uint32_t reg = (op >> 9) & 7, by = read<2>(op & 0x3f), v = s.d[reg];
        s.c = 0;
        if (s.stop != Stop::None) return;
        if (by == 0) return s.halt(Stop::ZeroDivide);
        uint32_t q, r;
        bool over;
        if (op & 0x100) {
            const int32_t sby = (int16_t)by;
            const uint32_t uv = (int32_t)v < 0 ? 0 - v : v, uby = sby < 0 ? 0 - (uint32_t)sby : sby;
            q = uv / uby;
            r = uv % uby;
            const bool negative = ((int32_t)v < 0) != (sby < 0);
            over = q > (negative ? 0x8000u : 0x7fffu);
            if (negative) q = 0 - q;
            if ((int32_t)v < 0) r = 0 - r;
        } else {
            q = v / by;
            r = v % by;
            over = q > 0xffff;
        }
        if (over) {  // N and Z are officially undefined
            s.v = s.n = 0x80000000;
            s.z = 1;
            return;
        }
        s.v = 0;
        s.n = s.z = q << 16;
        s.d[reg] = (r << 16) | (q & 0xffff);
    }
    void multiply(uint32_t op) {
        const uint32_t reg = (op >> 9) & 7, by = read<2>(op & 0x3f);
        if (s.stop != Stop::None) return;
        const uint32_t r = (op & 0x100) ? sext16(s.d[reg]) * sext16(by) : (s.d[reg] & 0xffff) * by;
        logic<4>(s.d[reg] = r);
    }
    // -(Ay),-(Ax) or Dy,Dx
    template <int SZ, typename F>
    void extended(uint32_t op, F&& f) {
        const uint32_t rx = (op >> 9) & 7, ry = op & 7;
        if (op & 8) {
            const uint32_t src = load<SZ>(ea<SZ>(0x20 | ry));
            const uint32_t at = ea<SZ>(0x20 | rx);
            const uint32_t dst = load<SZ>(at);
            if (s.stop != Stop::None) return;
            store<SZ>(at, f(src, dst));
        } else {
            setD<SZ>(rx, f(s.d[ry] & c_mask<SZ>, s.d[rx] & c_mask<SZ>));
        }
    }
    template <int SZ>
    void orAnd(uint32_t op, bool isAnd) {
        const uint32_t reg = (op >> 9) & 7, mode = op & 0x3f;
        if (op & 0x100) {
            const uint32_t src = s.d[reg] & c_mask<SZ>;
            modify<SZ>(mode, [&](uint32_t v) { return logic<SZ>(v = isAnd ? v & src : v | src), v; });
        } else {
            const uint32_t src = read<SZ>(mode), dst = s.d[reg] & c_mask<SZ>;
            const uint32_t v = isAnd ? dst & src : dst | src;
            logic<SZ>(v);
            setD<SZ>(reg, v);
        }
    }
    void group8C(uint32_t op) {
        const bool isAnd = op & 0x4000;
        const uint32_t size = (op >> 6) & 3;
        if (size == 3) return isAnd ? multiply(op) : divide(op);
        if ((op & 0x130) == 0x100) {
            if (size == 0) {
                if (isAnd) return extended<1>(op, [&](uint32_t a, uint32_t b) { return abcd(a, b); });
                return extended<1>(op, [&](uint32_t a, uint32_t b) { return sbcd(a, b); });
            }
            if (!isAnd) return illegal();
            uint32_t *x = &s.d[(op >> 9) & 7], *y = &s.d[op & 7];
            switch ((op >> 3) & 0x1f) {
                case 0x08:
                    break;
                case 0x09:
                    x += 8;
                    y += 8;
                    break;
                case 0x11:
                    y += 8;
                    break;
                default:
                    return illegal();
            }
            const uint32_t t = *x;
            *x = *y;
            *y = t;
            return;
        }
        switch (size) {
            case 0:
                return orAnd<1>(op, isAnd);
            case 1:
                return orAnd<2>(op, isAnd);
            case 2:
                return orAnd<4>(op, isAnd);
        }
    }
    template <int SZ>
    void addSub(uint32_t op, bool isAdd) {
        const uint32_t reg = (op >> 9) & 7, mode = op & 0x3f;
        if (op & 0x100) {
            if (mode < 16) {
                if (isAdd) return extended<SZ>(op, [&](uint32_t a, uint32_t b) { return addx<SZ>(a, b); });
                return extended<SZ>(op, [&](uint32_t a, uint32_t b) { return subx<SZ>(a, b); });
            }
            const uint32_t src = s.d[reg] & c_mask<SZ>;
            modify<SZ>(mode, [&](uint32_t v) { return isAdd ? add<SZ>(src, v) : sub<SZ>(src, v); });
        } else {
            const uint32_t src = read<SZ>(mode), dst = s.d[reg] & c_mask<SZ>;
            if (s.stop != Stop::None) return;
            setD<SZ>(reg, isAdd ? add<SZ>(src, dst) : sub<SZ>(src, dst));
        }
    }
    void group9D(uint32_t op) {
        const bool isAdd = op & 0x4000;
        switch ((op >> 6) & 3) {
            case 0:
                return addSub<1>(op, isAdd);
            case 1:
                return addSub<2>(op, isAdd);
            case 2:
                return addSub<4>(op, isAdd);
        }
        const uint32_t src = (op & 0x100) ? read<4>(op & 0x3f) : sext16(read<2>(op & 0x3f));
        uint32_t& a = s.a[(op >> 9) & 7];
        a = isAdd ? a + src : a - src;
    }
    template <int SZ>
    void cmpEor(uint32_t op) {
        const uint32_t reg = (op >> 9) & 7, mode = op & 0x3f;
        if (!(op & 0x100)) {
            const uint32_t src = read<SZ>(mode);
            cmp<SZ>(src, s.d[reg] & c_mask<SZ>);
        } else if ((mode >> 3) == 1) {  // CMPM
            const uint32_t src = load<SZ>(ea<SZ>(0x18 | (op & 7)));
            const uint32_t dst = load<SZ>(ea<SZ>(0x18 | reg));
            cmp<SZ>(src, dst);
        } else {
            const uint32_t src = s.d[reg] & c_mask<SZ>;
            modify<SZ>(mode, [&](uint32_t v) { return logic<SZ>(v ^= src), v; });
        }
    }
    void groupB(uint32_t op) {
        switch ((op >> 6) & 3) {
            case 0:
                return cmpEor<1>(op);
            case 1:
                return cmpEor<2>(op);
            case 2:
                return cmpEor<4>(op);
        }
        const uint32_t src = (op & 0x100) ? read<4>(op & 0x3f) : sext16(read<2>(op & 0x3f));
        cmp<4>(src, s.a[(op >> 9) & 7]);
    }
    void groupE(uint32_t op) {
        const bool left = op & 0x100;
        const uint32_t size = (op >> 6) & 3, reg = op & 7;
        if (size == 3) {  // one bit, in memory
            if (op & 0x800) return illegal();
            return modify<2>(op & 0x3f, [&](uint32_t v) { return shift<2>((op >> 9) & 3, left, v, 1); });
        }
        uint32_t count = (op >> 9) & 7;
        count = (op & 0x20) ? s.d[count] & 63 : count ? count : 8;
        const uint32_t kind = (op >> 3) & 3;
        switch (size) {
            case 0:
                return setD<1>(reg, shift<1>(kind, left, s.d[reg] & 0xff, count));
            case 1:
                return setD<2>(reg, shift<2>(kind, left, s.d[reg] & 0xffff, count));
            case 2:
                s.d[reg] = shift<4>(kind, left, s.d[reg], count);
        }
    }

    void step() {
        s.at = s.pc;
        const uint32_t op = fetch();
        s.op = op;
        switch (op >> 12) {
            case 0:
                return group0(op);
            case 1:
                return move<1>(op);
            case 2:
                return move<4>(op);
            case 3:
                return move<2>(op);
            case 4:
                return group4(op);
            case 5:
                return group5(op);
            case 6:
                return branch(op);
            case 7:
                if (op & 0x100) return illegal();
                logic<4>(s.d[(op >> 9) & 7] = sext8(op));
                return;
            case 8:
            case 12:
                return group8C(op);
            case 9:
            case 13:
                return group9D(op);
            case 10:
                return s.halt(Stop::LineA);
            case 11:
                return groupB(op);
            case 14:
                return groupE(op);
            case 15:
                return s.halt(Stop::LineF);
        }
    }
};

}  // namespace

template <typename Bus>
Stop run(State& s, int32_t count) {
    Core<Bus> core{s};
    s.stop = Stop::None;
    s.left = count;
    s.unused = 0;
    while (s.left > 0) {
        s.left--;
        core.step();
    }
    return s.stop == Stop::None ? Stop::Budget : s.stop;
}

template Stop run<GuestBus>(State&, int32_t);
uint32_t GuestBus::low, GuestBus::size, GuestBus::vector;
uint8_t GuestBus::written[GuestBus::c_blocks];
#ifdef M68K_HOST
uint8_t* GuestBus::base;
bool GuestBus::guardUsed;
template Stop run<FlatBus>(State&, int32_t);
uint8_t FlatBus::memory[1 << 24];
#endif

}  // namespace m68k
