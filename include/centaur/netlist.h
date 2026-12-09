#pragma once

#include "centaur/dimension.h"
#include "centaur/expr.h"

#include <string>
#include <vector>

namespace analog {

enum class ComponentType {
    Resistor,
    CurrentSource,
    VoltageSource,
    VoltageControlledVoltageSource,
    VoltageControlledCurrentSource,
    CurrentControlledCurrentSource,
};

struct Component {
    ComponentType type;
    std::string name;
    std::string positive;
    std::string negative;
    std::string control_positive;
    std::string control_negative;
    std::string control_component;
    Expr value;
    // Line of the netlist it was read from; 0 for a component made by a
    // topology rewrite.
    int line = 0;
};

// A `.type` line: the symbol has this dimension.
struct TypeDeclaration {
    std::string symbol;
    Dimension dimension;
    int line = 0;
};

enum class ObservableKind {
    Current,
    Voltage,
    Power,
    Rth,
};

struct ObservableRequest {
    ObservableKind kind;
    std::string first;
    std::string second;
};

struct Circuit {
    std::vector<Component> components;
    std::vector<Expr> constraints;
    std::vector<TypeDeclaration> declarations;
};

Circuit parse_netlist(const std::string& text);
Circuit parse_netlist_file(const std::string& path);
std::string circuit_to_netlist(const Circuit& circuit);

// The dimension a component's value has by its role: a resistor's is a
// resistance, a voltage-controlled current source's gain a conductance.
Dimension value_dimension(ComponentType type);

// Infers and checks the dimensions of the circuit's symbols from its `.type`
// declarations, the role of each component value, and its constraints,
// followed by `extra_constraints`. Throws DimensionError on a mismatch.
DimensionAnalysis analyze_dimensions(const Circuit& circuit,
                                     const std::vector<Expr>& extra_constraints = {});

} // namespace analog
