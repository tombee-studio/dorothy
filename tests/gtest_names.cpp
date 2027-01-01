/* Copyright 2027(Tomoya Bansho@tomoya-kwansei) */
// Names that are used but not declared. See docs/spec/spec-block.md, 5.6.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <unistd.h>

#include "../include/check.hpp"
#include "../include/lexer.hpp"
#include "snippet_parser.hpp"

namespace fs = std::filesystem;

// "line:column code" of each error, one on each line.
static string errors_in(const string &source) {
    SnippetParser parser;
    auto tokens = Lexer().lex(source);
    try {
        parser.parse(tokens);
    } catch (const SpecError &e) {
        string found;
        for (auto &d : e.diagnostics) found += d.location + " " + d.code + "\n";
        return found;
    }
    return "";
}

static string in_main(const string &body) { return "func main() -> int {\n" + body + "\nreturn 0; }"; }

TEST(Names, ReportsUndefinedVariables) {
    EXPECT_EQ(errors_in(in_main("var a: int = 3; a = b;")), "2:21 undefined.variable\n");
    EXPECT_EQ(errors_in(in_main("b = 3;")), "2:1 undefined.variable\n");
    EXPECT_EQ(errors_in(in_main("b;")), "2:1 undefined.variable\n");
    EXPECT_EQ(errors_in(in_main("return b;")), "2:8 undefined.variable\n");
    EXPECT_EQ(errors_in(in_main("return 0; b;")), "2:11 undefined.variable\n");
    EXPECT_EQ(errors_in(in_main("var a: int = a;")), "2:14 undefined.variable\n");
    EXPECT_EQ(errors_in(in_main("var a: int[2] = {1, b};")), "2:21 undefined.variable\n");
    EXPECT_EQ(errors_in(in_main("var a = [1, b];")), "2:13 undefined.variable\n");
    EXPECT_EQ(errors_in(in_main("var p: pointer = &b;")), "2:19 undefined.variable\n");
}

TEST(Names, ReportsEveryUse) {
    EXPECT_EQ(errors_in(in_main("if (!b && 1) c = d[e];\nfor (i = 0; i < 1; i = i + 1) {}")),
              "2:6 undefined.variable\n2:14 undefined.variable\n2:18 undefined.variable\n2:20 undefined.variable\n"
              "3:6 undefined.variable\n3:13 undefined.variable\n3:20 undefined.variable\n3:24 undefined.variable\n");
}

// Both backends accept a variable anywhere after its declaration.
TEST(Names, VariablesStayDeclaredAfterTheirBlock) {
    EXPECT_EQ(errors_in(in_main("if (1) { var a: int = 1; }\na = 3;")), "");
    EXPECT_EQ(errors_in(in_main("while (0) var a: int = 1;\na = 3;")), "");
    EXPECT_EQ(errors_in(in_main("a = 3;\nvar a: int = 1;")), "2:1 undefined.variable\n");
    EXPECT_EQ(errors_in("func f() -> int { var a: int = 1; return a; }\nfunc main() -> int { return a; }"),
              "2:29 undefined.variable\n");
}

TEST(Names, TheRuntimeDeclaresSomeFunctions) {
    EXPECT_EQ(errors_in(in_main("puts(\"a\"); printf(\"b\");")), "");
    EXPECT_EQ(errors_in(in_main("abs(1);")), "2:1 undefined.function\n");
}

TEST(Names, ReportsUndefinedFunctions) {
    EXPECT_EQ(errors_in(in_main("f();")), "2:1 undefined.function\n");
    EXPECT_EQ(errors_in(in_main("return f(g(1), b);")),
              "2:8 undefined.function\n2:10 undefined.function\n2:16 undefined.variable\n");
    // Declared later, imported by name, or a class.
    EXPECT_EQ(errors_in(in_main("f();") + "\nfunc f() -> int { return 1; }"), "");
    EXPECT_EQ(errors_in("import put;\n" + in_main("put(65);")), "");
    EXPECT_EQ(errors_in("class A {}\n" + in_main("var a: A = A();")), "");
}

TEST(Names, AHeaderMayDeclareFunctionsButNotVariables) {
    EXPECT_EQ(errors_in("import \"stdio.h\";\n" + in_main("puts(\"a\"); f();")), "");
    EXPECT_EQ(errors_in("import \"stdio.h\";\n" + in_main("return EOF;")), "3:8 undefined.variable\n");
}

// #276
TEST(Names, AFunctionImportedByNameCannotBeDefined) {
    const string f = "func f() -> int { return 1; }\n", main = "func main() -> int { return f(); }\n";
    EXPECT_EQ(errors_in("import f;\n" + f + main), "1:8 function.duplicate\n");
    EXPECT_EQ(errors_in(f + "import f;\n" + main), "2:8 function.duplicate\n");
    EXPECT_EQ(errors_in("import f;\nimport f;\n" + main), "");
}

TEST(Names, ReportsBreakAndContinue) {
    EXPECT_EQ(errors_in(in_main("while (1) { break; }")), "2:13 unsupported.statement\n");
    EXPECT_EQ(errors_in(in_main("while (1) continue;")), "2:11 unsupported.statement\n");
    EXPECT_EQ(errors_in(in_main("var break: int = 1; while (1) { break; }")), "2:33 unsupported.statement\n");
}

// #255: an assignment to a constant.
TEST(Names, ReportsAssignmentsToConstants) {
    EXPECT_EQ(errors_in(in_main("let n: int = 1; n = 2;")), "2:17 constant.assign\n");
    EXPECT_EQ(errors_in(in_main("let n = 1; var m: int = 1; m = n = 2;")), "2:32 constant.assign\n");
    EXPECT_EQ(errors_in(in_main("let n = 1; for (n = 0; n < 3; n = n + 1) { }")), "2:17 constant.assign\n2:31 constant.assign\n");
    EXPECT_EQ(errors_in(in_main("let xs: int[] = [1]; xs.push(2); xs[0] = 3;")), "2:34 constant.assign\n");
    EXPECT_EQ(errors_in(in_main("let p: pointer<int> = null; p[0] = 3; *p = 3;")), "2:29 constant.assign\n");
    // #337: an array with a fixed size
    EXPECT_EQ(errors_in(in_main("let xs: int[2] = {1, 2}; xs[0] = xs[1]; { var xs: int[1] = {1}; xs[0] = 2; } (xs)[1] = 3;")),
              "2:26 constant.assign\n2:79 constant.assign\n");
    EXPECT_EQ(errors_in(in_main("let text: char[3] = \"ab\"; text[0] = 99; text = null;")), "2:27 constant.assign\n2:41 constant.assign\n");
    EXPECT_EQ(errors_in(in_main("let xs: int[2] = {1, 2}; let p: pointer<int> = xs; *p = xs[1];")), "");
    // #349: through an address of the constant, but not through a pointer that is stored
    for (string target : {"*xs", "*(xs + 1)", "*(1 + xs)", "*(xs + n - 1)", "(xs + 1)[0]", "*&xs[1]", "*&n", "(&n)[0]"})
        EXPECT_EQ(errors_in(in_main("let xs: int[2] = {1, 2}; let n: int = 1;\n" + target + " = 3;")),
                  "3:" + std::to_string(target.find_first_of("xn") + 1) + " constant.assign\n") << target;
    for (string target : {"*p", "*(p + 1)", "(p + 1)[0]", "*(p + (xs - p))", "*ys", "*(ys + xs[0])", "**q", "*q[0]"})
        EXPECT_EQ(errors_in(in_main("let xs: int[2] = {1, 2}; var ys: int[2] = {1, 2}; let p: pointer<int> = ys;\n"
                                    "let q: pointer<pointer<int>> = &p; " + target + " = 3;")), "") << target;
    EXPECT_EQ(errors_in("func f(let n: int, m: int) { m = 1; n = 2; }\n" + in_main("")), "1:37 constant.assign\n");
    const string types = "struct P { var x: int; } class K { var p: P; constructor() { let q = 1; q = 2; this.p.x = 1; } }\n";
    const string constructor = "1:73 constant.assign\n";
    EXPECT_EQ(errors_in(types + in_main("let k = K(); k.p.x = 2;\nlet p = P(x=1); p.x = 2; k.p = p;\nlet ps = [p]; ps[0].x = 2;")),
              constructor + "3:14 constant.assign\n4:17 constant.assign\n4:26 constant.assign\n5:15 constant.assign\n");
    EXPECT_EQ(errors_in(in_main("") + "\nexample \"e\" { let a = 1; a = 2; expect a == 2; }"), "4:26 constant.assign\n");
}

// The same rules as in the generated code: a block hides the outer variable
// until it ends, and another variable stays visible after it.
TEST(Names, ConstantsFollowTheBlocks) {
    EXPECT_EQ(errors_in(in_main("let n = 1; if (n) { var n = 5; n = 7; }")), "");
    EXPECT_EQ(errors_in(in_main("let n = 1; if (n) { var n = 5; n = 7; } n = 2;")), "2:41 constant.assign\n");
    EXPECT_EQ(errors_in(in_main("var n = 1; if (n) { let n = 5; } n = 2;")), "");
    EXPECT_EQ(errors_in(in_main("var n = 1; if (n) let n = 5; else let n = 6; while (0) let n = 5; n = 2;")), "");
    EXPECT_EQ(errors_in(in_main("if (1) { let n = 5; } n = 2;")), "2:23 constant.assign\n");
    EXPECT_EQ(errors_in(in_main("let n = 1; var n = 2; n = 3;")), "");
    EXPECT_EQ(errors_in(in_main("if (1) { if (1) { let n = 1; } var n = 2; } n = 3;")), "");
}

TEST(Names, ChecksMethodsAndConstructors) {
    EXPECT_EQ(errors_in("class A { var n: int;\nconstructor(n: int) { this.n = n + b; } }\n"
                        "impl A {\nfunc get(m: int) -> int { return this.n + m + c; } }\n" + in_main("")),
              "2:36 undefined.variable\n4:47 undefined.variable\n");
    EXPECT_EQ(errors_in("struct S { var n: int;\nconstructor(n: int) { this.n = n + b; } }\n"
                        "impl S {\nfunc get(m: int) -> int { return this.n + m + c; } }\n" + in_main("")),
              "2:36 undefined.variable\n4:47 undefined.variable\n");
}

TEST(Names, AcceptsFieldNamesInAStructValue) {
    string point = "struct P { var x: int; }\n";
    EXPECT_EQ(errors_in(point + in_main("let p: P = P(x=1);")), "");
    EXPECT_EQ(errors_in(point + in_main("let p: P = P(x=b);")), "3:16 undefined.variable\n");
    EXPECT_EQ(errors_in(point + in_main("let p: P = P(z=1);")), "3:14 undefined.variable\n");
}

TEST(Names, ReportsADefaultMethodOnce) {
    EXPECT_EQ(errors_in("trait T {\nfunc go() -> int { return b; } }\nclass A {} class B {}\n"
                        "impl T for A {} impl T for B {}\n" + in_main("")),
              "2:27 undefined.variable\n");
}

TEST(Names, ChecksExamples) {
    EXPECT_EQ(errors_in(in_main("") + "\nexample \"e\" { let a = 1; expect a == b; }"), "4:38 undefined.variable\n");
}

// The code made for contracts uses variables that the user did not declare.
TEST(Names, ChecksFilesWithSpecs) {
    fs::path folder = fs::temp_directory_path() / ("dorothy_names_" + std::to_string(getpid()));
    fs::create_directories(folder);
    std::ofstream(folder / "a.spec.dorothy") << "spec func half(n: int) -> int { requires n > 0; ensures result <= old(n); }";
    std::ofstream(folder / "a.dorothy") << "import \"a.spec.dorothy\";\nfunc half(n: int) -> int { return n / 2; }\n" << in_main("return half(4);");
    std::ofstream(folder / "lib.dorothy") << "import \"lib.spec.dorothy\";\nfunc lib() -> int { return missing; }";
    std::ofstream(folder / "lib.spec.dorothy") << "spec func lib() -> int;";
    std::ofstream(folder / "b.dorothy") << "import \"lib.dorothy\";\n" << in_main("none();");

    CheckOptions options;
    std::ostringstream out, err, json, ignored;
    EXPECT_EQ(run_check((folder / "a.dorothy").string(), options, out, err), 0) << out.str();
    options.json = true;
    EXPECT_EQ(run_check((folder / "b.dorothy").string(), options, json, ignored), 1);
    EXPECT_NE(json.str().find("{\"code\":\"undefined.variable\",\"severity\":\"error\",\"target\":\"lib\","
                              "\"message\":\"undefined variable 'missing'\",\"location\":\""), string::npos) << json.str();
    EXPECT_NE(json.str().find("lib.dorothy:2:28\"}"), string::npos) << json.str();
    EXPECT_NE(json.str().find("b.dorothy:3:1\"}"), string::npos) << json.str();
    fs::remove_all(folder);
}
