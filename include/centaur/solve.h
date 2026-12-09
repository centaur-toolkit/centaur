#pragma once

#include "centaur/expr.h"

#include <string>
#include <vector>

namespace analog {

enum class RelationOp {
    Equal,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
};

struct Constraint {
    RelationOp op;
    Expr lhs;
    Expr rhs;
};

struct ConstraintSolution {
    RelationOp op;
    Expr value;
    // Solution terms form a disjunction; a term with joins_previous set is
    // conjoined with the term before it (the two bounds of one interval).
    bool joins_previous = false;
};

enum class SolutionKind {
    Solved,      // terms describe the solution set
    NoSolution,  // no value satisfies the constraints
    AllValues,   // every value satisfies the constraints
    Unsupported, // the constraints are outside what the solver handles
};

struct SolutionSet {
    SolutionKind kind = SolutionKind::Unsupported;
    std::vector<ConstraintSolution> terms;
};

// Exact solution set of the conjunction of constraints for one variable.
// Inequalities over rational functions of the variable are solved by sign
// analysis over all real numbers and may yield a union of intervals.
SolutionSet solve_constraint_set(const std::vector<Constraint>& constraints,
                                 const std::string& variable);

// Convenience forms: the terms of a Solved set, otherwise empty.

std::vector<ConstraintSolution> solve_constraint_for(
    const Constraint& constraint,
    const std::string& variable);

std::vector<ConstraintSolution> solve_constraints_for(
    const std::vector<Constraint>& constraints,
    const std::string& variable);

} // namespace analog
