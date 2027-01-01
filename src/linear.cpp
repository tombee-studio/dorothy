/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/linear.hpp"

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <numeric>
#include <set>

namespace linear {

static long long add(long long a, long long b) {
    long long r;
    if (__builtin_add_overflow(a, b, &r)) throw TooComplex();
    return r;
}
static long long mul(long long a, long long b) {
    long long r;
    if (__builtin_mul_overflow(a, b, &r)) throw TooComplex();
    return r;
}
static long long negative(long long a) { return mul(a, -1); } // the smallest number has no opposite
static long long floor_div(long long a, long long b) { // b > 0
    long long q = a / b;
    return a % b < 0 ? q - 1 : q;
}

// ===== Linear expressions =====

Lin number(long long value) { Lin l; l.constant = value; return l; }
Lin atom(int id) { Lin l; l.terms[id] = 1; return l; }
Lin combine(Lin a, const Lin &b, long long factor) {
    a.constant = add(a.constant, mul(b.constant, factor));
    for (auto &term : b.terms) {
        long long c = add(a.terms[term.first], mul(term.second, factor));
        if (c) a.terms[term.first] = c; else a.terms.erase(term.first);
    }
    return a;
}
Lin scaled(const Lin &a, long long factor) { return combine(Lin(), a, factor); }
Lin replaced(const Lin &l, int id, const Lin &value) {
    auto it = l.terms.find(id);
    if (it == l.terms.end()) return l;
    long long factor = it->second;
    Lin rest = l;
    rest.terms.erase(id);
    return combine(rest, value, factor);
}

// ===== Solver =====

long long value_in(const Lin &l, const Model &model) {
    long long sum = l.constant;
    for (auto &term : l.terms) {
        auto it = model.find(term.first);
        sum = add(sum, mul(term.second, it == model.end() ? 0 : it->second));
    }
    return sum;
}

// Fourier-Motzkin elimination.
static Answer solve_le(vector<Lin> rows, Model &model) {
    vector<pair<int, vector<Lin>>> eliminated;
    while (true) {
        std::set<Lin> unique;
        for (auto row : rows) {
            if (row.is_constant()) {
                if (row.constant > 0) return IMPOSSIBLE;
                continue;
            }
            long long divisor = 0;
            for (auto &term : row.terms) divisor = std::gcd(divisor, term.second);
            if (divisor > 1) {
                for (auto &term : row.terms) term.second /= divisor;
                row.constant = negative(floor_div(negative(row.constant), divisor)); // the sum is an integer
            }
            unique.insert(row);
        }
        rows.assign(unique.begin(), unique.end());
        if (rows.empty()) break;
        if (rows.size() > 600) return UNSURE;
        map<int, pair<long long, long long>> uses;
        for (auto &row : rows)
            for (auto &term : row.terms) (term.second > 0 ? uses[term.first].first : uses[term.first].second)++;
        int best = -1;
        long long cost = LLONG_MAX;
        for (auto &use : uses) {
            long long c = use.second.first * use.second.second - use.second.first - use.second.second;
            if (c < cost) { cost = c; best = use.first; }
        }
        vector<Lin> with, next;
        for (auto &row : rows) (row.terms.count(best) ? with : next).push_back(row);
        for (auto &a : with) for (auto &b : with) {
            long long p = a.terms.at(best), n = b.terms.at(best);
            if (p > 0 && n < 0) next.push_back(combine(scaled(a, negative(n)), b, p));
        }
        eliminated.push_back({best, with});
        rows = next;
    }
    for (auto step = eliminated.rbegin(); step != eliminated.rend(); ++step) {
        long long low = LLONG_MIN, high = LLONG_MAX;
        for (auto row : step->second) {
            long long c = row.terms.at(step->first);
            row.terms.erase(step->first);
            const long long most = negative(value_in(row, model)); // c * x <= most
            if (c > 0) high = std::min(high, floor_div(most, c));
            else low = std::max(low, negative(floor_div(most, negative(c))));
        }
        if (low > high) return UNSURE; // only fractions would do
        model[step->first] = low > 0 ? low : high < 0 ? high : 0;
    }
    return POSSIBLE;
}

Answer solve(vector<Lin> rows, const vector<Lin> &different, Model &model, int depth) {
    model.clear();
    Answer answer = solve_le(rows, model);
    if (answer != POSSIBLE) return answer;
    for (auto &l : different) {
        if (value_in(l, model) != 0) continue;
        if (depth > 8) return UNSURE;
        auto below = rows, above = rows;
        below.push_back(combine(l, number(1), 1));
        above.push_back(combine(scaled(l, -1), number(1), 1));
        Answer a = solve(below, different, model, depth + 1);
        if (a == POSSIBLE) return a;
        Answer b = solve(above, different, model, depth + 1);
        if (b == POSSIBLE) return b;
        return a == IMPOSSIBLE && b == IMPOSSIBLE ? IMPOSSIBLE : UNSURE;
    }
    return POSSIBLE;
}

} // namespace linear
