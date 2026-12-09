#include "centaur/polynomial.h"

#include <algorithm>
#include <cstdint>
#include <iterator>

namespace analog {
namespace {

thread_local bool work_limit_active = false;
thread_local std::size_t work_remaining = 0;

void charge(std::size_t term_operations) {
    if (!work_limit_active) {
        return;
    }
    if (term_operations > work_remaining) {
        work_remaining = 0;
        throw PolynomialWorkLimitExceeded();
    }
    work_remaining -= term_operations;
}

int exponent_of(const Monomial& monomial, int variable) {
    for (const auto& [id, exponent] : monomial) {
        if (id == variable) {
            return exponent;
        }
    }
    return 0;
}

Monomial without_variable(const Monomial& monomial, int variable) {
    Monomial result;
    result.reserve(monomial.size());
    for (const auto& factor : monomial) {
        if (factor.first != variable) {
            result.push_back(factor);
        }
    }
    return result;
}

Monomial power(int variable, int exponent) {
    if (exponent == 0) {
        return {};
    }
    return {{variable, exponent}};
}

} // namespace

// ------------------------------------------------------------ monomials

bool MonomialLess::operator()(const Monomial& lhs, const Monomial& rhs) const {
    const std::size_t shared = std::min(lhs.size(), rhs.size());
    for (std::size_t i = 0; i < shared; ++i) {
        if (lhs[i].first != rhs[i].first) {
            // The side that has the lower-id variable is the greater one.
            return lhs[i].first > rhs[i].first;
        }
        if (lhs[i].second != rhs[i].second) {
            return lhs[i].second < rhs[i].second;
        }
    }
    return lhs.size() < rhs.size();
}

Monomial monomial_product(const Monomial& lhs, const Monomial& rhs) {
    Monomial result;
    result.reserve(lhs.size() + rhs.size());
    std::size_t i = 0;
    std::size_t j = 0;
    while (i < lhs.size() && j < rhs.size()) {
        if (lhs[i].first == rhs[j].first) {
            result.emplace_back(lhs[i].first, lhs[i].second + rhs[j].second);
            ++i;
            ++j;
        } else if (lhs[i].first < rhs[j].first) {
            result.push_back(lhs[i++]);
        } else {
            result.push_back(rhs[j++]);
        }
    }
    result.insert(result.end(), lhs.begin() + static_cast<std::ptrdiff_t>(i), lhs.end());
    result.insert(result.end(), rhs.begin() + static_cast<std::ptrdiff_t>(j), rhs.end());
    return result;
}

std::optional<Monomial> monomial_quotient(const Monomial& lhs, const Monomial& rhs) {
    Monomial result;
    result.reserve(lhs.size());
    std::size_t j = 0;
    for (const auto& [id, exponent] : lhs) {
        if (j < rhs.size() && rhs[j].first < id) {
            return std::nullopt; // rhs has a variable that lhs lacks
        }
        if (j < rhs.size() && rhs[j].first == id) {
            if (rhs[j].second > exponent) {
                return std::nullopt;
            }
            if (rhs[j].second < exponent) {
                result.emplace_back(id, exponent - rhs[j].second);
            }
            ++j;
        } else {
            result.emplace_back(id, exponent);
        }
    }
    if (j != rhs.size()) {
        return std::nullopt;
    }
    return result;
}

Monomial monomial_gcd(const Monomial& lhs, const Monomial& rhs) {
    Monomial result;
    std::size_t i = 0;
    std::size_t j = 0;
    while (i < lhs.size() && j < rhs.size()) {
        if (lhs[i].first == rhs[j].first) {
            result.emplace_back(lhs[i].first, std::min(lhs[i].second, rhs[j].second));
            ++i;
            ++j;
        } else if (lhs[i].first < rhs[j].first) {
            ++i;
        } else {
            ++j;
        }
    }
    return result;
}

// ----------------------------------------------------------- polynomials

Polynomial::Polynomial(const Rational& constant) {
    add_term({}, constant);
}

Polynomial Polynomial::variable(int id) {
    return term(Rational(1), {{id, 1}});
}

Polynomial Polynomial::term(const Rational& coefficient, Monomial monomial) {
    Polynomial result;
    result.add_term(monomial, coefficient);
    return result;
}

void Polynomial::add_term(const Monomial& monomial, const Rational& coefficient) {
    if (coefficient.is_zero()) {
        return;
    }
    const auto [found, inserted] = terms_.emplace(monomial, coefficient);
    if (inserted) {
        return;
    }
    found->second = found->second + coefficient;
    if (found->second.is_zero()) {
        terms_.erase(found);
    }
}

bool Polynomial::is_constant() const {
    return terms_.empty() || (terms_.size() == 1 && terms_.begin()->first.empty());
}

bool Polynomial::is_one() const {
    return terms_.size() == 1 && terms_.begin()->first.empty() &&
           terms_.begin()->second == Rational(1);
}

std::set<int> Polynomial::variables() const {
    std::set<int> result;
    for (const auto& [monomial, coefficient] : terms_) {
        for (const auto& factor : monomial) {
            result.insert(factor.first);
        }
    }
    return result;
}

int Polynomial::degree_in(int variable) const {
    int degree = 0;
    for (const auto& [monomial, coefficient] : terms_) {
        degree = std::max(degree, exponent_of(monomial, variable));
    }
    return degree;
}

const Monomial& Polynomial::leading_monomial() const {
    return terms_.rbegin()->first;
}

const Rational& Polynomial::leading_coefficient() const {
    return terms_.rbegin()->second;
}

Polynomial Polynomial::operator-() const {
    Polynomial result = *this;
    for (auto& [monomial, coefficient] : result.terms_) {
        coefficient = -coefficient;
    }
    return result;
}

Polynomial operator+(const Polynomial& lhs, const Polynomial& rhs) {
    charge(rhs.term_count());
    Polynomial result = lhs;
    for (const auto& [monomial, coefficient] : rhs.terms_) {
        result.add_term(monomial, coefficient);
    }
    return result;
}

Polynomial operator-(const Polynomial& lhs, const Polynomial& rhs) {
    charge(rhs.term_count());
    Polynomial result = lhs;
    for (const auto& [monomial, coefficient] : rhs.terms_) {
        result.add_term(monomial, -coefficient);
    }
    return result;
}

Polynomial operator*(const Polynomial& lhs, const Polynomial& rhs) {
    charge(lhs.term_count() * rhs.term_count());
    Polynomial result;
    for (const auto& [lhs_monomial, lhs_coefficient] : lhs.terms_) {
        for (const auto& [rhs_monomial, rhs_coefficient] : rhs.terms_) {
            result.add_term(monomial_product(lhs_monomial, rhs_monomial),
                            lhs_coefficient * rhs_coefficient);
        }
    }
    return result;
}

Polynomial Polynomial::scaled(const Rational& factor) const {
    if (factor.is_zero()) {
        return Polynomial();
    }
    Polynomial result = *this;
    for (auto& [monomial, coefficient] : result.terms_) {
        coefficient = coefficient * factor;
    }
    return result;
}

Polynomial Polynomial::times(const Monomial& monomial) const {
    if (monomial.empty()) {
        return *this;
    }
    Polynomial result;
    for (const auto& [own_monomial, coefficient] : terms_) {
        // Multiplying by a monomial preserves the order, so appending is exact.
        result.terms_.emplace_hint(result.terms_.end(),
                                   monomial_product(own_monomial, monomial), coefficient);
    }
    return result;
}

std::optional<Polynomial> Polynomial::divide_exact(const Polynomial& dividend,
                                                   const Polynomial& divisor) {
    if (divisor.is_zero()) {
        throw std::domain_error("polynomial division by zero");
    }
    if (dividend.is_zero()) {
        return Polynomial();
    }

    const Monomial& divisor_monomial = divisor.leading_monomial();
    const Rational& divisor_coefficient = divisor.leading_coefficient();
    if (divisor.term_count() == 1) {
        Polynomial quotient;
        for (const auto& [monomial, coefficient] : dividend.terms_) {
            const auto reduced = monomial_quotient(monomial, divisor_monomial);
            if (!reduced.has_value()) {
                return std::nullopt;
            }
            quotient.add_term(*reduced, coefficient / divisor_coefficient);
        }
        return quotient;
    }
    // Multivariate long division. When the divisor divides exactly, every
    // leading term of the running remainder is a multiple of the divisor's
    // leading term; the first one that is not proves it does not divide.
    Polynomial quotient;
    Polynomial remainder = dividend;
    while (!remainder.is_zero()) {
        const auto step_monomial =
            monomial_quotient(remainder.leading_monomial(), divisor_monomial);
        if (!step_monomial.has_value()) {
            return std::nullopt;
        }
        const Rational step_coefficient =
            remainder.leading_coefficient() / divisor_coefficient;
        quotient.add_term(*step_monomial, step_coefficient);
        charge(divisor.term_count());
        for (const auto& [monomial, coefficient] : divisor.terms_) {
            remainder.add_term(monomial_product(monomial, *step_monomial),
                               -(coefficient * step_coefficient));
        }
    }
    return quotient;
}

Rational Polynomial::content() const {
    // lcm of denominators and gcd of numerators over all coefficients.
    BigInt denominator_lcm(1);
    for (const auto& [monomial, coefficient] : terms_) {
        const BigInt& denominator = coefficient.denominator();
        denominator_lcm =
            denominator_lcm / BigInt::gcd(denominator_lcm, denominator) * denominator;
    }
    BigInt numerator_gcd(0);
    for (const auto& [monomial, coefficient] : terms_) {
        const BigInt scaled =
            coefficient.numerator() * (denominator_lcm / coefficient.denominator());
        numerator_gcd = BigInt::gcd(numerator_gcd, scaled);
    }
    Rational result(numerator_gcd, denominator_lcm);
    return leading_coefficient().sign() < 0 ? -result : result;
}

Polynomial Polynomial::primitive() const {
    if (is_zero()) {
        return *this;
    }
    const Rational divisor = content();
    if (divisor == Rational(1)) {
        return *this;
    }
    return scaled(Rational(1) / divisor);
}

Monomial Polynomial::monomial_content() const {
    if (terms_.empty()) {
        return {};
    }
    Monomial result = terms_.begin()->first;
    for (const auto& [monomial, coefficient] : terms_) {
        if (result.empty()) {
            break;
        }
        result = monomial_gcd(result, monomial);
    }
    return result;
}

namespace {

// Coefficients of `polynomial` seen as univariate in `variable`, by degree.
// Each coefficient is free of the variable.
std::map<int, Polynomial> coefficients_in(const Polynomial& polynomial, int variable) {
    std::map<int, Polynomial> result;
    for (const auto& [monomial, coefficient] : polynomial.terms()) {
        result[exponent_of(monomial, variable)].add_term(
            without_variable(monomial, variable), coefficient);
    }
    return result;
}

// gcd of the coefficients of `polynomial` as a polynomial in `variable`.
Polynomial content_in(const Polynomial& polynomial, int variable) {
    Polynomial result;
    for (const auto& [degree, coefficient] : coefficients_in(polynomial, variable)) {
        result = Polynomial::gcd(result, coefficient);
        if (result.is_one()) {
            break;
        }
    }
    return result;
}

// A multiple of `dividend` reduced modulo `divisor` in `variable`:
// lc(divisor)^k * dividend - q * divisor, of degree below the divisor's.
Polynomial pseudo_remainder(const Polynomial& dividend,
                            const Polynomial& divisor,
                            int variable) {
    const auto divisor_coefficients = coefficients_in(divisor, variable);
    const int divisor_degree = divisor_coefficients.rbegin()->first;
    const Polynomial& divisor_leading = divisor_coefficients.rbegin()->second;

    Polynomial remainder = dividend;
    while (!remainder.is_zero()) {
        const auto remainder_coefficients = coefficients_in(remainder, variable);
        const int remainder_degree = remainder_coefficients.rbegin()->first;
        if (remainder_degree < divisor_degree) {
            break;
        }
        const Polynomial& remainder_leading = remainder_coefficients.rbegin()->second;
        remainder = divisor_leading * remainder -
                    (remainder_leading * divisor)
                        .times(power(variable, remainder_degree - divisor_degree));
    }
    return remainder;
}

// Arithmetic modulo the Mersenne prime 2^31 - 1: products fit in 64 bits.
constexpr std::uint64_t kPrime = 2147483647ULL;

std::uint64_t mod_power(std::uint64_t base, std::uint64_t exponent) {
    std::uint64_t result = 1;
    base %= kPrime;
    while (exponent != 0) {
        if ((exponent & 1U) != 0) {
            result = result * base % kPrime;
        }
        base = base * base % kPrime;
        exponent >>= 1U;
    }
    return result;
}

std::uint64_t mod_inverse(std::uint64_t value) {
    return mod_power(value, kPrime - 2);
}

// Image of an integer-coefficient polynomial under: reduce coefficients mod
// kPrime and evaluate every variable except `variable` at a fixed point.
// Returns the coefficients of the univariate image by degree.
std::vector<std::uint64_t> modular_image(const Polynomial& polynomial,
                                         int variable,
                                         unsigned attempt) {
    std::vector<std::uint64_t> image(
        static_cast<std::size_t>(polynomial.degree_in(variable)) + 1, 0);
    for (const auto& [monomial, coefficient] : polynomial.terms()) {
        std::uint64_t value =
            coefficient.numerator().mod(static_cast<std::uint32_t>(kPrime));
        for (const auto& [id, exponent] : monomial) {
            if (id == variable) {
                continue;
            }
            // A fixed, well-spread non-zero point per variable and attempt.
            const std::uint64_t point =
                1 + (static_cast<std::uint64_t>(id) * 2654435761ULL +
                     static_cast<std::uint64_t>(attempt + 1) * 1000003ULL) %
                        (kPrime - 1);
            value = value * mod_power(point, static_cast<std::uint64_t>(exponent)) % kPrime;
        }
        auto& slot = image[static_cast<std::size_t>(exponent_of(monomial, variable))];
        slot = (slot + value) % kPrime;
    }
    while (!image.empty() && image.back() == 0) {
        image.pop_back();
    }
    return image;
}

// Degree of the gcd of two univariate polynomials over the field of kPrime
// elements, by Euclid's algorithm. `b` must be non-zero.
std::size_t modular_gcd_degree(std::vector<std::uint64_t> a, std::vector<std::uint64_t> b) {
    while (!b.empty()) {
        const std::uint64_t inverse = mod_inverse(b.back());
        while (a.size() >= b.size()) {
            const std::uint64_t factor = a.back() * inverse % kPrime;
            const std::size_t shift = a.size() - b.size();
            for (std::size_t i = 0; i < b.size(); ++i) {
                a[i + shift] = (a[i + shift] + kPrime - factor * b[i] % kPrime) % kPrime;
            }
            while (!a.empty() && a.back() == 0) {
                a.pop_back();
            }
        }
        std::swap(a, b);
    }
    return a.empty() ? 0 : a.size() - 1;
}

// An upper bound on the degree in `variable` of gcd(a, b), for primitive
// (integer-coefficient) a and b. Reducing mod a prime and evaluating the
// other variables is a ring homomorphism, so the gcd's image divides the gcd
// of the images; and the gcd keeps its degree wherever the leading
// coefficient of `a` survives, because its own leading coefficient divides
// that one. An unlucky image only makes the bound weaker, never wrong.
int gcd_degree_bound(const Polynomial& a, const Polynomial& b, int variable) {
    const int a_degree = a.degree_in(variable);
    int bound = std::min(a_degree, b.degree_in(variable));
    for (unsigned attempt = 0; attempt < 3 && bound > 0; ++attempt) {
        const auto a_image = modular_image(a, variable, attempt);
        if (a_image.size() != static_cast<std::size_t>(a_degree) + 1) {
            continue; // the leading coefficient vanished in this image
        }
        const auto b_image = modular_image(b, variable, attempt);
        if (b_image.empty()) {
            continue;
        }
        bound = std::min(bound, static_cast<int>(modular_gcd_degree(a_image, b_image)));
    }
    return bound;
}

// gcd of two polynomials that are primitive as polynomials in `variable`,
// by the primitive remainder sequence. `degree_bound` is an upper bound on the
// gcd's degree in the variable: the first remainder of exactly that degree
// that divides both inputs is the gcd, which saves the last, largest steps.
Polynomial primitive_remainder_gcd(const Polynomial& a,
                                   const Polynomial& b,
                                   int variable,
                                   int degree_bound) {
    Polynomial larger = a;
    Polynomial smaller = b;
    if (larger.degree_in(variable) < smaller.degree_in(variable)) {
        std::swap(larger, smaller);
    }
    while (true) {
        if (smaller.degree_in(variable) == degree_bound &&
            Polynomial::divide_exact(a, smaller).has_value() &&
            Polynomial::divide_exact(b, smaller).has_value()) {
            return smaller.primitive();
        }
        Polynomial remainder = pseudo_remainder(larger, smaller, variable);
        if (remainder.is_zero()) {
            return smaller.primitive();
        }
        if (remainder.degree_in(variable) == 0) {
            return Polynomial(Rational(1));
        }
        larger = std::move(smaller);
        smaller =
            Polynomial::divide_exact(remainder, content_in(remainder, variable))->primitive();
    }
}

} // namespace

Polynomial Polynomial::gcd(const Polynomial& lhs, const Polynomial& rhs) {
    if (lhs.is_zero()) {
        return rhs.primitive();
    }
    if (rhs.is_zero()) {
        return lhs.primitive();
    }
    if (lhs.is_constant() || rhs.is_constant()) {
        return Polynomial(Rational(1));
    }

    // Monomial factors are common in circuit expressions and cheap to split.
    const Monomial lhs_monomial = lhs.monomial_content();
    const Monomial rhs_monomial = rhs.monomial_content();
    const Polynomial monomial_part =
        term(Rational(1), monomial_gcd(lhs_monomial, rhs_monomial));
    const Polynomial a = divide_exact(lhs, term(Rational(1), lhs_monomial))->primitive();
    const Polynomial b = divide_exact(rhs, term(Rational(1), rhs_monomial))->primitive();
    if (a.is_constant() || b.is_constant()) {
        return monomial_part;
    }
    if (a == b) {
        return monomial_part * a;
    }

    const std::set<int> a_variables = a.variables();
    const std::set<int> b_variables = b.variables();
    std::vector<int> shared;
    std::set_intersection(a_variables.begin(), a_variables.end(), b_variables.begin(),
                          b_variables.end(), std::back_inserter(shared));
    if (shared.empty()) {
        // A non-constant common factor would put some variable in both.
        return monomial_part;
    }

    // Degree bounds from univariate images settle the common coprime case
    // without any remainder sequence, and pick the cheapest main variable.
    int main_variable = -1;
    int main_degree = 0;
    int main_bound = 0;
    for (int candidate : shared) {
        const int bound = gcd_degree_bound(a, b, candidate);
        if (bound == 0) {
            continue;
        }
        const int degree = std::max(a.degree_in(candidate), b.degree_in(candidate));
        if (main_variable < 0 || degree < main_degree) {
            main_variable = candidate;
            main_degree = degree;
            main_bound = bound;
        }
    }
    if (main_variable < 0) {
        // The gcd has degree zero in every shared variable: it is constant.
        return monomial_part;
    }

    // gcd(a, b) = gcd(cont(a), cont(b)) * gcd(pp(a), pp(b)) with contents and
    // primitive parts taken in the main variable; the contents have one
    // variable fewer.
    const Polynomial a_content = content_in(a, main_variable);
    const Polynomial b_content = content_in(b, main_variable);
    const Polynomial content_gcd = gcd(a_content, b_content);
    const Polynomial primitive_gcd =
        primitive_remainder_gcd(*divide_exact(a, a_content), *divide_exact(b, b_content),
                                main_variable, main_bound);
    return (monomial_part * content_gcd * primitive_gcd).primitive();
}

// ----------------------------------------------------- rational functions

RationalFunction::RationalFunction() : denominator_(Rational(1)) {}

RationalFunction::RationalFunction(const Rational& constant)
    : numerator_(constant), denominator_(Rational(1)) {}

RationalFunction::RationalFunction(Polynomial numerator)
    : numerator_(std::move(numerator)), denominator_(Rational(1)) {}

RationalFunction::RationalFunction(Polynomial numerator, Polynomial denominator) {
    if (denominator.is_zero()) {
        throw std::domain_error("rational function with zero denominator");
    }
    if (numerator.is_zero()) {
        denominator_ = Polynomial(Rational(1));
        return;
    }
    const Polynomial common = Polynomial::gcd(numerator, denominator);
    if (!common.is_one()) {
        numerator = *Polynomial::divide_exact(numerator, common);
        denominator = *Polynomial::divide_exact(denominator, common);
    }
    *this = from_coprime(std::move(numerator), std::move(denominator));
}

RationalFunction RationalFunction::from_coprime(Polynomial numerator,
                                                Polynomial denominator) {
    RationalFunction result;
    if (numerator.is_zero()) {
        return result;
    }
    const Rational scale = Rational(1) / denominator.content();
    result.numerator_ = numerator.scaled(scale);
    result.denominator_ = denominator.scaled(scale);
    return result;
}

RationalFunction RationalFunction::operator-() const {
    RationalFunction result = *this;
    result.numerator_ = -result.numerator_;
    return result;
}

RationalFunction RationalFunction::inverse() const {
    if (is_zero()) {
        throw std::domain_error("rational function division by zero");
    }
    return from_coprime(denominator_, numerator_);
}

RationalFunction operator+(const RationalFunction& lhs, const RationalFunction& rhs) {
    if (lhs.is_zero()) {
        return rhs;
    }
    if (rhs.is_zero()) {
        return lhs;
    }
    if (lhs.denominator_ == rhs.denominator_) {
        return RationalFunction(lhs.numerator_ + rhs.numerator_, lhs.denominator_);
    }

    // a/b + c/d with g = gcd(b, d): the sum is t / (b d / g), where
    // t = a (d/g) + c (b/g), and gcd(t, b d / g) = gcd(t, g).
    const Polynomial common = Polynomial::gcd(lhs.denominator_, rhs.denominator_);
    if (common.is_one()) {
        return RationalFunction::from_coprime(
            lhs.numerator_ * rhs.denominator_ + rhs.numerator_ * lhs.denominator_,
            lhs.denominator_ * rhs.denominator_);
    }
    const Polynomial lhs_rest = *Polynomial::divide_exact(lhs.denominator_, common);
    const Polynomial rhs_rest = *Polynomial::divide_exact(rhs.denominator_, common);
    const Polynomial sum = lhs.numerator_ * rhs_rest + rhs.numerator_ * lhs_rest;
    if (sum.is_zero()) {
        return RationalFunction();
    }
    const Polynomial reduce = Polynomial::gcd(sum, common);
    return RationalFunction::from_coprime(
        *Polynomial::divide_exact(sum, reduce),
        lhs_rest * *Polynomial::divide_exact(rhs.denominator_, reduce));
}

RationalFunction operator-(const RationalFunction& lhs, const RationalFunction& rhs) {
    return lhs + (-rhs);
}

RationalFunction operator*(const RationalFunction& lhs, const RationalFunction& rhs) {
    if (lhs.is_zero() || rhs.is_zero()) {
        return RationalFunction();
    }
    // Cross-cancel so the product of coprime pairs stays coprime.
    const Polynomial first = Polynomial::gcd(lhs.numerator_, rhs.denominator_);
    const Polynomial second = Polynomial::gcd(rhs.numerator_, lhs.denominator_);
    return RationalFunction::from_coprime(
        *Polynomial::divide_exact(lhs.numerator_, first) *
            *Polynomial::divide_exact(rhs.numerator_, second),
        *Polynomial::divide_exact(lhs.denominator_, second) *
            *Polynomial::divide_exact(rhs.denominator_, first));
}

RationalFunction operator/(const RationalFunction& lhs, const RationalFunction& rhs) {
    return lhs * rhs.inverse();
}

// ------------------------------------------------------------ work limit

PolynomialWorkLimitExceeded::PolynomialWorkLimitExceeded()
    : std::runtime_error("polynomial work limit exceeded") {}

PolynomialWorkLimit::PolynomialWorkLimit(std::size_t term_operations)
    : previous_active_(work_limit_active), previous_remaining_(work_remaining) {
    work_limit_active = true;
    work_remaining = term_operations;
}

PolynomialWorkLimit::~PolynomialWorkLimit() {
    work_limit_active = previous_active_;
    work_remaining = previous_remaining_;
}

} // namespace analog
