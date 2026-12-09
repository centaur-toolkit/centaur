#pragma once

#include "centaur/expr.h"
#include "centaur/rational.h"

#include <optional>
#include <string>

namespace analog {

// Presentation of results. Computation is always exact; this layer only
// decides how values are shown to a person.
struct FormatOptions {
    // Unset: values print exactly (52.5, 2/3, (sqrt 2)).
    // Set: numeric values and fully numeric subexpressions, including sqrt
    // terms, print as decimals rounded to this many significant digits.
    std::optional<int> significant_digits;
};

// value rounded half away from zero to `significant_digits` digits, laid out
// like Rational::to_string (plain decimal, or scientific for very small or
// large magnitudes).
std::string format_decimal(const Rational& value, int significant_digits);

std::string format_result(const Expr& expr, const FormatOptions& options);

} // namespace analog
