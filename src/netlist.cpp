#include "centaur/netlist.h"

#include "centaur/parser.h"

#include <cctype>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace analog {
namespace {

std::string trim(const std::string& value) {
    std::size_t first = 0;
    while (first < value.size() && std::isspace(static_cast<unsigned char>(value[first]))) {
        ++first;
    }
    std::size_t last = value.size();
    while (last > first && std::isspace(static_cast<unsigned char>(value[last - 1]))) {
        --last;
    }
    return value.substr(first, last - first);
}

bool is_comment_or_empty(const std::string& line) {
    const std::string stripped = trim(line);
    return stripped.empty() || stripped.front() == '*' || stripped.front() == '#' ||
           stripped.front() == ';';
}

ComponentType type_from_name(const std::string& name) {
    if (name.empty()) {
        throw std::runtime_error("component without a name");
    }

    switch (static_cast<char>(std::toupper(static_cast<unsigned char>(name.front())))) {
    case 'R':
        return ComponentType::Resistor;
    case 'I':
        return ComponentType::CurrentSource;
    case 'V':
        return ComponentType::VoltageSource;
    case 'E':
        return ComponentType::VoltageControlledVoltageSource;
    case 'G':
        return ComponentType::VoltageControlledCurrentSource;
    case 'F':
        return ComponentType::CurrentControlledCurrentSource;
    default:
        throw std::runtime_error("unsupported component type for '" + name +
                                 "'; supported prefixes are R, I, V, E, G, and F");
    }
}

// SPICE scale suffixes (case-insensitive). As in SPICE, "M" is milli and "F"
// is femto; mega is "MEG".
std::optional<Rational> spice_scale(const std::string& letters) {
    std::string lower;
    for (char ch : letters) {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    const auto power = [](int exponent) {
        return exponent >= 0
                   ? Rational(BigInt::pow10(static_cast<unsigned>(exponent)), BigInt(1))
                   : Rational(BigInt(1), BigInt::pow10(static_cast<unsigned>(-exponent)));
    };
    if (lower.rfind("meg", 0) == 0) {
        return power(6);
    }
    if (lower.rfind("mil", 0) == 0) {
        return Rational(BigInt(254), BigInt(10000000)); // 25.4e-6
    }
    switch (lower.empty() ? '\0' : lower.front()) {
    case 't':
        return power(12);
    case 'g':
        return power(9);
    case 'k':
        return power(3);
    case 'm':
        return power(-3);
    case 'u':
        return power(-6);
    case 'n':
        return power(-9);
    case 'p':
        return power(-12);
    case 'f':
        return power(-15);
    default:
        // Other trailing letters are unit names, which SPICE ignores (5V).
        return Rational(1);
    }
}

// Value of a SPICE-style literal such as 10k, 4.7uF or 1meg: a plain number
// followed by letters. Returns nullopt for anything else.
std::optional<Rational> spice_number(const std::string& text) {
    std::size_t letters = text.size();
    while (letters > 0 && std::isalpha(static_cast<unsigned char>(text[letters - 1]))) {
        --letters;
    }
    if (letters == text.size() || letters == 0) {
        return std::nullopt;
    }
    Rational mantissa;
    if (!Rational::parse(text.substr(0, letters), mantissa)) {
        return std::nullopt;
    }
    return mantissa * *spice_scale(text.substr(letters));
}

bool is_observable(const std::string& op) {
    return op == "current" || op == "voltage" || op == "power" || op == "rth";
}

// Rewrites SPICE-style numeric atoms to exact numbers, leaving the node and
// component names inside observables untouched.
Expr apply_spice_suffixes(const Expr& expr) {
    if (expr.is_atom()) {
        if (const auto value = spice_number(expr.op)) {
            return rational_atom(*value);
        }
        return expr;
    }
    if (is_observable(expr.op)) {
        return expr;
    }
    std::vector<Expr> args;
    args.reserve(expr.args.size());
    for (const auto& arg : expr.args) {
        args.push_back(apply_spice_suffixes(arg));
    }
    return call(expr.op, std::move(args));
}

} // namespace

Circuit parse_netlist(const std::string& text) {
    Circuit circuit;
    std::istringstream input(text);
    std::string line;
    int line_number = 0;
    // Component names are case-insensitive, as in SPICE.
    std::map<std::string, int> first_lines;

    while (std::getline(input, line)) {
        ++line_number;
        if (is_comment_or_empty(line)) {
            continue;
        }
        const std::string stripped = trim(line);

        std::istringstream fields(stripped);
        std::string name;
        std::string positive;
        std::string negative;
        std::string control_positive;
        std::string control_negative;
        std::string control_component;
        if (stripped.front() == '.') {
            std::string directive;
            fields >> directive;
            if (directive == ".constraint") {
                std::string constraint_text;
                std::getline(fields, constraint_text);
                constraint_text = trim(constraint_text);
                if (constraint_text.empty()) {
                    throw std::runtime_error(
                        "line " + std::to_string(line_number) +
                        ": missing constraint expression");
                }
                circuit.constraints.push_back(apply_spice_suffixes(parse_expr(constraint_text)));
                continue;
            }
            if (directive == ".type") {
                // .type <symbol> [<symbol> ...] <dimension>
                std::vector<std::string> words;
                std::string word;
                while (fields >> word) {
                    words.push_back(word);
                }
                if (words.size() < 2) {
                    throw std::runtime_error(
                        "line " + std::to_string(line_number) +
                        ": expected '.type <symbol> [<symbol> ...] <dimension>'");
                }
                const auto dimension = parse_dimension(words.back());
                if (!dimension.has_value()) {
                    throw std::runtime_error(
                        "line " + std::to_string(line_number) + ": unknown dimension '" +
                        words.back() +
                        "'; use voltage, current, resistance, conductance, power, gain, "
                        "time, frequency, capacitance, inductance, charge or energy");
                }
                for (std::size_t i = 0; i + 1 < words.size(); ++i) {
                    circuit.declarations.push_back(
                        TypeDeclaration{words[i], *dimension, line_number});
                }
                continue;
            }
            throw std::runtime_error("line " + std::to_string(line_number) +
                                     ": unknown directive: " + directive);
        }

        if (!(fields >> name >> positive >> negative)) {
            throw std::runtime_error("line " + std::to_string(line_number) +
                                     ": expected '<name> <node+> <node-> <value>'");
        }

        const ComponentType type = type_from_name(name);
        std::string folded_name;
        for (char ch : name) {
            folded_name.push_back(
                static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        }
        const auto [previous, inserted] = first_lines.emplace(folded_name, line_number);
        if (!inserted) {
            throw std::runtime_error("line " + std::to_string(line_number) +
                                     ": duplicate component name '" + name +
                                     "' (first defined on line " +
                                     std::to_string(previous->second) + ")");
        }
        if ((type == ComponentType::VoltageControlledVoltageSource ||
             type == ComponentType::VoltageControlledCurrentSource) &&
            !(fields >> control_positive >> control_negative)) {
            throw std::runtime_error("line " + std::to_string(line_number) +
                                     ": expected dependent source as "
                                     "'<name> <node+> <node-> <ctrl+> <ctrl-> <gain>'");
        }
        if (type == ComponentType::CurrentControlledCurrentSource &&
            !(fields >> control_component)) {
            throw std::runtime_error("line " + std::to_string(line_number) +
                                     ": expected current-controlled source as "
                                     "'<name> <node+> <node-> <control-component> <gain>'");
        }

        std::string value_text;
        std::getline(fields, value_text);
        value_text = trim(value_text);
        if (value_text.empty()) {
            throw std::runtime_error("line " + std::to_string(line_number) +
                                     ": missing component value");
        }

        circuit.components.push_back(Component{
            type,
            name,
            positive,
            negative,
            control_positive,
            control_negative,
            control_component,
            apply_spice_suffixes(parse_expr(value_text)),
            line_number,
        });
    }

    return circuit;
}

Circuit parse_netlist_file(const std::string& path) {
    std::ifstream in(path);
    if (!in) {
        throw std::runtime_error("could not open netlist file: " + path);
    }

    std::ostringstream buffer;
    buffer << in.rdbuf();
    return parse_netlist(buffer.str());
}

std::string circuit_to_netlist(const Circuit& circuit) {
    std::ostringstream out;
    for (const auto& component : circuit.components) {
        out << component.name << ' ' << component.positive << ' ' << component.negative
            << ' ';
        if (component.type == ComponentType::VoltageControlledVoltageSource ||
            component.type == ComponentType::VoltageControlledCurrentSource) {
            out << component.control_positive << ' ' << component.control_negative
                << ' ';
        } else if (component.type == ComponentType::CurrentControlledCurrentSource) {
            out << component.control_component << ' ';
        }
        out << to_string(component.value) << '\n';
    }
    for (const auto& declaration : circuit.declarations) {
        out << ".type " << declaration.symbol << ' ' << to_string(declaration.dimension)
            << '\n';
    }
    for (const auto& constraint : circuit.constraints) {
        out << ".constraint " << to_string(constraint) << '\n';
    }
    return out.str();
}

Dimension value_dimension(ComponentType type) {
    switch (type) {
    case ComponentType::Resistor:
        return dimensions::resistance();
    case ComponentType::VoltageSource:
        return dimensions::voltage();
    case ComponentType::CurrentSource:
        return dimensions::current();
    case ComponentType::VoltageControlledCurrentSource:
        return dimensions::conductance(); // amperes per volt
    case ComponentType::VoltageControlledVoltageSource:
    case ComponentType::CurrentControlledCurrentSource:
        break;
    }
    return dimensions::dimensionless(); // a gain
}

DimensionAnalysis analyze_dimensions(const Circuit& circuit,
                                     const std::vector<Expr>& extra_constraints) {
    DimensionAnalysis analysis;
    const auto at_line = [](int line) {
        return line > 0 ? " (line " + std::to_string(line) + ")" : std::string();
    };
    for (const auto& declaration : circuit.declarations) {
        analysis.declare(declaration.symbol, declaration.dimension,
                         "the .type declaration" + at_line(declaration.line));
    }
    for (const auto& component : circuit.components) {
        analysis.require(component.value, value_dimension(component.type),
                         "the value of " + component.name + at_line(component.line));
    }
    for (const auto& constraint : circuit.constraints) {
        analysis.check(constraint, "a .constraint");
    }
    for (const auto& constraint : extra_constraints) {
        analysis.check(constraint, "a constraint");
    }
    return analysis;
}

} // namespace analog
