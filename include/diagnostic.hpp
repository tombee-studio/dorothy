/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "./ast.hpp"

// One finding. Empty members do not apply.
struct Diagnostic {
  string code;
  string severity; // error, warning or unimplemented
  string target;
  string message;
  string location;
  string clause;
  string blame; // caller or implementation
  vector<pair<string, string>> values;
  string example;
  vector<string> related;

  string text() const; // "location: severity[code]: message"
  string json() const; // one line
  // The findings in the message of an exception, which has the form of text().
  static vector<Diagnostic> parse(const string &message);
};

class SpecError : public CompileError {
public:
  vector<Diagnostic> diagnostics;
  explicit SpecError(const vector<Diagnostic> &);
};
