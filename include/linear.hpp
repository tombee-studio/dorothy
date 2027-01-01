/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Linear expressions over integers, and a solver for conditions on them. Used
// by the checks of contracts (linear_prover.cpp and cases.cpp).
#pragma once

#include <map>
#include <tuple>
#include <utility>
#include <vector>

namespace linear {

using std::map;
using std::pair;
using std::vector;

struct TooComplex {}; // thrown when the work or a number becomes too large

// The sum of a constant and of unknowns ("atoms") with their factors.
struct Lin {
    map<int, long long> terms;
    long long constant = 0;

    bool is_constant() const { return terms.empty(); }
    bool operator<(const Lin &o) const { return std::tie(constant, terms) < std::tie(o.constant, o.terms); }
    bool operator==(const Lin &o) const { return constant == o.constant && terms == o.terms; }
};
Lin number(long long value);
Lin atom(int id);
Lin combine(Lin a, const Lin &b, long long factor); // a + factor * b
Lin scaled(const Lin &, long long factor);
Lin replaced(const Lin &, int id, const Lin &value);

enum Answer { IMPOSSIBLE, POSSIBLE, UNSURE };
typedef map<int, long long> Model;
long long value_in(const Lin &, const Model &); // an atom that is not in the model is 0

// Whether integers exist that make every expression of `rows` <= 0 and every
// one of `different` != 0. When it is POSSIBLE, `model` is an example.
Answer solve(vector<Lin> rows, const vector<Lin> &different, Model &model, int depth = 0);
// How many numbers solve() has gone through so far. Unlike the time, it is the same on
// every computer, so it can limit the work.
size_t numbers_used();

} // namespace linear
