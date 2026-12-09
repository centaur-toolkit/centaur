#pragma once

#include "centaur/expr.h"
#include "centaur/rational.h"

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace analog {

// The physical dimension of a quantity as exponents of volt, ampere and
// second: resistance is volt / ampere, capacitance ampere second / volt.
struct Dimension {
    Rational voltage;
    Rational current;
    Rational time;

    bool is_dimensionless() const {
        return voltage.is_zero() && current.is_zero() && time.is_zero();
    }

    friend bool operator==(const Dimension& lhs, const Dimension& rhs) {
        return lhs.voltage == rhs.voltage && lhs.current == rhs.current &&
               lhs.time == rhs.time;
    }
    friend bool operator!=(const Dimension& lhs, const Dimension& rhs) {
        return !(lhs == rhs);
    }
    // Dimension of a product and of a quotient of quantities.
    friend Dimension operator*(const Dimension& lhs, const Dimension& rhs);
    friend Dimension operator/(const Dimension& lhs, const Dimension& rhs);
    // Dimension of a quantity raised to a power.
    Dimension power(const Rational& exponent) const;
};

namespace dimensions {
Dimension dimensionless();
Dimension voltage();
Dimension current();
Dimension resistance();
Dimension conductance();
Dimension power();
Dimension time();
Dimension frequency();
Dimension capacitance();
Dimension inductance();
Dimension charge();
Dimension energy();
} // namespace dimensions

// "resistance", "voltage", ..., or exponents such as "voltage^2 current^-1"
// for a dimension without a name.
std::string to_string(const Dimension& dimension);
// The SI unit: "V", "A", "ohm", "S", "W", "s", "Hz", "F", "H", "C", "J", an
// empty string for a dimensionless quantity, or a product such as "V^2 A^-1".
std::string unit_symbol(const Dimension& dimension);
// The dimension with the given name, as to_string() spells it; also "gain"
// and "number" for dimensionless.
std::optional<Dimension> parse_dimension(const std::string& name);

// Thrown when quantities of different dimensions are added, compared, or
// used where another dimension is required. what() explains which
// expression, what was required, and where the symbols involved got theirs.
class DimensionError : public std::runtime_error {
  public:
    using std::runtime_error::runtime_error;
};

// Infers the dimensions of the symbols in a set of expressions.
//
// Every symbol's dimension is an unknown. Each use adds a linear constraint
// between unknowns: the terms of a sum have one dimension, a product has the
// sum of its factors' exponents, and so on. The constraints are solved as
// they are added, and one that cannot hold throws DimensionError.
//
// A numeric literal is an unknown as well, because numbers in netlists
// carry unwritten units: in (mul 0.4 R1) the 0.4 may be amperes. So a
// mismatch that a number could absorb is not an error, and what is known
// about a symbol comes in two strengths: what the constraints prove, and
// what follows if the numbers still free are plain, unitless numbers.
class DimensionAnalysis {
  public:
    enum class Numbers {
        Unknown, // only what the constraints prove
        Plain,   // also assume numbers left free are dimensionless
    };

    // The symbol has this dimension. `context` says where, for messages.
    void declare(const std::string& symbol,
                 const Dimension& dimension,
                 const std::string& context);

    // The expression has this dimension.
    void require(const Expr& expr, const Dimension& dimension, const std::string& context);

    // The expression is dimensionally consistent, whatever its dimension:
    // for a relation (eq a b) that both sides agree.
    void check(const Expr& expr, const std::string& context);

    // Every symbol seen so far, in alphabetical order.
    std::vector<std::string> symbols() const;

    // The symbol's dimension, when it is determined.
    std::optional<Dimension> dimension_of(const std::string& symbol,
                                          Numbers numbers = Numbers::Unknown) const;

    // The expression's dimension, when it is determined. Does not add
    // constraints; nullopt also when the expression is inconsistent.
    std::optional<Dimension> dimension_of(const Expr& expr,
                                          Numbers numbers = Numbers::Unknown) const;

  private:
    // A dimension as a linear form: sum of coefficient * unknown, times a
    // known dimension. Unknowns are symbols and internal ones (numbers and
    // the results of unknown operators), whose names no symbol can have.
    struct Form {
        std::map<std::string, Rational> terms;
        Dimension constant;

        static Form of(const std::string& unknown);
        static Form of(const Dimension& dimension);
        // *this = *this * other^factor
        void combine(const Form& other, const Rational& factor);
        Form power(const Rational& factor) const;
    };

    // One step of the undo log, so that a use that fails can be taken back
    // without copying the analysis.
    struct Step {
        enum class Kind { Bound, Symbol, Reason } kind;
        std::string name;
    };
    struct Mark {
        std::size_t steps;
        std::size_t numbers;
        int results;
    };

    // Solved unknowns. A form may mention unknowns bound later; resolve()
    // follows them, so binding never rewrites earlier entries.
    std::map<std::string, Form> bound_;
    std::map<std::string, std::string> reasons_; // symbol -> the use that bound it
    std::set<std::string> symbols_;
    std::vector<std::string> numbers_; // unknowns of numeric literals, oldest first
    int results_ = 0;                  // unknowns of unknown operators' results
    std::vector<Step> steps_;
    // *this with the numbers still free taken as plain; built on demand.
    mutable std::shared_ptr<const DimensionAnalysis> plain_;

    Mark mark() const;
    void undo_to(const Mark& mark);
    template <class Action>
    void guarded(Action&& action);

    Form symbol(const std::string& name);
    Form number();
    Form infer(const Expr& expr, const std::string& context);
    Form resolve(const Form& form) const;
    void equate(const Form& lhs,
                const Form& rhs,
                const std::string& context,
                const Expr* subject);
    bool bind(const Form& difference, const std::string& context);
    const DimensionAnalysis& plain() const;
    std::optional<Dimension> determined(const Form& form) const;
    std::string describe(const Form& form) const;
    std::string explain(const Expr& expr) const;
};

} // namespace analog
