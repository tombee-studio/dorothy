/* Copyright 2027(Tomoya Bansho@tomoya-kwansei) */
// The tokens and the syntax tree as text, to compare this compiler with the one
// written in Dorothy. The form is described in docs/spec/selfhost-compare.md;
// selfhost/compare.sh compares it line by line.
#pragma once

#include <iostream>
#include <string>

// The tokens of one file, without those of the files it imports.
void print_tokens(const std::string &filepath, std::ostream &);

// The program as it was parsed, before any check: the types, then the functions.
// Specs, contracts and examples are left out.
void print_syntax_tree(const std::string &filepath, std::ostream &);
