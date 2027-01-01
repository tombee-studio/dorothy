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
#include "./z3_prover.hpp"

// Where a contract that is not proved is an error: in the files whose settings have
// `verify.strict`, and with `dorothy check --strict` in those that share their
// settings with the file that is checked. See chapter 4.14 of docs/spec/spec-block.md.
class StrictContracts {
  SettingsFinder &_settings;
  string _main; // the file that is checked
  bool _option;

public:
  StrictContracts(SettingsFinder &settings, const string &main, bool option) : _settings(settings), _main(main), _option(option) {}
  // `location` is "file:line:column".
  bool applies(const string &location) const;
  // For a finding that leaves a contract unproved. Makes it an error at a place
  // where this applies. Elsewhere it is an exception, which is always shown when the
  // file that is checked is strict: "off" becomes a warning that names the settings.
  void judge(Diagnostic &, const string &location) const;
};

struct VerifyInput {
  const vector<Function *> &functions; // with the examples
  const map<string, ContractInfo> &contracts;
  const CodeRecord &record;
  // "" when a method (or function, for an empty type) has no effects.
  std::function<string(const string &type, const string &name)> impurity;
  SettingsFinder &settings;
  const StrictContracts &strict;
  vector<Diagnostic> &warnings;
  map<string, Proof> &proofs; // filled in, by the location of the clause
  proof::Z3Usage &z3;         // filled in
};

// The severity ("off", "warning" or "error") of what is found about array
// indices, divisors, termination and overflow, by diagnostic code, from `verify.rules`.
// Throws SpecError. See chapters 4.11 to 4.13 of docs/spec/spec-block.md.
map<string, string> verify_rules(const Settings &);
bool strict_setting(const Settings &); // `verify.strict`; throws SpecError

// Clears ContractSt::needed for each clause that always holds, and throws a
// SpecError for those with a counterexample. The rest depend on something that
// cannot be known at compile time: they give a warning and are checked when
// the program runs. So are those that are only proved if no integer wraps around.
// Also reports the array indices and divisors that may be wrong, in all code,
// and the loops and recursive calls that may never end.
void verify_contracts(const VerifyInput &);
