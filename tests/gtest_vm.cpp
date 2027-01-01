/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
// What only the VM does. The programs that give the same result on the VM and
// with LLVM are in tests/language/ and have `--- vm`.
#include <gtest/gtest.h>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <vector>
#include "../include/cpu.hpp"
#include "../include/lexer.hpp"
#include "../include/parser.hpp"
#include "snippet_parser.hpp"

static int run(vector<Function *> program) {
    map<string, int> functions;
    vector<Code> codes;
    compile_program(program, codes, functions, 4);
    codes.insert(codes.begin(), Code::makeCode(Code::CALL, functions.at("main"), 0));
    codes.insert(codes.begin() + 1, Code::makeCode(Code::PUSHR, 2, 0));
    codes.insert(codes.begin() + 2, Code::makeCode(Code::POP, 2, 0));
    codes.insert(codes.begin() + 3, Code::makeCode(Code::EXIT, 0, 0));
    CPU cpu;
    cpu.set(codes);
    return cpu.exe();
}
static int run(const string &source) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(source);
    return run(parser.parse(tokens));
}

TEST(VmTest, MemoryIsNotOnTheStack) {
    EXPECT_LT(sizeof(CPU), STACK_SIZE * sizeof(int));
}

TEST(VmTest, PointerDemo) {
    Parser parser;
    EXPECT_EQ(run(parser.parse_file("example/pointer_demo.dorothy")), 0);
}

// The address of a local variable shows how deep the stack is when a function is called.
TEST(VmTest, StatementsKeepTheStackDepth) {
    auto growth = [](const std::string& statement) {
        return run(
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

// If each iteration left one word, this would use up the stack (STACK_SIZE words).
TEST(VmTest, LongLoopsDoNotExhaustTheStack) {
    const std::string limit = std::to_string(STACK_SIZE + 10);
    EXPECT_EQ(run("func main() -> int { var i: int = 0; var n: int = 0; "
                  "for (i = 0; i < " + limit + "; i = i + 1) { n = i; } return i - n; }"), 1);
}

TEST(VmTest, ArraysLargerThanTheStackAreAnError) {
    EXPECT_THROW(run("func main() -> int { var xs: char[300000]; return xs[0]; }"), CantAccessToBadFieldException);
}

TEST(VmTest, AFunctionWithoutADeclarationIsAnError) {
    try { // the check of names cannot tell when a C header that clang cannot read may declare it
        run("import \"no.h\"; func main() -> int { return g(); }");
        ADD_FAILURE() << "no error";
    } catch (const CompileError &e) {
        EXPECT_STREQ(e.what(), "1:44: undefined function: g");
    }
}

// The VM has no bytes, so it must not give another result.
TEST(VmTest, APlainPointerCannotCountBytes) {
    for (const string use : {"p = p + 1;", "p = 1 + p;", "p = p - 1;", "return p - p;"}) {
        try {
            run("func main() -> int {\nvar n: int = 1; var p: pointer = &n;\n" + use + " return 0; }");
            ADD_FAILURE() << use;
        } catch (const CompileError &e) {
            EXPECT_EQ(string(e.what()).compare(0, 2, "3:"), 0) << e.what();
            EXPECT_NE(string(e.what()).find("pointer<T>"), string::npos) << e.what();
        }
    }
}

// Every operator and conversion on every pair of numeric types. With LLVM,
// tests/language/numbers.txt checks them.
namespace {
// A number as an expression computes it: a 64-bit integer or a double.
struct Number { bool real; long long i; double d; };
Number whole(long long i) { return {false, i, 0}; }
Number fraction(double d) { return {true, 0, d}; }
double as_real(const Number &n) { return n.real ? n.d : (double)n.i; }
bool is_true(const Number &n) { return n.real ? n.d != 0 : n.i != 0; }

struct NumericType { string name; vector<Number> left, right; };
const vector<NumericType> kNumericTypes = {
    {"char", {whole(100), whole(-128), whole(0)}, {whole(7), whole(-3), whole(2)}},
    {"int", {whole(100000), whole(-2147483648LL), whole(0)}, {whole(3), whole(-65536), whole(2147483647)}},
    {"long", {whole(3000000000), whole(-9000000000001), whole(0)}, {whole(7), whole(-3000000000), whole(2)}},
    {"float", {fraction(0.1f), fraction(-2.5), fraction(0)}, {fraction(0.75), fraction(-3.3f), fraction(16777216)}},
    {"double", {fraction(0.1), fraction(-3000000000.5), fraction(0)}, {fraction(0.3), fraction(-7.75), fraction(1e10)}},
};

// The value of a variable of this type after the number is stored in it.
Number stored(const Number &n, const string &type) {
    if (type == "double") return fraction(as_real(n));
    if (type == "float") return fraction(n.real ? (float)n.d : (float)n.i);
    long long i = n.real ? (long long)n.d : n.i;
    return whole(type == "char" ? (signed char)i : type == "int" ? (int)i : i);
}
string literal(const Number &n) {
    if (!n.real) return std::to_string(n.i);
    char text[400];
    snprintf(text, sizeof(text), "%.60f", n.d); // exact, without an exponent
    return text;
}
Number calculate(char op, const Number &a, const Number &b) {
    if (a.real || b.real) {
        double x = as_real(a), y = as_real(b);
        return fraction(op == '+' ? x + y : op == '-' ? x - y : op == '*' ? x * y : op == '/' ? x / y : std::fmod(x, y));
    }
    unsigned long long x = a.i, y = b.i;
    return whole(op == '+' ? x + y : op == '-' ? x - y : op == '*' ? x * y : op == '/' ? a.i / b.i : a.i % b.i);
}
bool compare(const string &op, const Number &a, const Number &b) {
    auto test = [&](auto x, auto y) {
        return op == "==" ? x == y : op == "!=" ? x != y : op == "<" ? x < y : op == "<=" ? x <= y : op == ">" ? x > y : x >= y;
    };
    return a.real || b.real ? test(as_real(a), as_real(b)) : test(a.i, b.i);
}

// A program that returns the number of the first check that fails, or 0.
struct Checks {
    vector<string> names{"none"};
    string code;
    // Also halves the value, because that depends on whether it is an integer.
    void equal(const string &expression, const Number &expected, const string &before = "") {
        code += before;
        for (auto &check : {std::make_pair("(" + expression + ")", expected),
                            std::make_pair("(" + expression + ") / 2", calculate('/', expected, whole(2)))}) {
            code += "if (" + check.first + " != " + literal(check.second) + ") { return " + std::to_string(names.size()) + "; }\n";
            names.push_back(before + check.first + " is not " + literal(check.second));
        }
    }
};

// Checks a for the types T and U, with `a` of type T and `b` of type U. `fill`
// adds the checks for one pair of values.
template <typename Fill>
void each_pair(const string &definitions, Fill fill) {
    for (auto &t : kNumericTypes) for (auto &u : kNumericTypes) {
        SCOPED_TRACE(t.name + " and " + u.name);
        Checks checks;
        string source = definitions, calls;
        for (size_t i = 0; i < t.left.size(); i++) {
            string name = "check" + std::to_string(i);
            checks.code += "func " + name + "() -> int { var a: @T = " + literal(t.left[i]) + "; var b: @U = " + literal(u.right[i]) + ";\n";
            fill(checks, t.left[i], u.right[i], stored(t.left[i], u.name), t.name, u.name);
            checks.code += "return 0; }\n";
            calls += "r = " + name + "(); if (r) { return r; } ";
        }
        ASSERT_LT(checks.names.size(), 256u); // the exit code has 8 bits
        source += checks.code + "func main() -> int { var r: int; " + calls + "return 0; }";
        for (auto &type : {std::make_pair(string("@T"), t.name), std::make_pair(string("@U"), u.name)})
            for (size_t at; (at = source.find(type.first)) != string::npos;) source.replace(at, 2, type.second);
        EXPECT_EQ(checks.names.at(run(source)), "none");
    }
}
} // namespace

TEST(VmTest, OperatorsOnNumericTypes) {
    each_pair("", [](Checks &c, const Number &a, const Number &b, const Number &, const string &, const string &) {
        for (char op : string("+-*/%")) c.equal(string("a ") + op + " b", calculate(op, a, b));
        for (const string op : {"==", "!=", "<", "<=", ">", ">="}) c.equal("a " + op + " b", whole(compare(op, a, b)));
        c.equal("a && b", whole(is_true(a) && is_true(b)));
        c.equal("a || b", whole(is_true(a) || is_true(b)));
        c.equal("!a", whole(!is_true(a)));
        c.equal("-a", calculate('-', whole(0), a));
        c.equal("n", whole(is_true(a) ? 111 : 1000),
                "var n: int = 0; if (a) { n = 1; } else { n = 1000; } var w: @T = a; while (w) { w = 0; n = n + 10; } "
                "for (w = a; w; w = 0) { n = n + 100; }\n");
    });
}
TEST(VmTest, ConversionsOfNumericTypes) {
    each_pair("struct S { var t: @T; var u: @U; } impl S { func in(x: @U) -> long { this.u = x; return 0; } func out() -> @U { return this.t; } }\n"
              "struct K { var u: @U; constructor(u: @U) { this.u = u; } }\n"
              "func argument(x: @U) -> @U { return x; } func result(x: @T) -> @U { return x; }\n",
              [](Checks &c, const Number &a, const Number &b, const Number &to, const string &t, const string &u) {
        c.equal("x", to, "var x: @U = a;\n");
        c.equal("x", to, "x = 0; x = a;\n");
        c.equal("x = a", to);
        c.equal("back", stored(to, t), "var back: @T; back = x = a;\n");
        c.equal("x", stored(calculate('*', a, b), u), u == "char" || u == "int" || u == "long" ? "x = a * b;\n" : "x = a; x = x * 0 + a * b;\n");
        c.equal("same", a, "var same = a;\n");
        c.equal("argument(a)", to);
        c.equal("result(a)", to);
        c.equal("s.u", to, "var s = S(); s.t = a; s.u = a;\n");
        c.equal("s.out()", to, "s.in(b);\n");
        c.equal("s.u", to, "s.in(a);\n");
        c.equal("k.u", to, "var k = K(a);\n");
        c.equal("xs[0]", to, "var xs: @U[2] = {a, b};\n");
        c.equal("xs[1]", to, "xs[1] = a;\n");
        c.equal("x", to, "x = 0; var p: pointer<@U> = &x; *p = a;\n");
    });
}
