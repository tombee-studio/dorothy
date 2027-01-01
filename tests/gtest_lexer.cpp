/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
#include <gtest/gtest.h>

#include <limits>

#include "../include/lexer.hpp"

TEST(LexerTest, EmptyInputEndsWithEOF) {
    Lexer lexer;
    auto tokens = lexer.lex("");
    ASSERT_EQ(tokens.size(), 1u);
    EXPECT_EQ(tokens[0].type, Token::TK_EOF);
}

TEST(LexerTest, LexInteger) {
    Lexer lexer;
    auto tokens = lexer.lex("42");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::TK_INT);
    EXPECT_EQ(tokens[0].int_val, 42);
    EXPECT_EQ(tokens[1].type, Token::TK_EOF);
}

TEST(LexerTest, LexZero) {
    Lexer lexer;
    auto tokens = lexer.lex("0");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::TK_INT);
    EXPECT_EQ(tokens[0].int_val, 0);
}

TEST(LexerTest, LexIdentifier) {
    Lexer lexer;
    auto tokens = lexer.lex("foo");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::TK_ID);
    EXPECT_EQ(tokens[0].id, "foo");
}

TEST(LexerTest, LexIdentifierWithUnderscore) {
    Lexer lexer;
    auto tokens = lexer.lex("foo_bar");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::TK_ID);
    EXPECT_EQ(tokens[0].id, "foo_bar");
}

TEST(LexerTest, LexKeywordInt) {
    Lexer lexer;
    auto tokens = lexer.lex("int");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::KW_INT);
}

TEST(LexerTest, LexKeywordFunc) {
    Lexer lexer;
    auto tokens = lexer.lex("func");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::KW_FUNC);
}

TEST(LexerTest, LexKeywordIf) {
    Lexer lexer;
    auto tokens = lexer.lex("if");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::KW_IF);
}

TEST(LexerTest, LexKeywordElse) {
    Lexer lexer;
    auto tokens = lexer.lex("else");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::KW_ELSE);
}

TEST(LexerTest, LexKeywordWhile) {
    Lexer lexer;
    auto tokens = lexer.lex("while");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::KW_WHILE);
}

TEST(LexerTest, LexKeywordReturn) {
    Lexer lexer;
    auto tokens = lexer.lex("return");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::KW_RETURN);
}

TEST(LexerTest, LexKeywordFor) {
    Lexer lexer;
    auto tokens = lexer.lex("for");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::KW_FOR);
}

TEST(LexerTest, KeywordNotMatchedInsideIdentifier) {
    Lexer lexer;
    auto tokens = lexer.lex("ifoo");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::TK_ID);
    EXPECT_EQ(tokens[0].id, "ifoo");
}

TEST(LexerTest, LexOperatorPlus) {
    Lexer lexer;
    auto tokens = lexer.lex("+");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, static_cast<Token::Type>('+'));
}

TEST(LexerTest, LexOperatorMinus) {
    Lexer lexer;
    auto tokens = lexer.lex("-");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, static_cast<Token::Type>('-'));
}

TEST(LexerTest, LexOperatorStar) {
    Lexer lexer;
    auto tokens = lexer.lex("*");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, static_cast<Token::Type>('*'));
}

TEST(LexerTest, LexOperatorSlash) {
    Lexer lexer;
    auto tokens = lexer.lex("/");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, static_cast<Token::Type>('/'));
}

TEST(LexerTest, LexOperatorAssign) {
    Lexer lexer;
    auto tokens = lexer.lex("=");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, static_cast<Token::Type>('='));
}

TEST(LexerTest, LexOperatorEQ) {
    Lexer lexer;
    auto tokens = lexer.lex("==");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::TK_EQ);
}

TEST(LexerTest, LexOperatorNE) {
    Lexer lexer;
    auto tokens = lexer.lex("!=");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::TK_NE);
}

TEST(LexerTest, LexOperatorLE) {
    Lexer lexer;
    auto tokens = lexer.lex("<=");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::TK_LE);
}

TEST(LexerTest, LexOperatorGE) {
    Lexer lexer;
    auto tokens = lexer.lex(">=");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::TK_GE);
}

TEST(LexerTest, LexArithmeticExpression) {
    Lexer lexer;
    auto tokens = lexer.lex("1 + 2");
    ASSERT_EQ(tokens.size(), 4u);
    EXPECT_EQ(tokens[0].type, Token::TK_INT);
    EXPECT_EQ(tokens[0].int_val, 1);
    EXPECT_EQ(tokens[1].type, static_cast<Token::Type>('+'));
    EXPECT_EQ(tokens[2].type, Token::TK_INT);
    EXPECT_EQ(tokens[2].int_val, 2);
    EXPECT_EQ(tokens[3].type, Token::TK_EOF);
}

TEST(LexerTest, LexFunctionDeclaration) {
    Lexer lexer;
    // func main ( ) { return 1 ; } EOF => 9 tokens
    auto tokens = lexer.lex("func main() { return 1; }");
    ASSERT_GE(tokens.size(), 9u);
    EXPECT_EQ(tokens[0].type, Token::KW_FUNC);
    EXPECT_EQ(tokens[1].type, Token::TK_ID);
    EXPECT_EQ(tokens[1].id, "main");
    EXPECT_EQ(tokens.back().type, Token::TK_EOF);
}

TEST(LexerTest, LexCharLiteral) {
    Lexer lexer;
    auto tokens = lexer.lex("'A'");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::TK_INT);
    EXPECT_EQ(tokens[0].int_val, 'A');
}

TEST(LexerTest, LexUndefinedTokenThrows) {
    Lexer lexer;
    EXPECT_THROW(lexer.lex("@"), LexerError);
}

// --- 型キーワード ---

TEST(LexerTest, LexKeywordChar) {
    Lexer lexer;
    auto tokens = lexer.lex("char");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::KW_CHAR);
}

TEST(LexerTest, LexKeywordLong) {
    Lexer lexer;
    auto tokens = lexer.lex("long");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::KW_LONG);
}

TEST(LexerTest, LexKeywordFloat) {
    Lexer lexer;
    auto tokens = lexer.lex("float");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::KW_FLOAT);
}

TEST(LexerTest, LexKeywordDouble) {
    Lexer lexer;
    auto tokens = lexer.lex("double");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::KW_DOUBLE);
}

TEST(LexerTest, TypeKeywordNotMatchedInsideIdentifier) {
    Lexer lexer;
    // "charset" は char キーワードではなく識別子として読まれる
    auto tokens = lexer.lex("charset");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::TK_ID);
    EXPECT_EQ(tokens[0].id, "charset");
}

// #343: a symbol ends where it ends, but a keyword does not end inside a name.
TEST(LexerTest, SymbolsRightBeforeANameOrANumber) {
    const std::pair<string, int> symbols[] = {{"==", Token::TK_EQ}, {"!=", Token::TK_NE}, {"<=", Token::TK_LE},
                                              {">=", Token::TK_GE}, {"&&", Token::TK_AND}, {"||", Token::TK_OR}};
    for (auto &symbol : symbols)
        for (string right : {"b", "Z", "if", "0", "9.5"}) {
            auto tokens = Lexer().lex("a" + symbol.first + right);
            ASSERT_EQ(tokens.size(), 4u) << symbol.first << right;
            EXPECT_EQ(tokens[1].type, symbol.second) << symbol.first << right;
            EXPECT_EQ(tokens[2].column, 4) << symbol.first << right;
        }
    for (string name : {"iffy", "int_x", "for1", "nullable"}) {
        auto tokens = Lexer().lex(name);
        ASSERT_EQ(tokens.size(), 2u) << name;
        EXPECT_EQ(tokens[0].id, name);
    }
}

// --- 浮動小数点リテラル ---

TEST(LexerTest, LexFloatLiteral) {
    Lexer lexer;
    auto tokens = lexer.lex("3.14");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::TK_FLOAT);
    EXPECT_DOUBLE_EQ(tokens[0].float_val, 3.14);
}

TEST(LexerTest, LexFloatLiteralWhole) {
    Lexer lexer;
    auto tokens = lexer.lex("1.0");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::TK_FLOAT);
    EXPECT_DOUBLE_EQ(tokens[0].float_val, 1.0);
}

TEST(LexerTest, IntegerNotLexedAsFloat) {
    // 小数点なし整数は TK_INT になる
    Lexer lexer;
    auto tokens = lexer.lex("42");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].type, Token::TK_INT);
}

// --- CRLF の改行 ---

TEST(LexerTest, CRLFReadsTheSameAsLF) {
    const string lf =
        "import \"a.dorothy\";\n"
        "// comment\n"
        "\n"
        "func main() -> int { // comment\n"
        "\tlet s: string = \"first\n"
        "second \\\n"
        "third\";\n"
        "    if\n"
        "    (1.5 > 'a') { return 12\n"
        "; }\n"
        "    return\n"
        "count\n"
        "}\n"
        "// the end\n";
    string crlf;
    for (char c : lf) crlf += c == '\n' ? string("\r\n") : string(1, c);

    Lexer lf_lexer, crlf_lexer;
    auto expected = lf_lexer.lex(lf), actual = crlf_lexer.lex(crlf);
    ASSERT_EQ(actual.size(), expected.size());
    for (size_t i = 0; i < expected.size(); i++) {
        SCOPED_TRACE(expected[i].location());
        EXPECT_EQ(actual[i].type, expected[i].type);
        EXPECT_EQ(actual[i].id, expected[i].id);
        // Only the tokens of these types set the values.
        if (expected[i].type == Token::TK_INT) EXPECT_EQ(actual[i].int_val, expected[i].int_val);
        if (expected[i].type == Token::TK_FLOAT) EXPECT_EQ(actual[i].float_val, expected[i].float_val);
        EXPECT_EQ(actual[i].location(), expected[i].location());
    }
}

TEST(LexerTest, CarriageReturnInAStringIsKeptWithoutANewline) {
    Lexer lexer;
    auto tokens = lexer.lex("\"a\\r\\nb\rc\"");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[0].id, "a\r\nb\rc");
}

// #235: the error has the position where the literal starts.
TEST(LexerTest, UnclosedLiteralsAreErrors) {
    const string text = "no closing '\"'", character = "must be one ASCII character";
    const std::pair<string, string> cases[] = {
        {"\"", text}, {"\"abc; return 0; }\n", text}, {"\"abc\\", text}, {"\"abc\\\"", text}, {"\"abc\r", text},
        {"'", character}, {"'a", character}, {"''", character}, {"'ab'", character}, {"'a;\n'", character}, {"'\\n'", character},
    };
    for (auto& c : cases) {
        try {
            Lexer().lex("let s =\n  " + c.first, "a.dorothy");
            ADD_FAILURE() << "no error: " << c.first;
        } catch (const LexerError& e) {
            EXPECT_EQ(string(e.what()).find("a.dorothy:2:3: "), 0u) << c.first << " -> " << e.what();
            EXPECT_NE(string(e.what()).find(c.second), string::npos) << c.first << " -> " << e.what();
        }
    }
}

// #336: these come between 'Z' and 'a' in ASCII, and are not letters.
TEST(LexerTest, SymbolsBetweenTheLettersAreErrors) {
    for (string symbol : {"^", "`", "\\", "_"}) {
        try {
            Lexer().lex("return\n  " + symbol + "a;", "a.dorothy");
            ADD_FAILURE() << "no error: " << symbol;
        } catch (const LexerError& e) {
            EXPECT_EQ(string(e.what()), "a.dorothy:2:3: undefined token: " + symbol);
        }
    }
    EXPECT_EQ(Lexer().lex("aZ_z9")[0].id, "aZ_z9");
}

// #335
TEST(LexerTest, RealNumbersThatDoNotFitAreErrors) {
    auto zeros = [](int count) { return string(count, '0'); };
    for (string number : {"1" + zeros(310) + ".0", "17976931348623159" + zeros(292) + ".0", "0." + zeros(330) + "1",
                          "0." + zeros(323) + "2"}) {
        try {
            Lexer().lex("let x =\n  " + number + ";", "a.dorothy");
            ADD_FAILURE() << "no error: " << number;
        } catch (const LexerError& e) {
            EXPECT_EQ(string(e.what()), "a.dorothy:2:3: real number literal does not fit in a double: " + number);
        }
    }
    EXPECT_EQ(Lexer().lex("17976931348623157" + zeros(292) + ".0")[0].float_val, std::numeric_limits<double>::max());
    EXPECT_EQ(Lexer().lex("0." + zeros(323) + "5")[0].float_val, std::numeric_limits<double>::denorm_min());
    EXPECT_EQ(Lexer().lex("0." + zeros(400))[0].float_val, 0.0);
}

TEST(LexerTest, ClosedLiteralsAtTheEndOfTheSource) {
    EXPECT_EQ(Lexer().lex("\"a\\\"\"")[0].id, "a\"");
    EXPECT_EQ(Lexer().lex("\"\"")[0].id, "");
    EXPECT_EQ(Lexer().lex("'a'")[0].int_val, 'a');
    EXPECT_EQ(Lexer().lex("\'\'\'")[0].int_val, '\'');
}

// `..` is one token, also right after a number, which is not a fraction then.
TEST(LexerTest, Ranges) {
    Lexer lexer;
    auto tokens = lexer.lex("0..n 1.5 a.b");
    vector<Token::Type> types;
    for (auto &token : tokens) types.push_back(token.type);
    ASSERT_GE(tokens.size(), 7u);
    EXPECT_EQ(types[0], Token::TK_INT);
    EXPECT_EQ(types[1], Token::TK_RANGE);
    EXPECT_EQ(types[2], Token::TK_ID);
    EXPECT_EQ(types[3], Token::TK_FLOAT);
    EXPECT_EQ(types[5], (Token::Type)'.');
}
