/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/linear_prover.hpp"

#include <algorithm>

namespace proof {

using namespace linear;

static const char *const kTooComplex = "the condition is too complex";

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

// Whether the number can be larger than the range (or smaller, if `below`). It
// is tried with the limits of each atom first.
static Answer exceeds(const Condition &c, bool below, std::set<int> &ids, Model &model) {
    const Lin &e = c.range->e;
    const Wide limit = below ? c.range->low : c.range->high;
    Wide extreme = e.constant;
    for (auto &term : e.terms) {
        auto &a = c.atoms[term.first];
        Wide low = a.lowest(), high = a.highest();
        for (auto &l : c.known.le) { // factor * x + constant <= 0
            if (l.terms.size() != 1 || l.terms.begin()->first != term.first) continue;
            const Wide factor = l.terms.begin()->second, rest = -(Wide)l.constant, size = factor > 0 ? factor : -factor;
            const Wide down = rest / size - (rest % size < 0 ? 1 : 0); // rest / size, rounded down
            if (factor > 0) high = std::min(high, down); else low = std::max(low, -down);
        }
        for (auto &l : c.known.ne) {
            if (l.terms.size() != 1 || l.terms.begin()->first != term.first) continue;
            const Wide factor = l.terms.begin()->second;
            if (factor * low + l.constant == 0) low++;
            if (factor * high + l.constant == 0) high--;
        }
        extreme += term.second * ((term.second > 0) == below ? low : high);
    }
    if (below ? extreme >= limit : extreme <= limit) return IMPOSSIBLE;
    ids = atoms_about(c);
    ids.insert(c.shown.begin(), c.shown.end());
    // The limits of `long` are too large to calculate with. So where they
    // matter, each such atom is written as its distance to the limit.
    for (bool distances : {false, true}) try {
        vector<Lin> rows, different;
        relevant(c, ids, rows, different);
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
        Answer answer = solve(rows, different, model);
        if (answer == IMPOSSIBLE) return answer;
        if (answer == UNSURE) continue;
        bool real = true;
        for (int id : ids) {
            Wide value = model[id];
            if (distances && wide.count(id)) value = below ? end + value : end - value;
            real = real && value >= LLONG_MIN && value <= LLONG_MAX;
            if (real) model[id] = (long long)value;
        }
        if (real) return POSSIBLE;
    } catch (const TooComplex &) {}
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
            if (answer == UNSURE && found.kind == Verdict::PROVED) found = verdict(answer, ids, model);
        }
        return found;
    }
    std::set<int> ids = atoms_about(c);
    ids.insert(c.shown.begin(), c.shown.end());
    vector<Lin> rows, different;
    relevant(c, ids, rows, different);
    Model model;
    Answer answer = UNSURE;
    try { answer = solve(rows, different, model); } catch (const TooComplex &) {} // the numbers became too large
    return verdict(answer, ids, model);
}

} // namespace proof
