/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/linear_prover.hpp"
#include "../include/condition_text.hpp"
#include "../include/quantifiers.hpp"
#include "../include/real_prover.hpp"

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
// Unless `real`, the value of a product is the one that is in the model.
static bool exact(const vector<Atom> &atoms, const Lin &l, const Model &model, Wide &sum, bool real = true) {
    sum = l.constant;
    for (auto &term : l.terms) {
        Wide value = term.second;
        const vector<int> itself{term.first}, &factors = atoms[term.first].factors;
        for (int id : factors.empty() || !real ? itself : factors) {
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

// Like solve(), for conditions with the products in `products`. `found` is set if
// there is an example in `model`. Unless the answer is POSSIBLE, it is wrong about
// a product.
static Answer solve_products(const Condition &c, const vector<int> &products, const vector<Lin> &rows, const vector<Lin> &different, Model &model, bool *found) {
    if (products.empty()) {
        const Answer answer = solve(rows, different, model);
        *found = answer == POSSIBLE;
        return answer;
    }
    Answer answer = UNSURE;
    try {
        auto more = product_facts(c, products, rows, different);
        more.insert(more.end(), rows.begin(), rows.end());
        answer = solve(more, different, model);
    } catch (const TooComplex &) {}
    if (answer == UNSURE) try { answer = solve(rows, different, model); } catch (const TooComplex &) {}
    *found = answer == POSSIBLE;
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
        if (solve(fixed, different, model) == POSSIBLE && satisfied(c.atoms, rows, different, model)) return *found = true, POSSIBLE;
    } catch (const TooComplex &) {}
    model = first;
    return UNSURE;
}

// How much is solved for one question because elements may be the same. With
// products, each time takes longer and counts as kProductCases.
static const int kMostCases = 48, kProductCases = 4;
static int most_cases(const Condition &c) { return c.brief ? kProductCases : kMostCases; }

// The first read whose value in the example is not the one of the element, and
// the access that gives the element its value. Returns false if all are right.
// Throws if the numbers are too large.
static bool wrong_read(const Condition &c, const Accesses &accesses, const Model &model, bool real, size_t &before, size_t &now) {
    auto number = [&](const Lin &l) {
        Wide value;
        if (!exact(c.atoms, l, model, value, real)) throw TooComplex();
        return value;
    };
    vector<std::pair<Wide, Wide>> places;
    for (auto &access : accesses) places.push_back({number(access.array), number(access.index)});
    for (now = 0; now < accesses.size(); ++now) {
        if (accesses[now].kind != ElementAccess::READ) continue;
        before = now;
        bool known = false;
        while (before > 0 && !known) {
            --before;
            if (accesses[before].memory != accesses[now].memory) continue;
            if (accesses[before].kind == ElementAccess::LOSE) {
                if (places[before].first == places[now].first) break;
            } else {
                known = places[before] == places[now];
            }
        }
        if (known && number(accesses[before].value) != number(accesses[now].value)) return true;
    }
    return false;
}

// Like solve_products(), but each read must also give the value that the element
// has. Cases are only told apart where the example is wrong about it. That also
// helps if the example is wrong about a product. The facts of one of `never` do
// not hold together.
static Answer solve_with(const Condition &c, const vector<int> &products, const Accesses &accesses, const vector<Lin> &rows, const vector<Lin> &different, Model &model, int &cases, const vector<Facts> &never = {}) {
    if (cases <= 0) return UNSURE;
    cases -= products.empty() ? 1 : kProductCases;
    bool found = false;
    const Answer answer = solve_products(c, products, rows, different, model, &found);
    if (answer == IMPOSSIBLE || !found) return answer;
    size_t before, now;
    if (!wrong_read(c, accesses, model, answer == POSSIBLE, before, now)) {
        for (auto &facts : never) {
            bool all = true;
            Wide value;
            for (auto &l : facts.le) all = all && exact(c.atoms, l, model, value, answer == POSSIBLE) && value <= 0;
            for (auto &l : facts.ne) all = all && exact(c.atoms, l, model, value, answer == POSSIBLE) && value != 0;
            if (!all) continue;
            bool unsure = false; // one of them has to be wrong
            auto possible = [&](const vector<Lin> &wrong) {
                auto more = rows;
                more.insert(more.end(), wrong.begin(), wrong.end());
                const Answer answer = solve_with(c, products, accesses, more, different, model, cases, never);
                unsure = unsure || answer == UNSURE;
                return answer == POSSIBLE;
            };
            for (auto &l : facts.le) if (possible({combine(number(1), l, -1)})) return POSSIBLE;
            for (auto &l : facts.ne) if (possible({l, scaled(l, -1)})) return POSSIBLE;
            return unsure ? UNSURE : IMPOSSIBLE;
        }
        return answer;
    }
    // Either the values are equal, or the places are not, or the element was
    // changed in between. There is no other case.
    const ElementAccess &a = accesses[before], &b = accesses[now];
    bool unsure = false;
    auto possible = [&](const vector<Lin> &zeros, const vector<Lin> &others) {
        auto more = rows, unequal = different;
        for (auto &l : zeros) { more.push_back(l); more.push_back(scaled(l, -1)); }
        unequal.insert(unequal.end(), others.begin(), others.end());
        const Answer answer = solve_with(c, products, accesses, more, unequal, model, cases, never);
        unsure = unsure || answer == UNSURE;
        return answer == POSSIBLE;
    };
    const Lin array = combine(a.array, b.array, -1), index = combine(a.index, b.index, -1);
    if (possible({combine(a.value, b.value, -1)}, {})) return POSSIBLE;
    if (!array.is_constant() && possible({}, {array})) return POSSIBLE;
    if (!index.is_constant() && possible({}, {index})) return POSSIBLE;
    for (size_t i = before + 1; i < now; ++i) {
        auto &change = accesses[i];
        if (change.kind == ElementAccess::READ || change.memory != b.memory) continue;
        vector<Lin> same{combine(change.array, b.array, -1)};
        if (change.kind == ElementAccess::WRITE) same.push_back(combine(change.index, b.index, -1));
        if (possible(same, {})) return POSSIBLE;
    }
    return unsure ? UNSURE : IMPOSSIBLE;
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
        // Solves it for the atoms in `all`, to which those of related facts are added.
        auto ask = [&](std::set<int> &all, const Accesses &accesses) {
            vector<Lin> rows, different;
            relevant(c, all, rows, different);
            const auto products = products_in(c, all);
            std::set<int> wide;
            for (int id : all) if (below ? c.atoms[id].low <= kNoLow : c.atoms[id].high >= kNoHigh) wide.insert(id);
            if (distances && (wide.empty() || !products.empty())) return UNSURE;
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
            auto rewritten = accesses;
            for (auto &access : rewritten)
                for (auto l : {&access.array, &access.index, &access.value}) *l = written(*l, l->constant);
            int cases = most_cases(c);
            const Answer answer = solve_with(c, products, rewritten, rows, different, model, cases);
            if (answer != POSSIBLE) return answer;
            for (int id : all) {
                if (!c.atoms[id].factors.empty()) continue;
                Wide value = model[id];
                if (distances && wide.count(id)) value = below ? end + value : end - value;
                if (value < LLONG_MIN || value > LLONG_MAX) return UNSURE;
                model[id] = (long long)value;
            }
            return answer;
        };
        Answer answer = ask(ids, {});
        if (answer == IMPOSSIBLE) return answer;
        if (answer == POSSIBLE || !products_in(c, ids).empty()) {
            auto all = ids;
            const auto accesses = relevant_accesses(c, all);
            if (!accesses.empty()) answer = ask(all, accesses);
        }
        if (answer != UNSURE) return answer;
    } catch (const TooComplex &) {}
    if (!c.wants_example || products_in(c, ids).empty()) return UNSURE;
    auto all = ids;
    const auto accesses = relevant_accesses(c, all);
    vector<Lin> rows, different;
    relevant(c, all, rows, different);
    for (int attempt : {0, 1, 2}) { // all factors large, all small, or some of each
        model.clear();
        bool large = attempt != 1;
        for (int id : all) {
            if (!c.atoms[id].factors.empty()) continue;
            const Limits known = known_limits(c.atoms, rows, different, id);
            const Wide value = large ? known.high : known.low;
            if (value < LLONG_MIN || value > LLONG_MAX) return UNSURE; // the facts are impossible
            model[id] = (long long)value;
            if (attempt == 2) large = !large;
        }
        Wide value;
        if (satisfied(c.atoms, rows, different, model) && exact(c.atoms, e, model, value) && (below ? value < limit : value > limit)) {
            size_t before, now;
            try { if (!wrong_read(c, accesses, model, true, before, now)) return POSSIBLE; } catch (const TooComplex &) {}
        }
    }
    return UNSURE;
}

static Verdict prove_integers(const Condition &c) {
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
    Model model;
    Answer answer = UNSURE;
    auto ask = [&](std::set<int> &all, const Accesses &accesses) {
        vector<Lin> rows, different;
        relevant(c, all, rows, different);
        int cases = most_cases(c);
        return solve_with(c, products_in(c, all), accesses, rows, different, model, cases);
    };
    try {
        answer = ask(ids, {});
        if (answer == POSSIBLE || (answer == UNSURE && !products_in(c, ids).empty())) {
            // The elements of arrays may still rule out every example. They do not
            // become `involved`: there is an example with them.
            auto all = ids;
            const auto accesses = relevant_accesses(c, all);
            if (!accesses.empty()) answer = ask(all, accesses);
        }
    } catch (const TooComplex &) { answer = UNSURE; } // the numbers became too large
    Verdict found = verdict(answer, ids, model);
    if (found.kind == Verdict::UNPROVED && !products_in(c, ids).empty()) found.reason = kProduct;
    return found;
}

// ===== Universal facts =====

// Most of the facts in `never` have only one that is not known to hold. That one is
// wrong, which needs no cases. Returns false if the rows are impossible.
static bool use_certain(Grounded &g) {
    vector<Facts> open;
    auto impossible = [&](const vector<Lin> &more) {
        auto rows = g.rows;
        rows.insert(rows.end(), more.begin(), more.end());
        Model unused;
        try { return solve(rows, {}, unused) == IMPOSSIBLE; } catch (const TooComplex &) { return false; }
    };
    for (auto &facts : g.never) {
        Facts rest;
        for (auto &l : facts.le) if (!impossible({combine(number(1), l, -1)})) rest.le.push_back(l);
        for (auto &l : facts.ne) if (!impossible({l, scaled(l, -1)})) rest.ne.push_back(l);
        if (rest.le.size() + rest.ne.size() > 1) { open.push_back(rest); continue; }
        if (rest.le.empty() && rest.ne.empty()) return false;
        for (auto &l : rest.le) g.rows.push_back(combine(number(1), l, -1));
        for (auto &l : rest.ne) { g.rows.push_back(l); g.rows.push_back(scaled(l, -1)); }
    }
    g.never = open;
    return true;
}

// `plain` is the answer without the universal facts.
static Verdict with_universals(const Condition &c, const Verdict &plain) {
    Grounded g;
    if (!ground(c, g)) return plain;
    const Facts none;
    const Condition compact(g.atoms, none);
    vector<int> products;
    for (size_t i = 0; i < g.atoms.size(); ++i) if (!g.atoms[i].factors.empty()) products.push_back((int)i);
    vector<vector<Lin>> questions{{}}; // the goal fails in one of these ways
    if (g.range) {
        questions.clear();
        auto add = [&](const Lin &l, Wide constant) { // what does not fit cannot be asked here
            Lin row = l;
            row.constant = in_range(constant);
            questions.push_back({row});
        };
        const Lin &e = g.range->e;
        add(e, (Wide)e.constant - g.range->low + 1);
        add(scaled(e, -1), (Wide)g.range->high + 1 - e.constant);
    }
    Verdict v = plain;
    v.kind = Verdict::UNPROVED;
    if (plain.kind == Verdict::VIOLATED) v.reason = "it depends on a 'forall' or 'exists' that the compiler cannot decide";
    const auto rows = g.rows;
    bool proved = use_certain(g);
    // What is known about all numbers of a range may be about an integer that became a floating-point number.
    if (proved && !g.reals.empty() && impossible(g.atoms, g.reals, g.rows, g.different)) proved = false; // the facts are impossible
    if (proved) {
        for (auto &question : questions) {
            auto more = g.rows;
            more.insert(more.end(), question.begin(), question.end());
            Model unused;
            int cases = most_cases(c) / 2; // these have more facts
            if (solve_with(compact, products, g.elements, more, g.different, unused, cases, g.never) != IMPOSSIBLE) { proved = false; break; }
        }
    } else {
        proved = true;
    }
    if (proved) {
        v = Verdict();
        v.kind = Verdict::PROVED;
        return v;
    }
    if (!c.wants_example || plain.kind != Verdict::VIOLATED) return v;
    // All universal facts hold where their ranges are empty.
    for (auto &question : questions) {
        auto more = rows;
        more.insert(more.end(), question.begin(), question.end());
        more.insert(more.end(), g.empty.begin(), g.empty.end());
        Model model;
        int cases = most_cases(c);
        if (solve_with(compact, products, g.elements, more, g.different, model, cases) != POSSIBLE) continue;
        v = Verdict();
        v.kind = Verdict::VIOLATED;
        v.involved = g.involved;
        for (size_t i = 0; i < g.original.size(); ++i)
            if (g.original[i] >= 0 && g.atoms[i].factors.empty()) v.example[g.original[i]] = value_in(atom((int)i), model);
        return v;
    }
    return v;
}

// Without the universal facts.
static Verdict without_universals(const Condition &c) {
    if (!about_reals(c)) return prove_integers(c);
    auto ids = atoms_about(c);
    vector<Lin> rows, different;
    const auto reals = relevant_reals(c, ids, rows, different);
    Verdict found;
    found.kind = Verdict::PROVED;
    if (impossible(c.atoms, reals, rows, different)) return found;
    found = prove_integers(c);
    if (found.kind != Verdict::VIOLATED) return found;
    // The example says nothing about the floating-point numbers.
    found.kind = Verdict::UNPROVED;
    found.example.clear();
    found.reason = "it uses floating-point numbers";
    return found;
}

Verdict LinearProver::prove(const Condition &c) const {
    if (condition_log) write_condition(*condition_log, c);
    const Verdict plain = without_universals(c);
    if (c.known.universals.empty() || c.ignores_universals || plain.kind == Verdict::PROVED) return plain;
    try { return with_universals(c, plain); } catch (const TooComplex &) {} // the numbers became too large
    Verdict v = plain;
    v.kind = Verdict::UNPROVED;
    v.reason = kTooComplex;
    return v;
}

} // namespace proof
