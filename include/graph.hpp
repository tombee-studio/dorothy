/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// `dorothy graph`: draws what the specs allow each type and function to use and
// to write, as a Mermaid flowchart, one `spec flow` as a state diagram, or one
// `spec relation` as an entity relationship diagram.
#pragma once

#include <iostream>
#include <set>
#include <string>

struct GraphOptions {
  // Only these types and functions, and what is directly connected to them.
  // Empty: everything.
  std::set<std::string> focus;
  std::string flow; // draw this flow instead, when it is not empty
  std::string relation; // the same for a relation
};

// Reads the specs without checking the code against them, so a design can be
// drawn before it is implemented. Returns the exit code.
int run_graph(const std::string &file, const GraphOptions &, std::ostream &out, std::ostream &err);
