#include "centaur/dimension.h"

#include <algorithm>
#include <set>
#include <utility>

namespace analog {

Dimension operator*(const Dimension& lhs, const Dimension& rhs) {
    return Dimension{lhs.voltage + rhs.voltage, lhs.current + rhs.current,
                     lhs.time + rhs.time};
}

Dimension operator/(const Dimension& lhs, const Dimension& rhs) {
    return Dimension{lhs.voltage - rhs.voltage, lhs.current - rhs.current,
                     lhs.time - rhs.time};
}

Dimension Dimension::power(const Rational& exponent) const {
    return Dimension{voltage * exponent, current * exponent, time * exponent};
}

namespace dimensions {

Dimension dimensionless() {
    return Dimension{};
}
Dimension voltage() {
    return Dimension{Rational(1), Rational(0), Rational(0)};
}
Dimension current() {
    return Dimension{Rational(0), Rational(1), Rational(0)};
}
Dimension resistance() {
    return voltage() / current();
}
Dimension conductance() {
    return current() / voltage();
}
Dimension power() {
    return voltage() * current();
}
Dimension time() {
    return Dimension{Rational(0), Rational(0), Rational(1)};
}
Dimension frequency() {
    return dimensionless() / time();
}
Dimension capacitance() {
    return current() * time() / voltage();
}
Dimension inductance() {
    return voltage() * time() / current();
}
Dimension charge() {
    return current() * time();
}
Dimension energy() {
    return power() * time();
}

} // namespace dimensions

namespace {

struct Named {
    const char* name;
    const char* unit;
    Dimension dimension;
};

const std::vector<Named>& named_dimensions() {
    static const std::vector<Named> table = {
        {"dimensionless", "", dimensions::dimensionless()},
        {"voltage", "V", dimensions::voltage()},
        {"current", "A", dimensions::current()},
        {"resistance", "ohm", dimensions::resistance()},
        {"conductance", "S", dimensions::conductance()},
        {"power", "W", dimensions::power()},
        {"time", "s", dimensions::time()},
        {"frequency", "Hz", dimensions::frequency()},
        {"capacitance", "F", dimensions::capacitance()},
        {"inductance", "H", dimensions::inductance()},
        {"charge", "C", dimensions::charge()},
        {"energy", "J", dimensions::energy()},
    };
    return table;
}

// "voltage^2 current^-1" style, with the given base names.
std::string exponent_form(const Dimension& dimension,
                          const char* voltage,
                          const char* current,
                          const char* time) {
    std::string text;
    const auto append = [&](const char* base, const Rational& exponent) {
        if (exponent.is_zero()) {
            return;
        }
        text += (text.empty() ? "" : " ") + std::string(base);
        if (exponent != Rational(1)) {
            text += "^" + exponent.to_string();
        }
    };
    append(voltage, dimension.voltage);
    append(current, dimension.current);
    append(time, dimension.time);
    return text;
}

// "a resistance", "an inductance", "dimensionless", or
// "a quantity of dimension voltage^2" for one without a name.
std::string with_article(const Dimension& dimension) {
    const std::string name = to_string(dimension);
    if (dimension.is_dimensionless()) {
        return name;
    }
    if (name.find('^') != std::string::npos || name.find(' ') != std::string::npos) {
        return "a quantity of dimension " + name;
    }
    const bool vowel = std::string("aeiou").find(name.front()) != std::string::npos;
    return (vowel ? "an " : "a ") + name;
}

bool is_relation(const std::string& op) {
    return op == "eq" || op == "lt" || op == "le" || op == "gt" || op == "ge" ||
           op == "<" || op == "<=" || op == ">" || op == ">=";
}

void collect_symbols(const Expr& expr, std::set<std::string>& symbols) {
    if (expr.is_atom()) {
        Rational value;
        if (!numeric_value(expr, value)) {
            symbols.insert(expr.op);
        }
        return;
    }
    // The arguments of an observable are node and component names.
    if (expr.op == "current" || expr.op == "voltage" || expr.op == "power" ||
        expr.op == "rth") {
        return;
    }
    for (const auto& arg : expr.args) {
        collect_symbols(arg, symbols);
    }
}

} // namespace

std::string to_string(const Dimension& dimension) {
    for (const auto& named : named_dimensions()) {
        if (named.dimension == dimension) {
            return named.name;
        }
    }
    return exponent_form(dimension, "voltage", "current", "time");
}

std::string unit_symbol(const Dimension& dimension) {
    for (const auto& named : named_dimensions()) {
        if (named.dimension == dimension) {
            return named.unit;
        }
    }
    return exponent_form(dimension, "V", "A", "s");
}

std::optional<Dimension> parse_dimension(const std::string& name) {
    if (name == "gain" || name == "number") {
        return dimensions::dimensionless();
    }
    for (const auto& named : named_dimensions()) {
        if (name == named.name) {
            return named.dimension;
        }
    }
    return std::nullopt;
}

// ------------------------------------------------------------- analysis

DimensionAnalysis::Form DimensionAnalysis::unknown(const std::string& name) {
    if (std::find(symbols_.begin(), symbols_.end(), name) == symbols_.end()) {
        symbols_.push_back(name);
    }
    Form form;
    form.terms[name] = Rational(1);
    return form;
}

DimensionAnalysis::Form DimensionAnalysis::literal() {
    // '#' cannot start a symbol that comes from a netlist value.
    literals_.push_back("#" + std::to_string(literals_.size() + 1));
    Form form;
    form.terms[literals_.back()] = Rational(1);
    return form;
}

namespace {

template <class Form>
Form combine(Form lhs, const Form& rhs, const Rational& factor) {
    for (const auto& [name, coefficient] : rhs.terms) {
        Rational& slot = lhs.terms[name];
        slot = slot + coefficient * factor;
        if (slot.is_zero()) {
            lhs.terms.erase(name);
        }
    }
    lhs.constant = lhs.constant * rhs.constant.power(factor);
    return lhs;
}

template <class Form>
Form scaled(const Form& form, const Rational& factor) {
    return combine(Form{}, form, factor);
}

} // namespace

DimensionAnalysis::Form DimensionAnalysis::resolve(Form form) const {
    Form result;
    result.constant = form.constant;
    for (const auto& [name, coefficient] : form.terms) {
        const auto found = bound_.find(name);
        if (found == bound_.end()) {
            Form single;
            single.terms[name] = Rational(1);
            result = combine(std::move(result), single, coefficient);
        } else {
            // Bound forms are kept fully resolved.
            result = combine(std::move(result), found->second, coefficient);
        }
    }
    return result;
}

bool DimensionAnalysis::try_bind(const Form& difference) {
    // difference == 0. Solve for a literal when there is one, so that
    // symbols stay free for later, more informative constraints.
    if (difference.terms.empty()) {
        return difference.constant.is_dimensionless();
    }
    auto chosen = difference.terms.begin();
    for (auto it = difference.terms.begin(); it != difference.terms.end(); ++it) {
        if (it->first.front() == '#') {
            chosen = it;
            break;
        }
    }
    const std::string name = chosen->first;
    const Rational coefficient = chosen->second;
    Form rest = difference;
    rest.terms.erase(name);
    const Form solved = scaled(rest, Rational(-1) / coefficient);

    for (auto& [bound_name, form] : bound_) {
        const auto found = form.terms.find(name);
        if (found != form.terms.end()) {
            const Rational factor = found->second;
            form.terms.erase(found);
            form = combine(std::move(form), solved, factor);
        }
    }
    bound_[name] = solved;
    return true;
}

std::optional<Dimension> DimensionAnalysis::determined(const Form& form) const {
    const Form resolved = resolve(form);
    if (!resolved.terms.empty()) {
        return std::nullopt;
    }
    return resolved.constant;
}

std::string DimensionAnalysis::describe(const Form& form) const {
    const auto dimension = determined(form);
    return dimension.has_value() ? with_article(*dimension)
                                 : std::string("an undetermined dimension");
}

// One line per symbol of `expr` whose dimension is known, saying why.
std::string DimensionAnalysis::explain(const Expr& expr) const {
    std::set<std::string> names;
    collect_symbols(expr, names);
    std::string text;
    for (const auto& name : names) {
        Form form;
        form.terms[name] = Rational(1);
        const auto dimension = determined(form);
        if (!dimension.has_value()) {
            continue;
        }
        text += "\n  " + name + " is " + with_article(*dimension);
        const auto reason = reasons_.find(name);
        if (reason != reasons_.end()) {
            text += " (" + reason->second + ")";
        }
    }
    return text;
}

void DimensionAnalysis::note_reasons(const std::string& context) {
    for (const auto& name : symbols_) {
        if (reasons_.count(name) != 0) {
            continue;
        }
        Form form;
        form.terms[name] = Rational(1);
        if (determined(form).has_value()) {
            reasons_[name] = context;
        }
    }
}

void DimensionAnalysis::equate(const Form& lhs,
                               const Form& rhs,
                               const std::string& context,
                               const Expr* subject) {
    const Form difference = resolve(combine(lhs, rhs, Rational(-1)));
    if (!try_bind(difference)) {
        std::string message = "dimension mismatch in " + context + ": ";
        if (subject != nullptr) {
            message += to_string(*subject) + " combines ";
        }
        message += describe(lhs) + " with " + describe(rhs);
        if (subject != nullptr) {
            message += explain(*subject);
        }
        throw DimensionError(message);
    }
    note_reasons(context);
}

DimensionAnalysis::Form DimensionAnalysis::infer(const Expr& expr,
                                                 const std::string& context) {
    if (expr.is_atom()) {
        Rational value;
        return numeric_value(expr, value) ? literal() : unknown(expr.op);
    }

    const std::string& op = expr.op;
    const std::size_t arity = expr.args.size();
    Form known;
    if (op == "current") {
        known.constant = dimensions::current();
        return known;
    }
    if (op == "voltage") {
        known.constant = dimensions::voltage();
        return known;
    }
    if (op == "power") {
        known.constant = dimensions::power();
        return known;
    }
    if (op == "rth") {
        known.constant = dimensions::resistance();
        return known;
    }

    if (op == "add" || op == "ser" || op == "par" || (op == "sub" && arity == 2)) {
        // Terms of a sum, and impedances in parallel, share one dimension.
        const Form first = infer(expr.args[0], context);
        for (std::size_t i = 1; i < arity; ++i) {
            equate(first, infer(expr.args[i], context), context, &expr);
        }
        return first;
    }
    if (op == "mul") {
        Form total;
        for (const auto& arg : expr.args) {
            total = combine(std::move(total), infer(arg, context), Rational(1));
        }
        return total;
    }
    if (op == "div" && arity == 2) {
        return combine(infer(expr.args[0], context), infer(expr.args[1], context),
                       Rational(-1));
    }
    if (op == "neg" && arity == 1) {
        return infer(expr.args[0], context);
    }
    if (op == "inv" && arity == 1) {
        return scaled(infer(expr.args[0], context), Rational(-1));
    }
    if (op == "sqrt" && arity == 1) {
        return scaled(infer(expr.args[0], context), Rational(BigInt(1), BigInt(2)));
    }
    if (op == "vdiv" && arity == 3) {
        // input * bottom / (top + bottom): top and bottom alike.
        const Form input = infer(expr.args[0], context);
        equate(infer(expr.args[1], context), infer(expr.args[2], context), context, &expr);
        return input;
    }
    if (is_relation(op) && arity == 2) {
        equate(infer(expr.args[0], context), infer(expr.args[1], context), context, &expr);
        return known; // a truth value: dimensionless
    }

    // An operator this analysis does not know: check inside its arguments,
    // and give the result an unknown of its own.
    for (const auto& arg : expr.args) {
        infer(arg, context);
    }
    // Not recorded as a literal: it must not default to a plain number.
    known.terms["#result" + std::to_string(++opaque_results_)] = Rational(1);
    return known;
}

void DimensionAnalysis::declare(const std::string& symbol,
                                const Dimension& dimension,
                                const std::string& context) {
    const Form form = unknown(symbol);
    const auto found = determined(form);
    if (found.has_value() && *found != dimension) {
        std::string message = "dimension mismatch in " + context + ": " + symbol +
                              " is declared " + with_article(dimension) + " but is " +
                              with_article(*found);
        const auto reason = reasons_.find(symbol);
        if (reason != reasons_.end()) {
            message += " (" + reason->second + ")";
        }
        throw DimensionError(message);
    }
    Form required;
    required.constant = dimension;
    equate(form, required, context, nullptr);
}

void DimensionAnalysis::require(const Expr& expr,
                                const Dimension& dimension,
                                const std::string& context) {
    // A use that fails must not leave half of its constraints behind.
    const DimensionAnalysis before = *this;
    try {
        require_unguarded(expr, dimension, context);
    } catch (...) {
        *this = before;
        throw;
    }
}

void DimensionAnalysis::require_unguarded(const Expr& expr,
                                          const Dimension& dimension,
                                          const std::string& context) {
    const Form form = infer(expr, context);
    const auto found = determined(form);
    if (found.has_value() && *found != dimension) {
        throw DimensionError("dimension mismatch in " + context + ": it must be " +
                             with_article(dimension) + ", but " + to_string(expr) +
                             " is " + with_article(*found) + explain(expr));
    }
    Form required;
    required.constant = dimension;
    equate(form, required, context, &expr);
}

void DimensionAnalysis::check(const Expr& expr, const std::string& context) {
    const DimensionAnalysis before = *this;
    try {
        infer(expr, context);
    } catch (...) {
        *this = before;
        throw;
    }
}

std::vector<std::string> DimensionAnalysis::symbols() const {
    std::vector<std::string> sorted = symbols_;
    std::sort(sorted.begin(), sorted.end());
    return sorted;
}

// A copy in which every literal that the constraints leave free is a plain
// number. Oldest first; one that cannot be dimensionless any more stays.
DimensionAnalysis DimensionAnalysis::with_literal_defaults() const {
    DimensionAnalysis copy = *this;
    for (const auto& name : literals_) {
        Form form;
        form.terms[name] = Rational(1);
        copy.try_bind(copy.resolve(form));
    }
    return copy;
}

std::optional<Dimension> DimensionAnalysis::dimension_of(const std::string& symbol,
                                                        Numbers numbers) const {
    if (std::find(symbols_.begin(), symbols_.end(), symbol) == symbols_.end()) {
        return std::nullopt;
    }
    Form form;
    form.terms[symbol] = Rational(1);
    return numbers == Numbers::Plain ? with_literal_defaults().determined(form)
                                     : determined(form);
}

std::optional<Dimension> DimensionAnalysis::dimension_of(const Expr& expr,
                                                        Numbers numbers) const {
    DimensionAnalysis copy = *this;
    try {
        const Form form = copy.infer(expr, "expression");
        return numbers == Numbers::Plain ? copy.with_literal_defaults().determined(form)
                                         : copy.determined(form);
    } catch (const DimensionError&) {
        return std::nullopt;
    }
}

} // namespace analog
