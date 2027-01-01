/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/z3_prover.hpp"

#include "../include/diagnostic.hpp"

namespace proof {

namespace {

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

} // namespace

string to_smt(const Condition &c, std::set<int> &ids, bool with_limits) {
    ids = atoms_about(c);
    ids.insert(c.shown.begin(), c.shown.end());
    vector<Lin> rows, different;
    relevant(c, ids, rows, different);
    std::map<int, string> names;
    string script;
    for (int id : ids) {
        const string name = names[id] = "a" + std::to_string(names.size());
        auto &atom = c.atoms[id];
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
    if (c.range) {
        const string value = text_of(c.range->e, names);
        script += "(assert (or (< " + value + " " + text_of(c.range->low) + ") (> " + value + " " + text_of(c.range->high) + ")))\n";
    }
    return script;
}

Verdict Z3Prover::prove(const Condition &c) const {
    Verdict v;
    v.reason = "the condition is too complex";
    const string script = to_smt(c, v.involved);
    auto known = _known.find(script);
    if (known == _known.end()) {
        _usage.open++;
        z3::Reply reply;
        if (_usage.z3().ready()) {
            if (_usage.failed || _usage.open - _usage.skipped > _usage.most_asked || _usage.unknown >= _usage.most_unknown) {
                _usage.skipped++;
            } else {
                vector<string> names;
                for (size_t i = 0; i < v.involved.size(); ++i) names.push_back("a" + std::to_string(i));
                bool products = false;
                for (int id : v.involved) products = products || !c.atoms[id].factors.empty();
                if (products) reply = z3::ask(_usage.z3(), to_smt(c, v.involved, false), {});
                if (reply.answer != z3::UNSAT) reply = z3::ask(_usage.z3(), script, names);
                (reply.answer == z3::UNSAT ? _usage.proved : reply.answer == z3::SAT ? _usage.violated : _usage.unknown)++;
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
        size_t i = 0;
        for (int id : v.involved)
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
