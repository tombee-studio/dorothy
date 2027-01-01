/* Copyright 2027(Tomoya Bansho@tomoya-kwansei) */
// `dorothy lint`: reports code that is correct but does not follow the rules on
// how to write it. See docs/spec/lint.md.
#pragma once

#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "./diagnostic.hpp"

struct LintRule {
  string severity; // "off", "warning" or "error"
  int max = 0;     // the limit, for the rules that have one
};
typedef map<string, LintRule> LintRules; // by name, without the "lint." of the code

// Every rule with its default setting.
const LintRules &default_lint_rules();

// The rules for a file, with the "lint" part of its .dorothy/settings.json.
// Throws SpecError when that part is not valid.
LintRules lint_rules_for(const string &file);

// The findings in one file and the specs it imports, without those in the other
// files it imports. Throws when the program or the settings have an error.
vector<Diagnostic> lint_file(const string &file);

struct LintOptions {
  bool json = false; // one JSON object per line instead of text
};

// Returns the exit code: 0 when there is no error. Warnings are not errors.
int run_lint(const string &file, const LintOptions &, std::ostream &out, std::ostream &err);
