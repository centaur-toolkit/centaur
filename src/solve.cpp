#include "centaur/solve.h"

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace analog {
namespace {

bool contains_variable(const Expr& expr, const std::string& variable) {
    if (expr.is_atom()) {
        return expr.op == variable;
    }
    for (const auto& arg : expr.args) {
        if (contains_variable(arg, variable)) {
            return true;
        }
    }
    return false;
}

std::optional<Rational> evaluate_exact(const Expr& expr,
                                       const std::string& variable,
                                       const Rational& variable_value) {
    if (expr.is_atom()) {
        if (expr.op == variable) {
            return variable_value;
        }
        Rational value;
        if (numeric_value(expr, value)) {
            return value;
        }
        return std::nullopt;
    }

    std::vector<Rational> values;
    values.reserve(expr.args.size());
    for (const auto& arg : expr.args) {
        auto value = evaluate_exact(arg, variable, variable_value);
        if (!value.has_value()) {
            return std::nullopt;
        }
        values.push_back(std::move(*value));
    }

    if (expr.op == "neg" && values.size() == 1) {
        return -values[0];
    }
    if (expr.op == "inv" && values.size() == 1) {
        if (values[0].is_zero()) {
            return std::nullopt;
        }
        return Rational(1) / values[0];
    }
    if (expr.op == "add") {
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
        if (values[1].is_zero()) {
            return std::nullopt;
        }
        return values[0] / values[1];
    }
    if (expr.op == "par") {
        Rational conductance;
        for (const auto& value : values) {
            if (value.is_zero()) {
                return std::nullopt;
            }
            conductance = conductance + Rational(1) / value;
        }
        if (conductance.is_zero()) {
            return std::nullopt;
        }
        return Rational(1) / conductance;
    }
    if (expr.op == "vdiv" && values.size() == 3) {
        const Rational denominator = values[1] + values[2];
        if (denominator.is_zero()) {
            return std::nullopt;
        }
        return values[0] * values[2] / denominator;
    }

    return std::nullopt;
}

bool constraint_holds(RelationOp op, const Rational& lhs, const Rational& rhs);
bool constraint_satisfied_at(const Constraint& constraint,
                             const std::string& variable,
                             const Rational& variable_value);

// Polynomials in the solve variable with exact rational coefficients, lowest
// degree first and no trailing (leading-term) zeros.
struct Polynomial {
    std::vector<Rational> coefficients;
};

struct RationalPolynomial {
    Polynomial numerator;
    Polynomial denominator;
};

void normalize(Polynomial& polynomial) {
    while (!polynomial.coefficients.empty() && polynomial.coefficients.back().is_zero()) {
        polynomial.coefficients.pop_back();
    }
}

Polynomial constant_poly(const Rational& value) {
    Polynomial result{{value}};
    normalize(result);
    return result;
}

Polynomial variable_poly() {
    return Polynomial{{Rational(0), Rational(1)}};
}

int degree(const Polynomial& polynomial) {
    return polynomial.coefficients.empty()
               ? -1
               : static_cast<int>(polynomial.coefficients.size()) - 1;
}

Rational coefficient(const Polynomial& polynomial, std::size_t index) {
    return index < polynomial.coefficients.size() ? polynomial.coefficients[index]
                                                  : Rational(0);
}

Polynomial add_poly(const Polynomial& lhs, const Polynomial& rhs) {
    const std::size_t size =
        std::max(lhs.coefficients.size(), rhs.coefficients.size());
    Polynomial result;
    result.coefficients.resize(size);
    for (std::size_t i = 0; i < size; ++i) {
        result.coefficients[i] = coefficient(lhs, i) + coefficient(rhs, i);
    }
    normalize(result);
    return result;
}

Polynomial neg_poly(const Polynomial& value) {
    Polynomial result = value;
    for (auto& coefficient_value : result.coefficients) {
        coefficient_value = -coefficient_value;
    }
    return result;
}

Polynomial mul_poly(const Polynomial& lhs, const Polynomial& rhs) {
    if (lhs.coefficients.empty() || rhs.coefficients.empty()) {
        return Polynomial{};
    }

    Polynomial result;
    result.coefficients.resize(lhs.coefficients.size() + rhs.coefficients.size() - 1);
    for (std::size_t i = 0; i < lhs.coefficients.size(); ++i) {
        for (std::size_t j = 0; j < rhs.coefficients.size(); ++j) {
            result.coefficients[i + j] =
                result.coefficients[i + j] + lhs.coefficients[i] * rhs.coefficients[j];
        }
    }
    normalize(result);
    return result;
}

Polynomial scale_poly(Polynomial polynomial, const Rational& factor) {
    for (auto& coefficient_value : polynomial.coefficients) {
        coefficient_value = coefficient_value * factor;
    }
    normalize(polynomial);
    return polynomial;
}

Polynomial monic_poly(Polynomial polynomial) {
    normalize(polynomial);
    if (polynomial.coefficients.empty()) {
        return polynomial;
    }
    const Rational leading = polynomial.coefficients.back();
    return scale_poly(std::move(polynomial), Rational(1) / leading);
}

std::pair<Polynomial, Polynomial> div_mod_poly(Polynomial dividend,
                                               const Polynomial& divisor) {
    normalize(dividend);
    if (divisor.coefficients.empty()) {
        return {Polynomial{}, dividend};
    }

    const int divisor_degree = degree(divisor);
    const Rational divisor_leading =
        coefficient(divisor, static_cast<std::size_t>(divisor_degree));

    Polynomial quotient;
    if (degree(dividend) >= divisor_degree) {
        quotient.coefficients.resize(
            static_cast<std::size_t>(degree(dividend) - divisor_degree + 1));
    }

    while (!dividend.coefficients.empty() && degree(dividend) >= divisor_degree) {
        const int shift = degree(dividend) - divisor_degree;
        const Rational factor =
            coefficient(dividend, static_cast<std::size_t>(degree(dividend))) /
            divisor_leading;
        quotient.coefficients[static_cast<std::size_t>(shift)] =
            quotient.coefficients[static_cast<std::size_t>(shift)] + factor;
        for (int i = 0; i <= divisor_degree; ++i) {
            auto& slot = dividend.coefficients[static_cast<std::size_t>(i + shift)];
            slot = slot - factor * coefficient(divisor, static_cast<std::size_t>(i));
        }
        normalize(dividend);
    }

    normalize(quotient);
    return {quotient, dividend};
}

Polynomial gcd_poly(Polynomial lhs, Polynomial rhs) {
    normalize(lhs);
    normalize(rhs);
    while (!rhs.coefficients.empty()) {
        auto division = div_mod_poly(lhs, rhs);
        lhs = rhs;
        rhs = std::move(division.second);
    }
    return monic_poly(std::move(lhs));
}

RationalPolynomial reduce_rational(RationalPolynomial value) {
    normalize(value.numerator);
    normalize(value.denominator);
    if (value.numerator.coefficients.empty()) {
        return RationalPolynomial{Polynomial{}, constant_poly(Rational(1))};
    }
    if (value.denominator.coefficients.empty()) {
        return value;
    }

    const auto common = gcd_poly(value.numerator, value.denominator);
    if (degree(common) > 0) {
        value.numerator = div_mod_poly(value.numerator, common).first;
        value.denominator = div_mod_poly(value.denominator, common).first;
    }

    const Rational denominator_leading = coefficient(
        value.denominator, static_cast<std::size_t>(degree(value.denominator)));
    if (denominator_leading != Rational(1)) {
        const Rational factor = Rational(1) / denominator_leading;
        value.numerator = scale_poly(std::move(value.numerator), factor);
        value.denominator = scale_poly(std::move(value.denominator), factor);
    }

    return value;
}

RationalPolynomial rational_constant(const Rational& value) {
    return RationalPolynomial{constant_poly(value), constant_poly(Rational(1))};
}

RationalPolynomial rational_variable() {
    return RationalPolynomial{variable_poly(), constant_poly(Rational(1))};
}

RationalPolynomial add_rational(const RationalPolynomial& lhs,
                                const RationalPolynomial& rhs) {
    return reduce_rational(RationalPolynomial{
        add_poly(mul_poly(lhs.numerator, rhs.denominator),
                 mul_poly(rhs.numerator, lhs.denominator)),
        mul_poly(lhs.denominator, rhs.denominator)});
}

RationalPolynomial neg_rational(const RationalPolynomial& value) {
    return reduce_rational(
        RationalPolynomial{neg_poly(value.numerator), value.denominator});
}

RationalPolynomial sub_rational(const RationalPolynomial& lhs,
                                const RationalPolynomial& rhs) {
    return add_rational(lhs, neg_rational(rhs));
}

RationalPolynomial mul_rational(const RationalPolynomial& lhs,
                                const RationalPolynomial& rhs) {
    return reduce_rational(
        RationalPolynomial{mul_poly(lhs.numerator, rhs.numerator),
                           mul_poly(lhs.denominator, rhs.denominator)});
}

std::optional<RationalPolynomial> div_rational(const RationalPolynomial& lhs,
                                               const RationalPolynomial& rhs) {
    if (rhs.numerator.coefficients.empty()) {
        return std::nullopt;
    }
    return reduce_rational(
        RationalPolynomial{mul_poly(lhs.numerator, rhs.denominator),
                           mul_poly(lhs.denominator, rhs.numerator)});
}

std::optional<RationalPolynomial> rational_from_expr(
    const Expr& expr,
    const std::string& variable) {
    if (expr.is_atom()) {
        if (expr.op == variable) {
            return rational_variable();
        }
        Rational value;
        if (numeric_value(expr, value)) {
            return rational_constant(value);
        }
        return std::nullopt;
    }

    if (expr.op == "neg" && expr.args.size() == 1) {
        auto value = rational_from_expr(expr.args[0], variable);
        if (!value.has_value()) {
            return std::nullopt;
        }
        return neg_rational(*value);
    }
    if (expr.op == "inv" && expr.args.size() == 1) {
        auto value = rational_from_expr(expr.args[0], variable);
        if (!value.has_value()) {
            return std::nullopt;
        }
        return div_rational(rational_constant(Rational(1)), *value);
    }
    if (expr.op == "add") {
        RationalPolynomial result = rational_constant(Rational(0));
        for (const auto& arg : expr.args) {
            auto value = rational_from_expr(arg, variable);
            if (!value.has_value()) {
                return std::nullopt;
            }
            result = add_rational(result, *value);
        }
        return result;
    }
    if (expr.op == "sub" && expr.args.size() == 2) {
        auto lhs = rational_from_expr(expr.args[0], variable);
        auto rhs = rational_from_expr(expr.args[1], variable);
        if (!lhs.has_value() || !rhs.has_value()) {
            return std::nullopt;
        }
        return sub_rational(*lhs, *rhs);
    }
    if (expr.op == "mul") {
        RationalPolynomial result = rational_constant(Rational(1));
        for (const auto& arg : expr.args) {
            auto value = rational_from_expr(arg, variable);
            if (!value.has_value()) {
                return std::nullopt;
            }
            result = mul_rational(result, *value);
        }
        return result;
    }
    if (expr.op == "div" && expr.args.size() == 2) {
        auto lhs = rational_from_expr(expr.args[0], variable);
        auto rhs = rational_from_expr(expr.args[1], variable);
        if (!lhs.has_value() || !rhs.has_value()) {
            return std::nullopt;
        }
        return div_rational(*lhs, *rhs);
    }
    if (expr.op == "par") {
        RationalPolynomial conductance = rational_constant(Rational(0));
        for (const auto& arg : expr.args) {
            auto value = rational_from_expr(arg, variable);
            if (!value.has_value()) {
                return std::nullopt;
            }
            auto inverse = div_rational(rational_constant(Rational(1)), *value);
            if (!inverse.has_value()) {
                return std::nullopt;
            }
            conductance = add_rational(conductance, *inverse);
        }
        return div_rational(rational_constant(Rational(1)), conductance);
    }
    if (expr.op == "vdiv" && expr.args.size() == 3) {
        auto input = rational_from_expr(expr.args[0], variable);
        auto top = rational_from_expr(expr.args[1], variable);
        auto bottom = rational_from_expr(expr.args[2], variable);
        if (!input.has_value() || !top.has_value() || !bottom.has_value()) {
            return std::nullopt;
        }
        const auto numerator = mul_rational(*input, *bottom);
        const auto denominator = add_rational(*top, *bottom);
        return div_rational(numerator, denominator);
    }

    return std::nullopt;
}

std::optional<Rational> exact_sqrt(const Rational& value) {
    if (value.sign() < 0) {
        return std::nullopt;
    }
    const BigInt numerator_root = BigInt::isqrt(value.numerator());
    const BigInt denominator_root = BigInt::isqrt(value.denominator());
    if (numerator_root * numerator_root != value.numerator() ||
        denominator_root * denominator_root != value.denominator()) {
        return std::nullopt;
    }
    return Rational(numerator_root, denominator_root);
}

// Writes sqrt(value) as factor * sqrt(radicand) with an integer radicand from
// which small square factors (primes below 1000) have been pulled out.
std::pair<Rational, Rational> split_square_factor(const Rational& value) {
    // sqrt(p/q) = sqrt(p*q) / q
    BigInt radicand = value.numerator() * value.denominator();
    BigInt outside(1);
    for (long long prime = 2; prime < 1000; ++prime) {
        bool is_prime = true;
        for (long long divisor = 2; divisor * divisor <= prime; ++divisor) {
            if (prime % divisor == 0) {
                is_prime = false;
                break;
            }
        }
        if (!is_prime) {
            continue;
        }
        const BigInt square(prime * prime);
        while ((radicand % square).is_zero()) {
            radicand = radicand / square;
            outside = outside * BigInt(prime);
        }
    }
    return {Rational(outside, value.denominator()), Rational(radicand, BigInt(1))};
}

// Real number of the form a + b * sqrt(m). For rationals b == 0 and m == 0;
// otherwise m >= 2 is an integer that is not a perfect square.
struct Surd {
    Rational a;
    Rational b;
    BigInt m;
};

Surd rational_surd(const Rational& value) {
    return Surd{value, Rational(0), BigInt(0)};
}

bool is_rational(const Surd& value) {
    return value.b.is_zero();
}

// sign(p + q * sqrt(m)) for m >= 0.
int sign_of(const Rational& p, const Rational& q, const BigInt& m) {
    if (q.is_zero() || m.is_zero()) {
        return p.sign();
    }
    const int p_sign = p.sign();
    const int q_sign = q.sign();
    if (p_sign == 0 || p_sign == q_sign) {
        return q_sign;
    }
    // Opposite signs: the larger magnitude wins; compare squares.
    const Rational p_squared = p * p;
    const Rational q_squared_m = q * q * Rational(m, BigInt(1));
    if (p_squared > q_squared_m) {
        return p_sign;
    }
    if (p_squared < q_squared_m) {
        return q_sign;
    }
    return 0;
}

// Exact sign(x - y).
int compare(const Surd& x, const Surd& y) {
    const Rational p = x.a - y.a;
    if (is_rational(x) && is_rational(y)) {
        return p.sign();
    }
    if (is_rational(y)) {
        return sign_of(p, x.b, x.m);
    }
    if (is_rational(x)) {
        return sign_of(p, -y.b, y.m);
    }
    if (x.m == y.m) {
        return sign_of(p, x.b - y.b, x.m);
    }

    // p + u + v with u = q*sqrt(m), v = r*sqrt(n) and m != n.
    const Rational q = x.b;
    const Rational r = -y.b;
    const Rational m(x.m, BigInt(1));
    const Rational n(y.m, BigInt(1));
    int uv_sign = 0;
    if (q.sign() == r.sign()) {
        uv_sign = q.sign();
    } else {
        const Rational u_squared = q * q * m;
        const Rational v_squared = r * r * n;
        uv_sign = u_squared > v_squared ? q.sign() : (u_squared < v_squared ? r.sign() : 0);
    }
    const int p_sign = p.sign();
    if (uv_sign == 0) {
        return p_sign;
    }
    if (p_sign == 0 || p_sign == uv_sign) {
        return uv_sign;
    }
    // Opposite signs: sign(p^2 - (u + v)^2), where
    // (u + v)^2 = q^2 m + r^2 n + 2 q r sqrt(m n).
    const int difference =
        sign_of(p * p - q * q * m - r * r * n, Rational(-2) * q * r, x.m * y.m);
    if (difference > 0) {
        return p_sign;
    }
    if (difference < 0) {
        return uv_sign;
    }
    return 0;
}

Expr surd_expr(const Surd& value) {
    if (is_rational(value)) {
        return rational_atom(value.a);
    }
    const Expr root = call("sqrt", {rational_atom(Rational(value.m, BigInt(1)))});
    const Expr offset = make_mul(rational_atom(value.b.abs()), root);
    return value.b.sign() > 0 ? make_add(rational_atom(value.a), offset)
                              : make_sub(rational_atom(value.a), offset);
}

struct Root {
    Surd value;
    int multiplicity = 1;
};

// Real roots of a polynomial of degree <= 2 in ascending order, or nullopt
// for higher degrees. The zero polynomial has no isolated roots.
std::optional<std::vector<Root>> real_roots(const Polynomial& polynomial) {
    const int polynomial_degree = degree(polynomial);
    if (polynomial_degree <= 0) {
        return std::vector<Root>{};
    }
    if (polynomial_degree == 1) {
        return std::vector<Root>{
            Root{rational_surd(-coefficient(polynomial, 0) / coefficient(polynomial, 1))}};
    }
    if (polynomial_degree > 2) {
        return std::nullopt;
    }

    const Rational a = coefficient(polynomial, 2);
    const Rational b = coefficient(polynomial, 1);
    const Rational c = coefficient(polynomial, 0);
    const Rational discriminant = b * b - Rational(4) * a * c;
    const Rational twice_a = Rational(2) * a;
    if (discriminant.sign() < 0) {
        return std::vector<Root>{};
    }
    if (discriminant.is_zero()) {
        return std::vector<Root>{Root{rational_surd(-b / twice_a), 2}};
    }
    std::vector<Root> roots;
    if (const auto root_discriminant = exact_sqrt(discriminant)) {
        roots.push_back(Root{rational_surd((-b - *root_discriminant) / twice_a)});
        roots.push_back(Root{rational_surd((-b + *root_discriminant) / twice_a)});
    } else {
        // Roots are center -+ spread * sqrt(radicand).
        const auto [factor, radicand] = split_square_factor(discriminant);
        const Rational center = -b / twice_a;
        const Rational spread = (factor / twice_a).abs();
        roots.push_back(Root{Surd{center, -spread, radicand.numerator()}});
        roots.push_back(Root{Surd{center, spread, radicand.numerator()}});
    }
    std::sort(roots.begin(), roots.end(), [](const Root& lhs, const Root& rhs) {
        return compare(lhs.value, rhs.value) < 0;
    });
    return roots;
}

std::vector<ConstraintSolution> solve_polynomial_equality_roots(
    const Constraint& constraint,
    const std::string& variable) {
    if (constraint.op != RelationOp::Equal) {
        return {};
    }

    const auto lhs = rational_from_expr(constraint.lhs, variable);
    const auto rhs = rational_from_expr(constraint.rhs, variable);
    if (!lhs.has_value() || !rhs.has_value()) {
        return {};
    }

    // Roots of lhs - rhs, as a reduced rational function, are the roots of its
    // numerator; common factors such as a shared denominator cancel first.
    const Polynomial equation = sub_rational(*lhs, *rhs).numerator;
    const auto roots = real_roots(equation);
    if (!roots.has_value()) {
        return {};
    }

    std::vector<ConstraintSolution> solutions;
    for (const auto& root : *roots) {
        if (is_rational(root.value)) {
            // Evaluating the original expressions rejects roots at which any
            // division in them is by zero.
            if (!constraint_satisfied_at(constraint, variable, root.value.a)) {
                continue;
            }
        } else if (div_mod_poly(lhs->denominator, equation).second.coefficients.empty() ||
                   div_mod_poly(rhs->denominator, equation).second.coefficients.empty()) {
            // The quadratic is irreducible over the rationals, so a denominator
            // vanishes at its roots exactly when the quadratic divides it.
            continue;
        }
        solutions.push_back(ConstraintSolution{RelationOp::Equal, surd_expr(root.value)});
    }
    return solutions;
}

bool constraint_holds(RelationOp op, const Rational& lhs, const Rational& rhs) {
    switch (op) {
    case RelationOp::Less:
        return lhs < rhs;
    case RelationOp::LessEqual:
        return lhs <= rhs;
    case RelationOp::Greater:
        return lhs > rhs;
    case RelationOp::GreaterEqual:
        return lhs >= rhs;
    case RelationOp::Equal:
        break;
    }
    return lhs == rhs;
}

bool constraint_satisfied_at(const Constraint& constraint,
                             const std::string& variable,
                             const Rational& variable_value) {
    const auto lhs = evaluate_exact(constraint.lhs, variable, variable_value);
    const auto rhs = evaluate_exact(constraint.rhs, variable, variable_value);
    if (!lhs.has_value() || !rhs.has_value()) {
        return false;
    }
    return constraint_holds(constraint.op, *lhs, *rhs);
}

struct LinearExpression {
    Rational constant;
    std::map<std::string, Rational> coefficients;
};

bool has_variable_terms(const LinearExpression& expression) {
    return !expression.coefficients.empty();
}

void add_coefficient(LinearExpression& expression,
                     const std::string& variable,
                     const Rational& value) {
    Rational& slot = expression.coefficients[variable];
    slot = slot + value;
    if (slot.is_zero()) {
        expression.coefficients.erase(variable);
    }
}

LinearExpression scale_linear(LinearExpression expression, const Rational& factor) {
    expression.constant = expression.constant * factor;
    if (factor.is_zero()) {
        expression.coefficients.clear();
        return expression;
    }
    for (auto& [_, coefficient_value] : expression.coefficients) {
        coefficient_value = coefficient_value * factor;
    }
    return expression;
}

LinearExpression add_linear(LinearExpression lhs, const LinearExpression& rhs) {
    lhs.constant = lhs.constant + rhs.constant;
    for (const auto& [variable, coefficient_value] : rhs.coefficients) {
        add_coefficient(lhs, variable, coefficient_value);
    }
    return lhs;
}

std::optional<LinearExpression> mul_linear(const LinearExpression& lhs,
                                           const LinearExpression& rhs) {
    const bool lhs_has_variables = has_variable_terms(lhs);
    const bool rhs_has_variables = has_variable_terms(rhs);
    if (lhs_has_variables && rhs_has_variables) {
        return std::nullopt;
    }
    if (lhs_has_variables) {
        return scale_linear(lhs, rhs.constant);
    }
    return scale_linear(rhs, lhs.constant);
}

// Constant divisor of a linear expression, or nullopt if it has variable
// terms or is zero.
std::optional<Rational> constant_divisor(const LinearExpression& value) {
    if (has_variable_terms(value) || value.constant.is_zero()) {
        return std::nullopt;
    }
    return value.constant;
}

std::optional<LinearExpression> linear_from_expr(const Expr& expr) {
    if (expr.is_atom()) {
        Rational value;
        if (numeric_value(expr, value)) {
            return LinearExpression{value, {}};
        }
        return LinearExpression{Rational(0), {{expr.op, Rational(1)}}};
    }

    if (expr.op == "neg" && expr.args.size() == 1) {
        auto value = linear_from_expr(expr.args[0]);
        if (!value.has_value()) {
            return std::nullopt;
        }
        return scale_linear(*value, Rational(-1));
    }
    if (expr.op == "inv" && expr.args.size() == 1) {
        auto value = linear_from_expr(expr.args[0]);
        if (!value.has_value()) {
            return std::nullopt;
        }
        const auto divisor = constant_divisor(*value);
        if (!divisor.has_value()) {
            return std::nullopt;
        }
        return LinearExpression{Rational(1) / *divisor, {}};
    }
    if (expr.op == "add") {
        LinearExpression result;
        for (const auto& arg : expr.args) {
            auto value = linear_from_expr(arg);
            if (!value.has_value()) {
                return std::nullopt;
            }
            result = add_linear(std::move(result), *value);
        }
        return result;
    }
    if (expr.op == "sub" && expr.args.size() == 2) {
        auto lhs = linear_from_expr(expr.args[0]);
        auto rhs = linear_from_expr(expr.args[1]);
        if (!lhs.has_value() || !rhs.has_value()) {
            return std::nullopt;
        }
        return add_linear(*lhs, scale_linear(*rhs, Rational(-1)));
    }
    if (expr.op == "mul") {
        LinearExpression result{Rational(1), {}};
        for (const auto& arg : expr.args) {
            auto value = linear_from_expr(arg);
            if (!value.has_value()) {
                return std::nullopt;
            }
            auto product = mul_linear(result, *value);
            if (!product.has_value()) {
                return std::nullopt;
            }
            result = std::move(*product);
        }
        return result;
    }
    if (expr.op == "div" && expr.args.size() == 2) {
        auto numerator = linear_from_expr(expr.args[0]);
        auto denominator = linear_from_expr(expr.args[1]);
        if (!numerator.has_value() || !denominator.has_value()) {
            return std::nullopt;
        }
        const auto divisor = constant_divisor(*denominator);
        if (!divisor.has_value()) {
            return std::nullopt;
        }
        return scale_linear(*numerator, Rational(1) / *divisor);
    }
    if (expr.op == "par") {
        Rational conductance;
        for (const auto& arg : expr.args) {
            auto value = linear_from_expr(arg);
            if (!value.has_value()) {
                return std::nullopt;
            }
            const auto divisor = constant_divisor(*value);
            if (!divisor.has_value()) {
                return std::nullopt;
            }
            conductance = conductance + Rational(1) / *divisor;
        }
        if (conductance.is_zero()) {
            return std::nullopt;
        }
        return LinearExpression{Rational(1) / conductance, {}};
    }
    if (expr.op == "vdiv" && expr.args.size() == 3) {
        auto input = linear_from_expr(expr.args[0]);
        auto top = linear_from_expr(expr.args[1]);
        auto bottom = linear_from_expr(expr.args[2]);
        if (!input.has_value() || !top.has_value() || !bottom.has_value() ||
            has_variable_terms(*top) || has_variable_terms(*bottom)) {
            return std::nullopt;
        }
        const Rational denominator = top->constant + bottom->constant;
        if (denominator.is_zero()) {
            return std::nullopt;
        }
        return scale_linear(*input, bottom->constant / denominator);
    }

    return std::nullopt;
}

std::optional<ConstraintSolution> solve_linear_equalities_for(
    const std::vector<Constraint>& constraints,
    const std::string& variable) {
    std::vector<LinearExpression> equations;
    equations.reserve(constraints.size());
    std::vector<std::string> variables;
    for (const auto& constraint : constraints) {
        if (constraint.op != RelationOp::Equal) {
            return std::nullopt;
        }
        auto lhs = linear_from_expr(constraint.lhs);
        auto rhs = linear_from_expr(constraint.rhs);
        if (!lhs.has_value() || !rhs.has_value()) {
            return std::nullopt;
        }
        auto equation = add_linear(*lhs, scale_linear(*rhs, Rational(-1)));
        for (const auto& [name, _] : equation.coefficients) {
            if (std::find(variables.begin(), variables.end(), name) ==
                variables.end()) {
                variables.push_back(name);
            }
        }
        equations.push_back(std::move(equation));
    }

    if (variables.empty() ||
        std::find(variables.begin(), variables.end(), variable) == variables.end()) {
        return std::nullopt;
    }
    std::sort(variables.begin(), variables.end());

    const std::size_t column_count = variables.size();
    std::vector<std::vector<Rational>> matrix;
    matrix.reserve(equations.size());
    for (const auto& equation : equations) {
        std::vector<Rational> row(column_count + 1);
        for (std::size_t i = 0; i < column_count; ++i) {
            const auto found = equation.coefficients.find(variables[i]);
            if (found != equation.coefficients.end()) {
                row[i] = found->second;
            }
        }
        row[column_count] = -equation.constant;
        matrix.push_back(std::move(row));
    }

    // Exact Gauss-Jordan elimination: any non-zero pivot is as good as another.
    std::size_t rank = 0;
    std::vector<std::size_t> pivot_columns;
    for (std::size_t column = 0; column < column_count && rank < matrix.size();
         ++column) {
        std::size_t pivot = rank;
        while (pivot < matrix.size() && matrix[pivot][column].is_zero()) {
            ++pivot;
        }
        if (pivot == matrix.size()) {
            continue;
        }
        std::swap(matrix[rank], matrix[pivot]);

        const Rational pivot_value = matrix[rank][column];
        for (std::size_t col = column; col <= column_count; ++col) {
            matrix[rank][col] = matrix[rank][col] / pivot_value;
        }
        for (std::size_t row = 0; row < matrix.size(); ++row) {
            if (row == rank || matrix[row][column].is_zero()) {
                continue;
            }
            const Rational factor = matrix[row][column];
            for (std::size_t col = column; col <= column_count; ++col) {
                matrix[row][col] = matrix[row][col] - factor * matrix[rank][col];
            }
        }

        pivot_columns.push_back(column);
        ++rank;
    }

    for (const auto& row : matrix) {
        const bool all_zero = std::all_of(
            row.begin(), row.begin() + static_cast<std::ptrdiff_t>(column_count),
            [](const Rational& value) { return value.is_zero(); });
        if (all_zero && !row[column_count].is_zero()) {
            return std::nullopt;
        }
    }
    if (rank < column_count) {
        return std::nullopt;
    }

    const auto variable_column =
        static_cast<std::size_t>(std::find(variables.begin(), variables.end(),
                                           variable) -
                                 variables.begin());
    for (std::size_t row = 0; row < pivot_columns.size(); ++row) {
        if (pivot_columns[row] == variable_column) {
            return ConstraintSolution{RelationOp::Equal,
                                      rational_atom(matrix[row][column_count])};
        }
    }
    return std::nullopt;
}

std::optional<Rational> solution_numeric_value(const ConstraintSolution& solution,
                                               const std::string& variable) {
    return evaluate_exact(solution.value, variable, Rational(0));
}

struct Endpoint {
    Surd value;
    bool closed = false;
};

// A connected subset of the real line; a missing bound is infinite.
struct Span {
    std::optional<Endpoint> lower;
    std::optional<Endpoint> upper;
};

// Disjoint spans in ascending order.
using SpanSet = std::vector<Span>;

bool includes_when(RelationOp op, int sign) {
    switch (op) {
    case RelationOp::Less:
    case RelationOp::LessEqual:
        return sign < 0;
    case RelationOp::Greater:
    case RelationOp::GreaterEqual:
        return sign > 0;
    case RelationOp::Equal:
        break;
    }
    return sign == 0;
}

bool is_strict(RelationOp op) {
    return op == RelationOp::Less || op == RelationOp::Greater;
}

// Exact solution set of a one-variable inequality whose sides are rational
// functions of the variable, by a sign chart of lhs - rhs = N / D: the sign
// changes only at odd-multiplicity zeros of N and poles (zeros of D).
std::optional<SpanSet> inequality_spans(const Constraint& constraint,
                                        const std::string& variable) {
    const auto lhs = rational_from_expr(constraint.lhs, variable);
    const auto rhs = rational_from_expr(constraint.rhs, variable);
    if (!lhs.has_value() || !rhs.has_value()) {
        return std::nullopt;
    }
    const RationalPolynomial difference = sub_rational(*lhs, *rhs);
    if (difference.numerator.coefficients.empty()) {
        // lhs == rhs everywhere: non-strict relations hold for every value.
        if (is_strict(constraint.op)) {
            return SpanSet{};
        }
        return SpanSet{Span{}};
    }

    const auto zeros = real_roots(difference.numerator);
    const auto poles = real_roots(difference.denominator);
    if (!zeros.has_value() || !poles.has_value()) {
        return std::nullopt;
    }

    struct Point {
        Surd value;
        int multiplicity;
        bool pole;
    };
    std::vector<Point> points;
    for (const auto& root : *zeros) {
        points.push_back(Point{root.value, root.multiplicity, false});
    }
    for (const auto& root : *poles) {
        points.push_back(Point{root.value, root.multiplicity, true});
    }
    // N and D are coprime after reduction, so no point is both.
    std::sort(points.begin(), points.end(), [](const Point& lhs_point, const Point& rhs_point) {
        return compare(lhs_point.value, rhs_point.value) < 0;
    });

    // Sign on each open interval, from the right: at +infinity it is the sign
    // of the leading coefficients, and it flips across odd multiplicities.
    const auto leading = [](const Polynomial& polynomial) {
        return coefficient(polynomial, static_cast<std::size_t>(degree(polynomial)));
    };
    std::vector<int> interval_signs(points.size() + 1);
    interval_signs.back() =
        leading(difference.numerator).sign() * leading(difference.denominator).sign();
    for (std::size_t i = points.size(); i-- > 0;) {
        interval_signs[i] = points[i].multiplicity % 2 == 1 ? -interval_signs[i + 1]
                                                            : interval_signs[i + 1];
    }

    // Sweep interval 0, point 0, interval 1, ..., merging included pieces.
    SpanSet spans;
    std::optional<Span> open;
    for (std::size_t i = 0; i <= points.size(); ++i) {
        const bool interval_included = includes_when(constraint.op, interval_signs[i]);
        if (interval_included && !open.has_value()) {
            open = Span{};
            if (i > 0) {
                open->lower = Endpoint{points[i - 1].value, false};
            }
        } else if (!interval_included && open.has_value()) {
            // The span ended at the point before this interval, included.
            open->upper = Endpoint{points[i - 1].value, true};
            spans.push_back(*open);
            open.reset();
        }
        if (i == points.size()) {
            break;
        }

        const bool point_included = !points[i].pole && !is_strict(constraint.op);
        if (point_included && !open.has_value()) {
            open = Span{Endpoint{points[i].value, true}, std::nullopt};
        } else if (!point_included && open.has_value()) {
            open->upper = Endpoint{points[i].value, false};
            spans.push_back(*open);
            open.reset();
        }
    }
    if (open.has_value()) {
        spans.push_back(*open);
    }
    return spans;
}

// The tighter of two lower (or upper) bounds; nullopt means unbounded.
std::optional<Endpoint> tighter(const std::optional<Endpoint>& lhs,
                                const std::optional<Endpoint>& rhs,
                                bool lower) {
    if (!lhs.has_value()) {
        return rhs;
    }
    if (!rhs.has_value()) {
        return lhs;
    }
    const int order = compare(lhs->value, rhs->value);
    if (order == 0) {
        return Endpoint{lhs->value, lhs->closed && rhs->closed};
    }
    return (order > 0) == lower ? lhs : rhs;
}

bool is_empty(const Span& span) {
    if (!span.lower.has_value() || !span.upper.has_value()) {
        return false;
    }
    const int order = compare(span.lower->value, span.upper->value);
    return order > 0 || (order == 0 && !(span.lower->closed && span.upper->closed));
}

SpanSet intersect(const SpanSet& lhs, const SpanSet& rhs) {
    SpanSet result;
    for (const auto& left : lhs) {
        for (const auto& right : rhs) {
            Span span{tighter(left.lower, right.lower, true),
                      tighter(left.upper, right.upper, false)};
            if (!is_empty(span)) {
                result.push_back(std::move(span));
            }
        }
    }
    // Pieces of two sorted disjoint sets are disjoint; restore the order.
    std::sort(result.begin(), result.end(), [](const Span& a, const Span& b) {
        if (!a.lower.has_value()) {
            return b.lower.has_value();
        }
        return b.lower.has_value() && compare(a.lower->value, b.lower->value) < 0;
    });
    return result;
}

SolutionSet solution_set_from_spans(const SpanSet& spans) {
    if (spans.empty()) {
        return SolutionSet{SolutionKind::NoSolution, {}};
    }
    if (spans.size() == 1 && !spans[0].lower.has_value() && !spans[0].upper.has_value()) {
        return SolutionSet{SolutionKind::AllValues, {}};
    }

    SolutionSet result{SolutionKind::Solved, {}};
    for (const auto& span : spans) {
        if (span.lower.has_value() && span.upper.has_value() &&
            compare(span.lower->value, span.upper->value) == 0) {
            result.terms.push_back(
                ConstraintSolution{RelationOp::Equal, surd_expr(span.lower->value)});
            continue;
        }
        bool joins = false;
        if (span.lower.has_value()) {
            result.terms.push_back(ConstraintSolution{
                span.lower->closed ? RelationOp::GreaterEqual : RelationOp::Greater,
                surd_expr(span.lower->value)});
            joins = true;
        }
        if (span.upper.has_value()) {
            result.terms.push_back(ConstraintSolution{
                span.upper->closed ? RelationOp::LessEqual : RelationOp::Less,
                surd_expr(span.upper->value), joins});
        }
    }
    return result;
}

std::optional<std::size_t> single_variable_arg(const std::vector<Expr>& args,
                                               const std::string& variable) {
    std::optional<std::size_t> found;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (!contains_variable(args[i], variable)) {
            continue;
        }
        if (found.has_value()) {
            return std::nullopt;
        }
        found = i;
    }
    return found;
}

Expr sum_except(const std::vector<Expr>& args, std::size_t skip) {
    Expr result = atom("0");
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i != skip) {
            result = make_add(std::move(result), args[i]);
        }
    }
    return result;
}

Expr product_except(const std::vector<Expr>& args, std::size_t skip) {
    Expr result = atom("1");
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i != skip) {
            result = make_mul(std::move(result), args[i]);
        }
    }
    return result;
}

Expr parallel_target_for_arg(const std::vector<Expr>& args,
                             std::size_t variable_arg,
                             const Expr& target) {
    Expr other_conductance = atom("0");
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i != variable_arg) {
            other_conductance =
                make_add(std::move(other_conductance), make_inv(args[i]));
        }
    }
    return make_inv(make_sub(make_inv(target), std::move(other_conductance)));
}

std::optional<Expr> isolate(Expr lhs, Expr rhs, const std::string& variable) {
    lhs = simplify_expr(lhs);
    rhs = simplify_expr(rhs);

    if (lhs.is_atom() && lhs.op == variable) {
        return rhs;
    }

    const bool lhs_contains = contains_variable(lhs, variable);
    const bool rhs_contains = contains_variable(rhs, variable);
    if (!lhs_contains && rhs_contains) {
        return isolate(std::move(rhs), std::move(lhs), variable);
    }
    if (!lhs_contains || lhs.is_atom()) {
        return std::nullopt;
    }

    if (lhs.op == "neg" && lhs.args.size() == 1) {
        return isolate(lhs.args[0], make_neg(std::move(rhs)), variable);
    }
    if (lhs.op == "inv" && lhs.args.size() == 1) {
        return isolate(lhs.args[0], make_inv(std::move(rhs)), variable);
    }
    if (lhs.op == "add") {
        const auto variable_arg = single_variable_arg(lhs.args, variable);
        if (!variable_arg.has_value()) {
            return std::nullopt;
        }
        return isolate(lhs.args[*variable_arg],
                       make_sub(std::move(rhs), sum_except(lhs.args, *variable_arg)),
                       variable);
    }
    if (lhs.op == "mul") {
        const auto variable_arg = single_variable_arg(lhs.args, variable);
        if (!variable_arg.has_value()) {
            return std::nullopt;
        }
        return isolate(lhs.args[*variable_arg],
                       make_div(std::move(rhs),
                                product_except(lhs.args, *variable_arg)),
                       variable);
    }
    if (lhs.op == "sub" && lhs.args.size() == 2) {
        const bool left_contains = contains_variable(lhs.args[0], variable);
        const bool right_contains = contains_variable(lhs.args[1], variable);
        if (left_contains == right_contains) {
            return std::nullopt;
        }
        if (left_contains) {
            return isolate(lhs.args[0], make_add(std::move(rhs), lhs.args[1]),
                           variable);
        }
        return isolate(lhs.args[1], make_sub(lhs.args[0], std::move(rhs)),
                       variable);
    }
    if (lhs.op == "div" && lhs.args.size() == 2) {
        const bool numerator_contains = contains_variable(lhs.args[0], variable);
        const bool denominator_contains = contains_variable(lhs.args[1], variable);
        if (numerator_contains == denominator_contains) {
            return std::nullopt;
        }
        if (numerator_contains) {
            return isolate(lhs.args[0], make_mul(std::move(rhs), lhs.args[1]),
                           variable);
        }
        return isolate(lhs.args[1], make_div(lhs.args[0], std::move(rhs)),
                       variable);
    }
    if (lhs.op == "par") {
        const auto variable_arg = single_variable_arg(lhs.args, variable);
        if (!variable_arg.has_value()) {
            return std::nullopt;
        }
        return isolate(lhs.args[*variable_arg],
                       parallel_target_for_arg(lhs.args, *variable_arg, rhs),
                       variable);
    }

    return std::nullopt;
}

} // namespace

namespace {

SolutionSet solve_single_constraint(const Constraint& constraint,
                                    const std::string& variable) {
    if (constraint.op != RelationOp::Equal) {
        const auto spans = inequality_spans(constraint, variable);
        if (!spans.has_value()) {
            return SolutionSet{SolutionKind::Unsupported, {}};
        }
        return solution_set_from_spans(*spans);
    }

    // Equations in the variable alone: classify through lhs - rhs = N / D.
    const auto lhs = rational_from_expr(constraint.lhs, variable);
    const auto rhs = rational_from_expr(constraint.rhs, variable);
    if (lhs.has_value() && rhs.has_value()) {
        const Polynomial numerator = sub_rational(*lhs, *rhs).numerator;
        if (numerator.coefficients.empty()) {
            return SolutionSet{SolutionKind::AllValues, {}};
        }
        if (degree(numerator) == 0) {
            return SolutionSet{SolutionKind::NoSolution, {}};
        }
        if (degree(numerator) > 2) {
            return SolutionSet{SolutionKind::Unsupported, {}};
        }
        auto roots = solve_polynomial_equality_roots(constraint, variable);
        if (roots.empty()) {
            return SolutionSet{SolutionKind::NoSolution, {}};
        }
        return SolutionSet{SolutionKind::Solved, std::move(roots)};
    }

    // Equations with other symbols: isolate the variable symbolically.
    auto boundary = isolate(constraint.lhs, constraint.rhs, variable);
    if (!boundary.has_value()) {
        return SolutionSet{SolutionKind::Unsupported, {}};
    }
    Expr value = simplify_expr(*boundary);
    if (contains_variable(value, variable)) {
        // Isolation moved the variable without eliminating it.
        return SolutionSet{SolutionKind::Unsupported, {}};
    }
    return SolutionSet{SolutionKind::Solved,
                       {ConstraintSolution{RelationOp::Equal, std::move(value)}}};
}

} // namespace

SolutionSet solve_constraint_set(const std::vector<Constraint>& constraints,
                                 const std::string& variable) {
    if (constraints.empty()) {
        return SolutionSet{SolutionKind::Unsupported, {}};
    }
    if (constraints.size() == 1) {
        return solve_single_constraint(constraints.front(), variable);
    }
    if (const auto linear_solution =
            solve_linear_equalities_for(constraints, variable)) {
        return SolutionSet{SolutionKind::Solved, {*linear_solution}};
    }

    std::vector<Constraint> active_constraints;
    active_constraints.reserve(constraints.size());
    for (const auto& constraint : constraints) {
        const bool constant_constraint =
            !contains_variable(constraint.lhs, variable) &&
            !contains_variable(constraint.rhs, variable);
        if (!constant_constraint) {
            active_constraints.push_back(constraint);
            continue;
        }
        if (!constraint_satisfied_at(constraint, variable, Rational(0))) {
            return SolutionSet{SolutionKind::NoSolution, {}};
        }
    }
    if (active_constraints.empty()) {
        return SolutionSet{SolutionKind::Unsupported, {}};
    }
    if (active_constraints.size() == 1) {
        return solve_single_constraint(active_constraints.front(), variable);
    }

    const auto first_equality =
        std::find_if(active_constraints.begin(), active_constraints.end(),
                     [](const Constraint& constraint) {
                         return constraint.op == RelationOp::Equal;
                     });
    if (first_equality != active_constraints.end()) {
        // Candidates from one equality, kept if they satisfy every constraint.
        const auto candidates = solve_single_constraint(*first_equality, variable);
        if (candidates.kind != SolutionKind::Solved) {
            return SolutionSet{SolutionKind::Unsupported, {}};
        }
        std::vector<ConstraintSolution> solutions;
        for (const auto& candidate : candidates.terms) {
            const auto value = solution_numeric_value(candidate, variable);
            if (!value.has_value()) {
                continue;
            }
            const bool satisfies_all_constraints = std::all_of(
                active_constraints.begin(), active_constraints.end(),
                [&](const Constraint& constraint) {
                    return constraint_satisfied_at(constraint, variable, *value);
                });
            if (satisfies_all_constraints) {
                solutions.push_back(ConstraintSolution{RelationOp::Equal, rational_atom(*value)});
            }
        }
        if (solutions.empty()) {
            return SolutionSet{SolutionKind::NoSolution, {}};
        }
        return SolutionSet{SolutionKind::Solved, std::move(solutions)};
    }

    SpanSet combined{Span{}};
    for (const auto& constraint : active_constraints) {
        const auto spans = inequality_spans(constraint, variable);
        if (!spans.has_value()) {
            return SolutionSet{SolutionKind::Unsupported, {}};
        }
        combined = intersect(combined, *spans);
    }
    return solution_set_from_spans(combined);
}

std::vector<ConstraintSolution> solve_constraint_for(const Constraint& constraint,
                                                     const std::string& variable) {
    return solve_constraints_for({constraint}, variable);
}

std::vector<ConstraintSolution> solve_constraints_for(
    const std::vector<Constraint>& constraints,
    const std::string& variable) {
    auto result = solve_constraint_set(constraints, variable);
    if (result.kind != SolutionKind::Solved) {
        return {};
    }
    return std::move(result.terms);
}

} // namespace analog
