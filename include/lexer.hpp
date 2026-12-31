/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
#pragma once

#include <vector>
#include <string>

#include "./token.hpp"
using std::runtime_error;
using std::vector;

class LexerError : public runtime_error {
 public:
    explicit LexerError(const char* message) : runtime_error(message) {}
};

class Lexer {
    vector<Token> tokens;

 public:
    // `file` is only used to report positions.
    vector<Token> lex(const string &source, const string &file = "");

 private:
    void tokenize(const string &, int*);
    bool skip(const string &, int*);
    bool tokenize_int(const string &, int*);
    bool tokenize_float(const string &, int*);
    bool tokenize_id(const string &, int*);
    bool tokenize_char(const string &, int*);
    bool tokenize_str(const string &, int*);
    bool tokenize_keyword(const string &p, int* ppos, const string &keyword,
                          Token::Type type);
    bool tokenize_operator(const string &, int*, char);
};
