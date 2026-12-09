// These tests rely on assert(); keep it active in Release builds.
#undef NDEBUG

#include "centaur/rational.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <random>
#include <stdexcept>
#include <string>

namespace {

using analog::BigInt;
using analog::Rational;

// GCC/Clang extension used only as a reference implementation.
__extension__ typedef __int128 i128;
__extension__ typedef unsigned __int128 u128;

Rational r(const std::string& text) {
    Rational value;
    const bool ok = Rational::parse(text, value);
    assert(ok);
    return value;
}

bool parses(const std::string& text) {
    Rational value;
    return Rational::parse(text, value);
}

std::string to_string_i128(i128 value) {
    if (value == 0) {
        return "0";
    }
    const bool negative = value < 0;
    u128 magnitude =
        negative ? static_cast<u128>(0) - static_cast<u128>(value)
                 : static_cast<u128>(value);
    std::string digits;
    while (magnitude != 0) {
        digits.insert(digits.begin(), static_cast<char>('0' + magnitude % 10));
        magnitude /= 10;
    }
    return (negative ? "-" : "") + digits;
}

void test_bigint_against_int128() {
    std::mt19937_64 rng(12345);
    for (int i = 0; i < 20000; ++i) {
        // Mix small and large operands so single- and multi-limb paths run.
        const int shift_a = static_cast<int>(rng() % 63);
        const int shift_b = static_cast<int>(rng() % 63);
        const long long a = static_cast<long long>(rng() >> shift_a) *
                            ((rng() & 1) != 0U ? -1 : 1);
        long long b = static_cast<long long>(rng() >> shift_b) *
                      ((rng() & 1) != 0U ? -1 : 1);
        const BigInt big_a(a);
        const BigInt big_b(b);
        assert((big_a + big_b).to_string() ==
               to_string_i128(static_cast<i128>(a) + b));
        assert((big_a - big_b).to_string() ==
               to_string_i128(static_cast<i128>(a) - b));
        assert((big_a * big_b).to_string() ==
               to_string_i128(static_cast<i128>(a) * b));
        assert((big_a < big_b) == (a < b));
        if (b == 0) {
            b = 7;
        }
        // Divide a 128-bit product so multi-limb divisors are exercised.
        const i128 wide = static_cast<i128>(a) * 1000000007LL;
        const BigInt big_wide = BigInt(a) * BigInt(1000000007LL);
        assert((big_wide / BigInt(b)).to_string() == to_string_i128(wide / b));
        assert((big_wide % BigInt(b)).to_string() == to_string_i128(wide % b));
        const BigInt big_divisor = BigInt(b) * BigInt(b);
        const i128 divisor = static_cast<i128>(b) * b;
        assert((big_wide / big_divisor).to_string() == to_string_i128(wide / divisor));
        assert((big_wide % big_divisor).to_string() == to_string_i128(wide % divisor));
    }
}

void test_parse_and_format() {
    assert(r("12").to_string() == "12");
    assert(r("-0.5").to_string() == "-0.5");
    assert(r("+.25").to_string() == "0.25");
    assert(r("52.50").to_string() == "52.5");
    assert(r("1e3").to_string() == "1000");
    assert(r("4.7e-9").to_string() == "4.7e-9");
    assert(r("1e-6").to_string() == "0.000001");
    assert(r("1e-7").to_string() == "1e-7");
    assert(r("1e12").to_string() == "1000000000000");
    assert(r("1e16").to_string() == "1e16");
    assert(r("-0").to_string() == "0");
    assert(r("1/3").to_string() == "1/3");
    assert(r("2/6").to_string() == "1/3");
    assert(r("-10/4").to_string() == "-2.5");
    assert(r("1/-3").to_string() == "-1/3");
    assert(r("1.5/0.5").to_string() == "3");

    for (const char* text : {"", "-", ".", "e5", "1e", "1e+", "inf", "-inf", "nan",
                             "infinity", "0x10", "1/0", "1/2/3", "1..2", "R1", "10k",
                             "1e99999999", " 1", "1 "}) {
        assert(!parses(text));
    }

    // Round trip: canonical text parses back to the same value.
    for (const char* text : {"1/3", "-7/12", "2e-9", "123456789012345678901234567890",
                             "0.000001", "3.14159", "-1e-30"}) {
        assert(r(r(text).to_string()) == r(text));
    }
}

void test_exact_arithmetic() {
    assert(r("0.1") + r("0.2") == r("0.3"));
    assert((r("0.3") - (r("0.1") + r("0.2"))).is_zero());
    assert((r("1e-9") + r("1e-9")).to_string() == "2e-9");
    assert((r("1e-12") * r("1e-12")).to_string() == "1e-24");
    assert((r("1") / r("3") * r("3")) == Rational(1));
    assert((r("1e12") * r("1e-12")) == Rational(1));
    assert(r("1/3") < r("0.3334"));
    assert(r("-1/3") > r("-0.3334"));
    assert(r("-2").sign() == -1 && r("0").sign() == 0 && r("1e-300").sign() == 1);
    assert(r("5/1").is_integer() && !r("5/2").is_integer());
    assert(std::abs(r("1/3").to_double() - 1.0 / 3.0) < 1e-15);
    assert(std::abs(r("1e-300").to_double() / 1e-300 - 1.0) < 1e-12);
    assert(std::abs(r("123456789012345678901234567890/7").to_double() /
                        (123456789012345678901234567890.0 / 7.0) -
                    1.0) < 1e-12);

    bool threw = false;
    try {
        (void)(r("1") / r("0"));
    } catch (const std::domain_error&) {
        threw = true;
    }
    assert(threw);
}

} // namespace

int main() {
    test_bigint_against_int128();
    test_parse_and_format();
    test_exact_arithmetic();
    return 0;
}
