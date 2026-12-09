#include "centaur/rational.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <utility>

namespace analog {
namespace {

constexpr std::uint32_t kBase = 1000000000U;
constexpr int kBaseDigits = 9;
// Guards against literals such as 1e999999999 that would allocate huge numbers.
constexpr long long kMaxDecimalExponent = 4000;

using Limbs = std::vector<std::uint32_t>;

int compare_magnitude(const Limbs& lhs, const Limbs& rhs) {
    if (lhs.size() != rhs.size()) {
        return lhs.size() < rhs.size() ? -1 : 1;
    }
    for (std::size_t i = lhs.size(); i-- > 0;) {
        if (lhs[i] != rhs[i]) {
            return lhs[i] < rhs[i] ? -1 : 1;
        }
    }
    return 0;
}

void trim_limbs(Limbs& limbs) {
    while (!limbs.empty() && limbs.back() == 0) {
        limbs.pop_back();
    }
}

// Magnitudes of at most two limbs are below 1e18 and so fit in 64 bits;
// most numbers in practice do, and native arithmetic is far cheaper.
bool fits_u64(const Limbs& limbs) {
    return limbs.size() <= 2;
}

std::uint64_t to_u64(const Limbs& limbs) {
    std::uint64_t value = limbs.empty() ? 0 : limbs[0];
    if (limbs.size() > 1) {
        value += static_cast<std::uint64_t>(limbs[1]) * kBase;
    }
    return value;
}

Limbs from_u64(std::uint64_t value) {
    Limbs limbs;
    while (value != 0) {
        limbs.push_back(static_cast<std::uint32_t>(value % kBase));
        value /= kBase;
    }
    return limbs;
}

Limbs add_magnitude(const Limbs& lhs, const Limbs& rhs) {
    Limbs result;
    result.resize(std::max(lhs.size(), rhs.size()) + 1, 0);
    std::uint64_t carry = 0;
    for (std::size_t i = 0; i < result.size(); ++i) {
        std::uint64_t sum = carry;
        if (i < lhs.size()) {
            sum += lhs[i];
        }
        if (i < rhs.size()) {
            sum += rhs[i];
        }
        result[i] = static_cast<std::uint32_t>(sum % kBase);
        carry = sum / kBase;
    }
    trim_limbs(result);
    return result;
}

// Requires |lhs| >= |rhs|.
Limbs sub_magnitude(const Limbs& lhs, const Limbs& rhs) {
    Limbs result = lhs;
    std::int64_t borrow = 0;
    for (std::size_t i = 0; i < result.size(); ++i) {
        std::int64_t value = static_cast<std::int64_t>(result[i]) - borrow -
                             (i < rhs.size() ? static_cast<std::int64_t>(rhs[i]) : 0);
        borrow = 0;
        if (value < 0) {
            value += kBase;
            borrow = 1;
        }
        result[i] = static_cast<std::uint32_t>(value);
    }
    trim_limbs(result);
    return result;
}

Limbs mul_magnitude(const Limbs& lhs, const Limbs& rhs) {
    if (lhs.empty() || rhs.empty()) {
        return {};
    }
    std::vector<std::uint64_t> accumulator(lhs.size() + rhs.size(), 0);
    for (std::size_t i = 0; i < lhs.size(); ++i) {
        std::uint64_t carry = 0;
        for (std::size_t j = 0; j < rhs.size(); ++j) {
            // < 1e9 + 1e18 + ~1e9: fits in 64 bits.
            const std::uint64_t current = accumulator[i + j] +
                                          static_cast<std::uint64_t>(lhs[i]) * rhs[j] +
                                          carry;
            accumulator[i + j] = current % kBase;
            carry = current / kBase;
        }
        std::size_t k = i + rhs.size();
        while (carry != 0) {
            const std::uint64_t current = accumulator[k] + carry;
            accumulator[k] = current % kBase;
            carry = current / kBase;
            ++k;
        }
    }
    Limbs result(accumulator.begin(), accumulator.end());
    trim_limbs(result);
    return result;
}

Limbs mul_small(const Limbs& lhs, std::uint32_t factor) {
    if (lhs.empty() || factor == 0) {
        return {};
    }
    Limbs result;
    result.reserve(lhs.size() + 1);
    std::uint64_t carry = 0;
    for (std::uint32_t limb : lhs) {
        const std::uint64_t current = static_cast<std::uint64_t>(limb) * factor + carry;
        result.push_back(static_cast<std::uint32_t>(current % kBase));
        carry = current / kBase;
    }
    if (carry != 0) {
        result.push_back(static_cast<std::uint32_t>(carry));
    }
    return result;
}

// Leading limbs as a double plus the number of limbs dropped, so that
// value ~= mantissa * kBase^dropped without overflowing.
std::pair<double, long long> approximate(const Limbs& limbs) {
    const std::size_t keep = std::min<std::size_t>(limbs.size(), 3);
    double mantissa = 0.0;
    for (std::size_t i = limbs.size(); i-- > limbs.size() - keep;) {
        mantissa = mantissa * kBase + limbs[i];
    }
    return {mantissa, static_cast<long long>(limbs.size() - keep)};
}

bool parse_digits(const std::string& text, std::size_t& pos, std::string& digits) {
    const std::size_t start = pos;
    while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
        ++pos;
    }
    digits.append(text, start, pos - start);
    return pos > start;
}

// [+-]digits[.digits][(e|E)[+-]digits], or [+-].digits[...]
bool parse_decimal(const std::string& text, Rational& out) {
    std::size_t pos = 0;
    bool negative = false;
    if (pos < text.size() && (text[pos] == '+' || text[pos] == '-')) {
        negative = text[pos] == '-';
        ++pos;
    }

    std::string digits;
    const bool has_integer = parse_digits(text, pos, digits);
    long long fraction_digits = 0;
    bool has_fraction = false;
    if (pos < text.size() && text[pos] == '.') {
        ++pos;
        const std::size_t before = digits.size();
        has_fraction = parse_digits(text, pos, digits);
        fraction_digits = static_cast<long long>(digits.size() - before);
    }
    if (!has_integer && !has_fraction) {
        return false;
    }

    long long exponent = 0;
    if (pos < text.size() && (text[pos] == 'e' || text[pos] == 'E')) {
        ++pos;
        bool exponent_negative = false;
        if (pos < text.size() && (text[pos] == '+' || text[pos] == '-')) {
            exponent_negative = text[pos] == '-';
            ++pos;
        }
        std::string exponent_digits;
        if (!parse_digits(text, pos, exponent_digits) || exponent_digits.size() > 6) {
            return false;
        }
        exponent = std::stoll(exponent_digits);
        if (exponent_negative) {
            exponent = -exponent;
        }
    }
    if (pos != text.size()) {
        return false;
    }

    const long long scale = exponent - fraction_digits;
    if (scale > kMaxDecimalExponent || scale < -kMaxDecimalExponent) {
        return false;
    }

    BigInt mantissa;
    BigInt::parse(digits, mantissa);
    if (negative) {
        mantissa = -mantissa;
    }
    if (scale >= 0) {
        out = Rational(mantissa * BigInt::pow10(static_cast<unsigned>(scale)), BigInt(1));
    } else {
        out = Rational(mantissa, BigInt::pow10(static_cast<unsigned>(-scale)));
    }
    return true;
}

} // namespace

// ---------------------------------------------------------------- BigInt

BigInt::BigInt(long long value) {
    negative_ = value < 0;
    unsigned long long magnitude =
        negative_ ? 0ULL - static_cast<unsigned long long>(value)
                  : static_cast<unsigned long long>(value);
    while (magnitude != 0) {
        limbs_.push_back(static_cast<std::uint32_t>(magnitude % kBase));
        magnitude /= kBase;
    }
}

bool BigInt::parse(const std::string& text, BigInt& out) {
    std::size_t pos = 0;
    bool negative = false;
    if (pos < text.size() && (text[pos] == '+' || text[pos] == '-')) {
        negative = text[pos] == '-';
        ++pos;
    }
    if (pos == text.size()) {
        return false;
    }
    for (std::size_t i = pos; i < text.size(); ++i) {
        if (text[i] < '0' || text[i] > '9') {
            return false;
        }
    }

    BigInt result;
    for (std::size_t end = text.size(); end > pos;) {
        const std::size_t start =
            end - pos > static_cast<std::size_t>(kBaseDigits) ? end - kBaseDigits : pos;
        result.limbs_.push_back(
            static_cast<std::uint32_t>(std::stoul(text.substr(start, end - start))));
        end = start;
    }
    result.negative_ = negative;
    result.trim();
    out = std::move(result);
    return true;
}

void BigInt::trim() {
    trim_limbs(limbs_);
    if (limbs_.empty()) {
        negative_ = false;
    }
}

BigInt BigInt::abs() const {
    BigInt result = *this;
    result.negative_ = false;
    return result;
}

std::string BigInt::to_string() const {
    if (limbs_.empty()) {
        return "0";
    }
    std::string result = negative_ ? "-" : "";
    result += std::to_string(limbs_.back());
    for (std::size_t i = limbs_.size() - 1; i-- > 0;) {
        const std::string chunk = std::to_string(limbs_[i]);
        result.append(static_cast<std::size_t>(kBaseDigits) - chunk.size(), '0');
        result += chunk;
    }
    return result;
}

double BigInt::to_double() const {
    const auto [mantissa, dropped] = approximate(limbs_);
    const double magnitude =
        mantissa * std::pow(static_cast<double>(kBase), static_cast<double>(dropped));
    return negative_ ? -magnitude : magnitude;
}

std::uint32_t BigInt::mod(std::uint32_t modulus) const {
    std::uint64_t residue = 0;
    for (std::size_t i = limbs_.size(); i-- > 0;) {
        residue = (residue * kBase + limbs_[i]) % modulus;
    }
    if (negative_ && residue != 0) {
        residue = modulus - residue;
    }
    return static_cast<std::uint32_t>(residue);
}

BigInt operator-(const BigInt& value) {
    BigInt result = value;
    if (!result.limbs_.empty()) {
        result.negative_ = !result.negative_;
    }
    return result;
}

BigInt operator+(const BigInt& lhs, const BigInt& rhs) {
    BigInt result;
    if (lhs.negative_ == rhs.negative_) {
        result.limbs_ = add_magnitude(lhs.limbs_, rhs.limbs_);
        result.negative_ = lhs.negative_;
    } else if (compare_magnitude(lhs.limbs_, rhs.limbs_) >= 0) {
        result.limbs_ = sub_magnitude(lhs.limbs_, rhs.limbs_);
        result.negative_ = lhs.negative_;
    } else {
        result.limbs_ = sub_magnitude(rhs.limbs_, lhs.limbs_);
        result.negative_ = rhs.negative_;
    }
    result.trim();
    return result;
}

BigInt operator-(const BigInt& lhs, const BigInt& rhs) {
    return lhs + (-rhs);
}

BigInt operator*(const BigInt& lhs, const BigInt& rhs) {
    BigInt result;
    result.limbs_ = mul_magnitude(lhs.limbs_, rhs.limbs_);
    result.negative_ = lhs.negative_ != rhs.negative_;
    result.trim();
    return result;
}

void BigInt::divmod(const BigInt& lhs, const BigInt& rhs, BigInt& quotient,
                    BigInt& remainder) {
    if (rhs.is_zero()) {
        throw std::domain_error("integer division by zero");
    }
    quotient = BigInt();
    remainder = BigInt();
    if (fits_u64(lhs.limbs_) && fits_u64(rhs.limbs_)) {
        const std::uint64_t dividend = to_u64(lhs.limbs_);
        const std::uint64_t divisor = to_u64(rhs.limbs_);
        quotient.limbs_ = from_u64(dividend / divisor);
        quotient.negative_ = lhs.negative_ != rhs.negative_;
        quotient.trim();
        remainder.limbs_ = from_u64(dividend % divisor);
        remainder.negative_ = lhs.negative_;
        remainder.trim();
        return;
    }
    if (compare_magnitude(lhs.limbs_, rhs.limbs_) < 0) {
        remainder = lhs;
        return;
    }
    if (rhs.limbs_.size() == 1) {
        // Short division by a single limb.
        const std::uint64_t divisor = rhs.limbs_[0];
        Limbs quotient_limbs(lhs.limbs_.size(), 0);
        std::uint64_t carry = 0;
        for (std::size_t i = lhs.limbs_.size(); i-- > 0;) {
            const std::uint64_t current = carry * kBase + lhs.limbs_[i];
            quotient_limbs[i] = static_cast<std::uint32_t>(current / divisor);
            carry = current % divisor;
        }
        quotient.limbs_ = std::move(quotient_limbs);
        quotient.negative_ = lhs.negative_ != rhs.negative_;
        quotient.trim();
        remainder.limbs_ = from_u64(carry);
        remainder.negative_ = lhs.negative_;
        remainder.trim();
        return;
    }

    // Schoolbook long division in base 1e9; each quotient limb is found by
    // binary search, which is plenty for the operand sizes seen here.
    const Limbs& divisor = rhs.limbs_;
    Limbs quotient_limbs(lhs.limbs_.size(), 0);
    Limbs current;
    for (std::size_t i = lhs.limbs_.size(); i-- > 0;) {
        current.insert(current.begin(), lhs.limbs_[i]);
        trim_limbs(current);
        std::uint32_t low = 0;
        std::uint32_t high = kBase - 1;
        while (low < high) {
            const std::uint32_t mid = low + (high - low + 1) / 2;
            if (compare_magnitude(mul_small(divisor, mid), current) <= 0) {
                low = mid;
            } else {
                high = mid - 1;
            }
        }
        quotient_limbs[i] = low;
        if (low != 0) {
            current = sub_magnitude(current, mul_small(divisor, low));
        }
    }

    quotient.limbs_ = std::move(quotient_limbs);
    quotient.negative_ = lhs.negative_ != rhs.negative_;
    quotient.trim();
    remainder.limbs_ = std::move(current);
    remainder.negative_ = lhs.negative_;
    remainder.trim();
}

BigInt operator/(const BigInt& lhs, const BigInt& rhs) {
    BigInt quotient;
    BigInt remainder;
    BigInt::divmod(lhs, rhs, quotient, remainder);
    return quotient;
}

BigInt operator%(const BigInt& lhs, const BigInt& rhs) {
    BigInt quotient;
    BigInt remainder;
    BigInt::divmod(lhs, rhs, quotient, remainder);
    return remainder;
}

bool operator==(const BigInt& lhs, const BigInt& rhs) {
    return lhs.negative_ == rhs.negative_ && lhs.limbs_ == rhs.limbs_;
}

bool operator!=(const BigInt& lhs, const BigInt& rhs) {
    return !(lhs == rhs);
}

bool operator<(const BigInt& lhs, const BigInt& rhs) {
    if (lhs.negative_ != rhs.negative_) {
        return lhs.negative_;
    }
    const int magnitude = compare_magnitude(lhs.limbs_, rhs.limbs_);
    return lhs.negative_ ? magnitude > 0 : magnitude < 0;
}

bool operator>(const BigInt& lhs, const BigInt& rhs) {
    return rhs < lhs;
}

bool operator<=(const BigInt& lhs, const BigInt& rhs) {
    return !(rhs < lhs);
}

bool operator>=(const BigInt& lhs, const BigInt& rhs) {
    return !(lhs < rhs);
}

BigInt BigInt::gcd(BigInt lhs, BigInt rhs) {
    lhs = lhs.abs();
    rhs = rhs.abs();
    while (!rhs.is_zero()) {
        if (fits_u64(lhs.limbs_) && fits_u64(rhs.limbs_)) {
            std::uint64_t a = to_u64(lhs.limbs_);
            std::uint64_t b = to_u64(rhs.limbs_);
            while (b != 0) {
                const std::uint64_t remainder = a % b;
                a = b;
                b = remainder;
            }
            BigInt result;
            result.limbs_ = from_u64(a);
            return result;
        }
        BigInt remainder = lhs % rhs;
        lhs = std::move(rhs);
        rhs = std::move(remainder);
    }
    return lhs;
}

BigInt BigInt::pow10(unsigned exponent) {
    BigInt result(1);
    while (exponent >= static_cast<unsigned>(kBaseDigits)) {
        result.limbs_.insert(result.limbs_.begin(), 0);
        exponent -= kBaseDigits;
    }
    std::uint32_t factor = 1;
    for (unsigned i = 0; i < exponent; ++i) {
        factor *= 10;
    }
    result.limbs_ = mul_small(result.limbs_, factor);
    return result;
}

BigInt BigInt::isqrt(const BigInt& value) {
    if (value.sign() <= 0) {
        return BigInt(0);
    }
    // Integer Newton iteration from 10^ceil(digits/2) >= sqrt(value), which
    // decreases monotonically to the floor of the root.
    const auto digits = static_cast<unsigned>(value.to_string().size());
    BigInt estimate = pow10((digits + 1) / 2);
    const BigInt two(2);
    while (true) {
        const BigInt next = (estimate + value / estimate) / two;
        if (next >= estimate) {
            return estimate;
        }
        estimate = next;
    }
}

// -------------------------------------------------------------- Rational

Rational::Rational(BigInt numerator, BigInt denominator)
    : num_(std::move(numerator)), den_(std::move(denominator)) {
    if (den_.is_zero()) {
        throw std::domain_error("rational with zero denominator");
    }
    normalize();
}

void Rational::normalize() {
    if (den_.is_negative()) {
        num_ = -num_;
        den_ = -den_;
    }
    if (num_.is_zero()) {
        den_ = BigInt(1);
        return;
    }
    const BigInt divisor = BigInt::gcd(num_, den_);
    if (divisor != BigInt(1)) {
        num_ = num_ / divisor;
        den_ = den_ / divisor;
    }
}

bool Rational::parse(const std::string& text, Rational& out) {
    const auto slash = text.find('/');
    if (slash == std::string::npos) {
        return parse_decimal(text, out);
    }
    if (text.find('/', slash + 1) != std::string::npos) {
        return false;
    }
    Rational numerator;
    Rational denominator;
    if (!parse_decimal(text.substr(0, slash), numerator) ||
        !parse_decimal(text.substr(slash + 1), denominator) || denominator.is_zero()) {
        return false;
    }
    out = numerator / denominator;
    return true;
}

Rational Rational::abs() const {
    Rational result = *this;
    result.num_ = result.num_.abs();
    return result;
}

double Rational::to_double() const {
    const auto [num_mantissa, num_dropped] = approximate(num_.abs().limbs_);
    const auto [den_mantissa, den_dropped] = approximate(den_.limbs_);
    if (num_mantissa == 0.0) {
        return 0.0;
    }
    const double magnitude =
        num_mantissa / den_mantissa *
        std::pow(static_cast<double>(kBase), static_cast<double>(num_dropped - den_dropped));
    return num_.is_negative() ? -magnitude : magnitude;
}

std::string Rational::to_string() const {
    if (num_.is_zero()) {
        return "0";
    }

    // A terminating decimal needs a denominator of the form 2^a * 5^b.
    BigInt remaining = den_;
    unsigned twos = 0;
    unsigned fives = 0;
    const BigInt two(2);
    const BigInt five(5);
    while ((remaining % two).is_zero()) {
        remaining = remaining / two;
        ++twos;
    }
    while ((remaining % five).is_zero()) {
        remaining = remaining / five;
        ++fives;
    }
    if (remaining != BigInt(1)) {
        return num_.to_string() + "/" + den_.to_string();
    }

    // value = digits * 10^-places, with digits an integer.
    long long places = std::max(twos, fives);
    const BigInt scaled = num_ * BigInt::pow10(static_cast<unsigned>(places)) / den_;
    std::string digits = scaled.abs().to_string();
    while (digits.size() > 1 && digits.back() == '0') {
        digits.pop_back();
        --places;
    }

    const std::string sign = num_.is_negative() ? "-" : "";
    const long long count = static_cast<long long>(digits.size());
    const long long leading_exponent = count - 1 - places;
    if (leading_exponent < -6 || leading_exponent >= 16) {
        std::string result = sign + digits.substr(0, 1);
        if (count > 1) {
            result += "." + digits.substr(1);
        }
        return result + "e" + std::to_string(leading_exponent);
    }
    if (places <= 0) {
        return sign + digits + std::string(static_cast<std::size_t>(-places), '0');
    }
    if (places >= count) {
        return sign + "0." + std::string(static_cast<std::size_t>(places - count), '0') +
               digits;
    }
    return sign + digits.substr(0, static_cast<std::size_t>(count - places)) + "." +
           digits.substr(static_cast<std::size_t>(count - places));
}

Rational operator-(const Rational& value) {
    Rational result = value;
    result.num_ = -result.num_;
    return result;
}

Rational operator+(const Rational& lhs, const Rational& rhs) {
    if (lhs.den_ == rhs.den_) {
        return Rational(lhs.num_ + rhs.num_, lhs.den_);
    }
    return Rational(lhs.num_ * rhs.den_ + rhs.num_ * lhs.den_, lhs.den_ * rhs.den_);
}

Rational operator-(const Rational& lhs, const Rational& rhs) {
    return lhs + (-rhs);
}

Rational operator*(const Rational& lhs, const Rational& rhs) {
    return Rational(lhs.num_ * rhs.num_, lhs.den_ * rhs.den_);
}

Rational operator/(const Rational& lhs, const Rational& rhs) {
    if (rhs.is_zero()) {
        throw std::domain_error("rational division by zero");
    }
    return Rational(lhs.num_ * rhs.den_, lhs.den_ * rhs.num_);
}

bool operator==(const Rational& lhs, const Rational& rhs) {
    return lhs.num_ == rhs.num_ && lhs.den_ == rhs.den_;
}

bool operator!=(const Rational& lhs, const Rational& rhs) {
    return !(lhs == rhs);
}

bool operator<(const Rational& lhs, const Rational& rhs) {
    return lhs.num_ * rhs.den_ < rhs.num_ * lhs.den_;
}

bool operator>(const Rational& lhs, const Rational& rhs) {
    return rhs < lhs;
}

bool operator<=(const Rational& lhs, const Rational& rhs) {
    return !(rhs < lhs);
}

bool operator>=(const Rational& lhs, const Rational& rhs) {
    return !(lhs < rhs);
}

} // namespace analog
