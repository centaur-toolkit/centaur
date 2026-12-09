#include "centaur/format.h"

#include <algorithm>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

namespace analog {
namespace {

Rational power_of_ten(long long exponent) {
    if (exponent >= 0) {
        return Rational(BigInt::pow10(static_cast<unsigned>(exponent)), BigInt(1));
    }
    return Rational(BigInt(1), BigInt::pow10(static_cast<unsigned>(-exponent)));
}

// floor(value) for value >= 0.
BigInt floor_nonnegative(const Rational& value) {
    return value.numerator() / value.denominator();
}

// floor(log10(value)) for value > 0.
long long decimal_exponent(const Rational& value) {
    long long exponent =
        static_cast<long long>(value.numerator().to_string().size()) -
        static_cast<long long>(value.denominator().to_string().size());
    while (value >= power_of_ten(exponent + 1)) {
        ++exponent;
    }
    while (value < power_of_ten(exponent)) {
        --exponent;
    }
    return exponent;
}

// sqrt(value) to roughly `digits` significant digits, as a rational.
std::optional<Rational> approximate_sqrt(const Rational& value, int digits) {
    if (value.sign() < 0) {
        return std::nullopt;
    }
    if (value.is_zero()) {
        return Rational(0);
    }
    // sqrt(p/q) = sqrt(p*q) / q; scale p*q by 10^(2*places) before the
    // integer root so the result keeps `places` digits after the point.
    const BigInt product = value.numerator() * value.denominator();
    const auto places = static_cast<unsigned>(
        digits + static_cast<int>(value.denominator().to_string().size()));
    const BigInt root = BigInt::isqrt(product * BigInt::pow10(2 * places));
    return Rational(root, value.denominator() * BigInt::pow10(places));
}

// Value of a fully numeric subexpression. Exact except for sqrt, which is
// approximated with `digits` significant digits.
std::optional<Rational> evaluate_numeric(const Expr& expr, int digits) {
    if (expr.is_atom()) {
        Rational value;
        if (numeric_value(expr, value)) {
            return value;
        }
        return std::nullopt;
    }

    std::vector<Rational> values;
    values.reserve(expr.args.size());
    for (const auto& arg : expr.args) {
        auto value = evaluate_numeric(arg, digits);
        if (!value.has_value()) {
            return std::nullopt;
        }
        values.push_back(std::move(*value));
    }

    try {
        if (expr.op == "add" || expr.op == "ser") {
            Rational sum;
            for (const auto& value : values) {
                sum = sum + value;
            }
            return sum;
        }
        if (expr.op == "mul") {
            Rational product(1);
            for (const auto& value : values) {
                product = product * value;
            }
            return product;
        }
        if (expr.op == "sub" && values.size() == 2) {
            return values[0] - values[1];
        }
        if (expr.op == "div" && values.size() == 2) {
            return values[0] / values[1];
        }
        if (expr.op == "neg" && values.size() == 1) {
            return -values[0];
        }
        if (expr.op == "inv" && values.size() == 1) {
            return Rational(1) / values[0];
        }
        if (expr.op == "par" && !values.empty()) {
            Rational conductance;
            for (const auto& value : values) {
                conductance = conductance + Rational(1) / value;
            }
            return Rational(1) / conductance;
        }
        if (expr.op == "vdiv" && values.size() == 3) {
            return values[0] * values[2] / (values[1] + values[2]);
        }
        if (expr.op == "sqrt" && values.size() == 1) {
            return approximate_sqrt(values[0], digits);
        }
    } catch (const std::domain_error&) {
        return std::nullopt; // division by zero: leave the expression symbolic
    }
    return std::nullopt;
}

bool display_less(const std::string& lhs, const std::string& rhs) {
    const bool lhs_compound = !lhs.empty() && lhs.front() == '(';
    const bool rhs_compound = !rhs.empty() && rhs.front() == '(';
    return std::tuple(lhs_compound, lhs) < std::tuple(rhs_compound, rhs);
}

std::string format_decimal_expr(const Expr& expr, int digits) {
    // Guard digits so that cancellation between approximated sqrt terms does
    // not show up in the rounded result.
    if (const auto value = evaluate_numeric(expr, digits + 20)) {
        return format_decimal(*value, digits);
    }
    if (expr.is_atom()) {
        return expr.op;
    }

    std::vector<std::string> rendered_args;
    rendered_args.reserve(expr.args.size());
    for (const auto& arg : expr.args) {
        rendered_args.push_back(format_decimal_expr(arg, digits));
    }
    if (is_commutative(expr.op)) {
        std::sort(rendered_args.begin(), rendered_args.end(), display_less);
    }

    std::string out = "(" + expr.op;
    for (const auto& arg : rendered_args) {
        out += " " + arg;
    }
    return out + ")";
}

} // namespace

std::string format_decimal(const Rational& value, int significant_digits) {
    if (significant_digits < 1) {
        throw std::invalid_argument("significant digits must be at least 1");
    }
    if (value.is_zero()) {
        return "0";
    }

    const Rational magnitude = value.abs();
    long long exponent = decimal_exponent(magnitude);
    // Scale so the kept digits form the integer part, then round half up.
    const long long shift = significant_digits - 1 - exponent;
    BigInt digits = floor_nonnegative(magnitude * power_of_ten(shift) +
                                      Rational(BigInt(1), BigInt(2)));
    Rational rounded = Rational(digits, BigInt(1)) * power_of_ten(-shift);
    if (value.sign() < 0) {
        rounded = -rounded;
    }
    return rounded.to_string();
}

std::string format_result(const Expr& expr, const FormatOptions& options) {
    if (!options.significant_digits.has_value()) {
        return to_result_string(expr);
    }
    return format_decimal_expr(expr, *options.significant_digits);
}

} // namespace analog
