/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/real_prover.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace proof {

using namespace linear;

static const size_t kMostNumbers = 32;  // that impossible() compares with each other
static const int kMostIntegerPairs = 12; // for which it asks about integers

bool about_reals(const Condition &c) {
    if (c.known.reals.empty()) return false;
    for (int id : atoms_about(c)) if (c.atoms[id].real.kind != Real::NONE) return true;
    return false;
}

void add_parts(const vector<Atom> &atoms, int id, std::set<int> &ids) {
    if (id < 0 || !ids.insert(id).second) return;
    auto &real = atoms[id].real;
    add_parts(atoms, real.a, ids);
    add_parts(atoms, real.b, ids);
    for (auto &term : real.integer.terms) ids.insert(term.first);
}

vector<RealFact> relevant_reals(const Condition &c, std::set<int> &ids, vector<Lin> &rows, vector<Lin> &different) {
    for (int id : std::set<int>(ids)) { ids.erase(id); add_parts(c.atoms, id, ids); }
    vector<std::set<int>> parts;
    for (auto &fact : c.known.reals) {
        parts.push_back({});
        add_parts(c.atoms, fact.a, parts.back());
        add_parts(c.atoms, fact.b, parts.back());
    }
    vector<bool> used(parts.size());
    for (bool grown = true; grown;) {
        grown = false;
        rows.clear(); different.clear();
        relevant(c, ids, rows, different);
        for (size_t i = 0; i < parts.size(); ++i) {
            if (used[i]) continue;
            bool touches = false;
            // A constant does not connect the facts about it.
            for (int id : parts[i]) touches = touches || (ids.count(id) && c.atoms[id].real.kind != Real::CONSTANT);
            bool constant = true;
            for (int id : parts[i]) constant = constant && c.atoms[id].real.kind == Real::CONSTANT;
            if (!touches && !constant) continue;
            used[i] = grown = true;
            ids.insert(parts[i].begin(), parts[i].end());
        }
    }
    vector<RealFact> facts;
    for (size_t i = 0; i < used.size(); ++i) if (used[i]) facts.push_back(c.known.reals[i]);
    return facts;
}

vector<RealFact> relevant_facts(const Condition &c, std::set<int> &ids, vector<Lin> &rows, vector<Lin> &different) {
    rows.clear(); different.clear();
    if (about_reals(c)) return relevant_reals(c, ids, rows, different);
    relevant(c, ids, rows, different);
    return {};
}

bool calculates(const vector<Atom> &atoms, const std::set<int> &ids) {
    for (int id : ids) {
        const auto kind = atoms[id].real.kind;
        if (kind != Real::ANY && kind != Real::CONSTANT) return true;
    }
    return false;
}

// ===== The order of numbers =====

namespace {

// What is known about the order of some numbers that are not NaN.
class Order {
    enum Relation : char { NOTHING, AT_MOST, LESS };
    const vector<Atom> &atoms;
    vector<int> ids;
    vector<bool> number; // not NaN
    vector<vector<Relation>> known;
    bool wrong = false;

    const Real &real(size_t i) const { return atoms[ids[i]].real; }
    size_t place(int id) {
        for (size_t i = 0; i < ids.size(); ++i) if (ids[i] == id) return i;
        ids.push_back(id);
        if (atoms[id].real.kind == Real::ROUNDED) place(atoms[id].real.a);
        return place(id);
    }
    bool add(size_t a, size_t b, Relation relation) { // returns whether it is new
        if (known[a][b] >= relation) return false;
        known[a][b] = relation;
        return true;
    }
    bool single(size_t i) const {
        auto &r = real(i);
        return r.kind == Real::ROUNDED || ((r.kind == Real::ANY || r.kind == Real::INTEGER) && r.single) ||
               (r.kind == Real::CONSTANT && (double)(float)r.value == r.value);
    }
    void add_integers(const vector<Lin> &rows, const vector<Lin> &different) {
        int questions = kMostIntegerPairs;
        auto always = [&](const Lin &l) { // l <= 0
            try {
                auto more = rows;
                more.push_back(combine(number_(1), l, -1));
                Model unused;
                return solve(more, different, unused) == IMPOSSIBLE;
            } catch (const TooComplex &) { return false; }
        };
        for (size_t i = 0; i < ids.size(); ++i) {
            if (real(i).kind != Real::INTEGER) continue;
            const Lin &l = real(i).integer;
            // These integers, and the next ones, are not changed by rounding.
            const double exact = real(i).single ? 1 << 23 : 1LL << 52;
            for (size_t j = 0; j < ids.size(); ++j) {
                if (j == i || questions <= 0) continue;
                if (real(j).kind == Real::CONSTANT && std::fabs(real(j).value) < exact) {
                    questions--;
                    const long long down = (long long)std::floor(real(j).value), up = (long long)std::ceil(real(j).value);
                    if (always(combine(number_(down + 1), l, -1))) add(j, i, LESS);
                    else if (down == up && always(combine(number_(down), l, -1))) add(j, i, AT_MOST);
                    if (always(combine(l, number_(up - 1), -1))) add(i, j, LESS);
                    else if (down == up && always(combine(l, number_(up), -1))) add(i, j, AT_MOST);
                }
                if (real(j).kind == Real::INTEGER && real(j).single == real(i).single) {
                    questions--;
                    try { if (always(combine(l, real(j).integer, -1))) add(i, j, AT_MOST); } catch (const TooComplex &) {}
                }
            }
        }
    }
    static Lin number_(long long n) { return linear::number(n); }
    bool close() { // returns whether something is new
        bool any = false;
        const size_t n = ids.size();
        for (size_t k = 0; k < n; ++k)
            for (size_t i = 0; i < n; ++i) {
                if (!known[i][k]) continue;
                for (size_t j = 0; j < n; ++j)
                    if (known[k][j]) any |= add(i, j, std::max(known[i][k], known[k][j]));
            }
        return any;
    }
    // Rounding keeps the order, and does not change what a `float` can hold.
    bool add_rounded() {
        bool any = false;
        for (size_t i = 0; i < ids.size(); ++i) {
            if (real(i).kind != Real::ROUNDED) continue;
            const size_t from = place(real(i).a);
            for (size_t j = 0; j < ids.size(); ++j) {
                if (!number[i] || !number[j] || !single(j)) continue;
                const size_t other = real(j).kind == Real::ROUNDED ? place(real(j).a) : j;
                if (known[from][other]) any |= add(i, j, AT_MOST);
                if (known[other][from]) any |= add(j, i, AT_MOST);
            }
        }
        return any;
    }

public:
    Order(const vector<Atom> &atoms, const vector<RealFact> &facts, const vector<Lin> &rows, const vector<Lin> &different) : atoms(atoms) {
        for (auto &fact : facts) { place(fact.a); place(fact.b); }
        const size_t n = ids.size();
        if (n > kMostNumbers) return;
        number.resize(n);
        known.assign(n, vector<Relation>(n, NOTHING));
        for (size_t i = 0; i < n; ++i) {
            auto &r = real(i);
            number[i] = r.kind == Real::INTEGER || (r.kind == Real::CONSTANT && !std::isnan(r.value));
        }
        // NaN is not equal to, less than or greater than anything.
        for (auto &fact : facts)
            if (fact.holds) for (int id : {fact.a, fact.b}) {
                const size_t i = place(id);
                if (real(i).kind == Real::CONSTANT && std::isnan(real(i).value)) wrong = true;
                number[i] = true;
            }
        for (bool grown = true; grown;) {
            grown = false;
            for (size_t i = 0; i < n; ++i) {
                if (real(i).kind != Real::ROUNDED) continue;
                const size_t from = place(real(i).a);
                if (number[i] == number[from]) continue;
                number[i] = number[from] = grown = true;
            }
        }
        for (size_t i = 0; i < n; ++i) {
            if (!number[i]) continue;
            known[i][i] = AT_MOST;
            for (size_t j = 0; j < n; ++j) {
                if (real(j).kind != Real::CONSTANT || !number[j]) continue;
                const double value = real(j).value;
                if (std::isinf(value)) value > 0 ? add(i, j, AT_MOST) : add(j, i, AT_MOST);
                if (real(i).kind != Real::CONSTANT) continue;
                if (real(i).value < value) add(i, j, LESS);
                if (real(i).value == value) { add(i, j, AT_MOST); add(j, i, AT_MOST); }
            }
        }
        for (auto &fact : facts) {
            const size_t a = place(fact.a), b = place(fact.b);
            if (!number[a] || !number[b]) continue; // true if one of them is NaN
            if (fact.op == RealFact::EQ) {
                if (fact.holds) { add(a, b, AT_MOST); add(b, a, AT_MOST); }
            } else {
                const bool less = (fact.op == RealFact::LT) == fact.holds;
                add(fact.holds ? a : b, fact.holds ? b : a, less ? LESS : AT_MOST);
            }
        }
        add_integers(rows, different);
        while (close() | add_rounded()) {}
        for (size_t i = 0; i < n; ++i) wrong = wrong || known[i][i] == LESS;
        for (auto &fact : facts) {
            if (fact.op != RealFact::EQ || fact.holds) continue;
            const size_t a = place(fact.a), b = place(fact.b);
            wrong = wrong || (known[a][b] && known[b][a]);
        }
    }
    bool impossible() const { return wrong; }
};

} // namespace

bool impossible(const vector<Atom> &atoms, const vector<RealFact> &facts, const vector<Lin> &rows, const vector<Lin> &different) {
    return Order(atoms, facts, rows, different).impossible();
}

// ===== Z3 =====

static const char *const kDouble = "(_ FloatingPoint 11 53)", *const kFloat = "(_ FloatingPoint 8 24)";
static string to_double(const string &number) { return "((_ to_fp 11 53) RNE " + number + ")"; }

static string bits_of(double value) {
    uint64_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    char text[24];
    std::snprintf(text, sizeof(text), "#x%016llx", (unsigned long long)bits);
    return "((_ to_fp 11 53) " + string(text) + ")";
}

string real_to_smt(const vector<Atom> &atoms, int id, const string &name, const std::map<int, string> &names) {
    auto &real = atoms[id].real;
    auto defined = [&](const string &value) { return "(define-fun " + name + " () " + kDouble + " " + value + ")\n"; };
    auto operation = [&](const char *op) { return defined(string("(") + op + " RNE " + names.at(real.a) + " " + names.at(real.b) + ")"); };
    switch (real.kind) {
        case Real::CONSTANT: return defined(std::isnan(real.value) ? "(_ NaN 11 53)" : bits_of(real.value));
        case Real::ROUNDED: return defined(to_double("((_ to_fp 8 24) RNE " + names.at(real.a) + ")"));
        case Real::ADD: return operation("fp.add");
        case Real::SUB: return operation("fp.sub");
        case Real::MUL: return operation("fp.mul");
        case Real::DIV: return operation("fp.div");
        default: break;
    }
    if (!real.single) return "(declare-const " + name + " " + kDouble + ")\n";
    return "(declare-const s" + name + " " + kFloat + ")\n" + defined(to_double("s" + name));
}

string real_to_smt(const RealFact &fact, const std::map<int, string> &names) {
    const char *const ops[] = {"fp.eq", "fp.lt", "fp.leq"};
    const string text = string("(") + ops[fact.op] + " " + names.at(fact.a) + " " + names.at(fact.b) + ")";
    return "(assert " + (fact.holds ? text : "(not " + text + ")") + ")\n";
}

string integers_to_smt(const vector<Atom> &atoms, const std::set<int> &ids, const std::map<int, string> &names,
                       const std::function<string(const Lin &)> &text_of) {
    // Z3 can convert integers, but takes very long for it. Instead, it is told
    // that rounding keeps the order.
    string script;
    vector<int> integers;
    std::set<long long> exact{0}; // integers that are compared with, and the next ones
    for (int id : ids) {
        auto &real = atoms[id].real;
        if (real.kind == Real::INTEGER) integers.push_back(id);
        if (real.kind != Real::CONSTANT || !(std::fabs(real.value) < (1 << 23))) continue;
        for (double value : {std::floor(real.value), std::ceil(real.value)})
            for (int next : {-1, 0, 1}) exact.insert((long long)value + next);
    }
    for (size_t i = 0; i < integers.size(); ++i) {
        auto &real = atoms[integers[i]].real;
        const string &name = names.at(integers[i]), integer = text_of(real.integer);
        Wide low = real.integer.constant, high = low;
        bool limited = true;
        for (auto &term : real.integer.terms) {
            auto &atom = atoms[term.first];
            limited = limited && atom.factors.empty() && std::abs(term.second) < (1LL << 40);
            if (!limited) break;
            const Wide a = term.second * atom.lowest(), b = term.second * atom.highest();
            low += std::min(a, b); high += std::max(a, b);
        }
        low = limited ? std::max<Wide>(low, LLONG_MIN) : (Wide)LLONG_MIN;
        high = limited ? std::min<Wide>(high, LLONG_MAX) : (Wide)LLONG_MAX;
        auto rounded = [&](Wide n) { return bits_of(real.single ? (double)(float)(long long)n : (double)(long long)n); };
        if (low <= high) script += "(assert (and (fp.leq " + rounded(low) + " " + name + ") (fp.leq " + name + " " + rounded(high) + ")))\n";
        for (long long n : exact) {
            const string value = text_of(linear::number(n)), same = bits_of((double)n);
            script += "(assert (and (=> (<= " + integer + " " + value + ") (fp.leq " + name + " " + same + ")) (=> (>= " + integer + " " + value +
                      ") (fp.geq " + name + " " + same + "))))\n";
        }
        for (size_t j = 0; j < integers.size(); ++j)
            if (i != j && atoms[integers[j]].real.single == real.single)
                script += "(assert (=> (<= " + integer + " " + text_of(atoms[integers[j]].real.integer) + ") (fp.leq " + name + " " + names.at(integers[j]) + ")))\n";
    }
    return script;
}

} // namespace proof
