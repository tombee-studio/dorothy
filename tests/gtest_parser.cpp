/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
#include <gtest/gtest.h>

#include "../include/lexer.hpp"
#include "../include/parser.hpp"
#include "snippet_parser.hpp"

TEST(ParserTest, ParseSimpleFunction) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func main() { return 1; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_EQ(program[0]->getName(), "main");
    EXPECT_FALSE(program[0]->isImport());
}

TEST(ParserTest, ParseFunctionWithOneArg) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func dbl(a: int) { return a; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_EQ(program[0]->getName(), "dbl");
    EXPECT_FALSE(program[0]->isImport());
}

TEST(ParserTest, ParseFunctionWithMultipleArgs) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func add(a: int, b: int) { return a; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_EQ(program[0]->getName(), "add");
}

TEST(ParserTest, ParseMultipleFunctions) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "func foo() { return 1; } "
        "func bar() { return 2; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 2u);
    EXPECT_EQ(program[0]->getName(), "foo");
    EXPECT_EQ(program[1]->getName(), "bar");
}

TEST(ParserTest, ParseFunctionCallInReturn) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "func test(a: int) { return a; } "
        "func main() { return test(3); }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 2u);
    EXPECT_EQ(program[0]->getName(), "test");
    EXPECT_EQ(program[1]->getName(), "main");
}

TEST(ParserTest, ParseFibonacci) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "func fibonacci(a: int) { "
        "  if(a > 1) { return a + fibonacci(a - 1); } "
        "  else { return 1; } "
        "} "
        "func main() { return fibonacci(10); }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 2u);
    EXPECT_EQ(program[0]->getName(), "fibonacci");
    EXPECT_EQ(program[1]->getName(), "main");
}

TEST(ParserTest, ParseForLoop) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "func main() { "
        "  var i: int; "
        "  for(i = 0; i < 5; i = i + 1) { } "
        "  return i; "
        "}");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_EQ(program[0]->getName(), "main");
}

TEST(ParserTest, ParseWhileLoop) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "func main() { "
        "  var i: int = 0; "
        "  while(i < 10) { i = i + 1; } "
        "  return i; "
        "}");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_EQ(program[0]->getName(), "main");
}

TEST(ParserTest, ParseImportFunction) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "import print; "
        "func main() { return 0; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 2u);
    EXPECT_TRUE(program[0]->isImport());
    EXPECT_EQ(program[0]->getName(), "print");
    EXPECT_FALSE(program[1]->isImport());
    EXPECT_EQ(program[1]->getName(), "main");
}

// --- 変数型宣言 ---

TEST(ParserTest, ParseCharVariableDecl) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func main() { var c: char; return 0; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_EQ(program[0]->getName(), "main");
}

TEST(ParserTest, ParseLongVariableDecl) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func main() { var l: long; return 0; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_EQ(program[0]->getName(), "main");
}

TEST(ParserTest, ParseFloatVariableDecl) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func main() { var f: float; return 0; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_EQ(program[0]->getName(), "main");
}

TEST(ParserTest, ParseDoubleVariableDecl) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func main() { var d: double; return 0; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_EQ(program[0]->getName(), "main");
}

TEST(ParserTest, ParseFloatLiteralAssignment) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func main() { var x: float = 3.14; return 0; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_EQ(program[0]->getName(), "main");
}

TEST(ParserTest, OldStyleDeclRejected) {
    // 旧来の C スタイル変数宣言はパースエラーになる
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func main() { int x; return x; }");
    EXPECT_THROW(parser.parse(tokens), ParseError);
}

TEST(ParserTest, ParseVarDecl) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func main() { var x: int = 0; return x; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_EQ(program[0]->getName(), "main");
}

TEST(ParserTest, ParseLetDecl) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func main() { let x: double = 0.0; return 0; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_EQ(program[0]->getName(), "main");
}

TEST(ParserTest, ParseVarNoInitializer) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func main() { var x: int; return 0; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
}

TEST(ParserTest, ParseLetRequiresInitializer) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func main() { let x: int; return 0; }");
    EXPECT_THROW(parser.parse(tokens), ParseError);
}

TEST(ParserTest, ParseTypedFunctionArgs) {
    Lexer lexer;
    SnippetParser parser;
    // 全型を引数に持つ関数がパースできること
    auto tokens = lexer.lex(
        "func f(a: char, b: int, c: long) { return 0; } "
        "func g(x: float, y: double) { return 0; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 2u);
    EXPECT_EQ(program[0]->getName(), "f");
    EXPECT_EQ(program[1]->getName(), "g");
}

// --- 戻り値型アノテーション ---

TEST(ParserTest, ParseFunctionWithIntReturnType) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func add(a: int, b: int): int { return a; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_EQ(program[0]->getName(), "add");
    EXPECT_EQ(program[0]->getRetType(), VarType::INT);
    EXPECT_TRUE(program[0]->hasExplicitRetType());
}

TEST(ParserTest, ParseFunctionWithLongReturnType) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func f(): long { return 0; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_EQ(program[0]->getRetType(), VarType::LONG);
    EXPECT_TRUE(program[0]->hasExplicitRetType());
}

TEST(ParserTest, ParseFunctionWithDoubleReturnType) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func pi(): double { return 3; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_EQ(program[0]->getRetType(), VarType::DOUBLE);
    EXPECT_TRUE(program[0]->hasExplicitRetType());
}

TEST(ParserTest, ParseFunctionWithFloatReturnType) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func f(): float { return 0; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_EQ(program[0]->getRetType(), VarType::FLOAT);
    EXPECT_TRUE(program[0]->hasExplicitRetType());
}

TEST(ParserTest, ParseFunctionWithCharReturnType) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func f(): char { return 0; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_EQ(program[0]->getRetType(), VarType::CHAR);
    EXPECT_TRUE(program[0]->hasExplicitRetType());
}

TEST(ParserTest, ParseFunctionWithoutReturnTypeHasNoExplicitRetType) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func main() { return 0; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_FALSE(program[0]->hasExplicitRetType());
}

TEST(ParserTest, ParseFunctionReturnTypeInvalidKeyword) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func f(): badtype { return 0; }");
    EXPECT_THROW(parser.parse(tokens), ParseError);
}

TEST(ParserTest, ParseFibonacciWithReturnType) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "func fib(n: int): int { "
        "  if (n <= 2) { return 1; } "
        "  return fib(n - 1) + fib(n - 2); "
        "} "
        "func main(): int { return fib(10); }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 2u);
    EXPECT_EQ(program[0]->getName(), "fib");
    EXPECT_EQ(program[0]->getRetType(), VarType::INT);
    EXPECT_TRUE(program[0]->hasExplicitRetType());
    EXPECT_EQ(program[1]->getName(), "main");
    EXPECT_TRUE(program[1]->hasExplicitRetType());
}

// ===== Multi-file import tests =====

#include <fstream>
#include <filesystem>

TEST(ParserTest, ImportDorothyFileSuccess) {
    namespace fs = std::filesystem;
    fs::path tmp_dir = fs::temp_directory_path() / "dorothy_test_import";
    fs::create_directories(tmp_dir);

    // lib.dorothy
    {
        std::ofstream ofs(tmp_dir / "lib.dorothy");
        ofs << "struct Point { var x: int; var y: int; }\n"
            << "func add(a: int, b: int): int { return a + b; }\n";
    }
    // main.dorothy
    {
        std::ofstream ofs(tmp_dir / "main.dorothy");
        ofs << "import \"lib.dorothy\";\n"
            << "func main(): int {\n"
            << "  var p: Point = Point(x=1, y=2);\n"
            << "  return add(p.x, p.y);\n"
            << "}\n";
    }

    SnippetParser parser;
    auto program = parser.parse_file((tmp_dir / "main.dorothy").string());
    ASSERT_EQ(program.size(), 2u);
    EXPECT_EQ(program[0]->getName(), "add");
    EXPECT_EQ(program[1]->getName(), "main");
    EXPECT_TRUE(parser.getStructDefs().count("Point") > 0);

    fs::remove_all(tmp_dir);
}

TEST(ParserTest, ImportDorothyMultipleMainThrows) {
    namespace fs = std::filesystem;
    fs::path tmp_dir = fs::temp_directory_path() / "dorothy_test_multi_main";
    fs::create_directories(tmp_dir);

    // sub.dorothy has main
    {
        std::ofstream ofs(tmp_dir / "sub.dorothy");
        ofs << "func main(): int { return 1; }\n";
    }
    // main.dorothy also has main
    {
        std::ofstream ofs(tmp_dir / "main.dorothy");
        ofs << "import \"sub.dorothy\";\n"
            << "func main(): int { return 2; }\n";
    }

    SnippetParser parser;
    EXPECT_THROW(parser.parse_file((tmp_dir / "main.dorothy").string()), ParseError);

    fs::remove_all(tmp_dir);
}

TEST(ParserTest, ImportDorothyDuplicateFunctionThrows) {
    namespace fs = std::filesystem;
    fs::path tmp_dir = fs::temp_directory_path() / "dorothy_test_dup_func";
    fs::create_directories(tmp_dir);

    {
        std::ofstream ofs(tmp_dir / "sub.dorothy");
        ofs << "func helper(): int { return 1; }\n";
    }
    {
        std::ofstream ofs(tmp_dir / "main.dorothy");
        ofs << "import \"sub.dorothy\";\n"
            << "func helper(): int { return 2; }\n"
            << "func main(): int { return helper(); }\n";
    }

    SnippetParser parser;
    EXPECT_THROW(parser.parse_file((tmp_dir / "main.dorothy").string()), ParseError);

    fs::remove_all(tmp_dir);
}

TEST(ParserTest, ImportDorothyDiamondDependencyDeduplicated) {
    namespace fs = std::filesystem;
    fs::path tmp_dir = fs::temp_directory_path() / "dorothy_test_diamond";
    fs::create_directories(tmp_dir);

    // common.dorothy
    {
        std::ofstream ofs(tmp_dir / "common.dorothy");
        ofs << "func common_func(): int { return 42; }\n";
    }
    // mod_a.dorothy imports common
    {
        std::ofstream ofs(tmp_dir / "mod_a.dorothy");
        ofs << "import \"common.dorothy\";\n"
            << "func a_func(): int { return common_func() + 1; }\n";
    }
    // mod_b.dorothy imports common
    {
        std::ofstream ofs(tmp_dir / "mod_b.dorothy");
        ofs << "import \"common.dorothy\";\n"
            << "func b_func(): int { return common_func() + 2; }\n";
    }
    // main.dorothy imports mod_a and mod_b
    {
        std::ofstream ofs(tmp_dir / "main.dorothy");
        ofs << "import \"mod_a.dorothy\";\n"
            << "import \"mod_b.dorothy\";\n"
            << "func main(): int { return a_func() + b_func(); }\n";
    }

    SnippetParser parser;
    auto program = parser.parse_file((tmp_dir / "main.dorothy").string());
    // common_func is imported only once, followed by a_func, b_func, main
    ASSERT_EQ(program.size(), 4u);
    EXPECT_EQ(program[0]->getName(), "common_func");
    EXPECT_EQ(program[1]->getName(), "a_func");
    EXPECT_EQ(program[2]->getName(), "b_func");
    EXPECT_EQ(program[3]->getName(), "main");

    fs::remove_all(tmp_dir);
}

TEST(ParserTest, ImportDorothyNonExistentFileThrows) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("import \"non_existent_file.dorothy\"; func main() { return 0; }");
    EXPECT_THROW(parser.parse(tokens), ParseError);
}

namespace {
// The error for a statement on line 2 of a program, or "" when it is accepted.
string statement_error(const string &statement) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func f(x: int) -> int { return x; } func main() -> int { var a: int = 3; var v: int[2] = {1, 2};\n" +
                            statement + "\nreturn 0; }");
    try {
        parser.parse(tokens);
    } catch (const std::exception &e) {
        return e.what();
    }
    return "";
}
}  // namespace

TEST(ParserTest, BinaryOperatorsNeedBothOperands) {
    for (string op : {"==", "!=", "<", ">", "<=", ">=", "+", "-", "*", "/", "%", "&&", "||"}) {
        string message = "expected an expression on both sides of '" + op + "'";
        EXPECT_EQ(statement_error("a = a " + op + " 1;"), "") << op;
        EXPECT_EQ(statement_error("a = a " + op + " ;"), "2:7: " + message);
        EXPECT_EQ(statement_error("a = (a " + op + ");"), "2:8: " + message);
        // `-` and `*` are prefix operators when nothing is on their left.
        if (op != "-" && op != "*") EXPECT_EQ(statement_error("a = " + op + " a;"), "2:5: " + message);
    }
    // The innermost operator is the one reported.
    EXPECT_EQ(statement_error("a = a + 1 * ;"), "2:11: expected an expression on both sides of '*'");
}

TEST(ParserTest, PrefixOperatorsNeedAnOperand) {
    for (string op : {"-", "*", "&", "!"}) {
        EXPECT_EQ(statement_error("a = " + op + ";"), "2:5: expected an expression after '" + op + "'");
        EXPECT_EQ(statement_error("a = 1 + " + op + ";"), "2:9: expected an expression after '" + op + "'");
    }
    for (string value : {"-a", "- -a", "-!a", "!-a", "-*&a"}) EXPECT_EQ(statement_error("a = " + value + ";"), "") << value;
}

TEST(ParserTest, MissingExpressionsAreErrors) {
    EXPECT_EQ(statement_error("a = ;"), "2:3: expected an expression after '='");
    EXPECT_EQ(statement_error("a = v[];"), "2:6: expected an index in '[ ]'");
    EXPECT_EQ(statement_error("a = ();"), "2:5: expected an expression in '( )'");
    EXPECT_EQ(statement_error("f(());"), "2:3: expected an expression in '( )'");
    EXPECT_EQ(statement_error("a = .x;"), "2:5: expected an expression before '.'");
    for (string statement : {"f(1, );", "if () { }", "while () { }", "for (; a; a = 1) { }", "for (a = 0; ; a = 1) { }",
                             "for (a = 0; a; ) { }", "{ while (a) }", "{ for (a = 0; a; a = 1) }"})
        EXPECT_EQ(statement_error(statement).substr(0, 2), "2:") << statement;
}

TEST(ParserTest, Implication) {
    for (string statement : {"a = a ==> 1;", "a = a==>a;", "a = a ==> a ==> 1;", "if (a ==> a) { }"})
        EXPECT_EQ(statement_error(statement), "") << statement;
    EXPECT_EQ(statement_error("a = a ==> ;"), "2:7: expected an expression on both sides of '==>'");
    EXPECT_EQ(statement_error("a = ==> a;"), "2:5: expected an expression on both sides of '==>'");
    EXPECT_EQ(statement_error("a = a == > b;"), "2:10: expected an expression on both sides of '>'");
}

// #338
TEST(ParserTest, AnInferredValueCanStartWithAString) {
    for (string value : {"\"a\"", "\"a\" + \"b\"", "\"a\" == \"b\"", "\"a\"[0]", "\"a\" != \"b\" && 1"})
        for (string keyword : {"let", "var"}) EXPECT_EQ(statement_error(keyword + " t = " + value + ";"), "") << value;
    EXPECT_EQ(statement_error("let t = \"a\" \"b\";"), "2:13: expected ';'");
    EXPECT_EQ(statement_error("let t = \"a\""), "3:1: expected ';'");
    EXPECT_EQ(statement_error("let t = \"a\" + ;"), "2:13: expected an expression on both sides of '+'");
}

// #343
TEST(ParserTest, SymbolsNeedNoSpaces) {
    for (string op : {"==", "!=", "<=", ">=", "&&", "||"})
        for (string right : {"a", "1"}) EXPECT_EQ(statement_error("if (a" + op + right + ") { }"), "") << op << right;
    // Here `>=` is the end of a type and a `=`.
    for (string statement : {"let p: pointer<int>=null;", "let p: pointer<int>=&a;", "let xs: Array<int>=[1]; let ys: Array<int>=xs;",
                             "let xs: Array<Array<int>>=[[1]];"})
        EXPECT_EQ(statement_error(statement), "") << statement;
    EXPECT_EQ(statement_error("let p: pointer<int>=;"), "2:21: expected expression after '='");
    // A default method is read once for the trait and once for each type.
    auto tokens = Lexer().lex("trait T { func f() -> int { let p: pointer<int>=null; if (p==null) { return 1; } return 0; } }"
                              "class A { constructor() { } } class B { constructor() { } } impl T for A { } impl T for B { }");
    SnippetParser parser;
    EXPECT_NO_THROW(parser.parse(tokens));
}

// The error for a program, or "" when it is accepted.
static string program_error(vector<Token> tokens) {
    SnippetParser parser;
    try {
        parser.parse(tokens);
    } catch (const std::exception &e) {
        return e.what();
    }
    return "";
}

// #336
TEST(ParserTest, MissingPartsAreErrors) {
    const std::pair<string, string> cases[] = {
        {"func main() -> int { return 0;", "1:31: position: 10"},
        {"func main() -> int { return f", "1:30: expected ';'"},
        {"func main() -> int", "1:19: expected function body"},
        {"func f() -> int\nfunc main() -> int { return 0; }", "2:1: expected function body"},
        {"struct S { var n: int; constructor(n: int) }", "1:44: expected constructor body"},
        {"func main() -> int { if (0) { return 1; } else }", "1:48: expected a statement"},
        {"func main() -> int { if (0) { return 1; } else", "1:47: expected a statement"},
        {"func main() -> int { if 1 { return 1; } return 0; }", "1:25: expected '(' at 8"},
        {"func main() -> int { while 1 { return 1; } return 0; }", "1:28: expected '(' at 8"},
        {"func main() -> int { for 1; 1; 1 { return 1; } return 0; }", "1:26: expected '(' at 8"},
    };
    for (auto &c : cases) EXPECT_EQ(program_error(Lexer().lex(c.first)), c.second) << c.first;
}

// #336: wherever a program ends, that is an error with a position.
TEST(ParserTest, ProgramsThatEndTooEarlyAreErrors) {
    const auto tokens = Lexer().lex(
        "import \"stdio.h\"; struct S { var x: int; constructor(x: int) { this.x = x; } }"
        "class C { weak var next: C?; var xs: long[]; constructor() { this.next = null; this.xs = [1, 2]; } }"
        "trait T { func f() -> int; func g() -> int { return this.f(); } } impl T for C { func f() -> int { return 1; } }"
        "func main() -> int { let t: any T = C(); let c = t as C; var v: int[2] = {1, 2}; let p: pointer<int> = &v[0];"
        " var i: int = 0; for (i = 0; i < 2; i = i + 1) { *p = -v[i] * 2; } while (!(i == 0) && c != null) i = i - 1;"
        " let s = S(1); if (s.x > 0 && c != null) { printf(\"%d\", c.g()); } else { return 1; } return 0; }");
    ASSERT_EQ(program_error(tokens), "");
    int depth = 0;
    for (size_t size = 1; size + 1 < tokens.size(); ++size) {
        const int last = tokens[size - 1].type;
        if (last == '{') depth++;
        if (last == '}') depth--;
        if (depth == 0 && (last == '}' || last == ';')) continue; // the end of a declaration
        vector<Token> start(tokens.begin(), tokens.begin() + size);
        start.push_back(tokens.back());
        const string error = program_error(start);
        EXPECT_TRUE(!error.empty() && isdigit(error[0])) << "after " << tokens[size - 1].location() << ": " << error;
    }
}
