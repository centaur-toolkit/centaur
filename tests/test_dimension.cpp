// These tests rely on assert(); keep it active in Release builds.
#undef NDEBUG

#include "centaur/analog_rules.h"
#include "centaur/dimension.h"
#include "centaur/mna.h"
#include "centaur/netlist.h"
#include "centaur/parser.h"
#include "centaur/rewrite.h"
#include "centaur/topology.h"

#include <cassert>
#include <iostream>
#include <string>

namespace {

using analog::Dimension;
using analog::DimensionAnalysis;
using analog::Rational;
namespace dim = analog::dimensions;

void expect(const std::string& actual, const std::string& expected) {
    if (actual != expected) {
        std::cerr << "expected: " << expected << "\n  actual: " << actual << '\n';
    }
    assert(actual == expected);
}

analog::Expr parse(const std::string& text) {
    return analog::parse_expr(text);
}

using Numbers = DimensionAnalysis::Numbers;

std::string dimension_name(const DimensionAnalysis& analysis,
                           const std::string& symbol,
                           Numbers numbers = Numbers::Unknown) {
    const auto dimension = analysis.dimension_of(symbol, numbers);
    return dimension.has_value() ? analog::to_string(*dimension) : "<undetermined>";
}

std::string expression_dimension(const DimensionAnalysis& analysis,
                                 const std::string& text,
                                 Numbers numbers = Numbers::Unknown) {
    const auto dimension = analysis.dimension_of(parse(text), numbers);
    return dimension.has_value() ? analog::to_string(*dimension) : "<undetermined>";
}

template <class Action>
std::string error_of(Action&& action) {
    try {
        action();
    } catch (const analog::DimensionError& error) {
        return error.what();
    }
    return "";
}

void test_dimension_algebra() {
    assert(dim::resistance() == dim::voltage() / dim::current());
    assert(dim::voltage() * dim::current() == dim::power());
    assert(dim::resistance() * dim::conductance() == dim::dimensionless());
    assert(dim::resistance() * dim::capacitance() == dim::time());
    assert(dim::inductance() / dim::resistance() == dim::time());
    assert(dim::power().power(Rational(analog::BigInt(1), analog::BigInt(2))) !=
           dim::voltage());
    assert((dim::power() * dim::resistance()).power(Rational(analog::BigInt(1), analog::BigInt(2))) ==
           dim::voltage());
    assert(dim::dimensionless().is_dimensionless() && !dim::voltage().is_dimensionless());

    expect(analog::to_string(dim::resistance()), "resistance");
    expect(analog::to_string(dim::dimensionless()), "dimensionless");
    expect(analog::to_string(dim::voltage() * dim::voltage()), "voltage^2");
    expect(analog::to_string(dim::voltage() / (dim::current() * dim::current())),
           "voltage current^-2");
    expect(analog::unit_symbol(dim::resistance()), "ohm");
    expect(analog::unit_symbol(dim::dimensionless()), "");
    expect(analog::unit_symbol(dim::voltage() * dim::voltage()), "V^2");
    for (const char* name : {"voltage", "current", "resistance", "conductance", "power",
                             "time", "frequency", "capacitance", "inductance", "charge",
                             "energy", "dimensionless"}) {
        assert(analog::to_string(*analog::parse_dimension(name)) == name);
    }
    assert(*analog::parse_dimension("gain") == dim::dimensionless());
    assert(!analog::parse_dimension("length").has_value());
}

// Uses fix dimensions: a sum's terms agree, a product's exponents add.
void test_inference() {
    DimensionAnalysis analysis;
    analysis.require(parse("R1"), dim::resistance(), "value of R1");
    analysis.require(parse("(add R2 R3)"), dim::resistance(), "value of Rs");
    analysis.require(parse("Vin"), dim::voltage(), "value of V1");
    analysis.require(parse("(div Vx Ry)"), dim::current(), "value of I1");
    expect(dimension_name(analysis, "R1"), "resistance");
    expect(dimension_name(analysis, "R2"), "resistance");
    expect(dimension_name(analysis, "R3"), "resistance");
    expect(dimension_name(analysis, "Vin"), "voltage");
    // Only the ratio of Vx and Ry is known so far.
    expect(dimension_name(analysis, "Vx"), "<undetermined>");
    analysis.require(parse("Ry"), dim::resistance(), "value of R4");
    expect(dimension_name(analysis, "Vx"), "voltage");
    expect(dimension_name(analysis, "unseen"), "<undetermined>");
    assert((analysis.symbols() ==
            std::vector<std::string>{"R1", "R2", "R3", "Ry", "Vin", "Vx"}));

    expect(expression_dimension(analysis, "(div Vin (add R1 R2))"), "current");
    expect(expression_dimension(analysis, "(mul Vin (div Vin R1))"), "power");
    expect(expression_dimension(analysis, "(vdiv Vin R1 (par R2 R3))"), "voltage");
    expect(expression_dimension(analysis, "(inv R1)"), "conductance");
    expect(expression_dimension(analysis, "(sqrt (mul (mul Vin (div Vin R1)) R2))"), "voltage");
    expect(expression_dimension(analysis, "(mul Vin (div Vin R1) other)"), "<undetermined>");
    // An inconsistent expression has no dimension.
    expect(expression_dimension(analysis, "(add Vin R1)"), "<undetermined>");
    // Asking does not constrain anything.
    expect(expression_dimension(analysis, "(add Vin fresh)"), "voltage");
    expect(dimension_name(analysis, "fresh"), "<undetermined>");
}

// Numbers carry unwritten units. What the constraints prove is kept apart
// from what follows if the numbers still free are plain.
void test_literals() {
    DimensionAnalysis analysis;
    // If 2 is a plain number, R is a resistance; but 2 could have a unit.
    analysis.require(parse("(mul 2 R)"), dim::resistance(), "value of R1");
    expect(dimension_name(analysis, "R"), "<undetermined>");
    expect(dimension_name(analysis, "R", Numbers::Plain), "resistance");
    // A number in a sum takes the dimension of the other terms, so this
    // one is proved.
    analysis.require(parse("(add Rx 10)"), dim::resistance(), "value of R2");
    expect(dimension_name(analysis, "Rx"), "resistance");

    // 0.4 amperes times a resistance is a voltage: no error, and the
    // declaration is what makes Vload's dimension known.
    DimensionAnalysis load;
    load.require(parse("R1"), dim::resistance(), "value of R1");
    load.check(parse("(eq (mul 0.4 R1) Vload)"), "constraint");
    expect(dimension_name(load, "Vload"), "<undetermined>");
    expect(dimension_name(load, "Vload", Numbers::Plain), "resistance");
    load.declare("Vload", dim::voltage(), "declaration");
    expect(dimension_name(load, "Vload"), "voltage");
    expect(dimension_name(load, "Vload", Numbers::Plain), "voltage");
    load.check(parse("(eq Vload (sub 12 (mul 2 2)))"), "constraint");
    // Here 3 must be volts: no error.
    load.require(parse("(div 3 R1)"), dim::current(), "value of I1");

    // Symbols that only ever meet numbers are not proved to be anything.
    DimensionAnalysis currents;
    currents.check(parse("(eq (add I1 I2 7) 3)"), "constraint");
    expect(dimension_name(currents, "I1"), "<undetermined>");
    expect(dimension_name(currents, "I1", Numbers::Plain), "dimensionless");
    currents.declare("I2", dim::current(), "declaration");
    expect(dimension_name(currents, "I1"), "current");

    expect(expression_dimension(analysis, "(mul 2 Rx)"), "<undetermined>");
    expect(expression_dimension(analysis, "(mul 2 Rx)", Numbers::Plain), "resistance");
}

void test_observables_and_relations() {
    DimensionAnalysis analysis;
    analysis.check(parse("(le (current Rlimit) Imax)"), "constraint 1");
    analysis.check(parse("(eq (voltage out 0) Vout)"), "constraint 2");
    analysis.check(parse("(eq (power Rx) (mul Vout Imax))"), "constraint 3");
    analysis.check(parse("(eq (inv (rth a 0)) G)"), "constraint 4");
    expect(dimension_name(analysis, "Imax"), "current");
    expect(dimension_name(analysis, "Vout"), "voltage");
    expect(dimension_name(analysis, "G"), "conductance");
    // Node and component names inside observables are not symbols.
    assert((analysis.symbols() == std::vector<std::string>{"G", "Imax", "Vout"}));
    // Unknown operators are checked inside and left undetermined outside.
    analysis.check(parse("(eq z (mystery Vout (add Vout Imax2)))"), "constraint 5");
    expect(dimension_name(analysis, "Imax2"), "voltage");
    expect(dimension_name(analysis, "z"), "<undetermined>");
}

void test_errors() {
    DimensionAnalysis analysis;
    analysis.require(parse("Vin"), dim::voltage(), "value of V1 (line 1)");
    analysis.require(parse("R1"), dim::resistance(), "value of R1 (line 2)");

    expect(error_of([&] {
               analysis.require(parse("Vin"), dim::resistance(), "value of R2 (line 3)");
           }),
           "dimension mismatch in value of R2 (line 3): it must be a resistance, but Vin is "
           "a voltage\n  Vin is a voltage (value of V1 (line 1))");
    expect(error_of([&] {
               analysis.require(parse("(add Vin R1)"), dim::voltage(), "value of V2 (line 4)");
           }),
           "dimension mismatch in value of V2 (line 4): (add R1 Vin) combines a voltage with "
           "a resistance\n  R1 is a resistance (value of R1 (line 2))\n"
           "  Vin is a voltage (value of V1 (line 1))");
    expect(error_of([&] {
               analysis.check(parse("(eq (current R1) Vin)"), "constraint (line 5)");
           }),
           "dimension mismatch in constraint (line 5): (eq (current R1) Vin) combines a "
           "current with a voltage\n  Vin is a voltage (value of V1 (line 1))");
    expect(error_of([&] { analysis.declare("R1", dim::conductance(), ".type (line 6)"); }),
           "dimension mismatch in .type (line 6): R1 is declared a conductance but is a "
           "resistance (value of R1 (line 2))");
    // A number can carry the missing unit (2 amperes here), so this is fine;
    // the price of unwritten units is that such sums are never rejected.
    assert(error_of([&] {
               analysis.check(parse("(eq (add Vin (mul 2 R1)) x)"), "constraint");
           }).empty());
    expect(dimension_name(analysis, "x"), "voltage");
    // Without a number in between there is nothing to absorb the mismatch.
    assert(!error_of([&] {
                analysis.check(parse("(eq (add Vin (mul R1 R1)) y)"), "constraint");
            }).empty());
    // A failed use leaves nothing behind: `fresh` was unified with Vin
    // before the mismatch was found, and is free again afterwards.
    assert(!error_of([&] {
                analysis.check(parse("(eq (add Vin fresh) R1)"), "constraint");
            }).empty());
    expect(dimension_name(analysis, "fresh"), "<undetermined>");
    // A failed check leaves earlier knowledge intact.
    expect(dimension_name(analysis, "Vin"), "voltage");
    expect(dimension_name(analysis, "R1"), "resistance");
    // Consistent uses raise nothing.
    assert(error_of([&] {
               analysis.check(parse("(eq (voltage a b) (vdiv Vin R1 (add R1 5)))"), "constraint");
           }).empty());
}

template <class Action>
std::string any_error_of(Action&& action) {
    try {
        action();
    } catch (const std::exception& error) {
        return error.what();
    }
    return "";
}

// A component's role gives its value a dimension; .type declares the rest.
void test_netlist_types() {
    const auto circuit = analog::parse_netlist(
        "* comment\n"
        ".type Vload voltage\n"
        ".type Ia Ib current\n"
        "V1 in 0 Vin\n"
        "R1 in out R1\n"
        "I1 0 out Is\n"
        "E1 x 0 out 0 k\n"
        "G1 out 0 in 0 gm\n"
        "F1 out 0 R1 beta\n"
        "R2 x 0 (add Rs 10)\n"
        ".constraint (eq (mul 0.4 R1) Vload)\n"
        ".constraint (eq (add Ia Ib) (current R1))\n");
    assert(circuit.declarations.size() == 3);
    assert(circuit.declarations[0].symbol == "Vload" && circuit.declarations[0].line == 2);
    assert(circuit.declarations[2].symbol == "Ib" &&
           circuit.declarations[2].dimension == dim::current());
    assert(circuit.components.at(0).line == 4 && circuit.components.at(1).line == 5);

    const auto analysis = analog::analyze_dimensions(circuit);
    expect(dimension_name(analysis, "Vin"), "voltage");
    expect(dimension_name(analysis, "R1"), "resistance");
    expect(dimension_name(analysis, "Is"), "current");
    expect(dimension_name(analysis, "k"), "dimensionless");
    expect(dimension_name(analysis, "gm"), "conductance");
    expect(dimension_name(analysis, "beta"), "dimensionless");
    expect(dimension_name(analysis, "Rs"), "resistance");
    expect(dimension_name(analysis, "Vload"), "voltage");
    expect(dimension_name(analysis, "Ia"), "current");

    // Declarations survive printing and topology rewriting.
    const std::string printed = analog::circuit_to_netlist(circuit);
    assert(printed.find(".type Vload voltage\n.type Ia current\n.type Ib current\n") !=
           std::string::npos);
    assert(analog::parse_netlist(printed).declarations.size() == 3);
    assert(analog::rewrite_topology(circuit, {"out"}).circuit.declarations.size() == 3);

    // Further constraints can be checked against the circuit's symbols.
    assert(any_error_of([&] {
               analog::analyze_dimensions(circuit).check(parse("(lt (voltage out 0) Vin)"),
                                                         "a constraint");
           }).empty());
    expect(any_error_of([&] {
               analog::analyze_dimensions(circuit).check(parse("(lt (voltage out 0) R1)"),
                                                         "a constraint");
           }),
           "dimension mismatch in a constraint: (lt (voltage out 0) R1) combines a voltage "
           "with a resistance\n  R1 is a resistance (the value of R1 (line 5))");

    expect(any_error_of([] {
               analog::analyze_dimensions(
                   analog::parse_netlist("V1 in 0 Vin\nR1 in out R1\nR2 out 0 Vin\n"));
           }),
           "dimension mismatch in the value of R2 (line 3): it must be a resistance, but Vin "
           "is a voltage\n  Vin is a voltage (the value of V1 (line 1))");
    expect(any_error_of([] {
               analog::analyze_dimensions(
                   analog::parse_netlist(".type gm gain\nG1 out 0 in 0 gm\nR1 out 0 R\n"));
           }),
           "dimension mismatch in the value of G1 (line 2): it must be a conductance, but gm "
           "is dimensionless\n  gm is dimensionless (the .type declaration (line 1))");
    expect(any_error_of([] {
               analog::analyze_dimensions(analog::parse_netlist(
                   "V1 in 0 Vin\nR1 in 0 R1\n.constraint (eq (power R1) (mul Vin R1))\n"));
           }),
           "dimension mismatch in a .constraint: (eq (power R1) (mul R1 Vin)) combines a "
           "power with a quantity of dimension voltage^2 current^-1\n"
           "  R1 is a resistance (the value of R1 (line 2))\n"
           "  Vin is a voltage (the value of V1 (line 1))");

    expect(any_error_of([] { analog::parse_netlist(".type R\n"); }),
           "line 1: expected '.type <symbol> [<symbol> ...] <dimension>'");
    assert(any_error_of([] { analog::parse_netlist(".type R length\n"); })
               .find("unknown dimension 'length'") != std::string::npos);
}

// The type system as a cross-check of the solver: every node voltage of a
// symbolic circuit must have the dimension of a voltage, and every source
// current that of a current, however the result was simplified.
void expect_solution_dimensions(const analog::Circuit& circuit,
                                const analog::Circuit& solved_circuit) {
    const auto analysis = analog::analyze_dimensions(circuit);
    const auto solution = analog::solve_operating_point(solved_circuit);
    const auto rules = analog::analog_rules();
    const auto verify = [&](const std::string& what,
                            const analog::Expr& formula,
                            const Dimension& expected) {
        const analog::Expr shown = analog::optimize_expr(formula, rules, 12);
        Rational number;
        if (analog::numeric_value(shown, number)) {
            return; // a bare number, such as a grounded node's 0
        }
        const auto found = analysis.dimension_of(shown, Numbers::Plain);
        if (!found.has_value() || *found != expected) {
            std::cerr << what << " = " << analog::to_string(shown) << " is "
                      << (found.has_value() ? analog::to_string(*found) : "inconsistent")
                      << ", expected " << analog::to_string(expected) << '\n';
        }
        assert(found.has_value() && *found == expected);
    };
    for (const auto& [node, formula] : solution.voltages) {
        verify("V(" + node + ")", formula, dim::voltage());
    }
    for (const auto& [source, formula] : solution.source_currents) {
        verify("I(" + source + ")", formula, dim::current());
    }
}

void test_solutions_have_the_right_dimensions() {
    const auto direct = [](const std::string& netlist) {
        const auto circuit = analog::parse_netlist(netlist);
        expect_solution_dimensions(circuit, circuit);
    };
    direct("V1 in 0 Vin\nR1 in out R1\nR2 out 0 R2\nR3 out 0 R3\n");
    // Bridge with a detector.
    direct("V1 top 0 Vs\nR1 top a R1\nR2 a 0 R2\nR3 top b R3\nR4 b 0 R4\nR5 a b R5\n");
    // Current source, and every kind of dependent source.
    direct("I1 0 a Is\nR1 a 0 R1\nR2 a b R2\nR3 b 0 R3\n");
    direct("V1 in 0 Vs\nR1 in x R1\nE1 y 0 x 0 k\nR2 y out R2\nG1 out 0 x 0 gm\n"
           "R3 out 0 R3\nF1 x 0 R2 beta\nR4 x 0 R4\n");

    // After topology rewriting the values are structural forms.
    std::string ladder = "V1 n0 0 Vin\n";
    for (int i = 1; i <= 6; ++i) {
        const std::string k = std::to_string(i);
        ladder += "Ra" + k + " n" + std::to_string(i - 1) + " n" + k + " Ra" + k + "\n";
        ladder += "Rb" + k + " n" + k + " 0 Rb" + k + "\n";
    }
    const auto circuit = analog::parse_netlist(ladder);
    expect_solution_dimensions(circuit, analog::rewrite_topology(circuit, {"n6"}).circuit);
    expect_solution_dimensions(circuit, analog::rewrite_topology(circuit, {"n3"}).circuit);

    // Thevenin equivalents: a voltage and a resistance.
    const auto analysis = analog::analyze_dimensions(circuit);
    const auto thevenin = analog::solve_thevenin(
        analog::rewrite_topology(circuit, {"n6"}).circuit, "n6", "0");
    assert(*analysis.dimension_of(thevenin.vth, Numbers::Plain) == dim::voltage());
    assert(*analysis.dimension_of(thevenin.rth, Numbers::Plain) == dim::resistance());
}

// Internal unknowns cannot collide with symbols, whatever those are called.
void test_symbol_names() {
    DimensionAnalysis analysis;
    analysis.require(parse("#1"), dim::voltage(), "value of V1");
    // The 5 here is the first number seen; it is not the symbol #1.
    expect(error_of([&] {
               analysis.require(parse("(add #1 5)"), dim::resistance(), "value of R1");
           }),
           "dimension mismatch in value of R1: it must be a resistance, but (add #1 5) is "
           "a voltage\n  #1 is a voltage (value of V1)");
    analysis.require(parse("(add x 5)"), dim::resistance(), "value of R2");
    expect(dimension_name(analysis, "x"), "resistance");
    expect(dimension_name(analysis, "#1"), "voltage");
}

// The analysis stays fast on large inputs: each use costs about what it
// touches, with no copying or rescanning of what came before.
void test_scale() {
    DimensionAnalysis analysis;
    const int count = 1500;
    for (int i = 0; i < count; ++i) {
        const std::string k = std::to_string(i);
        analysis.require(parse("(add Rs" + k + " " + std::to_string(10 + i) + ")"),
                         dim::resistance(), "value of R" + k);
    }
    // A long chain of equalities, anchored only at its far end.
    for (int i = 0; i + 1 < count; ++i) {
        analysis.check(parse("(eq v" + std::to_string(i) + " v" + std::to_string(i + 1) + ")"),
                       "constraint");
    }
    expect(dimension_name(analysis, "v0"), "<undetermined>");
    analysis.declare("v" + std::to_string(count - 1), dim::voltage(), "declaration");
    expect(dimension_name(analysis, "v0"), "voltage");
    expect(dimension_name(analysis, "v" + std::to_string(count / 2)), "voltage");
    expect(dimension_name(analysis, "Rs" + std::to_string(count - 1)), "resistance");
    assert(analysis.symbols().size() == static_cast<std::size_t>(2 * count));
    // A late mismatch is still found, and taken back cleanly.
    assert(!error_of([&] { analysis.check(parse("(eq v7 Rs9)"), "constraint"); }).empty());
    expect(dimension_name(analysis, "v7"), "voltage");
}

} // namespace

int main() {
    test_dimension_algebra();
    test_inference();
    test_literals();
    test_observables_and_relations();
    test_errors();
    test_symbol_names();
    test_scale();
    test_netlist_types();
    test_solutions_have_the_right_dimensions();
    return 0;
}
