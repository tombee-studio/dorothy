/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/condition.hpp"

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

void relevant(const Condition &c, std::set<int> &ids, vector<Lin> &rows, vector<Lin> &different) {
    vector<std::pair<const Lin *, vector<Lin> *>> facts; // with where they go; null when used
    for (auto list : {&c.known.le, &c.against.le}) for (auto &l : *list) facts.push_back({&l, &rows});
    for (auto list : {&c.known.ne, &c.against.ne}) for (auto &l : *list) facts.push_back({&l, &different});
    for (bool grown = true; grown;) {
        grown = false;
        for (auto &fact : facts) {
            if (!fact.second) continue;
            const Lin &l = *fact.first;
            bool touches = l.is_constant();
            for (auto &term : l.terms) touches = touches || ids.count(term.first);
            if (!touches) continue;
            grown = true;
            for (auto &term : l.terms) ids.insert(term.first);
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
