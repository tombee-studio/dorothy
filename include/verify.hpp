/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Proves contracts at compile time. See chapter 4 of docs/spec/spec-block.md.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "./contract.hpp"
#include "./settings.hpp"
#include "./spec.hpp"

struct VerifyInput {
  const vector<Function *> &functions; // with the examples
  const map<string, ContractInfo> &contracts;
  const CodeRecord &record;
  // "" when a method (or function, for an empty type) has no effects.
  std::function<string(const string &type, const string &name)> impurity;
  SettingsFinder &settings;
  vector<Diagnostic> &warnings;
};

// The severity ("off", "warning" or "error") of what is found about array
// indices, divisors, termination and overflow, by diagnostic code, from `verify.rules`.
// Throws SpecError. See chapters 4.11 to 4.13 of docs/spec/spec-block.md.
map<string, string> verify_rules(const Settings &);

// Clears ContractSt::needed for each clause that always holds, and throws a
// SpecError for those with a counterexample. The rest depend on something that
// cannot be known at compile time: they give a warning and are checked when
// the program runs. So are those that are only proved if no integer wraps around.
// Also reports the array indices and divisors that may be wrong, in all code,
// and the loops and recursive calls that may never end.
void verify_contracts(const VerifyInput &);
