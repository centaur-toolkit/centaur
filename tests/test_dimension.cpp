// These tests rely on assert(); keep it active in Release builds.
#undef NDEBUG

#include "centaur/dimension.h"
#include "centaur/parser.h"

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

std::string dimension_name(const DimensionAnalysis& analysis, const std::string& symbol) {
    const auto dimension = analysis.dimension_of(symbol);
    return dimension.has_value() ? analog::to_string(*dimension) : "<undetermined>";
}

std::string expression_dimension(const DimensionAnalysis& analysis, const std::string& text) {
    const auto dimension = analysis.dimension_of(parse(text));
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

// Numbers carry unwritten units; they are plain numbers only when nothing
// says otherwise.
void test_literals() {
    DimensionAnalysis analysis;
    // 2 is a plain number, so R is a resistance.
    analysis.require(parse("(mul 2 R)"), dim::resistance(), "value of R1");
    expect(dimension_name(analysis, "R"), "resistance");
    // 10 takes the dimension of the other term.
    analysis.require(parse("(add Rx 10)"), dim::resistance(), "value of R2");
    expect(dimension_name(analysis, "Rx"), "resistance");
    // Here 3 must be volts: no error.
    analysis.require(parse("(div 3 R)"), dim::current(), "value of I1");
    // 0.4 amperes times a resistance is a voltage.
    analysis.declare("Vload", dim::voltage(), "declaration");
    analysis.check(parse("(eq (mul 0.4 R) Vload)"), "constraint");
    analysis.check(parse("(eq Vload (sub 12 (mul 2 2)))"), "constraint");
    expect(dimension_name(analysis, "Vload"), "voltage");

    // A lone symbol scaled by a number has that number's default.
    DimensionAnalysis scaled;
    scaled.check(parse("(eq y (mul 3 x))"), "constraint");
    scaled.declare("x", dim::current(), "declaration");
    expect(dimension_name(scaled, "y"), "current");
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

} // namespace

int main() {
    test_dimension_algebra();
    test_inference();
    test_literals();
    test_observables_and_relations();
    test_errors();
    return 0;
}
