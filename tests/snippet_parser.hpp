/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Parses short pieces of code that have no `spec`. Programs need one for every
// class, struct and function; use `Parser` to test that.
#ifndef DOROTHY_TESTS_SNIPPET_PARSER_HPP_
#define DOROTHY_TESTS_SNIPPET_PARSER_HPP_

#include "../include/parser.hpp"

struct SnippetParser : Parser {
  SnippetParser() { setRequireSpec(false); }
};

#endif  // DOROTHY_TESTS_SNIPPET_PARSER_HPP_
