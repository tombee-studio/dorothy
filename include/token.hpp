/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
#pragma once

#include <iostream>
#include <string>

#include "./utils.hpp"
using std::string;

struct Token {
    enum Type {
        NONE = 0,
        TK_EOF = -1,
        TK_INT = 1,
        TK_ID = 2,
        TK_EQ = 3,
        TK_NE = 4,
        TK_LE = 5,
        TK_GE = 6,
        KW_INT = 7,
        KW_IF = 8,
        KW_ELSE = 9,
        KW_WHILE = 10,
        KW_RETURN = 11,
        KW_FUNC = 12,
        KW_IMPORT = 13,
        // Operators such as '+' use their character code, so the rest starts above.
        KW_FOR = 256,
        KW_CHAR,
        KW_LONG,
        KW_FLOAT,
        KW_DOUBLE,
        TK_FLOAT,
        KW_VAR,
        KW_LET,
        KW_STRUCT,
        KW_CONSTRUCTOR,
        KW_THIS,
        KW_SUPER,
        KW_CLASS,
        KW_ABSTRACT,
        KW_OVERRIDE,
        KW_NULL,
        KW_STRING,
        KW_POINTER,
        TK_ARROW,     // ->
        TK_RAWSTRING, // "string literal" (raw content, not expanded to char array)
        KW_WEAK,
        TK_AND,
        TK_OR,
        TK_IMPLIES, // ==>
        KW_TRAIT,
        KW_IMPL,
        TK_RANGE, // ..
    } type;

    long long int_val;
    double float_val;
    string id;
    // Where the token starts (1-based), or 0 when it is unknown. `file` is
    // empty for source that was not read from a file.
    int line = 0;
    int column = 0;
    string file;

    // "file:line:column", "line:column" or "" when the position is unknown.
    string location() const {
        if (line == 0) return "";
        string position = std::to_string(line) + ":" + std::to_string(column);
        return file.empty() ? position : file + ":" + position;
    }

    static Token make_int(long long value) {
        Token token;
        token.type = TK_INT;
        token.int_val = value;
        return token;
    }

    static Token make_float(double value) {
        Token token;
        token.type = TK_FLOAT;
        token.float_val = value;
        return token;
    }

    static Token make_id(string id) {
        Token token;
        token.type = TK_ID;
        token.id = id;
        return token;
    }

    static Token make_operator(int type) {
        Token token;
        token.type = (Token::Type)type;
        return token;
    }

    static Token make_string(string value) {
        Token token;
        token.type = TK_RAWSTRING;
        token.id = value;
        return token;
    }

    static Token none() {
        Token token;
        token.type = NONE;
        return token;
    }
};
