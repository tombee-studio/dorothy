/* Copyright 2027(Tomoya Bansho@tomoya-kwansei) */
// What provers have in common for facts about all numbers of a range. See
// chapter 2.6 of docs/spec/verification-conditions.md.
#pragma once

#include <map>
#include <set>

#include "./condition.hpp"

namespace proof {

// Adds to `ids` all atoms that have something to do with those in it, also
// through arrays and universal facts. Returns the indices of the universal facts
// that do. `memories` are the arrays that matter; see ElementAccess::memory.
vector<size_t> reached_universals(const Condition &, std::set<int> &ids, std::set<int> &memories);

// A condition whose universal facts are replaced by what they say about some
// numbers: those at which the condition looks at the same arrays.
struct Grounded {
    vector<Atom> atoms;   // only those that matter, with other numbers
    vector<int> original; // what they are in the condition, or -1
    vector<Lin> rows, different; // as from relevant()
    vector<RealFact> reals;      // as from relevant_facts()
    Accesses elements;
    vector<Facts> never;  // the facts of one of these never hold together
    vector<Lin> empty;    // <= 0 if the ranges of all universal facts are empty
    std::set<int> involved; // original atoms that an example without these facts depends on
    std::optional<Range> range;
};
// Returns false if no universal fact has to do with the question.
bool ground(const Condition &, Grounded &);

} // namespace proof
