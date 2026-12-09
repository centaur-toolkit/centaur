// These tests rely on assert(); keep it active in Release builds.
#undef NDEBUG

#include "centaur/polynomial.h"

#include <cassert>
#include <map>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using analog::BigInt;
using analog::Monomial;
using analog::MonomialLess;
using analog::Polynomial;
using analog::Rational;
using analog::RationalFunction;

Polynomial constant(long long value) {
    return Polynomial(Rational(value));
}

Polynomial var(int id) {
    return Polynomial::variable(id);
}

Rational evaluate(const Polynomial& polynomial, const std::vector<Rational>& point) {
    Rational total;
    for (const auto& [monomial, coefficient] : polynomial.terms()) {
        Rational product = coefficient;
        for (const auto& [id, exponent] : monomial) {
            for (int i = 0; i < exponent; ++i) {
                product = product * point[static_cast<std::size_t>(id)];
            }
        }
        total = total + product;
    }
    return total;
}

bool divides(const Polynomial& divisor, const Polynomial& dividend) {
    return Polynomial::divide_exact(dividend, divisor).has_value();
}

void test_monomials() {
    const Monomial x = {{0, 1}};
    const Monomial y = {{1, 1}};
    const Monomial xy = {{0, 1}, {1, 1}};
    const Monomial x2 = {{0, 2}};
    const MonomialLess less;
    // x > y, and the order respects multiplication.
    assert(less(y, x) && !less(x, y));
    assert(less(x, xy) && less(xy, x2) && less(Monomial{}, y));
    assert(analog::monomial_product(x, y) == xy);
    assert(analog::monomial_product(x, x) == x2);
    assert(analog::monomial_quotient(xy, x) == y);
    assert(analog::monomial_quotient(x2, x) == x);
    assert(!analog::monomial_quotient(x, y).has_value());
    assert(!analog::monomial_quotient(x, x2).has_value());
    assert(analog::monomial_gcd(xy, x2) == x);
    assert(analog::monomial_gcd(x, y).empty());
}

void test_polynomial_arithmetic() {
    const Polynomial x = var(0);
    const Polynomial y = var(1);
    const Polynomial square = (x + y) * (x + y);
    assert(square == x * x + constant(2) * x * y + y * y);
    assert((square - square).is_zero());
    assert((x - x).is_zero() && (x - x).is_constant());
    assert(constant(7).is_constant() && !x.is_constant());
    assert(constant(1).is_one() && !constant(2).is_one() && !x.is_one());
    assert(square.term_count() == 3);
    assert(square.degree_in(0) == 2 && square.degree_in(5) == 0);
    assert((x * y + y).variables() == (std::set<int>{0, 1}));

    assert(*Polynomial::divide_exact(square, x + y) == x + y);
    assert(*Polynomial::divide_exact(x * x - y * y, x - y) == x + y);
    assert(*Polynomial::divide_exact(constant(6) * x * y, constant(3) * x) ==
           constant(2) * y);
    assert(!Polynomial::divide_exact(x * x + y * y, x + y).has_value());
    assert(!Polynomial::divide_exact(x, y).has_value());
    assert(!Polynomial::divide_exact(constant(1), x + y).has_value());
    assert(Polynomial::divide_exact(Polynomial(), x + y)->is_zero());
    bool threw = false;
    try {
        (void)Polynomial::divide_exact(x, Polynomial());
    } catch (const std::domain_error&) {
        threw = true;
    }
    assert(threw);

    // content/primitive: coprime integers with a positive leading coefficient.
    const Polynomial scaled = (constant(-6) * x + constant(9) * y).scaled(Rational(BigInt(1), BigInt(4)));
    assert(scaled.content() == Rational(BigInt(-3), BigInt(4)));
    assert(scaled.primitive() == constant(2) * x - constant(3) * y);
    assert((x * x * y + x * y * y).monomial_content() == (Monomial{{0, 1}, {1, 1}}));
    assert((x + constant(1)).monomial_content().empty());
}

void test_gcd() {
    const Polynomial x = var(0);
    const Polynomial y = var(1);
    const Polynomial z = var(2);
    const Polynomial one = constant(1);

    assert(Polynomial::gcd(x * x - y * y, x * x + constant(2) * x * y + y * y) == x + y);
    assert(Polynomial::gcd((x + y) * (z + one), (x + y) * (z - one)) == x + y);
    assert(Polynomial::gcd(constant(6) * x * x * y, constant(4) * x * y * y * z) == x * y);
    assert(Polynomial::gcd(x, y).is_one());
    assert(Polynomial::gcd(x + one, x + constant(2)).is_one());
    assert(Polynomial::gcd(x + y, z + one).is_one());
    assert(Polynomial::gcd(Polynomial(), constant(-3) * x) == x);
    assert(Polynomial::gcd(Polynomial(), Polynomial()).is_zero());
    assert(Polynomial::gcd(constant(5), x).is_one());
    // The result is primitive whatever the scaling of the inputs.
    assert(Polynomial::gcd((x + y).scaled(Rational(BigInt(-7), BigInt(3))),
                           (x + y) * z) == x + y);
    // A common factor hidden behind a variable that only one side has.
    assert(Polynomial::gcd(z * (x + y) + (x + y), (x + y) * (x - y)) == x + y);
    // The spanning-tree style denominators that circuits produce.
    const Polynomial ladder = x * y + x * z + y * z;
    assert(Polynomial::gcd(ladder * (x + y), ladder * z) == ladder);
}

void test_random_gcd() {
    std::mt19937 rng(20240607);
    auto random_polynomial = [&](int max_terms) {
        Polynomial result;
        const int terms = 1 + static_cast<int>(rng() % static_cast<unsigned>(max_terms));
        for (int i = 0; i < terms; ++i) {
            Monomial monomial;
            for (int variable = 0; variable < 4; ++variable) {
                const int exponent = static_cast<int>(rng() % 3);
                if (exponent > 0 && rng() % 2 == 0) {
                    monomial.emplace_back(variable, exponent);
                }
            }
            const long long coefficient = static_cast<long long>(rng() % 9) - 4;
            result = result + Polynomial::term(Rational(coefficient), monomial);
        }
        return result;
    };

    int nontrivial = 0;
    for (int trial = 0; trial < 200; ++trial) {
        const Polynomial a = random_polynomial(3);
        const Polynomial b = random_polynomial(3);
        const Polynomial c = random_polynomial(3);
        if (a.is_zero() || b.is_zero() || c.is_zero()) {
            continue;
        }
        const Polynomial f = a * c;
        const Polynomial g = b * c;
        const Polynomial d = Polynomial::gcd(f, g);
        // d divides both, the shared factor divides d, and nothing is left.
        assert(divides(d, f) && divides(d, g));
        assert(divides(c, d));
        assert(d == d.primitive());
        assert(Polynomial::gcd(*Polynomial::divide_exact(f, d),
                               *Polynomial::divide_exact(g, d))
                   .is_one());
        assert(Polynomial::gcd(g, f) == d);
        if (!c.is_constant()) {
            ++nontrivial;
        }
    }
    assert(nontrivial > 100);
}

void test_rational_functions() {
    const Polynomial x = var(0);
    const Polynomial y = var(1);
    const Polynomial one = constant(1);

    // Canonical form: equal functions have equal representations.
    assert(RationalFunction(x * x - one, x - one) == RationalFunction(x + one));
    assert(RationalFunction(constant(2) * x, constant(4) * y) ==
           RationalFunction(x, constant(2) * y));
    assert(RationalFunction(x, -y) == RationalFunction(-x, y));
    assert(RationalFunction(Polynomial(), x + y).is_zero());
    assert(RationalFunction(Polynomial(), x + y).denominator().is_one());
    assert(RationalFunction(x * y, y).is_polynomial());

    const RationalFunction r1(x, x + y);
    const RationalFunction r2(y, x + y);
    assert(r1 + r2 == RationalFunction(Rational(1)));
    assert((r1 - r1).is_zero());
    assert(r1 * r1.inverse() == RationalFunction(Rational(1)));
    assert(r1 / r2 == RationalFunction(x, y));
    assert(-r1 + r1 == RationalFunction());

    // Parallel resistors: 1 / (1/x + 1/y) = x y / (x + y).
    const RationalFunction gx = RationalFunction(x).inverse();
    const RationalFunction gy = RationalFunction(y).inverse();
    assert((gx + gy).inverse() == RationalFunction(x * y, x + y));

    bool threw = false;
    try {
        (void)(r1 / RationalFunction());
    } catch (const std::domain_error&) {
        threw = true;
    }
    assert(threw);
    threw = false;
    try {
        RationalFunction bad(x, Polynomial());
    } catch (const std::domain_error&) {
        threw = true;
    }
    assert(threw);
}

void test_random_rational_functions() {
    std::mt19937 rng(77);
    auto random_polynomial = [&]() {
        Polynomial result;
        // Two terms keep the degrees, and so the sanitizer-build run time, low.
        for (int i = 0; i < 2; ++i) {
            Monomial monomial;
            for (int variable = 0; variable < 3; ++variable) {
                if (rng() % 2 == 0) {
                    monomial.emplace_back(variable, 1 + static_cast<int>(rng() % 2));
                }
            }
            result = result +
                     Polynomial::term(Rational(static_cast<long long>(rng() % 7) - 3), monomial);
        }
        return result;
    };
    auto random_function = [&]() {
        Polynomial denominator = random_polynomial();
        if (denominator.is_zero()) {
            denominator = constant(1);
        }
        return RationalFunction(random_polynomial(), denominator);
    };
    auto value_at = [](const RationalFunction& f, const std::vector<Rational>& point) {
        return evaluate(f.numerator(), point) / evaluate(f.denominator(), point);
    };

    const std::vector<Rational> point = {Rational(BigInt(7), BigInt(3)),
                                         Rational(BigInt(-11), BigInt(5)),
                                         Rational(BigInt(13), BigInt(2))};
    int checked = 0;
    for (int trial = 0; trial < 120; ++trial) {
        const RationalFunction f = random_function();
        const RationalFunction g = random_function();
        if (evaluate(f.denominator(), point).is_zero() ||
            evaluate(g.denominator(), point).is_zero()) {
            continue;
        }
        // Results agree with pointwise arithmetic...
        assert(value_at(f + g, point) == value_at(f, point) + value_at(g, point));
        assert(value_at(f * g, point) == value_at(f, point) * value_at(g, point));
        // ...and are canonical, so algebraic identities hold structurally.
        assert((f + g) - g == f);
        assert(f + g == g + f);
        assert(f * g == g * f);
        assert(Polynomial::gcd((f + g).numerator(), (f + g).denominator()).is_one());
        assert(Polynomial::gcd((f * g).numerator(), (f * g).denominator()).is_one());
        if (!g.is_zero()) {
            assert((f * g) / g == f);
            assert((f / g) * g == f);
        }
        ++checked;
    }
    assert(checked > 80);
}

void test_work_limit() {
    const Polynomial sum = var(0) + var(1) + var(2) + var(3);
    bool threw = false;
    try {
        analog::PolynomialWorkLimit limit(100);
        Polynomial power = sum;
        for (int i = 0; i < 10; ++i) {
            power = power * sum;
        }
    } catch (const analog::PolynomialWorkLimitExceeded&) {
        threw = true;
    }
    assert(threw);

    // Outside the scope there is no limit, and nested scopes restore the outer one.
    Polynomial power = sum;
    for (int i = 0; i < 5; ++i) {
        power = power * sum;
    }
    assert(power.term_count() == 84); // C(6 + 3, 3) monomials of degree 6
    {
        analog::PolynomialWorkLimit outer(1000000);
        {
            analog::PolynomialWorkLimit inner(1);
        }
        assert(((sum * sum) * sum).term_count() == 20);
    }
}

} // namespace

int main(int argc, char** argv) {
    // With an argument, run only the named test (useful when one misbehaves).
    const std::vector<std::pair<std::string, void (*)()>> tests = {
        {"monomials", test_monomials},
        {"polynomial_arithmetic", test_polynomial_arithmetic},
        {"gcd", test_gcd},
        {"random_gcd", test_random_gcd},
        {"rational_functions", test_rational_functions},
        {"random_rational_functions", test_random_rational_functions},
        {"work_limit", test_work_limit},
    };
    for (const auto& [name, test] : tests) {
        if (argc < 2 || name == argv[1]) {
            test();
        }
    }
    return 0;
}
