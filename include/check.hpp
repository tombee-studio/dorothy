/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// `dorothy check`: reports what the compiler finds, then runs each `example`.
#pragma once

#include <functional>
#include <iostream>
#include <string>

struct CheckOptions {
  bool json = false;   // one JSON object per line instead of text
  bool strict = false; // a contract that is not proved is an error
  bool stats = false;  // also show the contract results of each type and function
  double timeout = 10; // seconds for each example
  // Make an executable from a file with LLVM IR.
  std::function<bool(const std::string &ir, const std::string &exe)> build;
};

// Returns the exit code: 0 when there is no error and every example passes.
int run_check(const std::string &file, const CheckOptions &, std::ostream &out, std::ostream &err);
