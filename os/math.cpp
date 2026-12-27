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
// The math module that every player has in its ROM, which programs call with TRAP #15: arithmetic
// with floating point and long numbers, and the way between those and text. What each function does is
// in chapter 6 of the OS-9 technical manual.

#include "os/real.hh"
#include "os/system.hh"
#include "os/text.hh"

namespace cdi {

#ifndef MATH_BY_ORDER
bool System::math(uint32_t) { return false; }
#else

namespace {

// In the order of the manual's tables.
enum class Function : uint8_t {
    None,
    LMul, UMul, LDiv, LMod, UDiv, UMod,
    FAdd, FInc, FSub, FDec, FMul, FDiv, FCmp, FNeg,
    DAdd, DInc, DSub, DDec, DMul, DDiv, DCmp, DNeg,
    AtoN, AtoL, AtoU, AtoF, AtoD,
    LtoA, UtoA, FtoA, DtoA,
    LtoF, LtoD, UtoF, UtoD, FtoL, DtoL, FtoU, DtoU, FtoD, DtoF, FTrn, DTrn, FInt, DInt, DNrm,
    Sin, Cos, Tan, Asn, Acs, Atn, Log, Log10, Sqrt, Exp, Power,
};

// Which number behind the TRAP is which function is not in the manual, and not known yet. So a
// program that calls one stops with that number and the registers, and nothing of this is in the
// loader. For the test: a made-up numbering.
constexpr Function known(uint32_t number) { return number <= uint32_t(Function::Power) ? Function(number) : Function::None; }

}  // namespace

// A number in the program's memory.
struct Number {
    bool negative, floating;  // with a point or an exponent
    bool large;               // more than 32 bits before both
    uint32_t whole;
    Real real;
    Real::Trouble trouble;
};

// Reads the number at a0, which is behind it then.
uint16_t System::number(bool sign, bool point, Number& n) {
    uint32_t at = m_cpu.a[0];
    const auto next = [&]() { return range(at, 1) ? Guest::get8(at) : 0; };
    const auto digit = [&]() { return next() >= '0' && next() <= '9'; };
    n = {};
    if (sign && (next() == '-' || next() == '+')) n.negative = next() == '-', at++;
    if (!digit() && !(point && next() == '.')) return error::NoNumber;
    uint64_t digits = 0;
    int exponent = 0;
    const auto take = [&](int behind) {
        for (; digit(); at++) {
            if (digits < 1000000000000000000) {
                digits = digits * 10 + (next() - '0');
                exponent -= behind;
            } else {
                exponent += 1 - behind;
            }
        }
    };
    take(0);
    n.whole = digits;
    n.large = digits >> 32 || exponent;
    if (point && next() == '.') {
        n.floating = true;
        at++;
        take(1);
    }
    if (point && (next() | 32) == 'e') {
        n.floating = true;
        at++;
        const bool down = next() == '-';
        if (down || next() == '+') at++;
        if (!digit()) return error::BadFormat;
        int e = 0;
        for (; digit(); at++) e = e < 10000 ? e * 10 + (next() - '0') : e;
        exponent += down ? -e : e;
    }
    if (point) n.real = Real::decimal(n.negative, digits, exponent, &n.trouble);
    m_cpu.a[0] = at;
    return 0;
}

// Does the function if it is known, and leaves the flags as the manual has them. Where that says
// they are undefined, they go by the result.
bool System::math(uint32_t code) {
    auto& d = m_cpu.d;
    const Function f = known(code);
    Error e = 0;
    bool overflow = false, carry = false;
    Real::Trouble trouble = Real::Fine;
    const auto x = [&]() { return Real::from(d[0], d[1]); };
    const auto y = [&]() { return Real::from(d[2], d[3]); };
    const auto flags = [&](uint32_t n, uint32_t z) { m_cpu.n = n, m_cpu.z = z; };
    const auto putReal = [&](Real r) {
        d[0] = r.high();
        d[1] = r.low();
        flags(d[0], !r.zero());
    };
    const auto putFloat = [&](Real r) {
        Real::Trouble second;
        d[0] = r.toFloat(&second);
        if (second) trouble = second;
        flags(d[0], d[0]);
    };
    const auto putLong = [&](uint32_t v) { flags(d[0] = v, v); };
    const auto putText = [&](const char* text) {
        uint32_t at = m_cpu.a[0];
        do {
            if (!range(at, 1)) break;
            Guest::put8(at++, *text);
        } while (*text++);
    };
    const auto putDigits = [&](uint32_t v) {
        char text[11] = {};
        for (int i = 10; i--; v /= 10) text[i] = '0' + v % 10;
        putText(text);
    };
    const auto toText = [&](Real r) {
        char text[20];
        const int point = r.text(text, d[2] & 0xffff, d[2] >> 16);
        putText(text);
        flags(r.high(), !r.zero());
        d[0] = point;
    };
    const auto toLong = [&](Real r, bool sign) {
        uint32_t v;
        int32_t s;
        overflow = !(sign ? r.toInt(s) : r.toUnsigned(v));
        // Too large ones become the largest there are, as they do for a division by zero.
        if (sign) v = overflow ? 0x7fffffff + (r.negative() ? 1 : 0) : s;
        if (!sign && overflow) v = r.negative() ? 0 : 0xffffffff;
        putLong(v);
    };
    const auto fail = [&]() { e = error::IllegalArgument; };

    switch (f) {
        case Function::None:
            return false;

        case Function::LMul: {
            const int64_t r = int64_t(int32_t(d[0])) * int32_t(d[1]);
            overflow = r != int32_t(r);
            putLong(r);
            m_cpu.n = r >> 32;
            break;
        }
        case Function::UMul: {
            const uint64_t r = uint64_t(d[0]) * d[1];
            overflow = r >> 32;
            putLong(r);
            break;
        }
        case Function::LDiv:
        case Function::LMod: {
            const int32_t a = d[0], b = d[1];
            const bool divide = f == Function::LDiv;
            overflow = b == 0;
            if (b == 0) {
                putLong(!divide ? 0 : a < 0 ? 0x80000000 : 0x7fffffff);
            } else if (b == -1) {
                putLong(divide ? 0u - d[0] : 0);
            } else {
                putLong(divide ? a / b : a % b);
            }
            break;
        }
        case Function::UDiv:
        case Function::UMod: {
            const uint32_t a = d[0], b = d[1];
            const bool divide = f == Function::UDiv;
            overflow = b == 0;
            putLong(b == 0 ? divide ? 0xffffffff : 0 : divide ? a / b : a % b);
            break;
        }

        case Function::FAdd:
        case Function::FSub:
        case Function::FMul:
        case Function::FDiv: {
            const Real a = Real::fromFloat(d[0]), b = Real::fromFloat(d[1]);
            carry = f == Function::FDiv && b.zero();
            if (carry) trouble = Real::Overflow;
            putFloat(f == Function::FAdd ? a + b : f == Function::FSub ? a - b : f == Function::FMul ? a * b : a / b);
            break;
        }
        case Function::FInc:
            putFloat(Real::fromFloat(d[0]) + Real(1.0));
            break;
        case Function::FDec:
            putFloat(Real::fromFloat(d[0]) - Real(1.0));
            break;
        case Function::FNeg:
            putFloat(-Real::fromFloat(d[0]));
            break;
        case Function::FCmp:
        case Function::DCmp: {
            const int order = f == Function::FCmp ? Real::compare(Real::fromFloat(d[0]), Real::fromFloat(d[1])) : Real::compare(x(), y());
            flags(order, order);
            break;
        }
        case Function::DAdd:
            putReal(Real::add(x(), y(), &trouble));
            break;
        case Function::DSub:
            putReal(Real::add(x(), -y(), &trouble));
            break;
        case Function::DMul:
            putReal(Real::multiply(x(), y(), &trouble));
            break;
        case Function::DDiv:
            carry = y().zero();
            putReal(Real::divide(x(), y(), &trouble));
            break;
        case Function::DInc:
            putReal(x() + Real(1.0));
            break;
        case Function::DDec:
            putReal(x() - Real(1.0));
            break;
        case Function::DNeg:
            putReal(-x());
            break;

        case Function::AtoN:
        case Function::AtoL:
        case Function::AtoU:
        case Function::AtoF:
        case Function::AtoD: {
            Number n;
            const bool longs = f == Function::AtoL || f == Function::AtoU;
            e = number(f != Function::AtoU, !longs, n);
            if (e) break;
            const uint32_t limit = f == Function::AtoU || (f == Function::AtoN && !n.negative) ? 0xffffffff : 0x7fffffff + (n.negative ? 1 : 0);
            const bool large = n.large || n.whole > limit;
            if (longs || (f == Function::AtoN && !n.floating && !large)) {
                overflow = large;
                putLong(large ? limit : n.negative ? 0u - n.whole : n.whole);
                if (f == Function::AtoN) m_cpu.n = n.negative ? 0x80000000 : 0;
                break;
            }
            // The manual names d0 and d1 for a single number too.
            if (f == Function::AtoF) n.real = Real::fromFloat(n.real.toFloat(&n.trouble));
            putReal(n.real);
            overflow = f == Function::AtoN || n.trouble;
            break;
        }
        case Function::LtoA: {
            const int32_t v = d[0];
            putDigits(v < 0 ? 0u - d[0] : d[0]);
            flags(v, v);
            break;
        }
        case Function::UtoA:
            putDigits(d[0]);
            flags(0, d[0]);
            break;
        case Function::FtoA:
            toText(Real::fromFloat(d[0]));
            break;
        case Function::DtoA:
            toText(x());
            break;

        case Function::LtoF:
            putFloat(Real::fromInt(d[0]));
            break;
        case Function::LtoD:
            putReal(Real::fromInt(d[0]));
            break;
        case Function::UtoF:
            putFloat(Real::fromUnsigned(d[0]));
            break;
        case Function::UtoD:
            putReal(Real::fromUnsigned(d[0]));
            break;
        case Function::FtoL:
        case Function::FtoU:
            toLong(Real::fromFloat(d[0]), f == Function::FtoL);
            break;
        case Function::DtoL:
        case Function::DtoU:
            toLong(x(), f == Function::DtoL);
            break;
        case Function::FtoD:
            putReal(Real::fromFloat(d[0]));
            break;
        case Function::DtoF:
            putFloat(x());
            break;
        case Function::FTrn:
        case Function::FInt:
            putFloat(Real::fromFloat(d[0]).whole(f == Function::FInt));
            break;
        case Function::DInt:
            putReal(x().whole(true));
            break;
        case Function::DTrn: {
            const Real whole = x().whole(false), rest = x() - whole;
            putReal(whole);
            d[2] = rest.high();
            d[3] = rest.low();
            break;
        }
        case Function::DNrm:
            // The manual doesn't say what the exponent counts from. Here: the number times two to its power.
            putReal(Real::make(false, int32_t(d[2]) > 5000 ? 5000 : int32_t(d[2]) < -5000 ? -5000 : int32_t(d[2]), uint64_t(d[0]) << 32 | d[1], &trouble));
            break;

        // These get a precision too. They are as good as they can be, whatever that is.
        case Function::Sin:
            putReal(Real::sine(x()));
            break;
        case Function::Cos:
            putReal(Real::cosine(x()));
            break;
        case Function::Tan:
            putReal(Real::tangent(x()));
            break;
        case Function::Asn:
        case Function::Acs:
            if (Real(1.0) < x().absolute()) {
                fail();
            } else {
                putReal(f == Function::Asn ? Real::arcSine(x()) : Real::arcCosine(x()));
            }
            break;
        case Function::Atn:
            putReal(Real::arcTangent(x()));
            break;
        case Function::Log:
        case Function::Log10:
            if (x().zero() || x().negative()) {
                fail();
            } else {
                putReal(f == Function::Log ? Real::logarithm(x()) : Real::logarithm(x()) * Real(0.43429448190325182));
            }
            break;
        case Function::Sqrt:
            if (x().negative()) {
                fail();
            } else {
                putReal(Real::squareRoot(x()));
            }
            break;
        case Function::Exp:
            putReal(Real::exponential(x()));
            break;
        case Function::Power: {
            bool possible;
            const Real r = Real::power(x(), y(), possible);
            if (possible) {
                putReal(r);
            } else {
                fail();
            }
            break;
        }
    }
    if (e) d[1] = (d[1] & 0xffff0000) | e;
    m_cpu.v = overflow || trouble ? 0x80000000 : 0;
    m_cpu.c = carry || e;
    if (trouble) {
        // A player ends the program then, if it has no routine for that (F$STrap).
        if (m_mathNotes++ < 8) note(Line<96>().text("math function ").hex(code).text(" at ").hex(m_cpu.at).text(": the result is too ").text(trouble == Real::Overflow ? "large" : "small").c_str());
    }
    return true;
}

#endif

}  // namespace cdi
