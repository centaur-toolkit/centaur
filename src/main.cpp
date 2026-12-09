#include "centaur/analog_rules.h"
#include "centaur/constraint.h"
#include "centaur/format.h"
#include "centaur/mna.h"
#include "centaur/netlist.h"
#include "centaur/parser.h"
#include "centaur/rewrite.h"
#include "centaur/solve.h"
#include "centaur/topology.h"

#include <algorithm>
#include <exception>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

// How results are shown; set once from --digits before any output.
analog::FormatOptions output_format;

std::string show(const analog::Expr& expr) {
    return analog::format_result(expr, output_format);
}

// Cleared by --no-dimension-check.
bool dimension_check = true;

// Reads a netlist and, unless disabled, rejects one whose symbols are used
// with inconsistent physical dimensions.
analog::Circuit load_circuit(const std::string& path) {
    analog::Circuit circuit = analog::parse_netlist_file(path);
    if (dimension_check) {
        analog::analyze_dimensions(circuit);
    }
    return circuit;
}

// Checks constraints given on the command line against the netlist's
// symbols. With `has_rth` the constraint may refer to the Thevenin resistance
// as Rth.
void check_constraint_dimensions(const analog::Circuit& circuit,
                                 const std::vector<analog::Expr>& constraints,
                                 bool has_rth = false) {
    if (!dimension_check) {
        return;
    }
    analog::DimensionAnalysis analysis = analog::analyze_dimensions(circuit);
    if (has_rth) {
        analysis.declare("Rth", analog::dimensions::resistance(),
                         "the Thevenin resistance");
    }
    for (const auto& constraint : constraints) {
        analysis.check(constraint, "a constraint");
    }
}

// Prints each symbol of the netlist with its dimension and unit.
void print_types(const analog::Circuit& circuit) {
    using Numbers = analog::DimensionAnalysis::Numbers;
    const analog::DimensionAnalysis analysis = analog::analyze_dimensions(circuit);
    for (const auto& symbol : analysis.symbols()) {
        std::cout << symbol << ": ";
        if (const auto proved = analysis.dimension_of(symbol)) {
            const std::string unit = analog::unit_symbol(*proved);
            std::cout << analog::to_string(*proved)
                      << (unit.empty() ? "" : " (" + unit + ")") << '\n';
        } else {
            // Known at best up to the unwritten units of the numbers around
            // it; worth saying only when that points at a real dimension.
            const auto assumed = analysis.dimension_of(symbol, Numbers::Plain);
            std::cout << "undetermined";
            if (assumed.has_value() && !assumed->is_dimensionless()) {
                std::cout << " (" << analog::to_string(*assumed)
                          << " if the numbers scaling it are plain)";
            }
            std::cout << "; declare it with .type\n";
        }
    }
}

void usage(const char* program) {
    std::cerr
        << "Usage:\n"
        << "  " << program << " [--iters N] '<expr>'\n"
        << "  " << program << " [--iters N] --solve-for <var> "
        << "'(eq|lt|le|gt|ge lhs-expr rhs-expr)'\n"
        << "  " << program << " [--iters N] --solve <netlist.cir> "
        << "[--current name] [--voltage node+ node-] [--power name] "
        << "[--seen-resistance Vname]\n"
        << "  " << program
        << " [--iters N] --solve-constraint <netlist.cir> "
        << "<var> ['(eq|lt|le|gt|ge lhs rhs)' ...]\n"
        << "  " << program << " --rewrite-topology <netlist.cir> [protected-node ...]\n"
        << "  " << program << " [--iters N] --thevenin <netlist.cir> <node+> <node->\n"
        << "  " << program
        << " [--iters N] --solve-rth-for <netlist.cir> <node+> <node-> <var> "
        << "'(eq|lt|le|gt|ge Rth target-rth)'\n\n"
        << "  " << program << " --types <netlist.cir>\n\n"
        << "Netlists are checked for consistent physical dimensions; --types lists\n"
        << "what was inferred for each symbol and --no-dimension-check skips the\n"
        << "check.\n\n"
        << "Results are exact by default (2/3, (sqrt 2)); add --digits N to show\n"
        << "numeric values as decimals rounded to N significant digits.\n\n"
        << "Examples:\n"
        << "  " << program << " '(mul Vin (div R2 (add R1 R2)))'\n"
        << "  " << program << " --solve-for R '(eq (par 10000 20000 R) 12000)'\n"
        << "  " << program
        << " --solve-constraint file.cir R '(le (current Rlimit) 2)'\n"
        << "  " << program << " --thevenin examples/voltage_divider.cir out 0\n";
}

void print_topology_summary(const analog::TopologyRewriteResult& topology,
                            const std::string& prefix = "") {
    std::cerr << prefix << "topology iterations: " << topology.iterations << '\n';
    std::cerr << prefix << "topology parallel resistor groups merged: "
              << topology.merged_parallel_resistor_groups << '\n';
    std::cerr << prefix << "topology parallel current source groups merged: "
              << topology.merged_parallel_current_source_groups << '\n';
    std::cerr << prefix << "topology series resistor groups merged: "
              << topology.merged_series_resistor_groups << '\n';
    std::cerr << prefix << "topology shorted resistors removed: "
              << topology.removed_short_resistors << '\n';
    std::cerr << prefix << "topology zero-voltage sources removed: "
              << topology.removed_zero_voltage_sources << '\n';
    std::cerr << prefix << "topology dangling resistors removed: "
              << topology.removed_dangling_resistors << '\n';
    std::cerr << prefix << "topology current-source series resistors removed: "
              << topology.removed_current_source_series_resistors << '\n';
    std::cerr << prefix << "topology voltage-source parallel resistors removed: "
              << topology.removed_voltage_source_parallel_resistors << '\n';
    std::cerr << prefix << "topology self-controlled current source groups folded: "
              << topology.folded_self_controlled_current_source_groups << '\n';
    std::cerr << prefix << "topology source dividers transformed: "
              << topology.transformed_source_dividers << '\n';
    std::cerr << prefix << "topology components removed: "
              << topology.removed_components << '\n';
    if (!topology.trace.empty()) {
        std::cerr << prefix << "topology rewrite trace:\n";
        for (std::size_t i = 0; i < topology.trace.size(); ++i) {
            std::cerr << prefix << "  " << (i + 1) << ". " << topology.trace[i]
                      << '\n';
        }
    }
}

std::string join(const std::vector<std::string>& values, std::size_t start) {
    std::ostringstream out;
    for (std::size_t i = start; i < values.size(); ++i) {
        if (i != start) {
            out << ' ';
        }
        out << values[i];
    }
    return out.str();
}

bool contains_atom(const analog::Expr& expr, const std::string& name) {
    if (expr.is_atom()) {
        return expr.op == name;
    }
    for (const auto& arg : expr.args) {
        if (contains_atom(arg, name)) {
            return true;
        }
    }
    return false;
}

std::string lower_bound_text(analog::RelationOp op) {
    // "R > a" reads "a < R" when written before the variable.
    return op == analog::RelationOp::Greater ? "<" : "<=";
}

// Prints a solution set on one line: "R: 20 or 500", "R >= 1.2",
// "R < -0.3 or R >= 1.2", "0 < R < 0.5".
void print_constraint_solutions(
    const std::string& variable,
    const std::vector<std::pair<analog::ConstraintSolution, analog::Expr>>&
        solutions) {
    const bool all_equal =
        std::all_of(solutions.begin(), solutions.end(), [](const auto& solution) {
            return solution.first.op == analog::RelationOp::Equal;
        });
    if (all_equal) {
        std::cout << variable << ": ";
        for (std::size_t i = 0; i < solutions.size(); ++i) {
            std::cout << (i != 0 ? " or " : "") << show(solutions[i].second);
        }
        std::cout << '\n';
        return;
    }

    for (std::size_t i = 0; i < solutions.size(); ++i) {
        const auto& [solution, value] = solutions[i];
        const bool next_joins =
            i + 1 < solutions.size() && solutions[i + 1].first.joins_previous;
        std::cout << (i != 0 ? " or " : "");
        if (next_joins) {
            const auto& [upper, upper_value] = solutions[i + 1];
            std::cout << show(value) << ' ' << lower_bound_text(solution.op) << ' '
                      << variable << ' ' << analog::constraint_op_text(upper.op) << ' '
                      << show(upper_value);
            ++i;
        } else if (solution.op == analog::RelationOp::Equal) {
            std::cout << variable << " = " << show(value);
        } else {
            std::cout << variable << ' ' << analog::constraint_op_text(solution.op) << ' '
                      << show(value);
        }
    }
    std::cout << '\n';
}

analog::Expr optimize(const analog::Expr& expr,
                      const std::vector<analog::Rewrite>& rules,
                      int iterations,
                      bool explain,
                      const std::string& label) {
    analog::EGraph graph;
    const int root = analog::add_with_canonical_form(graph, expr);
    const auto result = analog::saturate(graph, rules, iterations);
    const auto extracted = analog::extract_best(graph, root);

    if (explain) {
        std::cerr << label << ": saturated " << result.applied << " rewrites over "
                  << result.iterations << " iterations; " << graph.class_count()
                  << " e-classes"
                  << (result.hit_node_limit ? " (stopped at the e-graph size limit)" : "")
                  << '\n';
        for (const auto& [name, count] : result.rule_counts) {
            std::cerr << "  " << name << ": " << count << '\n';
        }
    }

    return analog::simplify_expr(extracted.expr);
}

void solve_and_print_constraints(const std::vector<analog::Constraint>& constraints,
                                 const std::string& variable,
                                 const std::vector<analog::Rewrite>& rules,
                                 int iterations,
                                 bool explain) {
    const auto result = analog::solve_constraint_set(constraints, variable);
    switch (result.kind) {
    case analog::SolutionKind::NoSolution:
        std::cout << variable << ": no solution\n";
        return;
    case analog::SolutionKind::AllValues:
        std::cout << variable << ": any value\n";
        return;
    case analog::SolutionKind::Unsupported:
        throw std::runtime_error(std::string("could not solve constraint") +
                                 (constraints.size() == 1 ? "" : "s") +
                                 " for variable: " + variable);
    case analog::SolutionKind::Solved:
        break;
    }

    std::vector<std::pair<analog::ConstraintSolution, analog::Expr>> optimized;
    optimized.reserve(result.terms.size());
    for (const auto& solution : result.terms) {
        if (explain) {
            std::cerr << "raw " << variable << ' '
                      << analog::constraint_op_text(solution.op) << ' '
                      << analog::to_string(solution.value) << '\n';
        }
        optimized.push_back(
            {solution,
             optimize(solution.value, rules, iterations, explain,
                      "solve(" + variable + ")")});
    }
    print_constraint_solutions(variable, optimized);
}

void solve_and_print_constraint(const analog::Constraint& constraint,
                                const std::string& variable,
                                const std::vector<analog::Rewrite>& rules,
                                int iterations,
                                bool explain) {
    solve_and_print_constraints({constraint}, variable, rules, iterations, explain);
}

const analog::Component& find_component(const analog::Circuit& circuit,
                                        const std::string& name) {
    for (const auto& component : circuit.components) {
        if (component.name == name) {
            return component;
        }
    }
    throw std::runtime_error("component not found: " + name);
}

analog::Expr resistor_current(
    const analog::Component& component,
    const analog::OperatingPoint& operating_point) {
    if (component.type != analog::ComponentType::Resistor) {
        throw std::runtime_error("current query currently supports resistors only: " +
                                 component.name);
    }
    const auto voltage = analog::voltage_between(operating_point,
                                                 component.positive,
                                                 component.negative);
    return analog::make_div(voltage, component.value);
}

analog::Expr source_voltage(const analog::Component& component,
                            const analog::OperatingPoint& operating_point) {
    if (component.type == analog::ComponentType::VoltageSource) {
        return component.value;
    }
    if (component.type == analog::ComponentType::VoltageControlledVoltageSource) {
        return analog::make_mul(
            component.value,
            analog::voltage_between(operating_point,
                                    component.control_positive,
                                    component.control_negative));
    }
    return analog::voltage_between(operating_point,
                                   component.positive,
                                   component.negative);
}

analog::Expr component_current(
    const analog::Component& component,
    const analog::OperatingPoint& operating_point,
    const analog::Circuit& circuit) {
    if (component.type == analog::ComponentType::Resistor) {
        return resistor_current(component, operating_point);
    }
    if (component.type == analog::ComponentType::CurrentSource) {
        return component.value;
    }
    if (component.type == analog::ComponentType::VoltageControlledCurrentSource) {
        return analog::make_mul(
            component.value,
            analog::voltage_between(operating_point,
                                    component.control_positive,
                                    component.control_negative));
    }
    if (component.type == analog::ComponentType::CurrentControlledCurrentSource) {
        const auto& control = find_component(circuit, component.control_component);
        if (control.type == analog::ComponentType::CurrentControlledCurrentSource) {
            throw std::runtime_error(
                "current-controlled current source cannot be controlled by another "
                "current-controlled current source yet: " +
                component.name);
        }
        return analog::make_mul(
            component.value,
            component_current(control, operating_point, circuit));
    }

    auto found = operating_point.source_currents.find(component.name);
    if (found == operating_point.source_currents.end()) {
        throw std::runtime_error("source current not present in solution: " +
                                 component.name);
    }
    return found->second;
}

analog::Expr component_power(
    const analog::Component& component,
    const analog::OperatingPoint& operating_point,
    const analog::Circuit& circuit) {
    return analog::make_mul(source_voltage(component, operating_point),
                            component_current(component, operating_point, circuit));
}

analog::Expr source_seen_resistance(
    const analog::Component& component,
    const analog::OperatingPoint& operating_point,
    const analog::Circuit& circuit) {
    if (component.type != analog::ComponentType::VoltageSource) {
        throw std::runtime_error("--seen-resistance requires an independent voltage source: " +
                                 component.name);
    }

    // MNA source current is referenced from the positive node through the source.
    // Textbook input resistance uses current flowing out of the positive terminal
    // into the external circuit, which is the opposite direction.
    return analog::make_div(component.value,
                            analog::make_neg(component_current(component,
                                                               operating_point,
                                                               circuit)));
}

struct SolveQueries {
    struct Query {
        enum class Kind {
            Current,
            Voltage,
            Power,
            SeenResistance,
        };

        Kind kind;
        std::string first;
        std::string second;
    };

    std::vector<Query> ordered;
};

SolveQueries parse_solve_queries(const std::vector<std::string>& args,
                                 std::size_t start) {
    SolveQueries queries;
    for (std::size_t i = start; i < args.size(); ++i) {
        if (args[i] == "--current") {
            if (i + 1 >= args.size()) {
                throw std::runtime_error("--current requires a component name");
            }
            queries.ordered.push_back(
                SolveQueries::Query{SolveQueries::Query::Kind::Current,
                                    args[++i],
                                    ""});
        } else if (args[i] == "--voltage") {
            if (i + 2 >= args.size()) {
                throw std::runtime_error("--voltage requires two node names");
            }
            queries.ordered.push_back(
                SolveQueries::Query{SolveQueries::Query::Kind::Voltage,
                                    args[i + 1],
                                    args[i + 2]});
            i += 2;
        } else if (args[i] == "--power") {
            if (i + 1 >= args.size()) {
                throw std::runtime_error("--power requires a component name");
            }
            queries.ordered.push_back(
                SolveQueries::Query{SolveQueries::Query::Kind::Power,
                                    args[++i],
                                    ""});
        } else if (args[i] == "--seen-resistance") {
            if (i + 1 >= args.size()) {
                throw std::runtime_error("--seen-resistance requires a source name");
            }
            queries.ordered.push_back(
                SolveQueries::Query{SolveQueries::Query::Kind::SeenResistance,
                                    args[++i],
                                    ""});
        } else {
            throw std::runtime_error("unknown --solve option: " + args[i]);
        }
    }
    return queries;
}

SolveQueries protection_queries_for_observables(
    const std::vector<analog::ObservableRequest>& observables) {
    SolveQueries queries;
    for (const auto& observable : observables) {
        if (observable.kind == analog::ObservableKind::Current) {
            queries.ordered.push_back(SolveQueries::Query{
                SolveQueries::Query::Kind::Current,
                observable.first,
                ""});
        } else if (observable.kind == analog::ObservableKind::Voltage) {
            queries.ordered.push_back(SolveQueries::Query{
                SolveQueries::Query::Kind::Voltage,
                observable.first,
                observable.second});
        } else if (observable.kind == analog::ObservableKind::Power) {
            queries.ordered.push_back(SolveQueries::Query{
                SolveQueries::Query::Kind::Power,
                observable.first,
                ""});
        }
    }
    return queries;
}

std::optional<analog::ObservableKind> inline_observable_kind(
    const std::string& op) {
    if (op == "current" || op == "i") {
        return analog::ObservableKind::Current;
    }
    if (op == "voltage" || op == "v") {
        return analog::ObservableKind::Voltage;
    }
    if (op == "power" || op == "p") {
        return analog::ObservableKind::Power;
    }
    if (op == "rth") {
        return analog::ObservableKind::Rth;
    }
    return std::nullopt;
}

std::string observable_atom_arg(const analog::Expr& expr,
                                const std::string& observable) {
    if (!expr.is_atom()) {
        throw std::runtime_error(observable +
                                 " observable arguments must be names");
    }
    return expr.op;
}

std::optional<analog::ObservableRequest> inline_observable(
    const analog::Expr& expr) {
    if (expr.is_atom()) {
        return std::nullopt;
    }

    const auto kind = inline_observable_kind(expr.op);
    if (!kind.has_value()) {
        return std::nullopt;
    }

    if (*kind == analog::ObservableKind::Current ||
        *kind == analog::ObservableKind::Power) {
        if (expr.args.size() != 1) {
            throw std::runtime_error(expr.op +
                                     " observable requires one component name");
        }
        return analog::ObservableRequest{
            *kind,
            observable_atom_arg(expr.args[0], expr.op),
            ""};
    }

    if (expr.args.size() != 2) {
        throw std::runtime_error(expr.op + " observable requires two node names");
    }
    return analog::ObservableRequest{
        *kind,
        observable_atom_arg(expr.args[0], expr.op),
        observable_atom_arg(expr.args[1], expr.op)};
}

void collect_inline_observables(
    const analog::Expr& expr,
    std::vector<analog::ObservableRequest>& observables) {
    if (const auto observable = inline_observable(expr)) {
        observables.push_back(*observable);
        return;
    }
    for (const auto& arg : expr.args) {
        collect_inline_observables(arg, observables);
    }
}

std::vector<analog::ObservableRequest> inline_observables(
    const std::vector<analog::Constraint>& constraints) {
    std::vector<analog::ObservableRequest> observables;
    for (const auto& constraint : constraints) {
        collect_inline_observables(constraint.lhs, observables);
        collect_inline_observables(constraint.rhs, observables);
    }
    return observables;
}

analog::Expr evaluate_observable(
    const analog::ObservableRequest& observable,
    const analog::Circuit& circuit,
    const analog::Circuit& topology_circuit,
    const analog::OperatingPoint& operating_point,
    const std::vector<analog::Rewrite>& rules,
    int iterations,
    bool explain) {
    analog::Expr value;
    std::string label;
    if (observable.kind == analog::ObservableKind::Current) {
        const auto& component = find_component(topology_circuit, observable.first);
        value = component_current(component, operating_point, topology_circuit);
        label = "I(" + observable.first + ")";
    } else if (observable.kind == analog::ObservableKind::Voltage) {
        value = analog::voltage_between(operating_point,
                                        observable.first,
                                        observable.second);
        label = "V(" + observable.first + "," + observable.second + ")";
    } else if (observable.kind == analog::ObservableKind::Power) {
        const auto& component = find_component(topology_circuit, observable.first);
        value = component_power(component, operating_point, topology_circuit);
        label = "P(" + observable.first + ")";
    } else {
        const auto rth_topology =
            analog::rewrite_topology(circuit, {observable.first, observable.second});
        if (explain) {
            print_topology_summary(rth_topology, "rth ");
        }
        value = analog::solve_thevenin(rth_topology.circuit,
                                       observable.first,
                                       observable.second)
                    .rth;
        label = "Rth(" + observable.first + "," + observable.second + ")";
    }
    return optimize(value, rules, iterations, explain, label);
}

analog::Expr lower_inline_observables(
    const analog::Expr& expr,
    const analog::Circuit& circuit,
    const analog::Circuit& topology_circuit,
    const analog::OperatingPoint& operating_point,
    const std::vector<analog::Rewrite>& rules,
    int iterations,
    bool explain) {
    if (const auto observable = inline_observable(expr)) {
        return evaluate_observable(*observable,
                                   circuit,
                                   topology_circuit,
                                   operating_point,
                                   rules,
                                   iterations,
                                   explain);
    }
    if (expr.is_atom()) {
        return expr;
    }

    std::vector<analog::Expr> args;
    args.reserve(expr.args.size());
    for (const auto& arg : expr.args) {
        args.push_back(lower_inline_observables(arg,
                                                circuit,
                                                topology_circuit,
                                                operating_point,
                                                rules,
                                                iterations,
                                                explain));
    }
    return analog::call(expr.op, std::move(args));
}

analog::Constraint lower_inline_observables(
    const analog::Constraint& constraint,
    const analog::Circuit& circuit,
    const analog::Circuit& topology_circuit,
    const analog::OperatingPoint& operating_point,
    const std::vector<analog::Rewrite>& rules,
    int iterations,
    bool explain) {
    return analog::Constraint{
        constraint.op,
        lower_inline_observables(constraint.lhs,
                                 circuit,
                                 topology_circuit,
                                 operating_point,
                                 rules,
                                 iterations,
                                 explain),
        lower_inline_observables(constraint.rhs,
                                 circuit,
                                 topology_circuit,
                                 operating_point,
                                 rules,
                                 iterations,
                                 explain)};
}

std::vector<analog::Constraint> lower_inline_observables(
    const std::vector<analog::Constraint>& constraints,
    const analog::Circuit& circuit,
    const analog::Circuit& topology_circuit,
    const analog::OperatingPoint& operating_point,
    const std::vector<analog::Rewrite>& rules,
    int iterations,
    bool explain) {
    std::vector<analog::Constraint> lowered;
    lowered.reserve(constraints.size());
    for (const auto& constraint : constraints) {
        lowered.push_back(lower_inline_observables(constraint,
                                                   circuit,
                                                   topology_circuit,
                                                   operating_point,
                                                   rules,
                                                   iterations,
                                                   explain));
    }
    return lowered;
}

std::vector<std::string> protected_nodes_for_queries(const SolveQueries& queries) {
    std::vector<std::string> nodes;
    for (const auto& query : queries.ordered) {
        if (query.kind == SolveQueries::Query::Kind::Voltage) {
            nodes.push_back(query.first);
            nodes.push_back(query.second);
        }
    }
    return nodes;
}

std::vector<std::string> protected_components_for_queries(
    const SolveQueries& queries) {
    std::vector<std::string> components;
    for (const auto& query : queries.ordered) {
        if (query.kind != SolveQueries::Query::Kind::Voltage) {
            components.push_back(query.first);
        }
    }
    return components;
}

void print_operating_point(const analog::Circuit& circuit,
                           const std::vector<analog::Rewrite>& rules,
                           int iterations,
                           bool explain,
                           const SolveQueries& queries) {
    const auto operating_point = analog::solve_operating_point(circuit);
    const auto& voltages = operating_point.voltages;
    const bool print_all = queries.ordered.empty();

    if (print_all) {
        for (const auto& [node, voltage] : voltages) {
            if (node == "0" || node == "gnd" || node == "GND") {
                continue;
            }
            const auto best = optimize(voltage, rules, iterations, explain,
                                       "V(" + node + ")");
            std::cout << "V " << node << " 0: "
                      << show(best) << '\n';
        }
    }

    if (print_all) {
        for (const auto& component : circuit.components) {
            if (component.type != analog::ComponentType::Resistor) {
                continue;
            }
            const auto current = resistor_current(component, operating_point);
            const auto best = optimize(current, rules, iterations, explain,
                                       "I(" + component.name + ")");
            std::cout << "I " << component.name << ' ' << component.positive
                      << "->" << component.negative << ": "
                      << show(best) << '\n';
        }
    }

    for (const auto& query : queries.ordered) {
        if (query.kind == SolveQueries::Query::Kind::Voltage) {
            const auto voltage =
                analog::voltage_between(operating_point, query.first, query.second);
            const auto best = optimize(voltage, rules, iterations, explain,
                                       "V(" + query.first + "," + query.second + ")");
            std::cout << "V " << query.first << ' ' << query.second << ": "
                      << show(best) << '\n';
            continue;
        }

        const auto& component = find_component(circuit, query.first);
        if (query.kind == SolveQueries::Query::Kind::Power) {
            const auto power = component_power(component, operating_point, circuit);
            const auto best = optimize(power, rules, iterations, explain,
                                       "P(" + component.name + ")");
            std::cout << "P " << component.name << ": "
                      << show(best) << '\n';
        } else if (query.kind == SolveQueries::Query::Kind::SeenResistance) {
            const auto resistance =
                source_seen_resistance(component, operating_point, circuit);
            const auto best = optimize(resistance, rules, iterations, explain,
                                       "Rseen(" + component.name + ")");
            std::cout << "Rseen " << component.name << ": "
                      << show(best) << '\n';
        } else {
            const auto current = component_current(component, operating_point, circuit);
            const auto best = optimize(current, rules, iterations, explain,
                                       "I(" + component.name + ")");
            std::cout << "I " << component.name << ": "
                      << show(best) << '\n';
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    try {
        std::vector<std::string> args;
        for (int i = 1; i < argc; ++i) {
            args.emplace_back(argv[i]);
        }

        int iterations = 12;
        bool explain = false;
        std::vector<std::string> filtered;

        for (std::size_t i = 0; i < args.size(); ++i) {
            if (args[i] == "--iters") {
                if (i + 1 >= args.size()) {
                    throw std::runtime_error("--iters requires a value");
                }
                iterations = std::stoi(args[++i]);
            } else if (args[i] == "--explain") {
                explain = true;
            } else if (args[i] == "--no-dimension-check") {
                dimension_check = false;
            } else if (args[i] == "--digits") {
                if (i + 1 >= args.size()) {
                    throw std::runtime_error("--digits requires a value");
                }
                const int digits = std::stoi(args[++i]);
                if (digits < 1 || digits > 100) {
                    throw std::runtime_error("--digits must be between 1 and 100");
                }
                output_format.significant_digits = digits;
            } else {
                filtered.push_back(args[i]);
            }
        }

        if (filtered.empty()) {
            usage(argv[0]);
            return 2;
        }

        const auto rules = analog::analog_rules();

        if (filtered[0] == "--types") {
            if (filtered.size() != 2) {
                usage(argv[0]);
                return 2;
            }
            print_types(analog::parse_netlist_file(filtered[1]));
            return 0;
        }

        if (filtered[0] == "--solve-for") {
            if (filtered.size() != 3) {
                usage(argv[0]);
                return 2;
            }

            const auto constraint_expr = analog::parse_expr(filtered[2]);
            if (dimension_check) {
                analog::DimensionAnalysis().check(constraint_expr, "the constraint");
            }
            const auto constraint = analog::parse_constraint(constraint_expr);
            solve_and_print_constraint(constraint, filtered[1], rules, iterations,
                                       explain);
            return 0;
        }

        if (filtered[0] == "--solve") {
            if (filtered.size() < 2) {
                usage(argv[0]);
                return 2;
            }

            const auto circuit = load_circuit(filtered[1]);
            const auto queries = parse_solve_queries(filtered, 2);
            analog::Circuit analysis_circuit = circuit;
            if (!queries.ordered.empty()) {
                const auto topology = analog::rewrite_topology(
                    circuit,
                    protected_nodes_for_queries(queries),
                    protected_components_for_queries(queries));
                analysis_circuit = topology.circuit;
                if (explain) {
                    print_topology_summary(topology);
                }
            }
            print_operating_point(analysis_circuit, rules, iterations, explain, queries);
            return 0;
        }

        if (filtered[0] == "--solve-constraint") {
            if (filtered.size() < 3) {
                usage(argv[0]);
                return 2;
            }

            const auto circuit = load_circuit(filtered[1]);
            const std::string variable = filtered[2];
            std::vector<analog::Constraint> constraints;
            constraints.reserve(circuit.constraints.size() + filtered.size() - 3);
            for (const auto& constraint_expr : circuit.constraints) {
                constraints.push_back(analog::parse_constraint(constraint_expr));
            }
            std::vector<analog::Expr> given;
            for (std::size_t i = 3; i < filtered.size(); ++i) {
                given.push_back(analog::parse_expr(filtered[i]));
                constraints.push_back(analog::parse_constraint(given.back()));
            }
            check_constraint_dimensions(circuit, given);
            if (constraints.empty()) {
                throw std::runtime_error(
                    "--solve-constraint requires at least one .constraint directive "
                    "or command-line constraint");
            }

            const auto observables = inline_observables(constraints);

            const auto queries = protection_queries_for_observables(observables);
            analog::Circuit topology_circuit = circuit;
            if (!queries.ordered.empty()) {
                const auto topology = analog::rewrite_topology(
                    circuit,
                    protected_nodes_for_queries(queries),
                    protected_components_for_queries(queries));
                topology_circuit = topology.circuit;
                if (explain) {
                    print_topology_summary(topology);
                }
            }

            const bool needs_operating_point = !queries.ordered.empty();
            analog::OperatingPoint operating_point;
            if (needs_operating_point) {
                operating_point = analog::solve_operating_point(topology_circuit);
            }

            auto lowered = lower_inline_observables(constraints,
                                                    circuit,
                                                    topology_circuit,
                                                    operating_point,
                                                    rules,
                                                    iterations,
                                                    explain);
            if (explain) {
                for (std::size_t i = 0; i < lowered.size(); ++i) {
                    std::cerr << "lowered constraint " << (i + 1) << ": "
                              << analog::to_string(lowered[i]) << '\n';
                }
            }
            solve_and_print_constraints(lowered, variable, rules, iterations,
                                        explain);
            return 0;
        }

        if (filtered[0] == "--rewrite-topology") {
            if (filtered.size() < 2) {
                usage(argv[0]);
                return 2;
            }

            const auto circuit = load_circuit(filtered[1]);
            std::vector<std::string> protected_nodes;
            for (std::size_t i = 2; i < filtered.size(); ++i) {
                protected_nodes.push_back(filtered[i]);
            }
            const auto result = analog::rewrite_topology(circuit, protected_nodes);
            if (explain) {
                print_topology_summary(result);
            }
            std::cout << analog::circuit_to_netlist(result.circuit);
            return 0;
        }

        if (filtered[0] == "--solve-rth-for") {
            if (filtered.size() != 6) {
                usage(argv[0]);
                return 2;
            }

            const auto circuit = load_circuit(filtered[1]);
            const auto topology =
                analog::rewrite_topology(circuit, {filtered[2], filtered[3]});
            if (explain) {
                print_topology_summary(topology);
            }

            const auto thevenin =
                analog::solve_thevenin(topology.circuit, filtered[2], filtered[3]);
            if (explain) {
                std::cerr << "raw Rth: " << analog::to_string(thevenin.rth) << '\n';
            }

            const auto constraint_expr = analog::parse_expr(filtered[5]);
            check_constraint_dimensions(circuit, {constraint_expr}, true);
            const auto constraint = analog::parse_constraint(constraint_expr);
            if (!contains_atom(constraint.lhs, "Rth") &&
                !contains_atom(constraint.rhs, "Rth")) {
                throw std::runtime_error(
                    "--solve-rth-for constraint must reference Rth");
            }
            const auto lowered =
                analog::ConstraintSubstitution(constraint)
                    .substitute("Rth", thevenin.rth)
                    .build();
            if (explain) {
                std::cerr << "lowered constraint: " << analog::to_string(lowered)
                          << '\n';
            }
            solve_and_print_constraint(lowered, filtered[4], rules, iterations,
                                       explain);
            return 0;
        }

        if (filtered[0] == "--thevenin") {
            if (filtered.size() != 4) {
                usage(argv[0]);
                return 2;
            }

            const auto circuit = load_circuit(filtered[1]);
            const auto topology =
                analog::rewrite_topology(circuit, {filtered[2], filtered[3]});
            if (explain) {
                print_topology_summary(topology);
            }

            const auto result =
                analog::solve_thevenin(topology.circuit, filtered[2], filtered[3]);
            if (explain) {
                std::cerr << "raw Vth: " << analog::to_string(result.vth) << '\n';
                std::cerr << "raw Rth: " << analog::to_string(result.rth) << '\n';
            }
            const auto vth = optimize(result.vth, rules, iterations, explain, "Vth");
            const auto rth = optimize(result.rth, rules, iterations, explain, "Rth");

            std::cout << "Vth " << filtered[2] << " " << filtered[3] << ": "
                      << show(vth) << '\n';
            std::cout << "Rth " << filtered[2] << " " << filtered[3] << ": "
                      << show(rth) << '\n';
            return 0;
        }

        const std::string input = join(filtered, 0);
        const auto expr = analog::parse_expr(input);
        const auto best = optimize(expr, rules, iterations, explain, "expr");
        std::cout << show(best) << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << '\n';
        return 1;
    }
}
