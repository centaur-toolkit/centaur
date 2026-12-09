// These tests rely on assert(); keep it active in Release builds (CI uses
// -DCMAKE_BUILD_TYPE=Release, which defines NDEBUG).
#undef NDEBUG

#include "centaur/analog_rules.h"
#include "centaur/constraint.h"
#include "centaur/mna.h"
#include "centaur/netlist.h"
#include "centaur/parser.h"
#include "centaur/rewrite.h"
#include "centaur/solve.h"
#include "centaur/topology.h"

#include <cassert>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

std::string optimize_to_string(const std::string& input) {
    const auto expr = analog::parse_expr(input);
    return analog::to_string(analog::optimize_expr(expr, analog::analog_rules(), 12));
}

std::string optimize_to_string(const analog::Expr& expr) {
    return analog::to_string(analog::optimize_expr(expr, analog::analog_rules(), 12));
}

std::string optimize_to_result_string(const std::string& input) {
    const auto expr = analog::parse_expr(input);
    return analog::to_result_string(
        analog::optimize_expr(expr, analog::analog_rules(), 12));
}

analog::Expr substitute_atoms(
    const analog::Expr& expr,
    const std::unordered_map<std::string, std::string>& substitutions) {
    if (expr.is_atom()) {
        const auto found = substitutions.find(expr.op);
        if (found != substitutions.end()) {
            return analog::atom(found->second);
        }
        return expr;
    }

    std::vector<analog::Expr> args;
    args.reserve(expr.args.size());
    for (const auto& arg : expr.args) {
        args.push_back(substitute_atoms(arg, substitutions));
    }
    return analog::call(expr.op, std::move(args));
}

bool either(const std::string& value, const std::string& lhs, const std::string& rhs) {
    return value == lhs || value == rhs;
}

std::pair<std::string, std::string> thevenin_to_strings(const analog::Circuit& circuit,
                                                        const std::string& positive,
                                                        const std::string& negative) {
    const auto th = analog::solve_thevenin(circuit, positive, negative);
    return {
        analog::to_string(analog::optimize_expr(th.vth, analog::analog_rules(), 12)),
        analog::to_string(analog::optimize_expr(th.rth, analog::analog_rules(), 12)),
    };
}

std::pair<std::string, std::string> thevenin_to_strings(const std::string& netlist,
                                                        const std::string& positive,
                                                        const std::string& negative) {
    return thevenin_to_strings(analog::parse_netlist(netlist), positive, negative);
}

std::string node_voltage_string(const std::string& netlist, const std::string& node) {
    const auto voltages = analog::solve_node_voltages(analog::parse_netlist(netlist));
    return analog::to_result_string(
        analog::optimize_expr(voltages.at(node), analog::analog_rules(), 12));
}

// Small and large physical magnitudes must not be rounded to zero or make the
// MNA matrix look singular.
void test_numeric_scale() {
    assert(optimize_to_result_string("(add 1e-9 1e-9)") == "2e-9");
    assert(optimize_to_result_string("(mul 2 3e-9)") == "6e-9");
    assert(optimize_to_result_string("(par 1e-12 1e-12)") == "5e-13");
    assert(optimize_to_result_string("(add 5e-13 R)") == "(add 5e-13 R)");
    // Genuine cancellation is still exact.
    assert(optimize_to_result_string("(sub 0.3 (add 0.1 0.2))") == "0");
    assert(optimize_to_result_string("(sub 3e-9 (add 1e-9 2e-9))") == "0");

    assert(node_voltage_string("V1 a 0 1\nR1 a b 1e12\nR2 b 0 1e12\n", "b") == "0.5");
    assert(node_voltage_string("V1 a 0 10\nR1 a b 1e-9\nR2 b 0 1e-9\n", "b") == "5");
    assert(node_voltage_string("V1 a 0 1e-9\nR1 a b 1\nR2 b 0 1\n", "b") == "5e-10");
    // A 1 ohm resistor between two teraohm legs still counts, exactly.
    assert(node_voltage_string(
               "V1 a 0 1\nR1 a b 1e12\nR2 b c 1\nR3 c 0 1e12\nR4 b 0 1e12\n", "b") ==
           "1000000000001/3000000000002");
    // Exact arithmetic: nothing below a fixed threshold is mistaken for zero.
    assert(optimize_to_result_string("(sub (add 1 1e-20) 1)") == "1e-20");
}

std::vector<std::string> solution_strings(const std::vector<std::string>& constraint_texts,
                                          const std::string& variable) {
    std::vector<analog::Constraint> constraints;
    for (const auto& text : constraint_texts) {
        constraints.push_back(analog::parse_constraint(analog::parse_expr(text)));
    }
    std::vector<std::string> rendered;
    for (const auto& solution : analog::solve_constraints_for(constraints, variable)) {
        std::string prefix;
        if (solution.op != analog::RelationOp::Equal) {
            prefix = analog::constraint_op_text(solution.op) + " ";
        }
        rendered.push_back(prefix + analog::to_result_string(solution.value));
    }
    return rendered;
}

using Strings = std::vector<std::string>;

// The constraint solver works in exact rationals: no tolerance decides
// whether a coefficient or a root is zero, and irrational roots stay symbolic.
void test_exact_solver() {
    assert(solution_strings({"(eq (mul 1e-9 R) 3e-18)"}, "R") == Strings{"3e-9"});
    assert(solution_strings({"(eq (mul R R) 2)"}, "R") ==
           (Strings{"(neg (sqrt 2))", "(sqrt 2)"}));
    assert(solution_strings({"(eq (mul R R) 8)"}, "R") ==
           (Strings{"(neg (mul 2 (sqrt 2)))", "(mul 2 (sqrt 2))"}));
    assert(solution_strings({"(eq (add (mul R R) R) 1)"}, "R") ==
           (Strings{"(neg (add 0.5 (mul 0.5 (sqrt 5))))",
                    "(add -0.5 (mul 0.5 (sqrt 5)))"}));
    assert(solution_strings({"(eq (mul -3 R R) -2)"}, "R") ==
           (Strings{"(neg (mul 1/3 (sqrt 6)))", "(mul 1/3 (sqrt 6))"}));
    assert(solution_strings({"(eq (mul R R) -4)"}, "R").empty());
    // A root that makes a denominator vanish is not a solution.
    assert(solution_strings({"(eq (div (mul R R) (sub R 1)) (div 1 (sub R 1)))"}, "R") ==
           Strings{"-1"});
    // Linear systems with widely scaled coefficients stay exact.
    assert(solution_strings({"(eq (add (mul 1e-12 x) y) 1)", "(eq (sub x y) 0)"}, "x") ==
           Strings{"1000000000000/1000000000001"});
}

std::string solution_kind(const std::string& constraint_text, const std::string& variable) {
    const auto result = analog::solve_constraint_set(
        {analog::parse_constraint(analog::parse_expr(constraint_text))}, variable);
    switch (result.kind) {
    case analog::SolutionKind::Solved:
        return "solved";
    case analog::SolutionKind::NoSolution:
        return "none";
    case analog::SolutionKind::AllValues:
        return "all";
    case analog::SolutionKind::Unsupported:
        break;
    }
    return "unsupported";
}

// Inequalities are solved over all reals by an exact sign chart, so poles and
// every crossing are accounted for.
void test_inequalities() {
    // 1/R <= 2 also holds for every negative R.
    assert(solution_strings({"(le (div 1 R) 2)"}, "R") == (Strings{"< 0", ">= 0.5"}));
    // 1/R > 2 needs 0 < R < 0.5, not just R < 0.5.
    const auto bounded = analog::solve_constraints_for(
        {analog::parse_constraint(analog::parse_expr("(gt (div 1 R) 2)"))}, "R");
    assert(bounded.size() == 2);
    assert(bounded[0].op == analog::RelationOp::Greater && !bounded[0].joins_previous);
    assert(bounded[1].op == analog::RelationOp::Less && bounded[1].joins_previous);
    assert(solution_strings({"(gt (div 1 R) 2)"}, "R") == (Strings{"> 0", "< 0.5"}));

    assert(solution_strings({"(lt (mul R R) 4)"}, "R") == (Strings{"> -2", "< 2"}));
    assert(solution_strings({"(gt (mul R R) 2)"}, "R") ==
           (Strings{"< (neg (sqrt 2))", "> (sqrt 2)"}));
    assert(solution_strings({"(ge (div (sub R 1) (mul (sub R 2) (sub R 3))) 0)"}, "R") ==
           (Strings{">= 1", "< 2", "> 3"}));
    // A double root touches zero without changing sign.
    assert(solution_strings({"(le (mul (sub R 1) (sub R 1)) 0)"}, "R") == Strings{"1"});
    assert(solution_strings({"(gt (mul (sub R 1) (sub R 1)) 0)"}, "R") ==
           (Strings{"< 1", "> 1"}));
    assert(solution_kind("(gt (mul R R) -1)", "R") == "all");
    assert(solution_kind("(lt (mul R R) 0)", "R") == "none");
    assert(solution_kind("(ge (add R 1) (add R 1))", "R") == "all");
    assert(solution_kind("(gt (add R 1) (add R 1))", "R") == "none");

    // Conjunctions intersect exactly, including irrational endpoints.
    assert(solution_strings({"(gt (mul R R) 2)", "(lt R 3)", "(gt R 0)"}, "R") ==
           (Strings{"> (sqrt 2)", "< 3"}));
    assert(solution_strings({"(lt (mul R R) 2)", "(lt (mul R R R) 100)", "(gt R 1.4142)"},
                            "R").empty());
    assert(solution_strings({"(le (mul R R) 2)", "(ge R 1.4142)"}, "R") ==
           (Strings{">= 1.4142", "<= (sqrt 2)"}));
    assert(solution_strings({"(ge R 2)", "(le R 2)"}, "R") == Strings{"2"});
    assert(solution_strings({"(gt R 2)", "(lt R 2)"}, "R").empty());
}

// Equations without a solution, or satisfied by every value, are reported as
// such instead of as a bogus expression.
void test_degenerate_equations() {
    assert(solution_kind("(eq (add R 1) (add R 2))", "R") == "none");
    assert(solution_kind("(eq (add R 1) (add R 1))", "R") == "all");
    assert(solution_kind("(eq (div 1 R) 0)", "R") == "none");
    assert(solution_kind("(eq (mul R R) -4)", "R") == "none");
    // R*R/R = 0 reduces to R = 0, where the original divides by zero.
    assert(solution_kind("(eq (div (mul R R) R) 0)", "R") == "none");
    // Isolation that cannot eliminate the variable is not a solution.
    assert(solution_kind("(eq (add R a) (add R b))", "R") == "unsupported");
    assert(solution_strings({"(eq (div Vin R) 2)"}, "R") == Strings{"(div Vin 2)"});
    // Constraints that do not mention the variable either hold or do not.
    assert(analog::solve_constraint_set(
               {analog::parse_constraint(analog::parse_expr("(eq 1 2)")),
                analog::parse_constraint(analog::parse_expr("(gt R 0)"))},
               "R")
               .kind == analog::SolutionKind::NoSolution);
}

std::string component_value(const std::string& netlist_line) {
    return analog::to_result_string(
        analog::parse_netlist(netlist_line + "\n").components.at(0).value);
}

// Netlist values accept SPICE scale suffixes with SPICE semantics.
void test_spice_suffixes() {
    assert(component_value("R1 a 0 10k") == "10000");
    assert(component_value("R1 a 0 10K") == "10000");
    assert(component_value("R1 a 0 4.7kohm") == "4700");
    assert(component_value("R1 a 0 1meg") == "1000000");
    assert(component_value("R1 a 0 2.2MEG") == "2200000");
    assert(component_value("R1 a 0 1M") == "0.001"); // M is milli in SPICE
    assert(component_value("I1 a 0 1mA") == "0.001");
    assert(component_value("V1 a 0 5V") == "5");
    assert(component_value("R1 a 0 1T") == "1000000000000");
    assert(component_value("R1 a 0 3G") == "3000000000");
    assert(component_value("R1 a 0 4.7u") == "0.0000047");
    assert(component_value("R1 a 0 10n") == "1e-8");
    assert(component_value("R1 a 0 1p") == "1e-12");
    assert(component_value("R1 a 0 1F") == "1e-15"); // F is femto in SPICE
    assert(component_value("R1 a 0 1mil") == "0.0000254");
    assert(component_value("R1 a 0 1e3k") == "1000000");
    // Symbols and expressions still work, with suffixes inside expressions.
    assert(component_value("R1 a 0 Rload") == "Rload");
    assert(component_value("R1 a 0 (add R 10k)") == "(add 10000 R)");

    const auto circuit = analog::parse_netlist(
        "V1 in 0 10\nR1 in out 10k\nR2 out 0 10k\n"
        ".constraint (le (current R1) 2m)\n");
    assert(node_voltage_string("V1 in 0 10\nR1 in out 10k\nR2 out 0 10k\n", "out") == "5");
    assert(analog::to_string(circuit.constraints.at(0)) == "(le (current R1) 0.002)");
    // Names inside observables are not numbers, even if they look like one.
    const auto named = analog::parse_netlist(
        "V1 2a 0 5\nR1 2a 0 1k\n.constraint (eq (voltage 2a 0) Vx)\n");
    assert(analog::to_string(named.constraints.at(0)) == "(eq (voltage 2a 0) Vx)");
}

std::string netlist_error(const std::string& netlist) {
    try {
        analog::parse_netlist(netlist);
    } catch (const std::runtime_error& error) {
        return error.what();
    }
    return "";
}

void test_duplicate_component_names() {
    assert(netlist_error("V1 a 0 10\nV1 b 0 5\nR1 a b 5\n") ==
           "line 2: duplicate component name 'V1' (first defined on line 1)");
    assert(netlist_error("* header\nR1 a 0 1\n\nr1 a 0 2\n") ==
           "line 4: duplicate component name 'r1' (first defined on line 2)");
    assert(netlist_error("R1 a 0 1\nR10 a 0 1\nR2 a 0 1\n").empty());
}

std::string operating_point_error(const std::string& netlist) {
    try {
        analog::solve_operating_point(analog::parse_netlist(netlist));
    } catch (const std::runtime_error& error) {
        return error.what();
    }
    return "";
}

bool mentions(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

// A singular MNA system names an unknown it cannot determine.
void test_singular_diagnostics() {
    // Two ideal voltage sources in parallel: the split of current is unknown.
    assert(mentions(operating_point_error("V1 a 0 10\nV2 a 0 5\n"), "cannot determine I(V2)"));
    // A node driven only by a current source has no DC path to ground.
    assert(mentions(operating_point_error("I1 a 0 1\n"), "cannot determine V(a)"));
    // A floating island of resistors.
    assert(mentions(operating_point_error("V1 a 0 1\nR1 a 0 1\nR2 b c 1\n"),
                    "cannot determine V(c)"));
    assert(operating_point_error("V1 a 0 1\nR1 a b 1\nR2 b 0 1\n").empty());
}

// A port held by an ideal voltage source has zero Thevenin resistance.
void test_thevenin_ideal_source_port() {
    assert(thevenin_to_strings("V1 a 0 1\nR1 a b 1\nR2 b 0 1\n", "a", "0") ==
           (std::pair<std::string, std::string>{"1", "0"}));
    assert(thevenin_to_strings("V1 a 0 Vs\nR1 a b R1\nE1 b 0 a 0 k\n", "b", "0").second ==
           "0");
    assert(thevenin_to_strings("V1 a 0 1\nR1 a b 1\nR2 b 0 1\n", "b", "0") ==
           (std::pair<std::string, std::string>{"0.5", "0.5"}));
}

std::string parse_error(const std::string& text) {
    try {
        analog::parse_expr(text);
    } catch (const std::runtime_error& error) {
        return error.what();
    }
    return "";
}

void test_parser_rejects_empty_calls() {
    assert(parse_error("(R1)") == "'(R1)' has no arguments; write 'R1' for an atom");
    assert(parse_error("(add (par) 1)") == "'(par)' has no arguments; write 'par' for an atom");
    assert(parse_error("()") == "invalid operator in expression");
    assert(parse_error("(neg R1)").empty());
    assert(parse_error("R1").empty());
}

// Associativity plus commutativity enumerates every bracketing and order of a
// long sum; the node limit must stop saturation and still allow extraction.
void test_saturation_node_limit() {
    const std::vector<analog::Rewrite> blowup{
        {"comm", analog::parse_expr("(add ?a ?b)"), analog::parse_expr("(add ?b ?a)")},
        {"assoc", analog::parse_expr("(add (add ?a ?b) ?c)"),
         analog::parse_expr("(add ?a (add ?b ?c))")},
        {"assoc-rev", analog::parse_expr("(add ?a (add ?b ?c))"),
         analog::parse_expr("(add (add ?a ?b) ?c)")},
    };
    analog::EGraph graph;
    const int root = graph.add(analog::parse_expr(
        "(add a (add b (add c (add d (add e (add f (add g (add h (add i j)))))))))"));
    const auto result = analog::saturate(graph, blowup, 100, 2000);
    assert(result.hit_node_limit);
    // At most one rule application's worth of nodes past the limit.
    assert(graph.total_classes() < 2000 + 16);
    const auto best = analog::extract_best(graph, root);
    assert(analog::to_string(best.expr).size() > 0);

    analog::EGraph small;
    small.add(analog::parse_expr("(add a b)"));
    assert(!analog::saturate(small, blowup, 100, 2000).hit_node_limit);
}

// Constraints describe the circuit's observables and survive rewriting,
// whether or not a rule fires.
void test_topology_keeps_constraints() {
    const std::string constraint = ".constraint (eq (voltage out 0) 2)\n";
    const auto merged = analog::rewrite_topology(
        analog::parse_netlist("V1 in 0 10\nR1 in out R\nR2 out 0 5\nR3 out 0 5\n" + constraint),
        {"out"});
    assert(merged.merged_parallel_resistor_groups == 1);
    assert(merged.circuit.constraints.size() == 1);
    assert(analog::circuit_to_netlist(merged.circuit).find(constraint) != std::string::npos);

    const auto untouched = analog::rewrite_topology(
        analog::parse_netlist("V1 in 0 10\nR1 in out R\nR2 out 0 5\n" + constraint),
        {"in", "out"});
    assert(untouched.removed_components == 0);
    assert(untouched.circuit.constraints.size() == 1);
}

// Nested sums and products print flat: association is not information.
void test_flat_display() {
    const auto shown = [](const std::string& text) {
        return analog::to_string(analog::parse_expr(text));
    };
    assert(shown("(add (add a b) c)") == "(add a b c)");
    assert(shown("(add a (add b (add c d)))") == "(add a b c d)");
    assert(shown("(mul (mul x y) (add (add a b) c))") == "(mul x y (add a b c))");
    assert(analog::to_result_string(analog::parse_expr("(add (add 1/2 b) c)")) ==
           "(add 0.5 b c)");
    // Only associative operators, and only into the same operator.
    assert(shown("(sub (sub a b) c)") == "(sub (sub a b) c)");
    assert(shown("(add (mul a b) c)") == "(add c (mul a b))");
    assert(shown("(div (div a b) c)") == "(div (div a b) c)");
}

} // namespace

int main() {
    assert(optimize_to_string("(mul Vin (div R2 (add R1 R2)))") ==
           "(vdiv Vin R1 R2)");
    const auto two_thirds = analog::optimize_expr(
        analog::parse_expr("(div 2 3)"), analog::analog_rules(), 12);
    assert(analog::to_string(two_thirds) == "2/3");
    assert(analog::to_result_string(two_thirds) == "2/3");
    assert(analog::to_result_string(analog::parse_expr("45.5")) == "45.5");
    assert(optimize_to_string("(div 90 10)") == "9");
    assert(optimize_to_string("(add (mul 1.5 25) 30)") == "67.5");
    assert(optimize_to_string("(div (mul 5 20) (add 5 20))") == "4");
    assert(optimize_to_string("(par 12 24 32)") == "6.4");
    assert(optimize_to_string("(div (mul (par 12 24) 32) (add (par 12 24) 32))") ==
           "6.4");
    assert(optimize_to_string(
               "(par (div (mul 120 120) 60) "
               "(div (mul 120 120) 100) "
               "(div (mul 120 120) 200))") == "40");
    assert(optimize_to_string("(div (mul 120 120) (add 60 100 200))") == "40");
    assert(optimize_to_string("(par (add 4 (par 24 12)) 6)") == "4");
    assert(optimize_to_string("(add 16 14 (par 5 (add 9 3 (par 24 (add 4 8)))))") ==
           "34");
    assert(optimize_to_string("(par (add 40 90) (add 60 10))") == "45.5");
    assert(optimize_to_string("(add (par 40 60) (par 90 10))") == "33");
    assert(optimize_to_string("(mul 90 (par 5 6 12 20))") == "180");
    assert(optimize_to_string("(div (mul 90 (par 5 6 12 20)) 5)") == "36");
    assert(optimize_to_string("(div (mul 90 (par 5 6 12 20)) 6)") == "30");
    assert(optimize_to_string("(div (mul 90 (par 5 6 12 20)) 12)") == "15");
    assert(optimize_to_string("(div (mul 90 (par 5 6 12 20)) 20)") == "9");
    assert(optimize_to_string("(div (add 190 (neg 50) 60) (add 6 12 24 8))") == "4");
    assert(optimize_to_string(
               "(mul 6 (div (add 190 (neg 50) 60) (add 6 12 24 8)))") == "24");
    assert(optimize_to_string(
               "(neg (mul 12 (div (add 190 (neg 50) 60) (add 6 12 24 8))))") ==
           "-48");
    assert(optimize_to_string(
               "(mul 24 (div (add 190 (neg 50) 60) (add 6 12 24 8)))") == "96");
    assert(optimize_to_string(
               "(neg (mul 8 (div (add 190 (neg 50) 60) (add 6 12 24 8))))") ==
           "-32");
    assert(optimize_to_string(
               "(neg (mul (div 12 (add 6 12 24 8)) (add 190 (neg 50) 60)))") ==
           "-48");
    assert(optimize_to_string(
               "(mul (div 24 (add 6 12 24 8)) (add 190 (neg 50) 60))") == "96");
    assert(optimize_to_string("(mul (div 12 (add 12 24)) 90)") == "30");
    assert(optimize_to_string("(mul 30 24)") == "720");
    assert(optimize_to_string("(div 9 (add (inv 5) (inv 10) (div 3 5)))") ==
           "10");
    assert(optimize_to_string("(add (mul 9 12) 10)") == "118");
    assert(optimize_to_string("(mul (div 20 (add 20 5)) 40)") == "32");
    assert(optimize_to_string("(add (neg 900) (mul 32 5))") == "-740");
    assert(optimize_to_string(
               "(mul 80 (div (par 36 (add 54 18)) "
               "(add 16 (par 36 (add 54 18)))))") == "48");
    assert(optimize_to_string(
               "(mul (div 18 (add 54 18)) "
               "(mul 80 (div (par 36 (add 54 18)) "
               "(add 16 (par 36 (add 54 18))))))") == "12");
    assert(optimize_to_string(
               "(mul (div 8 (add 8 (add 6 (par 20 5)))) 36)") == "16");
    assert(optimize_to_string(
               "(mul (div 20 (add 20 5)) "
               "(mul (div 8 (add 8 (add 6 (par 20 5)))) 36))") == "12.8");
    assert(optimize_to_string("(sub (add 10 13 18) 15)") == "26");
    assert(optimize_to_string("(sub 0 (sub (add 10 13 18) 20))") == "-21");
    assert(optimize_to_string("(sub (add 10 13) (sub (add 10 13 18) 20))") ==
           "2");
    const auto exercise_3_53_solution = analog::solve_constraint_for(
        analog::parse_constraint(
            analog::parse_expr("(eq (add 100 150 200 R) 500)")),
        "R");
    assert(exercise_3_53_solution.size() == 1);
    assert(analog::to_string(analog::optimize_expr(
               exercise_3_53_solution[0].value, analog::analog_rules(), 12)) ==
           "50");
    assert(optimize_to_string("(add 100 150 200 50)") == "500");
    const auto exercise_3_54_conductance = analog::optimize_expr(
        analog::parse_expr("(inv (add (inv 2) (inv 4) (inv 8) (inv 10)))"),
        analog::analog_rules(),
        12);
    assert(analog::to_string(exercise_3_54_conductance) == "40/39");
    assert(analog::to_result_string(exercise_3_54_conductance) == "40/39");
    assert(optimize_to_string("(add (inv 2) (inv 4) (inv 8) (inv 10))") ==
           "0.975");
    const auto exercise_3_55_resistor = analog::solve_constraint_for(
        analog::parse_constraint(
            analog::parse_expr("(eq (mul 277 (div 240 (add R 240))) 120)")),
        "R");
    assert(exercise_3_55_resistor.size() == 1);
    assert(analog::to_string(analog::optimize_expr(
               exercise_3_55_resistor[0].value, analog::analog_rules(), 12)) ==
           "314");
    assert(optimize_to_string("(mul (sub 277 120) (div 60 120))") == "78.5");
    assert(optimize_to_string("(mul 7 (add 4 5 6))") == "105");
    const auto exercise_3_56_voltage = analog::solve_constraint_for(
        analog::parse_constraint(
            analog::parse_expr("(eq (div V (add 4 5 6)) 7)")),
        "V");
    assert(exercise_3_56_voltage.size() == 1);
    assert(analog::to_string(analog::optimize_expr(
               exercise_3_56_voltage[0].value, analog::analog_rules(), 12)) ==
           "105");
    const auto exercise_3_57_limit = analog::solve_constraint_for(
        analog::Constraint{
            analog::RelationOp::LessEqual,
            analog::parse_expr("(div (sub 15 12) (add R 0.3))"),
            analog::parse_expr("2")},
        "R");
    // Over all reals the limit also holds below the pole at R = -0.3.
    assert(exercise_3_57_limit.size() == 2);
    assert(exercise_3_57_limit[0].op == analog::RelationOp::Less);
    assert(analog::to_string(exercise_3_57_limit[0].value) == "-0.3");
    assert(exercise_3_57_limit[1].op == analog::RelationOp::GreaterEqual);
    assert(!exercise_3_57_limit[1].joins_previous);
    assert(analog::to_string(analog::optimize_expr(
               exercise_3_57_limit[1].value, analog::analog_rules(), 12)) ==
           "1.2");
    const auto exercise_3_57_constraint = analog::parse_constraint(
        analog::parse_expr("(le (div 3 (add R 0.3)) 2)"));
    const auto exercise_3_57_built_limit =
        analog::solve_constraint_for(exercise_3_57_constraint, "R");
    assert(exercise_3_57_built_limit.size() == 2);
    assert(exercise_3_57_built_limit[1].op == analog::RelationOp::GreaterEqual);
    assert(analog::to_string(analog::optimize_expr(
               exercise_3_57_built_limit[1].value, analog::analog_rules(), 12)) ==
           "1.2");
    // With the physical assumption R > 0 only the textbook branch remains.
    const auto exercise_3_57_positive = analog::solve_constraints_for(
        {exercise_3_57_constraint,
         analog::parse_constraint(analog::parse_expr("(gt R 0)"))},
        "R");
    assert(exercise_3_57_positive.size() == 1);
    assert(exercise_3_57_positive[0].op == analog::RelationOp::GreaterEqual);
    assert(analog::to_string(exercise_3_57_positive[0].value) == "1.2");
    const auto exercise_3_57_strict_constraint = analog::parse_constraint(
        analog::parse_expr("(lt (div 3 (add R 0.3)) 2)"));
    const auto exercise_3_57_strict_limit =
        analog::solve_constraint_for(exercise_3_57_strict_constraint, "R");
    assert(exercise_3_57_strict_limit.size() == 2);
    assert(exercise_3_57_strict_limit[0].op == analog::RelationOp::Less);
    assert(exercise_3_57_strict_limit[1].op == analog::RelationOp::Greater);
    assert(analog::to_string(analog::optimize_expr(
               exercise_3_57_strict_limit[1].value, analog::analog_rules(), 12)) ==
           "1.2");
    const auto exercise_3_58_constraint = analog::parse_constraint(
        analog::parse_expr(
            "(eq (mul R (div 240 (add R 100)) "
            "(div 240 (add R 100))) 80)"));
    const auto exercise_3_58_solutions =
        analog::solve_constraint_for(exercise_3_58_constraint, "R");
    assert(exercise_3_58_solutions.size() == 2);
    assert(analog::to_string(exercise_3_58_solutions[0].value) == "20");
    assert(analog::to_string(exercise_3_58_solutions[1].value) == "500");
    const auto exercise_3_59_current = analog::optimize_expr(
        analog::parse_expr("(div 4 (add 2 4 6))"),
        analog::analog_rules(),
        12);
    assert(analog::to_result_string(exercise_3_59_current) == "1/3");
    assert(optimize_to_string("(mul 2 (div 4 (add 2 4 6)) (div 4 (add 2 4 6)))") ==
           "2/9");
    assert(analog::to_result_string(analog::optimize_expr(
               analog::parse_expr(
                   "(mul 4 (div 4 (add 2 4 6)) (div 4 (add 2 4 6)))"),
               analog::analog_rules(),
               12)) == "4/9");
    assert(analog::to_result_string(analog::optimize_expr(
               analog::parse_expr(
                   "(mul 6 (div 4 (add 2 4 6)) (div 4 (add 2 4 6)))"),
               analog::analog_rules(),
               12)) == "2/3");
    assert(optimize_to_string("(mul 100 (div 6 (add 4 5 6 7 8)))") == "20");
    assert(optimize_to_string("(div (sub 12 6) 2)") == "3");
    assert(optimize_to_string(
               "(sub (add (mul -80 (div 5 (add 3 5))) (mul 4 5)) 15)") ==
           "-45");
    const std::vector<analog::Constraint> exercise_3_65_constraints{
        analog::parse_constraint(analog::parse_expr("(eq (add I1 5) (add 4 3))")),
        analog::parse_constraint(analog::parse_expr("(eq (add I1 I2 7) 3)")),
        analog::parse_constraint(analog::parse_expr("(eq (add 2 Itop) 4)")),
        analog::parse_constraint(analog::parse_expr("(eq (add Itop I4) 5)")),
        analog::parse_constraint(analog::parse_expr("(eq (add Ibottom 6) I4)")),
        analog::parse_constraint(analog::parse_expr("(eq (add I3 2) Ibottom)")),
    };
    const auto exercise_3_65_i1 =
        analog::solve_constraints_for(exercise_3_65_constraints, "I1");
    assert(exercise_3_65_i1.size() == 1);
    assert(analog::to_string(exercise_3_65_i1[0].value) == "2");
    const auto exercise_3_65_i2 =
        analog::solve_constraints_for(exercise_3_65_constraints, "I2");
    assert(exercise_3_65_i2.size() == 1);
    assert(analog::to_string(exercise_3_65_i2[0].value) == "-6");
    const auto exercise_3_65_i3 =
        analog::solve_constraints_for(exercise_3_65_constraints, "I3");
    assert(exercise_3_65_i3.size() == 1);
    assert(analog::to_string(exercise_3_65_i3[0].value) == "-5");
    const auto exercise_3_65_i4 =
        analog::solve_constraints_for(exercise_3_65_constraints, "I4");
    assert(exercise_3_65_i4.size() == 1);
    assert(analog::to_string(exercise_3_65_i4[0].value) == "3");
    assert(optimize_to_string("(sub 8 (div 10 2))") == "3");
    assert(optimize_to_string("(mul 8 (div 72 (add 2 4)))") == "96");
    assert(optimize_to_result_string("4") == "4");
    assert(optimize_to_result_string("(par 4 4)") == "2");
    assert(optimize_to_result_string("(par 4 4 4)") == "4/3");
    assert(optimize_to_result_string("(par (add 4 4) 4)") == "8/3");
    assert(optimize_to_result_string("(add (par 4 4) 4)") == "6");
    assert(optimize_to_result_string("(add 4 4)") == "8");
    assert(optimize_to_result_string("(add 4 4 4)") == "12");
    const auto exercise_3_69_solution = analog::solve_constraint_for(
        analog::parse_constraint(
            analog::parse_expr("(eq (par 100 R) 75)")),
        "R");
    assert(exercise_3_69_solution.size() == 1);
    assert(analog::to_string(analog::optimize_expr(
               exercise_3_69_solution[0].value, analog::analog_rules(), 12)) ==
           "300");
    assert(optimize_to_result_string("(par 2 4 6 8)") == "0.96");
    const auto exercise_3_71_solution = analog::solve_constraint_for(
        analog::parse_constraint(
            analog::parse_expr("(eq (add (inv 1) (inv 5) (inv R)) 2)")),
        "R");
    assert(exercise_3_71_solution.size() == 1);
    assert(analog::to_string(analog::optimize_expr(
               exercise_3_71_solution[0].value, analog::analog_rules(), 12)) ==
           "1.25");
    const auto exercise_3_72_solution = analog::solve_constraint_for(
        analog::parse_constraint(
            analog::parse_expr("(eq (par 40 60 R) 10)")),
        "R");
    assert(exercise_3_72_solution.size() == 1);
    assert(analog::to_result_string(analog::optimize_expr(
               exercise_3_72_solution[0].value, analog::analog_rules(), 12)) ==
           "120/7");
    assert(optimize_to_result_string("(par (add (par 24 48) 24) 10)") == "8");
    assert(optimize_to_result_string(
               "(par (add (par 6 12) (par 10 40)) (add 6 2))") == "4.8");
    assert(optimize_to_result_string(
               "(add 15 6 (par 10 (add 6 2 (par 8 (add 3 4 5)))))") ==
           "1517/57");
    assert(optimize_to_result_string(
               "(add 30 12 (par 20 (add 12 4 (par 16 (add 6 8 10)))))") ==
           "3034/57");
    assert(optimize_to_result_string(
               "(add 7 8 (par 10 (add 3 5) (add 8 4)))") == "675/37");
    assert(optimize_to_result_string(
               "(add 7 8 (par 10 (add (par 3 8) (par 5 4))))") ==
           "12875/713");
    assert(optimize_to_result_string(
               "(mul 15 (div (inv 4) (add (inv 4) (inv 6) (inv 8) (inv 12))))") ==
           "6");
    assert(optimize_to_result_string(
               "(mul 15 (div (inv 6) (add (inv 4) (inv 6) (inv 8) (inv 12))))") ==
           "4");
    assert(optimize_to_result_string(
               "(mul 15 (div (inv 8) (add (inv 4) (inv 6) (inv 8) (inv 12))))") ==
           "3");
    assert(optimize_to_result_string(
               "(mul 15 (div (inv 12) (add (inv 4) (inv 6) (inv 8) (inv 12))))") ==
           "2");
    assert(optimize_to_result_string(
               "(mul 15 (div (inv 8) (add (inv 8) (inv 12) (inv 16) (inv 24))))") ==
           "6");
    assert(optimize_to_result_string(
               "(mul 15 (div (inv 12) (add (inv 8) (inv 12) (inv 16) (inv 24))))") ==
           "4");
    assert(optimize_to_result_string(
               "(mul 15 (div (inv 16) (add (inv 8) (inv 12) (inv 16) (inv 24))))") ==
           "3");
    assert(optimize_to_result_string(
               "(mul 15 (div (inv 24) (add (inv 8) (inv 12) (inv 16) (inv 24))))") ==
           "2");
    assert(optimize_to_result_string(
               "(div (sub (add 5 8) 43) "
               "(add (inv 24) (inv 20) (inv (add 24 (par 8 24)))))") ==
           "-240");
    const std::vector<analog::Constraint> exercise_3_81_constraints{
        analog::parse_constraint(analog::parse_expr("(eq Vload (sub 12 (mul 2 2)))")),
        analog::parse_constraint(analog::parse_expr("(eq (mul 0.4 R1) Vload)")),
        analog::parse_constraint(
            analog::parse_expr("(eq (mul (sub 2 0.4) R2) Vload)")),
    };
    const auto exercise_3_81_r1 =
        analog::solve_constraints_for(exercise_3_81_constraints, "R1");
    const auto exercise_3_81_r2 =
        analog::solve_constraints_for(exercise_3_81_constraints, "R2");
    assert(exercise_3_81_r1.size() == 1);
    assert(exercise_3_81_r2.size() == 1);
    assert(analog::to_result_string(analog::optimize_expr(
               exercise_3_81_r1[0].value, analog::analog_rules(), 12)) == "20");
    assert(analog::to_result_string(analog::optimize_expr(
               exercise_3_81_r2[0].value, analog::analog_rules(), 12)) == "5");
    assert(optimize_to_result_string(
               "(mul (div 12 (add 6 12)) (div 12 (add 2 (par 6 12))))") ==
           "4/3");
    assert(optimize_to_result_string(
               "(mul 60 (div 40 (add 40 (add 12 (par 40 10)))) "
               "(div 40 (add 40 10)))") == "32");
    const auto exercise_3_84_solution = analog::solve_constraint_for(
        analog::parse_constraint(analog::parse_expr("(eq (par R 20) 12)")),
        "R");
    assert(exercise_3_84_solution.size() == 1);
    assert(analog::to_result_string(analog::optimize_expr(
               exercise_3_84_solution[0].value, analog::analog_rules(), 12)) ==
           "30");
    assert(optimize_to_result_string(
               "(div (mul 240 (div (par 48 60 40) "
               "(add 8 (par 48 60 40)))) 40)") == "4");
    assert(optimize_to_result_string(
               "(add (add 120 (mul 40 (add (div 120 240) (div 120 60)))) "
               "(mul 10 (add (div (add 120 (mul 40 (add (div 120 240) "
               "(div 120 60)))) 55) (add (div 120 240) (div 120 60)))))") ==
           "285");
    assert(optimize_to_result_string(
               "(div (div 16 (add (inv 14) (mul 2 (inv 70)) "
               "(inv 70))) 70)") == "2");
    assert(optimize_to_result_string(
               "(mul (div 16 (add (inv 14) (mul 2 (inv 70)) (inv 70))) "
               "(mul 2 (div (div 16 (add (inv 14) (mul 2 (inv 70)) "
               "(inv 70))) 70)))") == "560");
    assert(optimize_to_result_string(
               "(mul 80 (div (par 40 (add 15 45)) "
               "(add 16 (par 40 (add 15 45)))) "
               "(div 45 (add 15 45)))") == "36");
    assert(optimize_to_result_string(
               "(mul 28 (div 8 (add 8 6 (par 20 0))) "
               "(div 20 (add 20 0)))") == "16");
    assert(optimize_to_result_string(
               "(mul 28 (div 8 (add 8 6 (par 20 5))) "
               "(div 20 (add 20 5)))") == "448/45");
    assert(optimize_to_result_string(
               "(mul 28 (div 8 (add 8 6 (par 20 20))) "
               "(div 20 (add 20 20)))") == "14/3");
    assert(optimize_to_result_string(
               "(mul (div 225 (add 3 (par (par 100 25) "
               "(add 10 (par 60 30))))) "
               "(div (par 100 25) "
               "(add (par 100 25) (add 10 (par 60 30)))) "
               "(div 60 (add 60 30)))") == "4");
    assert(optimize_to_string("(add (inv 1) (inv 0.5) (inv 0.25) (inv 0.125))") ==
           "15");
    assert(optimize_to_string("(inv (add (inv 1) (inv 0.5) (inv 0.25) (inv 0.125)))") ==
           "1/15");

    const std::string parallel =
        optimize_to_string("(div 1 (add (inv R1) (inv R2)))");
    assert(either(parallel, "(par R1 R2)", "(par R2 R1)"));
    assert(analog::to_string(analog::simplify_expr(
               analog::parse_expr("(par R1 (par R2 R3))"))) ==
           "(par R1 R2 R3)");
    assert(analog::to_string(analog::simplify_expr(
               analog::parse_expr(
                   "(par 200 200 200 200 200 200 200 200 200 200 "
                   "200 200 200 200 200 200 200 200 200 200 "
                   "200 200 200 200 200 200 200 200 200 200 "
                   "200 200 200 200 200 200 200 200 200 200 "
                   "200 200 200 200 200 200 200 200 200 200)"))) ==
           "4");
    assert(optimize_to_string(
               "(inv (sub (inv 12000) (add (inv 10000) (inv 20000))))") ==
           "-15000");

    const auto exercise_3_35_solution = analog::solve_constraint_for(
        analog::parse_constraint(
            analog::parse_expr("(eq (par 10000 20000 R) 12000)")),
        "R");
    assert(exercise_3_35_solution.size() == 1);
    assert(analog::to_string(analog::optimize_expr(
               exercise_3_35_solution[0].value, analog::analog_rules(), 12)) ==
           "-15000");
    assert(optimize_to_string("(par 10000 20000 -15000)") == "12000");

    const auto exercise_3_36_solution = analog::solve_constraint_for(
        analog::parse_constraint(
            analog::parse_expr("(eq (add (inv 1) (inv 2) (inv R)) 1.75)")),
        "R");
    assert(exercise_3_36_solution.size() == 1);
    assert(analog::to_string(analog::optimize_expr(
               exercise_3_36_solution[0].value, analog::analog_rules(), 12)) ==
           "4");
    assert(optimize_to_string("(add (inv 1) (inv 2) (inv 4))") == "1.75");

    const auto parallel_topology = analog::rewrite_parallel_resistors(
        analog::parse_netlist(
            "R1 out 0 R1\n"
            "R2 0 out R2\n"
            "R3 out next R3\n"));
    assert(parallel_topology.merged_parallel_resistor_groups == 1);
    assert(parallel_topology.removed_components == 1);
    assert(parallel_topology.circuit.components.size() == 2);
    assert(parallel_topology.circuit.components[0].name == "Rpar1");
    assert(parallel_topology.circuit.components[0].positive == "out");
    assert(parallel_topology.circuit.components[0].negative == "0");
    assert(analog::to_string(parallel_topology.circuit.components[0].value) ==
           "(par R1 R2)");
    assert(analog::parse_netlist(analog::circuit_to_netlist(parallel_topology.circuit))
               .components.size() == 2);

    const auto series_topology = analog::rewrite_topology(
        analog::parse_netlist(
            "R1 a mid R1\n"
            "R2 mid b R2\n"),
        {"a", "b"});
    assert(series_topology.merged_series_resistor_groups == 1);
    assert(series_topology.removed_components == 1);
    assert(series_topology.circuit.components.size() == 1);
    assert(series_topology.circuit.components[0].positive == "a");
    assert(series_topology.circuit.components[0].negative == "b");
    assert(analog::to_string(series_topology.circuit.components[0].value) ==
           "(add R1 R2)");
    assert(series_topology.trace.size() == 1);
    assert(series_topology.trace[0].find("series-resistors:") != std::string::npos);

    const auto controlled_midpoint_topology = analog::rewrite_topology(
        analog::parse_netlist(
            "V12 src 0 12\n"
            "R2 src v1 2\n"
            "R6 v1 dep_top 6\n"
            "Edep 0 dep_top v1 0 2\n"));
    assert(controlled_midpoint_topology.merged_series_resistor_groups == 0);
    assert(controlled_midpoint_topology.removed_components == 0);
    assert(controlled_midpoint_topology.circuit.components.size() == 4);
    assert(controlled_midpoint_topology.circuit.components[1].name == "R2");
    assert(controlled_midpoint_topology.circuit.components[2].name == "R6");
    assert(controlled_midpoint_topology.circuit.components[3].control_positive ==
           "v1");

    const auto shorted_topology = analog::rewrite_topology(
        analog::parse_netlist(
            "Rkeep a b Rkeep\n"
            "Rshort a a Rshort\n"),
        {"a", "b"});
    assert(shorted_topology.removed_short_resistors == 1);
    assert(shorted_topology.removed_components == 1);
    assert(shorted_topology.circuit.components.size() == 1);
    assert(shorted_topology.circuit.components[0].name == "Rkeep");
    assert(shorted_topology.trace.size() == 1);
    assert(shorted_topology.trace[0].find("shorted-resistor:") !=
           std::string::npos);

    const auto zero_voltage_topology = analog::rewrite_topology(
        analog::parse_netlist(
            "Vshort a mid 0\n"
            "Rload mid 0 Rload\n"),
        {"a"});
    assert(zero_voltage_topology.removed_zero_voltage_sources == 1);
    assert(zero_voltage_topology.removed_components == 1);
    assert(zero_voltage_topology.circuit.components.size() == 1);
    assert(zero_voltage_topology.circuit.components[0].positive == "a");

    const auto protected_zero_voltage_topology = analog::rewrite_topology(
        analog::parse_netlist(
            "Vshort a mid 0\n"
            "Rload mid 0 Rload\n"),
        {"a"},
        {"Vshort"});
    assert(protected_zero_voltage_topology.removed_zero_voltage_sources == 0);
    assert(protected_zero_voltage_topology.circuit.components.size() == 2);

    const auto dangling_topology = analog::rewrite_topology(
        analog::parse_netlist(
            "V1 in 0 Vin\n"
            "Rmain in out Rmain\n"
            "Rdead in dead Rdead\n"),
        {"out"});
    assert(dangling_topology.removed_dangling_resistors == 1);
    assert(dangling_topology.removed_components == 1);
    assert(dangling_topology.circuit.components.size() == 2);

    const auto combined_topology = analog::rewrite_topology(
        analog::parse_netlist(
            "V1 in 0 Vin\n"
            "R1 in mid R1\n"
            "R2 mid out R2\n"
            "R3 in out R3\n"
            "Rshort out out Rshort\n"
            "Rdead out dead Rdead\n"),
        {"out"});
    assert(combined_topology.removed_short_resistors == 1);
    assert(combined_topology.removed_dangling_resistors == 1);
    assert(combined_topology.merged_series_resistor_groups == 1);
    assert(combined_topology.merged_parallel_resistor_groups == 1);
    assert(combined_topology.circuit.components.size() == 2);
    assert(analog::to_string(combined_topology.circuit.components[1].value) ==
           "(par R3 (add R1 R2))");
    assert(combined_topology.trace.size() == 4);

    const auto exercise_3_75_topology = analog::rewrite_topology(
        analog::parse_netlist(
            "R15 a top1 15\n"
            "Rb6 0 bot1 6\n"
            "R10 top1 bot1 10\n"
            "Rt6 top1 top2 6\n"
            "Rb2 bot1 bot2 2\n"
            "R8 top2 bot2 8\n"
            "R3 top2 top3 3\n"
            "R5 bot2 bot3 5\n"
            "R4 top3 bot3 4\n"),
        {"a", "0"});
    assert(exercise_3_75_topology.merged_series_resistor_groups == 6);
    assert(exercise_3_75_topology.merged_parallel_resistor_groups == 2);
    assert(exercise_3_75_topology.removed_components == 8);
    assert(exercise_3_75_topology.circuit.components.size() == 1);
    assert(exercise_3_75_topology.circuit.components[0].positive == "a");
    assert(exercise_3_75_topology.circuit.components[0].negative == "0");
    assert(analog::to_result_string(analog::optimize_expr(
               exercise_3_75_topology.circuit.components[0].value,
               analog::analog_rules(),
               12)) == "1517/57");
    assert(exercise_3_75_topology.trace.size() == 8);

    const auto current_source_series = analog::rewrite_topology(
        analog::parse_netlist(
            "Rseries out mid Rs\n"
            "I1 mid 0 Iin\n"
            "Rload out 0 Rload\n"),
        {"out"});
    assert(current_source_series.removed_current_source_series_resistors == 1);
    assert(current_source_series.removed_components == 1);
    assert(current_source_series.circuit.components.size() == 2);
    assert(current_source_series.circuit.components[0].name == "I1");
    assert(current_source_series.circuit.components[0].positive == "out");
    assert(current_source_series.circuit.components[0].negative == "0");
    assert(current_source_series.trace.size() == 1);
    assert(current_source_series.trace[0].find("current-source-series-resistor:") !=
           std::string::npos);

    const auto parallel_current_sources = analog::rewrite_topology(
        analog::parse_netlist(
            "I1 0 out I1\n"
            "I2 out 0 I2\n"
            "I3 0 out I3\n"
            "Rload out 0 Rload\n"),
        {"out"});
    assert(parallel_current_sources.merged_parallel_current_source_groups == 1);
    assert(parallel_current_sources.removed_components == 2);
    assert(parallel_current_sources.circuit.components.size() == 2);
    assert(parallel_current_sources.circuit.components[0].name == "Ipar1");
    assert(parallel_current_sources.circuit.components[0].positive == "0");
    assert(parallel_current_sources.circuit.components[0].negative == "out");
    assert(optimize_to_string(substitute_atoms(
               parallel_current_sources.circuit.components[0].value,
               {{"I1", "190"}, {"I2", "50"}, {"I3", "60"}})) == "200");
    assert(parallel_current_sources.trace.size() == 1);
    assert(parallel_current_sources.trace[0].find("parallel-current-sources:") !=
           std::string::npos);

    const auto self_controlled_current = analog::rewrite_topology(
        analog::parse_netlist(
            "R5 out 0 R\n"
            "F1 out 0 R5 k\n"),
        {"out"});
    assert(self_controlled_current.folded_self_controlled_current_source_groups == 1);
    assert(self_controlled_current.removed_components == 1);
    assert(self_controlled_current.circuit.components.size() == 1);
    assert(self_controlled_current.circuit.components[0].name == "R5");
    assert(analog::to_string(self_controlled_current.circuit.components[0].value) ==
           "(div R (add 1 k))");
    assert(self_controlled_current.trace.size() == 1);
    assert(self_controlled_current.trace[0].find("self-controlled-current-source:") !=
           std::string::npos);

    const auto reversed_self_controlled_current = analog::rewrite_topology(
        analog::parse_netlist(
            "R5 out 0 R\n"
            "F1 0 out R5 k\n"),
        {"out"});
    assert(reversed_self_controlled_current
               .folded_self_controlled_current_source_groups == 1);
    assert(analog::to_string(
               reversed_self_controlled_current.circuit.components[0].value) ==
           "(div R (add 1 (neg k)))");

    const auto multi_self_controlled_current = analog::rewrite_topology(
        analog::parse_netlist(
            "R5 out 0 R\n"
            "F1 out 0 R5 k1\n"
            "F2 0 out R5 k2\n"),
        {"out"});
    assert(multi_self_controlled_current
               .folded_self_controlled_current_source_groups == 1);
    assert(multi_self_controlled_current.removed_components == 2);
    assert(optimize_to_string(substitute_atoms(
               multi_self_controlled_current.circuit.components[0].value,
               {{"R", "10"}, {"k1", "3"}, {"k2", "0.5"}})) ==
           "20/7");

    const auto protected_self_controlled_current = analog::rewrite_topology(
        analog::parse_netlist(
            "R5 out 0 R\n"
            "F1 out 0 R5 k\n"),
        {"out"},
        {"R5"});
    assert(protected_self_controlled_current
               .folded_self_controlled_current_source_groups == 0);
    assert(protected_self_controlled_current.circuit.components.size() == 2);

    const auto external_controlled_current = analog::rewrite_topology(
        analog::parse_netlist(
            "R5 out 0 R\n"
            "F1 out 0 R5 k\n"
            "F2 other 0 R5 h\n"
            "Rother other 0 Rout\n"),
        {"out", "other"});
    assert(external_controlled_current
               .folded_self_controlled_current_source_groups == 0);
    assert(external_controlled_current.circuit.components.size() == 4);

    const auto voltage_source_parallel = analog::rewrite_topology(
        analog::parse_netlist(
            "V1 a b Vin\n"
            "Rleak a b Rleak\n"
            "Rload a 0 Rload\n"),
        {"a", "b"});
    assert(voltage_source_parallel.removed_voltage_source_parallel_resistors == 1);
    assert(voltage_source_parallel.removed_components == 1);
    assert(voltage_source_parallel.circuit.components.size() == 2);

    const auto protected_parallel = analog::rewrite_topology(
        analog::parse_netlist(
            "V1 a b Vin\n"
            "Rleak a b Rleak\n"),
        {"a", "b"},
        {"Rleak"});
    assert(protected_parallel.removed_voltage_source_parallel_resistors == 0);
    assert(protected_parallel.circuit.components.size() == 2);

    const auto rewritten_parallel_divider = analog::rewrite_topology(
        analog::parse_netlist(
            "V1 in 0 Vin\n"
            "Rtop in out Rtop\n"
            "Rb1 out 0 Rb1\n"
            "Rb2 out 0 Rb2\n"),
        {"out"});
    assert(rewritten_parallel_divider.merged_parallel_resistor_groups == 1);
    const auto parallel_divider =
        thevenin_to_strings(rewritten_parallel_divider.circuit, "out", "0");
    assert(parallel_divider.first == "(vdiv Vin Rtop (par Rb1 Rb2))");
    assert(parallel_divider.second == "(par Rb1 Rb2 Rtop)");

    const auto divider = thevenin_to_strings(
        "V1 in 0 Vin\n"
        "R1 in out R1\n"
        "R2 out 0 R2\n",
        "out", "0");
    assert(divider.first == "(vdiv Vin R1 R2)");
    assert(divider.second == "(par R1 R2)");

    const auto source_resistance = thevenin_to_strings(
        "V1 src 0 Vin\n"
        "Rs src out Rs\n",
        "out", "0");
    assert(source_resistance.first == "Vin");
    assert(source_resistance.second == "Rs");

    const auto series_chain = thevenin_to_strings(
        "V1 in 0 Vin\n"
        "R1 in mid R1\n"
        "R2 mid out R2\n",
        "out", "0");
    assert(series_chain.first == "Vin");
    assert(series_chain.second == "(add R1 R2)");

    const auto isolated_divider = thevenin_to_strings(
        "V1 in 0 Vin\n"
        "R1 in tap R1\n"
        "R2 tap 0 R2\n"
        "R3 tap out R3\n",
        "out", "0");
    assert(isolated_divider.first == "(vdiv Vin R1 R2)");
    assert(isolated_divider.second == "(add R3 (par R1 R2))");

    const auto current_source_parallel = thevenin_to_strings(
        "I1 0 out Iin\n"
        "R1 out 0 R1\n"
        "R2 out 0 R2\n",
        "out", "0");
    assert(current_source_parallel.first == "(mul Iin (par R1 R2))");
    assert(current_source_parallel.second == "(par R1 R2)");

    const auto exercise_3_20 = analog::parse_netlist(
        "V90 top 0 90\n"
        "R10 top 0 10\n"
        "R25 top n25 25\n"
        "V30 n25 n15 30\n"
        "R15 n15 0 15\n");
    const auto exercise_voltages = analog::solve_node_voltages(exercise_3_20);
    assert(analog::to_string(analog::optimize_expr(
               exercise_voltages.at("top"), analog::analog_rules(), 12)) == "90");
    assert(analog::to_string(analog::optimize_expr(
               exercise_voltages.at("n25"), analog::analog_rules(), 12)) == "52.5");
    assert(analog::to_string(analog::optimize_expr(
               exercise_voltages.at("n15"), analog::analog_rules(), 12)) == "22.5");

    const auto exercise_3_26 = analog::parse_netlist(
        "V24 src 0 24\n"
        "R16 src dep_top 16\n"
        "Eleft dep_top 0 v1 0 4\n"
        "Fdep v1 0 R16 0.5\n"
        "R4 v1 0 4\n");
    assert(analog::circuit_to_netlist(exercise_3_26).find("Fdep v1 0 R16 0.5") !=
           std::string::npos);
    const auto exercise_3_26_voltages = analog::solve_node_voltages(exercise_3_26);
    assert(analog::to_string(analog::optimize_expr(
               exercise_3_26_voltages.at("v1"), analog::analog_rules(), 12)) == "-6");

    test_numeric_scale();
    test_exact_solver();
    test_inequalities();
    test_degenerate_equations();
    test_spice_suffixes();
    test_duplicate_component_names();
    test_singular_diagnostics();
    test_thevenin_ideal_source_port();
    test_parser_rejects_empty_calls();
    test_saturation_node_limit();
    test_flat_display();
    test_topology_keeps_constraints();

    return 0;
}
