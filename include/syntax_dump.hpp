/* Copyright 2027(Tomoya Bansho@tomoya-kwansei) */
// The tokens and the syntax tree as text, to compare this compiler with the one
// written in Dorothy. The form is described in docs/spec/selfhost-compare.md;
// selfhost/compare.sh compares it line by line.
#pragma once

#include <iostream>
#include <string>

// The text in double quotes. Every byte that is not printable ASCII, and '"' and '\', as '\' and two hexadecimal
// digits: the same rule as for a string in LLVM IR.
std::string quoted(const std::string &text);

// The tokens of one file, without those of the files it imports.
void print_tokens(const std::string &filepath, std::ostream &);

// The program as it was parsed, before any check: the types, then the functions.
// Specs, contracts and examples are left out.
void print_syntax_tree(const std::string &filepath, std::ostream &);
