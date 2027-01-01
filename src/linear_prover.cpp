/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/linear_prover.hpp"

#include <algorithm>

namespace proof {

using namespace linear;

static const char *const kTooComplex = "the condition is too complex";
static const char *const kProduct = "it multiplies two values that are not constant";

static Verdict verdict(Answer answer, const std::set<int> &involved, const Model &model) {
    Verdict v;
    if (answer == IMPOSSIBLE) { v.kind = Verdict::PROVED; return v; }
    v.involved = involved;
    if (answer == POSSIBLE) { v.kind = Verdict::VIOLATED; v.example = model; }
    else v.reason = kTooComplex;
    return v;
}
static long long in_range(Wide value) {
    if (value < LLONG_MIN || value > LLONG_MAX) throw TooComplex();
    return (long long)value;
}

// The limits of an atom, as far as facts about nothing else tell.
static Limits known_limits(const vector<Atom> &atoms, const vector<Lin> &le, const vector<Lin> &ne, int id) {
    auto &factors = atoms[id].factors;
    Limits known{atoms[id].lowest(), atoms[id].highest()};
    if (!factors.empty()) known = limits_of(factors, [&](int factor) { return known_limits(atoms, le, ne, factor); });
    Wide &low = known.low, &high = known.high;
    for (auto &l : le) { // factor * x + constant <= 0
        if (l.terms.size() != 1 || l.terms.begin()->first != id) continue;
        const Wide factor = l.terms.begin()->second, rest = -(Wide)l.constant, size = factor > 0 ? factor : -factor;
        const Wide down = rest / size - (rest % size < 0 ? 1 : 0); // rest / size, rounded down
        if (factor > 0) high = std::min(high, down); else low = std::max(low, -down);
    }
    for (auto &l : ne) {
        if (l.terms.size() != 1 || l.terms.begin()->first != id) continue;
        const Wide factor = l.terms.begin()->second;
        if (factor * low + l.constant == 0) low++;
        if (factor * high + l.constant == 0) high--;
    }
    return known;
}

// ===== Products =====

// The solver treats a product as a number that has nothing to do with its
// factors. So it is told some of what is true for every product, and what it
// finds is only a counterexample if the numbers really are products.

static vector<int> products_in(const Condition &c, const std::set<int> &ids) {
    vector<int> products;
    for (int id : ids) if (!c.atoms[id].factors.empty()) products.push_back(id);
    return products;
}

// What follows from the limits of the factors. `rows` are the other facts.
static vector<Lin> product_facts(const Condition &c, const vector<int> &products, const vector<Lin> &rows, const vector<Lin> &different) {
    std::map<int, Limits> limits;
    auto impossible = [&](const Lin &l) { // together with l <= 0
        auto more = rows;
        more.push_back(l);
        Model unused;
        try { return solve(more, {}, unused) == IMPOSSIBLE; } catch (const TooComplex &) { return false; }
    };
    for (int id : products)
        for (int factor : c.atoms[id].factors) {
            if (limits.count(factor)) continue;
            auto &known = limits[factor] = known_limits(c.atoms, rows, different, factor);
            if (known.low < 0 && known.high > 0 && impossible(combine(atom(factor), number(1), 1))) known.low = 0;
            if (known.low < 0 && known.high > 0 && impossible(combine(number(1), atom(factor), -1))) known.high = 0;
        }
    vector<Lin> out;
    for (int id : products) {
        auto &factors = c.atoms[id].factors;
        const Limits all = limits_of(factors, [&](int factor) { return limits.at(factor); });
        // Larger numbers would make the condition too complex.
        const Wide most = (Wide)1 << 40, most_factor = 1 << 20;
        if (all.low >= -most) out.push_back(combine(number((long long)std::min(all.low, most)), atom(id), -1));
        if (all.high <= most) out.push_back(combine(atom(id), number((long long)std::max(all.high, -most)), -1));
        if (factors.size() != 2) continue;
        const Lin a = atom(factors[0]), b = atom(factors[1]);
        if (a == b) for (int sign : {1, -1}) out.push_back(combine(scaled(a, sign), atom(id), -1)); // |a| <= a * a
        // sign * (a - p) * (b - q) >= 0
        auto add = [&](Wide p, Wide q, int sign) {
            if (p < -most_factor || p > most_factor || q < -most_factor || q > most_factor) return;
            Lin other = combine(scaled(b, (long long)p), a, (long long)q);
            other = combine(other, number((long long)(p * q)), -1);
            out.push_back(scaled(combine(other, atom(id), -1), sign));
        };
        const Limits &x = limits.at(factors[0]), &y = limits.at(factors[1]);
        add(x.low, y.low, 1); add(x.high, y.high, 1);
        add(x.low, y.high, -1); add(x.high, y.low, -1);
    }
    return out;
}

// Calculates with numbers of any size. Returns false if even those are too small.
static bool exact(const vector<Atom> &atoms, const Lin &l, const Model &model, Wide &sum) {
    sum = l.constant;
    for (auto &term : l.terms) {
        Wide value = term.second;
        const vector<int> itself{term.first}, &factors = atoms[term.first].factors;
        for (int id : factors.empty() ? itself : factors) {
            auto it = model.find(id);
            if (__builtin_mul_overflow(value, (Wide)(it == model.end() ? 0 : it->second), &value)) return false;
        }
        if (__builtin_add_overflow(sum, value, &sum)) return false;
    }
    return true;
}
static bool satisfied(const vector<Atom> &atoms, const vector<Lin> &rows, const vector<Lin> &different, const Model &model) {
    Wide value;
    for (auto &l : rows) if (!exact(atoms, l, model, value) || value > 0) return false;
    for (auto &l : different) if (!exact(atoms, l, model, value) || value == 0) return false;
    return true;
}

// Like solve(), for conditions with the products in `products`.
static Answer solve_products(const Condition &c, const vector<int> &products, const vector<Lin> &rows, const vector<Lin> &different, Model &model) {
    if (products.empty()) return solve(rows, different, model);
    Answer answer = UNSURE;
    try {
        auto more = product_facts(c, products, rows, different);
        more.insert(more.end(), rows.begin(), rows.end());
        answer = solve(more, different, model);
    } catch (const TooComplex &) {}
    if (answer == UNSURE) try { answer = solve(rows, different, model); } catch (const TooComplex &) {}
    if (answer == IMPOSSIBLE) return answer;
    if (!c.wants_example) return UNSURE;
    const Model first = answer == POSSIBLE ? model : Model();
    if (answer == POSSIBLE && satisfied(c.atoms, rows, different, first)) return POSSIBLE;
    // With numbers for all factors but one, a product is not special anymore.
    for (int attempt : {0, 1, -1, 2}) try {
        auto fixed = rows;
        std::map<int, long long> values;
        for (int id : products) {
            long long known = 1;
            int open = -1;
            auto &factors = c.atoms[id].factors;
            for (size_t i = 0; i < factors.size(); ++i) {
                const int factor = factors[i];
                if (!values.count(factor)) {
                    if (i + 1 == factors.size()) { open = factor; break; }
                    auto found = first.find(factor);
                    const long long value = attempt ? attempt : found == first.end() ? 0 : found->second;
                    values[factor] = value;
                    for (int sign : {1, -1}) fixed.push_back(scaled(combine(atom(factor), number(value), -1), sign));
                }
                known = in_range((Wide)known * values.at(factor));
            }
            const Lin product = open < 0 ? number(known) : scaled(atom(open), known);
            for (int sign : {1, -1}) fixed.push_back(scaled(combine(atom(id), product, -1), sign));
        }
        if (solve(fixed, different, model) == POSSIBLE && satisfied(c.atoms, rows, different, model)) return POSSIBLE;
    } catch (const TooComplex &) {}
    return UNSURE;
}

// Whether the number can be larger than the range (or smaller, if `below`). It
// is tried with the limits of each atom first.
static Answer exceeds(const Condition &c, bool below, std::set<int> &ids, Model &model) {
    const Lin &e = c.range->e;
    const Wide limit = below ? c.range->low : c.range->high;
    Wide extreme = e.constant;
    bool limited = true;
    for (auto &term : e.terms) {
        const Limits known = known_limits(c.atoms, c.known.le, c.known.ne, term.first);
        const Wide end = (term.second > 0) == below ? known.low : known.high;
        limited = limited && end > -kUnlimited && end < kUnlimited;
        extreme += term.second * end;
    }
    if (limited && (below ? extreme >= limit : extreme <= limit)) return IMPOSSIBLE;
    ids = atoms_about(c);
    ids.insert(c.shown.begin(), c.shown.end());
    // The limits of `long` are too large to calculate with. So where they
    // matter, each such atom is written as its distance to the limit.
    for (bool distances : {false, true}) try {
        vector<Lin> rows, different;
        relevant(c, ids, rows, different);
        const auto products = products_in(c, ids);
        if (distances && !products.empty()) break;
        std::set<int> wide;
        for (int id : ids) if (below ? c.atoms[id].low <= kNoLow : c.atoms[id].high >= kNoHigh) wide.insert(id);
        if (distances && wide.empty()) break;
        const Wide end = below ? LLONG_MIN : LLONG_MAX;
        auto written = [&](Lin l, Wide constant) {
            if (distances) for (auto &term : l.terms) {
                if (!wide.count(term.first)) continue;
                constant += term.second * end;
                if (!below) term.second = in_range(-(Wide)term.second);
            }
            l.constant = in_range(constant);
            return l;
        };
        for (auto list : {&rows, &different}) for (auto &l : *list) l = written(l, l.constant);
        if (distances) for (int id : wide) rows.push_back(scaled(atom(id), -1));
        rows.push_back(below ? written(e, e.constant - limit + 1) : written(scaled(e, -1), limit + 1 - e.constant));
        Answer answer = solve_products(c, products, rows, different, model);
        if (answer == IMPOSSIBLE) return answer;
        if (answer == UNSURE) continue;
        bool real = true;
        for (int id : ids) {
            if (!c.atoms[id].factors.empty()) continue;
            Wide value = model[id];
            if (distances && wide.count(id)) value = below ? end + value : end - value;
            real = real && value >= LLONG_MIN && value <= LLONG_MAX;
            if (real) model[id] = (long long)value;
        }
        if (real) return POSSIBLE;
    } catch (const TooComplex &) {}
    vector<Lin> rows, different;
    relevant(c, ids, rows, different);
    if (!c.wants_example || products_in(c, ids).empty()) return UNSURE;
    for (int attempt : {0, 1, 2}) { // all factors large, all small, or some of each
        model.clear();
        bool large = attempt != 1;
        for (int id : ids) {
            if (!c.atoms[id].factors.empty()) continue;
            const Limits known = known_limits(c.atoms, rows, different, id);
            const Wide value = large ? known.high : known.low;
            if (value < LLONG_MIN || value > LLONG_MAX) return UNSURE; // the facts are impossible
            model[id] = (long long)value;
            if (attempt == 2) large = !large;
        }
        Wide value;
        if (satisfied(c.atoms, rows, different, model) && exact(c.atoms, e, model, value) && (below ? value < limit : value > limit)) return POSSIBLE;
    }
    return UNSURE;
}

Verdict LinearProver::prove(const Condition &c) const {
    if (c.range) {
        Verdict found;
        found.kind = Verdict::PROVED;
        for (bool below : {false, true}) {
            std::set<int> ids;
            Model model;
            const Answer answer = exceeds(c, below, ids, model);
            if (answer == POSSIBLE) return verdict(answer, ids, model);
            if (answer == UNSURE && found.kind == Verdict::PROVED) {
                found = verdict(answer, ids, model);
                if (!products_in(c, ids).empty()) found.reason = kProduct;
            }
        }
        return found;
    }
    std::set<int> ids = atoms_about(c);
    ids.insert(c.shown.begin(), c.shown.end());
    vector<Lin> rows, different;
    relevant(c, ids, rows, different);
    Model model;
    Answer answer = UNSURE;
    const auto products = products_in(c, ids);
    try { answer = solve_products(c, products, rows, different, model); } catch (const TooComplex &) {} // the numbers became too large
    Verdict found = verdict(answer, ids, model);
    if (found.kind == Verdict::UNPROVED && !products.empty()) found.reason = kProduct;
    return found;
}

} // namespace proof
