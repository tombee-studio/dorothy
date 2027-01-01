/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// What the provers know about floating-point numbers. See chapter 3.5 of
// docs/spec/verification-conditions.md.
#pragma once

#include <map>

#include "./condition.hpp"

namespace proof {

// Whether the question itself is about a floating-point number. Otherwise the
// facts about them are left out.
bool about_reals(const Condition &);

// Selects the facts about floating-point numbers that have something to do with
// the atoms in `ids`, and adds their atoms and those that they are made of. Also
// selects the facts about the integers among these, like relevant().
vector<RealFact> relevant_reals(const Condition &, std::set<int> &ids, vector<Lin> &rows, vector<Lin> &different);

// Like relevant(), but it also returns the facts about floating-point numbers if the
// question is about one. `rows` and `different` are replaced.
vector<RealFact> relevant_facts(const Condition &, std::set<int> &ids, vector<Lin> &rows, vector<Lin> &different);

// Adds a floating-point atom to `ids`, and all atoms that it is made of.
void add_parts(const vector<Atom> &atoms, int id, std::set<int> &ids);

// Whether the facts can never hold together. This knows how numbers are
// ordered, also with NaN and after rounding, but not what a calculation gives.
bool impossible(const vector<Atom> &atoms, const vector<RealFact> &facts, const vector<Lin> &rows, const vector<Lin> &different);

// Whether Z3 may know more than impossible(), because something is calculated or
// because there are integers.
bool calculates(const vector<Atom> &atoms, const std::set<int> &ids);

// The definition of a floating-point atom in SMT-LIB 2. `name` is its own name,
// and `names` has those of the atoms that it is made of.
string real_to_smt(const vector<Atom> &atoms, int id, const string &name, const std::map<int, string> &names);
string real_to_smt(const RealFact &, const std::map<int, string> &names);
// What is true for integers that became floating-point numbers. This is less
// than everything, so an example that satisfies it may not be real.
string integers_to_smt(const vector<Atom> &atoms, const std::set<int> &ids, const std::map<int, string> &names,
                       const std::function<string(const Lin &)> &text_of);

} // namespace proof
