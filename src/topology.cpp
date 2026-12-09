#include "centaur/topology.h"

#include <algorithm>
#include <optional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace analog {
namespace {

struct NodePair {
    std::string first;
    std::string second;

    bool operator<(const NodePair& other) const {
        return std::tie(first, second) < std::tie(other.first, other.second);
    }
};

NodePair unordered_pair_key(const std::string& lhs, const std::string& rhs) {
    if (lhs <= rhs) {
        return NodePair{lhs, rhs};
    }
    return NodePair{rhs, lhs};
}

bool is_ground_node(const std::string& node) {
    return node == "0" || node == "gnd" || node == "GND";
}

bool is_current_source(const Component& component) {
    return component.type == ComponentType::CurrentSource ||
           component.type == ComponentType::VoltageControlledCurrentSource ||
           component.type == ComponentType::CurrentControlledCurrentSource;
}

bool is_voltage_source(const Component& component) {
    return component.type == ComponentType::VoltageSource ||
           component.type == ComponentType::VoltageControlledVoltageSource;
}

std::string component_text(const Component& component) {
    std::ostringstream out;
    out << component.name << ' ' << component.positive << ' ' << component.negative
        << ' ';
    if (component.type == ComponentType::VoltageControlledVoltageSource ||
        component.type == ComponentType::VoltageControlledCurrentSource) {
        out << component.control_positive << ' ' << component.control_negative << ' ';
    } else if (component.type == ComponentType::CurrentControlledCurrentSource) {
        out << component.control_component << ' ';
    }
    out << to_string(component.value);
    return out.str();
}

std::string terminals_text(const Component& component) {
    return component.positive + "-" + component.negative;
}

bool same_terminal_pair(const Component& lhs, const Component& rhs) {
    const auto lhs_pair = unordered_pair_key(lhs.positive, lhs.negative);
    const auto rhs_pair = unordered_pair_key(rhs.positive, rhs.negative);
    return lhs_pair.first == rhs_pair.first && lhs_pair.second == rhs_pair.second;
}

bool same_terminal_orientation(const Component& lhs, const Component& rhs) {
    return lhs.positive == rhs.positive && lhs.negative == rhs.negative;
}

bool opposite_terminal_orientation(const Component& lhs, const Component& rhs) {
    return lhs.positive == rhs.negative && lhs.negative == rhs.positive;
}

std::string join_resistor_values(const std::vector<const Component*>& resistors,
                                 const std::string& separator) {
    std::ostringstream out;
    for (std::size_t i = 0; i < resistors.size(); ++i) {
        if (i != 0) {
            out << separator;
        }
        out << resistors[i]->name << ' ' << terminals_text(*resistors[i]) << ' '
            << to_string(resistors[i]->value);
    }
    return out.str();
}

Expr parallel_value(const std::vector<const Component*>& resistors) {
    std::vector<Expr> values;
    values.reserve(resistors.size());
    for (const auto* resistor : resistors) {
        values.push_back(resistor->value);
    }
    return call("par", std::move(values));
}

void append_series_terms(std::vector<Expr>& terms, const Expr& value) {
    if (!value.is_atom() && value.op == "add") {
        for (const auto& arg : value.args) {
            append_series_terms(terms, arg);
        }
        return;
    }
    terms.push_back(value);
}

Expr series_value(const Component& first, const Component& second) {
    std::vector<Expr> terms;
    append_series_terms(terms, first.value);
    append_series_terms(terms, second.value);
    return call("add", std::move(terms));
}

std::string other_terminal(const Component& component, const std::string& node) {
    return component.positive == node ? component.negative : component.positive;
}

std::map<std::string, std::vector<std::size_t>> incident_components(
    const Circuit& circuit) {
    std::map<std::string, std::vector<std::size_t>> incident;
    for (std::size_t i = 0; i < circuit.components.size(); ++i) {
        const auto& component = circuit.components[i];
        incident[component.positive].push_back(i);
        if (component.negative != component.positive) {
            incident[component.negative].push_back(i);
        }
    }
    return incident;
}

std::set<std::string> protected_node_set(const Circuit& circuit,
                                         const std::vector<std::string>& nodes) {
    std::set<std::string> protected_nodes(nodes.begin(), nodes.end());
    protected_nodes.insert("0");
    protected_nodes.insert("gnd");
    protected_nodes.insert("GND");
    for (const auto& component : circuit.components) {
        if (component.type == ComponentType::VoltageControlledVoltageSource ||
            component.type == ComponentType::VoltageControlledCurrentSource) {
            protected_nodes.insert(component.control_positive);
            protected_nodes.insert(component.control_negative);
        }
    }
    return protected_nodes;
}

std::set<std::string> protected_component_set(
    const Circuit& circuit,
    const std::vector<std::string>& component_names) {
    std::set<std::string> protected_components(component_names.begin(),
                                               component_names.end());
    for (const auto& component : circuit.components) {
        if (component.type == ComponentType::CurrentControlledCurrentSource &&
            !component.control_component.empty()) {
            protected_components.insert(component.control_component);
        }
    }
    return protected_components;
}

std::set<std::string> explicit_component_set(
    const std::vector<std::string>& component_names) {
    return {component_names.begin(), component_names.end()};
}

bool is_protected(const std::set<std::string>& protected_nodes,
                  const std::string& node) {
    return is_ground_node(node) || protected_nodes.find(node) != protected_nodes.end();
}

bool is_protected_component(const std::set<std::string>& protected_components,
                            const Component& component) {
    return protected_components.find(component.name) != protected_components.end();
}

void add_counts(TopologyRewriteResult& total, const TopologyRewriteResult& delta) {
    total.merged_parallel_resistor_groups += delta.merged_parallel_resistor_groups;
    total.merged_parallel_current_source_groups +=
        delta.merged_parallel_current_source_groups;
    total.merged_series_resistor_groups += delta.merged_series_resistor_groups;
    total.removed_short_resistors += delta.removed_short_resistors;
    total.removed_zero_voltage_sources += delta.removed_zero_voltage_sources;
    total.removed_dangling_resistors += delta.removed_dangling_resistors;
    total.removed_current_source_series_resistors +=
        delta.removed_current_source_series_resistors;
    total.removed_voltage_source_parallel_resistors +=
        delta.removed_voltage_source_parallel_resistors;
    total.folded_self_controlled_current_source_groups +=
        delta.folded_self_controlled_current_source_groups;
    total.transformed_source_dividers += delta.transformed_source_dividers;
    total.removed_components += delta.removed_components;
    total.trace.insert(total.trace.end(), delta.trace.begin(), delta.trace.end());
}

TopologyRewriteResult remove_shorted_resistors_once(
    const Circuit& circuit,
    const std::set<std::string>& protected_components) {
    TopologyRewriteResult result;
    for (const auto& component : circuit.components) {
        if (component.type == ComponentType::Resistor &&
            !is_protected_component(protected_components, component) &&
            component.positive == component.negative) {
            result.trace.push_back("shorted-resistor: removed " +
                                   component_text(component));
            ++result.removed_short_resistors;
            ++result.removed_components;
            continue;
        }
        result.circuit.components.push_back(component);
    }
    return result;
}

void replace_node(Component& component,
                  const std::string& old_node,
                  const std::string& new_node) {
    if (component.positive == old_node) {
        component.positive = new_node;
    }
    if (component.negative == old_node) {
        component.negative = new_node;
    }
    if (component.control_positive == old_node) {
        component.control_positive = new_node;
    }
    if (component.control_negative == old_node) {
        component.control_negative = new_node;
    }
}

std::pair<std::string, std::string> zero_source_merge_nodes(
    const Component& source,
    const std::set<std::string>& protected_nodes) {
    const bool positive_protected = is_protected(protected_nodes, source.positive);
    const bool negative_protected = is_protected(protected_nodes, source.negative);

    if (positive_protected && !negative_protected) {
        return {source.positive, source.negative};
    }
    if (negative_protected && !positive_protected) {
        return {source.negative, source.positive};
    }
    if (source.positive <= source.negative) {
        return {source.positive, source.negative};
    }
    return {source.negative, source.positive};
}

TopologyRewriteResult remove_one_zero_voltage_source_once(
    const Circuit& circuit,
    const std::set<std::string>& protected_nodes,
    const std::set<std::string>& protected_components) {
    TopologyRewriteResult result;

    for (std::size_t i = 0; i < circuit.components.size(); ++i) {
        const auto& component = circuit.components[i];
        if (component.type != ComponentType::VoltageSource || !is_zero(component.value) ||
            is_protected_component(protected_components, component)) {
            continue;
        }
        if (is_protected(protected_nodes, component.positive) &&
            is_protected(protected_nodes, component.negative) &&
            component.positive != component.negative) {
            continue;
        }

        const auto [keep_node, replace_node_name] =
            zero_source_merge_nodes(component, protected_nodes);

        result.trace.push_back("zero-voltage-source: removed " +
                               component_text(component) + ", merged " +
                               replace_node_name + " into " + keep_node);

        for (std::size_t j = 0; j < circuit.components.size(); ++j) {
            if (j == i) {
                ++result.removed_zero_voltage_sources;
                ++result.removed_components;
                continue;
            }
            Component kept = circuit.components[j];
            replace_node(kept, replace_node_name, keep_node);
            result.circuit.components.push_back(std::move(kept));
        }
        return result;
    }

    result.circuit = circuit;
    return result;
}

TopologyRewriteResult remove_dangling_resistors_once(
    const Circuit& circuit,
    const std::set<std::string>& protected_nodes,
    const std::set<std::string>& protected_components) {
    TopologyRewriteResult result;
    const auto incident = incident_components(circuit);
    std::set<std::size_t> removed;

    for (std::size_t i = 0; i < circuit.components.size(); ++i) {
        const auto& component = circuit.components[i];
        if (component.type != ComponentType::Resistor) {
            continue;
        }
        if (is_protected_component(protected_components, component)) {
            continue;
        }

        auto positive = incident.find(component.positive);
        auto negative = incident.find(component.negative);
        const bool positive_leaf =
            positive != incident.end() && positive->second.size() == 1 &&
            !is_protected(protected_nodes, component.positive);
        const bool negative_leaf =
            negative != incident.end() && negative->second.size() == 1 &&
            !is_protected(protected_nodes, component.negative);

        if (positive_leaf || negative_leaf) {
            removed.insert(i);
        }
    }

    for (std::size_t i = 0; i < circuit.components.size(); ++i) {
        if (removed.find(i) != removed.end()) {
            result.trace.push_back("dangling-resistor: removed " +
                                   component_text(circuit.components[i]));
            ++result.removed_dangling_resistors;
            ++result.removed_components;
            continue;
        }
        result.circuit.components.push_back(circuit.components[i]);
    }

    return result;
}

TopologyRewriteResult merge_parallel_resistors_once(const Circuit& circuit,
                                                    int first_replacement_id,
                                                    const std::set<std::string>&
                                                        protected_components) {
    std::map<NodePair, std::vector<std::size_t>> resistor_groups;
    for (std::size_t i = 0; i < circuit.components.size(); ++i) {
        const auto& component = circuit.components[i];
        if (component.type == ComponentType::Resistor &&
            !is_protected_component(protected_components, component)) {
            resistor_groups[unordered_pair_key(component.positive, component.negative)]
                .push_back(i);
        }
    }

    std::map<std::size_t, Component> replacements;
    std::set<std::size_t> removed;
    int replacement_id = first_replacement_id;
    TopologyRewriteResult result;

    for (const auto& [nodes, indices] : resistor_groups) {
        if (indices.size() < 2) {
            continue;
        }

        std::vector<const Component*> group;
        group.reserve(indices.size());
        for (std::size_t index : indices) {
            group.push_back(&circuit.components[index]);
        }

        Component merged = *group.front();
        merged.name = "Rpar" + std::to_string(replacement_id++);
        merged.value = parallel_value(group);
        std::ostringstream trace;
        trace << "parallel-resistors: " << join_resistor_values(group, " || ")
              << " -> " << component_text(merged);
        replacements[indices.front()] = merged;
        replacements[indices.front()].name = merged.name;
        replacements[indices.front()].value = merged.value;
        result.trace.push_back(trace.str());

        for (std::size_t i = 1; i < indices.size(); ++i) {
            removed.insert(indices[i]);
        }
    }

    result.merged_parallel_resistor_groups = static_cast<int>(replacements.size());
    result.removed_components = static_cast<int>(removed.size());

    for (std::size_t i = 0; i < circuit.components.size(); ++i) {
        auto replacement = replacements.find(i);
        if (replacement != replacements.end()) {
            result.circuit.components.push_back(replacement->second);
            continue;
        }
        if (removed.find(i) == removed.end()) {
            result.circuit.components.push_back(circuit.components[i]);
        }
    }

    return result;
}

TopologyRewriteResult merge_parallel_current_sources_once(
    const Circuit& circuit,
    int first_replacement_id,
    const std::set<std::string>& protected_components) {
    std::map<NodePair, std::vector<std::size_t>> source_groups;
    for (std::size_t i = 0; i < circuit.components.size(); ++i) {
        const auto& component = circuit.components[i];
        if (component.type == ComponentType::CurrentSource &&
            !is_protected_component(protected_components, component)) {
            source_groups[unordered_pair_key(component.positive, component.negative)]
                .push_back(i);
        }
    }

    std::map<std::size_t, Component> replacements;
    std::set<std::size_t> removed;
    int replacement_id = first_replacement_id;
    TopologyRewriteResult result;

    for (const auto& [nodes, indices] : source_groups) {
        if (indices.size() < 2) {
            continue;
        }

        const auto& reference = circuit.components[indices.front()];
        Expr value = atom("0");
        std::ostringstream trace;
        trace << "parallel-current-sources: ";
        for (std::size_t group_index = 0; group_index < indices.size();
             ++group_index) {
            const auto& source = circuit.components[indices[group_index]];
            if (group_index != 0) {
                trace << " || ";
            }
            trace << component_text(source);

            if (source.positive == reference.positive &&
                source.negative == reference.negative) {
                value = make_add(std::move(value), source.value);
            } else {
                value = make_sub(std::move(value), source.value);
            }
        }

        Component merged = reference;
        merged.name = "Ipar" + std::to_string(replacement_id++);
        merged.value = std::move(value);
        trace << " -> " << component_text(merged);
        replacements[indices.front()] = merged;
        result.trace.push_back(trace.str());

        for (std::size_t i = 1; i < indices.size(); ++i) {
            removed.insert(indices[i]);
        }
    }

    result.merged_parallel_current_source_groups =
        static_cast<int>(replacements.size());
    result.removed_components = static_cast<int>(removed.size());

    for (std::size_t i = 0; i < circuit.components.size(); ++i) {
        auto replacement = replacements.find(i);
        if (replacement != replacements.end()) {
            result.circuit.components.push_back(replacement->second);
            continue;
        }
        if (removed.find(i) == removed.end()) {
            result.circuit.components.push_back(circuit.components[i]);
        }
    }

    return result;
}

TopologyRewriteResult fold_self_controlled_current_sources_once(
    const Circuit& circuit,
    const std::set<std::string>& explicit_protected_components) {
    std::map<std::string, std::size_t> resistor_indices;
    std::map<std::string, std::vector<std::size_t>> controllers;
    for (std::size_t i = 0; i < circuit.components.size(); ++i) {
        const auto& component = circuit.components[i];
        if (component.type == ComponentType::Resistor) {
            resistor_indices[component.name] = i;
        } else if (component.type == ComponentType::CurrentControlledCurrentSource) {
            controllers[component.control_component].push_back(i);
        }
    }

    std::map<std::size_t, Component> replacements;
    std::set<std::size_t> removed;
    int folded_groups = 0;
    TopologyRewriteResult result;

    for (const auto& [resistor_name, source_indices] : controllers) {
        const auto resistor_found = resistor_indices.find(resistor_name);
        if (resistor_found == resistor_indices.end()) {
            continue;
        }

        const std::size_t resistor_index = resistor_found->second;
        const auto& resistor = circuit.components[resistor_index];
        if (is_protected_component(explicit_protected_components, resistor)) {
            continue;
        }

        Expr conductance_scale = atom("1");
        bool foldable = true;
        std::vector<const Component*> folded_sources;
        folded_sources.reserve(source_indices.size());

        for (std::size_t source_index : source_indices) {
            const auto& source = circuit.components[source_index];
            if (is_protected_component(explicit_protected_components, source) ||
                !same_terminal_pair(source, resistor)) {
                foldable = false;
                break;
            }

            if (same_terminal_orientation(source, resistor)) {
                conductance_scale =
                    make_add(std::move(conductance_scale), source.value);
            } else if (opposite_terminal_orientation(source, resistor)) {
                conductance_scale =
                    make_sub(std::move(conductance_scale), source.value);
            } else {
                foldable = false;
                break;
            }
            folded_sources.push_back(&source);
        }

        if (!foldable || folded_sources.empty()) {
            continue;
        }

        std::ostringstream trace;
        trace << "self-controlled-current-source: " << component_text(resistor)
              << " with ";
        for (std::size_t i = 0; i < folded_sources.size(); ++i) {
            if (i != 0) {
                trace << " || ";
            }
            trace << component_text(*folded_sources[i]);
        }

        if (is_zero(conductance_scale)) {
            trace << " -> open";
            removed.insert(resistor_index);
        } else {
            Component merged = resistor;
            merged.value = make_div(resistor.value, std::move(conductance_scale));
            trace << " -> " << component_text(merged);
            replacements[resistor_index] = std::move(merged);
        }

        for (std::size_t source_index : source_indices) {
            removed.insert(source_index);
        }
        result.trace.push_back(trace.str());
        ++folded_groups;
    }

    result.folded_self_controlled_current_source_groups = folded_groups;
    result.removed_components = static_cast<int>(removed.size());

    for (std::size_t i = 0; i < circuit.components.size(); ++i) {
        auto replacement = replacements.find(i);
        if (replacement != replacements.end()) {
            result.circuit.components.push_back(replacement->second);
            continue;
        }
        if (removed.find(i) == removed.end()) {
            result.circuit.components.push_back(circuit.components[i]);
        }
    }

    return result;
}

std::optional<std::string> find_series_node(
    const Circuit& circuit,
    const std::set<std::string>& protected_nodes,
    const std::set<std::string>& protected_components) {
    const auto incident = incident_components(circuit);
    for (const auto& [node, indices] : incident) {
        if (is_protected(protected_nodes, node) || indices.size() != 2) {
            continue;
        }
        const auto& first = circuit.components[indices[0]];
        const auto& second = circuit.components[indices[1]];
        if (first.type == ComponentType::Resistor &&
            second.type == ComponentType::Resistor &&
            !is_protected_component(protected_components, first) &&
            !is_protected_component(protected_components, second)) {
            return node;
        }
    }
    return std::nullopt;
}

TopologyRewriteResult merge_one_series_resistor_pair(
    const Circuit& circuit,
    const std::set<std::string>& protected_nodes,
    const std::set<std::string>& protected_components,
    int replacement_id = 1) {
    TopologyRewriteResult result;
    const auto maybe_node = find_series_node(circuit, protected_nodes,
                                             protected_components);
    if (!maybe_node.has_value()) {
        result.circuit = circuit;
        return result;
    }

    const std::string node = *maybe_node;
    const auto incident = incident_components(circuit);
    const auto& indices = incident.at(node);
    const std::size_t first_index = indices[0];
    const std::size_t second_index = indices[1];
    const auto& first = circuit.components[first_index];
    const auto& second = circuit.components[second_index];

    Component merged = first;
    merged.name = "Rser" + std::to_string(replacement_id);
    merged.positive = other_terminal(first, node);
    merged.negative = other_terminal(second, node);
    merged.value = series_value(first, second);

    result.trace.push_back("series-resistors: " + component_text(first) + " + " +
                           component_text(second) + " through " + node + " -> " +
                           component_text(merged));

    for (std::size_t i = 0; i < circuit.components.size(); ++i) {
        if (i == first_index) {
            result.circuit.components.push_back(merged);
        } else if (i == second_index) {
            ++result.removed_components;
        } else {
            result.circuit.components.push_back(circuit.components[i]);
        }
    }
    result.merged_series_resistor_groups = 1;
    return result;
}

TopologyRewriteResult remove_one_resistor_in_series_with_current_source(
    const Circuit& circuit,
    const std::set<std::string>& protected_nodes,
    const std::set<std::string>& protected_components) {
    TopologyRewriteResult result;
    const auto incident = incident_components(circuit);

    for (const auto& [node, indices] : incident) {
        if (is_protected(protected_nodes, node) || indices.size() != 2) {
            continue;
        }

        const auto& first = circuit.components[indices[0]];
        const auto& second = circuit.components[indices[1]];
        const bool first_resistor = first.type == ComponentType::Resistor;
        const bool second_resistor = second.type == ComponentType::Resistor;
        const bool first_current_source = is_current_source(first);
        const bool second_current_source = is_current_source(second);
        if (!((first_resistor && second_current_source) ||
              (second_resistor && first_current_source))) {
            continue;
        }

        const std::size_t resistor_index = first_resistor ? indices[0] : indices[1];
        const std::size_t source_index = first_resistor ? indices[1] : indices[0];
        const auto& resistor = circuit.components[resistor_index];
        const auto& source = circuit.components[source_index];
        if (is_protected_component(protected_components, resistor) ||
            is_protected_component(protected_components, source)) {
            continue;
        }

        Component moved_source = source;
        const std::string external_node = other_terminal(resistor, node);
        if (moved_source.positive == node) {
            moved_source.positive = external_node;
        } else {
            moved_source.negative = external_node;
        }

        result.trace.push_back("current-source-series-resistor: removed " +
                               component_text(resistor) + ", reconnected " +
                               component_text(source) + " -> " +
                               component_text(moved_source));

        for (std::size_t i = 0; i < circuit.components.size(); ++i) {
            if (i == source_index) {
                result.circuit.components.push_back(moved_source);
            } else if (i == resistor_index) {
                ++result.removed_components;
            } else {
                result.circuit.components.push_back(circuit.components[i]);
            }
        }
        result.removed_current_source_series_resistors = 1;
        return result;
    }

    result.circuit = circuit;
    return result;
}

TopologyRewriteResult remove_resistors_parallel_with_voltage_sources_once(
    const Circuit& circuit,
    const std::set<std::string>& protected_components) {
    std::set<NodePair> voltage_source_pairs;
    std::set<NodePair> blocked_pairs;
    for (const auto& component : circuit.components) {
        if (!is_voltage_source(component)) {
            continue;
        }

        const auto pair = unordered_pair_key(component.positive, component.negative);
        if (is_protected_component(protected_components, component)) {
            blocked_pairs.insert(pair);
        } else {
            voltage_source_pairs.insert(pair);
        }
    }

    TopologyRewriteResult result;
    for (const auto& component : circuit.components) {
        const auto pair = unordered_pair_key(component.positive, component.negative);
        if (component.type == ComponentType::Resistor &&
            !is_protected_component(protected_components, component) &&
            voltage_source_pairs.find(pair) != voltage_source_pairs.end() &&
            blocked_pairs.find(pair) == blocked_pairs.end()) {
            result.trace.push_back(
                "voltage-source-parallel-resistor: removed " +
                component_text(component) + " across ideal voltage-source terminals " +
                pair.first + "-" + pair.second);
            ++result.removed_voltage_source_parallel_resistors;
            ++result.removed_components;
            continue;
        }
        result.circuit.components.push_back(component);
    }
    return result;
}

void append_parallel_terms(std::vector<Expr>& terms, const Expr& value) {
    if (!value.is_atom() && value.op == "par") {
        for (const auto& arg : value.args) {
            append_parallel_terms(terms, arg);
        }
        return;
    }
    terms.push_back(value);
}

// Source transformation. A voltage source in series with a resistor, loaded
// by a resistor back to the source's other terminal,
//
//     inner --Rseries-- tap            inner --(Rseries || Rshunt)-- tap
//       |                |               |
//       V              Rshunt   ==>      V * Rshunt / (Rseries + Rshunt)
//       |                |               |
//     common ---------- common         common
//
// is its Thevenin equivalent as seen from tap and common. The rest of the
// circuit cannot tell the difference, and the tap usually becomes a plain
// series node afterwards, so a ladder reduces stage by stage into a nested
// divider instead of being solved as one large system.
//
// The inner node must carry nothing but the source and the series resistor,
// and like the tap it must not be observed: its voltage changes meaning.
TopologyRewriteResult transform_one_source_divider(
    const Circuit& circuit,
    const std::set<std::string>& protected_nodes,
    const std::set<std::string>& protected_components,
    int replacement_id) {
    TopologyRewriteResult result;
    const auto incident = incident_components(circuit);

    for (std::size_t source_index = 0; source_index < circuit.components.size();
         ++source_index) {
        const auto& source = circuit.components[source_index];
        if (source.type != ComponentType::VoltageSource ||
            is_protected_component(protected_components, source)) {
            continue;
        }
        for (const bool inner_is_positive : {true, false}) {
            const std::string& inner = inner_is_positive ? source.positive : source.negative;
            const std::string& common = inner_is_positive ? source.negative : source.positive;
            if (inner == common || is_protected(protected_nodes, inner)) {
                continue;
            }
            const auto& at_inner = incident.at(inner);
            if (at_inner.size() != 2) {
                continue;
            }
            const std::size_t series_index =
                at_inner[0] == source_index ? at_inner[1] : at_inner[0];
            const auto& series = circuit.components[series_index];
            if (series.type != ComponentType::Resistor ||
                is_protected_component(protected_components, series)) {
                continue;
            }
            const std::string tap = other_terminal(series, inner);
            if (tap == inner || tap == common || is_protected(protected_nodes, tap)) {
                continue;
            }

            for (const std::size_t shunt_index : incident.at(tap)) {
                const auto& shunt = circuit.components[shunt_index];
                if (shunt_index == series_index || shunt.type != ComponentType::Resistor ||
                    is_protected_component(protected_components, shunt) ||
                    other_terminal(shunt, tap) != common) {
                    continue;
                }

                Component thevenin_source = source;
                thevenin_source.name = "Vth" + std::to_string(replacement_id);
                thevenin_source.value =
                    call("vdiv", {source.value, series.value, shunt.value});
                Component thevenin_resistor = series;
                thevenin_resistor.name = "Rth" + std::to_string(replacement_id);
                std::vector<Expr> parallel;
                append_parallel_terms(parallel, series.value);
                append_parallel_terms(parallel, shunt.value);
                thevenin_resistor.value = call("par", std::move(parallel));

                result.trace.push_back(
                    "source-divider: " + component_text(source) + " through " +
                    component_text(series) + " over " + component_text(shunt) + " -> " +
                    component_text(thevenin_source) + " + " +
                    component_text(thevenin_resistor));
                for (std::size_t i = 0; i < circuit.components.size(); ++i) {
                    if (i == source_index) {
                        result.circuit.components.push_back(thevenin_source);
                    } else if (i == series_index) {
                        result.circuit.components.push_back(thevenin_resistor);
                    } else if (i != shunt_index) {
                        result.circuit.components.push_back(circuit.components[i]);
                    }
                }
                result.transformed_source_dividers = 1;
                result.removed_components = 1;
                return result;
            }
        }
    }

    result.circuit = circuit;
    return result;
}

} // namespace

TopologyRewriteResult rewrite_parallel_resistors(const Circuit& circuit) {
    return merge_parallel_resistors_once(circuit, 1, {});
}

TopologyRewriteResult rewrite_topology(
    const Circuit& circuit,
    const std::vector<std::string>& protected_nodes,
    const std::vector<std::string>& protected_components) {
    TopologyRewriteResult total;
    total.circuit = circuit;
    const auto protected_node_names = protected_node_set(circuit, protected_nodes);
    const auto explicit_component_names =
        explicit_component_set(protected_components);
    auto protected_component_names = [&]() {
        return protected_component_set(total.circuit, protected_components);
    };

    for (int iteration = 0; iteration < 64; ++iteration) {
        bool changed = false;

        auto shorted =
            remove_shorted_resistors_once(total.circuit,
                                          protected_component_names());
        if (shorted.removed_components > 0) {
            changed = true;
            total.circuit = std::move(shorted.circuit);
            add_counts(total, shorted);
        }

        auto zero_voltage = remove_one_zero_voltage_source_once(
            total.circuit,
            protected_node_names,
            protected_component_names());
        if (zero_voltage.removed_components > 0) {
            changed = true;
            total.circuit = std::move(zero_voltage.circuit);
            add_counts(total, zero_voltage);
        }

        auto voltage_parallel = remove_resistors_parallel_with_voltage_sources_once(
            total.circuit,
            protected_component_names());
        if (voltage_parallel.removed_components > 0) {
            changed = true;
            total.circuit = std::move(voltage_parallel.circuit);
            add_counts(total, voltage_parallel);
        }

        auto current_series = remove_one_resistor_in_series_with_current_source(
            total.circuit,
            protected_node_names,
            protected_component_names());
        if (current_series.removed_components > 0) {
            changed = true;
            total.circuit = std::move(current_series.circuit);
            add_counts(total, current_series);
        }

        auto self_controlled_current =
            fold_self_controlled_current_sources_once(total.circuit,
                                                      explicit_component_names);
        if (self_controlled_current.folded_self_controlled_current_source_groups >
            0) {
            changed = true;
            total.circuit = std::move(self_controlled_current.circuit);
            add_counts(total, self_controlled_current);
        }

        auto dangling = remove_dangling_resistors_once(total.circuit,
                                                       protected_node_names,
                                                       protected_component_names());
        if (dangling.removed_components > 0) {
            changed = true;
            total.circuit = std::move(dangling.circuit);
            add_counts(total, dangling);
        }

        auto series = merge_one_series_resistor_pair(
            total.circuit,
            protected_node_names,
            protected_component_names(),
            total.merged_series_resistor_groups + 1);
        if (series.merged_series_resistor_groups > 0) {
            changed = true;
            total.circuit = std::move(series.circuit);
            add_counts(total, series);
        }

        auto parallel = merge_parallel_resistors_once(
            total.circuit,
            total.merged_parallel_resistor_groups + 1,
            protected_component_names());
        if (parallel.merged_parallel_resistor_groups > 0) {
            changed = true;
            total.circuit = std::move(parallel.circuit);
            add_counts(total, parallel);
        }

        auto current_parallel = merge_parallel_current_sources_once(
            total.circuit,
            total.merged_parallel_current_source_groups + 1,
            protected_component_names());
        if (current_parallel.merged_parallel_current_source_groups > 0) {
            changed = true;
            total.circuit = std::move(current_parallel.circuit);
            add_counts(total, current_parallel);
        }

        auto source_divider = transform_one_source_divider(
            total.circuit,
            protected_node_names,
            protected_component_names(),
            total.transformed_source_dividers + 1);
        if (source_divider.transformed_source_dividers > 0) {
            changed = true;
            total.circuit = std::move(source_divider.circuit);
            add_counts(total, source_divider);
        }

        if (!changed) {
            total.iterations = iteration + 1;
            break;
        }
    }

    if (total.iterations == 0) {
        total.iterations = 64;
    }

    // The rules rebuild the component list; constraints are about the
    // circuit's observables and carry over unchanged.
    total.circuit.constraints = circuit.constraints;
    total.circuit.declarations = circuit.declarations;
    return total;
}

} // namespace analog
