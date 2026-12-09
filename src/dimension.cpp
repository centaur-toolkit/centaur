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

namespace {

// Internal unknowns are named like calls, which no atom can be.
const char kNumberPrefix[] = "(number ";
const char kResultPrefix[] = "(result ";

bool is_internal(const std::string& name) {
    return name.front() == '(';
}

} // namespace

DimensionAnalysis::Form DimensionAnalysis::Form::of(const std::string& unknown) {
    Form form;
    form.terms[unknown] = Rational(1);
    return form;
}

DimensionAnalysis::Form DimensionAnalysis::Form::of(const Dimension& dimension) {
    Form form;
    form.constant = dimension;
    return form;
}

void DimensionAnalysis::Form::combine(const Form& other, const Rational& factor) {
    for (const auto& [name, coefficient] : other.terms) {
        Rational& slot = terms[name];
        slot = slot + coefficient * factor;
        if (slot.is_zero()) {
            terms.erase(name);
        }
    }
    constant = constant * other.constant.power(factor);
}

DimensionAnalysis::Form DimensionAnalysis::Form::power(const Rational& factor) const {
    Form result;
    result.combine(*this, factor);
    return result;
}

DimensionAnalysis::Mark DimensionAnalysis::mark() const {
    return Mark{steps_.size(), numbers_.size(), results_};
}

void DimensionAnalysis::undo_to(const Mark& mark) {
    while (steps_.size() > mark.steps) {
        const Step& step = steps_.back();
        switch (step.kind) {
        case Step::Kind::Bound:
            bound_.erase(step.name);
            break;
        case Step::Kind::Symbol:
            symbols_.erase(step.name);
            break;
        case Step::Kind::Reason:
            reasons_.erase(step.name);
            break;
        }
        steps_.pop_back();
    }
    numbers_.resize(mark.numbers);
    results_ = mark.results;
}

// Runs a use of the analysis so that it either takes effect completely or,
// if it throws, not at all.
template <class Action>
void DimensionAnalysis::guarded(Action&& action) {
    plain_.reset();
    const Mark start = mark();
    try {
        action();
    } catch (...) {
        undo_to(start);
        throw;
    }
    steps_.clear();
}

DimensionAnalysis::Form DimensionAnalysis::symbol(const std::string& name) {
    if (symbols_.insert(name).second) {
        steps_.push_back(Step{Step::Kind::Symbol, name});
    }
    return Form::of(name);
}

DimensionAnalysis::Form DimensionAnalysis::number() {
    numbers_.push_back(kNumberPrefix + std::to_string(numbers_.size() + 1) + ")");
    return Form::of(numbers_.back());
}

DimensionAnalysis::Form DimensionAnalysis::resolve(const Form& form) const {
    Form result = Form::of(form.constant);
    for (const auto& [name, coefficient] : form.terms) {
        const auto found = bound_.find(name);
        if (found == bound_.end()) {
            result.combine(Form::of(name), coefficient);
        } else {
            result.combine(resolve(found->second), coefficient);
        }
    }
    return result;
}

// Makes the resolved form `difference` equal to the dimensionless form by
// solving for one of its unknowns; false when it has none and is not
// dimensionless. `context` is recorded as the reason for a symbol it binds.
bool DimensionAnalysis::bind(const Form& difference, const std::string& context) {
    if (difference.terms.empty()) {
        return difference.constant.is_dimensionless();
    }
    // Solve for an internal unknown when there is one, so that symbols stay
    // free for later, more informative uses.
    auto chosen = difference.terms.begin();
    for (auto it = difference.terms.begin(); it != difference.terms.end(); ++it) {
        if (is_internal(it->first)) {
            chosen = it;
            break;
        }
    }
    const std::string name = chosen->first;
    const Rational coefficient = chosen->second;
    Form rest = difference;
    rest.terms.erase(name);
    bound_[name] = rest.power(Rational(-1) / coefficient);
    steps_.push_back(Step{Step::Kind::Bound, name});
    if (!is_internal(name) && !context.empty() && reasons_.emplace(name, context).second) {
        steps_.push_back(Step{Step::Kind::Reason, name});
    }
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
        const auto dimension = determined(Form::of(name));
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

void DimensionAnalysis::equate(const Form& lhs,
                               const Form& rhs,
                               const std::string& context,
                               const Expr* subject) {
    Form difference = lhs;
    difference.combine(rhs, Rational(-1));
    if (bind(resolve(difference), context)) {
        return;
    }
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

DimensionAnalysis::Form DimensionAnalysis::infer(const Expr& expr,
                                                 const std::string& context) {
    if (expr.is_atom()) {
        Rational value;
        return numeric_value(expr, value) ? number() : symbol(expr.op);
    }

    const std::string& op = expr.op;
    const std::size_t arity = expr.args.size();
    if (op == "current") {
        return Form::of(dimensions::current());
    }
    if (op == "voltage") {
        return Form::of(dimensions::voltage());
    }
    if (op == "power") {
        return Form::of(dimensions::power());
    }
    if (op == "rth") {
        return Form::of(dimensions::resistance());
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
            total.combine(infer(arg, context), Rational(1));
        }
        return total;
    }
    if (op == "div" && arity == 2) {
        Form quotient = infer(expr.args[0], context);
        quotient.combine(infer(expr.args[1], context), Rational(-1));
        return quotient;
    }
    if (op == "neg" && arity == 1) {
        return infer(expr.args[0], context);
    }
    if (op == "inv" && arity == 1) {
        return infer(expr.args[0], context).power(Rational(-1));
    }
    if (op == "sqrt" && arity == 1) {
        return infer(expr.args[0], context).power(Rational(BigInt(1), BigInt(2)));
    }
    if (op == "vdiv" && arity == 3) {
        // input * bottom / (top + bottom): top and bottom alike.
        const Form input = infer(expr.args[0], context);
        equate(infer(expr.args[1], context), infer(expr.args[2], context), context, &expr);
        return input;
    }
    if (is_relation(op) && arity == 2) {
        equate(infer(expr.args[0], context), infer(expr.args[1], context), context, &expr);
        return Form(); // a truth value: dimensionless
    }

    // An operator this analysis does not know: check inside its arguments,
    // and give the result an unknown of its own. Unlike a number's, it is
    // never assumed dimensionless.
    for (const auto& arg : expr.args) {
        infer(arg, context);
    }
    return Form::of(kResultPrefix + std::to_string(++results_) + ")");
}

void DimensionAnalysis::declare(const std::string& name,
                                const Dimension& dimension,
                                const std::string& context) {
    guarded([&] {
        const Form form = symbol(name);
        const auto found = determined(form);
        if (found.has_value() && *found != dimension) {
            std::string message = "dimension mismatch in " + context + ": " + name +
                                  " is declared " + with_article(dimension) + " but is " +
                                  with_article(*found);
            const auto reason = reasons_.find(name);
            if (reason != reasons_.end()) {
                message += " (" + reason->second + ")";
            }
            throw DimensionError(message);
        }
        equate(form, Form::of(dimension), context, nullptr);
    });
}

void DimensionAnalysis::require(const Expr& expr,
                                const Dimension& dimension,
                                const std::string& context) {
    guarded([&] {
        const Form form = infer(expr, context);
        const auto found = determined(form);
        if (found.has_value() && *found != dimension) {
            throw DimensionError("dimension mismatch in " + context + ": it must be " +
                                 with_article(dimension) + ", but " + to_string(expr) +
                                 " is " + with_article(*found) + explain(expr));
        }
        equate(form, Form::of(dimension), context, &expr);
    });
}

void DimensionAnalysis::check(const Expr& expr, const std::string& context) {
    guarded([&] { infer(expr, context); });
}

std::vector<std::string> DimensionAnalysis::symbols() const {
    return {symbols_.begin(), symbols_.end()};
}

// The analysis with every number that the constraints leave free taken as a
// plain number: oldest first, and one that cannot be dimensionless any more
// stays as it is. Computed once and kept until the next use.
const DimensionAnalysis& DimensionAnalysis::plain() const {
    if (plain_ == nullptr) {
        auto copy = std::make_shared<DimensionAnalysis>(*this);
        copy->plain_.reset();
        for (const auto& name : numbers_) {
            copy->bind(copy->resolve(Form::of(name)), "");
        }
        copy->steps_.clear();
        plain_ = std::move(copy);
    }
    return *plain_;
}

std::optional<Dimension> DimensionAnalysis::dimension_of(const std::string& name,
                                                        Numbers numbers) const {
    if (symbols_.count(name) == 0) {
        return std::nullopt;
    }
    return numbers == Numbers::Plain ? plain().determined(Form::of(name))
                                     : determined(Form::of(name));
}

std::optional<Dimension> DimensionAnalysis::dimension_of(const Expr& expr,
                                                        Numbers numbers) const {
    // Inferring adds constraints, so work on a copy and discard it.
    DimensionAnalysis copy = *this;
    copy.plain_.reset();
    try {
        const Form form = copy.infer(expr, "expression");
        return numbers == Numbers::Plain ? copy.plain().determined(form)
                                         : copy.determined(form);
    } catch (const DimensionError&) {
        return std::nullopt;
    }
}

} // namespace analog
