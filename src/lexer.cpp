/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
#include "../include/lexer.hpp"

#include <cctype>
#include <cmath>
#include <cstdlib>

vector<Token> Lexer::lex(const string &p, const string &file) {
    int pos = 0;
    int line = 1, line_start = 0, scanned = 0;
    size_t first = tokens.size();
    auto scan_lines = [&](int end) {
        for (; scanned < end; scanned++)
            if (p[scanned] == '\n') { line++; line_start = scanned + 1; }
    };
    // Give the tokens pushed since the last call the position they started at.
    auto locate = [&](int start) {
        scan_lines(start);
        for (; first < tokens.size(); first++) {
            tokens[first].line = line;
            tokens[first].column = start - line_start + 1;
            tokens[first].file = file;
        }
    };
    while ((int)p.size() > pos) {
        int start = pos;
        try {
            tokenize(p, &pos);
        } catch (const LexerError &e) {
            Token at;
            scan_lines(start);
            at.line = line; at.column = start - line_start + 1; at.file = file;
            throw LexerError((at.location() + ": " + e.what()).c_str());
        }
        locate(start);
    }
    tokens.push_back(Token::make_operator(Token::TK_EOF));
    locate(pos);
    return tokens;
}

// Reads one token, or skips one piece of white space or one comment.
void Lexer::tokenize(const string &p, int* ppos) {
    if (skip(p, ppos)) return;
    if (tokenize_keyword(p, ppos, "if", Token::KW_IF)) return;
    if (tokenize_keyword(p, ppos, "else", Token::KW_ELSE)) return;
    if (tokenize_keyword(p, ppos, "var", Token::KW_VAR)) return;
    if (tokenize_keyword(p, ppos, "weak", Token::KW_WEAK)) return;
    if (tokenize_keyword(p, ppos, "let", Token::KW_LET)) return;
    if (tokenize_keyword(p, ppos, "struct", Token::KW_STRUCT)) return;
    if (tokenize_keyword(p, ppos, "class", Token::KW_CLASS)) return;
    if (tokenize_keyword(p, ppos, "abstract", Token::KW_ABSTRACT)) return;
    if (tokenize_keyword(p, ppos, "override", Token::KW_OVERRIDE)) return;
    if (tokenize_keyword(p, ppos, "constructor", Token::KW_CONSTRUCTOR)) return;
    if (tokenize_keyword(p, ppos, "this", Token::KW_THIS)) return;
    if (tokenize_keyword(p, ppos, "super", Token::KW_SUPER)) return;
    if (tokenize_keyword(p, ppos, "null", Token::KW_NULL)) return;
    if (tokenize_keyword(p, ppos, "double", Token::KW_DOUBLE)) return;
    if (tokenize_keyword(p, ppos, "float", Token::KW_FLOAT)) return;
    if (tokenize_keyword(p, ppos, "int", Token::KW_INT)) return;
    if (tokenize_keyword(p, ppos, "long", Token::KW_LONG)) return;
    if (tokenize_keyword(p, ppos, "pointer", Token::KW_POINTER)) return;
    if (tokenize_keyword(p, ppos, "char", Token::KW_CHAR)) return;
    if (tokenize_keyword(p, ppos, "string", Token::KW_STRING)) return;
    if (tokenize_keyword(p, ppos, "String", Token::KW_STRING)) return;
    if (tokenize_keyword(p, ppos, "while", Token::KW_WHILE)) return;
    if (tokenize_keyword(p, ppos, "return", Token::KW_RETURN)) return;
    if (tokenize_keyword(p, ppos, "func", Token::KW_FUNC)) return;
    if (tokenize_keyword(p, ppos, "for", Token::KW_FOR)) return;
    if (tokenize_keyword(p, ppos, "import", Token::KW_IMPORT)) return;
    if (tokenize_keyword(p, ppos, "trait", Token::KW_TRAIT)) return;
    if (tokenize_keyword(p, ppos, "impl", Token::KW_IMPL)) return;
    if (tokenize_keyword(p, ppos, "<=", Token::TK_LE)) return;
    if (tokenize_keyword(p, ppos, ">=", Token::TK_GE)) return;
    if (p.compare(*ppos, 3, "==>") == 0) {
        *ppos += 3;
        tokens.push_back(Token::make_operator(Token::TK_IMPLIES));
        return;
    }
    if (tokenize_keyword(p, ppos, "==", Token::TK_EQ)) return;
    if (tokenize_keyword(p, ppos, "!=", Token::TK_NE)) return;
    if (tokenize_keyword(p, ppos, "&&", Token::TK_AND)) return;
    if (tokenize_keyword(p, ppos, "||", Token::TK_OR)) return;
    if (tokenize_operator(p, ppos, '!')) return;
    if (tokenize_operator(p, ppos, '&')) return;
    if (tokenize_operator(p, ppos, ';')) return;
    if (tokenize_operator(p, ppos, '=')) return;
    if (tokenize_operator(p, ppos, ',')) return;
    if (tokenize_operator(p, ppos, '+')) return;
    if ((size_t)(*ppos + 1) < p.size() && p[*ppos] == '-' && p[*ppos + 1] == '>') {
        *ppos += 2;
        tokens.push_back(Token::make_operator(Token::TK_ARROW));
        return;
    }
    if (tokenize_operator(p, ppos, '-')) return;
    if (tokenize_operator(p, ppos, '*')) return;
    if (tokenize_operator(p, ppos, '/')) return;
    if (tokenize_operator(p, ppos, '%')) return;
    if (tokenize_operator(p, ppos, '>')) return;
    if (tokenize_operator(p, ppos, '<')) return;
    if (tokenize_operator(p, ppos, '{')) return;
    if (tokenize_operator(p, ppos, '}')) return;
    if (tokenize_operator(p, ppos, '(')) return;
    if (tokenize_operator(p, ppos, ')')) return;
    if (tokenize_operator(p, ppos, '[')) return;
    if (tokenize_operator(p, ppos, ']')) return;
    if (tokenize_operator(p, ppos, ':')) return;
    if (p.compare(*ppos, 2, "..") == 0) {
        *ppos += 2;
        tokens.push_back(Token::make_operator(Token::TK_RANGE));
        return;
    }
    if (tokenize_operator(p, ppos, '.')) return;
    if (tokenize_operator(p, ppos, '?')) return;
    if (tokenize_str(p, ppos)) return;
    if (tokenize_char(p, ppos)) return;
    if (tokenize_id(p, ppos)) return;
    if (tokenize_float(p, ppos)) return;
    if (tokenize_int(p, ppos)) return;
    throw LexerError(format("undefined token: %c", p[*ppos]).data());
}

bool Lexer::skip(const string &p, int* ppos) {
    if (p[*ppos] == ' ' || p[*ppos] == '\n' || p[*ppos] == '\t' || p[*ppos] == '\r') {
        (*ppos)++;
        return true;
    }
    if ((size_t)(*ppos + 1) < p.size() && p[*ppos] == '/' && p[*ppos + 1] == '/') {
        *ppos += 2;
        while (*ppos < (int)p.size() && p[*ppos] != '\n') {
            (*ppos)++;
        }
        return true;
    }
    return false;
}

bool Lexer::tokenize_int(const string &p, int* ppos) {
    int start = *ppos;
    if (p[start] < '0' || p[start] > '9') return false;
    while (p[*ppos] >= '0' && p[*ppos] <= '9') (*ppos)++;
    string str = p.substr(start, *ppos - start);
    try {
        tokens.push_back(Token::make_int(stoll(str)));
    } catch (const std::out_of_range &) {
        throw LexerError(("integer literal does not fit in a long: " + str).c_str());
    }
    return true;
}

bool Lexer::tokenize_char(const string &p, int* ppos) {
    if (p[*ppos] != '\'') return false;
    if (*ppos + 2 >= (int)p.size() || p[*ppos + 2] != '\'')
        throw LexerError("a character literal must be one ASCII character between single quotes, as in 'a'");
    tokens.push_back(Token::make_int(p[*ppos + 1]));
    *ppos += 3;
    return true;
}

bool Lexer::tokenize_str(const string &p, int* ppos) {
    if (p[*ppos] != '\"') return false;
    (*ppos)++;
    string s;
    // A line break in the source is '\n', also in a file with CRLF.
    auto add = [&] { if (p.compare(*ppos, 2, "\r\n") != 0) s += p[*ppos]; };
    auto check_end = [&] {
        if (*ppos >= (int)p.size()) throw LexerError("this string literal has no closing '\"'");
    };
    for (check_end(); p[*ppos] != '\"'; check_end()) {
        if (p[*ppos] == '\\') {
            (*ppos)++;
            check_end();
            switch (p[*ppos]) {
                case 'n':  s += '\n'; break;
                case 't':  s += '\t'; break;
                case 'r':  s += '\r'; break;
                case '\\': s += '\\'; break;
                case '"':  s += '"';  break;
                case '0':  s += '\0'; break;
                default:   add(); break;
            }
        } else {
            add();
        }
        (*ppos)++;
    }
    (*ppos)++;  // consume closing "
    tokens.push_back(Token::make_string(s));
    return true;
}

bool Lexer::tokenize_float(const string &p, int* ppos) {
    int start = *ppos;
    if (p[start] < '0' || p[start] > '9') return false;
    int i = start;
    while (p[i] >= '0' && p[i] <= '9') i++;
    if (p[i] != '.') return false;
    i++;
    if (p[i] < '0' || p[i] > '9') return false;
    while (p[i] >= '0' && p[i] <= '9') i++;
    string str = p.substr(start, i - start);
    *ppos = i;
    // Not stod(), which also rejects the numbers next to 0 that a double can still hold.
    double value = strtod(str.c_str(), nullptr);
    if (std::isinf(value) || (value == 0 && str.find_first_of("123456789") != string::npos))
        throw LexerError(("real number literal does not fit in a double: " + str).c_str());
    tokens.push_back(Token::make_float(value));
    return true;
}

bool Lexer::tokenize_id(const string &p, int* ppos) {
    int start = *ppos;
    if (!((p[start] >= 'A' && p[start] <= 'Z') || (p[start] >= 'a' && p[start] <= 'z'))) return false;
    while ((p[*ppos] >= 'A' && p[*ppos] <= 'Z') ||
           (p[*ppos] >= 'a' && p[*ppos] <= 'z') ||
           (p[*ppos] >= '0' && p[*ppos] <= '9') || p[*ppos] == '_')
        (*ppos)++;
    string str = p.substr(start, *ppos - start);
    tokens.push_back(Token::make_id(str));
    return true;
}

bool Lexer::tokenize_keyword(const string &p, int* ppos, const string &keyword,
                             Token::Type type) {
    int nextIndex = (*ppos) + keyword.size();
    if (p.compare(*ppos, keyword.size(), keyword) != 0) {
        return false;
    }
    // Reject a word if immediately followed by a letter or underscore (part of an
    // identifier). A symbol such as `==` ends there, as in `a==b`.
    char next = p[nextIndex];
    bool is_id_char = (next >= 'A' && next <= 'Z') ||
                      (next >= 'a' && next <= 'z') ||
                      (next >= '0' && next <= '9') ||
                      next == '_';
    if (is_id_char && std::isalpha((unsigned char)keyword[0])) return false;
    (*ppos) += keyword.size();
    tokens.push_back(Token::make_operator(type));
    return true;
}

bool Lexer::tokenize_operator(const string &p, int* ppos, char c) {
    if (p[*ppos] == c) {
        (*ppos)++;
        tokens.push_back(Token::make_operator((Token::Type)c));
        return true;
    } else
        return false;
}
