/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/z3_prover.hpp"

#include "../include/diagnostic.hpp"
#include "../include/quantifiers.hpp"
#include "../include/real_prover.hpp"

namespace proof {

namespace {

// For conditions on floating-point numbers. Even `x * y <= 1.0` for numbers from 0 to
// 1 takes more work than other conditions, and many calculations are hopeless.
const unsigned kRealWork = 3000000; // see z3::Limits
const int kMostCalculations = 8;

string text_of(long long n) { // without calculating -n, which may not fit
    string digits = std::to_string(n);
    return n < 0 ? "(- " + digits.substr(1) + ")" : digits;
}

string text_of(const Lin &l, const std::map<int, string> &names) {
    if (l.is_constant()) return text_of(l.constant);
    string sum = "(+ " + text_of(l.constant);
    for (auto &term : l.terms) sum += " (* " + text_of(term.second) + " " + names.at(term.first) + ")";
    return sum + ")";
}

// The elements of the arrays at some moment: memory -> m0, m1, ...
typedef std::map<int, string> Memories;

string element(const ElementAccess &access, const Memories &memories, const std::map<int, string> &names) {
    return "(select (select " + memories.at(access.memory) + " " + text_of(access.array, names) + ") " + text_of(access.index, names) + ")";
}

// One assertion for each case. What the condition does not have is left out.
string universal_to_smt(const Condition &c, const Universal &fact, const Memories &memories, const std::map<int, string> &names) {
    string script;
    for (auto &one : fact.never) {
        auto all = names;
        string variables, facts;
        int count = 0;
        // Elements are written as what they are, and products as well.
        auto name = [&](const Lin &l) {
            for (auto &term : l.terms) {
                vector<int> ids = c.atoms[term.first].factors;
                ids.push_back(term.first); // after its factors
                for (int id : ids) {
                    if (!fact.owns(c.atoms, id)) continue;
                    string &text = all[id];
                    if (!text.empty()) continue;
                    auto &factors = c.atoms[id].factors;
                    if (factors.empty()) {
                        variables += "(" + (text = "b" + std::to_string(count++)) + " Int)";
                        continue;
                    }
                    string product = "(*";
                    for (int factor : factors) product += " " + all.at(factor);
                    all[id] = product + ")";
                }
            }
        };
        for (int id : fact.bound) name(linear::atom(id));
        for (auto &read : one.reads) {
            name(read.array); name(read.index);
            all[read.value.terms.begin()->first] = element(read, memories, all);
        }
        for (auto &l : one.le) { name(l); facts += " (<= " + text_of(l, all) + " 0)"; }
        for (auto &l : one.ne) { name(l); facts += " (not (= " + text_of(l, all) + " 0))"; }
        script += "(assert (forall (" + variables + ") (not (and true" + facts + "))))\n";
    }
    return script;
}

} // namespace

string to_smt(const Condition &c, std::set<int> &ids, bool with_limits) {
    ids = atoms_about(c);
    ids.insert(c.shown.begin(), c.shown.end());
    vector<Lin> rows, different;
    auto reals = relevant_facts(c, ids, rows, different);
    std::set<int> used;
    auto reached = reached_universals(c, ids, used);
    Accesses accesses;
    vector<size_t> position; // of the accesses in the condition
    if (reached.empty()) {
        ids = atoms_about(c);
        ids.insert(c.shown.begin(), c.shown.end());
        reals = relevant_facts(c, ids, rows, different);
        accesses = relevant_accesses(c, ids);
    } else if (c.known.elements) {
        for (size_t i = 0; i < c.known.elements->size(); ++i) {
            if (!used.count((*c.known.elements)[i].memory)) continue;
            accesses.push_back((*c.known.elements)[i]);
            position.push_back(i);
        }
    }
    if (!accesses.empty() || !reached.empty()) reals = relevant_facts(c, ids, rows, different);
    std::map<int, string> names;
    string script;
    for (int id : ids) {
        const string name = names[id] = "a" + std::to_string(names.size());
        auto &atom = c.atoms[id];
        if (atom.real.kind != Real::NONE) { // so are those that it is made of
            script += real_to_smt(c.atoms, id, name, names);
            continue;
        }
        if (!atom.factors.empty()) { // these have smaller ids
            script += "(define-fun " + name + " () Int (*";
            for (int factor : atom.factors) script += " " + names.at(factor);
            script += "))\n";
            continue;
        }
        script += "(declare-const " + name + " Int)\n";
        if (!with_limits) continue;
        // The other limits are among the rows. With these, every value fits in a `long`.
        if (atom.low <= kNoLow) script += "(assert (>= " + name + " " + text_of(atom.least) + "))\n";
        if (atom.high >= kNoHigh) script += "(assert (<= " + name + " " + text_of(atom.greatest) + "))\n";
    }
    for (auto &l : rows)
        if (with_limits || l.terms.size() != 1 || (l.constant > -INT_MAX && l.constant < INT_MAX)) script += "(assert (<= " + text_of(l, names) + " 0))\n";
    for (auto &l : different) script += "(assert (not (= " + text_of(l, names) + " 0)))\n";
    for (auto &fact : reals) script += real_to_smt(fact, names);
    if (!reals.empty()) script += integers_to_smt(c.atoms, ids, names, [&](const Lin &l) { return text_of(l, names); });
    if (c.range) {
        const string value = text_of(c.range->e, names);
        script += "(assert (or (< " + value + " " + text_of(c.range->low) + ") (> " + value + " " + text_of(c.range->high) + ")))\n";
    }
    // m0, m1, ... each hold the elements of all arrays that may be the same.
    // Every change gives a new one.
    const string inner = "(Array Int Int)", type = "(Array Int " + inner + ")";
    Memories memories;
    int count = 0;
    auto declare = [&](int memory) {
        string &now = memories[memory];
        if (now.empty()) script += "(declare-const " + (now = "m" + std::to_string(count++)) + " " + type + ")\n";
    };
    // The universal facts from before the next access.
    auto assume = [&](size_t next) {
        const size_t end = next < position.size() ? position[next] : SIZE_MAX;
        for (size_t &i : reached) {
            if (i == SIZE_MAX || c.known.universals[i].position > end) continue;
            if (c.known.universals[i].usable) {
                for (auto &one : c.known.universals[i].fact->never) for (auto &read : one.reads) declare(read.memory);
                script += universal_to_smt(c, *c.known.universals[i].fact, memories, names);
            }
            i = SIZE_MAX;
        }
    };
    for (size_t i = 0; i < accesses.size(); ++i) {
        auto &access = accesses[i];
        assume(i);
        declare(access.memory);
        string &now = memories[access.memory];
        const string array = text_of(access.array, names), elements = "(select " + now + " " + array + ")";
        const string index = text_of(access.index, names), value = text_of(access.value, names);
        if (access.kind == ElementAccess::READ) {
            script += "(assert (= (select " + elements + " " + index + ") " + value + "))\n";
            continue;
        }
        const string number = std::to_string(count++);
        string changed = "(store " + elements + " " + index + " " + value + ")";
        if (access.kind == ElementAccess::LOSE) script += "(declare-const " + (changed = "l" + number) + " " + inner + ")\n";
        script += "(define-fun m" + number + " () " + type + " (store " + now + " " + array + " " + changed + "))\n";
        now = "m" + number;
    }
    assume(accesses.size());
    return script;
}

Verdict Z3Prover::prove(const Condition &c) const {
    Verdict v;
    v.reason = "the condition is too complex";
    std::set<int> ids;
    const string script = to_smt(c, ids);
    // Atoms that only elements of arrays connect to the question do not matter
    // for an example that is right about the elements.
    v.involved = atoms_about(c);
    v.involved.insert(c.shown.begin(), c.shown.end());
    vector<Lin> unused;
    relevant(c, v.involved, unused, unused);
    // What is known about all numbers of a range may be more than Z3 is told, so
    // that an example says nothing.
    std::set<int> all = atoms_about(c), memories;
    all.insert(c.shown.begin(), c.shown.end());
    const bool about_universals = !reached_universals(c, all, memories).empty();
    const bool real = about_reals(c);
    int calculations = 0;
    if (real) {
        v.reason = "it uses floating-point numbers";
        if (!calculates(c.atoms, ids)) return v; // the built-in prover knows all about it
        for (int id : ids) calculations += c.atoms[id].real.kind > Real::ROUNDED;
    }
    auto known = _known.find(script);
    if (known == _known.end()) {
        _usage.open++;
        z3::Reply reply;
        if (_usage.z3().ready()) {
            // These two kinds of `unknown` do not count for other conditions.
            const int others = _usage.unknown - _usage.inconclusive - _usage.reals_unknown;
            if (_usage.failed || calculations > kMostCalculations || _usage.open - _usage.skipped > _usage.most_asked ||
                (real ? _usage.reals_unknown >= _usage.most_reals_unknown : others >= _usage.most_unknown)) {
                _usage.skipped++;
            } else {
                vector<string> names;
                for (size_t i = 0; i < ids.size() && !real; ++i) names.push_back("a" + std::to_string(i));
                bool products = false;
                for (int id : ids) products = products || !c.atoms[id].factors.empty();
                z3::Limits limits;
                limits.seconds = _usage.seconds;
                if (products) reply = z3::ask(_usage.z3(), to_smt(c, ids, false), {}, limits);
                if (real) limits.work = kRealWork;
                if (reply.answer != z3::UNSAT) reply = z3::ask(_usage.z3(), script, names, limits);
                const bool example = reply.answer == z3::SAT, certain = !about_universals && !real;
                (reply.answer == z3::UNSAT ? _usage.proved : example && certain ? _usage.violated : _usage.unknown)++;
                if (example && !certain) _usage.inconclusive++;
                if (!example && real && reply.answer != z3::UNSAT) _usage.reals_unknown++;
                _usage.failed = reply.answer == z3::UNKNOWN && !reply.gave_up;
            }
        }
        known = _known.emplace(script, reply).first;
    }
    auto &reply = known->second;
    if (reply.answer == z3::UNSAT) {
        v = Verdict();
        v.kind = Verdict::PROVED;
    } else if (reply.answer == z3::SAT) {
        if (about_universals || real) return v; // not all is known about floating-point numbers
        size_t i = 0;
        for (int id : ids)
            if (!c.atoms[id].factors.empty()) i++; // it may be too large
            else if (!z3::to_integer(reply.values.at("a" + std::to_string(i++)), v.example[id])) return v;
        v.kind = Verdict::VIOLATED;
        v.reason = "";
    }
    return v;
}

Verdict ProverPair::prove(const Condition &c) const {
    auto first = _first.prove(c);
    if (first.kind != Verdict::UNPROVED) return first;
    auto second = _second.prove(c);
    if (second.kind == Verdict::UNPROVED) return first;
    second.second = true;
    return second;
}

// ===== For the user =====

const z3::Solver &Z3Usage::z3() {
    if (!solver) solver = z3::find();
    return *solver;
}

string Z3Usage::text() {
    string text = z3().text();
    const string conditions = open == 1 ? " condition" : " conditions";
    if (!z3().ready()) return text + (open ? "; the built-in prover left " + std::to_string(open) + conditions + " open" : "");
    if (!open) return text + " was not needed";
    text += " settled " + std::to_string(proved + violated) + " of " + std::to_string(open) + conditions + " that the built-in prover left open";
    if (skipped) text += "; it was not asked about " + std::to_string(skipped) + (failed ? " because it stopped working" : " because of the limits");
    return text;
}

string Z3Usage::json() {
    const char *const states[] = {"used", "off", "missing", "unusable"};
    auto field = [](const char *name, int value) { return string(",\"") + name + "\":" + std::to_string(value); };
    string line = "{\"code\":\"contract.z3\",\"severity\":\"info\",\"message\":" + json_string(text()) +
                  ",\"z3\":{\"state\":\"" + (z3().ready() && !open ? "ready" : states[z3().state]) + "\"";
    if (!z3().version.empty()) line += ",\"version\":" + json_string(z3().version);
    return line + field("open", open) + field("proved", proved) + field("violated", violated) + field("unknown", unknown) +
           field("skipped", skipped) + "}}";
}

} // namespace proof
