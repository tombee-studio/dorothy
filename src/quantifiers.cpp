/* Copyright 2027(Tomoya Bansho@tomoya-kwansei) */
#include "../include/quantifiers.hpp"
#include "../include/real_prover.hpp"

#include <algorithm>

namespace proof {

using namespace linear;

static const size_t kMostInstances = 16; // of all universal facts in one question

static vector<const Lin *> parts_of(const ElementAccess &access) { return {&access.array, &access.index, &access.value}; }

vector<size_t> reached_universals(const Condition &c, std::set<int> &ids, std::set<int> &memories) {
    auto &universals = c.known.universals;
    vector<size_t> reached;
    vector<bool> done(universals.size());
    vector<Lin> unused;
    for (bool grown = true; grown;) {
        const size_t before = ids.size() + memories.size();
        relevant_facts(c, ids, unused, unused);
        if (c.known.elements) for (auto &access : *c.known.elements) {
            bool touches = memories.count(access.memory) > 0;
            for (auto l : parts_of(access)) for (auto &term : l->terms) touches = touches || ids.count(term.first);
            if (!touches) continue;
            memories.insert(access.memory);
            for (auto l : parts_of(access)) for (auto &term : l->terms) ids.insert(term.first);
        }
        grown = false;
        for (size_t i = 0; i < universals.size(); ++i) {
            auto &fact = *universals[i].fact;
            bool touches = fact.outer.empty();
            for (int id : fact.outer) touches = touches || ids.count(id);
            if (done[i] || !touches) continue;
            done[i] = grown = true;
            ids.insert(fact.outer.begin(), fact.outer.end());
            if (universals[i].usable) for (auto &one : fact.never) for (auto &read : one.reads) memories.insert(read.memory);
        }
        grown = grown || ids.size() + memories.size() != before;
    }
    for (size_t i = 0; i < done.size(); ++i) if (done[i]) reached.push_back(i);
    return reached;
}

namespace {

class Grounder {
    const Condition &c;
    Grounded &out;
    std::set<int> memories;
    std::map<int, int> numbers; // of the atoms in `out`
    std::map<vector<int>, int> products;
    struct Access { ElementAccess access; size_t position; };
    vector<Access> all;      // of `c`
    vector<Access> instances; // new ones, before the access at `position`
    // New atoms have numbers from here on until the end, where they are renumbered.
    const int kNew;
    vector<Atom> added;

    const Atom &atom_at(int id) const { return id < kNew ? c.atoms[id] : added[id - kNew]; }

    // ----- One number for each variable -----

    typedef std::map<int, Lin> Values; // of the atoms that belong to the universal fact
    // Returns false if it has an atom without a value.
    bool written(const Universal &fact, const Lin &l, const Values &values, Lin &result) {
        result = number(l.constant);
        for (auto &term : l.terms) {
            Lin value = atom(term.first);
            if (fact.owns(c.atoms, term.first)) {
                auto known = values.find(term.first);
                if (known != values.end()) value = known->second;
                else if (c.atoms[term.first].factors.empty() || !product(fact, c.atoms[term.first].factors, values, value)) return false;
            }
            result = combine(result, value, term.second);
        }
        return true;
    }
    // Only if all factors but one are constants, or if they are atoms.
    bool product(const Universal &fact, const vector<int> &factors, const Values &values, Lin &result) {
        long long constant = 1;
        vector<int> ids;
        Lin rest;
        for (int factor : factors) {
            Lin value;
            if (!written(fact, atom(factor), values, value)) return false;
            if (value.is_constant()) { constant = scaled(number(constant), value.constant).constant; continue; }
            rest = value;
            const bool single = value.terms.size() == 1 && value == atom(value.terms.begin()->first);
            auto &inner = atom_at(value.terms.begin()->first).factors;
            if (!single) ids.push_back(-1);
            else if (inner.empty()) ids.push_back(value.terms.begin()->first);
            else ids.insert(ids.end(), inner.begin(), inner.end());
        }
        if (ids.size() <= 1) { result = ids.empty() ? number(constant) : scaled(rest, constant); return true; }
        if (std::count(ids.begin(), ids.end(), -1)) return false;
        std::sort(ids.begin(), ids.end());
        auto known = products.find(ids);
        if (known == products.end()) {
            Atom a{"", kNoLow, kNoHigh};
            a.factors = ids;
            known = products.insert({ids, add(a)}).first;
        }
        result = scaled(atom(known->second), constant);
        return true;
    }
    int add(const Atom &a) {
        added.push_back(a);
        return kNew + (int)added.size() - 1;
    }

    static bool same_place(const ElementAccess &a, const ElementAccess &b) { return a.memory == b.memory && a.array == b.array && a.index == b.index; }
    static bool differ(const Lin &a, const Lin &b) { return a.constant != b.constant && a.terms == b.terms; }
    static bool may_change(const ElementAccess &change, const ElementAccess &read) {
        return change.kind != ElementAccess::READ && change.memory == read.memory && !differ(change.array, read.array) &&
               (change.kind == ElementAccess::LOSE || !differ(change.index, read.index));
    }
    // The value of an element at some moment. It is a new atom if no access tells it for sure.
    Lin value_of(ElementAccess read, size_t position, const Atom &like) {
        for (auto &other : instances) if (other.position == position && same_place(other.access, read)) return other.access.value;
        for (size_t i = position; i < all.size() && !may_change(all[i].access, read); ++i)
            if (all[i].access.kind == ElementAccess::READ && same_place(all[i].access, read)) return all[i].access.value;
        for (size_t i = position; i-- > 0;) {
            if (all[i].access.kind != ElementAccess::LOSE && same_place(all[i].access, read)) return all[i].access.value;
            if (may_change(all[i].access, read)) break;
        }
        read.value = atom(add(like));
        instances.push_back({read, position});
        return read.value;
    }

    // The numbers of a variable that are worth a try: those where the fact is about
    // an element that the condition looks at, and those that the fact itself gives.
    vector<Lin> candidates(const Universal &fact, size_t variable, const Values &values) {
        const int id = fact.bound[variable];
        vector<Lin> found;
        auto solve = [&](const Lin &l, const Lin &equal) { // l == equal
            auto mine = l.terms.find(id);
            if (mine == l.terms.end() || std::abs(mine->second) != 1) return;
            Lin rest = l, now;
            rest.terms.erase(id);
            if (!written(fact, rest, values, now)) return;
            const Lin value = scaled(combine(equal, now, -1), mine->second);
            if (std::find(found.begin(), found.end(), value) == found.end()) found.push_back(value);
        };
        bool indexed = false;
        for (auto &one : fact.never) for (auto &read : one.reads) {
            if (!read.index.terms.count(id)) continue;
            indexed = true;
            Lin array;
            const bool known = written(fact, read.array, values, array);
            for (auto list : {&all, &instances})
                for (size_t i = 0; i < list->size(); ++i) {
                    const ElementAccess access = (*list)[i].access;
                    if (access.memory == read.memory && access.kind != ElementAccess::LOSE && !(known && differ(array, access.array)))
                        solve(read.index, access.index);
                }
        }
        for (auto &one : fact.never)
            for (auto &l : one.le)
                if (l.terms.count(id) && std::count(one.le.begin(), one.le.end(), scaled(l, -1))) solve(l, Lin());
        if (!indexed) {
            Lin low, high; // they may depend on the variables before this one
            if (written(fact, fact.ranges[variable].first, values, low)) solve(atom(id), low);
            if (written(fact, fact.ranges[variable].second, values, high)) solve(combine(atom(id), number(1), 1), high);
        }
        return found;
    }
    void use(const Assumption &assumption, size_t variable, Values values, std::set<vector<Lin>> &used, size_t &left) {
        auto &fact = *assumption.fact;
        if (variable == fact.bound.size()) {
            vector<Lin> key;
            for (int id : fact.bound) key.push_back(values.at(id));
            if (!left || !used.insert(key).second) return;
            bool any = false;
            for (auto &one : fact.never) {
                // The bounds come first, so that no read is added for a number outside of them.
                Facts facts;
                bool usable = true;
                Values own = values;
                auto take = [&](const vector<Lin> &from, vector<Lin> &to, bool equal, bool ready) {
                    for (auto &l : from) {
                        Lin now;
                        if (!usable) return;
                        if (!written(fact, l, own, now)) { usable = ready ? false : usable; continue; }
                        if (!now.is_constant()) { if (ready) to.push_back(now); continue; }
                        usable = equal ? now.constant != 0 : now.constant <= 0; // or it holds anyway
                    }
                };
                take(one.le, facts.le.change(), false, false);
                take(one.ne, facts.ne.change(), true, false);
                for (auto &read : one.reads) {
                    ElementAccess now = read;
                    usable = usable && written(fact, read.array, own, now.array) && written(fact, read.index, own, now.index);
                    if (!usable) break;
                    const int id = read.value.terms.begin()->first;
                    own[id] = value_of(now, assumption.position, c.atoms[id]);
                }
                take(one.le, facts.le.change(), false, true);
                take(one.ne, facts.ne.change(), true, true);
                if (!usable) continue;
                any = true;
                out.never.push_back(facts);
            }
            if (any) left--;
            return;
        }
        for (auto &value : candidates(fact, variable, values)) {
            values[fact.bound[variable]] = value;
            use(assumption, variable + 1, values, used, left);
        }
    }

    // ----- The result -----

    Lin renumbered(const Lin &l) const {
        Lin now = number(l.constant);
        for (auto &term : l.terms) now.terms[numbers.at(term.first)] = term.second;
        return now;
    }
    void renumber(vector<Lin> &list) const { for (auto &l : list) l = renumbered(l); }

public:
    Grounder(const Condition &c, Grounded &out) : c(c), out(out), kNew((int)c.atoms.size()) {}

    bool run() {
        std::set<int> ids = atoms_about(c);
        ids.insert(c.shown.begin(), c.shown.end());
        const auto question = ids;
        const auto reached = reached_universals(c, ids, memories);
        if (reached.empty()) return false;
        // An example where the ranges are empty depends on nothing else in the facts.
        out.involved = question;
        vector<Lin> unused;
        for (size_t i : reached) {
            const Lin length = combine(c.known.universals[i].fact->ranges[0].second, c.known.universals[i].fact->ranges[0].first, -1);
            out.empty.push_back(length);
            for (auto &term : length.terms) out.involved.insert(term.first);
        }
        relevant(c, out.involved, unused, unused);

        for (size_t i = 0; c.known.elements && i < c.known.elements->size(); ++i) all.push_back({(*c.known.elements)[i], i});
        for (int id : ids) if (!c.atoms[id].factors.empty()) products[c.atoms[id].factors] = id;
        size_t left = kMostInstances;
        vector<std::set<vector<Lin>>> used(c.known.universals.size());
        for (size_t before = left + 1; before != left;) { // what was added may be worth a look as well
            before = left;
            for (size_t i : reached) {
                auto &assumption = c.known.universals[i];
                try { if (assumption.usable && !assumption.fact->never.empty()) use(assumption, 0, {}, used[i], left); } catch (const TooComplex &) {}
            }
        }

        out.reals = relevant_facts(c, ids, out.rows, out.different);
        for (int i = 0; i < (int)added.size(); ++i) {
            ids.insert(kNew + i);
            auto &a = added[i];
            if (!a.factors.empty()) for (int factor : a.factors) ids.insert(factor);
            if (a.factors.empty() && a.low > kNoLow) out.rows.push_back(combine(number(a.low), atom(kNew + i), -1));
            if (a.factors.empty() && a.high < kNoHigh) out.rows.push_back(combine(number(-a.high), atom(kNew + i), 1));
        }
        for (int id : ids) { // products come after their factors
            numbers[id] = (int)out.atoms.size();
            out.atoms.push_back(atom_at(id));
            out.original.push_back(id < kNew ? id : -1);
            for (int &factor : out.atoms.back().factors) factor = numbers.at(factor);
            Real &real = out.atoms.back().real; // what it is made of comes before it as well
            if (real.a >= 0) real.a = numbers.at(real.a);
            if (real.b >= 0) real.b = numbers.at(real.b);
            real.integer = renumbered(real.integer);
        }
        renumber(out.rows); renumber(out.different); renumber(out.empty);
        for (auto &fact : out.reals) { fact.a = numbers.at(fact.a); fact.b = numbers.at(fact.b); }
        for (auto &facts : out.never) { renumber(facts.le.change()); renumber(facts.ne.change()); }
        if (c.range) { out.range = c.range; out.range->e = renumbered(c.range->e); }
        auto put = [&](ElementAccess access) {
            if (!memories.count(access.memory)) return;
            for (auto l : {&access.array, &access.index, &access.value}) *l = renumbered(*l);
            out.elements.push_back(access);
        };
        for (size_t i = 0; i <= all.size(); ++i) {
            for (auto &read : instances) if (read.position == i) put(read.access);
            if (i < all.size()) put(all[i].access);
        }
        return true;
    }
};

} // namespace

bool ground(const Condition &c, Grounded &out) {
    if (c.known.universals.empty()) return false;
    return Grounder(c, out).run();
}

} // namespace proof
