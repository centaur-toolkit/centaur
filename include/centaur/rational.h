#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace analog {

// Arbitrary-precision signed integer. Magnitude is stored little-endian in
// base 1e9 limbs with no leading zero limbs; zero has no limbs.
class BigInt {
  public:
    BigInt() = default;
    BigInt(long long value); // NOLINT(google-explicit-constructor)

    // Parses an optional sign followed by one or more decimal digits.
    static bool parse(const std::string& text, BigInt& out);

    bool is_zero() const { return limbs_.empty(); }
    bool is_negative() const { return negative_; }
    int sign() const { return is_zero() ? 0 : (negative_ ? -1 : 1); }
    BigInt abs() const;
    std::string to_string() const;
    double to_double() const;
    // The residue in [0, modulus) of this integer; modulus must be below 2^31.
    std::uint32_t mod(std::uint32_t modulus) const;

    friend BigInt operator-(const BigInt& value);
    friend BigInt operator+(const BigInt& lhs, const BigInt& rhs);
    friend BigInt operator-(const BigInt& lhs, const BigInt& rhs);
    friend BigInt operator*(const BigInt& lhs, const BigInt& rhs);
    // Truncating division, like the built-in integer operators.
    friend BigInt operator/(const BigInt& lhs, const BigInt& rhs);
    friend BigInt operator%(const BigInt& lhs, const BigInt& rhs);

    friend bool operator==(const BigInt& lhs, const BigInt& rhs);
    friend bool operator!=(const BigInt& lhs, const BigInt& rhs);
    friend bool operator<(const BigInt& lhs, const BigInt& rhs);
    friend bool operator>(const BigInt& lhs, const BigInt& rhs);
    friend bool operator<=(const BigInt& lhs, const BigInt& rhs);
    friend bool operator>=(const BigInt& lhs, const BigInt& rhs);

    static BigInt gcd(BigInt lhs, BigInt rhs);
    static BigInt pow10(unsigned exponent);
    // floor(sqrt(value)); zero for value <= 0.
    static BigInt isqrt(const BigInt& value);

  private:
    friend class Rational;

    bool negative_ = false;
    std::vector<std::uint32_t> limbs_;

    void trim();
    static void divmod(const BigInt& lhs, const BigInt& rhs, BigInt& quotient,
                       BigInt& remainder);
};

// Exact rational number, always normalized: gcd(num, den) == 1 and den > 0.
class Rational {
  public:
    Rational() : num_(0), den_(1) {}
    Rational(long long value) : num_(value), den_(1) {} // NOLINT
    Rational(BigInt numerator, BigInt denominator);

    // Accepts decimal and scientific literals (12, -0.5, 4.7e-9) and ratios of
    // them (1/3, 2.5/7). Rejects inf, nan, hexadecimal and anything else.
    static bool parse(const std::string& text, Rational& out);

    const BigInt& numerator() const { return num_; }
    const BigInt& denominator() const { return den_; }
    bool is_zero() const { return num_.is_zero(); }
    bool is_integer() const { return den_ == BigInt(1); }
    int sign() const { return num_.sign(); }
    Rational abs() const;
    double to_double() const;

    // Canonical text that parse() reads back to the same value. Values with a
    // terminating decimal expansion print as decimals (52.5, 2e-9); others
    // print as a reduced ratio (1/3).
    std::string to_string() const;

    friend Rational operator-(const Rational& value);
    friend Rational operator+(const Rational& lhs, const Rational& rhs);
    friend Rational operator-(const Rational& lhs, const Rational& rhs);
    friend Rational operator*(const Rational& lhs, const Rational& rhs);
    // Throws std::domain_error on division by zero.
    friend Rational operator/(const Rational& lhs, const Rational& rhs);

    friend bool operator==(const Rational& lhs, const Rational& rhs);
    friend bool operator!=(const Rational& lhs, const Rational& rhs);
    friend bool operator<(const Rational& lhs, const Rational& rhs);
    friend bool operator>(const Rational& lhs, const Rational& rhs);
    friend bool operator<=(const Rational& lhs, const Rational& rhs);
    friend bool operator>=(const Rational& lhs, const Rational& rhs);

  private:
    BigInt num_;
    BigInt den_;

    void normalize();
};

} // namespace analog
