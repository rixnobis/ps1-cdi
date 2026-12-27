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

// Floating point numbers of 64 bits without a floating point unit, as the math module of OS-9 has
// them: a result is rounded to the nearest one, the numbers below the smallest normal one are
// zero, and there is no negative zero.

#pragma once

#include <stdint.h>

namespace cdi {

class Real {
  public:
    // What an operation could not hold. The result is zero or infinity then.
    enum Trouble : uint8_t { Fine, Underflow, Overflow };

    constexpr Real() = default;
    constexpr Real(double v) : m_bits(__builtin_bit_cast(uint64_t, v)) {}  // only for constants
    static constexpr Real from(uint64_t bits) {
        Real r;
        r.m_bits = bits & c_exponent ? bits : 0;
        return r;
    }
    static Real from(uint32_t high, uint32_t low) { return from(uint64_t(high) << 32 | low); }
    static Real fromFloat(uint32_t bits);
    static Real fromInt(int32_t v);
    static Real fromUnsigned(uint32_t v);
    // mantissa * 2^exponent, with a sign.
    static Real make(bool negative, int exponent, uint64_t mantissa, Trouble* = nullptr);

    uint64_t bits() const { return m_bits; }
    uint32_t high() const { return m_bits >> 32; }
    uint32_t low() const { return m_bits; }
    uint32_t toFloat(Trouble* = nullptr) const;
    bool negative() const { return m_bits >> 63; }
    bool zero() const { return m_bits == 0; }
    // This is mantissa() * 2^exponent(), without the sign. The mantissa of a zero is zero.
    uint64_t mantissa() const { return zero() ? 0 : (m_bits & (c_one - 1)) | c_one; }
    int exponent() const { return int(high() >> 20 & 0x7ff) - 1075; }

    static Real add(Real, Real, Trouble* = nullptr);
    static Real multiply(Real, Real, Trouble* = nullptr);
    static Real divide(Real, Real, Trouble* = nullptr);
    static int compare(Real, Real);
    Real operator-() const { return zero() ? *this : from(m_bits ^ c_sign); }
    Real operator+(Real o) const { return add(*this, o); }
    Real operator-(Real o) const { return add(*this, -o); }
    Real operator*(Real o) const { return multiply(*this, o); }
    Real operator/(Real o) const { return divide(*this, o); }
    bool operator<(Real o) const { return compare(*this, o) < 0; }
    bool operator==(Real o) const { return m_bits == o.m_bits; }
    Real absolute() const { return from(m_bits & ~c_sign); }

    // The part before the point, without the rest or rounded, to an even number when it is in the middle.
    Real whole(bool round) const;
    // Without the part behind the point. False when it doesn't fit.
    bool toInt(int32_t&) const;
    bool toUnsigned(uint32_t&) const;

    // The arguments have to be ones that these have a result for.
    static Real squareRoot(Real);
    static Real sine(Real);
    static Real cosine(Real);
    static Real tangent(Real);
    static Real arcTangent(Real);
    static Real arcSine(Real);
    static Real arcCosine(Real);
    static Real exponential(Real);
    static Real logarithm(Real);
    static Real power(Real, Real, bool& possible);

    // digits * 10^exponent
    static Real decimal(bool negative, uint64_t digits, int exponent, Trouble* = nullptr);
    // Writes the first digits of the number, 0.DDDD * 10^(the result), at most `count` and at most `behind`
    // behind the point, and a zero.
    int text(char* out, int count, int behind) const;

  private:
    static constexpr uint64_t c_sign = 1ull << 63, c_exponent = 0x7ffull << 52, c_one = 1ull << 52;
    static int quadrant(Real, Real& rest);
    static Real sineOf(Real), cosineOf(Real);

    uint64_t m_bits = 0;
};

// A number that a program has as text.
struct Number {
    bool negative, floating;  // with a point or an exponent
    bool large;               // more than 32 bits before both
    uint32_t whole;
    Real real;
    Real::Trouble trouble;
};

}  // namespace cdi
