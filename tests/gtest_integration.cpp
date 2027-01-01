/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
#include <gtest/gtest.h>

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "../include/cpu.hpp"
#include "../include/lexer.hpp"
#include "../include/parser.hpp"
#include "dorothy_runner.hpp"
#include "snippet_parser.hpp"

static int run_program(const std::string& source) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(source);
    auto program = parser.parse(tokens);

    std::map<std::string, int> functions;
    std::vector<Code> codes;
    compile_program(program, codes, functions, 4);
    codes.insert(codes.begin(), Code::makeCode(Code::CALL, functions["main"], 0));
    codes.insert(codes.begin() + 1, Code::makeCode(Code::PUSHR, 2, 0));
    codes.insert(codes.begin() + 2, Code::makeCode(Code::POP, 2, 0));
    codes.insert(codes.begin() + 3, Code::makeCode(Code::EXIT, 0, 0));

    CPU cpu;
    cpu.set(codes);
    return cpu.exe();
}

// --- 算術演算 ---

TEST(IntegrationTest, ReturnConstant) {
    EXPECT_EQ(run_program("func main() { return 42; }"), 42);
}

TEST(IntegrationTest, Addition) {
    // test001 相当
    EXPECT_EQ(run_program("func main() { return 1 + 2; }"), 3);
}

TEST(IntegrationTest, Subtraction) {
    EXPECT_EQ(run_program("func main() { return 10 - 3; }"), 7);
}

TEST(IntegrationTest, Multiplication) {
    EXPECT_EQ(run_program("func main() { return 3 * 4; }"), 12);
}

TEST(IntegrationTest, Division) {
    EXPECT_EQ(run_program("func main() { return 10 / 2; }"), 5);
}

TEST(IntegrationTest, Modulo) {
    EXPECT_EQ(run_program("func main() { return 10 % 3; }"), 1);
}

// --- 比較演算 ---

TEST(IntegrationTest, CompareEQ) {
    EXPECT_EQ(run_program("func main() { return 3 == 3; }"), 1);
}

TEST(IntegrationTest, CompareEQ_False) {
    EXPECT_EQ(run_program("func main() { return 3 == 4; }"), 0);
}

TEST(IntegrationTest, CompareNE) {
    EXPECT_EQ(run_program("func main() { return 3 != 4; }"), 1);
}

TEST(IntegrationTest, CompareLT) {
    EXPECT_EQ(run_program("func main() { return 2 < 3; }"), 1);
}

TEST(IntegrationTest, CompareLE) {
    EXPECT_EQ(run_program("func main() { return 3 <= 3; }"), 1);
}

TEST(IntegrationTest, CompareGT) {
    EXPECT_EQ(run_program("func main() { return 4 > 3; }"), 1);
}

TEST(IntegrationTest, CompareGE) {
    EXPECT_EQ(run_program("func main() { return 3 >= 4; }"), 0);
}

// --- 変数 ---

TEST(IntegrationTest, VariableAssignment) {
    EXPECT_EQ(run_program(
        "func main() { var a: int = 5; return a; }"),
        5);
}

TEST(IntegrationTest, MultipleVariables) {
    EXPECT_EQ(run_program(
        "func main() { var a: int = 3; var b: int = 4; return a + b; }"),
        7);
}

// --- 制御フロー ---

TEST(IntegrationTest, IfTrueBranch) {
    EXPECT_EQ(run_program(
        "func main() { if(1 == 1) { return 1; } else { return 0; } }"),
        1);
}

TEST(IntegrationTest, IfFalseBranch) {
    EXPECT_EQ(run_program(
        "func main() { if(1 != 1) { return 1; } else { return 0; } }"),
        0);
}

TEST(IntegrationTest, WhileLoop) {
    EXPECT_EQ(run_program(
        "func main() {"
        "  var i: int = 0;"
        "  while(i < 5) { i = i + 1; }"
        "  return i;"
        "}"),
        5);
}

TEST(IntegrationTest, ForLoop) {
    // test003 相当: array[i] = i を埋めて array[3] を返す
    EXPECT_EQ(run_program(
        "func main() {"
        "  var array: int[5]; var i: int;"
        "  for(i = 0; i < 5; i = i + 1) { array[i] = i; }"
        "  return array[3];"
        "}"),
        3);
}

// --- 関数呼び出し ---

TEST(IntegrationTest, FunctionCall) {
    EXPECT_EQ(run_program(
        "func add(a: int, b: int) { return a + b; }"
        "func main() { return add(3, 4); }"),
        7);
}

TEST(IntegrationTest, FunctionCallPassByValue) {
    EXPECT_EQ(run_program(
        "func dbl(a: int) { return a + a; }"
        "func main() { return dbl(6); }"),
        12);
}

TEST(IntegrationTest, Recursion) {
    // test002 相当: fibonacci(10) = 10+9+...+2+1 = 55
    EXPECT_EQ(run_program(
        "func fibonacci(a: int) {"
        "  if(a > 1) { return a + fibonacci(a - 1); }"
        "  else { return 1; }"
        "}"
        "func main() { return fibonacci(10); }"),
        55);
}

// #129: example/fibonacci.dorothy の fib は 0 以下でも再帰が終わる
TEST(IntegrationTest, FibonacciStopsAtZeroAndNegative) {
    const std::string fib =
        "func fib(n: int): int {"
        "  if (n <= 2) { return 1; }"
        "  return fib(n - 1) + fib(n - 2);"
        "}";
    EXPECT_EQ(run_program(fib +
        "func main() { return fib(0) * 100 + fib(0 - 5) * 10 + fib(1); }"),
        111);
    EXPECT_EQ(run_program(fib + "func main() { return fib(10); }"), 55);
}

// --- 配列 ---

TEST(IntegrationTest, ArrayReadWrite) {
    EXPECT_EQ(run_program(
        "func main() { var a: int[3]; a[0] = 10; a[1] = 20; a[2] = 30; return a[1]; }"),
        20);
}

// --- 変数型 ---

TEST(IntegrationTest, CharVariableAssignment) {
    // char は 1 バイト整数。値の代入と参照が正しく動作する
    EXPECT_EQ(run_program(
        "func main() { var c: char = 65; return c; }"),
        65);
}

TEST(IntegrationTest, LongVariableAssignment) {
    // long は 8 バイト整数
    EXPECT_EQ(run_program(
        "func main() { var l: long = 999; return l; }"),
        999);
}

TEST(IntegrationTest, FloatZeroValue) {
    // main の戻り値は終了コードなので、実数は整数に変換される
    EXPECT_EQ(run_program(
        "func main() { var x: float = 0.0; return x; }"),
        0);
}

TEST(IntegrationTest, FloatAddition) {
    EXPECT_EQ(run_program(
        "func main() { var x: float = 1.0; var y: float = 1.0; return x + y; }"),
        2);
}

TEST(IntegrationTest, FloatSubtraction) {
    EXPECT_EQ(run_program(
        "func main() { var x: float = 5.0; var y: float = 2.0; return x - y; }"),
        3);
}

TEST(IntegrationTest, FloatMultiplication) {
    EXPECT_EQ(run_program(
        "func main() { var x: float = 2.0; var y: float = 3.0; return x * y; }"),
        6);
}

TEST(IntegrationTest, FloatDivision) {
    EXPECT_EQ(run_program(
        "func main() { var x: float = 9.0; var y: float = 3.0; return x / y; }"),
        3);
}

TEST(IntegrationTest, CharFunctionArg) {
    // char 型引数に整数値を渡して返却
    EXPECT_EQ(run_program(
        "func identity(c: char) { return c; }"
        "func main() { return identity(65); }"),
        65);
}

TEST(IntegrationTest, LongFunctionArg) {
    // long 型引数に整数値を渡して返却
    EXPECT_EQ(run_program(
        "func identity(l: long) { return l; }"
        "func main() { return identity(999); }"),
        999);
}

TEST(IntegrationTest, VarDeclarationWithInit) {
    EXPECT_EQ(run_program(
        "func main() { var x: int = 21; return x + x; }"),
        42);
}

TEST(IntegrationTest, VarDeclarationNoInit) {
    // var without initializer defaults to 0
    EXPECT_EQ(run_program(
        "func main() { var x: int; return x; }"),
        0);
}

TEST(IntegrationTest, LetDeclaration) {
    EXPECT_EQ(run_program(
        "func main() { let n: int = 7; return n * 6; }"),
        42);
}

TEST(IntegrationTest, LetConstAssignThrows) {
    // let への再代入はコンパイルエラーになる
    EXPECT_THROW(run_program(
        "func main() { let x: int = 1; x = 2; return x; }"),
        CompileError);
}

TEST(IntegrationTest, VarFloatWithInit) {
    EXPECT_EQ(run_program(
        "func main() { var f: float = 2.0; return f * f; }"),
        4);
}

TEST(IntegrationTest, MultipleTypedVariables) {
    // 複数の型を同一スコープで使用
    EXPECT_EQ(run_program(
        "func main() {"
        "  var a: char = 1;"
        "  var b: int  = 2;"
        "  var c: long = 3;"
        "  return a + b + c;"
        "}"),
        6);
}

// --- 演算子の結合 ---

static int eval_vm(const std::string& expr) {
    return run_program("func main() { return " + expr + "; }");
}

TEST(IntegrationTest, AdditiveOperatorsAreLeftAssociative) {
    EXPECT_EQ(eval_vm("10 - 3 - 2"), 5);
    EXPECT_EQ(eval_vm("10 - 3 + 2"), 9);
    EXPECT_EQ(eval_vm("20 - 1 - 2 - 3 + 4"), 18);
    EXPECT_EQ(eval_vm("10 - (3 - 2)"), 9);
}

TEST(IntegrationTest, MultiplicativeOperatorsAreLeftAssociative) {
    EXPECT_EQ(eval_vm("100 / 10 / 5"), 2);
    EXPECT_EQ(eval_vm("20 / 2 * 5"), 50);
    EXPECT_EQ(eval_vm("7 * 3 / 2"), 10);
    EXPECT_EQ(eval_vm("100 % 7 * 3"), 6);
    EXPECT_EQ(eval_vm("100 / (10 / 5)"), 50);
}

TEST(IntegrationTest, AssociativityKeepsPrecedence) {
    EXPECT_EQ(eval_vm("50 - 20 / 2 / 5 - 3 * 4"), 36);
    EXPECT_EQ(eval_vm("10 - 3 - 2 == 5"), 1);
    EXPECT_EQ(eval_vm("-2 - 3 + 10"), 5);
    EXPECT_EQ(eval_vm("10 - -3 - 2"), 11);
    EXPECT_EQ(eval_vm("-20 / 2 * -3"), 30);
}

// --- #223: 代入を式の値として使う ---

static void expect_both(const std::string& source, int expected) {
    EXPECT_EQ(run_program(source), expected) << "VM: " << source;
    EXPECT_EQ(run_dorothy(source), expected) << "native: " << source;
}

static std::string with_n(const std::string& body) {
    return "func main() -> int { var n: int = 3; " + body + " }";
}

TEST(AssignValueTest, IssueExamples) {
    expect_both(with_n("if ((n = 4)) { } return n;"), 4);
    expect_both(with_n("if ((n = 0)) { return 9; } return n;"), 0);
    expect_both(with_n("var m: int = 0; m = (n = 4); return m * 10 + n;"), 44);
    expect_both(with_n("return (n = 4);"), 4);
}

TEST(AssignValueTest, OtherVariablesKeepTheirValues) {
    const std::string vars = "var a: int = 1; var b: int = 2; ";
    const std::string sum = " return a * 100 + b * 10 + n;";
    expect_both(with_n(vars + "if ((n = 4)) { }" + sum), 124);
    expect_both(with_n(vars + "a = b = n = 1;" + sum), 111);
    expect_both(with_n(vars + "b = 1 + (n = 4);" + sum), 154);
    expect_both(with_n(vars + "if (a && (n = 4)) { b = 5; }" + sum), 154);
    expect_both(with_n(vars + "if (a && (n = 0)) { b = 5; }" + sum), 120);
    expect_both(with_n(vars + "if (0 || (n = 4)) { b = 5; }" + sum), 154);
    expect_both(with_n(vars + "if (a || (n = 4)) { b = 5; }" + sum), 153);
    expect_both(with_n(vars + "while ((n = n - 1)) { b = b + 1; }" + sum), 140);
    expect_both("func sub(x: int, y: int) -> int { return x - y; } " +
                with_n(vars + "b = sub((n = 7), (a = 1));" + sum), 167);
}

TEST(AssignValueTest, FieldsAndElements) {
    expect_both("struct P { var x: int; var y: int; constructor() { this.x = 1; this.y = 2; } } "
                "func main() -> int { var p = P(); var n: int = 0; "
                "n = (p.x = 4); if ((p.y = 5)) { n = n + 1; } "
                "return n * 10 + p.x + p.y; }", 59);
    expect_both("func main() -> int { var xs: int[3]; var n: int = 0; "
                "n = (xs[1] = 4); xs[0] = (xs[2] = 2); "
                "return n * 10 + xs[0] + xs[1] + xs[2]; }", 48);
}

TEST(AssignValueTest, FloatingPointValue) {
    expect_both("func main() -> int { var a: double = 0.0; var b: double = 0.0; "
                "b = (a = 1.5) + 1.0; if (b == 2.5) { return 7; } return 1; }", 7);
}

// VM では、関数のローカル変数のアドレスから呼び出し時のスタックの深さが分かる。
TEST(AssignValueTest, StatementsKeepTheStackDepth) {
    auto growth = [](const std::string& statement) {
        return run_program(
            "struct P { var x: int; constructor() { this.x = 1; } } "
            "func depth() -> int { var x: int = 0; return &x; } "
            "func main() -> int { var p = P(); var xs: int[3]; var i: int = 0; "
            "var n: int = 0; var before: int = 0; before = depth(); " +
            statement + " return before - depth(); }");
    };
    EXPECT_EQ(growth(""), 0);
    EXPECT_EQ(growth("n = 1;"), 0);
    EXPECT_EQ(growth("n = i = 1;"), 0);
    EXPECT_EQ(growth("p.x = 1;"), 0);
    EXPECT_EQ(growth("xs[1] = 1;"), 0);
    EXPECT_EQ(growth("n + 1;"), 0);
    EXPECT_EQ(growth("depth();"), 0);
    EXPECT_EQ(growth("if ((n = 1)) { }"), 0);
    EXPECT_EQ(growth("if (i || (n = 1)) { }"), 0);
    EXPECT_EQ(growth("while (i < 5) { i = i + 1; }"), 0);
    EXPECT_EQ(growth("for (i = 0; i < 5; i = i + 1) { n = i; p.x = i; xs[1] = i; }"), 0);
}

// 1 回に 1 語でも残れば、VM のスタック (STACK_SIZE 語) を使い切る回数。
TEST(AssignValueTest, LongLoopsDoNotExhaustTheStack) {
    const std::string limit = std::to_string(STACK_SIZE + 10);
    EXPECT_EQ(run_program("func main() -> int { var i: int = 0; var n: int = 0; "
                          "for (i = 0; i < " + limit + "; i = i + 1) { n = i; } return i - n; }"), 1);
}

// --- 後で宣言した関数 (#226) ---

// Runs the program on both backends, which must agree.
static int run_both(const std::string& source) {
    int vm = run_program(source);
    EXPECT_EQ(run_dorothy(source), vm) << source;
    return vm;
}

TEST(IntegrationTest, CallsAFunctionDeclaredLater) {
    EXPECT_EQ(run_both("func main() -> int { return g(); } func g() -> int { return 3; }"), 3);
    EXPECT_EQ(run_both("func main() -> int { g(1); return g(2) + g(g(3)) + h(4); }\n"
                       "func g(n: int) -> int { return n + h(n); } func h(n: int) -> int { return n * 2; }"), 6 + 27 + 8);
    EXPECT_EQ(run_both("func main() -> int { return even(7) * 10 + odd(7); }\n"
                       "func even(n: int) -> int { if (n == 0) return 1; return odd(n - 1); }\n"
                       "func odd(n: int) -> int { if (n == 0) return 0; return even(n - 1); }"), 1);
}

// The types of the parameters and of the result are known before the declaration.
TEST(IntegrationTest, ConvertsTheValuesOfAFunctionDeclaredLater) {
    EXPECT_EQ(run_both("func main() -> int { let x: int = half(5) * 10.0; return x + whole(2.9); }\n"
                       "func half(x: double) -> double { return x / 2.0; } func whole(n: int) -> int { return n; }"), 27);
    EXPECT_EQ(run_both("struct P { var x: int; } impl P { func next() -> int { return add(this.x, 1); } }\n"
                       "func main() -> int { let p: P = P(x=4); return p.next(); }\n"
                       "func add(a: int, b: int) -> int { return a + b; }"), 5);
}

TEST(IntegrationTest, AFunctionWithoutADeclarationIsStillAnError) {
    EXPECT_THROW(run_program("func main() -> int { return g(); }"), CompileError);
    try { // the check cannot tell when a C header may declare it
        run_program("import \"stdio.h\"; func main() -> int { return g(); }");
        ADD_FAILURE() << "no error";
    } catch (const CompileError& e) {
        EXPECT_STREQ(e.what(), "1:47: undefined function: g");
    }
}
