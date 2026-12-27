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
// Compares os/real.cpp with the processor and the C library of this machine, with random numbers.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "os/real.hh"

using cdi::Real;

static uint64_t s_seed = 1;
static uint64_t rnd() {
    s_seed ^= s_seed << 13, s_seed ^= s_seed >> 7, s_seed ^= s_seed << 17;
    return s_seed;
}
static uint64_t bits(double v) { uint64_t b; memcpy(&b, &v, 8); return b; }
static double number(uint64_t b) { double v; memcpy(&v, &b, 8); return v; }
static uint32_t bits(float v) { uint32_t b; memcpy(&b, &v, 4); return b; }
// Numbers below the smallest normal one, and the negative zero, are zero.
static double flush(double v) { return fabs(v) < 2.2250738585072014e-308 ? 0.0 : v; }

static double pick() {
    const uint64_t r = rnd();
    switch (r % 6) {
        case 0: return flush(number(rnd() & ~(0x400ull << 52)));  // any size below 2
        case 1: return double(int32_t(rnd()) >> (rnd() & 31));
        case 2: return double(int64_t(rnd() >> 40)) / 1024;
        case 3: return flush(number((rnd() & 0x800fffffffffffff) | (1023 - 3 + r / 6 % 7) << 52));
        case 4: return flush(number((rnd() & 0x800fffffffffffff) | (1 + r / 6 % 2046) << 52));
        default: return flush(number((rnd() & 0x8000000000000000) | (1023 - 60 + r / 6 % 120) << 52 | (0x000fffffffffffff << (rnd() % 52) & 0x000fffffffffffff)));
    }
}

static int s_bad = 0, s_off = 0;
static void same(const char* what, double a, double b, uint64_t got, double want) {
    if (got == bits(flush(want))) return;
    // Where the processor has a number that rounds up to the smallest normal one.
    if (s_bad++ < 20) printf("BAD %s %a %a: %a, not %a\n", what, a, b, number(got), want);
}

struct Worst {
    const char* name;
    double units = 0, at = 0;
    // The distance in units of the last place.
    void see(double x, Real got, long double want) {
        const double w = want;
        if (!isfinite(w) || flush(w) == 0) return;
        const long double unit = ldexpl(1.0L, ilogb(w) - 52);
        const double d = fabsl((number(got.bits()) - want) / unit);
        if (d > units) units = d, at = x;
    }
    void say(double limit) {
        if (units > limit) s_bad++;
        printf("%s %-6s at most %.2f units of the last place off (%.17g)\n", units > limit ? "BAD" : "ok ", name, units, at);
    }
};

int main(int argc, char** argv) {
    const int rounds = argc > 1 ? atoi(argv[1]) : 2000000;
    for (int i = 0; i < rounds; i++) {
        const double a = pick(), b = pick();
        const Real x = Real::from(bits(a)), y = Real::from(bits(b));
        same("+", a, b, (x + y).bits(), a + b);
        same("-", a, b, (x - y).bits(), a - b);
        same("*", a, b, (x * y).bits(), a * b);
        if (b != 0) same("/", a, b, (x / y).bits(), a / b);
        if (a >= 0) same("sqrt", a, 0, Real::squareRoot(x).bits(), sqrt(a));
        if (Real::compare(x, y) != (a > b) - (a < b)) same("compare", a, b, 0, 1);
        same("nearest", a, 0, x.whole(true).bits(), rint(a));
        same("whole", a, 0, x.whole(false).bits(), trunc(a));
        int32_t n = 0;
        uint32_t u = 0;
        const bool fits = x.toInt(n);
        if (fits != (trunc(a) >= -2147483648.0 && trunc(a) <= 2147483647.0) || (fits && n != int32_t(a))) same("int", a, 0, 0, 1);
        const bool fitsUnsigned = x.toUnsigned(u);
        if (fitsUnsigned != (trunc(a) >= 0 && trunc(a) <= 4294967295.0) || (fitsUnsigned && u != uint32_t(a))) same("unsigned", a, 0, 0, 1);
        const float f = float(a);
        if (fabsf(f) >= 1.17549435e-38f || f == 0) {
            if (x.toFloat() != bits(f + 0.0f) && !(f == 0 && x.toFloat() == 0)) same("float", a, 0, 0, 1);
            if (isfinite(f)) same("from float", f, 0, Real::fromFloat(bits(f)).bits(), f);
        }
        n = rnd();
        same("from int", n, 0, Real::fromInt(n).bits(), n);
        same("from unsigned", uint32_t(n), 0, Real::fromUnsigned(n).bits(), uint32_t(n));
        // Decimal numbers, there and back.
        char out[20], text[60], want[60];
        const int digits = 1 + rnd() % 17;
        const int point = x.absolute().text(out, digits, 1000);
        snprintf(want, sizeof(want), "%.*e", digits - 1, fabs(a));
        snprintf(text, sizeof(text), "%c%s%se%+03d", out[0], digits > 1 ? "." : "", out + 1, a == 0 ? 0 : point - 1);
        // In the middle between two, this goes up and the C library to an even digit.
        char more[80];
        snprintf(more, sizeof(more), "%.*e", digits + 40, fabs(a));
        const bool middle = !strncmp(more + digits + (digits > 1), digits > 1 ? "50000000000000000000000000000000000000000" : ".5000000000000000000000000000000000000000", 41);
        const auto last = [](const char* s) {
            uint64_t v = 0;
            for (; *s != 'e'; s++) v = *s == '.' ? v : v * 10 + (*s - '0');
            return v;
        };
        if (strcmp(text, want) && !middle && digits > 13 && last(text) - last(want) + 1 <= 2) {
            s_off++;
        } else if (strcmp(text, want) && !middle) {
            if (s_bad++ < 20) printf("BAD text %a: %s, not %s\n", a, text, want);
        }
        if (a != 0) {
            snprintf(text, sizeof(text), "%se%d", out, point - digits);
            const double right = strtod(text, nullptr);
            const uint64_t got = Real::decimal(false, strtoull(out, nullptr, 10), point - digits).bits();
            if (got != bits(flush(right))) s_off++;
            if (got != bits(right) + 1 && got != bits(right) - 1) same("decimal", a, 0, got, right);
        }
    }
    Worst sine{"sin"}, cosine{"cos"}, tangent{"tan"}, arcTangent{"atan"}, arcSine{"asin"}, arcCosine{"acos"}, exponential{"exp"}, logarithm{"log"}, power{"pow"};
    for (int i = 0; i < rounds / 4; i++) {
        const double unit = double(int64_t(rnd()) >> 11) / double(1ll << 52), angle = unit * 100, a = fabs(pick());
        const Real u = Real::from(bits(unit)), x = Real::from(bits(angle));
        sine.see(angle, Real::sine(x), sinl(angle));
        cosine.see(angle, Real::cosine(x), cosl(angle));
        tangent.see(angle, Real::tangent(x), tanl(angle));
        arcTangent.see(angle, Real::arcTangent(x), atanl(angle));
        arcTangent.see(a, Real::arcTangent(Real::from(bits(a))), atanl(a));
        arcSine.see(unit, Real::arcSine(u), asinl(unit));
        arcCosine.see(unit, Real::arcCosine(u), acosl(unit));
        exponential.see(unit * 700, Real::exponential(Real::from(bits(unit * 700))), expl(unit * 700));
        if (a > 0) logarithm.see(a, Real::logarithm(Real::from(bits(a))), logl(a));
        const double from = fabs(angle) + 0.001, to = unit * 20 + double(int(rnd() % 40)) - 20;
        bool possible;
        power.see(from, Real::power(Real::from(bits(from)), Real::from(bits(to)), possible), powl(from, to));
    }
    sine.say(4);
    cosine.say(4);
    tangent.say(8);
    arcTangent.say(3);
    arcSine.say(4);
    arcCosine.say(4);
    exponential.say(3);
    logarithm.say(3);
    power.say(300);
    printf("%d rounds, %d bad; %d decimal numbers went to the neighbor of the nearest one\n", rounds, s_bad, s_off);
    return s_bad != 0;
}
