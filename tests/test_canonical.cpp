// These tests rely on assert(); keep it active in Release builds.
#undef NDEBUG

#include "centaur/analog_rules.h"
#include "centaur/canonical.h"
#include "centaur/mna.h"
#include "centaur/netlist.h"
#include "centaur/parser.h"
#include "centaur/rewrite.h"
#include "centaur/topology.h"

#include <cassert>
#include <iostream>
#include <map>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using analog::BigInt;
using analog::Expr;
using analog::Rational;
using Point = std::map<std::string, Rational>;

void expect(const std::string& actual, const std::string& expected) {
    if (actual != expected) {
        std::cerr << "expected: " << expected << "\n  actual: " << actual << '\n';
    }
    assert(actual == expected);
}

Rational number(const std::string& text) {
    Rational value;
    const bool ok = Rational::parse(text, value);
    assert(ok);
    return value;
}

// Exact value of an expression at a point; nullopt where it divides by zero.
std::optional<Rational> evaluate(const Expr& expr, const Point& point) {
    if (expr.is_atom()) {
        Rational value;
        if (analog::numeric_value(expr, value)) {
            return value;
        }
        return point.at(expr.op);
    }
    std::vector<Rational> values;
    for (const auto& arg : expr.args) {
        const auto value = evaluate(arg, point);
        if (!value.has_value()) {
            return std::nullopt;
        }
        values.push_back(*value);
    }
    const std::string& op = expr.op;
    if (op == "add" || op == "ser") {
        Rational sum;
        for (const auto& value : values) {
            sum = sum + value;
        }
        return sum;
    }
    if (op == "mul") {
        Rational product(1);
        for (const auto& value : values) {
            product = product * value;
        }
        return product;
    }
    if (op == "sub") {
        return values.at(0) - values.at(1);
    }
    if (op == "neg") {
        return -values.at(0);
    }
    if (op == "div" || op == "inv") {
        const Rational& divisor = values.back();
        if (divisor.is_zero()) {
            return std::nullopt;
        }
        return (op == "div" ? values.at(0) : Rational(1)) / divisor;
    }
    if (op == "par") {
        Rational conductance;
        for (const auto& value : values) {
            if (value.is_zero()) {
                return Rational(0);
            }
            conductance = conductance + Rational(1) / value;
        }
        if (conductance.is_zero()) {
            return std::nullopt;
        }
        return Rational(1) / conductance;
    }
    if (op == "vdiv") {
        const Rational sum = values.at(1) + values.at(2);
        if (sum.is_zero()) {
            return std::nullopt;
        }
        return values.at(0) * values.at(2) / sum;
    }
    if (op == "gain_common_source") {
        // -gm * (rd || ro), an idiom the rule set can introduce.
        const Rational conductance = Rational(1) / values.at(1) + Rational(1) / values.at(2);
        if (conductance.is_zero()) {
            return std::nullopt;
        }
        return -(values.at(0) / conductance);
    }
    throw std::runtime_error("test evaluator: unknown operator " + op);
}

std::string canonical(const std::string& text) {
    const auto form = analog::canonical_form(analog::parse_expr(text));
    return form.has_value() ? analog::to_string(*form) : "<none>";
}

std::string optimized(const std::string& text) {
    return analog::to_string(
        analog::optimize_expr(analog::parse_expr(text), analog::analog_rules(), 12));
}

// Results are reduced to lowest terms and rendered in readable shapes.
void test_canonical_forms() {
    // Exact cancellation, however the input is written.
    expect(canonical("(sub (mul (add a b) (add a b)) (add (mul a a) (mul 2 a b) (mul b b)))"),
           "0");
    expect(canonical("(div (sub (mul x x) (mul y y)) (sub x y))"), "(add x y)");
    expect(canonical("(sub Vs (mul R1 (div (mul Vs (sub 1 k)) "
                     "(add (mul R1 (sub 1 k)) (mul R1 k)))))"),
           "(mul Vs k)");

    // Circuit shapes.
    expect(canonical("(div (mul R1 R2) (add R1 R2))"), "(par R1 R2)");
    expect(canonical("(div (mul R1 R2 R3) (add (mul R1 R2) (mul R1 R3) (mul R2 R3)))"),
           "(par R1 R2 R3)");
    expect(canonical("(div (mul Iin R1 R2) (add R1 R2))"), "(mul Iin (par R1 R2))");
    expect(canonical("(div (mul Vin R2) (add R1 R2))"), "(vdiv Vin R1 R2)");
    expect(canonical("(div (mul Vin R3) (add R1 R2 R3))"), "(vdiv Vin (add R1 R2) R3)");
    expect(canonical("(div (mul Vin (add R2 R3)) (add R1 R2 R3))"),
           "(vdiv Vin R1 (add R2 R3))");
    expect(canonical("(div (mul R3 (add R1 R2)) (add R1 R2 R3))"), "(par R3 (add R1 R2))");
    expect(canonical("(sub Vin (vdiv Vin R1 R2))"), "(vdiv Vin R2 R1)");
    // The polynomial part is split off a fraction.
    expect(canonical("(div (add (mul R1 R2) (mul R1 R3) (mul R2 R3)) (add R1 R2))"),
           "(add R3 (par R1 R2))");
    // Structural values stay whole while they are independent...
    expect(canonical("(div (mul 620 (par 20 R)) (add 50 (par 20 R)))"),
           "(vdiv 620 50 (par 20 R))");
    expect(canonical("(mul 2 (par R1 R2))"), "(mul 2 (par R1 R2))");
    // ...and are expanded when they share a symbol with something else.
    expect(canonical("(sub (par R1 R2) (div (mul R1 R2) (add R1 R2)))"), "0");
    expect(canonical("(par R R)"), "(mul 0.5 R)");

    // Not everything that fits x*b/(a+b) is a divider.
    expect(canonical("(div (mul A B) (add A B C))"), "(div (mul A B) (add A B C))");
    expect(canonical("(div 3 (add R 0.3))"), "(div 3 (add 0.3 R))");
    expect(canonical("(div (mul Vin 5) (add R 10))"), "(div (mul 5 Vin) (add 10 R))");
    expect(canonical("(div (mul Vin 10) (add R 10))"), "(vdiv Vin R 10)");
    expect(canonical("(div (mul Rb1 Rb2 Vin) (add (mul Ra1 Ra2) (mul Ra1 Rb1) (mul Rb1 Rb2)))"),
           "(div (mul Rb1 Rb2 Vin) (add (mul Ra1 (add Ra2 Rb1)) (mul Rb1 Rb2)))");

    // Numbers are scaled for the shortest reading, and sums are factored.
    expect(canonical("(div Vin (add (mul 4 R1) (mul 6 R2)))"),
           "(div Vin (add (mul 4 R1) (mul 6 R2)))");
    expect(canonical("(div (mul 0.5 Vin) R)"), "(div Vin (mul 2 R))");
    expect(canonical("(add (mul 2 R1) (mul 2 R2))"), "(mul 2 (add R1 R2))");
    expect(canonical("(add (mul R1 R3) (mul R1 R4) (mul R2 R3) (mul R2 R4))"),
           "(mul (add R1 R2) (add R3 R4))");
    expect(canonical("(neg (add R1 R2))"), "(neg (add R1 R2))");

    // Division by something identically zero has no canonical form.
    expect(canonical("(div 1 (sub R R))"), "<none>");
    expect(canonical("(inv (sub (mul 2 x) (add x x)))"), "<none>");
    // Unknown operators are indeterminates.
    expect(canonical("(sub (mul 2 (sqrt 2)) (sqrt 2))"), "(sqrt 2)");
}

// Structural forms stay whole exactly while they are independent: when they
// can be ordered so each depends on a symbol the earlier ones lack.
void test_independence() {
    // The Thevenin pair of a source divider shares Ra and Rb, but only the
    // source depends on Vin.
    expect(canonical("(mul (vdiv Vin Ra Rb) (par Ra Rb))"),
           "(mul (par Ra Rb) (vdiv Vin Ra Rb))");
    expect(canonical("(div (mul (vdiv Vin Ra Rb) Rc) (add (par Ra Rb) Rc))"),
           "(vdiv (vdiv Vin Ra Rb) (par Ra Rb) Rc)");
    // A form next to one of its own symbols is still independent of it...
    expect(canonical("(add Ra (par Ra Rb))"), "(add Ra (par Ra Rb))");
    // ...but not next to all of them.
    expect(canonical("(sub (par Ra Rb) (div (mul Ra Rb) (add Ra Rb)))"), "0");
    expect(canonical("(div (mul Ra Rb) (par Ra Rb))"), "(add Ra Rb)");
    // Two forms over the same symbols may be the same thing in disguise.
    expect(canonical("(sub (vdiv a a b) (par a b))"), "0");
    expect(canonical("(sub (par a b) (par b a))"), "0");
    // Each of these has a symbol of its own.
    expect(canonical("(sub (vdiv V a b) (vdiv V a c))"),
           "(add (neg (vdiv V a c)) (vdiv V a b))");
    // Independent forms are still expanded when that cancels to less.
    expect(canonical("(sub Vin (vdiv Vin R1 R2))"), "(vdiv Vin R2 R1)");
    // ...and kept when expanding would be larger: -Ra^2 / (Ra + Rb) here.
    expect(canonical("(sub (par Ra Rb) Ra)"), "(add (neg Ra) (par Ra Rb))");
    // A form that is a polynomial is replaced by it, wherever it sits.
    expect(canonical("(par R R)"), "(mul 0.5 R)");
    expect(canonical("(vdiv Vin R R)"), "(mul 0.5 Vin)");
    expect(canonical("(add x (par R R R))"), "(add x (mul 1/3 R))");
    // A constant in disguise is not an indeterminate.
    expect(canonical("(mul x (sub (vdiv V a a) (mul 0.5 V)))"), "0");
}

// The optimizer keeps idioms it already found and never trades a real divider
// for a degenerate one.
void test_optimizer_integration() {
    expect(optimized("(mul Vin (div R2 (add R1 R2)))"), "(vdiv Vin R1 R2)");
    expect(optimized("(div Vin (add 1 (mul s (mul R C))))"), "(rc_lowpass R C Vin)");
    expect(optimized("(div (mul A B) (add A C B))"), "(div (mul A B) (add A B C))");
    expect(optimized("(mul A (div B (add (add A C) B)))"), "(div (mul A B) (add A B C))");
    expect(optimized("(add (div R1 (add R1 R2)) (div R2 (add R1 R2)))"), "1");
}

Expr random_expr(std::mt19937& rng, int depth) {
    static const std::vector<std::string> symbols = {"a", "b", "c", "d"};
    if (depth == 0 || rng() % 4 == 0) {
        if (rng() % 3 == 0) {
            return analog::atom(std::to_string(1 + rng() % 5));
        }
        return analog::atom(symbols[rng() % symbols.size()]);
    }
    auto child = [&]() { return random_expr(rng, depth - 1); };
    switch (rng() % 9) {
    case 0:
        return analog::call("add", {child(), child()});
    case 1:
        return analog::call("add", {child(), child(), child()});
    case 2:
        return analog::call("sub", {child(), child()});
    case 3:
        return analog::call("mul", {child(), child()});
    case 4:
        return analog::call("div", {child(), child()});
    case 5:
        return analog::call("neg", {child()});
    case 6:
        return analog::call("par", {child(), child()});
    case 7:
        return analog::call("vdiv", {child(), child(), child()});
    default:
        return analog::call("inv", {child()});
    }
}

// Canonicalization and optimization preserve the exact value of random
// expressions wherever the original is defined.
void test_random_equivalence() {
    std::mt19937 rng(424242);
    const std::vector<Point> points = {
        {{"a", number("7/3")}, {"b", number("-11/5")}, {"c", number("13/2")}, {"d", number("17/7")}},
        {{"a", number("-3/11")}, {"b", number("19/4")}, {"c", number("5/9")}, {"d", number("-23/6")}},
    };
    const auto rules = analog::analog_rules();
    int canonical_checked = 0;
    int optimizer_checked = 0;
    for (int trial = 0; trial < 300; ++trial) {
        const Expr expr = random_expr(rng, 3);
        const auto canonical_expr = analog::canonical_form(expr);
        const Expr optimized_expr =
            trial % 3 == 0 ? analog::optimize_expr(expr, rules, 12) : expr;
        for (const auto& point : points) {
            const auto expected = evaluate(expr, point);
            if (!expected.has_value()) {
                continue;
            }
            if (canonical_expr.has_value()) {
                const auto actual = evaluate(*canonical_expr, point);
                if (!actual.has_value() || *actual != *expected) {
                    std::cerr << "canonical form differs for " << analog::to_string(expr)
                              << "\n  -> " << analog::to_string(*canonical_expr) << '\n';
                }
                assert(actual.has_value() && *actual == *expected);
                ++canonical_checked;
            }
            const auto optimized_value = evaluate(optimized_expr, point);
            if (!optimized_value.has_value() || *optimized_value != *expected) {
                std::cerr << "optimizer result differs for " << analog::to_string(expr)
                          << "\n  -> " << analog::to_string(optimized_expr) << '\n';
            }
            assert(optimized_value.has_value() && *optimized_value == *expected);
            ++optimizer_checked;
        }
    }
    assert(canonical_checked > 300);
    assert(optimizer_checked > 300);
}

Expr substitute(const Expr& expr, const Point& point) {
    if (expr.is_atom()) {
        const auto found = point.find(expr.op);
        return found == point.end() ? expr : analog::rational_atom(found->second);
    }
    std::vector<Expr> args;
    for (const auto& arg : expr.args) {
        args.push_back(substitute(arg, point));
    }
    return analog::call(expr.op, std::move(args));
}

// Solves the circuit symbolically, evaluates every unknown at `point`, and
// compares with an exact numeric solve of the circuit with the values put in.
// With `polish`, each formula is also checked after the optimizer has
// rewritten it.
void expect_matches_numeric_solve(const std::string& netlist,
                                  const Point& point,
                                  bool polish = true) {
    const auto symbolic_circuit = analog::parse_netlist(netlist);
    auto numeric_circuit = symbolic_circuit;
    for (auto& component : numeric_circuit.components) {
        component.value = analog::simplify_expr(substitute(component.value, point));
    }
    const auto symbolic = analog::solve_operating_point(symbolic_circuit);
    const auto numeric = analog::solve_operating_point(numeric_circuit);
    const auto rules = analog::analog_rules();

    auto compare = [&](const std::string& what, const Expr& formula, const Expr& value) {
        Rational expected;
        assert(analog::numeric_value(analog::simplify_expr(value), expected));
        const auto direct = evaluate(formula, point);
        const auto polished =
            polish ? evaluate(analog::optimize_expr(formula, rules, 12), point) : direct;
        if (!direct.has_value() || *direct != expected || !polished.has_value() ||
            *polished != expected) {
            std::cerr << what << " = " << analog::to_string(formula) << "\n  expected "
                      << expected.to_string() << " at the test point\n";
        }
        assert(direct.has_value() && *direct == expected);
        assert(polished.has_value() && *polished == expected);
    };
    for (const auto& [node, formula] : symbolic.voltages) {
        compare("V(" + node + ")", formula, numeric.voltages.at(node));
    }
    for (const auto& [source, formula] : symbolic.source_currents) {
        compare("I(" + source + ")", formula, numeric.source_currents.at(source));
    }
}

std::string ladder(int stages) {
    std::string netlist = "V1 n0 0 Vin\n";
    for (int i = 1; i <= stages; ++i) {
        const std::string k = std::to_string(i);
        netlist += "Ra" + k + " n" + std::to_string(i - 1) + " n" + k + " Ra" + k + "\n";
        netlist += "Rb" + k + " n" + k + " 0 Rb" + k + "\n";
    }
    return netlist;
}

Point ladder_point(int stages) {
    Point point = {{"Vin", number("12")}};
    for (int i = 1; i <= stages; ++i) {
        point["Ra" + std::to_string(i)] = Rational(BigInt(3 + 2 * i), BigInt(2));
        point["Rb" + std::to_string(i)] = Rational(BigInt(40 + 7 * i), BigInt(3));
    }
    return point;
}

void test_symbolic_solutions_match_numeric() {
    // Loaded divider.
    expect_matches_numeric_solve(
        "V1 in 0 Vin\nR1 in out R1\nR2 out 0 R2\nR3 out 0 R3\n",
        {{"Vin", number("9")}, {"R1", number("4.7")}, {"R2", number("10")}, {"R3", number("22/3")}});
    // Wheatstone bridge with a detector: not series-parallel reducible.
    expect_matches_numeric_solve(
        "V1 top 0 Vs\nR1 top a R1\nR2 a 0 R2\nR3 top b R3\nR4 b 0 R4\nR5 a b R5\n",
        {{"Vs", number("10")}, {"R1", number("100")}, {"R2", number("220")},
         {"R3", number("330")}, {"R4", number("47")}, {"R5", number("1000/7")}});
    // Current source drive.
    expect_matches_numeric_solve(
        "I1 0 a Is\nR1 a 0 R1\nR2 a b R2\nR3 b 0 R3\n",
        {{"Is", number("0.002")}, {"R1", number("1000")}, {"R2", number("470")},
         {"R3", number("3300")}});
    // Dependent sources of each kind, with symbolic gains.
    expect_matches_numeric_solve(
        "V1 in 0 Vs\nR1 in x R1\nE1 y 0 x 0 k\nR2 y out R2\nG1 out 0 x 0 gm\nR3 out 0 R3\n"
        "F1 x 0 R2 beta\nR4 x 0 R4\n",
        {{"Vs", number("5")}, {"R1", number("10")}, {"R2", number("33")}, {"R3", number("68")},
         {"R4", number("15")}, {"k", number("3/2")}, {"gm", number("1/40")},
         {"beta", number("7/5")}});
    // Ladders that solve in canonical form.
    for (int stages : {1, 2, 3, 5}) {
        expect_matches_numeric_solve(ladder(stages), ladder_point(stages));
    }
}

// Systems whose expanded form exceeds the work budget are solved by
// elimination on expression trees instead; that path must be just as exact.
// A tiny budget forces it on small circuits.
void test_structural_fallback() {
    struct RestoreLimit {
        std::size_t saved = analog::canonical_work_limit();
        ~RestoreLimit() { analog::set_canonical_work_limit(saved); }
    } restore;
    analog::set_canonical_work_limit(40);

    const std::string bridge =
        "V1 top 0 Vs\nR1 top a R1\nR2 a 0 R2\nR3 top b R3\nR4 b 0 R4\nR5 a b R5\n";
    const Point bridge_point = {{"Vs", number("10")}, {"R1", number("100")},
                                {"R2", number("220")}, {"R3", number("330")},
                                {"R4", number("47")}, {"R5", number("1000/7")}};
    // With the default budget this result is a reduced fraction; the
    // fallback's unreduced form is necessarily longer.
    const std::string fallback_form = analog::to_string(
        analog::solve_node_voltages(analog::parse_netlist(bridge)).at("a"));
    analog::set_canonical_work_limit(restore.saved);
    const std::string canonical_form = analog::to_string(
        analog::solve_node_voltages(analog::parse_netlist(bridge)).at("a"));
    assert(canonical_form.size() < fallback_form.size());
    analog::set_canonical_work_limit(40);

    expect_matches_numeric_solve(bridge, bridge_point, false);
    expect_matches_numeric_solve(ladder(4), ladder_point(4), false);
    expect_matches_numeric_solve(
        "V1 in 0 Vs\nR1 in x R1\nE1 y 0 x 0 k\nR2 y out R2\nG1 out 0 x 0 gm\nR3 out 0 R3\n",
        {{"Vs", number("5")}, {"R1", number("10")}, {"R2", number("33")}, {"R3", number("68")},
         {"k", number("3/2")}, {"gm", number("1/40")}},
        false);
}

std::string node_voltage(const std::string& netlist, const std::string& node) {
    const auto voltages = analog::solve_node_voltages(analog::parse_netlist(netlist));
    return analog::to_string(
        analog::optimize_expr(voltages.at(node), analog::analog_rules(), 12));
}

std::string node_voltage_after_rewrite(const std::string& netlist, const std::string& node) {
    const auto rewritten =
        analog::rewrite_topology(analog::parse_netlist(netlist), {node});
    const auto voltages = analog::solve_node_voltages(rewritten.circuit);
    return analog::to_string(
        analog::optimize_expr(voltages.at(node), analog::analog_rules(), 12));
}

void test_result_size() {
    // An ideal VCVS output is just gain times input.
    expect(node_voltage("V1 a 0 Vs\nR1 a b R1\nE1 b 0 a 0 k\n", "b"), "(mul Vs k)");
    expect(node_voltage(ladder(1), "n1"), "(vdiv Vin Ra1 Rb1)");
    expect(node_voltage(ladder(2), "n2"),
           "(div (mul Rb1 Rb2 Vin) (add (mul Ra1 (add Ra2 Rb1 Rb2)) (mul Rb1 (add Ra2 Rb2))))");
    // Reduced forms stay small where unreduced elimination output grew fast.
    assert(node_voltage(ladder(3), "n3").size() < 250);
    assert(node_voltage(ladder(5), "n5").size() < 1000);
}

// Rewrites the topology with `observed` nodes protected, solves the result
// symbolically, and checks each observed voltage at `point` against an exact
// numeric solve of the original circuit.
void expect_rewrite_preserves(const std::string& netlist,
                              const std::vector<std::string>& observed,
                              const Point& point) {
    const auto circuit = analog::parse_netlist(netlist);
    auto numeric_circuit = circuit;
    for (auto& component : numeric_circuit.components) {
        component.value = analog::simplify_expr(substitute(component.value, point));
    }
    const auto expected = analog::solve_node_voltages(numeric_circuit);
    const auto rewritten = analog::rewrite_topology(circuit, observed);
    const auto solved = analog::solve_node_voltages(rewritten.circuit);
    for (const auto& node : observed) {
        Rational value;
        assert(analog::numeric_value(analog::simplify_expr(expected.at(node)), value));
        const Expr formula =
            analog::optimize_expr(solved.at(node), analog::analog_rules(), 12);
        const auto actual = evaluate(formula, point);
        if (!actual.has_value() || *actual != value) {
            std::cerr << "V(" << node << ") = " << analog::to_string(formula)
                      << "\n  expected " << value.to_string() << " at the test point\n";
        }
        assert(actual.has_value() && *actual == value);
    }
}

// A voltage source behind a series resistor, loaded by a shunt resistor, is
// replaced by its Thevenin equivalent when nothing observes the parts.
void test_source_transformation() {
    const std::string divider =
        "V1 in 0 Vin\nR1 in mid R1\nR2 mid 0 R2\nR3 mid out R3\nR4 out 0 R4\n";
    const auto rewrite = [](const std::string& netlist,
                            const std::vector<std::string>& nodes,
                            const std::vector<std::string>& components = {}) {
        return analog::rewrite_topology(analog::parse_netlist(netlist), nodes, components);
    };

    const auto reduced = rewrite(divider, {"out"});
    assert(reduced.transformed_source_dividers == 1);
    assert(reduced.merged_series_resistor_groups == 1);
    assert(reduced.removed_components == 2);
    expect(analog::circuit_to_netlist(reduced.circuit),
           "Vth1 in 0 (vdiv Vin R1 R2)\n"
           "Rser1 in out (add R3 (par R1 R2))\n"
           "R4 out 0 R4\n");
    expect(reduced.trace.at(0),
           "source-divider: V1 in 0 Vin through R1 in mid R1 over R2 mid 0 R2 -> "
           "Vth1 in 0 (vdiv Vin R1 R2) + Rth1 in mid (par R1 R2)");

    // Not when the tap or the source node is observed: their voltages would
    // change meaning.
    assert(rewrite(divider, {"mid", "out"}).transformed_source_dividers == 0);
    assert(rewrite(divider, {"in", "out"}).transformed_source_dividers == 0);
    // Not when one of the three parts is observed.
    for (const char* part : {"V1", "R1", "R2"}) {
        assert(rewrite(divider, {"out"}, {part}).transformed_source_dividers == 0);
    }
    // Not when the source node feeds anything else.
    assert(rewrite(divider + "R5 in out R5\n", {"out"}).transformed_source_dividers == 0);
    // Not when the tap controls a dependent source.
    assert(rewrite(divider + "G1 out 0 mid 0 gm\n", {"out"}).transformed_source_dividers == 0);
    // Only independent sources.
    assert(rewrite("V2 c 0 Vc\nE1 in 0 c 0 k\nR1 in mid R1\nR2 mid 0 R2\n"
                   "R3 mid out R3\nR4 out 0 R4\n",
                   {"out"})
               .transformed_source_dividers == 0);

    const Point point = {{"Vin", number("12")}, {"R1", number("4.7")}, {"R2", number("10")},
                         {"R3", number("22/3")}, {"R4", number("15")}, {"R5", number("8")},
                         {"Vx", number("-5/2")}};
    expect_rewrite_preserves(divider, {"out"}, point);
    // The source keeps its orientation whichever terminal is the inner one.
    expect_rewrite_preserves(
        "V1 0 in Vin\nR1 in mid R1\nR2 mid 0 R2\nR3 mid out R3\nR4 out 0 R4\n", {"out"}, point);
    expect_rewrite_preserves(
        "V1 in ref Vin\nR1 in mid R1\nR2 mid ref R2\nR3 mid out R3\nR4 out 0 R4\nR5 ref 0 R5\n",
        {"out"}, point);
    // Two sources, each behind its own divider, meeting at the output.
    expect_rewrite_preserves(
        "V1 a 0 Vin\nR1 a m R1\nR2 m 0 R2\nR3 m out R3\n"
        "V2 b 0 Vx\nR4 b out R4\nR5 out 0 R5\n",
        {"out"}, point);

    // A ladder reduces stage by stage into nested dividers.
    const auto ladder3 = rewrite(ladder(3), {"n3"});
    assert(ladder3.transformed_source_dividers == 2);
    expect(node_voltage_after_rewrite(ladder(2), "n2"),
           "(vdiv (vdiv Vin Ra1 Rb1) (add Ra2 (par Ra1 Rb1)) Rb2)");
    expect(node_voltage_after_rewrite(ladder(3), "n3"),
           "(vdiv (vdiv (vdiv Vin Ra1 Rb1) (add Ra2 (par Ra1 Rb1)) Rb2) "
           "(add Ra3 (par Rb2 (add Ra2 (par Ra1 Rb1)))) Rb3)");
    // Size grows quadratically with the number of stages, not exponentially.
    // (Unreduced, nine stages took over 20000 characters.)
    assert(node_voltage_after_rewrite(ladder(9), "n9").size() < 1000);
    assert(node_voltage_after_rewrite(ladder(12), "n12").size() < 2000);
    for (int stages : {3, 6, 10}) {
        expect_rewrite_preserves(ladder(stages), {"n" + std::to_string(stages)},
                                 ladder_point(stages));
    }
    // Observing a middle node: source transformations from the near end,
    // series and parallel merges from the far end.
    expect(node_voltage_after_rewrite(ladder(3), "n2"),
           "(vdiv (vdiv Vin Ra1 Rb1) (add Ra2 (par Ra1 Rb1)) (par Rb2 (add Ra3 Rb3)))");
    expect_rewrite_preserves(ladder(7), {"n4"}, ladder_point(7));
    expect_rewrite_preserves(ladder(5), {"n2", "n4"}, ladder_point(5));
}

std::string solve_error(const std::string& netlist) {
    try {
        analog::solve_operating_point(analog::parse_netlist(netlist));
    } catch (const std::runtime_error& error) {
        return error.what();
    }
    return "";
}

// A pivot that is zero only after expanding products is still zero.
void test_symbolic_singularity() {
    // The resistor's conductance g (x + y) is cancelled exactly by the two
    // controlled sources, leaving node a with no path for the source current.
    const std::string error = solve_error(
        "I1 0 a 1\n"
        "R1 a 0 (inv (mul g (add x y)))\n"
        "G1 a 0 a 0 (neg (mul g x))\n"
        "G2 a 0 a 0 (neg (mul g y))\n");
    assert(error.find("cannot determine V(a)") != std::string::npos);
    // The same circuit with a path to ground left over is fine.
    assert(solve_error("I1 0 a 1\n"
                       "R1 a 0 (inv (mul g (add x y)))\n"
                       "G1 a 0 a 0 (neg (mul g x))\n")
               .empty());
}

} // namespace

int main(int argc, char** argv) {
    const std::vector<std::pair<std::string, void (*)()>> tests = {
        {"canonical_forms", test_canonical_forms},
        {"independence", test_independence},
        {"optimizer_integration", test_optimizer_integration},
        {"random_equivalence", test_random_equivalence},
        {"symbolic_solutions_match_numeric", test_symbolic_solutions_match_numeric},
        {"structural_fallback", test_structural_fallback},
        {"result_size", test_result_size},
        {"source_transformation", test_source_transformation},
        {"symbolic_singularity", test_symbolic_singularity},
    };
    for (const auto& [name, test] : tests) {
        if (argc < 2 || name == argv[1]) {
            test();
        }
    }
    return 0;
}
