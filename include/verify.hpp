/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Proves contracts at compile time. See chapter 4 of docs/spec/spec-block.md.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "./contract.hpp"
#include "./spec.hpp"

struct VerifyInput {
  const vector<Function *> &functions; // with the examples
  const map<string, ContractInfo> &contracts;
  const CodeRecord &record;
  // "" when a method (or function, for an empty type) has no effects.
  std::function<string(const string &type, const string &name)> impurity;
  vector<Diagnostic> &warnings;
};

// Clears ContractSt::needed for each clause that always holds, and throws a
// SpecError for those with a counterexample. The rest depend on something that
// cannot be known at compile time: they give a warning and are checked when
// the program runs.
void verify_contracts(const VerifyInput &);
