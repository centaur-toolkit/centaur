#pragma once

#include "centaur/expr.h"
#include "centaur/polynomial.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace analog {

// Converts expressions to canonical rational functions and back.
//
// Sums, products, quotients and negations are interpreted exactly. Anything
// else becomes a single indeterminate: a symbol such as R1, or a structural
// form such as (par R1 R2) or (vdiv Vin R1 R2) that the topology pass
// produced, so that results keep that structure instead of being multiplied
// out.
//
// Treating forms as indeterminates is only exact while they are algebraically
// independent; otherwise an identity between them would go unnoticed. They
// are independent when they can be ordered so that each depends on a symbol
// none of the earlier ones contain: (vdiv Vin R1 R2) and (par R1 R2) are,
// because only the first has Vin, while (par R1 R2) next to R1 and R2
// themselves is not. That a form really depends on a symbol is established
// by evaluating it at two points that differ only there. When the forms are
// not independent, par and vdiv are expanded into arithmetic and only the
// symbols stay indeterminate. A form whose definition is just a polynomial,
// such as (par R R), is replaced by it.
class Canonicalizer {
  public:
    // What to do with structural forms such as (par R1 R2).
    enum class Forms {
        Keep,   // as indeterminates when independent, otherwise expand
        Expand, // always expand them into arithmetic
    };

    explicit Canonicalizer(Forms forms = Forms::Keep)
        : expand_idioms_(forms == Forms::Expand) {}

    // Whether structural forms were expanded, by request or by necessity.
    bool expanded() const { return expand_idioms_; }

    // Converts all the expressions over one shared set of indeterminates,
    // which later calls to render() refer to. Throws std::domain_error when
    // an expression divides by zero.
    std::vector<RationalFunction> convert(const std::vector<Expr>& expressions);

    // A compact expression equal to `value`: the polynomial part split off,
    // par and vdiv shapes recognized, and sums factored.
    Expr render(const RationalFunction& value) const;

  private:
    bool expand_idioms_ = false;
    std::vector<Expr> symbols_;      // indeterminate id -> expression
    std::map<std::string, int> ids_; // to_string(expression) -> id

    static std::optional<Expr> polynomial_definition(const Expr& idiom);
    static Expr inline_polynomial_idioms(const Expr& expr);
    static bool independent(const std::map<std::string, Expr>& indeterminates);

    void collect(const Expr& expr, std::map<std::string, Expr>& found) const;
    void assign_ids(const std::vector<Expr>& expressions);
    RationalFunction convert_one(const Expr& expr) const;
};

// The canonical form of one expression: reduced to lowest terms and rendered
// compactly. Structural forms are kept when they are independent, unless
// expanding them gives a smaller result, as for Vin - (vdiv Vin R1 R2).
// nullopt when the expression divides by zero or would be too large to
// expand.
std::optional<Expr> canonical_form(const Expr& expr);

// Budget of polynomial term operations for one canonicalization, roughly a
// microsecond each. Expanded forms can be exponentially large (a symbolic
// ladder gains a factor of three to five per stage); past the budget the
// callers fall back. The default covers results of several hundred terms,
// beyond which an expanded form is not readable anyway.
constexpr std::size_t kDefaultCanonicalWorkLimit = 150000;

// The budget in effect, process-wide. Lowering it makes more systems take
// the fallback path; it is not synchronized, so set it before solving.
std::size_t canonical_work_limit();
void set_canonical_work_limit(std::size_t term_operations);

// canonical_form() does not attempt expressions with more nodes than this:
// they are already the fallback output of a system that exceeded the budget.
constexpr std::size_t kCanonicalNodeLimit = 2000;

} // namespace analog
