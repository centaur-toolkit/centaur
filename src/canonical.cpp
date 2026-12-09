#include "centaur/canonical.h"

#include <algorithm>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace analog {
namespace {

// Operators interpreted as exact arithmetic.
bool is_arithmetic(const Expr& expr) {
    if (expr.is_atom()) {
        return false;
    }
    const std::size_t arity = expr.args.size();
    if (expr.op == "add" || expr.op == "ser" || expr.op == "mul") {
        return arity >= 1;
    }
    if (expr.op == "sub" || expr.op == "div") {
        return arity == 2;
    }
    if (expr.op == "neg" || expr.op == "inv") {
        return arity == 1;
    }
    return false;
}

// Structural forms that have an arithmetic definition.
bool is_idiom(const Expr& expr) {
    if (expr.is_atom()) {
        return false;
    }
    return (expr.op == "par" && !expr.args.empty()) ||
           (expr.op == "vdiv" && expr.args.size() == 3);
}

void collect_symbol_names(const Expr& expr, std::set<std::string>& names) {
    if (expr.is_atom()) {
        Rational value;
        if (!numeric_value(expr, value)) {
            names.insert(expr.op);
        }
        return;
    }
    for (const auto& arg : expr.args) {
        collect_symbol_names(arg, names);
    }
}

Polynomial monomial_polynomial(const Monomial& monomial) {
    return Polynomial::term(Rational(1), monomial);
}

std::set<int> variables_of(const Polynomial& first, const Polynomial& second) {
    std::set<int> result = first.variables();
    const std::set<int> more = second.variables();
    result.insert(more.begin(), more.end());
    return result;
}

bool disjoint(const std::set<int>& lhs, const std::set<int>& rhs) {
    return std::none_of(lhs.begin(), lhs.end(),
                        [&](int id) { return rhs.count(id) != 0; });
}

// Text cost of showing a coefficient. A coefficient of one is silent unless
// it stands alone (a constant term), and whole numbers read better than
// fractions of the same length.
std::size_t literal_cost(const Rational& value, bool stands_alone) {
    const Rational magnitude = value.abs();
    if (magnitude == Rational(1) && !stands_alone) {
        return 0;
    }
    return magnitude.to_string().size() + (magnitude.is_integer() ? 1 : 2);
}

// Turns canonical polynomials and rational functions into compact
// expressions over the indeterminates' own expressions.
class Renderer {
  public:
    explicit Renderer(const std::vector<Expr>& symbols) : symbols_(symbols) {}

    Expr function(const RationalFunction& value) const {
        if (value.is_zero()) {
            return atom("0");
        }
        if (value.is_polynomial()) {
            return polynomial(value.numerator());
        }

        // Split off the polynomial part. Group the numerator by the variables
        // that the denominator does not have; every group whose coefficient
        // the denominator divides is a polynomial term, e.g.
        // (R1 R2 + R3 (R1 + R2)) / (R1 + R2) = R3 + R1 R2 / (R1 + R2).
        const Polynomial& numerator = value.numerator();
        const Polynomial& denominator = value.denominator();
        const std::set<int> inside = denominator.variables();
        std::map<Monomial, Polynomial, MonomialLess> groups;
        for (const auto& [monomial, coefficient] : numerator.terms()) {
            Monomial outer;
            Monomial inner;
            for (const auto& factor : monomial) {
                (inside.count(factor.first) != 0 ? inner : outer).push_back(factor);
            }
            groups[outer].add_term(inner, coefficient);
        }
        Polynomial whole;
        Polynomial rest;
        for (const auto& [outer, inner] : groups) {
            if (const auto quotient = Polynomial::divide_exact(inner, denominator)) {
                whole = whole + quotient->times(outer);
            } else {
                rest = rest + inner.times(outer);
            }
        }
        if (!whole.is_zero() && !rest.is_zero()) {
            return sum({polynomial(whole), function(RationalFunction(rest, denominator))});
        }
        return fraction(numerator, denominator);
    }

    Expr polynomial(const Polynomial& value) const {
        if (value.is_zero()) {
            return atom("0");
        }
        if (value.term_count() == 1) {
            return term(value.leading_coefficient(), value.leading_monomial());
        }
        // Factor out a number when that shortens the coefficients, and any
        // monomial common to all terms.
        const Rational scale = sum_scale(value);
        Polynomial rest = value.scaled(Rational(1) / scale);
        const Monomial common = rest.monomial_content();
        if (!common.empty()) {
            rest = *Polynomial::divide_exact(rest, monomial_polynomial(common));
        }
        std::vector<Expr> factors;
        append(factors, common);
        factors.push_back(sum_expr(rest));
        return product(std::move(factors), scale);
    }

  private:
    const std::vector<Expr>& symbols_;

    static Expr sum(std::vector<Expr> terms) {
        std::vector<Expr> flat;
        for (auto& part : terms) {
            if (!part.is_atom() && part.op == "add") {
                flat.insert(flat.end(), part.args.begin(), part.args.end());
            } else {
                flat.push_back(std::move(part));
            }
        }
        if (flat.empty()) {
            return atom("0");
        }
        if (flat.size() == 1) {
            return flat.front();
        }
        return call("add", std::move(flat));
    }

    // coefficient * factors; an empty product is the coefficient itself.
    static Expr product(std::vector<Expr> factors, const Rational& coefficient) {
        std::vector<Expr> flat;
        for (auto& factor : factors) {
            if (!factor.is_atom() && factor.op == "mul") {
                flat.insert(flat.end(), factor.args.begin(), factor.args.end());
            } else {
                flat.push_back(std::move(factor));
            }
        }
        const Rational magnitude = coefficient.abs();
        if (magnitude != Rational(1) || flat.empty()) {
            flat.insert(flat.begin(), rational_atom(magnitude));
        }
        Expr result = flat.size() == 1 ? flat.front() : call("mul", std::move(flat));
        return coefficient.sign() < 0 ? make_neg(std::move(result)) : result;
    }

    void append(std::vector<Expr>& factors, const Monomial& monomial) const {
        for (const auto& [id, exponent] : monomial) {
            for (int i = 0; i < exponent; ++i) {
                factors.push_back(symbols_[static_cast<std::size_t>(id)]);
            }
        }
    }

    Expr term(const Rational& coefficient, const Monomial& monomial) const {
        std::vector<Expr> factors;
        append(factors, monomial);
        return product(std::move(factors), coefficient);
    }

    // The number to factor out of a sum: its content when that leaves shorter
    // coefficients, negative when every term is negative.
    static Rational sum_scale(const Polynomial& value) {
        const auto cost = [&](const Rational& scale) {
            std::size_t total = literal_cost(scale, false);
            for (const auto& [monomial, coefficient] : value.terms()) {
                total += literal_cost(coefficient / scale, monomial.empty());
            }
            return total;
        };
        const Rational content = value.content().abs();
        Rational scale = cost(content) < cost(Rational(1)) ? content : Rational(1);
        const bool all_negative =
            std::all_of(value.terms().begin(), value.terms().end(),
                        [](const auto& entry) { return entry.second.sign() < 0; });
        return all_negative ? -scale : scale;
    }

    // A sum with its coefficients as they are. Terms sharing a variable are
    // grouped (a b + a c + d -> a (b + c) + d), and a factor shared by both
    // groups is pulled out ((a + b)(c + d) is recovered from its expansion).
    Expr sum_expr(const Polynomial& value) const {
        if (value.term_count() == 1) {
            return term(value.leading_coefficient(), value.leading_monomial());
        }

        std::map<int, std::size_t> counts;
        for (const auto& [monomial, coefficient] : value.terms()) {
            for (const auto& factor : monomial) {
                ++counts[factor.first];
            }
        }
        int variable = -1;
        std::size_t most = 1;
        for (const auto& [id, count] : counts) {
            if (count > most) {
                variable = id;
                most = count;
            }
        }
        if (variable < 0) {
            std::vector<Expr> terms;
            for (const auto& [monomial, coefficient] : value.terms()) {
                terms.push_back(term(coefficient, monomial));
            }
            return sum(std::move(terms));
        }

        int shared_exponent = 0;
        for (const auto& [monomial, coefficient] : value.terms()) {
            for (const auto& [id, exponent] : monomial) {
                if (id == variable) {
                    shared_exponent =
                        shared_exponent == 0 ? exponent : std::min(shared_exponent, exponent);
                }
            }
        }
        const Monomial power = {{variable, shared_exponent}};
        Polynomial with;
        Polynomial without;
        for (const auto& [monomial, coefficient] : value.terms()) {
            if (const auto reduced = monomial_quotient(monomial, power)) {
                with.add_term(*reduced, coefficient);
            } else {
                without.add_term(monomial, coefficient);
            }
        }

        if (!without.is_zero()) {
            if (const auto quotient = Polynomial::divide_exact(without, with)) {
                // value = with * (variable^e + quotient)
                return product(
                    {polynomial(with), polynomial(monomial_polynomial(power) + *quotient)},
                    Rational(1));
            }
        }
        std::vector<Expr> factors;
        append(factors, power);
        factors.push_back(polynomial(with));
        Expr head = product(std::move(factors), Rational(1));
        if (without.is_zero()) {
            return head;
        }
        return sum({std::move(head), polynomial(without)});
    }

    // The positive number to multiply numerator and denominator by so that
    // the fraction reads best: 3 / (R + 0.3) rather than 30 / (10 R + 3), and
    // Vin / (4 R1 + 6 R2) rather than 0.5 Vin / (2 R1 + 3 R2).
    static Rational fraction_scale(const Rational& numerator_coefficient,
                                   bool numerator_is_number,
                                   const Polynomial& denominator) {
        std::vector<Rational> candidates = {Rational(1),
                                            Rational(1) / numerator_coefficient};
        for (const auto& [monomial, coefficient] : denominator.terms()) {
            if (candidates.size() >= 10) {
                break;
            }
            candidates.push_back(Rational(1) / coefficient.abs());
        }
        Rational best = candidates.front();
        std::size_t best_cost = 0;
        bool first = true;
        for (const auto& scale : candidates) {
            std::size_t cost =
                literal_cost(numerator_coefficient * scale, numerator_is_number);
            for (const auto& [monomial, coefficient] : denominator.terms()) {
                // A constant denominator multiplies a monomial; a constant
                // term of a sum stands alone.
                cost += literal_cost(coefficient * scale,
                                     monomial.empty() && denominator.term_count() > 1);
            }
            if (first || cost < best_cost) {
                best = scale;
                best_cost = cost;
                first = false;
            }
        }
        return best;
    }

    // numerator / denominator for coprime polynomials and a non-constant
    // denominator.
    Expr fraction(const Polynomial& numerator, const Polynomial& denominator) const {
        // numerator = content * top_monomial * top, denominator =
        // bottom_monomial * bottom, with top and bottom free of monomial
        // factors.
        const Rational content = numerator.content();
        Polynomial top = numerator.scaled(Rational(1) / content);
        const Monomial top_monomial = top.monomial_content();
        if (!top_monomial.empty()) {
            top = *Polynomial::divide_exact(top, monomial_polynomial(top_monomial));
        }
        const Monomial bottom_monomial = denominator.monomial_content();
        const Polynomial bottom =
            bottom_monomial.empty()
                ? denominator
                : *Polynomial::divide_exact(denominator,
                                            monomial_polynomial(bottom_monomial));

        const Rational scale =
            fraction_scale(content.abs(), top.is_one() && top_monomial.empty(), bottom);
        const Rational coefficient = content.abs() * scale;
        const Polynomial shown = bottom.scaled(scale);

        Expr core;
        if (auto shaped = idiom(coefficient, top_monomial, top, shown)) {
            core = std::move(*shaped);
            if (!bottom_monomial.empty()) {
                core = call("div", {std::move(core), term(Rational(1), bottom_monomial)});
            }
        } else {
            std::vector<Expr> above;
            append(above, top_monomial);
            if (!top.is_one()) {
                above.push_back(sum_expr(top));
            }
            std::vector<Expr> below;
            append(below, bottom_monomial);
            Rational below_coefficient(1);
            if (shown.is_constant()) {
                below_coefficient = shown.leading_coefficient();
            } else {
                below.push_back(sum_expr(shown));
            }
            core = call("div", {product(std::move(above), coefficient),
                                product(std::move(below), below_coefficient)});
        }
        return content.sign() < 0 ? make_neg(std::move(core)) : core;
    }

    // coefficient * top_monomial * top / shown as a par or vdiv form, when it
    // has that shape.
    std::optional<Expr> idiom(const Rational& coefficient,
                              const Monomial& top_monomial,
                              const Polynomial& top,
                              const Polynomial& shown) const {
        if (shown.term_count() < 2) {
            return std::nullopt;
        }
        for (const auto& [monomial, value] : shown.terms()) {
            if (value.sign() <= 0) {
                return std::nullopt; // impedance-like terms only
            }
        }
        if (top.is_one()) {
            if (auto par = monomial_par(coefficient, top_monomial, shown)) {
                return par;
            }
        }

        // A divider's two elements are impedances, so the denominator is a
        // plain sum of them. With products among its terms (a cleared
        // fraction such as Ra1 Ra2 + Ra1 Rb1 + ...), calling one product the
        // "bottom resistor" would be algebra dressed up as a circuit.
        for (const auto& [monomial, value] : shown.terms()) {
            int degree = 0;
            for (const auto& factor : monomial) {
                degree += factor.second;
            }
            if (degree > 1) {
                return std::nullopt;
            }
        }

        std::optional<Expr> divider;
        // input * bottom / (above + bottom): a par when `above` divides the
        // input, otherwise a voltage divider when the input is unrelated to
        // the two impedances.
        const auto consider = [&](const Polynomial& input,
                                  const Polynomial& above,
                                  const Polynomial& below) -> std::optional<Expr> {
            if (const auto quotient = Polynomial::divide_exact(input, above)) {
                const bool numeric_element = above.is_constant() || below.is_constant();
                if (!numeric_element || quotient->is_one()) {
                    Expr par = call("par", {polynomial(above), polynomial(below)});
                    if (quotient->is_one()) {
                        return par;
                    }
                    return product({polynomial(*quotient), std::move(par)}, Rational(1));
                }
            }
            if (!divider.has_value() &&
                disjoint(input.variables(), variables_of(above, below))) {
                divider = call("vdiv", {polynomial(input), polynomial(above), polynomial(below)});
            }
            return std::nullopt;
        };

        // The bottom element is one term of the denominator that the
        // numerator's monomial contains. A purely numeric term only counts
        // when it equals the numerator's coefficient: any number "contains"
        // any other, which would make 3 / (R + 0.3) a divider.
        for (const auto& [monomial, value] : shown.terms()) {
            const auto remaining = monomial_quotient(top_monomial, monomial);
            if (!remaining.has_value()) {
                continue;
            }
            if (monomial.empty() && coefficient != value) {
                continue;
            }
            const Polynomial below = Polynomial::term(value, monomial);
            const Polynomial input = Polynomial::term(coefficient / value, *remaining) * top;
            if (auto par = consider(input, shown - below, below)) {
                return par;
            }
        }
        // The bottom element is the numerator's own sum, found among the
        // denominator's terms: Vin (R2 + R3) / (R1 + R2 + R3).
        if (top.term_count() >= 2 && top.term_count() < shown.term_count()) {
            const auto found = shown.terms().find(top.leading_monomial());
            if (found != shown.terms().end()) {
                const Rational ratio = found->second / top.leading_coefficient();
                const Polynomial below = top.scaled(ratio);
                const Polynomial above = shown - below;
                if (above.term_count() + below.term_count() == shown.term_count()) {
                    const Polynomial input =
                        Polynomial::term(coefficient / ratio, top_monomial);
                    if (auto par = consider(input, above, below)) {
                        return par;
                    }
                }
            }
        }
        return divider;
    }

    // coefficient * top_monomial / shown as factor * par(e1, ..., en) with
    // monomial elements: possible when every denominator term divides the
    // numerator, since then 1/f is a sum of reciprocals of monomials.
    std::optional<Expr> monomial_par(const Rational& coefficient,
                                     const Monomial& top_monomial,
                                     const Polynomial& shown) const {
        std::vector<Monomial> elements;
        std::vector<Rational> weights;
        Monomial common;
        bool numeric_term = false;
        for (const auto& [monomial, value] : shown.terms()) {
            const auto element = monomial_quotient(top_monomial, monomial);
            if (!element.has_value()) {
                return std::nullopt;
            }
            common = elements.empty() ? *element : monomial_gcd(common, *element);
            elements.push_back(*element);
            weights.push_back(coefficient / value);
            numeric_term = numeric_term || monomial.empty();
        }

        // Factor the weights' content out front so the elements get coprime
        // integer coefficients.
        Polynomial weight_polynomial;
        for (std::size_t i = 0; i < weights.size(); ++i) {
            weight_polynomial.add_term({{static_cast<int>(i), 1}}, weights[i]);
        }
        const Rational factor = weight_polynomial.content().abs();
        if (factor != Rational(1) && numeric_term) {
            // e.g. 620 P / (50 + P): a divider from a 620 V source reads
            // better than 12.4 par(50, P).
            return std::nullopt;
        }

        std::vector<Expr> rendered;
        for (std::size_t i = 0; i < elements.size(); ++i) {
            rendered.push_back(
                term(weights[i] / factor, *monomial_quotient(elements[i], common)));
        }
        std::vector<Expr> factors;
        append(factors, common);
        factors.push_back(call("par", std::move(rendered)));
        return product(std::move(factors), factor);
    }
};

// Number of nodes in `expr`, counting no further than `limit`.
std::size_t node_count(const Expr& expr, std::size_t limit) {
    std::size_t count = 1;
    for (const auto& arg : expr.args) {
        if (count >= limit) {
            break;
        }
        count += node_count(arg, limit - count);
    }
    return count;
}

// Budget for checking whether one idiom's definition is a polynomial. One
// worth substituting, such as R/2 for (par R R), is tiny.
constexpr std::size_t kPolynomialDefinitionWork = 500;

// Exact numeric evaluation of structural forms, used to establish that a
// form really depends on a symbol: if its value changes when only that
// symbol changes, it does.
class NumericPoint {
  public:
    explicit NumericPoint(const std::set<std::string>& symbols) {
        // Distinct odd integers from 3 up: positive, so sums of impedances
        // and conductances do not vanish by accident.
        long long next = 3;
        for (const auto& name : symbols) {
            values_.emplace(name, Rational(next));
            next += 2;
        }
    }

    bool depends_on(const Expr& form, const std::string& symbol) const {
        if (form.is_atom()) {
            return form.op == symbol;
        }
        if (!is_idiom(form)) {
            // An unknown operator cannot be evaluated; it is taken to depend
            // on every symbol written inside it.
            return true;
        }
        // Two different moves of the symbol, in case one lands on a pole.
        for (const long long step : {1LL, 4LL}) {
            const auto before = evaluate(form, nullptr, Rational(0));
            const auto after = evaluate(form, &symbol, Rational(step));
            if (before.has_value() && after.has_value() && *before != *after) {
                return true;
            }
        }
        return false;
    }

  private:
    std::map<std::string, Rational> values_;

    // Value of `expr` with `moved` (if any) shifted by `shift`; nullopt on a
    // division by zero.
    std::optional<Rational> evaluate(const Expr& expr,
                                     const std::string* moved,
                                     const Rational& shift) const {
        if (expr.is_atom()) {
            Rational value;
            if (numeric_value(expr, value)) {
                return value;
            }
            value = values_.at(expr.op);
            return moved != nullptr && expr.op == *moved ? value + shift : value;
        }
        if (!is_arithmetic(expr) && !is_idiom(expr)) {
            // An unknown form inside: any fixed number will do, since only
            // changes caused by `moved` elsewhere are being observed.
            long long code = 7;
            for (const char ch : to_string(expr)) {
                code = (code * 31 + static_cast<unsigned char>(ch)) % 9973;
            }
            return Rational(code + 2);
        }
        std::vector<Rational> values;
        values.reserve(expr.args.size());
        for (const auto& arg : expr.args) {
            auto value = evaluate(arg, moved, shift);
            if (!value.has_value()) {
                return std::nullopt;
            }
            values.push_back(std::move(*value));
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
            return values[0] - values[1];
        }
        if (op == "neg") {
            return -values[0];
        }
        if (op == "div" || op == "inv") {
            if (values.back().is_zero()) {
                return std::nullopt;
            }
            return (op == "div" ? values[0] : Rational(1)) / values.back();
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
        const Rational sum = values[1] + values[2]; // vdiv
        if (sum.is_zero()) {
            return std::nullopt;
        }
        return values[0] * values[2] / sum;
    }
};

bool symbol_before(const std::pair<std::string, Expr>& lhs,
                   const std::pair<std::string, Expr>& rhs) {
    // Plain symbols first, then structural forms; alphabetical within each.
    return std::make_tuple(!lhs.second.is_atom(), lhs.first) <
           std::make_tuple(!rhs.second.is_atom(), rhs.first);
}

} // namespace

// The idiom's definition rendered as an expression, when that definition is
// a polynomial. Expanding a deeply nested form can be large, and a polynomial
// worth substituting is small, so the attempt has a small budget of its own.
std::optional<Expr> Canonicalizer::polynomial_definition(const Expr& idiom) {
    // The same nested forms recur in every entry of a system and again when
    // each result is polished, so the answer is remembered per thread.
    thread_local std::map<std::string, std::optional<Expr>> remembered;
    const std::string key = to_string(idiom);
    if (const auto found = remembered.find(key); found != remembered.end()) {
        return found->second;
    }
    if (remembered.size() > 4096) {
        remembered.clear();
    }
    std::optional<Expr>& answer = remembered[key];
    try {
        const PolynomialWorkLimit limit(kPolynomialDefinitionWork);
        Canonicalizer expanded(Forms::Expand);
        expanded.assign_ids({idiom});
        const RationalFunction value = expanded.convert_one(idiom);
        if (value.is_polynomial()) {
            answer = expanded.render(value);
        }
    } catch (const PolynomialWorkLimitExceeded&) {
    } catch (const std::domain_error&) {
        // Left as written; converting it reports the division by zero.
    }
    return answer;
}

// Replaces, innermost first, every idiom whose definition is a polynomial:
// (par R R) is R/2 and (vdiv Vin R R) is Vin/2, with nothing structural to
// keep. The denominator of an idiom can only cancel when a symbol occurs in
// two of its arguments, so others are not even tried.
Expr Canonicalizer::inline_polynomial_idioms(const Expr& expr) {
    if (expr.is_atom()) {
        return expr;
    }
    std::vector<Expr> args;
    args.reserve(expr.args.size());
    for (const auto& arg : expr.args) {
        args.push_back(inline_polynomial_idioms(arg));
    }
    Expr rebuilt = call(expr.op, std::move(args));
    if (is_idiom(rebuilt)) {
        std::set<std::string> seen;
        bool repeated = false;
        for (const auto& arg : rebuilt.args) {
            std::set<std::string> names;
            collect_symbol_names(arg, names);
            for (const auto& name : names) {
                repeated = repeated || !seen.insert(name).second;
            }
        }
        if (repeated) {
            if (auto polynomial = polynomial_definition(rebuilt)) {
                return std::move(*polynomial);
            }
        }
    }
    return rebuilt;
}

bool Canonicalizer::independent(const std::map<std::string, Expr>& indeterminates) {
    // The symbols each indeterminate is written with.
    std::vector<const Expr*> forms;
    std::vector<std::set<std::string>> written;
    std::set<std::string> all_symbols;
    bool any_form = false;
    for (const auto& [key, expr] : indeterminates) {
        std::set<std::string> names;
        collect_symbol_names(expr, names);
        all_symbols.insert(names.begin(), names.end());
        any_form = any_form || !expr.is_atom();
        forms.push_back(&expr);
        written.push_back(std::move(names));
    }
    if (!any_form) {
        return true; // distinct symbols
    }
    const NumericPoint point(all_symbols);

    // Peel off, one at a time, an indeterminate that depends on a symbol no
    // other remaining one is written with. Reversed, the peeling order is one
    // in which each indeterminate brings a symbol the earlier ones lack,
    // which makes it transcendental over them. If the peeling gets stuck,
    // some of them may be related.
    std::vector<bool> peeled(forms.size(), false);
    for (std::size_t round = 0; round < forms.size(); ++round) {
        bool progressed = false;
        for (std::size_t i = 0; i < forms.size() && !progressed; ++i) {
            if (peeled[i]) {
                continue;
            }
            if (written[i].empty()) {
                // A symbol-free unknown form such as (sqrt 2): unrelated to
                // any symbol.
                peeled[i] = true;
                progressed = true;
                break;
            }
            for (const auto& name : written[i]) {
                bool shared = false;
                for (std::size_t j = 0; j < forms.size() && !shared; ++j) {
                    shared = j != i && !peeled[j] && written[j].count(name) != 0;
                }
                if (!shared && point.depends_on(*forms[i], name)) {
                    peeled[i] = true;
                    progressed = true;
                    break;
                }
            }
        }
        if (!progressed) {
            return false;
        }
    }
    return true;
}

void Canonicalizer::collect(const Expr& expr, std::map<std::string, Expr>& found) const {
    if (expr.is_atom()) {
        Rational value;
        if (!numeric_value(expr, value)) {
            found.emplace(expr.op, expr);
        }
        return;
    }
    if (is_arithmetic(expr) || (expand_idioms_ && is_idiom(expr))) {
        for (const auto& arg : expr.args) {
            collect(arg, found);
        }
        return;
    }
    found.emplace(to_string(expr), expr);
}

// Fixes the indeterminates of `expressions`: their own structural forms when
// those are independent, otherwise only what is left after expanding idioms.
void Canonicalizer::assign_ids(const std::vector<Expr>& expressions) {
    std::map<std::string, Expr> found;
    for (const auto& expr : expressions) {
        collect(expr, found);
    }
    if (!expand_idioms_ && !independent(found)) {
        expand_idioms_ = true;
        found.clear();
        for (const auto& expr : expressions) {
            collect(expr, found);
        }
    }

    std::vector<std::pair<std::string, Expr>> ordered(found.begin(), found.end());
    std::sort(ordered.begin(), ordered.end(), symbol_before);
    symbols_.clear();
    ids_.clear();
    for (auto& [key, expr] : ordered) {
        ids_[key] = static_cast<int>(symbols_.size());
        symbols_.push_back(std::move(expr));
    }
}

std::vector<RationalFunction> Canonicalizer::convert(const std::vector<Expr>& expressions) {
    std::vector<Expr> prepared;
    prepared.reserve(expressions.size());
    for (const auto& expr : expressions) {
        prepared.push_back(inline_polynomial_idioms(simplify_expr(expr)));
    }
    assign_ids(prepared);
    std::vector<RationalFunction> values;
    values.reserve(prepared.size());
    for (const auto& expr : prepared) {
        values.push_back(convert_one(expr));
    }
    return values;
}

RationalFunction Canonicalizer::convert_one(const Expr& expr) const {
    if (expr.is_atom()) {
        Rational value;
        if (numeric_value(expr, value)) {
            return RationalFunction(value);
        }
        return RationalFunction(Polynomial::variable(ids_.at(expr.op)));
    }

    if (is_arithmetic(expr)) {
        if (expr.op == "add" || expr.op == "ser") {
            RationalFunction total;
            for (const auto& arg : expr.args) {
                total = total + convert_one(arg);
            }
            return total;
        }
        if (expr.op == "mul") {
            RationalFunction total(Rational(1));
            for (const auto& arg : expr.args) {
                total = total * convert_one(arg);
            }
            return total;
        }
        if (expr.op == "sub") {
            return convert_one(expr.args[0]) - convert_one(expr.args[1]);
        }
        if (expr.op == "div") {
            return convert_one(expr.args[0]) / convert_one(expr.args[1]);
        }
        if (expr.op == "neg") {
            return -convert_one(expr.args[0]);
        }
        return convert_one(expr.args[0]).inverse();
    }

    if (expand_idioms_ && is_idiom(expr)) {
        if (expr.op == "par") {
            // 1 / (1/a + 1/b + ...); a shorted branch shorts the whole.
            RationalFunction conductance;
            for (const auto& arg : expr.args) {
                const RationalFunction branch = convert_one(arg);
                if (branch.is_zero()) {
                    return RationalFunction();
                }
                conductance = conductance + branch.inverse();
            }
            return conductance.inverse();
        }
        const RationalFunction below = convert_one(expr.args[2]);
        return convert_one(expr.args[0]) * below / (convert_one(expr.args[1]) + below);
    }

    return RationalFunction(Polynomial::variable(ids_.at(to_string(expr))));
}

Expr Canonicalizer::render(const RationalFunction& value) const {
    return Renderer(symbols_).function(value);
}

namespace {
std::size_t work_limit = kDefaultCanonicalWorkLimit;

// Term operations allowed for expanding a kept form: an expansion worth
// having is smaller than the form it replaces, and so cheap to find.
constexpr std::size_t kExpansionWorkBase = 500;
constexpr std::size_t kExpansionWorkPerNode = 100;
constexpr std::size_t kExpansionWorkMax = 20000;
} // namespace

std::size_t canonical_work_limit() {
    return work_limit;
}

void set_canonical_work_limit(std::size_t term_operations) {
    work_limit = term_operations;
}

std::optional<Expr> canonical_form(const Expr& expr) {
    if (node_count(expr, kCanonicalNodeLimit) >= kCanonicalNodeLimit) {
        return std::nullopt;
    }
    Expr kept;
    try {
        const PolynomialWorkLimit limit(canonical_work_limit());
        Canonicalizer canonicalizer;
        const auto values = canonicalizer.convert({expr});
        kept = canonicalizer.render(values.front());
        if (canonicalizer.expanded()) {
            return kept;
        }
    } catch (const PolynomialWorkLimitExceeded&) {
        return std::nullopt;
    } catch (const std::domain_error&) {
        return std::nullopt;
    }

    // The structural forms were independent and kept. Expanding them is just
    // as exact and sometimes cancels further, so use that when it is smaller.
    // An expansion worth having is small, so its budget is tied to the size
    // it has to beat; a nested ladder result is not multiplied out for
    // nothing.
    const std::size_t kept_size = node_count(kept, kCanonicalNodeLimit);
    try {
        const PolynomialWorkLimit limit(
            std::min({canonical_work_limit(), kExpansionWorkMax,
                      kExpansionWorkBase + kept_size * kExpansionWorkPerNode}));
        Canonicalizer canonicalizer(Canonicalizer::Forms::Expand);
        const auto values = canonicalizer.convert({expr});
        Expr expanded = canonicalizer.render(values.front());
        if (node_count(expanded, kept_size) < kept_size) {
            return expanded;
        }
    } catch (const PolynomialWorkLimitExceeded&) {
    } catch (const std::domain_error&) {
    }
    return kept;
}

} // namespace analog
