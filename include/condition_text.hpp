/* Copyright 2027(Tomoya Bansho@tomoya-kwansei) */
// Verification conditions as text, for the development of the compiler: to compare two
// provers, or two versions of what asks them. See docs/spec/selfhost-compare.md.
#pragma once

#include <iostream>

#include "./condition.hpp"

namespace proof {

// While this is set, every condition that LinearProver gets is written to it, and so
// is every question to solve() from cases.cpp. Z3 is not asked then, so that the
// conditions are the same on every computer.
extern std::ostream *condition_log;

// Only the atoms that the condition is about are written, with new numbers in the same
// order. That changes neither the answer nor the work.
void write_condition(std::ostream &, const Condition &);
void write_rows(std::ostream &, const vector<Lin> &rows, const vector<Lin> &different);

// Reads what these two write, and writes the answers of LinearProver and solve().
// Throws CompileError if the text is wrong.
void prove_conditions(std::istream &, std::ostream &);

// Like prove_conditions(), for what is asked about them: writes them in SMT-LIB, or
// also asks Z3 what LinearProver leaves open. Z3 has so many seconds for each.
void write_smt(std::istream &, std::ostream &);
void ask_z3(std::istream &, std::ostream &, double seconds);

} // namespace proof
