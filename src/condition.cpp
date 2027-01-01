/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/condition.hpp"

#include <algorithm>

namespace proof {

using namespace linear;

Verdict conclude(const Condition &c, Verdict v) {
    if (v.kind == Verdict::PROVED) return v;
    string reason = c.vague;
    const auto about = atoms_about(c);
    for (auto among : std::initializer_list<const std::set<int> *>{&about, &v.involved})
        for (int id : *among) if (reason.empty() && !(c.replaced && c.replaced->count(id))) reason = c.atoms[id].tag;
    if (reason.empty()) reason = c.doubt;
    if (reason.empty()) return v;
    v.kind = Verdict::UNPROVED;
    v.reason = reason;
    return v;
}

std::set<int> atoms_about(const Condition &c) {
    std::set<int> ids = c.subject;
    for (auto list : {&c.against.le, &c.against.ne})
        for (auto &l : *list) for (auto &term : l.terms) ids.insert(term.first);
    if (c.range) for (auto &term : c.range->e.terms) ids.insert(term.first);
    return ids;
}

Limits limits_of(const vector<int> &factors, const std::function<Limits(int)> &limits) {
    auto times = [](const Limits &a, const Limits &b) {
        const auto ends = std::minmax({a.low * b.low, a.low * b.high, a.high * b.low, a.high * b.high});
        auto shortened = [](Wide n) { return n > LLONG_MAX ? kUnlimited : n < LLONG_MIN ? -kUnlimited : n; };
        return Limits{shortened(ends.first), shortened(ends.second)};
    };
    Limits all{1, 1};
    for (size_t i = 0, next; i < factors.size(); i = next) {
        const Limits one = limits(factors[i]);
        Limits power = one;
        for (next = i + 1; next < factors.size() && factors[next] == factors[i]; ++next) power = times(power, one);
        if ((next - i) % 2 == 0) power.low = std::max<Wide>(power.low, 0);
        all = times(all, power);
    }
    return all;
}

void relevant(const Condition &c, std::set<int> &ids, vector<Lin> &rows, vector<Lin> &different) {
    auto add = [&](int id) { ids.insert(id); ids.insert(c.atoms[id].factors.begin(), c.atoms[id].factors.end()); };
    for (int id : std::set<int>(ids)) add(id);
    vector<std::pair<const Lin *, vector<Lin> *>> facts; // with where they go; null when used
    for (auto list : {&c.known.le, &c.against.le}) for (auto &l : *list) facts.push_back({&l, &rows});
    for (auto list : {&c.known.ne, &c.against.ne}) for (auto &l : *list) facts.push_back({&l, &different});
    for (bool grown = true; grown;) {
        grown = false;
        for (auto &fact : facts) {
            if (!fact.second) continue;
            const Lin &l = *fact.first;
            bool touches = l.is_constant();
            for (auto &term : l.terms) {
                touches = touches || ids.count(term.first);
                for (int factor : c.atoms[term.first].factors) touches = touches || ids.count(factor);
            }
            if (!touches) continue;
            grown = true;
            for (auto &term : l.terms) add(term.first);
            fact.second->push_back(l);
            fact.second = nullptr;
        }
    }
    for (int id : ids) {
        auto &atom = c.atoms[id];
        if (atom.low > kNoLow) rows.push_back(combine(number(atom.low), linear::atom(id), -1));
        if (atom.high < kNoHigh) rows.push_back(combine(number(-atom.high), linear::atom(id), 1));
    }
}

// Whether the accesses are certainly about different elements. This only looks
// for differences that are constant.
static bool apart(const ElementAccess &a, const ElementAccess &b) {
    auto differ = [](const Lin &a, const Lin &b) { return a.constant != b.constant && a.terms == b.terms; };
    return a.memory != b.memory || differ(a.array, b.array) ||
           (a.kind != ElementAccess::LOSE && b.kind != ElementAccess::LOSE && differ(a.index, b.index));
}

Accesses relevant_accesses(const Condition &c, std::set<int> &ids) {
    if (!c.known.elements) return {};
    const Accesses &all = *c.known.elements;
    // The value of a read only matters if something else depends on it.
    std::set<int> used;
    auto add = [&](std::set<int> &to, int id) { to.insert(id); to.insert(c.atoms[id].factors.begin(), c.atoms[id].factors.end()); };
    for (int id : atoms_about(c)) add(used, id);
    for (int id : c.shown) add(used, id);
    for (auto list : {&c.known.le, &c.known.ne}) for (auto &l : *list) for (auto &term : l.terms) add(used, term.first);
    for (int id : ids) used.insert(id); // such as an integer that became a floating-point number
    vector<bool> active(all.size());
    size_t end = 0; // after the last one that is active
    auto use = [&](const ElementAccess &access) {
        for (auto l : {&access.array, &access.index, &access.value}) for (auto &term : l->terms) add(used, term.first);
    };
    for (bool grown = true; grown;) {
        grown = false;
        for (size_t i = all.size(); i-- > 0;) {
            auto &value = all[i].value;
            if (active[i] || (all[i].kind != ElementAccess::READ && i >= end)) continue;
            if (all[i].kind == ElementAccess::READ && value.terms.size() == 1 && value == linear::atom(value.terms.begin()->first) &&
                !used.count(value.terms.begin()->first)) continue;
            active[i] = grown = true;
            if (all[i].kind == ElementAccess::READ) end = std::max(end, i + 1);
            use(all[i]);
        }
    }
    // A read only tells something together with another access to the element.
    vector<bool> paired(all.size());
    for (size_t i = 0; i < end; ++i) {
        if (!active[i] || all[i].kind != ElementAccess::READ) continue;
        for (size_t j = 0; j < i; ++j)
            if (active[j] && all[j].kind != ElementAccess::LOSE && !apart(all[i], all[j])) paired[i] = paired[j] = true;
    }
    for (size_t i = 0; i < end; ++i) // and what may have happened to it in between
        if (all[i].kind != ElementAccess::READ)
            for (size_t j = i + 1; j < end && !paired[i]; ++j)
                paired[i] = paired[j] && all[j].kind == ElementAccess::READ && !apart(all[i], all[j]);
    Accesses out;
    std::set<int> atoms;
    bool touches = false;
    for (size_t i = 0; i < end; ++i) {
        if (!active[i] || !paired[i]) continue;
        out.push_back(all[i]);
        std::set<int> own;
        for (auto l : {&all[i].array, &all[i].index, &all[i].value}) for (auto &term : l->terms) add(own, term.first);
        touches = touches || (own.empty() && all[i].kind == ElementAccess::READ); // it may be impossible
        for (int id : own) touches = touches || ids.count(id);
        atoms.insert(own.begin(), own.end());
    }
    if (!touches) return {};
    ids.insert(atoms.begin(), atoms.end());
    return out;
}

} // namespace proof
