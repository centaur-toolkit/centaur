#pragma once

#include "centaur/rational.h"

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

namespace analog {

// A power product of variables: (variable id, exponent >= 1) pairs sorted by
// variable id. The empty monomial is 1.
using Monomial = std::vector<std::pair<int, int>>;

// Lexicographic monomial order in which lower variable ids are more
// significant. It is a well-order compatible with multiplication, as exact
// polynomial division requires.
struct MonomialLess {
    bool operator()(const Monomial& lhs, const Monomial& rhs) const;
};

Monomial monomial_product(const Monomial& lhs, const Monomial& rhs);
// lhs / rhs, or nullopt when rhs does not divide lhs.
std::optional<Monomial> monomial_quotient(const Monomial& lhs, const Monomial& rhs);
Monomial monomial_gcd(const Monomial& lhs, const Monomial& rhs);

// Sparse multivariate polynomial with exact rational coefficients. The
// representation is canonical: no zero coefficients are stored, so two
// polynomials are equal exactly when their term maps are equal.
class Polynomial {
  public:
    using Terms = std::map<Monomial, Rational, MonomialLess>;

    Polynomial() = default;
    explicit Polynomial(const Rational& constant);
    static Polynomial variable(int id);
    static Polynomial term(const Rational& coefficient, Monomial monomial);

    const Terms& terms() const { return terms_; }
    bool is_zero() const { return terms_.empty(); }
    // True for zero and for non-zero constants.
    bool is_constant() const;
    bool is_one() const;
    std::size_t term_count() const { return terms_.size(); }
    std::set<int> variables() const;
    int degree_in(int variable) const;

    // Greatest term under MonomialLess. Both require !is_zero().
    const Monomial& leading_monomial() const;
    const Rational& leading_coefficient() const;

    Polynomial operator-() const;
    friend Polynomial operator+(const Polynomial& lhs, const Polynomial& rhs);
    friend Polynomial operator-(const Polynomial& lhs, const Polynomial& rhs);
    friend Polynomial operator*(const Polynomial& lhs, const Polynomial& rhs);
    Polynomial scaled(const Rational& factor) const;
    Polynomial times(const Monomial& monomial) const;
    // Adds coefficient * monomial in place.
    void add_term(const Monomial& monomial, const Rational& coefficient);

    friend bool operator==(const Polynomial& lhs, const Polynomial& rhs) {
        return lhs.terms_ == rhs.terms_;
    }
    friend bool operator!=(const Polynomial& lhs, const Polynomial& rhs) {
        return !(lhs == rhs);
    }

    // The quotient when divisor divides dividend exactly, otherwise nullopt.
    // Throws std::domain_error for a zero divisor.
    static std::optional<Polynomial> divide_exact(const Polynomial& dividend,
                                                  const Polynomial& divisor);

    // Greatest common divisor over the rationals, returned primitive (see
    // primitive()). gcd(0, 0) is 0.
    static Polynomial gcd(const Polynomial& lhs, const Polynomial& rhs);

    // The rational c for which *this / c has coprime integer coefficients and
    // a positive leading coefficient. Requires !is_zero().
    Rational content() const;
    // *this / content(); zero stays zero.
    Polynomial primitive() const;
    // The largest monomial dividing every term; 1 for the zero polynomial.
    Monomial monomial_content() const;

  private:
    Terms terms_;
};

// Quotient of two polynomials in lowest terms. The representation is
// canonical: numerator and denominator are coprime and the denominator is
// primitive, so equal functions compare equal and a function is zero exactly
// when its numerator is the zero polynomial.
class RationalFunction {
  public:
    RationalFunction();
    explicit RationalFunction(const Rational& constant);
    explicit RationalFunction(Polynomial numerator);
    // Throws std::domain_error for a zero denominator.
    RationalFunction(Polynomial numerator, Polynomial denominator);

    const Polynomial& numerator() const { return numerator_; }
    const Polynomial& denominator() const { return denominator_; }
    bool is_zero() const { return numerator_.is_zero(); }
    bool is_polynomial() const { return denominator_.is_one(); }
    // Terms in numerator plus denominator: a measure of size.
    std::size_t term_count() const {
        return numerator_.term_count() + denominator_.term_count();
    }

    RationalFunction operator-() const;
    // Throws std::domain_error for the zero function.
    RationalFunction inverse() const;
    friend RationalFunction operator+(const RationalFunction& lhs,
                                      const RationalFunction& rhs);
    friend RationalFunction operator-(const RationalFunction& lhs,
                                      const RationalFunction& rhs);
    friend RationalFunction operator*(const RationalFunction& lhs,
                                      const RationalFunction& rhs);
    // Throws std::domain_error when rhs is zero.
    friend RationalFunction operator/(const RationalFunction& lhs,
                                      const RationalFunction& rhs);

    friend bool operator==(const RationalFunction& lhs, const RationalFunction& rhs) {
        return lhs.numerator_ == rhs.numerator_ && lhs.denominator_ == rhs.denominator_;
    }
    friend bool operator!=(const RationalFunction& lhs, const RationalFunction& rhs) {
        return !(lhs == rhs);
    }

  private:
    Polynomial numerator_;
    Polynomial denominator_;

    // For a numerator and denominator already known to be coprime.
    static RationalFunction from_coprime(Polynomial numerator, Polynomial denominator);
};

// Thrown by polynomial arithmetic that exceeds the active PolynomialWorkLimit.
class PolynomialWorkLimitExceeded : public std::runtime_error {
  public:
    PolynomialWorkLimitExceeded();
};

// Bounds the work polynomial arithmetic may do on this thread while the
// object is alive, measured in term operations. Expanded symbolic results can
// be exponentially large; callers use this to give up and fall back instead
// of running away. Scopes nest: the innermost one applies.
class PolynomialWorkLimit {
  public:
    explicit PolynomialWorkLimit(std::size_t term_operations);
    ~PolynomialWorkLimit();
    PolynomialWorkLimit(const PolynomialWorkLimit&) = delete;
    PolynomialWorkLimit& operator=(const PolynomialWorkLimit&) = delete;

  private:
    bool previous_active_;
    std::size_t previous_remaining_;
};

} // namespace analog
