// These tests rely on assert(); keep it active in Release builds.
#undef NDEBUG

#include "centaur/format.h"
#include "centaur/parser.h"

#include <cassert>
#include <iostream>
#include <string>

namespace {

analog::Rational r(const std::string& text) {
    analog::Rational value;
    const bool ok = analog::Rational::parse(text, value);
    assert(ok);
    return value;
}

void expect(const std::string& actual, const std::string& expected) {
    if (actual != expected) {
        std::cerr << "expected: " << expected << "\n  actual: " << actual << '\n';
    }
    assert(actual == expected);
}

std::string decimal(const std::string& expr, int digits) {
    analog::FormatOptions options;
    options.significant_digits = digits;
    return analog::format_result(analog::parse_expr(expr), options);
}

void test_format_decimal() {
    expect(analog::format_decimal(r("2/3"), 6), "0.666667");
    expect(analog::format_decimal(r("-2/3"), 3), "-0.667");
    expect(analog::format_decimal(r("12875/713"), 6), "18.0575");
    expect(analog::format_decimal(r("64800/289"), 12), "224.221453287");
    expect(analog::format_decimal(r("1/32600"), 4), "0.00003067");
    expect(analog::format_decimal(r("1/3e9"), 3), "3.33e-10");
    expect(analog::format_decimal(r("123456"), 2), "120000");
    expect(analog::format_decimal(r("0"), 5), "0");
    expect(analog::format_decimal(r("52.5"), 12), "52.5");
    // Rounding half away from zero, including a carry into a new digit.
    expect(analog::format_decimal(r("0.125"), 2), "0.13");
    expect(analog::format_decimal(r("-0.125"), 2), "-0.13");
    expect(analog::format_decimal(r("9.995"), 3), "10");
    expect(analog::format_decimal(r("999999/1000000"), 3), "1");
}

void test_format_result() {
    analog::FormatOptions exact;
    expect(analog::format_result(analog::parse_expr("(div R 3)"), exact), "(div R 3)");
    expect(analog::format_result(analog::parse_expr("2/3"), exact), "2/3");

    expect(decimal("2/3", 4), "0.6667");
    expect(decimal("(sqrt 2)", 10), "1.414213562");
    expect(decimal("(neg (mul 2 (sqrt 2)))", 6), "-2.82843");
    expect(decimal("(add -0.5 (mul 0.5 (sqrt 5)))", 8), "0.61803399");
    // Cancellation between sqrt terms is absorbed by guard digits.
    expect(decimal("(sub (sqrt 2) 1.4142135623730950488)", 3), "1.69e-21");
    // Symbolic parts stay symbolic; numeric subterms become decimals.
    expect(decimal("(mul R 1/3)", 3), "(mul 0.333 R)");
    expect(decimal("(div 1 0)", 3), "(div 1 0)");
}

} // namespace

int main() {
    test_format_decimal();
    test_format_result();
    return 0;
}
