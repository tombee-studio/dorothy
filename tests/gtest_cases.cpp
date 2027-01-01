#include <gtest/gtest.h>
#include "dorothy_runner.hpp"
#include "snippet_parser.hpp"
#include "../include/check.hpp"
#include "../include/cpu.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

// `==>`, and the checks of the cases that it describes. Most programs here
// have no implementation, as the checks only need the specs.
namespace {
struct Project {
    std::filesystem::path dir;
    Project(const string &spec, const string &code) {
        auto info = ::testing::UnitTest::GetInstance()->current_test_info();
        dir = std::filesystem::temp_directory_path() / (string("dorothy_cases_") + info->name());
        std::filesystem::create_directories(dir);
        std::ofstream(dir / "s.spec.dorothy") << spec;
        std::ofstream(dir / "main.dorothy") << "import \"s.spec.dorothy\";\n" << code;
    }
    ~Project() { std::filesystem::remove_all(dir); }
    string main() const { return (dir / "main.dorothy").string(); }
};

struct Checked { int code; string out; };
Checked check(const string &spec, const string &code, bool json = false) {
    Project project(spec, code);
    CheckOptions options;
    options.json = json;
    options.build = [](const string &ir, const string &exe) {
        return system(("clang -Wno-override-module -o " + exe + " " + ir).c_str()) == 0;
    };
    std::ostringstream out, err;
    int status = run_check(project.main(), options, out, err);
    return {status, out.str()};
}

// What is reported about the specs, without the missing implementations.
string report(const string &spec, const string &code = "") {
    std::istringstream lines(check(spec, code).out);
    string text;
    for (string line; std::getline(lines, line);)
        if (line.find(": unimplemented: ") == string::npos && line.find("  implemented at") != 0)
            text += (line.find("s.spec.dorothy") == string::npos ? line : line.substr(line.find("s.spec.dorothy"))) + "\n";
    return text;
}
void fine(const string &spec) { EXPECT_EQ(report(spec), "") << spec; }
void found(const string &spec, const string &text) {
    string result = report(spec);
    EXPECT_NE(result.find(text), string::npos) << text << "\n  got: " << result;
}

vector<Function *> program(const string &source) {
    Lexer lexer;
    auto tokens = lexer.lex(source);
    SnippetParser parser;
    return parser.parse(tokens);
}
int run_bytecode(const vector<Function *> &functions) {
    map<string, int> vars, ids;
    vector<Code> codes;
    for (auto function : functions) function->compile(codes, vars, ids, 4);
    codes.insert(codes.begin(), {Code::makeCode(Code::CALL, ids.at("main"), 0), Code::makeCode(Code::PUSHR, 2, 0),
                                 Code::makeCode(Code::POP, 2, 0), Code::makeCode(Code::EXIT, 0, 0)});
    CPU cpu;
    cpu.set(codes);
    return cpu.exe();
}
void gives(const string &source, int value) {
    EXPECT_EQ(run_program(program(source)), value) << source;
    EXPECT_EQ(run_bytecode(program(source)), value) << source;
}

const string kPlayerClass = "class P { var hp: int; constructor() { this.hp = 1; } } ";
const string kPlayer = kPlayerClass + "spec class P { var hp: int; } ";
string discount(const string &ensures) {
    return "spec func discount(total: int, member: int) -> int { requires total >= 0; " + ensures + " }";
}
} // namespace

// ===== The operator =====

TEST(ImplicationTest, MeansNotAOrB) {
    gives("func i(a: int, b: int) -> int { return a ==> b; }"
          "func main() -> int { return i(0, 0) + i(0, 2) * 2 + i(2, 0) * 4 + i(2, 2) * 8; }", 11);
}

TEST(ImplicationTest, Precedence) {
    // a ==> (b ==> c), not (a ==> b) ==> c
    gives("func main() -> int { return 0 ==> 0 ==> 0; }", 1);
    gives("func main() -> int { return (0 ==> 0) ==> 0; }", 0);
    // (a || b) ==> c and a ==> (b || c)
    gives("func main() -> int { return 1 || 1 ==> 0; }", 0);
    gives("func main() -> int { return 0 ==> 0 || 0; }", 1);
    gives("func main() -> int { return 2 > 1 ==> 3 == 4; }", 0);
    gives("func main() -> int { var a: int = 5; a = 0 ==> 0; return a; }", 1);
}

TEST(ImplicationTest, SkipsTheRightSide) {
    gives("func main() -> int { var n: int = 3; if (0 ==> (n = 4)) { } return n; }", 3);
    EXPECT_EQ(run_program(program("func main() -> int { var n: int = 3; if (1 ==> (n = 4)) { } return n; }")), 4);
}

TEST(ImplicationTest, TheRightSideKnowsWhatIsNotNull) {
    const string code = "func f(p: P?) -> int { if (p == null) return 0; return p.hp; }";
    EXPECT_EQ(report(kPlayer + "spec func f(p: P?) -> int { ensures p != null ==> result == p.hp; }", code), "");
    EXPECT_EQ(report(kPlayer + "spec func f(p: P?) -> int { ensures p != null ==> p.hp > 0 ==> result == p.hp; }", code), "");
    string error = report(kPlayer + "spec func f(p: P?) -> int { ensures p == null ==> result == p.hp; }", code);
    EXPECT_NE(error.find("possibly null receiver of .hp"), string::npos) << error;
}

TEST(ImplicationTest, IsProvedAndCheckedLikeAnyClause) {
    const string spec = "spec func sign(n: int) -> int { ensures n >= 0 ==> result == 1; ensures n < 0 ==> result == 0; }";
    EXPECT_EQ(report(spec, "func sign(n: int) -> int { if (n < 0) return 0; return 1; }"), "");
    string wrong = report(spec, "func sign(n: int) -> int { if (n <= 0) return 0; return 1; }");
    EXPECT_NE(wrong.find("error[contract.ensures]: 'n >= 0 ==> result == 1' in sign does not hold when n = 0, result = 0"), string::npos) << wrong;
    // Left to run time
    auto result = check("import \"stdlib.h\"; spec func read(s: string) -> int { ensures s != \"\" ==> result == 1; }",
                        "func read(s: string) -> int { return atoi(s); } example \"reads\" { expect read(\"1\") == 1; expect read(\"2\") == 2; }");
    EXPECT_EQ(result.code, 1);
    EXPECT_NE(result.out.find("error[contract.ensures]: 's != \"\" ==> result == 1' of read does not hold in example"), string::npos) << result.out;
}

// ===== Cases that cover every input =====

TEST(CasesTest, Complete) {
    fine(discount("ensures member != 0 && total >= 10000 ==> result == 20; ensures member != 0 && total < 10000 ==> result == 10; "
                  "ensures member == 0 ==> result == 0;"));
    fine(discount("ensures (member != 0 ==> result == 1) && (member == 0 ==> result == 2);"));
    fine(discount("ensures member != 0 ==> (total > 5 ==> result == 1) && (total <= 5 ==> result == 2); ensures member == 0 ==> result == 0;"));
    // Overlapping cases that agree
    fine("spec func min(a: int, b: int) -> int { ensures a <= b ==> result == a; ensures a >= b ==> result == b; }");
    fine("spec func f(n: int) -> int { requires n >= 0; ensures n % 3 == 0 ==> result == 7; ensures n % 3 == 1 ==> result == 8; "
         "ensures n % 3 == 2 ==> result == 9; }");
    fine("spec func f(n: int) -> int { ensures n / 2 > 3 ==> result == 1; ensures n < 8 ==> result == 0; }");
}

TEST(CasesTest, UsesWhatTheContractAssumes) {
    const string type = "class T { var n: int; constructor() { this.n = 0; } } spec class T { var n: int; invariant this.n >= 0; func f() -> int { ";
    fine(type + "ensures old(this.n) > 0 ==> result == 1; ensures old(this.n) == 0 ==> result == 0; } }");
    fine(type + "ensures this.n > 0 ==> result == 1; ensures this.n == 0 ==> result == 0; } }");
    fine(type + "requires this.n < 9; writes none; ensures this.n > 3 && this.n < 9 ==> result == 1; ensures this.n <= 3 ==> result == 0; } }");
    fine(type + "ensures this.n == old(this.n) + 1; ensures this.n > 1 ==> result == 1; ensures this.n == 1 ==> result == 0; } }");
    fine(kPlayer + "spec func f(p: P) -> int { requires p.hp > 0; ensures p.hp > 50 ==> result == 1; ensures p.hp > 0 && p.hp <= 50 ==> result == 2; }");
}

TEST(CasesTest, States) {
    const string type = "spec flow F { initial A; A -> B; B -> C; terminal C; } class O { var s: F; constructor() { this.s = F.A; } } "
                        "spec class O { var s: F; constructor() { ensures this.s == A; } func next() { ";
    const string steps = "writes this.s; ensures old(this.s) == A ==> this.s == B; ensures old(this.s) == B ==> this.s == C; } }";
    EXPECT_EQ(report(type + "requires this.s != C; " + steps).find("contract."), string::npos);
    EXPECT_NE(report(type + steps).find("warning[contract.incomplete]: the cases of O.next do not decide 'this.s' when old(this.s) = C"), string::npos);
    // A property that `writes` does not list can change through another operation.
    string moved = report(type + "} } spec func move(o: O) { requires o.s == A; ensures o.s == B; }");
    EXPECT_EQ(moved.find("contract."), string::npos) << moved;
}

// ===== Gaps =====

TEST(CasesTest, Gaps) {
    found(discount("ensures member != 0 && total > 10000 ==> result == 20; ensures member != 0 && total < 10000 ==> result == 10; "
                   "ensures member == 0 ==> result == 0;"),
          "s.spec.dorothy:1:75: warning[contract.incomplete]: the cases of discount do not decide 'result' when total = 10000, member = -1");
    found("spec func f(n: int) -> int { ensures n > 0 ==> result == 1; ensures n < 0 ==> result == -1; }", "when n = 0");
    found("spec func f(s: string) -> int { ensures s == \"a\" ==> result == 1; ensures s == \"b\" ==> result == 2; }", "when s = another string");
    found(kPlayer + "spec func f(p: P?) -> int { ensures p == null ==> result == 0; ensures p != null && p.hp > 0 ==> result == 1; }",
          "when p = not null, p.hp = 0");
    found("spec trait T { func f(n: int) -> int { ensures n > 0 ==> result == 1; ensures n < 0 ==> result == 2; } } trait T { func f(n: int) -> int; }",
          "the cases of T.f do not decide 'result' when n = 0");
}

TEST(CasesTest, AGapIsAWarning) {
    const string spec = "spec func f(n: int) -> int { ensures n > 0 ==> result == 1; ensures n < 0 ==> result == 2; }";
    auto result = check(spec, "func f(n: int) -> int { if (n < 0) return 2; return 1; }", true);
    EXPECT_EQ(result.code, 0);
    EXPECT_NE(result.out.find("\"code\":\"contract.incomplete\",\"severity\":\"warning\",\"target\":\"f\""), string::npos) << result.out;
    EXPECT_NE(result.out.find("\"values\":{\"n\":\"0\"}"), string::npos) << result.out;
}

TEST(CasesTest, PartialContracts) {
    fine("spec func f(n: int) -> int { ensures n > 0 ==> result == 1; }");
    fine("spec func f(n: int) -> int { ensures n > 0 ==> result > 1; ensures n < 0 ==> result < 1; }");
    // Separate properties with the same result
    fine("spec func mul(a: int, b: int) -> int { ensures a == 0 ==> result == 0; ensures b == 0 ==> result == 0; }");
    // The rest is open on purpose
    fine("spec func f(n: int) -> int { ensures n > 0 ==> result == 1; ensures n < 0 ==> result == 2; ensures n == 0 ==> 1; }");
    fine("spec func f(n: int) -> int { ensures n > 0 ==> result == 1; ensures n < 0 ==> result == 2; ensures n == 0 ==> result >= 1 && result <= 2; }");
}

// ===== Conflicts =====

TEST(CasesTest, Conflicts) {
    found("spec func f(n: int) -> int { ensures n >= 0 ==> result == 1; ensures n <= 0 ==> result == 2; }",
          "s.spec.dorothy:1:62: error[contract.conflict]: 'n >= 0 ==> result == 1' and 'n <= 0 ==> result == 2' of f cannot hold together when n = 0");
    // They agree for some of the inputs
    found("spec func f(n: int) -> int { ensures n >= 5 ==> result == n; ensures n <= 6 ==> result == 5; }", "cannot hold together when n = 6");
    found("spec func f(n: int) -> int { ensures n > 0 ==> result > 3; ensures n > 1 ==> result < 3; }", "when n = 2");
    found("spec func f(n: int) -> int { ensures result == 0; ensures n == 4 ==> result == 1; }", "when n = 4");
    found("spec func f(n: int) -> int { ensures result == 0; ensures result == 1; }", "'result == 0' and 'result == 1' of f cannot hold together");
    found("spec func f(n: int) -> int { ensures n > 0 ==> result == 1 && result == 2; }", "'n > 0 ==> result == 1 && result == 2' of f cannot hold when n = 1");
    found("spec func f(n: int) -> string { ensures n > 0 ==> result == \"a\"; ensures n > 1 ==> result == \"b\"; ensures n <= 0 ==> result == \"\"; }",
          "error[contract.conflict]");
}

TEST(CasesTest, ThreeClausesInConflict) {
    found("spec func f(a: int, b: int, c: int) -> int { ensures a > 0 ==> result > 0; ensures b > 0 ==> result < 2; ensures c > 0 ==> result != 1; }",
          "'a > 0 ==> result > 0', 'b > 0 ==> result < 2' and 'c > 0 ==> result != 1' of f cannot hold together when a = 1, b = 1, c = 1");
}

TEST(CasesTest, ConflictsWithProperties) {
    const string type = "class T { var n: int; constructor() { this.n = 0; } } spec class T { var n: int; invariant this.n >= 0; ";
    found(type + "func f(a: int) { ensures a > 0 ==> this.n == 0 - a; } }", "error[contract.conflict]");
    found(type + "func f(a: int) { ensures a > 0 ==> this.n == 1; ensures a > 1 ==> this.n == 2; } }", "when a = 2");
    found(type + "constructor(a: int) { ensures a > 0 ==> this.n == 1; ensures a > 1 ==> this.n == 2; } }", "of T.constructor cannot hold together");
    // A statement about the state after the call is not a case of the input.
    fine(type + "func f() { ensures this.n > 0 ==> this.n == 0; } }");
    fine(type + "func f(a: int) -> int { ensures result == this.n; ensures a == 0 ==> result == 0; } }");
    fine(type + "func f(a: int) { requires a > 0; ensures this.n == old(this.n) + a; } }");
}

TEST(CasesTest, AClauseCanRestrictTheInput) {
    const string type = "class T { var n: int; constructor() { this.n = 0; } } spec class T { var n: int; func f() { ";
    fine(type + "ensures old(this.n) == 1 && this.n == 2; } }");
    fine(type + "ensures (old(this.n) == 1 && this.n == 2) || (old(this.n) == 2 && this.n == 3); } }");
    found(type + "ensures old(this.n) == 1 && this.n == 2; ensures old(this.n) > 0 ==> this.n == 3; } }", "cannot hold together when old(this.n) = 1");
}

TEST(CasesTest, PropertiesOfTheResult) {
    const string type = "class R { var x: int; var y: int; constructor() { this.x = 1; this.y = 1; } } spec class R { var x: int; var y: int; } ";
    // The implementation can choose an x for which they agree.
    fine(type + "spec func f() -> R { ensures result.x > 3 ==> result.y == 1; ensures result.x > 1 ==> result.y > 1; }");
    found(type + "spec func f(n: int) -> R { ensures n > 3 ==> result.y == 1; ensures n > 1 ==> result.y > 1; }", "when n = 4");
}

TEST(CasesTest, TraitsAndImpls) {
    const string type = "trait S { func f(k: int) -> int; } class T { var n: int; constructor() { this.n = 0; } } ";
    found(type + "spec trait S { func f(k: int) -> int { ensures k > 0 ==> result == 1; } } "
                 "spec impl S for T { func f(m: int) -> int { ensures m > 3 ==> result == 2; } }",
          "'k > 0 ==> result == 1' and 'm > 3 ==> result == 2' of T.f cannot hold together when m = 4");
}

// ===== What cannot be decided =====

TEST(CasesTest, Undecided) {
    found("spec func f(a: int, b: int) -> int { ensures a * b > 3 ==> result == 1; ensures a * b < 3 ==> result == 2; }",
          "warning[contract.undecided]: cannot decide whether the cases of f decide 'result' for every input, because it multiplies");
    const string type = kPlayerClass + "spec class P { var hp: int; func vip() -> int; ";
    string both = report(type + "func f() -> int { ensures this.vip() ==> result == 1; ensures this.hp > 3 ==> result == 2; } }");
    EXPECT_NE(both.find("warning[contract.undecided]: cannot decide whether the cases of P.f"), string::npos) << both;
    EXPECT_NE(both.find("warning[contract.undecided]: cannot decide whether 'this.vip() ==> result == 1' and 'this.hp > 3 ==> result == 2' of P.f "
                        "can hold together for every input, because it depends on the result of 'this.vip()'"), string::npos) << both;
    EXPECT_EQ(both.find("contract.incomplete"), string::npos) << both;
    // `hp` is not in `old`, and the method may change it.
    found(type + "func f() -> int { ensures this.hp > 0 ==> result == 1; ensures this.hp < 5 ==> result == 2; } }", "because the call may change 'this.hp'");
    found(type + "func f() -> int { ensures old(this.hp) > 0 ==> result == 1; ensures old(this.hp) < 5 ==> result == 2; } }",
          "error[contract.conflict]");
}

TEST(CasesTest, UnknownValuesCanStillBeCovered) {
    // NaN is neither at least 1.5 nor below it.
    string floats = report("spec func f(x: double) -> int { ensures x >= 1.5 ==> result == 1; ensures x < 1.5 ==> result == 2; }");
    EXPECT_NE(floats.find("contract.undecided"), string::npos) << floats;
    EXPECT_NE(floats.find("because it uses floating-point numbers"), string::npos) << floats;
    fine("spec func f(x: double) -> int { ensures x >= 1.5 ==> result == 1; ensures !(x >= 1.5) ==> result == 2; }");
    fine("spec func f(a: int, b: int) -> int { ensures a * b > 3 ==> result == 1; ensures a * b <= 3 ==> result == 2; }");
    fine(kPlayerClass + "spec class P { var hp: int; func vip() -> int; func f() -> int { ensures this.vip() ==> result == 1; ensures !this.vip() ==> result == 2; } }");
}

TEST(CasesTest, ManyClauses) {
    string params, separate, table;
    for (int i = 0; i < 10; ++i) {
        string n = to_string(i);
        params += string(i ? ", a" : "a") + n + ": int";
        separate += "ensures a" + n + " > 0 ==> result > " + n + "; ";
        table += "ensures n == " + n + " ==> result == " + to_string(i * i) + "; ";
    }
    fine("spec func f(" + params + ") -> int { " + separate + "}");
    fine("spec func f(n: int) -> int { requires n >= 0 && n < 10; " + table + "}");
    found("spec func f(n: int) -> int { requires n >= 0; " + table + "}", "when n = 10");
}
