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
// form such as (par R1 R2) that the topology pass produced, so that results
// keep that structure instead of being multiplied out.
//
// Treating forms as independent indeterminates is only exact while they are
// independent. When a symbol occurs in two of them, or twice in one, an
// identity could go unnoticed, so par and vdiv are then expanded into
// arithmetic and only the symbols themselves stay indeterminate.
class Canonicalizer {
  public:
    // `expressions` are all the expressions that will be converted; they fix
    // the set and order of indeterminates. Pass them simplified
    // (simplify_expr), and convert those same expressions.
    explicit Canonicalizer(const std::vector<Expr>& expressions);

    // Throws std::domain_error when the expression divides by zero.
    RationalFunction convert(const Expr& expr) const;

    // A compact expression equal to `value`: the polynomial part split off,
    // par and vdiv shapes recognized, and sums factored.
    Expr render(const RationalFunction& value) const;

  private:
    bool expand_idioms_ = false;
    std::vector<Expr> symbols_;      // indeterminate id -> expression
    std::map<std::string, int> ids_; // to_string(expression) -> id

    void collect(const Expr& expr, std::map<std::string, Expr>& found) const;
};

// The canonical form of one expression: reduced to lowest terms and rendered
// compactly. nullopt when it divides by zero or would be too large to expand.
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
