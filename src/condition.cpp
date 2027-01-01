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

} // namespace proof
