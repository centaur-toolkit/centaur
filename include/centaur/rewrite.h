#pragma once

#include "centaur/egraph.h"
#include "centaur/expr.h"

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace analog {

struct Rewrite {
    std::string name;
    Expr lhs;
    Expr rhs;
};

struct SaturationResult {
    int iterations = 0;
    int applied = 0;
    bool hit_node_limit = false;
    std::map<std::string, int> rule_counts;
};

// Saturation stops early once the e-graph holds this many e-classes.
constexpr std::size_t kDefaultNodeLimit = 20000;

struct Extraction {
    Expr expr;
    double cost = 0.0;
};

SaturationResult saturate(EGraph& graph,
                          const std::vector<Rewrite>& rules,
                          int max_iterations,
                          std::size_t node_limit = kDefaultNodeLimit);

Extraction extract_best(EGraph& graph, int root_class, int rounds = 48);

// Adds `expr` to the graph and, in the same e-class, its canonical form
// (reduced to lowest terms and rendered compactly) when there is one. Rules
// then explore from both, and extraction returns whichever reads best.
int add_with_canonical_form(EGraph& graph, const Expr& expr);

Expr optimize_expr(const Expr& expr,
                   const std::vector<Rewrite>& rules,
                   int max_iterations = 12);

} // namespace analog
