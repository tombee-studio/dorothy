/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Runs the SMT solver Z3 as a separate program, when there is one. Dorothy
// neither contains it nor needs it. See docs/spec/z3.md.
#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace z3 {

using std::map;
using std::string;
using std::vector;

// The Z3 to use, and if there is none, why.
struct Solver {
  enum State {
    READY,
    OFF,      // DOROTHY_Z3 is "off"
    MISSING,  // nothing was asked for, and there is none in PATH
    UNUSABLE, // there is one, or DOROTHY_Z3 names one, but it does not work
  } state = MISSING;
  std::filesystem::path path; // absolute
  string version;             // such as "4.16.0"
  string problem;             // for UNUSABLE

  bool ready() const { return state == READY; }
  string text() const; // for the user, such as "Z3 4.16.0 (/usr/bin/z3)"
};

// Looks at the environment variable DOROTHY_Z3: "off", or the path of the
// program. If it is not set or empty, looks for z3 in the directories of PATH,
// but never in the current directory. Runs what it finds to get its version.
Solver find();

enum Answer { SAT, UNSAT, UNKNOWN };

struct Limits {
  // What Z3 calls `rlimit`. Unlike time, it gives the same result on each run.
  unsigned work = 1000000;
  unsigned megabytes = 2048;
  // Only for a Z3 that does not stop by itself; then the answer is UNKNOWN.
  double seconds = 60;
};

struct Reply {
  Answer answer = UNKNOWN;
  map<string, string> values; // for SAT: each of `names`, as an SMT-LIB term
  string reason;              // for UNKNOWN
  bool gave_up = false;       // UNKNOWN is what Z3 itself answered; nothing went wrong
};

// Asks whether there are values that meet all conditions of `script`, which
// consists of SMT-LIB 2 declarations and assertions. `names` are the constants
// to get the values of. Whatever goes wrong, such as a crash, an error in
// `script` or output that is not understood, gives UNKNOWN.
Reply ask(const Solver &, const string &script, const vector<string> &names = {},
          const Limits &limits = {});

// Reads an integer as it is in Reply::values: "5" or "(- 5)". Returns false if
// it is something else or does not fit.
bool to_integer(const string &value, long long &number);

} // namespace z3
