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
#include "os/real.hh"

namespace cdi {

namespace {

// Shifts by a number that isn't known before, without help from a library.
uint64_t left(uint64_t v, unsigned n) {
    const uint32_t high = v >> 32, low = v;
    if (n >= 32) return uint64_t(n < 64 ? low << (n - 32) : 0) << 32;
    if (n == 0) return v;
    return uint64_t(high << n | low >> (32 - n)) << 32 | low << n;
}

uint64_t right(uint64_t v, unsigned n) {
    const uint32_t high = v >> 32, low = v;
    if (n >= 32) return n < 64 ? high >> (n - 32) : 0;
    if (n == 0) return v;
    return uint64_t(high >> n) << 32 | (low >> n | high << (32 - n));
}

// The lowest bit of the result is set too when anything fell out.
uint64_t rightSticky(uint64_t v, unsigned n) {
    if (n == 0) return v;
    if (n >= 64) return v != 0;
    return right(v, n) | (left(v, 64 - n) != 0);
}

// The upper half of the product, and whether there is anything in the lower one.
uint64_t product(uint64_t a, uint64_t b, uint64_t& low) {
    const uint32_t ah = a >> 32, al = a, bh = b >> 32, bl = b;
    const uint64_t ll = uint64_t(al) * bl, lh = uint64_t(al) * bh, hl = uint64_t(ah) * bl, hh = uint64_t(ah) * bh;
    const uint64_t middle = (ll >> 32) + uint32_t(lh) + uint32_t(hl);
    low = middle << 32 | uint32_t(ll);
    return hh + (lh >> 32) + (hl >> 32) + (middle >> 32);
}

int normalize(uint64_t& m) {
    int n = 0;
    while (!(m >> 32)) m <<= 32, n += 32;
    while (!(m >> 63)) m <<= 1, n++;
    return n;
}

// More precise than a Real, for the way between those and decimal numbers: mantissa * 2^exponent.
struct Wide {
    uint64_t mantissa;
    int exponent;
    void multiply(const Wide& o) {
        uint64_t low;
        mantissa = product(mantissa, o.mantissa, low);
        exponent += o.exponent + 64;
        if (!(mantissa >> 63)) {
            mantissa = mantissa << 1 | low >> 63;
            low <<= 1;
            exponent--;
        }
        if (low >> 63 && ++mantissa == 0) {
            mantissa = 1ull << 63;
            exponent++;
        }
    }
};

Wide powerOfTen(int n) {
    // Up to 10^27 all of it fits, and the reciprocals are the nearest ones.
    static constexpr Wide c_ten = {0xa000000000000000, -60}, c_tenth = {0xcccccccccccccccd, -67};
    static constexpr Wide c_ten16 = {0x8e1bc9bf04000000, -10}, c_tenth16 = {0xe69594bec44de15b, -117};
    static constexpr Wide c_ten64 = {0xc2781f49ffcfa6d5, 149}, c_tenth64 = {0xa87fea27a539e9a5, -276};
    const bool down = n < 0;
    unsigned left = down ? -n : n;
    Wide r = {1ull << 63, -63};
    for (; left >= 64; left -= 64) r.multiply(down ? c_tenth64 : c_ten64);
    for (; left >= 16; left -= 16) r.multiply(down ? c_tenth16 : c_ten16);
    if (down) {
        for (; left; left--) r.multiply(c_tenth);
    } else {
        for (; left; left--) r.multiply(c_ten);
    }
    return r;
}

constexpr Real c_halfPi = 1.5707963267948966, c_halfPiRest = 6.123233995736766e-17;
constexpr Real c_ln2High = 6.93147180369123816490e-01, c_ln2Low = 1.90821492927058770002e-10;

// a[0] + x * (a[1] + x * ...)
Real series(Real x, const Real* a, int count) {
    Real r = a[--count];
    while (count--) r = r * x + a[count];
    return r;
}

}  // namespace

Real Real::make(bool negative, int exponent, uint64_t m, Trouble* trouble) {
    if (trouble) *trouble = Fine;
    if (!m) return {};
    exponent += 1086 - normalize(m);
    // Now it is m / 2^63 * 2^(exponent - 1023). 11 bits go.
    const uint32_t rest = m & 0x7ff;
    m >>= 11;
    if (rest > 0x400 || (rest == 0x400 && (m & 1))) {
        if (++m >> 53) {
            m >>= 1;
            exponent++;
        }
    }
    const uint64_t sign = negative ? c_sign : 0;
    Real r;
    if (exponent <= 0) {
        if (trouble) *trouble = Underflow;
    } else if (exponent >= 0x7ff) {
        if (trouble) *trouble = Overflow;
        r.m_bits = sign | c_exponent;
    } else {
        r.m_bits = sign | uint64_t(exponent) << 52 | (m & (c_one - 1));
    }
    return r;
}

Real Real::add(Real a, Real b, Trouble* trouble) {
    if (trouble) *trouble = Fine;
    if (b.zero()) return a;
    if (a.zero()) return b;
    if ((a.m_bits << 1) < (b.m_bits << 1)) {
        const Real t = a;
        a = b;
        b = t;
    }
    uint64_t x = a.mantissa() << 10, y = rightSticky(b.mantissa() << 10, a.exponent() - b.exponent());
    return make(a.negative(), a.exponent() - 10, a.negative() == b.negative() ? x + y : x - y, trouble);
}

Real Real::multiply(Real a, Real b, Trouble* trouble) {
    uint64_t low, high = product(a.mantissa() << 11, b.mantissa() << 11, low);
    return make(a.negative() != b.negative(), a.exponent() + b.exponent() + 42, high | (low != 0), trouble);
}

Real Real::divide(Real a, Real b, Trouble* trouble) {
    if (trouble) *trouble = Fine;
    const bool negative = a.negative() != b.negative();
    if (b.zero()) {
        if (trouble) *trouble = Overflow;
        return from((negative ? c_sign : 0) | c_exponent);
    }
    if (a.zero()) return a;
    uint64_t rest = a.mantissa(), quotient = 0;
    const uint64_t by = b.mantissa();
    for (int i = 0; i < 57; i++) {
        quotient <<= 1;
        if (rest >= by) {
            rest -= by;
            quotient |= 1;
        }
        rest <<= 1;
    }
    return make(negative, a.exponent() - b.exponent() - 56, quotient | (rest != 0), trouble);
}

int Real::compare(Real a, Real b) {
    if (a.m_bits == b.m_bits) return 0;
    if (a.negative() != b.negative()) return a.negative() ? -1 : 1;
    return (a.m_bits < b.m_bits) != a.negative() ? -1 : 1;
}

Real Real::fromInt(int32_t v) { return make(v < 0, 0, v < 0 ? 0u - uint32_t(v) : v); }
Real Real::fromUnsigned(uint32_t v) { return make(false, 0, v); }

Real Real::fromFloat(uint32_t bits) {
    const uint32_t exponent = bits >> 23 & 255;
    if (!exponent) return {};
    if (exponent == 255) return from(uint64_t(bits & 0x80000000) << 32 | c_exponent);
    return make(bits >> 31, int(exponent) - 150, (bits & 0x7fffff) | 0x800000);
}

uint32_t Real::toFloat(Trouble* trouble) const {
    if (trouble) *trouble = Fine;
    if (zero()) return 0;
    int exponent = (high() >> 20 & 0x7ff) - 896;
    const uint32_t sign = high() & 0x80000000;
    // 29 bits go.
    uint32_t m = mantissa() >> 29;
    const uint32_t rest = low() & 0x1fffffff;
    if (rest > 0x10000000 || (rest == 0x10000000 && (m & 1))) {
        if (++m >> 24) {
            m >>= 1;
            exponent++;
        }
    }
    if (exponent <= 0) {
        if (trouble) *trouble = Underflow;
        return 0;
    }
    if (exponent >= 255) {
        if (trouble) *trouble = Overflow;
        return sign | 0x7f800000;
    }
    return sign | exponent << 23 | (m & 0x7fffff);
}

Real Real::whole(bool round) const {
    const int e = -exponent();
    if (zero() || e <= 0) return *this;
    if (e > 53) return {};
    uint64_t m = right(mantissa(), e);
    if (round) {
        const uint64_t rest = left(mantissa(), 64 - e), half = 1ull << 63;
        if (rest > half || (rest == half && (m & 1))) m++;
    }
    return make(negative(), 0, m);
}

bool Real::toUnsigned(uint32_t& v) const {
    const Real w = whole(false);
    v = 0;
    if (w.zero()) return true;
    if (w.negative() || w.exponent() > -21) return false;
    v = right(w.mantissa(), -w.exponent());
    return true;
}

bool Real::toInt(int32_t& v) const {
    uint32_t u;
    v = 0;
    if (!absolute().toUnsigned(u) || u > 0x7fffffff + (negative() ? 1u : 0u)) return false;
    v = negative() ? 0u - u : u;
    return true;
}

Real Real::squareRoot(Real x) {
    if (x.zero()) return x;
    uint64_t rest = x.mantissa(), sum = 0, root = 0;
    int e = x.exponent();
    if (e & 1) {
        rest <<= 1;
        e--;
    }
    rest <<= 1;
    for (uint64_t bit = 1ull << 53; bit; bit >>= 1) {
        const uint64_t t = sum + bit;
        if (t <= rest) {
            sum = t + bit;
            rest -= t;
            root |= bit;
        }
        rest <<= 1;
    }
    // One bit more than a mantissa has, and whether that was all.
    return make(false, e / 2 - 28, root << 1 | (rest != 0));
}

// How many quarters of a circle are in there, and what is left, an eighth of one at most.
int Real::quadrant(Real x, Real& rest) {
    // Half of pi in three pieces. With the first two a product with a number of up to 20 bits is exact.
    constexpr Real c_one = 1.57079632673412561417e+00, c_two = 6.07710050630396597660e-11, c_three = 2.02226624879595063154e-21;
    const Real n = (x * Real(0.6366197723675814)).whole(true);
    rest = x - n * c_one - n * c_two - n * c_three;
    // Of numbers that large nothing can be said anymore.
    if (Real(1e9) < x.absolute()) rest = {};
    int32_t count;
    return n.toInt(count) ? count & 3 : 0;
}

Real Real::sineOf(Real x) {
    static constexpr Real c[] = {1.0, -1.0 / 6, 1.0 / 120, -1.0 / 5040, 1.0 / 362880, -1.0 / 39916800, 1.0 / 6227020800, -1.0 / 1307674368000};
    // The first term by itself, as the rest is small then.
    const Real s = x * x;
    return x + x * s * series(s, c + 1, 7);
}

Real Real::cosineOf(Real x) {
    static constexpr Real c[] = {-0.5, 1.0 / 24, -1.0 / 720, 1.0 / 40320, -1.0 / 3628800, 1.0 / 479001600, -1.0 / 87178291200, 1.0 / 20922789888000};
    const Real s = x * x;
    return Real(1.0) + s * series(s, c, 8);
}

Real Real::sine(Real x) {
    Real r;
    const int q = quadrant(x, r);
    r = q & 1 ? cosineOf(r) : sineOf(r);
    return q & 2 ? -r : r;
}

Real Real::cosine(Real x) {
    Real r;
    const int q = quadrant(x, r) + 1;
    r = q & 1 ? cosineOf(r) : sineOf(r);
    return q & 2 ? -r : r;
}

Real Real::tangent(Real x) {
    Real r;
    const int q = quadrant(x, r);
    return q & 1 ? -cosineOf(r) / sineOf(r) : sineOf(r) / cosineOf(r);
}

Real Real::arcTangent(Real x) {
    if (x.negative()) return -arcTangent(-x);
    const bool over = Real(1.0) < x;
    if (over) x = Real(1.0) / x;
    // tan(pi / 12), and then the difference to an angle of pi / 6.
    const bool turned = Real(0.2679491924311227) < x;
    constexpr Real c_root = 1.7320508075688772;
    if (turned) x = (x * c_root - Real(1.0)) / (x + c_root);
    static constexpr Real c[] = {-1.0 / 3, 1.0 / 5, -1.0 / 7, 1.0 / 9, -1.0 / 11, 1.0 / 13, -1.0 / 15, 1.0 / 17, -1.0 / 19, 1.0 / 21, -1.0 / 23, 1.0 / 25, -1.0 / 27};
    const Real s = x * x;
    Real r = x + x * s * series(s, c, 13);
    if (turned) r = r + Real(0.5235987755982989);
    return over ? c_halfPi - (r - c_halfPiRest) : r;
}

Real Real::arcSine(Real x) {
    const Real c = squareRoot((Real(1.0) - x) * (Real(1.0) + x));
    if (c.zero()) return x.negative() ? -c_halfPi : c_halfPi;
    return arcTangent(x / c);
}

Real Real::arcCosine(Real x) {
    if (x == Real(-1.0)) return Real(3.141592653589793);
    return Real(2.0) * arcTangent(squareRoot((Real(1.0) - x) / (Real(1.0) + x)));
}

Real Real::exponential(Real x) {
    if (Real(710.0) < x) return from(c_exponent);
    if (x < Real(-709.0)) return {};
    const Real n = (x * Real(1.4426950408889634)).whole(true);
    const Real r = x - n * c_ln2High - n * c_ln2Low;
    static constexpr Real c[] = {0.5, 1.0 / 6, 1.0 / 24, 1.0 / 120, 1.0 / 720, 1.0 / 5040, 1.0 / 40320, 1.0 / 362880, 1.0 / 3628800, 1.0 / 39916800, 1.0 / 479001600, 1.0 / 6227020800};
    const Real y = Real(1.0) + (r + r * r * series(r, c, 12));
    int32_t e;
    n.toInt(e);
    return make(false, y.exponent() + e, y.mantissa());
}

Real Real::logarithm(Real x) {
    int e = x.exponent() + 52;
    Real m = make(false, -52, x.mantissa());
    if (Real(1.4142135623730951) < m) {
        m = m * Real(0.5);
        e++;
    }
    const Real f = m - Real(1.0), s = f / (Real(2.0) + f), z = s * s;
    static constexpr Real c[] = {2.0 / 3, 2.0 / 5, 2.0 / 7, 2.0 / 9, 2.0 / 11, 2.0 / 13, 2.0 / 15, 2.0 / 17, 2.0 / 19, 2.0 / 21};
    const Real n = fromInt(e), half = f * f * Real(0.5);
    // f - (half - (s * (half + the series) + the small part of n * ln 2))
    return n * c_ln2High - ((half - (s * (half + z * series(z, c, 10)) + n * c_ln2Low)) - f);
}

Real Real::power(Real x, Real y, bool& possible) {
    possible = true;
    if (y.zero()) return Real(1.0);
    if (x.zero()) {
        possible = !y.negative();
        return x;
    }
    const bool whole = y.whole(false) == y;
    int32_t n;
    if (whole && y.toInt(n) && n >= -64 && n <= 64) {
        Real r = 1.0;
        for (unsigned left = n < 0 ? -n : n; left; left >>= 1, x = x * x) {
            if (left & 1) r = r * x;
        }
        return n < 0 ? Real(1.0) / r : r;
    }
    if (x.negative() && !whole) {
        possible = false;
        return {};
    }
    const Real r = exponential(y * logarithm(x.absolute()));
    const Real half = y * Real(0.5);
    return x.negative() && !(half.whole(false) == half) ? -r : r;
}

Real Real::decimal(bool negative, uint64_t digits, int exponent, Trouble* trouble) {
    if (trouble) *trouble = Fine;
    if (!digits) return {};
    if (exponent > 400) exponent = 400;
    if (exponent < -400) exponent = -400;
    Wide w = {digits, 0};
    w.exponent = -normalize(w.mantissa);
    w.multiply(powerOfTen(exponent));
    return make(negative, w.exponent, w.mantissa, trouble);
}

int Real::text(char* out, int count, int behind) const {
    if (count > 17) count = 17;
    int point = 0;
    uint64_t digits = 0;
    if (!zero()) {
        // The number of digits before the point, or one less: 1262611 / 2^22 is log10(2).
        point = ((exponent() + 52) * 1262611 >> 22) + 1;
        while (true) {
            int n = point + behind < count ? point + behind : count;
            if (n < 0) n = 0;
            Wide w = {mantissa(), exponent()};
            w.exponent -= normalize(w.mantissa);
            w.multiply(powerOfTen(n - point));
            digits = w.exponent > -64 && w.exponent <= 0 ? right(w.mantissa, -w.exponent) : 0;
            if (w.exponent < 0 && w.exponent >= -64) digits += right(w.mantissa, -w.exponent - 1) & 1;
            uint64_t limit = 1;
            for (int i = 0; i < n; i++) limit *= 10;
            if (digits >= limit && point - 1 < 400) {
                // One digit more than expected, by the estimate or by rounding.
                point++;
                continue;
            }
            count = n;
            break;
        }
    } else {
        if (behind < count) count = behind;
        if (count < 0) count = 0;
    }
    out[count] = 0;
    for (int i = count; i--;) {
        // By ten, without a division of 64 bits.
        uint64_t low;
        const uint64_t tenth = product(digits, 0xcccccccccccccccd, low) >> 3;
        out[i] = '0' + int(uint32_t(digits) - uint32_t(tenth) * 10);
        digits = tenth;
    }
    return point;
}

}  // namespace cdi
