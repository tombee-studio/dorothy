/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Proves conditions with Z3. See docs/spec/z3.md.
#pragma once

#include <map>
#include <optional>

#include "./condition.hpp"
#include "./z3.hpp"

namespace proof {

// What Z3 did for one program. Conditions that are the same count once.
struct Z3Usage {
  // Together with z3::Limits, these limit the time. They are numbers of
  // questions, so that the result does not depend on how fast the computer is.
  int most_asked = 1000, most_unknown = 20;
  int most_reals_unknown = 5; // instead, for conditions on floating-point numbers

  double seconds = z3::Limits().seconds;

  std::optional<z3::Solver> solver; // null until it is needed
  int open = 0;     // conditions that came to Z3Prover
  int proved = 0, violated = 0, unknown = 0; // the answers of Z3
  int inconclusive = 0; // of the unknown ones, where there is an example that may not be real, because of a 'forall' or a floating-point number; these are quick
  int reals_unknown = 0; // of the unknown ones, where there is no answer about floating-point numbers
  int skipped = 0;  // not asked because of the limits, or because Z3 failed
  bool failed = false; // Z3 itself did not work

  const z3::Solver &z3(); // looks for it the first time
  string text();          // for the user
  string json();          // one line
};

// Has nothing to ask when there is no Z3; then every condition is UNPROVED.
class Z3Prover : public Prover {
  Z3Usage &_usage;
  mutable std::map<string, z3::Reply> _known; // by script

public:
  explicit Z3Prover(Z3Usage &usage) : _usage(usage) {}
  Verdict prove(const Condition &) const override;
};

// Asks the second prover what the first one cannot prove or refute.
class ProverPair : public Prover {
  const Prover &_first, &_second;

public:
  ProverPair(const Prover &first, const Prover &second) : _first(first), _second(second) {}
  Verdict prove(const Condition &) const override;
};

// The condition in SMT-LIB 2. It can be satisfied if the condition is violated.
// Atoms are named a0, a1, ... in the order of `ids`, which are found here, so
// that the same condition on other atoms gives the same text.
// Without the limits of types, which make products much harder for Z3, it can be
// satisfied in more cases.
string to_smt(const Condition &, std::set<int> &ids, bool with_limits = true);

} // namespace proof
