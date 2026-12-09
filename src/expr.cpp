#include "centaur/expr.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <numeric>
#include <sstream>
#include <tuple>
#include <utility>

namespace analog {
namespace {

bool is_unary(const Expr& expr, const std::string& op) {
    return !expr.is_atom() && expr.op == op && expr.args.size() == 1;
}

bool is_binary(const Expr& expr, const std::string& op) {
    return !expr.is_atom() && expr.op == op && expr.args.size() == 2;
}

bool is_negation_of(const Expr& expr, const Expr& value) {
    return is_unary(expr, "neg") && expr.args[0] == value;
}

bool is_inverse_of(const Expr& expr, const Expr& value) {
    return is_unary(expr, "inv") && expr.args[0] == value;
}

// Transitional: the constraint solver still computes in double precision and
// hands its results over through numeric_atom(double). Twelve significant
// digits keep its round-off out of the printed form.
std::string format_double(double value) {
    if (std::abs(value) < 1e-12) {
        value = 0.0;
    }
    const double rounded = std::round(value);
    if (std::abs(value - rounded) < 1e-8) {
        value = rounded;
    }
    std::ostringstream out;
    out << std::setprecision(12) << value;
    return out.str();
}

} // namespace

bool parse_number(const std::string& text, double& value) {
    Rational exact;
    if (!Rational::parse(text, exact)) {
        return false;
    }
    value = exact.to_double();
    return true;
}

bool parse_rational(const std::string& text, Rational& value) {
    return Rational::parse(text, value);
}

Expr numeric_atom(double value) {
    return atom(format_double(value));
}

Expr rational_atom(const Rational& value) {
    return atom(value.to_string());
}

bool numeric_value(const Expr& expr, Rational& value) {
    return expr.is_atom() && Rational::parse(expr.op, value);
}

namespace {

// Transitional companion to format_double(): shows a 12-digit decimal coming
// from the double-precision solver as the small fraction it approximates.
std::string simple_fraction(double value, const std::string& decimal_text) {
    if (decimal_text.find('.') == std::string::npos || decimal_text.size() < 10) {
        return {};
    }

    const double magnitude = std::abs(value);
    const double tolerance = 1e-10 * std::max(1.0, magnitude);
    long long best_numerator = 0;
    int best_denominator = 0;
    double best_error = tolerance;

    for (int denominator = 2; denominator <= 100; ++denominator) {
        const auto numerator =
            static_cast<long long>(std::llround(value * denominator));
        const double approximated =
            static_cast<double>(numerator) / static_cast<double>(denominator);
        const double error = std::abs(value - approximated);
        if (error <= best_error) {
            best_error = error;
            best_numerator = numerator;
            best_denominator = denominator;
        }
    }

    if (best_denominator == 0) {
        return {};
    }

    const auto divisor = std::gcd(std::llabs(best_numerator),
                                  static_cast<long long>(best_denominator));
    best_numerator /= divisor;
    best_denominator /= static_cast<int>(divisor);

    std::ostringstream out;
    out << best_numerator << '/' << best_denominator;
    const std::string fraction = out.str();
    return fraction.size() < decimal_text.size() ? fraction : std::string{};
}

void collect_add_terms(Expr expr, std::vector<Expr>& terms) {
    if (!expr.is_atom() && expr.op == "add") {
        for (auto& arg : expr.args) {
            collect_add_terms(std::move(arg), terms);
        }
        return;
    }
    if (is_unary(expr, "neg") && !expr.args[0].is_atom() &&
        expr.args[0].op == "add") {
        for (auto& arg : expr.args[0].args) {
            collect_add_terms(make_neg(std::move(arg)), terms);
        }
        return;
    }
    terms.push_back(std::move(expr));
}

void collect_call_terms(const std::string& op, Expr expr, std::vector<Expr>& terms) {
    if (!expr.is_atom() && expr.op == op) {
        for (auto& arg : expr.args) {
            collect_call_terms(op, std::move(arg), terms);
        }
        return;
    }
    terms.push_back(std::move(expr));
}

Expr apply_sign(bool negative, Expr value) {
    return negative ? make_neg(std::move(value)) : std::move(value);
}

bool display_less(const std::string& lhs, const std::string& rhs) {
    const bool lhs_compound = !lhs.empty() && lhs.front() == '(';
    const bool rhs_compound = !rhs.empty() && rhs.front() == '(';
    return std::tuple(lhs_compound, lhs) < std::tuple(rhs_compound, rhs);
}

} // namespace

Expr::Expr(std::string atom_value) : op(std::move(atom_value)) {}

Expr::Expr(std::string op_value, std::vector<Expr> children)
    : op(std::move(op_value)), args(std::move(children)) {}

bool Expr::is_atom() const {
    return args.empty();
}

bool operator==(const Expr& lhs, const Expr& rhs) {
    return lhs.op == rhs.op && lhs.args == rhs.args;
}

bool operator!=(const Expr& lhs, const Expr& rhs) {
    return !(lhs == rhs);
}

Expr atom(std::string value) {
    return Expr(std::move(value));
}

Expr call(std::string op, std::vector<Expr> args) {
    return Expr(std::move(op), std::move(args));
}

bool is_atom_value(const Expr& expr, const std::string& value) {
    return expr.is_atom() && expr.op == value;
}

bool is_zero(const Expr& expr) {
    Rational value;
    return numeric_value(expr, value) && value.is_zero();
}

bool is_one(const Expr& expr) {
    Rational value;
    return numeric_value(expr, value) && value == Rational(1);
}

bool is_commutative(const std::string& op) {
    return op == "add" || op == "mul" || op == "par" || op == "ser";
}

std::string to_string(const Expr& expr) {
    if (expr.is_atom()) {
        return expr.op;
    }

    std::vector<std::string> rendered_args;
    rendered_args.reserve(expr.args.size());
    for (const auto& arg : expr.args) {
        rendered_args.push_back(to_string(arg));
    }
    if (is_commutative(expr.op)) {
        std::sort(rendered_args.begin(), rendered_args.end(), display_less);
    }

    std::ostringstream out;
    out << '(' << expr.op;
    for (const auto& arg : rendered_args) {
        out << ' ' << arg;
    }
    out << ')';
    return out.str();
}

std::string to_result_string(const Expr& expr) {
    if (expr.is_atom()) {
        Rational value;
        if (!numeric_value(expr, value)) {
            return expr.op;
        }
        const auto fraction = simple_fraction(value.to_double(), expr.op);
        return fraction.empty() ? value.to_string() : fraction;
    }

    std::vector<std::string> rendered_args;
    rendered_args.reserve(expr.args.size());
    for (const auto& arg : expr.args) {
        rendered_args.push_back(to_result_string(arg));
    }
    if (is_commutative(expr.op)) {
        std::sort(rendered_args.begin(), rendered_args.end(), display_less);
    }

    std::ostringstream out;
    out << '(' << expr.op;
    for (const auto& arg : rendered_args) {
        out << ' ' << arg;
    }
    out << ')';
    return out.str();
}

Expr make_add(Expr lhs, Expr rhs) {
    std::vector<Expr> terms;
    collect_add_terms(std::move(lhs), terms);
    collect_add_terms(std::move(rhs), terms);

    std::vector<Expr> kept;
    Rational numeric_sum;
    for (auto& term : terms) {
        Rational value;
        if (numeric_value(term, value)) {
            numeric_sum = numeric_sum + value;
            continue;
        }
        if (is_unary(term, "neg") && numeric_value(term.args[0], value)) {
            numeric_sum = numeric_sum - value;
            continue;
        }

        bool cancelled = false;
        for (auto iter = kept.begin(); iter != kept.end(); ++iter) {
            if (is_negation_of(term, *iter) || is_negation_of(*iter, term)) {
                kept.erase(iter);
                cancelled = true;
                break;
            }
        }
        if (!cancelled) {
            kept.push_back(std::move(term));
        }
    }
    if (!numeric_sum.is_zero()) {
        kept.push_back(rational_atom(numeric_sum));
    }

    if (kept.empty()) {
        return atom("0");
    }
    if (kept.size() == 1) {
        return std::move(kept.front());
    }

    bool all_negative = true;
    std::vector<Expr> positive_terms;
    positive_terms.reserve(kept.size());
    for (const auto& term : kept) {
        if (is_unary(term, "neg")) {
            positive_terms.push_back(term.args[0]);
            continue;
        }
        Rational numeric;
        if (numeric_value(term, numeric) && numeric.sign() < 0) {
            positive_terms.push_back(rational_atom(-numeric));
            continue;
        }
        all_negative = false;
        break;
    }
    if (all_negative) {
        Expr positive_sum = std::move(positive_terms[0]);
        for (std::size_t i = 1; i < positive_terms.size(); ++i) {
            positive_sum = make_add(std::move(positive_sum), std::move(positive_terms[i]));
        }
        return make_neg(std::move(positive_sum));
    }

    Expr result = call("add", {std::move(kept[0]), std::move(kept[1])});
    for (std::size_t i = 2; i < kept.size(); ++i) {
        result = call("add", {std::move(result), std::move(kept[i])});
    }
    return result;
}

Expr make_sub(Expr lhs, Expr rhs) {
    if (is_zero(rhs)) {
        return lhs;
    }
    if (is_zero(lhs)) {
        return make_neg(std::move(rhs));
    }
    if (lhs == rhs) {
        return atom("0");
    }
    return make_add(std::move(lhs), make_neg(std::move(rhs)));
}

Expr make_mul(Expr lhs, Expr rhs) {
    bool negative = false;
    if (is_unary(lhs, "neg")) {
        negative = !negative;
        Expr inner = lhs.args[0];
        lhs = std::move(inner);
    }
    if (is_unary(rhs, "neg")) {
        negative = !negative;
        Expr inner = rhs.args[0];
        rhs = std::move(inner);
    }

    if (is_zero(lhs) || is_zero(rhs)) {
        return atom("0");
    }

    const Rational minus_one(-1);
    Rational left_value;
    Rational right_value;
    const bool left_numeric = numeric_value(lhs, left_value);
    const bool right_numeric = numeric_value(rhs, right_value);
    if (left_numeric && right_numeric) {
        return apply_sign(negative, rational_atom(left_value * right_value));
    }
    if (left_numeric && left_value == minus_one) {
        return apply_sign(!negative, std::move(rhs));
    }
    if (right_numeric && right_value == minus_one) {
        return apply_sign(!negative, std::move(lhs));
    }

    if (is_one(lhs)) {
        return apply_sign(negative, std::move(rhs));
    }
    if (is_one(rhs)) {
        return apply_sign(negative, std::move(lhs));
    }
    if (is_inverse_of(lhs, rhs) || is_inverse_of(rhs, lhs)) {
        return apply_sign(negative, atom("1"));
    }
    if (is_binary(lhs, "div") && lhs.args[1] == rhs) {
        return apply_sign(negative, lhs.args[0]);
    }
    if (is_binary(rhs, "div") && rhs.args[1] == lhs) {
        return apply_sign(negative, rhs.args[0]);
    }
    return apply_sign(negative, call("mul", {std::move(lhs), std::move(rhs)}));
}

Expr make_div(Expr lhs, Expr rhs) {
    bool negative = false;
    if (is_unary(lhs, "neg")) {
        negative = !negative;
        Expr inner = lhs.args[0];
        lhs = std::move(inner);
    }
    if (is_unary(rhs, "neg")) {
        negative = !negative;
        Expr inner = rhs.args[0];
        rhs = std::move(inner);
    }

    Rational left_value;
    Rational right_value;
    bool left_numeric = numeric_value(lhs, left_value);
    bool right_numeric = numeric_value(rhs, right_value);
    if (left_numeric && left_value.sign() < 0) {
        negative = !negative;
        left_value = -left_value;
        lhs = rational_atom(left_value);
    }
    if (right_numeric && right_value.sign() < 0) {
        negative = !negative;
        right_value = -right_value;
        rhs = rational_atom(right_value);
    }

    if (is_zero(lhs)) {
        return atom("0");
    }

    if (left_numeric && right_numeric && !right_value.is_zero()) {
        return apply_sign(negative, rational_atom(left_value / right_value));
    }
    if (left_numeric && left_value == Rational(1)) {
        return apply_sign(negative, make_inv(std::move(rhs)));
    }

    if (is_one(rhs)) {
        return apply_sign(negative, std::move(lhs));
    }
    if (lhs == rhs) {
        return apply_sign(negative, atom("1"));
    }
    if (is_unary(rhs, "inv")) {
        return apply_sign(negative, make_mul(std::move(lhs), rhs.args[0]));
    }
    if (is_binary(lhs, "mul")) {
        if (lhs.args[0] == rhs) {
            return apply_sign(negative, lhs.args[1]);
        }
        if (lhs.args[1] == rhs) {
            return apply_sign(negative, lhs.args[0]);
        }
    }
    return apply_sign(negative, call("div", {std::move(lhs), std::move(rhs)}));
}

Expr make_neg(Expr value) {
    Rational numeric;
    if (numeric_value(value, numeric)) {
        return rational_atom(-numeric);
    }
    if (!value.is_atom() && value.op == "neg" && value.args.size() == 1) {
        return value.args[0];
    }
    return call("neg", {std::move(value)});
}

Expr make_inv(Expr value) {
    Rational numeric;
    if (numeric_value(value, numeric) && !numeric.is_zero()) {
        return rational_atom(Rational(1) / numeric);
    }
    if (!value.is_atom() && value.op == "neg" && value.args.size() == 1) {
        return make_neg(make_inv(value.args[0]));
    }
    if (!value.is_atom() && value.op == "inv" && value.args.size() == 1) {
        return value.args[0];
    }
    return call("inv", {std::move(value)});
}

Expr make_par(std::vector<Expr> values) {
    std::vector<Expr> flattened;
    for (auto& value : values) {
        collect_call_terms("par", std::move(value), flattened);
    }

    std::vector<Expr> kept;
    kept.reserve(flattened.size());
    std::vector<Expr> numeric_terms;
    numeric_terms.reserve(flattened.size());
    Rational numeric_conductance;
    for (auto& value : flattened) {
        Rational numeric;
        if (numeric_value(value, numeric)) {
            if (numeric.is_zero()) {
                return atom("0");
            }
            numeric_terms.push_back(value);
            numeric_conductance = numeric_conductance + Rational(1) / numeric;
            continue;
        }
        kept.push_back(std::move(value));
    }

    if (!numeric_terms.empty()) {
        if (!numeric_conductance.is_zero()) {
            kept.push_back(rational_atom(Rational(1) / numeric_conductance));
        } else {
            for (auto& value : numeric_terms) {
                kept.push_back(std::move(value));
            }
        }
    }

    if (kept.empty()) {
        return call("par", {});
    }
    if (kept.size() == 1) {
        return std::move(kept.front());
    }
    return call("par", std::move(kept));
}

Expr simplify_expr(const Expr& expr) {
    if (expr.is_atom()) {
        return expr;
    }

    std::vector<Expr> args;
    args.reserve(expr.args.size());
    for (const auto& arg : expr.args) {
        args.push_back(simplify_expr(arg));
    }

    if (expr.op == "add") {
        Expr result = atom("0");
        for (auto& arg : args) {
            result = make_add(std::move(result), std::move(arg));
        }
        return result;
    }
    if (expr.op == "sub" && args.size() == 2) {
        return make_sub(std::move(args[0]), std::move(args[1]));
    }
    if (expr.op == "mul") {
        Expr result = atom("1");
        for (auto& arg : args) {
            result = make_mul(std::move(result), std::move(arg));
        }
        return result;
    }
    if (expr.op == "div" && args.size() == 2) {
        return make_div(std::move(args[0]), std::move(args[1]));
    }
    if (expr.op == "neg" && args.size() == 1) {
        return make_neg(std::move(args[0]));
    }
    if (expr.op == "inv" && args.size() == 1) {
        return make_inv(std::move(args[0]));
    }
    if (expr.op == "par") {
        return make_par(std::move(args));
    }

    return call(expr.op, std::move(args));
}

} // namespace analog
