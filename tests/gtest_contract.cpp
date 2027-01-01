#include <gtest/gtest.h>
#include "dorothy_runner.hpp"
#include "../include/check.hpp"
#include "../include/cpu.hpp"
#include <algorithm>
#include <array>
#include <filesystem>
#include <functional>
#include <random>
#include <set>
#include <sstream>

namespace {
// The code is in main.dorothy, the declarations are in s.spec.dorothy.
struct Project {
    std::filesystem::path dir;
    Project(const string &spec, const string &code) {
        auto info = ::testing::UnitTest::GetInstance()->current_test_info();
        dir = std::filesystem::temp_directory_path() / (string("dorothy_contract_") + info->name());
        std::filesystem::create_directories(dir);
        std::ofstream(dir / "s.spec.dorothy") << spec;
        std::ofstream(dir / "main.dorothy") << "import \"s.spec.dorothy\";\n" << code;
    }
    ~Project() { std::filesystem::remove_all(dir); }
    string main() const { return (dir / "main.dorothy").string(); }
};

// The error, or the warnings, or "" when everything is proved.
string verify(const string &spec, const string &code) {
    Project project(spec, code);
    SnippetParser parser;
    try {
        parser.parse_file(project.main());
    } catch (const std::exception &e) {
        return e.what();
    }
    string text;
    for (auto &warning : parser.getWarnings()) text += warning + "\n";
    return text;
}
void proved(const string &spec, const string &code) { EXPECT_EQ(verify(spec, code), "") << spec << code; }
void found(const string &spec, const string &code, const string &text) {
    string result = verify(spec, code);
    EXPECT_NE(result.find(text), string::npos) << text << "\n  got: " << result;
}
void left_to_run_time(const string &spec, const string &code, const string &why) {
    string result = verify(spec, code);
    EXPECT_EQ(result.find("error["), string::npos) << result;
    EXPECT_NE(result.find("warning[contract.unproved]"), string::npos) << result;
    EXPECT_NE(result.find(why), string::npos) << why << "\n  got: " << result;
}

int run(const string &spec, const string &code, bool contracts = true, bool verify = true) {
    Project project(spec, code);
    SnippetParser parser;
    parser.setVerify(verify);
    parser.setEmitRuntimeChecks(contracts);
    return run_program(parser.parse_file(project.main()));
}

int run_bytecode(const string &spec, const string &code, bool verify = true) {
    Project project(spec, code);
    SnippetParser parser;
    parser.setVerify(verify);
    auto program = parser.parse_file(project.main());
    map<string, int> functions;
    vector<Code> codes;
    compile_program(program, codes, functions, 4);
    codes.insert(codes.begin(), {Code::makeCode(Code::CALL, functions.at("main"), 0), Code::makeCode(Code::PUSHR, 2, 0),
                                 Code::makeCode(Code::POP, 2, 0), Code::makeCode(Code::EXIT, 0, 0)});
    CPU cpu;
    cpu.set(codes);
    return cpu.exe();
}

struct Checked { int code; string out, err; };
Checked check(const string &spec, const string &code, bool json = false, double timeout = 10) {
    Project project(spec, code);
    CheckOptions options;
    options.json = json;
    options.timeout = timeout;
    options.build = [](const string &ir, const string &exe) {
        return system(("clang -Wno-override-module -o " + exe + " " + ir).c_str()) == 0;
    };
    std::ostringstream out, err;
    int status = run_check(project.main(), options, out, err);
    return {status, out.str(), err.str()};
}
bool contains(const string &text, const string &part) { return text.find(part) != string::npos; }

const string kAccount = R"(
class Account { var balance: int; constructor(initial: int) { this.balance = initial; } }
spec class Account {
    var balance: int;
    invariant this.balance >= 0;
    constructor(initial: int) { requires initial >= 0; ensures this.balance == initial; }
    func withdraw(amount: int) -> int {
        requires amount > 0;
        ensures result == 0 || this.balance == old(this.balance) - amount;
    }
}
)";
const string kWithdraw = R"(
impl Account { func withdraw(amount: int) -> int {
    if (amount > this.balance) return 0;
    this.balance = this.balance - amount;
    return 1;
} }
)";
} // namespace

// ===== Compile time =====

TEST(ContractTest, ProvesContractsWithoutLeavingChecks) {
    proved(kAccount, kWithdraw + "func main() { let a: Account = Account(100); a.withdraw(30); return a.balance; }");
    EXPECT_FALSE(g_contracts.active); // the program has no checks
    proved(kAccount, kWithdraw + "func pay(a: Account, n: int) { if (n > 0) a.withdraw(n); return 0; }");
}

TEST(ContractTest, FindsAMethodThatBreaksItsContract) {
    const string no_guard = "impl Account { func withdraw(amount: int) -> int { this.balance = this.balance - amount; return 1; } }";
    found(kAccount, no_guard, "error[contract.invariant]: 'this.balance >= 0' in Account.withdraw does not hold when this.balance = -1");
    const string wrong = "impl Account { func withdraw(amount: int) -> int { if (amount > this.balance) return 0; return 1; } }";
    found(kAccount, wrong, "error[contract.ensures]");
    found("class A { var n: int; constructor() { this.n = 0 - 1; } } spec class A { invariant this.n >= 0; }", "",
          "error[contract.invariant]");
}

TEST(ContractTest, FindsACallThatBreaksAContract) {
    found(kAccount, kWithdraw + "func main() { let a: Account = Account(100); return a.withdraw(0 - 5); }",
          "main.dorothy:8:55: error[contract.requires]: 'amount > 0' of Account.withdraw does not hold when amount = -5");
    found(kAccount, kWithdraw + "func pay(a: Account, n: int) { return a.withdraw(n); }", "error[contract.requires]");
    found(kAccount, kWithdraw + "func main() { let a: Account = Account(0 - 1); return 0; }", "'initial >= 0' of Account.constructor");
    // The caller's own contract is enough.
    proved(kAccount + "spec func pay(a: Account, n: int) { requires n > 3; }",
           kWithdraw + "func pay(a: Account, n: int) { return a.withdraw(n); }");
}

TEST(ContractTest, Functions) {
    const string spec = "spec func half(n: int) -> int { requires n >= 0; ensures result * 2 <= n && result * 2 + 1 >= n; }";
    proved(spec, "func half(n: int) -> int { return n / 2; }");
    found(spec, "func half(n: int) -> int { return n / 3; }", "error[contract.ensures]");
    // `n` in `ensures` is the value that the caller passed.
    proved("spec func f(n: int) -> int { ensures result == n; }",
           "func f(n: int) -> int { let first: int = n; n = 0; return first; }");
    // A function with effects is described by its contract alone, and one without is followed.
    proved("spec func g(n: int) -> int { requires n > 1; }",
           "func g(n: int) -> int { return n; } func two(n: int) -> int { return n + 2; }"
           "func main() { return g(two(1)); }");
}

// What is read from an array element is unknown, and not a counterexample.
TEST(ContractTest, StructsInArrays) {
    const string type = "struct P { var x: int; constructor(x: int) { this.x = x; } }\n";
    const string main = "\nfunc main() -> int { var ps: P[] = [P(5)]; return f(ps); }";
    const string spec = "spec func f(a: P[]) -> int { writes P.x; ensures result == 2; } spec func main() -> int { writes P.x; }";
    const string code = type + "func f(a: P[]) -> int { a[0].x = 1; var p: P = a[0]; p.x = 2; return p.x + a[0].x - 1; }" + main;
    left_to_run_time(spec, code, "the elements of arrays are not followed");
    EXPECT_EQ(run(spec, code), 2);
    // A copy is followed like any other variable.
    proved("spec func f(a: P[]) -> int { requires a.length > 0; ensures result >= 0; }", type +
           "func f(a: P[]) -> int { let p: P = a[0]; if (p.x < 0) { return 0; } return p.x; }" + main);
}

TEST(ContractTest, MissingOperandsAreErrors) {
    found("spec func z(a: int) -> int { ensures a > 0 ==> ; }", "func z(a: int) -> int { return 0; }",
          "s.spec.dorothy:1:44: expected an expression on both sides of '==>'");
    found("spec func z(a: int) -> int { ensures result == ; }", "func z(a: int) -> int { return 0; }",
          "s.spec.dorothy:1:45: expected an expression on both sides of '=='");
}

TEST(ContractTest, Loops) {
    const string spec = "spec func sum(n: int) -> int { requires n >= 0; ensures result == n; }";
    proved(spec, "func sum(n: int) -> int { var i: int = 0; while (i < n) { i = i + 1; } return i; }");
    proved(spec, "func sum(n: int) -> int { var i: int = 0; var t: int = 0; for (i = 0; i < n; i = i + 1) { t = t + 1; } return t; }");
    left_to_run_time(spec, "func sum(n: int) -> int { var i: int = 0; while (i < n) { i = i + 2; } return i; }",
                     "main.dorothy:2:43 changes 'i'");
}

const string kTwice = "spec func f(n: int) -> int { requires n >= 0; requires n < 1000; ensures result == 2 * n; }";
string counting(const string &body, const string &end = "return s;") {
    return "func f(n: int) -> int { var s: int = 0; var i: int = 0;\nwhile (i < n) { " + body + " }\n" + end + " }";
}

TEST(ContractTest, LoopRelations) {
    proved(kTwice, counting("i = i + 1; s = s + 2;"));
    proved(kTwice, counting("s = s + 2; i = i + 1;"));
    proved(kTwice, counting("i = i + 1; if (i > 3) { s = s + 2; } else { s = 2 * i; }"));
    proved(kTwice, counting("i = i + 1; s = i; s = s + i;"));
    // From other first values, downwards, and with a relation without a unit factor.
    proved("spec func f(n: int, c: int) -> int { requires n >= 0; requires n < 1000; requires c < 1000; ensures result == 3 * n + c; }",
           "func f(n: int, c: int) -> int { var s: int = c; var i: int = n; while (i > 0) { i = i - 1; s = s + 3; } return s; }");
    proved("spec func f(n: int) -> int { requires n < 1000; ensures result == 0; }",
           "func f(n: int) -> int { var x: int = 0; var y: int = 0; while (y < n) { x = x + 3; y = y + 2; } return 2 * x - 3 * y; }");
    // One loop after another.
    proved(kTwice, counting("i = i + 1; s = s + 1;", "while (i > 0) { i = i - 1; s = s + 1; } return s;"));
    // Also for what a loop calls.
    proved("spec func g(k: int) -> int { requires k == 1; } spec func f(n: int) -> int { requires n < 1000; }",
           "func g(k: int) -> int { return k; }\n" + counting("g(s - 2 * i + 1); i = i + 1; s = s + 2;"));
}

TEST(ContractTest, LoopsThatBreakAContract) {
    found(kTwice, counting("i = i + 1; s = s + 3;"), "error[contract.ensures]: 'result == 2 * n' in f does not hold when result = 3, n = 1");
    found(kTwice, counting("i = i + 1; s = s + 2;", "return s + 1;"), "error[contract.ensures]");
    found("spec func f(n: int) -> int { requires n >= 0; ensures result == 6 * n + 1; }",
          counting("var j: int = 0; while (j < 3) { j = j + 1; s = s + 2; } i = i + 1;"), "error[contract.ensures]");
}

// A relation that only holds before the loop, or in some of the iterations, must not be used.
TEST(ContractTest, LoopsWithoutARelation) {
    const string loop = "main.dorothy:3:1 changes 's'";
    left_to_run_time(kTwice, counting("i = i + 1; s = s + i;"), loop);
    left_to_run_time(kTwice, counting("i = i + 1; if (i > 3) { s = s + 3; } else { s = s + 2; }"), loop);
    left_to_run_time(kTwice, counting("i = i + 1; s = 2 * s + 2;"), loop);
    // The last loop is the one that is not understood.
    left_to_run_time(kTwice, counting("i = i + 1;", "while (i > 0) { s = s + i; i = i - 1; } return s;"), "main.dorothy:4:1 changes 's'");
    // Something else may change the variable.
    left_to_run_time(kTwice, "func f(n: int) -> int { var s: int = 0; var i: int = 0; let p: pointer = &s;\n"
                             "while (i < n) { i = i + 1; s = s + 2; *p = 7; } return s; }", "'s' is changed through a pointer");
}

TEST(ContractTest, LoopsWithReturn) {
    proved(kTwice, counting("if (i == 5) return s + 2 * (n - 5); i = i + 1; s = s + 2;"));
    proved(kTwice, "func f(n: int) -> int { var s: int = 0; var i: int = 0; while (1 == 1) { if (i == n) return s; i = i + 1; s = s + 2; } return 0; }");
    left_to_run_time(kTwice, counting("if (i == 5) return s; i = i + 1; s = s + 2;"), "main.dorothy:3:1 changes");
    // The loop never ends with i = 10, and `i` is never 3, so these are no counterexamples.
    left_to_run_time("spec func f() -> int { ensures result == 0; }",
                     "func f() -> int { var i: int = 0; while (i < 10) { if (i == 5) return 0; i = i + 1; } return i; }", "changes 'i'");
    left_to_run_time("spec func f() -> int { ensures result > 0; }",
                     "func f() -> int { var i: int = 0; while (i < 10) { if (i == 3) return i - 3; i = i + 2; } return 1; }", "changes 'i'");
}

TEST(ContractTest, NestedLoops) {
    const string spec = "spec func f(n: int) -> int { requires n >= 0; requires n < 1000; ensures result == 6 * n; }";
    proved(spec, counting("var j: int = 0; while (j < 3) { j = j + 1; s = s + 2; } i = i + 1;"));
    proved(spec, "func f(n: int) -> int { var s: int = 0; var i: int = 0; var j: int = 0;\n"
                 "for (i = 0; i < n; i = i + 1) { for (j = 0; j < 3; j = j + 1) { s = s + 2; } } return s; }");
    // The number of inner iterations is not constant.
    left_to_run_time(spec, counting("var j: int = 0; while (j < n) { j = j + 1; s = s + 2; } i = i + 1;"), "main.dorothy:3:1 changes 's'");
    // The inner `s` is another variable.
    found(kTwice, counting("i = i + 1; var s: int = 5; s = s + 2;"), "error[contract.ensures]");
}

TEST(ContractTest, Traits) {
    const string spec = R"(
trait Shape { func area(k: int) -> int; }
class Square { var side: int; constructor(s: int) { this.side = s; } }
spec trait Shape { func area(k: int) -> int { requires k > 0; requires k < 100; ensures result >= k; } }
spec func use(s: any Shape) -> int { ensures result >= 3; }
)";
    const string use = "func use(s: any Shape) -> int { return s.area(3); }";
    proved(spec, use + "impl Shape for Square { func area(n: int) -> int { return n + 1; } }");
    found(spec, use + "impl Shape for Square { func area(n: int) -> int { return this.side; } }",
          "'result >= k' in Square.area does not hold");
    found(spec, "impl Shape for Square { func area(n: int) -> int { return n; } } func use(s: any Shape) -> int { s.area(0); return 3; }",
          "'k > 0' of Shape.area does not hold when k = 0");
}

TEST(ContractTest, References) {
    const string spec = R"(
class Box { var n: int; constructor(n: int) { this.n = n; } }
spec func set(a: Box, b: Box) -> int { ensures a.n == 1; writes Box.n; }
spec func get(b: Box?) -> int { requires b != null; ensures result == b.n; }
)";
    const string get = "func get(b: Box?) -> int { if (b == null) return 0; return b.n; }";
    proved(spec, get + "func set(a: Box, b: Box) -> int { b.n = 2; a.n = 1; return 0; }");
    // `a` and `b` may be the same object.
    found(spec, get + "func set(a: Box, b: Box) -> int { a.n = 1; b.n = 2; return 0; }", "'a.n == 1' in set does not hold when a.n = 2");
    proved(spec, get + "func set(a: Box, b: Box) -> int { a.n = 1; if (a != b) b.n = 2; return 0; }");
    found(spec, get + "func set(a: Box, b: Box) -> int { a.n = 1; return get(null); }", "'b != null' of get does not hold when b = null");
}

TEST(ContractTest, StructValues) {
    const string spec = R"(
struct P { var x: int; constructor(x: int) { this.x = x; } }
class Body { var pos: P; constructor() { this.pos = P(1); } }
spec class Body { invariant this.pos.x > 0; func move(n: int) { requires n >= 0; requires n < 100 && this.pos.x < 100; ensures this.pos.x == old(this.pos.x) + n; } writes P.x; }
)";
    proved(spec, "impl Body { func move(n: int) { this.pos.x = this.pos.x + n; return 0; } }");
    // A copy does not change the original.
    found(spec, "impl Body { func move(n: int) { var p: P = this.pos; p.x = p.x + n; return 0; } }", "error[contract.ensures]");
    found(spec, "impl Body { func move(n: int) { this.pos.x = this.pos.x + n; return 0; } } func f(b: Body) { b.pos.x = 5; return 0; }",
          "error[invariant.write]");
}

TEST(ContractTest, LeavesTheUnknownToRunTime) {
    const string c = "import \"stdlib.h\";";
    left_to_run_time(kAccount, c + kWithdraw + "func main() { let a: Account = Account(100); return a.withdraw(atoi(\"-4\")); }",
                     "because it depends on the C function 'atoi'");
    // It is known again once the code has tested it.
    proved(kAccount, c + kWithdraw + "func main() { let a: Account = Account(100); let n: int = atoi(\"4\"); if (n > 0) a.withdraw(n); return 0; }");
    left_to_run_time("spec func f(x: float) -> float { ensures result >= x; }", "func f(x: float) -> float { return x + 1.0; }",
                     "floating-point");
}

// ===== Paths that may never be taken =====

namespace {
const string kZero = "spec func f(n: int) -> int { ensures result == 0; }";
string f_with(const string &body) { return "import \"stdlib.h\"; func f(n: int) -> int { " + body + " }"; }
string count_to(const string &end, const string &body) { return "var i: int = 0; while (i < " + end + ") { " + body + " i = i + 1; } "; }
const string kFails = "error[contract.ensures]: 'result == 0' in f does not hold when result = 1";
}

TEST(PathTest, MayNeverBeTaken) {
    left_to_run_time(kZero, f_with(count_to("10", "if (i == 5) return 0;") + "return 1;"), "may end before that");
    left_to_run_time(kZero, f_with("if (atoi(\"1\") < 0) return 1; return 0;"), "because it depends on the C function 'atoi'");
    left_to_run_time("spec func f(a: int[]) -> int { requires a.length > 0; ensures result == 0; }",
                     "func f(a: int[]) -> int { if (a[0] == 2) return 1; return 0; }", "the value of 'a[0]' is not known");
    left_to_run_time("spec func g(n: int) { requires n > 0; } " + kZero,
                     "func g(n: int) { return 0; } func f(n: int) -> int { " + count_to("10", "if (i == 7) { g(0); }") + "return 0; }",
                     "'n > 0' of g will be checked when the program runs, because the loop at");
    // The contract allows a result that the code never gives.
    left_to_run_time("class C { var n: int; constructor() { this.n = 0; } } spec class C { func g() -> int { writes this.n; ensures result == 0 || result == 1; } } " + kZero,
                     "impl C { func g() -> int { this.n = 5; return 0; } } func f(n: int) -> int { let c: C = C(); return c.g(); }", "the contract of 'C.g'");
}

// What goes wrong in the first iterations, or without any, is certain.
TEST(PathTest, IsTakenForSure) {
    found(kZero, f_with("if (n > 5) return 1; return 0;"), kFails);
    found(kZero, f_with(count_to("n", "if (i == 2) return 1;") + "return 0;"), kFails);
    found(kZero, f_with(count_to("n", "if (i == 5) return 0;") + "return 1;"), kFails);
    found(kZero, f_with(count_to("3", "n = n + 1;") + "return 1;"), kFails);
    found(kZero, "func f(n: int) -> int { var i: int = 0; while (i < 2) { var j: int = 0; while (j < 2) { if (j == 1 && i == 1) return 1; j = j + 1; } i = i + 1; } return 0; }", kFails);
    found(kAccount, kWithdraw + "func main() { let a: Account = Account(100); a.withdraw(30); a.withdraw(0); return 0; }",
          "error[contract.requires]: 'amount > 0' of Account.withdraw does not hold when amount = 0");
    found(kAccount, kWithdraw + "func main() { let a: Account = Account(100); var i: int = 0; while (i < 3) { a.withdraw(0); i = i + 1; } return 0; }",
          "error[contract.requires]: 'amount > 0' of Account.withdraw does not hold when amount = 0");
}

// ===== Methods that are too complex to follow =====

namespace {
const string kLamp = "class Lamp { var on: int; constructor() { this.on = 0; } }\n"
                     "spec class Lamp { var on: int; invariant this.on == 0 || this.on == 1; constructor() { ensures this.on == 0; }\n"
                     "func set(on: int) { requires on == 0 || on == 1; writes this.on; ensures this.on == on; } func again(); func busy(a: int[]) -> int; }";
// `busy` has too many paths; `rest` is the end of it.
string lamp(const string &again, const string &rest = "") {
    string body;
    for (int i = 0; i < 9; ++i) body += "if (a[" + std::to_string(i) + "] > 0) { n = n + a[" + std::to_string(i) + "]; } ";
    return "impl Lamp { func set(on: int) { this.on = on; } func again() { " + again + " }\n"
           "func busy(a: int[]) -> int { var n: int = 0; " + body + rest + " return n; } }";
}
}

TEST(TooComplexTest, DoesNotChangeOtherMethods) {
    const string result = verify(kLamp, lamp("this.set(this.on);"));
    EXPECT_TRUE(contains(result, "'Lamp.busy' is too complex to follow")) << result;
    EXPECT_FALSE(contains(result, "error[")) << result;
    EXPECT_FALSE(contains(result, "on == 0 || on == 1")) << result;
    found(kLamp, lamp("this.set(5);"), "error[contract.requires]: 'on == 0 || on == 1' of Lamp.set does not hold when on = 5");
    found(kLamp, lamp("this.set(this.on + 1);"), "error[contract.requires]: 'on == 0 || on == 1' of Lamp.set does not hold when on = 2");
}

// An invariant may not hold where it calls a method.
TEST(TooComplexTest, TheMethodsThatItCallsDoNotAssumeTheInvariants) {
    const string rest = "this.on = 7; this.again(); this.on = 0;";
    left_to_run_time(kLamp, lamp("this.set(this.on);", rest), "'on == 0 || on == 1' of Lamp.set will be checked when the program runs, because "
                                                              "an invariant of Lamp may not hold when 'Lamp.again' is called");
    found(kLamp, lamp("this.set(5);", rest), "error[contract.requires]: 'on == 0 || on == 1' of Lamp.set does not hold when on = 5");
    found(kLamp, lamp("this.set(this.on + 1);", rest), "error[contract.requires]: 'on == 0 || on == 1' of Lamp.set does not hold when on = 2");
    // Through another method, and on another object, where the invariants do hold.
    string more = kLamp;
    more.insert(more.find("func again();"), "func more(); ");
    left_to_run_time(more, lamp("this.more();", rest) + " impl Lamp { func more() { this.set(this.on); } }",
                     "an invariant of Lamp may not hold when 'Lamp.more' is called");
    const string other = verify(kLamp, lamp("this.set(this.on);", "let l: Lamp = Lamp(); l.again();"));
    EXPECT_FALSE(contains(other, "on == 0 || on == 1")) << other;
}

// ===== Products of values that are not constant =====

namespace {
string two(const string &clauses) { return "spec func f(a: int, b: int) -> long { " + clauses + " }"; }
string times(const string &body) { return "func f(a: int, b: int) -> long { " + body + " }"; }
}

TEST(ProductTest, UsesTheSigns) {
    proved(two("ensures result >= 0;"), times("return a * a;"));
    proved(two("requires a >= 0 && b >= 0; ensures result >= 0;"), times("return a * b;"));
    proved(two("requires a < 0; ensures result < 0;"), times("if (b <= 0) return a; return a * b;"));
    proved(two("requires a >= b && b > 0; ensures result >= a && result > 0;"), times("return a * b;"));
    proved(two("requires a >= 0 && a < 100; ensures result >= 0 && result < 1000000;"), times("return a * a * a;"));
    found(two("ensures result > 0;"), times("return a * a;"), "error[contract.ensures]: 'result > 0' in f does not hold when result = 0");
    found(two("requires a >= 0; ensures result >= 0;"), times("return a * b;"), "error[contract.ensures]");
    found(two("ensures result == a;"), times("return a * b;"), "error[contract.ensures]");
}

TEST(ProductTest, TheSameProductIsTheSameValue) {
    proved(two("ensures result == b * a;"), times("return a * b;"));
    proved(two("ensures result == 0;"), times("let p = a * b; return a * b - p;"));
    proved(two("ensures result == a * a - b * b;"), times("return (a + b) * (a - b);"));
    // Also when one of the values turns out to be another one later.
    proved(two("ensures result == 0;"), times("let p = a * b; if (a != b + 1) return 0; return p - b * b - b;"));
    proved(two("ensures result == 0;"), times("let p = a * b; if (p != 6) return 0; return a * b - 6;"));
}

TEST(ProductTest, LeavesTheRestToRunTime) {
    const string c = "import \"stdlib.h\"; ";
    const string one = "spec func f(s: string) -> long { ensures result ";
    const string code = c + "func f(s: string) -> long { let n: int = atoi(s); return n * n; }";
    proved(one + ">= 0; }", code);
    left_to_run_time(one + "> 3; }", code, "because it depends on the C function 'atoi'");
}

// As for sums, the result is a number without a limit, and where it may not fit is reported.
TEST(ProductTest, MayNotFit) {
    const string square = "func f(n: int) -> int { return n * n; }";
    found("spec func f(n: int) -> int { ensures result >= 0; }", square,
          "warning[overflow.range]: 'n * n' in f does not fit in int when n = 2147483647, so 'result >= 0' of f will be checked when the program runs");
    proved("spec func f(n: int) -> int { requires n > -1000 && n < 1000; ensures result >= 0; }", square);
    found("spec func f(n: long) -> long { ensures result >= 0; }", "func f(n: long) -> long { return n * n; }",
          "warning[overflow.range]: 'n * n' in f does not fit in long when n = ");
    EXPECT_EQ(run("spec func f(n: int) -> int { ensures result >= 0; }", square + "func main() { if (f(3) != 9) return 2; return f(50000); }"), 1);
}

// A variable whose address is taken has no known value, whatever is assigned to it.
TEST(ContractTest, VariablesBehindPointers) {
    const string one = "spec func f(n: int) -> int { ensures result == 1; }", why = "a pointer"; // the write or the variable
    auto unknown = [&](const string &body) { left_to_run_time(one, "func f(n: int) -> int { " + body + " }", why); };
    unknown("var x: int = 0; let p: pointer = &x; x = 1; *p = 5; return x;");
    // Also between a test and the use, and through a copy of the pointer.
    unknown("var x: int = 1; let p: pointer = &x; if (x == 1) { *p = 5; return x; } return 1;");
    unknown("var x: int = 0; let p: pointer = &x; let q: pointer = p; x = 1; *q = 5; return x;");
    // In a branch, in a loop and after the use in the text.
    unknown("var x: int = 0; var y: int = 0; var p: pointer = &y; if (n > 0) p = &x; x = 1; if (n > 0) *p = 5; return x;");
    unknown("var x: int = 1; var y: int = 0; var p: pointer = &y; var i: int = 0;\n"
            "while (i < 2) { if (i == 1) { x = 1; *p = 5; return x; } p = &x; i = i + 1; } return 1;");
    unknown("var x: int = 1; var i: int = 0; for (i = 0; i < n; i = i + 1) { x = 1; let p: pointer = &x; *p = 5; } return x;");
    // No counterexample, as the other path may be impossible.
    unknown("var x: int = 0; let p: pointer = &x; x = 1; if (x == 1) return 1; return 0;");
    // Written by the function that gets the pointer.
    left_to_run_time(one, "func set(p: pointer) { if (p != null) *p = 5; return 0; }\n"
                          "func f(n: int) -> int { var x: int = 0; let p: pointer = &x; x = 1; set(p); return x; }", why);

    // A parameter; its name in a clause still is what the caller passed.
    left_to_run_time("spec func f(x: int) -> int { ensures result == 1; }",
                     "func f(x: int) -> int { let p: pointer = &x; x = 1; *p = 5; return x; }", why);
    left_to_run_time("spec func f(x: int) -> int { requires x == 1; ensures result == 1; }",
                     "func f(x: int) -> int { let p: pointer = &x; *p = 5; return x; }", why);
    proved("spec func f(x: int) -> int { requires x == 1; ensures result == x; }",
           "func f(x: int) -> int { let p: pointer = &x; *p = 5; return 1; }");

    // A struct, one of its fields, and a reference.
    const string types = "struct P { var n: int; constructor(n: int) { this.n = n; } } class B { var n: int; constructor(n: int) { this.n = n; } }";
    const string writes = "spec func f(n: int) -> int { ensures result == 1; writes P.n; }";
    left_to_run_time(types + writes, "func f(n: int) -> int { var x: P = P(0); let p: pointer = &x; x.n = 1; *p = 5; return x.n; }", why);
    left_to_run_time(types + writes, "func f(n: int) -> int { var x: P = P(0); let p: pointer = &x.n; x.n = 1; *p = 5; return x.n; }", why);
    left_to_run_time(types + writes, "func f(n: int) -> int { var x: B = B(0); let p: pointer = &x; x = B(1); return x.n; }", why);

    // A constructor is followed, with its own variables.
    left_to_run_time("class C { var n: int; constructor() { var x: int = 0; let p: pointer = &x; x = 1; *p = 5; this.n = x; } }" + one,
                     "func f(n: int) -> int { let c: C = C(); return c.n; }", why);
}

TEST(ContractTest, PointersLeaveOtherVariablesKnown) {
    const string one = "spec func f() -> int { ensures result == 1; }";
    proved(one, "func f() -> int { var x: int = 0; var y: int = 1; let p: pointer = &x; *p = 5; return y; }");
    // The value that was read stays the same.
    proved("spec func f() -> int { ensures result == 0; }",
           "func f() -> int { var x: int = 0; let p: pointer = &x; let y: int = x; *p = 5; return y - y; }");
    // It is known again once the code has tested a copy.
    proved(one, "func f() -> int { var x: int = 0; let p: pointer = &x; *p = 5; let y: int = x; if (y == 1) return y; return 1; }");
    // Another function with a variable of the same name.
    proved(one, "func g() -> int { var x: int = 0; let p: pointer = &x; *p = 5; return x; } func f() -> int { var x: int = 0; x = 1; return x; }");
    found(one, "func f() -> int { var x: int = 0; var y: int = 2; let p: pointer = &x; return y; }", "error[contract.ensures]");
}

TEST(ContractTest, CallsOnThisDoNotRelyOnABrokenInvariant) {
    const string spec = R"(
class R { var n: int; constructor() { this.n = 1; } }
spec class R { invariant this.n > 0; func a() -> int; func b() -> int { ensures result > 0; } }
)";
    proved(spec, "impl R { func a() -> int { this.n = 0; this.n = 5; return this.b(); } func b() -> int { return this.n; } }");
    EXPECT_NE(verify(spec, "impl R { func a() -> int { this.n = 0; let r: int = this.b(); this.n = 1; return r; } func b() -> int { return this.n; } }"), "");
}

TEST(ContractTest, MistakesInClauses) {
    const string code = "func f(n: int) -> int { return n; }";
    auto f = [](const string &clause) { return "spec func f(n: int) -> int { " + clause + " }"; };
    found(f("requires m > 0;"), code, "error[contract.name]: 'm' is not a parameter");
    found(f("requires result > 0;"), code, "error[contract.name]");
    found(f("requires old(n) > 0;"), code, "error[");
    found(f("ensures n = 1;"), code, "error[contract.impure]");
    found(f("requires 1.5;"), code, "error[contract.type]");
    found("import \"stdlib.h\"; " + f("requires abs(n) > 0;"), code, "'abs' is a C function");
    found(kAccount + "spec func f(a: Account) -> int { requires a.withdraw(1) == 1; }",
          kWithdraw + "func f(a: Account) -> int { return 1; }", "error[contract.impure]");
    found("class A { var o: A?; constructor() { } } spec class A { invariant this.o.o == null; }", "", "error[invariant.expression]");
    found(kAccount, kWithdraw + "func f(a: Account) { a.balance = 1; return 0; }", "error[invariant.write]");
    found("trait T { func m() -> int; } class A { var n: int; } spec trait T { func m() -> int { ensures this.n > 0; } }",
          "impl T for A { func m() -> int { return 1; } }", "error[contract.trait_field]");
}

// What a loop does not touch stays known, and what it changes is unknown, not wrong.
TEST(ContractTest, LoopsForgetOnlyWhatTheyChange) {
    const string node = "class Node { var next: Node?; constructor() { this.next = null; } }\n"
                        "class List { var first: Node?; var size: int; var ok: int;\n"
                        "constructor() { this.first = null; this.size = 0; this.ok = 1; } }\n";
    const string append = "impl List { func add(e: Node) { if (this.first == null) { this.first = e; }\n"
                          "else { var n: Node = this.first; while (n.next != null) { n = n.next; } n.next = e; } } }";
    // The contract is proved, but only for a list that is no ring.
    string added = verify(node + "spec class Node { var next: Node?; } spec class List { writes Node.next; func add(e: Node) { ensures this.first != null; } }", append);
    EXPECT_TRUE(contains(added, "'List.add' may not return") && !contains(added, "contract.")) << added;
    const string count = "impl List { func add(e: Node) { var i: int = 0;\n"
                         "while (i < 3) { this.size = this.size * i; i = i + 1; } } }";
    left_to_run_time(node + "spec class Node { var next: Node?; } spec class List { func add(e: Node) { ensures this.size != 7; } }", count, "main.dorothy:3:1 may change a value");
    found(node + "spec class Node { var next: Node?; } spec class List { func add(e: Node) { ensures this.ok == 0; } }", count, "error[contract.ensures]");
    // Also through a call inside the loop.
    left_to_run_time(node + "spec class Node { var next: Node?; } spec class List { func add(e: Node) { ensures this.ok == 1; } }",
                     "impl List { func reset() { this.ok = 0; }\n"
                     "func add(e: Node) { this.ok = 1; var i: int = 0; while (i < this.size) { this.reset(); i = i + 1; } } }",
                     "main.dorothy:3:50 may change a value");
}

TEST(ContractTest, UsingAnObjectIsNotMakingOne) {
    proved("class A { var n: int; var m: int; constructor() { this.n = 0; this.m = 0; } }\n"
           "spec class A { func run() { ensures this.n == 1; } }",
           "impl A { func touch() { this.m = this.m + 1; } func run() { this.n = 1; this.touch(); } }");
}

// Methods that would take too long are given up on, but recursion alone is no reason to.
TEST(ContractTest, LimitsTheWork) {
    string body;
    for (int i = 0; i < 40; ++i) body += "if (a[" + std::to_string(i) + "] > 0) { n = n * 3; } else { n = n + 1; }\n";
    left_to_run_time("spec func busy(a: Array<int>) -> int { ensures result != 5; }",
                     "func busy(a: Array<int>) -> int { var n: int = 0;\n" + body + "return n; }", "too complex");
    proved("spec func down(n: int) -> int { ensures result == 0; }",
           "func down(n: int) -> int { if (n <= 0) { return 0; } return down(n - 1); }");
}

// ===== Run time =====

TEST(ContractTest, ChecksAtRunTime) {
    const string c = "import \"stdlib.h\";";
    auto main_with = [&](const string &n) {
        return c + kWithdraw + "func main() { let a: Account = Account(100); a.withdraw(atoi(\"" + n + "\")); return a.balance; }";
    };
    EXPECT_EQ(run(kAccount, main_with("30")), 70);
    EXPECT_EQ(run(kAccount, main_with("-30")), 1);
    EXPECT_EQ(run(kAccount, main_with("-30"), false), 130);
    const string add = "spec func add(a: float, b: float) -> float { requires b > 0.0; ensures result > a; }";
    EXPECT_EQ(run(add, "func add(a: float, b: float) -> float { return a + b; } func main() { if (add(1.0, 2.0) > 2.5) return 7; return 8; }"), 7);
    EXPECT_EQ(run(add, "func add(a: float, b: float) -> float { return a - b; } func main() { add(1.0, 2.0); return 7; }"), 1);
}

// Dividing such a variable leaves only a range, without a case for each sign.
TEST(ContractTest, DividesVariablesBehindPointers) {
    const string start = "func f(n: int) -> int { var x: int = 8; let p: pointer<int> = &x; x = 8; *p = n; ";
    left_to_run_time("spec func f(n: int) -> int { ensures result == 1; }", start + "return x / 8; }", "a pointer");
    left_to_run_time("spec func f(n: int) -> int { ensures result == 0; }", start + "return x % 8; }", "a pointer");
    left_to_run_time("spec func f(n: int) -> int { ensures result >= 0; }", start + "return x % 8; }", "a pointer");
    left_to_run_time("spec func f(n: int) -> int { ensures result == 0; }", start + "return x / 8 - x / 8; }", "a pointer");
    proved("spec func f(n: int) -> int { ensures result > -8 && result < 8; }", start + "return x % 8; }");
    // A copy is an ordinary variable.
    proved("spec func f(n: int) -> int { ensures result == 0; }", start + "let y: int = x; return y / 8 - y / 8; }");
}

// `--no-verify`
TEST(ContractTest, ChecksEverythingAtRunTimeWithoutProofs) {
    const string spec = "spec func half(n: int) -> int { requires n >= 0; ensures result * 2 == n; }";
    const string code = "func half(n: int) -> int { return n / 2; }\n";
    const string good = code + "func main() -> int { return half(8); }", wrong = code + "func main() -> int { return half(7); }",
                 negative = code + "func main() -> int { return half(-8); }";
    found(spec, negative, "error[contract.requires]"); // an error when it is proved
    for (auto &program : {good, wrong, negative}) {
        const int expected = program == good ? 4 : 1;
        EXPECT_EQ(run(spec, program, true, false), expected) << program;
        EXPECT_EQ(run_bytecode(spec, program, false), expected) << program;
    }
    EXPECT_EQ(run(spec, wrong, false, false), 3);
    EXPECT_EQ(run(kAccount, kWithdraw + "func main() -> int { var a: Account = Account(100); a.withdraw(30); return a.balance; }", true, false), 70);
}

// A call that returns a string stands for its text on both sides of an operator (#334).
TEST(ContractTest, ChecksTheTextOfTwoCallsAtRunTime) {
    const string spec = "spec func f(s: string) -> string; spec func g(s: string) -> string {\n"
                        "requires f(s) == f(\"x\"); ensures result == f(s) + f(\"!\") && result != old(f(s)); }";
    const string code = "func f(s: string) -> string { return s + \"\"; } func g(s: string) -> string { return s + \"!\"; }\n";
    EXPECT_EQ(run(spec, code + "func main() -> int { if (g(\"x\") == \"x!\") { return 7; } return 2; }", true, false), 7);
    EXPECT_EQ(run(spec, code + "func main() -> int { g(\"y\"); return 7; }", true, false), 1);
}

TEST(ContractTest, ChecksWritesThroughPointersAtRunTime) {
    const string spec = "spec func f(n: int) -> int { ensures result == 1; }";
    const string code = "func f(n: int) -> int { var x: int = 0; let p: pointer = &x; x = 1; *p = n; return x; }";
    EXPECT_EQ(run(spec, code + "func main() { return f(1); }"), 1);
    EXPECT_NE(run(spec, code + "func main() { return f(5); }"), 5);
}

TEST(ContractTest, RunTimeChecksKeepObjectsAlive) {
    const string spec = R"(
class Node { var name: string; constructor(name: string) { this.name = name; } }
trait Named { func pick(n: int, a: Node, b: Node) -> Node; }
class Chooser { var last: Node?; constructor() { } }
spec trait Named { func pick(n: int, a: Node, b: Node) -> Node { requires n * n >= n; ensures n * n >= 0 && result.name + "!" != "!"; } }
)";
    const string code = R"(
impl Named for Chooser { func pick(n: int, a: Node, b: Node) -> Node { this.last = a; if (n > 0) return Node(a.name + "!"); return b; } }
func main() {
    let c: Chooser = Chooser();
    let s: any Named = c;
    var i: int = 0;
    var total: int = 0;
    while (i < 100) {
        let r: Node = s.pick(i, Node("a"), Node("b"));
        if (r.name == "a!") total = total + 1;
        i = i + 1;
    }
    return total;
}
)";
    left_to_run_time(spec, code, "strings");
    EXPECT_EQ(run(spec, code), 99);
}

TEST(ContractTest, Bytecode) {
    const string spec = "struct S { var n: int; constructor(n: int) { this.n = n; } }\n"
                        "spec struct S { var n: int; invariant this.n * this.n >= this.n; func add(k: int) -> int { requires k * k > 1; ensures this.n == old(this.n) + k; } }\n"
                        "spec func fact(n: int) -> int { requires n >= 0; ensures result >= 1; }";
    const string code = "impl S { func add(k: int) -> int { this.n = this.n + k; return this.n; } }"
                        "func fact(n: int) -> int { if (n == 0) return 1; return fact(n - 1) * n; }";
    EXPECT_EQ(run_bytecode(spec, code + "func main() { let s: S = S(3); s.add(4); return s.n + fact(4); }"), 31);
    EXPECT_EQ(run(spec, code + "func main() { let s: S = S(3); s.add(4); return s.n + fact(4); }"), 31);
    // That `one` ends is not proved, so its result is only known to be at least 1.
    const string one = "func one(n: int) -> int { if (n == 1) return 1; if (n % 2 == 0) return one(n / 2); return one(3 * n + 1); }";
    EXPECT_EQ(run_bytecode(spec + "spec func one(n: int) -> int { ensures result >= 1; }", code + one + "func main() { let s: S = S(3); s.add(one(3)); return 9; }"), 1);
    // What a loop leaves behind and the result of a recursive function are known here, so the call is an error.
    found(spec, code + "func main() { let s: S = S(3); s.add(fact(1)); return 9; }", "error[contract.requires]: 'k * k > 1' of S.add does not hold when k = 1");
    found(spec, code + "func main() { var i: int = 0; while (i < 1) { i = i + 1; } let s: S = S(3); s.add(i); return 9; }",
          "error[contract.requires]: 'k * k > 1' of S.add does not hold when k = 1");
}

// ===== forall and exists =====

namespace {
// `clauses` are those of f, and `body` is its code.
string quantified(const string &clauses) { return "spec func f(a: long[], n: long, k: long) -> long { " + clauses + " } "; }
string quantified_code(const string &body) { return "func f(a: long[], n: long, k: long) -> long { " + body + " } "; }
const string kPositive = "requires forall i in 0..a.length : a[i] > 0; ";
const string kInside = "requires 0 <= k && k < a.length; ";
// A warning or an error, as some of these are certainly wrong.
void not_proved(const string &spec, const string &code, const string &clause) {
    const string result = verify(spec, code);
    EXPECT_TRUE(contains(result, "'" + clause + "' in f will be checked") || contains(result, "'" + clause + "' in f does not hold")) << code << "\n  got: " << result;
}
} // namespace

TEST(QuantifierTest, UsesWhatIsKnownAboutAllNumbers) {
    proved(quantified(kInside + kPositive + "ensures result > 0;"), quantified_code("return a[k];"));
    proved(quantified("requires a.length > 3; " + kPositive + "ensures result >= 1;"), quantified_code("if (a[0] < a[3]) { return a[0]; } return a[3];"));
    proved(quantified(kInside + "requires forall i in 0..a.length : a[i] >= i; ensures result >= k;"), quantified_code("return a[k];"));
    proved(quantified(kPositive + "ensures forall j in 0..a.length : a[j] >= 1;"), quantified_code("return 0;"));
    proved(quantified(kInside + kPositive + "ensures exists i in 0..a.length : a[i] == result;"), quantified_code("return a[k];"));
    // `exists` that does not hold says something about all numbers as well.
    proved(quantified(kInside + "requires !(exists i in 0..a.length : a[i] == n); ensures result != n;"), quantified_code("return a[k];"));
    // Nothing is known about other numbers.
    left_to_run_time(quantified("requires 0 <= n && n < a.length; requires forall i in 0..n : a[i] > 0; ensures result > 0;"), quantified_code("return a[n];"),
                     "the value of 'a[n]' is not known");
}

TEST(QuantifierTest, TwoQuantifiers) {
    const string sorted = "requires forall i in 0..a.length : forall j in i + 1..a.length : a[i] <= a[j]; ";
    proved(quantified(sorted + "requires 0 <= n && n < k && k < a.length; ensures a[n] <= a[k];"), quantified_code("return 0;"));
    left_to_run_time(quantified(sorted + "requires 0 <= n && n < k && k < a.length; ensures a[n] < a[k];"), quantified_code("return 0;"), "'a[n] < a[k]' in f");
    proved(quantified(sorted + "ensures forall i in 0..a.length : forall j in i + 1..a.length : a[i] <= a[j];"), quantified_code("return 0;"));
}

TEST(QuantifierTest, ChangedElements) {
    const string still = kInside + kPositive + "ensures forall i in 0..a.length : a[i] > 0;";
    proved(quantified(still), quantified_code("a[k] = 7; return 0;"));
    left_to_run_time(quantified(still), quantified_code("a[k] = n; return 0;"), "in f will be checked when the program runs");
    left_to_run_time(quantified(still), quantified_code("a.remove(n); return 0;"), "in f will be checked when the program runs");
    proved(quantified(kPositive + "ensures forall i in 0..a.length : a[i] > 0;"), quantified_code("a.push(1); return 0;"));
    // It is known from before the change.
    proved(quantified(kInside + kPositive + "ensures result > 0;"), quantified_code("let x: long = a[k]; a[k] = 0 - 1; return x;"));
}

// What a loop does to the elements of arrays.
TEST(QuantifierTest, LoopsThatFillAnArray) {
    const string zeros = "ensures forall i in 0..a.length : a[i] == 0;";
    proved(quantified(zeros), quantified_code("var i: long = 0; while (i < a.length) { a[i] = 0; i = i + 1; } return 0;"));
    proved(quantified(zeros), quantified_code("var i: long = a.length - 1; while (i >= 0) { a[i] = 0; i = i - 1; } return 0;"));
    proved(quantified(zeros), quantified_code("var i: long = a.length; while (i > 0) { i = i - 1; a[i] = 0; } return 0;"));
    proved(quantified("requires a.length == 3; ensures forall i in 0..3 : a[i] == 0;"), quantified_code("var i: long = 0; while (i < 3) { a[i] = 0; i = i + 1; } return 0;"));
    proved(quantified("ensures forall i in 0..a.length : a[i] >= 0;"), quantified_code("var i: long = 0; while (i < a.length) { if (a[i] < 0) { a[i] = 0; } i = i + 1; } return 0;"));
    // One element, the first, every other one, or another value.
    for (string loop : {"var i: long = 0; while (i < a.length) { a[0] = 0; i = i + 1; }", "var i: long = 1; while (i < a.length) { a[i] = 0; i = i + 1; }",
                        "var i: long = 0; while (i < a.length) { a[i] = 0; i = i + 2; }", "var i: long = 0; while (i < a.length) { a[i] = i; i = i + 1; }",
                        "var i: long = 0; while (i < a.length) { a[i] = 0; if (i > 0) { a[i - 1] = n; } i = i + 1; }",
                        "var i: long = 0; while (i < a.length) { a[i] = 0; i = i + 1; } if (a.length > 0) { a[0] = n; }",
                        "var i: long = 0; while (i < a.length) { a[i] = 0; if (i == k) { return 0; } i = i + 1; }",
                        "var i: long = 0; while (i < a.length) { a[i] = 0; a.remove(n); i = i + 1; }"})
        not_proved(quantified(zeros), quantified_code(loop + " return 0;"), "forall i in 0..a.length : a[i] == 0");
}

TEST(QuantifierTest, LoopsWithTwoArrays) {
    auto spec = [](const string &clauses) { return "spec func f(a: long[], b: long[]) -> int { requires a.length == b.length; " + clauses + " }"; };
    auto code = [](const string &body) { return "func f(a: long[], b: long[]) -> int { var i: long = 0; while (i < a.length) { " + body + " i = i + 1; } return 0; }"; };
    proved(spec("requires a != b; ensures forall i in 0..a.length : b[i] == a[i];"), code("b[i] = a[i];"));
    // They may be the same array.
    const string first = "ensures forall i in 0..a.length : a[i] == 0;", clause = "'forall i in 0..a.length : a[i] == 0' in f will be checked";
    left_to_run_time(spec(first), code("a[i] = 0; b[i] = 1;"), clause);
    proved(spec("requires a != b; " + first), code("a[i] = 0; b[i] = 1;"));
    left_to_run_time(spec(first), code("a[i] = 0; var c: long[] = b; c[0] = 1;"), clause);
}

TEST(QuantifierTest, LoopsThatMakeAnArray) {
    const string code = "func f(a: long[], n: int) -> long[] { let b: long[] = []; var i: int = 0; ";
    auto spec = [](const string &clauses) { return "spec func f(a: long[], n: int) -> long[] { " + clauses + " }"; };
    proved(spec("ensures forall i in 0..result.length : result[i] == 1;"), code + "while (i < n) { b.push(1); i = i + 1; } return b; }");
    proved(spec("ensures result.length == a.length; ensures forall i in 0..a.length : result[i] == a[i];"),
           code + "while (i < a.length) { b.push(a[i]); i = i + 1; } return b; }");
    proved(spec("ensures forall i in 0..result.length : result[i] > 0;"), code + "while (i < a.length) { if (a[i] > 0) { b.push(a[i]); } i = i + 1; } return b; }");
    not_proved(spec("ensures forall i in 0..result.length : result[i] == 1;"), code + "while (i < n) { b.push(1); i = i + 1; } b.push(i); return b; }",
               "forall i in 0..result.length : result[i] == 1");
}

TEST(QuantifierTest, LoopsThatSearch) {
    const string next = " i = i + 1; } return 0 - 1;", none = "ensures result < 0 ==> forall i in 0..a.length : a[i] != n;";
    proved(quantified(none + " ensures result >= 0 ==> a[result] == n;"), quantified_code("var i: long = 0; while (i < a.length) { if (a[i] == n) { return i; }" + next));
    proved(quantified("ensures result == 0 - 1 ==> !(exists i in 0..a.length : a[i] == n);"), quantified_code("var i: long = 0; while (i < a.length) { if (a[i] == n) { return i; }" + next));
    proved(quantified("requires a.length > 0; ensures forall i in 0..a.length : a[i] <= result;"),
           quantified_code("var m: long = a[0]; var i: long = 1; while (i < a.length) { if (a[i] > m) { m = a[i]; } i = i + 1; } return m;"));
    left_to_run_time(quantified(none), quantified_code("var i: long = 1; while (i < a.length) { if (a[i] == n) { return i; }" + next), "in f will be checked");
    left_to_run_time(quantified(none), quantified_code("var i: long = 0; while (i < a.length) { if (a[i] == n) { if (i > 5) { return i; } }" + next), "in f will be checked");
}

// A number that wraps around is not larger than before.
TEST(QuantifierTest, LoopsThatMayWrapAround) {
    const string larger = "ensures forall i in 0..a.length : a[i] > n;", code = quantified_code("var i: long = 0; while (i < a.length) { a[i] = n + 1; i = i + 1; } return 0;");
    found(quantified(larger), code, "'n + 1' in f may not fit in long");
    proved(quantified("requires n < 1000; " + larger), code);
}

// What is known about the variables of a loop does not hide a violation without any iteration.
TEST(QuantifierTest, LoopsThatMayNotRun) {
    found("spec func f(a: long[], b: long[], k: long) -> long { requires a.length == b.length; ensures exists i in 1..a.length : b[i] >= 0; }",
          "func f(a: long[], b: long[], k: long) -> long { var i: long = 1; while (i < b.length) { if (i == k) { return 0; } if (b[i] < 0) { b[i] = 0; } i = i + 1; } return 0; }",
          "error[contract.ensures]: 'exists i in 1..a.length : b[i] >= 0' in f does not hold when a.length = 0");
}

// Most questions about these elements have very many cases. There is a limit for
// all of them together, and what does not need many cases is still proved.
TEST(ElementTest, ManyCases) {
    const string product = "(a[k + 1] == n + x ==> x + x <= a[0]) && (k * n >= a[k] || n / 2 != k + x)";
    const string header = "func f(a: long[], b: long[], x: long, n: long, k: long) -> long { ";
    const string spec = "spec " + header + "requires 0 <= k && k < a.length; requires (b[2] == 3 || a[k] != 1 + n) ==> (a[k - 1] > x && a[k] > x && a[k + 1] > x); requires " + product +
                                   "; ensures " + product + "; ensures k >= 0; }";
    const size_t before = linear::numbers_used();
    const string result = verify(spec, header + "a[k] = a[k / 2]; a[k + 1] = 0; return n - 1; }");
    EXPECT_LT(linear::numbers_used() - before, 500000000u); // about two seconds
    EXPECT_TRUE(contains(result, "warning[contract.unproved]")) << result;
    EXPECT_FALSE(contains(result, "'k >= 0'")) << result;
}

// The elements of `double[]` are not followed, and NaN is not equal to itself.
TEST(QuantifierTest, LoopsWithFloatingPointNumbers) {
    auto spec = [](const string &clause) { return "spec func f(a: double[], b: long[], x: double, n: long) -> long { ensures " + clause + "; }"; };
    auto code = [](const string &body, const string &last = "0") {
        return "func f(a: double[], b: long[], x: double, n: long) -> long { var i: long = 0; var m: double = x; while (i < n) { " + body + " i = i + 1; } return " + last + "; }";
    };
    const string inside = "if (i >= a.length || i >= b.length) { return 0; } ";
    for (auto &wrong : vector<pair<string, string>>{{"forall i in 0..n : x == x", "b[i] = 0;"}, {"forall i in 0..a.length : a[i] == x", "a[i] = x;"},
                                                   {"forall i in 0..a.length : a[i] == a[i]", "a[i] = m;"}, {"forall i in 0..b.length : b[i] < x", "b[i] = 0; m = m + 1.0;"},
                                                   {"forall i in 0..a.length : a[i] > 0.5", "a[i] = 0.5;"}})
        not_proved(spec(wrong.first), code(inside + wrong.second), wrong.first);
    // `!(b[i] < x)` does not say that `b[i] >= x`.
    not_proved(spec("result != 0 ==> forall i in 0..n : b[i] >= x"), code(inside + "if (b[i] < x) { return 0; }", "1"), "result != 0 ==> forall i in 0..n : b[i] >= x");
    // They do not get in the way of integers.
    proved(spec("result != 0 ==> forall i in 0..n : i >= b.length || b[i] == 0"), code(inside + "b[i] = 0; a[i] = m; m = m * x;", "1"));
}

// Nothing checks the calls in a clause, so they only help if the contract of the function is proved.
TEST(QuantifierTest, LoopsWithCallsInTheClause) {
    const string contract = "spec func g(n: long) -> long { ensures result >= 0; } ";
    auto spec = [&](const string &clause) { return contract + "spec func f(a: long[], n: long) -> long { ensures " + clause + "; }"; };
    auto code = [](const string &result) {
        return "func g(n: long) -> long { var i: long = 0; while (i < n) { i = i + 1; } return " + result + "; } "
               "func f(a: long[], n: long) -> long { var i: long = 0; while (i < a.length) { a[i] = 0; i = i + 1; } return 0; }";
    };
    proved(spec("forall i in 0..a.length : g(a[i]) >= 0"), code("i"));
    for (auto &clause : {"forall i in 0..a.length : g(a[i]) >= 0", "forall i in 0..a.length : a[i] <= g(n)", "!(exists i in 0..a.length : g(i) < a[i])"})
        not_proved(spec(clause), code("i - 1"), clause);
}

// The elements of an object that may not be there say nothing about whether it is.
TEST(QuantifierTest, LoopsAndNull) {
    const string spec = "spec class Box { var items: int[]; constructor(items: int[]) { } } "
                        "spec func f(n: int) -> Box? { ensures result != null ==> forall i in 0..result.items.length : result.items[i] == 1; ensures result != null; }";
    const string code = "class Box { var items: int[]; constructor(items: int[]) { this.items = items; } } "
                        "func f(n: int) -> Box? { var box: Box? = null; var i: int = 0; while (i < n) { if (i == 7) { box = Box([1, 1]); } i = i + 1; } return box; }";
    not_proved(spec, code, "result != null");
}

// What is known about the elements does not hide what is certainly wrong.
TEST(QuantifierTest, LoopsWithViolations) {
    const string fill = "var i: long = 0; while (i < a.length) { a[i] = 0; i = i + 1; } return 0;";
    found(quantified("ensures forall i in 0..a.length : a[i] == 0; ensures exists i in 0..a.length : a[i] == 0;"), quantified_code(fill),
          "error[contract.ensures]: 'exists i in 0..a.length : a[i] == 0' in f does not hold when a.length = 0");
}

TEST(QuantifierTest, EmptyAndShortRanges) {
    for (string range : {"3..3", "5..2", "n..n", "k + 1..k"}) {
        proved(quantified("requires k < 9; ensures forall i in " + range + " : a[i] > i;"), quantified_code("return 0;"));
        proved(quantified("requires k < 9; ensures !(exists i in " + range + " : 1 == 1);"), quantified_code("return 0;"));
        found(quantified("requires k < 9; ensures exists i in " + range + " : 1 == 1;"), quantified_code("return 0;"), "error[contract.ensures]");
    }
    proved(quantified("ensures forall i in 0..8 : i * i <= 49;"), quantified_code("return 0;"));
    proved(quantified("ensures exists i in 0..5 : i * i == 9;"), quantified_code("return 0;"));
    found(quantified("ensures forall i in 0..5 : i < 4;"), quantified_code("return 0;"), "'forall i in 0..5 : i < 4' in f does not hold when i = 4");
    found(quantified("ensures exists i in 0..5 : i > 4;"), quantified_code("return 0;"), "'exists i in 0..5 : i > 4' in f does not hold");
}

TEST(QuantifierTest, FindsViolations) {
    found(quantified("ensures forall i in 0..n : i < 5;"), quantified_code("return 0;"), "'forall i in 0..n : i < 5' in f does not hold when n = 6, i = 5");
    found("spec func f(n: long) -> int { requires forall i in 0..n : i < 5; } ",
          "func f(n: long) -> int { return 0; } func main() { return f(7); }", "error[contract.requires]: 'forall i in 0..n : i < 5' of f does not hold");
    // Such an array has to be empty, so the code never runs. It depends on the prover whether that is known.
    for (string impossible : {"a[i] > a[0]", "exists j in i + 1..a.length : 1 == 1"}) {
        const string result = verify(quantified(kInside + "requires forall i in 0..a.length : " + impossible + "; ensures result == 1;"), quantified_code("return 0;"));
        EXPECT_FALSE(contains(result, "error[")) << result;
    }
}

TEST(QuantifierTest, IsCheckedWhenTheProgramRuns) {
    const string spec = "spec func f(n: long, k: long) -> long { requires forall i in 0..n : i + i != k; ensures exists i in 0..n : i * 3 == result; } "
                        "spec func far(n: long) -> long { } spec func far2(n: long) -> long { } spec func far3(n: long) -> long { } "
                        "spec func far4(n: long) -> long { } spec func far5(n: long) -> long { }";
    const string code = "func f(n: long, k: long) -> long { return far(k); } func far(n: long) -> long { return far2(n); } func far2(n: long) -> long { return far3(n); } "
                        "func far3(n: long) -> long { return far4(n); } func far4(n: long) -> long { return far5(n); } func far5(n: long) -> long { return n; } ";
    auto call = [&](const string &n, const string &k) { return code + "func main() -> int { let r: long = f(far(" + n + "), far(" + k + ")); return 7; }"; };
    left_to_run_time(spec, call("5", "9"), "in f will be checked");
    for (auto start : {+[](const string &spec, const string &code) { return run_bytecode(spec, code); },
                       +[](const string &spec, const string &code) { return run(spec, code); }}) {
        EXPECT_EQ(start(spec, call("4", "9")), 7);
        EXPECT_EQ(start(spec, call("3", "9")), 1); // 3 is not in the range
        EXPECT_EQ(start(spec, call("4", "6")), 1); // 3 + 3
        EXPECT_EQ(start(spec, call("0", "9")), 1); // no number at all
        EXPECT_EQ(start(spec, call("0 - 5", "9")), 1);
    }
}

TEST(QuantifierTest, ElementsAreCheckedWhenTheProgramRuns) {
    const string spec = quantified("requires forall i in 0..a.length : exists j in 0..a.length : a[j] == a[i] + 1 || a[i] == n;");
    auto call = [&](const string &last) {
        return "import \"stdlib.h\"; " + quantified_code("return 5;") + "func main() -> int { let a: long[] = []; a.push(atoi(\"1\")); a.push(atoi(\"3\")); a.push(atoi(\"" + last +
               "\")); return f(a, 3, 0); }";
    };
    EXPECT_EQ(run(spec, call("2")), 5);
    EXPECT_EQ(run(spec, call("4")), 1);
    EXPECT_EQ(run(spec, call("4"), false), 5); // without checks
}

TEST(QuantifierTest, WordsAreStillNames) {
    proved("spec func exists(forall: int, in: int) -> int { ensures result == forall && (forall > in ==> result > in); } "
           "spec func forall(n: int) -> int { ensures result == n; } "
           "spec func g(n: int) -> int { ensures result == forall(n) && exists(n, 1) == n; ensures forall forall_ in 0..n : forall(n) > forall_; }",
           "func exists(forall: int, in: int) -> int { return forall; } func forall(n: int) -> int { return n; } "
           "func g(n: int) -> int { var exists: int = n; return exists; }");
}

TEST(QuantifierTest, Mistakes) {
    const string code = quantified_code("return 0;");
    auto ensures = [&](const string &clause) { return quantified("ensures " + clause + ";"); };
    found(ensures("forall i in 0 : i < 5"), code, "expected '..'; write 'forall i in low..high : condition'");
    found(ensures("forall i in 0..5"), code, "expected ':'");
    found(ensures("forall i in 0..5 : "), code, "expected a condition");
    found(ensures("forall i in ..5 : i > 0"), code, "expected the first number");
    found(ensures("forall n in 0..5 : n < 5"), code, "error[contract.name]: 'n' already has a meaning here");
    found(ensures("forall i in 0..5 : exists i in 0..5 : i > 0"), code, "error[contract.name]: 'i' already has a meaning here");
    found(ensures("(forall i in 0..5 : i < 5) && i > 0"), code, "i");
    found(ensures("old(forall i in 0..5 : i < 5)"), code, "'forall' cannot be used in 'old'");
    found(ensures("forall i in 0..5 : old(i) < 5"), code, "error[contract.name]");
    found(ensures("forall i in 0..a : i < 5"), code, "error[contract.type]");
    found("class C { var n: int; constructor() { this.n = 0; } } spec class C { var n: int; invariant forall i in 0..3 : this.n >= 0; constructor(); }",
          "func main() { return 0; }", "error[invariant.expression]: an invariant cannot use 'forall'");
}

TEST(QuantifierTest, StaysFastWithManyArrays) {
    string clauses, params;
    for (int i = 0; i < 4; ++i) {
        const string a = "a" + std::to_string(i);
        params += (i ? ", " : "") + a + ": long[]";
        clauses += "requires forall i in 0.." + a + ".length : forall j in i + 1.." + a + ".length : " + a + "[i] <= " + a + "[j]; ";
    }
    const string result = verify("spec func f(" + params + ") -> int { " + clauses + "ensures forall i in 0..a0.length : forall j in i..a0.length : a0[i] <= a0[j]; }",
                                 "func f(" + params + ") -> int { a1.push(3); return 0; }");
    EXPECT_FALSE(contains(result, "error[")) << result;
}

// ===== dorothy check =====

TEST(CheckTest, RunsEachExample) {
    const string code = kWithdraw + R"(
func main() { return 0; }
example "passes" { let a: Account = Account(100); expect a.withdraw(30) == 1; expect a.balance == 70; }
example "fails" { let a: Account = Account(100); let r: int = a.withdraw(200); expect r == 1; }
)";
    auto text = check(kAccount, code);
    EXPECT_EQ(text.code, 1);
    EXPECT_TRUE(contains(text.out, "error[example.failed]: example \"fails\": 'r == 1' does not hold\n  r = 0\n")) << text.out;
    EXPECT_TRUE(contains(text.err, "1 error, 1 of 2 examples passed")) << text.err;
    auto json = check(kAccount, code, true);
    EXPECT_TRUE(contains(json.out, "\"code\":\"example.failed\"") && contains(json.out, "\"values\":{\"r\":\"0\"}")) << json.out;
    EXPECT_EQ(std::count(json.out.begin(), json.out.end(), '\n'), 3); // with the line about Z3 and the summary of the contracts
}

TEST(CheckTest, CrashesAndTimeouts) {
    auto result = check("", "import \"stdlib.h\"; import \"stdio.h\";\n"
                            "example \"exits\" { printf(\"before\\n\"); exit(0); expect 1; }\n"
                            "example \"loops\" { var i: int = 0; while (i < 1) { i = i * 2; } expect i; }\n"
                            "example \"ok\" { expect 1; }", false, 1);
    EXPECT_EQ(result.code, 1);
    EXPECT_TRUE(contains(result.out, "error[example.crashed]") && contains(result.out, "    before")) << result.out;
    EXPECT_TRUE(contains(result.out, "error[example.timeout]: example \"loops\"")) << result.out;
    EXPECT_TRUE(contains(result.err, "2 errors, 1 of 3 examples passed")) << result.err;
}

TEST(CheckTest, ReportsContractsInExamples) {
    const string call = "import \"stdlib.h\";" + kWithdraw +
                        "example \"negative\" { let a: Account = Account(1); expect a.withdraw(atoi(\"-1\")) == 0; }";
    auto result = check(kAccount, call, true);
    EXPECT_EQ(result.code, 1);
    EXPECT_TRUE(contains(result.out, "\"code\":\"contract.unproved\",\"severity\":\"warning\"")) << result.out;
    EXPECT_TRUE(contains(result.out, "\"code\":\"contract.requires\",\"severity\":\"error\"")) << result.out;
    EXPECT_TRUE(contains(result.out, "\"values\":{\"amount\":\"-1\"},\"example\":\"negative\"")) << result.out;
}

TEST(CheckTest, StaticErrors) {
    auto result = check(kAccount, "", true);
    EXPECT_EQ(result.code, 1);
    EXPECT_TRUE(contains(result.out, "\"severity\":\"unimplemented\"")) << result.out;
    EXPECT_EQ(check("spec func f();", "func f() { return 0; }").code, 0);
    auto required = check("", "func f() { return 0; } func main() { return 0; }");
    EXPECT_TRUE(contains(required.out, "error[spec.required]: function f has no spec")) << required.out;
    EXPECT_FALSE(contains(required.out, "main has no spec")) << required.out;
    EXPECT_TRUE(contains(check("", "func f( {", true).out, "\"code\":\"compile\""));
    EXPECT_TRUE(contains(check("", "example \"a\" { expect 1; } example \"a\" { expect 1; }").out, "error[example.duplicate]"));
    EXPECT_TRUE(contains(check("", "example \"a\" { return 1; }").out, "error[example.no_expect]"));
}

// ===== Structs as values =====

TEST(StructValueTest, FieldArgumentsAreFollowed) {
    const string types = "struct P { var x: int; var y: int; } struct R { var p: P; var n: int; }\n";
    const string specs = "spec struct P { var x: int; var y: int; } spec struct R { var p: P; var n: int; }\n";
    proved(specs + "spec func f(a: int) -> int { requires a > 0 && a < 9; ensures result == a + 3; }",
           types + "func f(a: int) -> int { var x: int = 1; let p = P(y=a, x=x); let r = R(p=p, n=2); return r.p.x + r.p.y + r.n + p.x - x; }");
    found(specs + "spec func f() -> int { ensures result == 1; }",
          types + "func f() -> int { let p = P(y=2); return p.x; }", "error[contract.ensures]");
    // The values of a loop are not written to a variable with the name of a field.
    proved(specs + "spec func f() -> int { ensures result == 7; }",
           types + "func f() -> int { var x: int = 7; var i: int = 0; while (i < 3) { let p = P(x=i); i = i + 1; } return x; }");
    found("spec struct P { var x: int; } ", "struct P { var x: int; var y: int; } func main() -> int { let p = P(y=1); return p.x; }", "error[property.access]: main refers to P.y");
}

// Only the code of a type may set the fields that its invariant uses.
TEST(StructValueTest, FieldArgumentsNeedAConstructorForAnInvariant) {
    const string spec = "spec struct P { var x: int; invariant this.x >= 0; }", type = "struct P { var x: int; }\n";
    proved(spec, type + "func main() -> int { let p = P(); return p.x; }");
    found(spec, type + "func main() -> int { let p = P(x=0-1); return p.x; }", "main.dorothy:3:22: error[struct.field]");
}

TEST(StructValueTest, MethodsOfClasses) {
    const string spec = "spec struct P { var x: int; constructor(x: int) { ensures this.x == x; } }\n"
                        "spec class K { constructor() { } func up(p: P, n: int) -> P { requires n > 0; requires n < 100; requires p.x < 100; ensures result.x == p.x + n; } }\n";
    const string code = "struct P { var x: int; constructor(x: int) { this.x = x; } } class K { constructor() {} }\n";
    const string good = "impl K { func up(p: P, n: int) -> P { let q = P(p.x + n); return q; } }\n";
    found(spec, code + "impl K { func up(p: P, n: int) -> P { let q = P(p.x + n * n); return q; } }", "error[contract.ensures]: 'result.x == p.x + n'");
    proved(spec, code + good + "func main() -> int { let k = K(); let q = k.up(P(4), 1); return q.x; }");
    const string use = "import \"stdlib.h\"; func main() -> int { let k = K(); let p = P(4); let q = k.up(p, atoi(\"";
    EXPECT_EQ(run(spec, code + good + use + "3\")); return q.x * 10 + p.x; }"), 74);
    EXPECT_NE(run(spec, code + good + use + "0\")); return 0; }"), 0);
}

TEST(StructValueTest, AssignmentCopiesTheFields) {
    const string spec = "spec struct P { var x: int; } spec class K { var p: P; }\n";
    const string types = "struct P { var x: int; } class K { var p: P; }\n";
    proved(spec + "spec func f(a: int) -> int { requires a > 0 && a < 9; writes {\n K.p\n P.x\n} ensures result == a + 1; }",
           types + "func f(a: int) -> int { var p = P(x=a); var q = P(x=1); var k = K(); k.p = p; p = q; q.x = 5; return k.p.x + p.x; }");
    found(spec + "spec func f() -> int { ensures result == 1; }",
          types + "func f() -> int { var p = P(x=1); let q = P(x=2); p = q; return p.x; }", "error[contract.ensures]");
    // A loop may have changed it.
    found(spec + "spec func f() -> int { ensures result == 1; }",
          types + "func f() -> int { var p = P(x=1); var i: int = 0; while (i < 3) { p = P(x=i); i = i + 1; } return p.x; }", "contract.");
    // Only the type itself may replace a struct that its invariant uses.
    found("spec struct P { var x: int; } spec class K { var p: P; invariant this.p.x >= 0; }",
          types + "func main() -> int { var k = K(); k.p = P(x=0-1); return 0; }", "error[invariant.write]");
}

// ===== Elements of arrays =====

namespace {
// A function with these parameters, whose arrays have more than 9 elements.
string element_spec(const string &clause) {
    return "spec func f(a: int[], b: int[], i: int, j: int, x: int) -> int { requires a.length > 9 && b.length > 9; "
           "requires i >= 0 && i < 9 && j >= 0 && j < 9; ensures " + clause + "; } "
           "spec func set(a: int[]) -> int {} spec func get(a: int[]) -> int {} spec func outer(a: int[]) -> int {}";
}
string element_code(const string &body) {
    return "import \"stdlib.h\"; func f(a: int[], b: int[], i: int, j: int, x: int) -> int { " + body + " }\n"
           "func set(a: int[]) -> int { if (a.length > 0) { a[0] = 1; } return 0; }\n"
           "func get(a: int[]) -> int { var n: int = 0; if (a.length > 0) { n = a[0]; } return n; }\n"
           "func outer(a: int[]) -> int { set(a); return 0; }";
}
void element_proved(const string &clause, const string &body) { proved(element_spec(clause), element_code(body)); }
void element_wrong(const string &clause, const string &body, const string &values) {
    found(element_spec(clause), element_code(body), "error[contract.ensures]: '" + clause + "' in f does not hold when " + values);
}
void element_open(const string &clause, const string &body, const string &why) {
    left_to_run_time(element_spec(clause), element_code(body), why);
}
const string kSameIndex = "two indices of an array may be the same", kSameArray = "two references may be to the same array";
} // namespace

TEST(ElementTest, ReadsWhatWasWritten) {
    proved("spec func put(a: int[]) -> int { requires a.length > 0; ensures result == 5; }",
           "func put(a: int[]) -> int { a[0] = 5; return a[0]; }");
    EXPECT_FALSE(g_contracts.active); // the program has no checks
    element_proved("result == x", "a[i] = x; return a[i];");
    element_proved("result == 0", "return a[i] - a[i];");
    element_proved("a[i] == old(a[j]) && a[j] == old(a[i])", "let t: int = a[i]; a[i] = a[j]; a[j] = t; return 0;");
    element_proved("result == 5", "var m: int[][] = [a, b]; m[0][1] = 5; return a[1];");
    element_proved("result > 0", "if (a[i] > 0) { return a[i]; } return 1;");
}

TEST(ElementTest, AWrongValueIsAnError) {
    element_wrong("result == 6", "a[0] = 5; return a[0];", "result = 5");
    element_wrong("result == 1", "let c: int[] = [1, 2, 3]; return c[1];", "result = 2");
    // But not if it depends on an element that is not known.
    element_open("result > 0", "return a[i];", "the value of 'a[i]' is not known");
}

TEST(ElementTest, OtherElementsKeepTheirValues) {
    element_proved("result == 5", "a[0] = 5; a[1] = 6; return a[0];");
    element_proved("result == x", "a[i] = x; a[i + 1] = 3; return a[i];");
    element_proved("result == x", "if (i == j) { return x; } a[i] = x; a[j] = 3; return a[i];");
}

TEST(ElementTest, IndicesThatMayBeTheSame) {
    element_open("result == x", "a[i] = x; return a[j];", kSameIndex);
    element_open("result == 5", "a[i] = 5; a[j] = 6; return a[i];", kSameIndex);
    element_proved("i != j || result == x", "a[i] = x; return a[j];");
    element_proved("result == 5 || result == 6", "a[i] = 5; a[j] = 6; return a[i];");
    // The cases are also told apart by what is known later.
    element_proved("result == x", "a[i] = x; let r: int = a[j]; if (i == j) { return r; } return x;");
    element_proved("result == 0", "if (a[i] == 5) { if (a[j] == 6) { if (i == j) { return 1; } } } return 0;");
    element_proved("result <= 3 && result >= 1", "let c: int[] = [1, 2, 3]; if (i < 3) { return c[i]; } return 1;");
}

TEST(ElementTest, ReferencesToTheSameArray) {
    element_open("result == 5", "a[0] = 5; b[0] = 6; return a[0];", kSameArray);
    element_proved("result == 5 || (result == 6 && a == b)", "a[0] = 5; b[0] = 6; return a[0];");
    element_proved("result == 5", "if (a == b) { return 5; } a[0] = 5; b[0] = 6; return a[0];");
    element_proved("result == 6", "if (a != b) { return 6; } a[0] = 5; b[0] = 6; return a[0];");
    element_proved("result == 5", "a[0] = 5; b[1] = 6; return a[0];");
    element_proved("result == 5", "a[0] = 5; var c: int[] = [1]; c[0] = 6; return a[0];"); // a new one
    // An `int[]` is only used as a `long[]` through a pointer.
    const string wider = "var d: int[] = a; var p: pointer<long[]> = &d; var c: long[] = *p; if (c.length == 0) { return 5; } ";
    element_open("result == 5", wider + "a[0] = 5; c[0] = 5000000000; return a[0];", "elements of another type");
    found(element_spec("result == 5"), element_code(wider + "c[0] = 5000000000; if (a[0] <= 2147483647) { return 5; } return 0;"),
          "'result == 5' in f");
    // Objects in arrays.
    const string spec = "spec class C { var n: int; constructor() {} } spec func f(a: C[], i: int, j: int) -> int { requires a.length > 9; "
                        "requires i >= 0 && i < 9 && j >= 0 && j < 9; writes C.n; ensures ";
    const string code = "class C { var n: int; constructor() { this.n = 0; } } func f(a: C[], i: int, j: int) -> int { ";
    proved(spec + "result == 5; }", code + "a[i].n = 5; return a[i].n; }");
    // These cannot be in an array of numbers.
    proved("spec class C { constructor() {} } spec func f(a: int[], c: C[]) -> int { requires a.length > 0 && c.length > 0; ensures result == 5; }",
           "class C { var n: int; constructor() { this.n = 0; } } func f(a: int[], c: C[]) -> int { a[0] = 5; c[0] = C(); return a[0]; }");
    proved(spec + "result == 5 || result == 6; }", code + "a[i].n = 5; a[j].n = 6; return a[i].n; }");
}

TEST(ElementTest, Products) {
    const string small = "if (a[i] > 1000 || a[i] < -1000 || a[j] > 1000 || a[j] < -1000) { return 0; } ";
    element_proved("result >= 0", small + "return a[i] * a[i];");
    element_proved("result >= 0", small + "if (i == j) { return a[i] * a[j]; } return 0;");
    element_proved("result == 0", small + "return a[i] * a[j] - a[j] * a[i];");
    element_proved("result >= 4", "if (x < 2 || x > 9) { return 4; } a[i] = x; return a[i] * a[i];");
    element_proved("result >= 0 || i != j", "if (x < 2 || x > 9) { return 4; } a[i] = x; let r: int = a[j]; if (r > 1000 || r < -1000) { return 4; } return r * x;");
    element_open("result >= 0", small + "return a[i] * a[j];", "the value of 'a[i]' is not known");
    element_wrong("result == 24", "a[0] = 5; a[1] = 5; return a[0] * a[1];", "result = 25");
}

// A violation is certain only if the program certainly gets there.
TEST(ElementTest, PathsThatDependOnElements) {
    element_open("result == 0", "if (a[i] == 5) { return 1; } return 0;", "the value of 'a[i]' is not known");
    element_open("result == 0", "a[i] = 5; if (a[j] == 5) { return 1; } return 0;", kSameIndex);
    element_wrong("result == 0", "a[i] = 5; if (a[i] == 5) { return 1; } return 0;", "result = 1");
    element_wrong("result == 0", "a[i] = x; if (a[i] == 5) { return 1; } return 0;", "result = 1");
    element_wrong("result == 0", "a[i] = 5; if (i == j) { if (a[j] == 5) { return 1; } } return 0;", "result = 1");
    element_proved("result == 0", "a[i] = 5; let r: int = a[j]; if (r == 3) { if (i == j) { return 1; } } return 0;");
    element_proved("result == 0", "let c: int[] = [1, 2]; if (i > 1) { return 0; } let r: int = c[i]; if (r == 2) { if (i == 0) { return 1; } } return 0;");
}

TEST(ElementTest, PushAndRemove) {
    element_proved("result == 5", "a[0] = 5; a.push(7); return a[0];");
    element_proved("result == x", "a.push(x); return a[a.length - 1];");
    element_open("result == 5", "a[0] = 5; a.remove(7); return a[0];", "'remove' may have moved the elements of an array");
    element_open("result == 5", "a[0] = 5; b.remove(7); return a[0];", "'remove' may have moved the elements of an array");
    element_proved("result == 5", "a[0] = 5; var c: int[] = [1]; c.remove(7); return a[0];");
}

TEST(ElementTest, CallsAndLoops) {
    for (string call : {"set", "outer"})
        element_open("result == 5", "a[0] = 5; " + call + "(b); return a[0];", "'" + call + "' may change a value");
    element_proved("result == 5", "a[0] = 5; get(b); return a[0];");
    element_open("result == 5", "a[0] = 5; abs(x); return a[0];", "the C function 'abs'");
    element_open("result == 5", "a[0] = 5; var c: int[3]; let p: pointer = &c; *p = 6; return a[0];", "it depends on a pointer");
    element_open("result == 5", "a[0] = 5; for (i = 0; i < 9; i = i + 1) { b[i] = 1; } return a[0];", "may change a value");
    element_proved("result == 5", "a[0] = 5; for (i = 0; i < 9; i = i + 1) { x = 1; } return a[0];");
    // What the contract says about an element is used.
    proved("spec func one(a: int[]) -> int { requires a.length > 0; ensures a[0] == 1; } "
           "spec func f(a: int[]) -> int { requires a.length > 0; ensures result == 1; }",
           "func one(a: int[]) -> int { a[0] = 1; return 0; } func f(a: int[]) -> int { one(a); return a[0]; }");
}

TEST(ElementTest, ACalculationThatMayNotFit) {
    found(element_spec("result == x + 1"), element_code("a[0] = x + 1; return a[0];"), "warning[overflow.");
    found(element_spec("result == 5"), element_code("a[0] = 5; a[i - x + 1] = 6; if (i - x + 1 == 1) { return a[0]; } return 5;"), "warning[");
}

// The list of accesses has a limit, and a question has one for its cases.
TEST(ElementTest, Limits) {
    string body = "a[0] = 5; ";
    for (int n = 0; n < 40; ++n) body += "b[" + std::to_string(n % 9 + 1) + "] = 1; ";
    element_open("result == 5", body + "return a[0];", "the value of 'a[0]' is not known");
    body = "a[i] = 1; ";
    for (string index : {"j", "(i + j) / 2", "(i + 1) / 2", "(j + 1) / 3", "i / 2", "j / 2", "i / 3"}) body += "a[" + index + "] = 1; b[" + index + "] = 2; ";
    string result = verify(element_spec("result == 1 || result == 2"), element_code(body + "return a[i];"));
    EXPECT_EQ(result.find("error["), string::npos) << result;
}

// ===== Array indices and divisors =====

// What is reported about code in a function without a contract. The folder of
// the files is left out.
string risks(const string &body, const string &requires_ = "") {
    string text = verify("spec func f(a: int[], b: int[], i: int, n: int) -> int { " + requires_ + " } spec func other(a: int[], i: int) -> int { }",
                  "func other(a: int[], i: int) -> int { a.push(i); return i; }\n"
                  "func f(a: int[], b: int[], i: int, n: int) -> int {\n" + body + "\nreturn 0; }");
    string folder = (std::filesystem::temp_directory_path() / "dorothy_contract_").string() +
                    ::testing::UnitTest::GetInstance()->current_test_info()->name() + "/";
    for (size_t at; (at = text.find(folder)) != string::npos;) text.erase(at, folder.size());
    return text;
}
void safe(const string &body, const string &requires_ = "") { EXPECT_EQ(risks(body, requires_), "") << body; }
// Exactly one line, which ends with `text`.
void risky(const string &body, const string &text, const string &requires_ = "") {
    string result = risks(body, requires_);
    EXPECT_EQ(std::count(result.begin(), result.end(), '\n'), 1) << body << "\n  got: " << result;
    EXPECT_NE(result.find(text + "\n"), string::npos) << text << "\n  got: " << result;
}

TEST(RiskTest, FindsIndicesAndDivisorsWithValues) {
    risky("n = a[i];", "main.dorothy:4:6: warning[array.bounds]: 'a[i]' in f is out of bounds when i = -1, a.length = 0");
    risky("a[i] = 1;", "main.dorothy:4:2: warning[array.bounds]: 'a[i]' in f is out of bounds when i = -1, a.length = 0");
    risky("if (i > 2) n = a[i - 3];", "'a[i - 3]' in f is out of bounds when i - 3 = 0, a.length = 0, i = 3");
    risky("let c: int[] = [1, 2]; n = c[1] + c[2];", "'c[2]' in f is out of bounds when c.length = 2");
    risky("n = i / n;", "main.dorothy:4:7: warning[division.zero]: 'i / n' in f divides by zero when n = 0");
    risky("n = i % (n - 2);", "warning[division.zero]: 'i % (n - 2)' in f divides by zero when (n - 2) = 0, n = 2");
    risky("n = i / 0;", "warning[division.zero]: 'i / 0' in f divides by zero");
}

TEST(RiskTest, AcceptsWhatIsChecked) {
    safe("if (i >= 0 && i < a.length) { a[i] = a[i] + 1; }");
    safe("if (i < 0 || i >= a.length) return 0; n = a[i];");
    safe("if (n != 0) { n = i / n + i % n; } n = i / 7 + i % -3;");
    safe("n = a[i] / n;", "requires i >= 0; requires i < a.length; requires n > 0;");
    safe("if (a.length > 0 && i >= 0) { n = a[i % a.length]; }");
    // The program has ended if the first one is wrong.
    risky("n = a[i]; n = a[i];", "main.dorothy:4:6: warning[array.bounds]: 'a[i]' in f is out of bounds when i = -1, a.length = 0");
    risky("i = 5 / n; i = 6 / n;", "main.dorothy:4:7: warning[division.zero]: '5 / n' in f divides by zero when n = 0");
    // A fraction does not stop the program.
    safe("let d: double = 1.0; let e: double = d / n; let g: double = i / d;");
}

TEST(RiskTest, Loops) {
    safe("for (i = 0; i < a.length; i = i + 1) { n = n + a[i]; }");
    safe("for (i = 0; i < a.length; i = i + 1) { a[i] = 0; }");
    safe("i = 0; while (i < a.length) { a[i] = i; i = i + 1; }");
    safe("for (i = a.length - 1; i >= 0; i = i - 1) { a[i] = 0; }");
    safe("var j: int = 0; for (i = 0; i < a.length; i = i + 1) { a[j] = i; j = j + 1; }");
    safe("for (i = 0; i < a.length; i = i + 1) { b[i] = a[i]; }", "requires a.length == b.length;");
    safe("while (a.length > 0) { a.remove(a[0]); }");
    risky("for (i = 0; i <= a.length; i = i + 1) { a[i] = 0; }",
          "warning[array.unproved]: 'a[i]' in f may be out of bounds, because the loop at main.dorothy:4:1 changes 'i'");
    risky("for (i = 0; i < a.length; i = i + 1) { a[i] = b[i]; }", "'b[i]' in f may be out of bounds, because the loop at main.dorothy:4:1 changes 'i'");
    // The value after the loop is known.
    risky("for (i = 0; i < 5; i = i + 1) { } n = a[i];", "warning[array.bounds]: 'a[i]' in f is out of bounds when i = 5, a.length = 0");
}

TEST(RiskTest, TellsWhatIsNotKnown) {
    risky("if (a.length > 0) { i = a[0]; n = a[i]; }", "warning[array.unproved]: 'a[i]' in f may be out of bounds, because the value of 'a[0]' is not known");
    risky("if (a.length > 0) { n = 1 / a[0]; }", "warning[division.unproved]: '1 / a[0]' in f may divide by zero, because the value of 'a[0]' is not known");
    // There is an example, but the code may never run.
    risky("if (a.length > 0) { if (a[0] == 1) { n = 1 / n; } }",
          "warning[division.unproved]: '1 / n' in f may divide by zero, because the value of 'a[0]' is not known");
    safe("if (a.length > 0) { a[0] = 0; n = a[a[0]]; }");
    safe("if (a.length > 0 && a[0] != 0) { n = 1 / a[0]; }");
    // Another function may have changed the length, or not.
    string changed = risks("if (i >= 0 && i < a.length) { other(a, i); n = a[i]; }");
    EXPECT_NE(changed.find("warning[array.unproved]: 'a[i]' in f"), string::npos) << changed;
    safe("if (i >= 0 && i < a.length) { a[i] = 3; n = a[i]; a.push(n); n = a[i]; }");
    risky("if (i >= 0 && i < a.length) { a.remove(3); n = a[i]; }", "'a[i]' in f may be out of bounds, because it is not known whether 'remove' finds the value");
}

TEST(RiskTest, LocalArraysAndPointers) {
    safe("var c: int[10]; for (i = 0; i < 10; i = i + 1) { c[i] = i; }");
    risky("var c: int[10]; c[10] = 1;", "warning[array.bounds]: 'c[10]' in f is out of bounds when the size of c = 10");
    risky("var c: int[2] = {1 / n, 2}; n = c[1];", "'1 / n' in f divides by zero when n = 0");
    safe("var c: int[10]; let p: pointer = &c; c[9] = 1;");
    string written = risks("let p: pointer = &i; i = 0; *p = 9; if (a.length > 0) { n = a[i]; }");
    EXPECT_NE(written.find("warning[array.unproved]: 'a[i]' in f"), string::npos) << written;
    // Their size is not known.
    safe("let s: string = \"abc\"; n = s[i]; let p: pointer = &n; n = p[i];");
}

TEST(RiskTest, AllCodeIsChecked) {
    const string spec = "class A { var n: int; constructor(n: int) { this.n = 1 / n; } } spec class A { func get(a: int[]) -> int { } }";
    string result = verify(spec, "impl A { func get(a: int[]) -> int { return a[this.n]; } } func main() { return 1 / 0; }");
    for (string text : {"'1 / n' in A.constructor divides by zero when n = 0", "'a[this.n]' in A.get is out of bounds when this.n = ", "'1 / 0' in main"})
        EXPECT_NE(result.find(text), string::npos) << text << "\n  got: " << result;
    // Without any spec.
    found("", "func main() { let a: int[] = []; return a[0]; }", "warning[array.bounds]: 'a[0]' in main is out of bounds when a.length = 0");
    found("", "func main() { return 0; } example \"x\" { let a: int[] = []; expect a[0] == 1; }", "'a[0]' in example \"x\"");
}

// A clause is checked where it is written, and proves nothing about its parts.
TEST(RiskTest, Clauses) {
    found("spec func g(a: int, b: int) -> int { ensures result == 0 || a / b == 1; }", "func g(a: int, b: int) -> int { return 1; }",
          "s.spec.dorothy:1:63: warning[division.zero]: 'a / b' in g divides by zero when b = 0");
    proved("spec func g(a: int, b: int) -> int { requires b > 0; ensures result < 1 || a / b == a / b + 0 * b; }",
           "func g(a: int, b: int) -> int { return 0; } func main() { return g(1, 2); }");
    string caller = verify("spec func g(a: int[]) -> int { requires a[0] > 0; } spec func h(a: int[]) -> int { }",
                           "func g(a: int[]) -> int { return 1; } func h(a: int[]) -> int { g(a); return a[0]; }");
    EXPECT_NE(caller.find("'a[0]' in g is out of bounds"), string::npos) << caller;
    EXPECT_NE(caller.find("'a[0]' in h is out of bounds"), string::npos) << caller;
}

TEST(RiskTest, Severity) {
    auto with = [](const string &settings) {
        Project project("spec func f(a: int[], n: int) -> int { }", "func f(a: int[], n: int) -> int { return a[n] / n; }");
        std::filesystem::create_directories(project.dir / ".dorothy");
        std::ofstream(project.dir / ".dorothy" / "settings.json") << settings;
        SnippetParser parser;
        string text;
        try { parser.parse_file(project.main()); } catch (const std::exception &e) { text = string("thrown ") + e.what() + "\n"; }
        for (auto &warning : parser.getWarnings()) text += warning + "\n";
        return text;
    };
    string normal = with("{}");
    EXPECT_TRUE(contains(normal, "warning[array.bounds]") && contains(normal, "warning[division.zero]")) << normal;
    string error = with(R"({"verify": {"rules": {"array.bounds": "error"}}})");
    EXPECT_TRUE(contains(error, "thrown ") && contains(error, "error[array.bounds]") && contains(error, "warning[division.zero]")) << error;
    EXPECT_EQ(with(R"({"verify": {"rules": {"array.bounds": "off", "division.zero": "off"}}})"), "");
    EXPECT_TRUE(contains(with(R"({"verify": {"rules": {"array.bounds": "no"}}})"), "the severity of 'verify.rules.array.bounds' must be"));
    EXPECT_TRUE(contains(with(R"({"verify": {"rules": {"bounds": "off"}}})"), "error[settings.value]: 'verify.rules' has no key 'bounds'"));
}

// Knowing that an index was in range does not remove a check that is needed.
TEST(RiskTest, KeepsTheChecksOfTheProgram) {
    const string spec = "spec func f(a: int[], i: int) -> int { ensures result >= 0; }";
    const string code = "func f(a: int[], i: int) -> int { a[i] = 1; return i; } func main() { let a: int[] = [1]; f(a, 3); return 0; }";
    Project project(spec, code);
    SnippetParser parser;
    parser.parse_file(project.main());
    EXPECT_FALSE(g_contracts.active); // `a[i]` ends the program before `ensures` can fail
    EXPECT_NE(run(spec, code), 0);
}

// ===== Termination =====

namespace {
// The functions of `code`, each with a contract that only holds when it returns.
string endings(const string &code, const string &spec) { return verify(spec, code + "\nfunc main() { return 0; }"); }
void ends(const string &code, const string &spec) { EXPECT_EQ(endings(code, spec), "") << code; }
void may_not_end(const string &code, const string &spec, const string &text) {
    string result = endings(code, spec);
    EXPECT_NE(result.find("warning[termination.unproved]: " + text), string::npos) << code << "\n  got: " << result;
    EXPECT_EQ(result.find("termination.never"), string::npos) << result;
}
void never_ends(const string &code, const string &spec, const string &text) {
    string result = endings(code, spec);
    EXPECT_NE(result.find("warning[termination.never]: " + text), string::npos) << code << "\n  got: " << result;
    EXPECT_EQ(result.find("termination.unproved"), string::npos) << result;
}
const string kCount = "spec func f(n: int) -> int { ensures result >= 0; }";
const string kArray = "spec func f(a: int[], x: int) -> int { ensures result >= -1; }";
const string kPair = "spec func f(a: int, b: int) -> int { requires a >= 0; requires b >= 0; ensures result == 0; }";
} // namespace

TEST(TerminationTest, LoopsThatEnd) {
    ends("func f(n: int) -> int { var i: int = 0; while (i < n) { i = i + 1; } return i; }", kCount);
    ends("func f(n: int) -> int { var i: int = 0; for (i = 9; i >= 0; i = i - 2) { } return 0; }", kCount);
    ends("func f(n: int) -> int { var i: int = 0; while (i != 10) { i = i + 1; } return i; }", kCount);
    ends("func f(a: int[], x: int) -> int { var i: int = 0; while (1 == 1) { if (i >= a.length) return -1; if (a[i] == x) return i; i = i + 1; } return 0; }", kArray);
    ends("func f(a: int[], x: int) -> int { var lo: int = 0; var hi: int = a.length;\n"
         "while (lo < hi) { let m: int = (lo + hi) / 2; if (a[m] < x) lo = m + 1; else hi = m; } return lo; }", kArray);
    ends("func f(a: int, b: int) -> int { var i: int = 0; while (1 == 1) { if (i == a) return 0; i = i + 1; } return 0; }", kPair);
    // Two counters, where one starts again.
    ends("func f(n: int) -> int { var i: int = 0; var j: int = 0; while (i < n) { if (j < 5) { j = j + 1; } else { j = 0; i = i + 1; } } return 0; }", kCount);
    ends("func f(n: int) -> int { var i: int = 0; while (i < n) { var j: int = 0; while (j < i) { j = j + 1; } i = i + 1; } return i; }", kCount);
    ends("func f(a: int, b: int) -> int { while (b != 0) { let t: int = a % b; a = b; b = t; } return 0; }", kPair);
}

TEST(TerminationTest, RecursionThatEnds) {
    ends("func f(n: int) -> int { if (n <= 0) return 0; f(n - 1); return 0; }", kCount);
    ends("func f(a: int, b: int) -> int { if (a >= b) return 0; return f(a + 1, b); }", kPair);
    ends("func f(a: int, b: int) -> int { if (b == 0) return 0; return f(b, a % b); }", kPair);
    // Each call makes the first parameter less, or keeps it and makes the second one less.
    ends("func f(a: int, b: int) -> int { if (a == 0) return 0; if (b == 0) return f(a - 1, 1); f(a, b - 1); return f(a - 1, 5); }", kPair);
}

TEST(TerminationTest, MutualRecursion) {
    const string spec = "spec func even(n: int) -> int { ensures result == 0 || result == 1; } spec func odd(n: int) -> int { ensures result == 0 || result == 1; }";
    ends("func odd(n: int) -> int { if (n <= 0) return 0; return even(n - 1); } func even(n: int) -> int { if (n <= 0) return 1; return odd(n); }", spec);
    may_not_end("func odd(n: int) -> int { if (n <= 0) return 0; return even(n); } func even(n: int) -> int { if (n <= 0) return 1; return odd(n); }", spec,
                "'even' may not return, because the recursion at ");
    never_ends("func odd(n: int) -> int { if (n > 3) return even(n); return even(n + 1); } func even(n: int) -> int { return odd(n); }", spec,
               "'even' never returns, because it always calls 'odd'");
}

TEST(TerminationTest, MethodsAndTraits) {
    const string types = "trait T { func go(n: int) -> int; } class A { var n: int; constructor() { this.n = 0; } } class B { var n: int; constructor() { this.n = 0; } }\n";
    const string spec = "spec trait T { func go(n: int) -> int { ensures result == 0; } } spec class A { var n: int; } spec class B { var n: int; }";
    auto calling = [&](const string &argument) {
        return types + "impl T for A { func go(n: int) -> int { if (n <= 0) return 0; let other: any T = B(); return other.go(" + argument + "); } }\n"
                       "impl T for B { func go(n: int) -> int { if (n <= 0) return 0; let other: any T = A(); return other.go(n - 1); } }";
    };
    ends(calling("n - 1"), spec);
    may_not_end(calling("n + 1"), spec, "'A.go' may not return, because the recursion at ");
}

TEST(TerminationTest, CodeThatNeverEnds) {
    never_ends("func r(n: int) -> int { return r(n); }", "spec func r(n: int) -> int { ensures result == 7; }", "'r' never returns");
    never_ends("func f(n: int) -> int { while (1 == 1) { n = n + 0; } return 1; }", "spec func f(n: int) -> int { ensures result == 2; }", "the loop in f never ends");
    // Also without a contract.
    never_ends("func f(n: int) -> int { var i: int = 0; while (i < n) { n = n + 0; } return i; }", "", "the loop in f never ends when i = 0, n = 1");
    never_ends("func f(n: int) -> int { if (n > 0) { return f(n); } return 0; }", "", "'f' never returns when n = 1, because it calls itself with the same values");
}

TEST(TerminationTest, TellsWhatIsNotProved) {
    may_not_end("func f(n: int) -> int { while (n != 1) { if (n % 2 == 0) n = n / 2; else n = 3 * n + 1; } return n; }", kCount,
                "'f' may not return, because the loop at ");
    may_not_end("func f(n: int) -> int { if (n == 0) return 0; f(n - 1); return 0; }", kCount, "'f' may not return, because the recursion at ");
    // It ends once `n` wraps around, which is not known to happen.
    may_not_end("func f(n: int) -> int { while (n > 0) { n = n + 1; } return 0; }", kCount, "'f' may not return, because the loop at ");
    may_not_end("func f(n: int) -> int { let p: pointer = &n; while (n > 0) { n = n - 1; } return 0; }", kCount, "'f' may not return, because the loop at ");
    // What it calls has no contract.
    may_not_end("func g(n: int) -> int { while (1 == 1) { n = n + 1; } return 0; } func h() { return g(1); } func f(n: int) -> int { h(); return 0; }", kCount,
                "'f' may not return, because it calls 'g', and the loop at ");
}

TEST(TerminationTest, LoopsOnPurpose) {
    // Nothing is promised about what comes after these.
    ends("func f(n: int) -> int { while (1 == 1) { n = n + 1; } return 0; }", "");
    ends("func f(n: int) -> int { while (n != 1) { if (n % 2 == 0) n = n / 2; else n = 3 * n + 1; } return n; }", "");
}

TEST(TerminationTest, ClausesAndSettings) {
    // A clause that uses a function which never returns would hold for nothing.
    may_not_end("func g(n: int) -> int { while (1 == 1) { n = n + 1; } return 0; } func f(n: int) -> int { return 0; }",
                "spec func f(n: int) -> int { ensures result == g(1); }", "'f' may not return, because it calls 'g', and the loop at ");
    Project project("spec func f(n: int) -> int { ensures result == 2; }", "func f(n: int) -> int { while (1 == 1) { } return 1; } func main() { return 0; }");
    std::filesystem::create_directories(project.dir / ".dorothy");
    for (string severity : {"off", "error"}) {
        std::ofstream(project.dir / ".dorothy" / "settings.json") << "{\"verify\": {\"rules\": {\"termination.never\": \"" + severity + "\"}}}";
        SnippetParser parser;
        string error;
        try { parser.parse_file(project.main()); } catch (const std::exception &e) { error = e.what(); }
        EXPECT_EQ(contains(error, "error[termination.never]: the loop in f never ends"), severity == "error") << error;
        EXPECT_TRUE(parser.getWarnings().empty());
    }
}

// ===== Integers that wrap around =====

namespace {
// The warnings without the folder, and "checked" if something is left to run time.
string wraps(const string &spec, const string &code) {
    Project project(spec, code + "\nfunc main() { return 0; }");
    SnippetParser parser;
    string text;
    try { parser.parse_file(project.main()); } catch (const std::exception &e) { return e.what(); }
    for (auto &warning : parser.getWarnings()) text += warning.substr(warning.find("dorothy:") + 8) + "\n";
    return text + (g_contracts.active ? "checked" : "");
}
void fits(const string &spec, const string &code) { EXPECT_EQ(wraps(spec, code), "") << spec << code; }
// One warning, and the clause is still checked.
void may_wrap(const string &spec, const string &code, const string &text) {
    string result = wraps(spec, code);
    EXPECT_NE(result.find(text), string::npos) << spec << code << "\n  got: " << result;
    EXPECT_EQ(std::count(result.begin(), result.end(), '\n'), 1) << result;
    EXPECT_TRUE(contains(result, "\nchecked")) << result;
}
string inc(const string &requires_, const string &type = "int") { return "spec func f(n: " + type + ") -> " + type + " { " + requires_ + " ensures result > n; }"; }
string dec(const string &requires_, const string &type = "int") { return "spec func f(n: " + type + ") -> " + type + " { " + requires_ + " ensures result < n; }"; }
const string kInc = "func f(n: int) -> int { return n + 1; }", kDec = "func f(n: int) -> int { return n - 1; }";
const string kIncLong = "func f(n: long) -> long { return n + 1; }", kDecLong = "func f(n: long) -> long { return n - 1; }";
} // namespace

// Recursive functions. The code of these does not fit in the contracts.
const string kSum = "func sum(n: long) -> long { if (n <= 0) return 0; return n + sum(n - 1); } ";
const string kSumSpec = "spec func sum(n: long) -> long { requires n >= 0 && n <= 1000; ensures result >= 0 && result <= 1000 * n; } ";
const string kFib = "func fib(n: int) -> int { if (n <= 2) return 1; return fib(n - 1) + fib(n - 2); } ";
string for_n(const string &clauses, const string &type = "long") { return "spec func f(n: " + type + ") -> " + type + " { requires n >= 0 && n <= 1000; " + clauses + " }"; }

TEST(RecursionTest, FollowsTheDefinition) {
    const string code = kSum + kFib + "func f() -> long { return sum(5) + fib(10); }";
    proved("spec func f() -> long { ensures result == 70; }", code);
    found("spec func f() -> long { ensures result == 71; }", code, "error[contract.ensures]: 'result == 71' in f does not hold when result = 70");
    // The same function written in two ways, and a step of the recursion.
    proved(kSumSpec + for_n("ensures result == sum(n);"), kSum + "func f(n: long) -> long { if (n < 1) return 0; return f(n - 1) + n; }");
    proved(kSumSpec + for_n("ensures n < 2 || result == n + (n - 1) + sum(n - 2);"), kSum + "func f(n: long) -> long { return sum(n); }");
    // A requirement of another function, and a divisor.
    proved("spec func need(n: int) { requires n == 55; }", kFib + "func need(n: int) { return 0; } func f() { return need(fib(10)); }");
    found("spec func need(n: int) { requires n == 54; }", kFib + "func need(n: int) { return 0; } func f() { return need(fib(10)); }", "error[contract.requires]");
    proved("", kFib + "func f() -> int { return 100 / (fib(5) - 4); }");
    found("", kFib + "func f() -> int { return 100 / (fib(5) - 5); }", "division.zero");
}

TEST(RecursionTest, TriesInduction) {
    const string calls_sum = kSum + "func f(n: long) -> long { return sum(n); }";
    proved(kSumSpec + for_n("ensures 2 * result == n * (n + 1);"), calls_sum);
    proved(kSumSpec + for_n("ensures result >= n;"), calls_sum);
    found(kSumSpec + for_n("ensures result >= 2 * n;"), calls_sum, "error[contract.ensures]: 'result >= 2 * n' in f does not hold when result = 1, n = 1");
    // True, but it does not follow from the same about sum(n - 1).
    left_to_run_time(kSumSpec + for_n("ensures result != 50;"), calls_sum, "the contract of 'sum' does not say enough about its result");
    const string twice = "func twice(n: long) -> long { if (n <= 0) return 0; return twice(n - 1) + 2; } ";
    proved(for_n("ensures result == 2 * n; ensures result % 2 == 0;"), twice + "func f(n: long) -> long { return twice(n); }");
    // It starts at another number, and there are two calls.
    proved(kSumSpec + "spec func f(n: long) -> long { requires n >= 0 && n < 1000; ensures result == n + 1; }", kSum + "func f(n: long) -> long { return sum(n + 1) - sum(n); }");
    // That it is not 0 follows from the same about the recursive calls only if it is not negative either.
    proved("spec func f(n: int) -> int { requires n <= 20; }", kFib + "func f(n: int) -> int { return 100 / fib(n); }");
    found("spec func f(n: int) -> int { requires n <= 20; }", kFib + "func f(n: int) -> int { return 100 / (fib(n) - 8); }", "division.unproved");
}

TEST(RecursionTest, FunctionsThatCallEachOther) {
    const string code = "func even(n: long) -> long { if (n == 0) return 1; return odd(n - 1); } func odd(n: long) -> long { if (n == 0) return 0; return even(n - 1); } "
                        "func f(n: long) -> long { return even(n); }";
    const string spec = "spec func even(n: long) -> long { requires n >= 0; } spec func odd(n: long) -> long { requires n >= 0; } ";
    proved(spec + for_n("ensures result == 1 - n % 2;"), code);
    found(spec + for_n("ensures result == n % 2;"), code, "error[contract.ensures]: 'result == n % 2' in f does not hold when result = 1, n = 0");
    left_to_run_time(for_n("ensures result == 1 - n % 2;"), code, "the contract of 'even'"); // even(-1) never ends
}

// What holds if a call returns says nothing if it does not.
TEST(RecursionTest, OnlyFunctionsThatEnd) {
    const string spec = "spec func f(n: long) -> long { requires n >= 1; ensures result == 1; }";
    left_to_run_time(spec, "func c(n: long) -> long { if (n == 1) return 1; if (n % 2 == 0) return c(n / 2); return c(3 * n + 1); } func f(n: long) -> long { return c(n); }",
                     "the contract of 'c' does not say enough");
    left_to_run_time(spec, "func c(n: long) -> long { if (n == 7) return 1; return c(n + 1); } func f(n: long) -> long { return c(5); }", "the contract of 'c'");
}

// The result has to depend on nothing but the arguments.
TEST(RecursionTest, OnlyCalculations) {
    const string counts = "class C { var k: long; constructor() { this.k = 0; } } ", count_spec = "spec class C { var k: long; } ";
    left_to_run_time(count_spec + "spec func p(c: C, n: long) -> long { writes C.k; } spec func f(c: C) -> long { writes C.k; ensures result == 0; }",
                     counts + "func p(c: C, n: long) -> long { if (n <= 0) return 0; c.k = c.k + 1; return p(c, n - 1); } func f(c: C) -> long { return p(c, 9); }",
                     "the contract of 'p'");
    left_to_run_time(count_spec + "spec func f(c: C) -> long { ensures result == 0; }",
                     counts + "func p(c: C, n: long) -> long { if (n <= 0) return 0; return p(c, n - 1); } func f(c: C) -> long { return p(c, 9); }", "the contract of 'p'");
    left_to_run_time("spec func f() -> long { ensures result == 0; }",
                     "import \"stdlib.h\"; func p(n: long) -> long { if (n <= 0) return 0; if (rand() == 1) return 1; return p(n - 1); } func f() -> long { return p(9); }", "the contract of 'p'");
}

TEST(RecursionTest, IntegersMayWrapAround) {
    const string spec = "spec func f(n: long) -> long { requires n >= 0; ensures result >= 0; }", code = kSum + "func f(n: long) -> long { return sum(n); }";
    found(spec, code, "warning[overflow.unproved]: 'n + sum(n - 1)' in sum may not fit in long");
    found("spec func f() -> int { ensures result > 2; }", "func p(n: int) -> int { if (n <= 0) return 2147483647; return p(n - 1) + n; } func f() -> int { return p(1); }",
          "'p(n - 1) + n' in p does not fit in int when n = 1");
}

// A function with a contract can be used as a lemma.
TEST(RecursionTest, Lemmas) {
    const string spec = kSumSpec + "spec func add(n: long, a: long) -> long { requires n >= 0 && n <= 1000 && a >= 0 && a <= 1000000 - 1000 * n; } "
                        "spec func add_is_sum(n: long, a: long) -> int { requires n >= 0 && n <= 1000 && a >= 0 && a <= 1000000 - 1000 * n; ensures add(n, a) == a + sum(n); } " +
                        for_n("ensures result == sum(n);");
    const string code = kSum + "func add(n: long, a: long) -> long { if (n <= 0) return a; return add(n - 1, a + n); } "
                        "func add_is_sum(n: long, a: long) -> int { if (n <= 0) return 0; return add_is_sum(n - 1, a + n); } ";
    left_to_run_time(spec, code + "func f(n: long) -> long { return add(n, 0); }", "the contract of 'add'");
    proved(spec, code + "func f(n: long) -> long { add_is_sum(n, 0); return add(n, 0); }");
}

// A contract that is not proved is only checked for calls that happen. `f` is the
// same as `s`, but never calls it.
TEST(RecursionTest, ContractsThatAreNotProvedSayNothingAboutOtherCalls) {
    const string spec = "spec func s(n: long) -> long { ensures n < 5 || result >= 5; } spec func f(n: long) -> long { ensures result == s(n); } "
                        "spec func g(n: long) -> long { requires n >= 5; ensures result >= 5; }";
    const string code = "func s(n: long) -> long { if (n <= 0) return 3; return s(n - 1); } func f(n: long) -> long { if (n <= 0) return 3; return f(n - 1); } "
                        "func g(n: long) -> long { return f(n); }";
    left_to_run_time(spec, code, "'result >= 5' in g will be checked");
}

// Random functions: what is proved holds for all arguments, and what is reported
// as wrong does not.
TEST(RecursionTest, AgreesWithRunningIt) {
    std::mt19937 random(191);
    auto pick = [&](int low, int high) { return low + (int)(random() % (unsigned)(high - low + 1)); };
    auto text = [](long long n) { return n < 0 ? "(0 - " + to_string(-n) + ")" : to_string(n); };
    struct Function {
        bool narrow;
        int base, a, b, step, times, c, d;
        long long fit(long long n) const { return narrow ? (int)n : n; }
        // Sets `wraps` if a number does not fit.
        long long run(long long n, bool &wraps) const {
            unsigned long long now = 0;
            // From the last call to the first one.
            long long last = n;
            while (last > base) last -= step;
            now = fit((long long)((unsigned long long)a * last + b));
            for (long long i = last + step; i <= n; i += step) {
                const __int128 exact = (__int128)(long long)now * times + (__int128)c * i + d;
                now = fit((long long)(now * times + (unsigned long long)c * i + d));
                wraps = wraps || exact != (long long)now;
            }
            return (long long)now;
        }
    };
    int proofs = 0, limited = 0, violations = 0;
    for (int round = 0; round < 250; ++round) {
        Function f[2];
        for (auto &one : f) one = {pick(0, 2) == 0, pick(-1, 3), pick(0, 1), pick(-2, 3), pick(1, 2), pick(0, 5) ? 1 : pick(-2, 3), pick(0, 1) * pick(-1, 2), pick(-2, 3)};
        if (pick(0, 2)) { f[1] = f[0]; if (pick(0, 1)) f[1].base++; }
        string code;
        for (int i : {0, 1}) {
            const string type = f[i].narrow ? "int" : "long", name = i ? "q" : "p";
            code += "func " + name + "(n: long) -> " + type + " { if (n <= " + text(f[i].base) + ") return " + text(f[i].a) + " * n + " + text(f[i].b) + "; return " + name +
                    "(n - " + text(f[i].step) + ") * " + text(f[i].times) + " + " + text(f[i].c) + " * n + " + text(f[i].d) + "; }\n";
        }
        code += "func h(n: long) -> long { return p(n); }";
        const int low = pick(-2, 4), high = pick(0, 3) ? pick(5, 300) : 100000;
        // Claims that are right for a few numbers.
        bool unused = false;
        const long long x = f[0].run(low + 3, unused), slope = f[0].run(low + 4, unused) - x;
        const int kind = pick(0, 4);
        const string line = text(slope) + " * n + " + text(x - slope * (low + 3));
        const string clause = kind == 0 ? "result == " + line : kind == 1 ? "result >= " + line : kind == 2 ? "result >= " + text(x - 3 * std::abs(slope)) :
                              kind == 3 ? "result % 2 == " + text(x % 2) : "result == q(n)";
        auto holds = [&](long long n, bool &wraps) {
            const long long r = f[0].run(n, wraps), y = slope * n + (x - slope * (low + 3));
            return kind == 0 ? r == y : kind == 1 ? r >= y : kind == 2 ? r >= x - 3 * std::abs(slope) : kind == 3 ? r % 2 == x % 2 : r == f[1].run(n, wraps);
        };
        bool all = true, without_limits = true; // for numbers that do not fit, nothing matters for the second one
        auto check = [&](long long n) {
            bool wraps = false;
            const bool right = holds(n, wraps);
            all = all && right;
            without_limits = without_limits && (right || wraps);
        };
        for (long long n = low; n <= std::min(high, 300); ++n) check(n);
        check(high);
        const string spec = "spec func h(n: long) -> long { requires n >= " + text(low) + " && n <= " + to_string(high) + "; ensures " + clause + "; }";
        const string result = verify(spec, code);
        ASSERT_EQ(result.find("error[parse"), string::npos) << result;
        if (result.empty()) { proofs++; EXPECT_TRUE(all) << spec << "\n" << code; }
        else if (!contains(result, "error[") && !contains(result, "unproved]: '" + clause)) { limited++; EXPECT_TRUE(without_limits) << spec << "\n" << code << result; }
        if (contains(result, "error[contract.ensures]")) { violations++; EXPECT_FALSE(all) << spec << "\n" << code << result; }
    }
    EXPECT_GT(proofs, 5);
    EXPECT_GT(limited, 20); // if no integer wraps around
    EXPECT_GT(violations, 20);
}

// ===== Calls in contracts =====
//
// While a clause is evaluated, nothing checks the contracts of what it calls.

namespace {
const string kThree = "(n: int) -> double { return 3.0; } ";
const string kUser = "func g(n: int) -> int { if (f(n) >= 5.0) return 1; return 0; } ", kUserSpec = "spec func g(n: int) -> int { ensures result == 1; } ";
// The clauses that are not proved, by their text and unit.
std::set<string> open_clauses(const string &result) {
    std::set<string> out;
    std::istringstream lines(result);
    for (string line; std::getline(lines, line);) {
        const size_t start = line.find("]: '"), end = line.find(" will be checked");
        if (start != string::npos && end != string::npos && end > start) out.insert(line.substr(start + 3, end - start - 3));
    }
    return out;
}
} // namespace

TEST(CallsInContractsTest, OnlyWhatIsProvedIsUsed) {
    const string spec = "spec func s(n: int) -> double { ensures result >= 5.0; } spec func f(n: int) -> double { ensures result == s(n); } " + kUserSpec;
    const string code = "func s" + kThree + "func f" + kThree + kUser;
    left_to_run_time(spec, code, "'result == 1' in g will be checked");
    EXPECT_NE(run(spec, code + "func main() -> int { return g(1); }"), 0);
    EXPECT_EQ(run_bytecode(spec, code + "func main() -> int { g(1); return 9; }"), 1);
    // The same if the contract of `s` is proved, where nothing else changes.
    const string right = "func s(n: int) -> double { return 6.0; } func f(n: int) -> double { return 6.0; } " + kUser;
    EXPECT_EQ(open_clauses(verify(spec, right)), std::set<string>{"'result == s(n)' in f"});
    EXPECT_EQ(run_bytecode(spec, right + "func main() -> int { g(1); return 9; }"), 9);
    // A call in the code is checked.
    EXPECT_EQ(open_clauses(verify("spec func f(n: int) -> double { ensures result >= 5.0; } " + kUserSpec, "func f" + kThree + kUser)),
              std::set<string>{"'result >= 5' in f"});
}

// What is proved about `s` needs the contract of `t`, which is not.
TEST(CallsInContractsTest, WhatTheyCall) {
    const string spec = "spec func t(n: int) -> double { ensures result >= 5.0; } spec func s(n: int) -> double { ensures result >= 5.0; } "
                        "spec func f(n: int) -> double { ensures result == s(n); } " + kUserSpec;
    EXPECT_EQ(open_clauses(verify(spec, "func t" + kThree + "func s(n: int) -> double { return t(n); } func f" + kThree + kUser)),
              (std::set<string>{"'result >= 5' in t", "'result == s(n)' in f", "'result == 1' in g"}));
}

TEST(CallsInContractsTest, InRequiresAndOld) {
    const string s = "spec func s(n: int) -> double { ensures result >= 5.0; } ";
    left_to_run_time(s + "spec func g(n: int, x: double) -> int { requires s(n) == x; ensures result == 1; }",
                     "func s" + kThree + "func g(n: int, x: double) -> int { if (x >= 5.0) return 1; return 0; }", "'result == 1' in g");
    const string methods = "class C { var k: int; constructor() { this.k = 0; } } impl C { func s() -> double { return 3.0; } func f() -> double { return 3.0; } } "
                           "func g(c: C) -> int { if (c.f() >= 5.0) return 1; return 0; }";
    left_to_run_time("spec class C { var k: int; func s() -> double { ensures result >= 5.0; } func f() -> double { ensures result == old(this.s()); } } "
                     "spec func g(c: C) -> int { ensures result == 1; }", methods, "'result == 1' in g");
    left_to_run_time("spec trait T { func s() -> double { ensures result >= 5.0; } func f() -> double { ensures result == this.s(); } } spec class C { var k: int; } "
                     "spec func g(c: any T) -> int { ensures result == 1; }",
                     "trait T { func s() -> double; func f() -> double; } class C { var k: int; constructor() { this.k = 0; } } "
                     "impl T for C { func s() -> double { return 3.0; } func f() -> double { return 3.0; } } func g(c: any T) -> int { if (c.f() >= 5.0) return 1; return 0; }",
                     "'result == 1' in g");
}

// Nothing checks the `requires` of `s` either.
TEST(CallsInContractsTest, RequiresThatDoNotHold) {
    const string spec = "spec func s(n: int, x: double) -> double { requires x >= 0.0; ensures result >= 5.0; } "
                        "spec func f(n: int, x: double) -> double { ensures result == s(n, x); } spec func g(n: int, x: double) -> int { ensures result == 1; }";
    const string two = "(n: int, x: double) -> double { if (x >= 0.0) return 6.0; return 3.0; } ";
    EXPECT_TRUE(open_clauses(verify(spec, "func s" + two + "func f" + two + "func g(n: int, x: double) -> int { if (f(n, x) >= 5.0) return 1; return 0; }"))
                    .count("'result == 1' in g"));
}

// The same contracts and code, where other names change the order.
TEST(CallsInContractsTest, TheOrderDoesNotMatter) {
    auto named = [](string text, const string &names) {
        for (char &c : text) if (c >= 'A' && c <= 'D') c = names[c - 'A'];
        return text;
    };
    const vector<std::array<string, 2>> programs = {
        {"spec func A(n: int) -> double { ensures result >= 5.0; } spec func B(n: int) -> double { ensures result == A(n); } spec func D(n: int) -> int { ensures result == 1; }",
         "func A(n: int) -> double { return 6.0; } func B(n: int) -> double { return 6.0; } func D(n: int) -> int { if (B(n) >= 5.0) return 1; return 0; }"},
        // Each contract is only right because of the other one.
        {"spec func A(n: int) -> double { ensures result >= 5.0 || B(n) < 5.0; } spec func B(n: int) -> double { ensures result >= 5.0 || A(n) < 5.0; } "
         "spec func C(n: int) -> double { ensures result == A(n); } spec func D(n: int) -> int { ensures result == 1; }",
         "func A(n: int) -> double { return 6.0; } func B(n: int) -> double { return 3.0; } func C(n: int) -> double { return 6.0; } "
         "func D(n: int) -> int { if (C(n) >= 5.0) return 1; return 0; }"},
        {"spec func A(n: int) -> double { ensures A(n + 1) >= 5.0; ensures result < 5.0; }", "func A(n: int) -> double { return 3.0; }"}};
    for (auto &program : programs) {
        std::set<string> first;
        for (string names : {"pqrs", "srqp", "qspr", "rpsq"}) {
            auto open = open_clauses(verify(named(program[0], names), named(program[1], names)));
            std::set<string> same;
            for (string text : open)  {
                for (size_t i = 0; i < text.size(); ++i) {
                    const size_t at = names.find(text[i]);
                    const bool whole = (i == 0 || !isalpha((unsigned char)text[i - 1])) && (i + 1 == text.size() || !isalpha((unsigned char)text[i + 1]));
                    if (at != string::npos && whole) text[i] = (char)('A' + at);
                }
                same.insert(text);
            }
            if (names == "pqrs") first = same;
            EXPECT_EQ(same, first) << names << "\n" << program[0];
        }
        EXPECT_EQ(first.count("'result == 1' in D"), 0u + (program[0].find("B(n) < 5.0") != string::npos));
    }
}

// Random functions that call each other, also in their contracts. A clause that
// is not reported as open holds whenever the program gets there.
TEST(CallsInContractsTest, AgreesWithRunningThem) {
    std::mt19937 random(292);
    auto pick = [&](int low, int high) { return low + (int)(random() % (unsigned)(high - low + 1)); };
    struct Term { int callee, value; }; // a constant, or the result for n + value
    struct Clause { int kind, callee, shift, value; };
    struct Function { int cut; Term low, high; vector<Clause> requires_, ensures; };
    const int kCount = 4;
    int proofs = 0, with_calls = 0, open_ones = 0;
    for (int round = 0; round < 300; ++round) {
        vector<Function> all(kCount);
        // The code only calls functions with a higher number. Contracts call any.
        auto term = [&](int from) { return from + 1 < kCount && pick(0, 2) == 0 ? Term{pick(from + 1, kCount - 1), pick(-1, 1)} : Term{-1, pick(1, 4)}; };
        for (int i = 0; i < kCount; ++i) {
            auto &f = all[i];
            f.cut = pick(-3, 3); f.low = term(i); f.high = pick(0, 2) ? f.low : term(i);
            if (i + 1 < kCount && pick(0, 3) == 0) f.requires_.push_back({4, pick(i + 1, kCount - 1), 0, pick(1, 3)});
            for (int k = pick(1, 2); k > 0; --k) f.ensures.push_back({pick(0, 3), pick(0, kCount - 1), pick(0, 3) ? 0 : pick(-1, 1), pick(1, 4)});
        }
        vector<string> names;
        auto call = [&](int callee, int shift) { return names[callee] + "(n" + (shift < 0 ? " - 1)" : shift > 0 ? " + 1)" : ")"); };
        auto shown = [&](const Clause &c, const string &end) {
            const string value = to_string(c.value) + end, other = call(c.callee, c.shift);
            return c.kind == 0 ? "result >= " + value : c.kind == 1 ? "result == " + other : c.kind == 2 ? other + " >= " + value + " || result == 1" + end :
                   c.kind == 3 ? "result >= " + other : other + " >= " + value;
        };
        struct Stop { int function, clause; };
        // `checks`: outside of a clause
        std::function<int(int, int, bool)> value;
        auto holds = [&](const Clause &c, int n, int result) {
            const int other = c.kind ? value(c.callee, n + c.shift, false) : 0;
            return c.kind == 0 ? result >= c.value : c.kind == 1 ? result == other : c.kind == 2 ? other >= c.value || result == 1 : c.kind == 3 ? result >= other : other >= c.value;
        };
        value = [&](int i, int n, bool checks) {
            auto &f = all[i];
            if (checks) for (auto &c : f.requires_) if (!holds(c, n, 0)) throw Stop{i, -1};
            const Term &t = n < f.cut ? f.low : f.high;
            const int result = t.callee < 0 ? t.value : value(t.callee, n + t.value, checks);
            if (checks) for (size_t k = 0; k < f.ensures.size(); ++k) if (!holds(f.ensures[k], n, result)) throw Stop{i, (int)k};
            return result;
        };
        std::set<std::pair<int, int>> reported;
        bool skipped = false;
        for (const char *order : {"pqrs", "srqp"}) {
            names.clear();
            for (const char *c = order; *c; ++c) names.push_back(string(1, *c));
            string spec, code;
            for (int i = 0; i < kCount; ++i) {
                auto &f = all[i];
                auto written = [&](const Term &t) { return t.callee < 0 ? to_string(t.value) + ".0" : call(t.callee, t.value); };
                spec += "spec func " + names[i] + "(n: long) -> double { ";
                for (auto &c : f.requires_) spec += "requires " + shown(c, ".0") + "; ";
                for (auto &c : f.ensures) spec += "ensures " + shown(c, ".0") + "; ";
                spec += "}\n";
                code += "func " + names[i] + "(n: long) -> double { if (n < " + to_string(f.cut) + ") return " + written(f.low) + "; return " + written(f.high) + "; }\n";
            }
            const string result = verify(spec, code);
            ASSERT_EQ(result.find("error["), string::npos) << spec << code << result;
            // It can be too complex. Or there are more clauses than the message about an overflow shows.
            const bool unclear = contains(result, "too complex") || contains(result, " more will be checked");
            if (order[0] == 'p') skipped = unclear;
            EXPECT_EQ(unclear, skipped) << spec << code << result;
            if (unclear) continue;
            auto is_open = [&](const Clause &c, int i) {
                const string text = "'" + shown(c, "") + "' ";
                return contains(result, text + "in " + names[i]) || contains(result, text + "of " + names[i]);
            };
            std::set<std::pair<int, int>> found_open;
            for (int i = 0; i < kCount; ++i) {
                for (size_t k = 0; k < all[i].ensures.size(); ++k) {
                    const bool left = is_open(all[i].ensures[k], i);
                    if (left) { found_open.insert({i, (int)k}); open_ones++; }
                    else { proofs++; with_calls += all[i].ensures[k].kind > 0; }
                }
                for (auto &c : all[i].requires_) if (is_open(c, i)) found_open.insert({i, -1});
            }
            for (int i = 0; i < kCount; ++i)
                for (int n = -8; n <= 8; ++n) {
                    bool starts = true;
                    for (auto &c : all[i].requires_) starts = starts && holds(c, n, 0);
                    if (!starts) continue; // whoever calls it is to blame
                    try { value(i, n, true); } catch (const Stop &stop) {
                        EXPECT_TRUE(found_open.count({stop.function, stop.clause})) << names[i] << "(" << n << ") stops at clause " << stop.clause << " of " << names[stop.function]
                                                                                  << "\n" << spec << code << result;
                    }
                }
            if (order[0] == 'p') reported = found_open;
            EXPECT_EQ(found_open, reported) << spec << code << result;
        }
    }
    RecordProperty("with_calls", with_calls); RecordProperty("proofs", proofs); RecordProperty("open", open_ones);
    EXPECT_GT(with_calls, 50);
    EXPECT_GT(proofs, 200);
    EXPECT_GT(open_ones, 200);
}

TEST(OverflowTest, LimitsOfInt) {
    may_wrap(inc(""), kInc, "2:34: warning[overflow.range]: 'n + 1' in f does not fit in int when n = 2147483647, so 'result > n' of f will be checked when the program runs");
    may_wrap(inc("requires n <= 2147483647;"), kInc, "when n = 2147483647");
    fits(inc("requires n < 2147483647;"), kInc);
    fits(inc("requires n != 2147483647;"), kInc);
    may_wrap(dec(""), kDec, "'n - 1' in f does not fit in int when n = -2147483648");
    may_wrap(dec("requires n >= -2147483648;"), kDec, "when n = -2147483648");
    fits(dec("requires n > -2147483648;"), kDec);
    // In an assignment, an argument, a field and a smaller type.
    may_wrap(inc(""), "func f(n: int) -> int { let m: int = n + 1; return m; }", "2:40: warning[overflow.range]: 'n + 1' in f");
    may_wrap("spec func g(k: int) -> int { requires k > 5; } spec func f(n: int) -> int { requires n > 5; }",
             "func g(k: int) -> int { return 0; } func f(n: int) -> int { return g(n * 2); }", "'n * 2' in f does not fit in int when n = 1073741824, so 'k > 5' of g");
    may_wrap("spec func f(n: int) -> char { requires n > 0; ensures result > 0; }", "func f(n: int) -> char { return n; }", "'n' in f does not fit in char when n = 128");
    fits("spec func f(n: int) -> char { requires n > 0; requires n < 128; ensures result > 0; }", "func f(n: int) -> char { return n; }");
    may_wrap("spec func f(n: long) -> int { ensures result == n; }", "func f(n: long) -> int { return n; }", "'n' in f does not fit in int when n = 2147483648");
}

TEST(OverflowTest, LimitsOfLong) {
    may_wrap(inc("", "long"), kIncLong, "'n + 1' in f does not fit in long when n = 9223372036854775807");
    may_wrap(inc("requires n <= 9223372036854775807;", "long"), kIncLong, "when n = 9223372036854775807");
    fits(inc("requires n < 9223372036854775807;", "long"), kIncLong);
    may_wrap(dec("", "long"), kDecLong, "'n - 1' in f does not fit in long when n = -9223372036854775808");
    fits(dec("requires n >= -9223372036854775807;", "long"), kDecLong);
    fits(dec("requires n > -9223372036854775807 - 1;", "long"), kDecLong);
    // A sum of two int values always fits in a long, also in the middle of a calculation.
    fits("spec func f(n: int) -> long { ensures result > n; }", "func f(n: int) -> long { return n + 1; }");
    fits("spec func f(n: int) -> int { ensures result == n; }", "func f(n: int) -> int { return n * 2 - n; }");
    fits("spec func f(n: int) -> long { ensures result > n; }", "func f(n: int) -> long { var m = n; m = m + 1; return m; }");
    fits("spec func f(a: int, b: int) -> int { requires a <= b; ensures a <= result && result <= b; }", "func f(a: int, b: int) -> int { return (a + b) / 2; }");
    may_wrap("spec func f(a: long, b: long) -> long { requires b > 0; ensures result > a; }", "func f(a: long, b: long) -> long { return a + b; }", "'a + b' in f ");
    fits("spec func f(a: long, b: long) -> long { requires a < b; ensures result <= b; }", "func f(a: long, b: long) -> long { return a + 1; }");
}

// Paths that are impossible for numbers without a limit are not left out.
TEST(OverflowTest, PathsThatNeedAnOverflow) {
    may_wrap("spec func f(a: long) -> int { requires a > 0; requires a + 1 < a; ensures result == 3; }", "func f(a: long) -> int { return 1; }", "'a + 1' in f ");
    may_wrap("spec func g(k: int) -> int { requires k > 0; }",
             "func g(k: int) -> int { return 0; } func f(n: int) -> int { let m: int = n + 1; if (m <= n) { g(0); } return 0; }", "'n + 1' in f ");
    // Large constants are numbers like any other.
    found("spec func f(a: long, b: long) -> long { ensures result > b; }",
          "func f(a: long, b: long) -> long { var y: long = 4611686018427387903; while (a < y) { a = a + 1; y = b; } return b; }", "error[contract.ensures]");
}

// #295: what a narrower type keeps of a number is not the number. One that is known is an error.
TEST(OverflowTest, KnownNumbersThatDoNotFit) {
    for (const string body : {"return 5000000000;", "let x: int = 5000000000; return x;", "let a = [1]; a.push(5000000000); return a[1];"})
        found("spec func f() -> int { ensures result == 5000000000; }", "func f() -> int { " + body + " }", "error[integer.range]: 5000000000 cannot be used as ");
    for (const string body : {"let x = 5000000000; return x;", "let x = 5000000000; let y: int = x; return y;", "let x = 5000000000; let a = [1]; a.push(x); return a[1];"})
        may_wrap("spec func f() -> int { ensures result == 5000000000; }", "func f() -> int { " + body + " }", "warning[overflow.range]: 'x' in f does not fit in int");
    // In a clause, it is only compared.
    fits("spec func f(n: int) -> int { requires n < 5000000000; ensures result != 5000000000; }", "func f(n: int) -> int { return n; }");
}

// A calculation in a clause can wrap around as well.
TEST(OverflowTest, CalculationsInClauses) {
    may_wrap("spec func f(n: long) -> int { ensures n + 1 > n; }", "func f(n: long) -> int { return 0; }", "'n + 1' in f does not fit in long when n = 9223372036854775807");
    fits("spec func f(n: int) -> int { ensures n + 1 > n; }", "func f(n: int) -> int { return 0; }");
}

TEST(OverflowTest, OnlyWhatTheClauseDependsOn) {
    fits("spec func f(n: int) -> int { ensures result == 5; }", "func f(n: int) -> int { let m: int = n + 1; return 5; }");
    fits("spec func f(n: int) -> int { ensures result <= 9; }", "func f(n: int) -> int { let m: int = n + 1; if (m > 9) return 9; return m; }");
    may_wrap("spec func f(n: int, k: int) -> int { ensures result > n; }", "func f(n: int, k: int) -> int { let m: int = k * 2; let r: int = n + 3; return r; }", "'n + 3' in f");
    // The path depends on it, not the result.
    may_wrap("spec func f(n: int) -> int { requires n > 0; ensures result == 1; }",
             "func f(n: int) -> int { let m: int = n + 1; if (m > 0) return 1; return 0; }", "'n + 1' in f does not fit in int when n = 2147483647");
    // Without a contract, nothing depends on it.
    fits("", kInc);
}

TEST(OverflowTest, Loops) {
    const string twice = "spec func f(n: int) -> int { requires n >= 0; ensures result == 2 * n; }";
    may_wrap(twice, counting("i = i + 1; s = s + 2;"), "'s + 2' in f may not fit in int, because the loop at ");
    fits("spec func f(n: int) -> int { requires n >= 0; requires n <= 1073741823; ensures result == 2 * n; }", counting("i = i + 1; s = s + 2;"));
    may_wrap("spec func f(n: int) -> int { requires n >= 0; requires n <= 1073741824; ensures result == 2 * n; }", counting("i = i + 1; s = s + 2;"), "warning[overflow.unproved]");
    fits("spec func f(n: int) -> int { requires n >= 0; ensures result == n; }", counting("i = i + 1; s = s + 2;", "return i;"));
    fits("spec func f(n: long) -> long { requires n >= 0; ensures result == n; }",
         "func f(n: long) -> long { var i: long = 0; while (i < n) { i = i + 1; } return i; }");
}

TEST(OverflowTest, UnknownValuesAndCalls) {
    may_wrap("import \"stdlib.h\"; " + inc(""), "func f(n: int) -> int { var k: int = atoi(\"1\"); if (k < n) k = n; return k + 1; }", "'k + 1' in f ");
    // It is in the code that is called, and one caller rules it out.
    const string add = "func add(k: int) -> int { return k + 1; } ";
    may_wrap(inc(""), add + "func f(n: int) -> int { return add(n); }", "'k + 1' in add does not fit in int when k = 2147483647, so 'result > n' of f");
    fits(inc("requires n < 100;"), add + "func f(n: int) -> int { return add(n); }");
    // Methods, and the fields that an invariant is about.
    const string spec = "spec class C { invariant this.n >= 0; func up(k: int) { requires k > 0; } }";
    const string type = "class C { var n: int; constructor() { this.n = 0; } }\n";
    may_wrap(spec, type + "impl C { func up(k: int) { this.n = this.n + k; } }", "'this.n + k' in C.up does not fit in int when this.n = ");
    fits(spec, type + "impl C { func up(k: int) { if (this.n < 1000 && k < 1000) this.n = this.n + k; } }");
}

TEST(OverflowTest, TheProgramStillChecks) {
    const string code = "func f(n: int) -> int { return n + 1; } func main() { return f(";
    EXPECT_NE(run(inc(""), code + "2147483647) < 0; }"), 0);
    EXPECT_EQ(run(inc(""), code + "2147483646) - 2147483640; }"), 7);
    EXPECT_EQ(run_bytecode(inc(""), code + "2147483647) < 0; }"), 1);
    EXPECT_EQ(run_bytecode(inc(""), code + "2147483646) - 2147483640; }"), 7);
    EXPECT_NE(run(inc("", "long"), "func f(n: long) -> long { return n + 1; } func main() { f(9223372036854775807); return 0; }"), 0);
}

TEST(OverflowTest, Severity) {
    Project project(inc(""), kInc + " func main() { return 0; }");
    std::filesystem::create_directories(project.dir / ".dorothy");
    for (string severity : {"off", "error"}) {
        std::ofstream(project.dir / ".dorothy" / "settings.json") << "{\"verify\": {\"rules\": {\"overflow.range\": \"" + severity + "\"}}}";
        SnippetParser parser;
        string error;
        try { parser.parse_file(project.main()); } catch (const std::exception &e) { error = e.what(); }
        EXPECT_EQ(contains(error, "error[overflow.range]: 'n + 1' in f does not fit in int"), severity == "error") << error;
        EXPECT_TRUE(parser.getWarnings().empty());
        if (severity == "off") { EXPECT_TRUE(g_contracts.active); }
    }
}

// ===== Strict Contracts =====

namespace {
// The findings of `dorothy check` for a project with these files besides s.spec.dorothy.
// The program needs no example.
Checked check_strict(const string &spec, const string &code, bool option, const map<string, string> &files = {}) {
    Project project(spec, code);
    for (auto &file : files) {
        std::filesystem::create_directories((project.dir / file.first).parent_path());
        std::ofstream(project.dir / file.first) << file.second;
    }
    CheckOptions options;
    options.strict = option;
    options.build = [](const string &, const string &) { return false; };
    std::ostringstream out, err;
    int status = run_check(project.main(), options, out, err);
    return {status, out.str(), err.str()};
}
const string kSettings = ".dorothy/settings.json", kStrict = "{\"verify\": {\"strict\": true}}";
const string kUnknownSpec = "spec func f(a: int[]) -> int { ensures result > 0; }";
const string kUnknown = "func f(a: int[]) -> int { if (a.length == 0) return 1; return a[0]; } func main() { return 0; }";
} // namespace

TEST(StrictTest, AnUnprovedContractIsAnError) {
    auto normal = check_strict(kUnknownSpec, kUnknown, false);
    EXPECT_EQ(normal.code, 0) << normal.out;
    EXPECT_TRUE(contains(normal.out, "warning[contract.unproved]: 'result > 0' in f")) << normal.out;
    for (bool option : {true, false}) {
        auto strict = check_strict(kUnknownSpec, kUnknown, option, {{kSettings, option ? "{}" : kStrict}});
        EXPECT_EQ(strict.code, 1);
        EXPECT_TRUE(contains(strict.out, "error[contract.unproved]: 'result > 0' in f")) << strict.out;
        EXPECT_FALSE(contains(strict.out, "warning[")) << strict.out;
    }
    auto off = check_strict(kUnknownSpec, kUnknown, false, {{kSettings, "{\"verify\": {\"strict\": false}}"}});
    EXPECT_EQ(off.out, normal.out);
    auto wrong = check_strict(kUnknownSpec, kUnknown, false, {{kSettings, "{\"verify\": {\"strict\": \"yes\"}}"}});
    EXPECT_TRUE(contains(wrong.out, "error[settings.value]: 'verify.strict' must be true or false, not a string")) << wrong.out;
}

TEST(StrictTest, AProvedProgramPasses) {
    auto result = check_strict(kAccount, kWithdraw + "func main() { let a: Account = Account(100); a.withdraw(30); return a.balance; }", true);
    EXPECT_EQ(result.code, 0) << result.out;
    EXPECT_EQ(result.out, "");
}

TEST(StrictTest, AViolationKeepsItsCode) {
    auto result = check_strict(kUnknownSpec + "spec func g() -> int { ensures result == 1; }",
                               kUnknown + "func g() -> int { return 2; }", true);
    EXPECT_TRUE(contains(result.out, "error[contract.ensures]: 'result == 1' in g does not hold")) << result.out;
    EXPECT_TRUE(contains(result.out, "error[contract.unproved]: 'result > 0' in f")) << result.out;
}

TEST(StrictTest, Overflow) {
    for (string rule : {"", "off", "warning"}) {
        string rules = rule.empty() ? "{}" : "{\"verify\": {\"rules\": {\"overflow.range\": \"" + rule + "\"}}}";
        auto result = check_strict(inc(""), kInc + " func main() { return 0; }", true, {{kSettings, rules}});
        EXPECT_EQ(result.code, 1);
        EXPECT_TRUE(contains(result.out, "error[overflow.range]: 'n + 1' in f does not fit in int")) << rule << result.out;
    }
    auto fits = check_strict(inc("requires n < 2147483647;"), kInc + " func main() { return 0; }", true);
    EXPECT_EQ(fits.code, 0) << fits.out;
}

TEST(StrictTest, OtherRulesStayTheSame) {
    auto result = check_strict("spec func f(a: int[], n: int) -> int { }", "func f(a: int[], n: int) -> int { return a[n] / a[0]; } func main() { return 0; }", true);
    EXPECT_EQ(result.code, 0) << result.out;
    EXPECT_TRUE(contains(result.out, "warning[array.bounds]")) << result.out;
    auto endless = check_strict("spec func f(n: int) -> int { ensures result == 0; }",
                                "func f(n: int) -> int { while (n != 0) { n = n - 2; } return 0; } func main() { return 0; }", true);
    EXPECT_EQ(endless.code, 0) << endless.out;
    EXPECT_TRUE(contains(endless.out, "warning[termination.unproved]")) << endless.out;
}

// Files with settings of their own follow those, and the exception is shown.
TEST(StrictTest, LibrariesWithTheirOwnSettings) {
    const string import = "import \"lib/l.dorothy\";\n";
    const string wraps = "spec func g(n: int) -> int { ensures result > n; }";
    map<string, string> files{{"lib/l.dorothy", "import \"l.spec.dorothy\";\n" + kUnknown.substr(0, kUnknown.find(" func main")) + "\nfunc g(n: int) -> int { return n + 1; }"},
                              {"lib/l.spec.dorothy", kUnknownSpec + wraps},
                              {"lib/.dorothy/settings.json", "{\"verify\": {\"rules\": {\"overflow.range\": \"off\"}}}"}};
    const string code = import + "func main() { return 0; }";
    auto normal = check_strict("", code, false, files);
    EXPECT_FALSE(contains(normal.out, "overflow.range")) << normal.out;
    auto result = check_strict("", code, true, files);
    EXPECT_EQ(result.code, 0) << result.out;
    EXPECT_TRUE(contains(result.out, "warning[contract.unproved]: 'result > 0' in f")) << result.out;
    EXPECT_TRUE(contains(result.out, "warning[overflow.range]: 'n + 1' in g")) << result.out;
    EXPECT_TRUE(contains(result.out, "lib/.dorothy/settings.json does not set 'verify.strict'")) << result.out;
    files["lib/.dorothy/settings.json"] = kStrict;
    EXPECT_EQ(check_strict("", code, false, files).code, 1); // whoever uses it
    files.erase("lib/.dorothy/settings.json");
    files[kSettings] = "{}";
    EXPECT_EQ(check_strict("", code, true, files).code, 1); // part of the project
}

// These are checked when the program runs without a warning in the normal mode.
TEST(StrictTest, ChecksThatNormallyGiveNoWarning) {
    const string spec = "spec func main(n: int) { requires n > 0; }", code = "func main(n: int) { return 0; }";
    EXPECT_EQ(check_strict(spec, code, false).out, "");
    auto called = check_strict(spec, code, true);
    EXPECT_TRUE(contains(called.out, "error[contract.unproved]: 'n > 0' in main will be checked when the program runs, because nothing")) << called.out;

    const string shared = "spec class C { var a: int[]; invariant this.a.length > 0; func first() -> int { } }";
    const string type = "class C { var a: int[]; constructor() { this.a = [1]; } } impl C { func first() -> int { return 1; } } func main() { return 0; }";
    EXPECT_EQ(check_strict(shared, type, false).out, "");
    auto length = check_strict(shared, type, true);
    EXPECT_EQ(length.code, 1);
    EXPECT_TRUE(contains(length.out, "because other code may share the array and change its length")) << length.out;
}

TEST(StrictTest, TooComplexToFollow) {
    string body;
    for (int i = 0; i < 16; ++i) body += "if (a[" + to_string(i) + "] > 0) r = r + a[" + to_string(i + 1) + "]; ";
    auto result = check_strict("spec class C { func f(a: int[]) -> int { ensures result > 0; } }",
                               "class C { var n: int; constructor() { this.n = 0; } } impl C { func f(a: int[]) -> int { var r: int = 0; " + body + "return r; } } func main() { return 0; }", true);
    EXPECT_EQ(result.code, 1);
    EXPECT_TRUE(contains(result.out, "error[contract.unproved]: 'C.f' is too complex")) << result.out;
}

// A function that is too complex to follow only leaves the requirements of what it calls.
TEST(StrictTest, TooComplexToFollowKeepsOtherContracts) {
    string body = "var r: int = 0; ";
    for (int i = 0; i < 16; ++i) body += "if (a[" + to_string(i) + "] > 0) r = r + a[" + to_string(i + 1) + "]; ";
    const string spec = "spec func g(n: int) -> int { requires n > 0; } spec func h(n: int) -> int { requires n > 1; } spec func f(a: int[]) -> int { requires a.length > 20; } spec func make() -> int[] { }";
    const string g = "func g(n: int) -> int { return n; } func h(n: int) -> int { return n; } ";
    const string main = "func make() -> int[] { let a: int[] = [1]; while (a.length < 30) { a.push(a.length); } return a; } func main() { h(2); return g(1); } ";
    auto apart = check_strict(spec, g + main + "func f(a: int[]) -> int { " + body + "return r; }", true);
    EXPECT_FALSE(contains(apart.out, "contract.unproved")) << apart.out;
    auto calls = check_strict(spec, g + main + "func f(a: int[]) -> int { " + body + "return g(r); }", true);
    EXPECT_TRUE(contains(calls.out, "error[contract.unproved]: 'f' is too complex")) << calls.out;
    EXPECT_FALSE(contains(calls.out, "n > 1")) << calls.out;
    auto example = check_strict(spec, g + main + "func f(a: int[]) -> int { return 1; } example \"long\" { let a: int[] = make(); " + body + "expect g(r) == 1; }", true);
    EXPECT_TRUE(contains(example.out, "error[contract.unproved]: example \"long\" is too complex")) << example.out;
}

// ===== The proved share =====

namespace {
string counts(const string &spec, const string &code, const map<string, string> &files = {}) {
    auto result = check_strict(spec, code, false, files);
    size_t start = result.err.find("contracts: ");
    return start == string::npos ? result.err : result.err.substr(start + 11, result.err.find('\n', start) - start - 11);
}
const string kMain = " func main() { return 0; }";
} // namespace

TEST(SummaryTest, CountsEachResult) {
    EXPECT_EQ(counts(kUnknownSpec + inc("").replace(10, 1, "k") + "spec func g() -> int { ensures result == 1; ensures result > 0; } spec func h() { }",
                     kUnknown + "func k(n: int) -> int { return n + 1; } func g() -> int { return 2; } func h() { }"),
              "1 proved, 1 unproved, 1 may overflow, 1 violated (25% proved); 1 of 4 functions without a contract");
}

// Nothing checks the `requires` for a call in a contract, so nothing says that.
TEST(StrictTest, CallsInContracts) {
    const string spec = "spec func s(n: int) -> double { requires n > 0; } spec func f(a: int[]) -> double { requires a.length > 0; ", s = "func s" + kThree;
    const string in_contract = "'n > 0' of s is not proved for this call in a contract, because the value of 'a[0]' is not known, and it is not checked when the program runs";
    const string in_code = "'n > 0' of s will be checked when the program runs, because the value of 'a[0]' is not known";
    for (bool strict : {false, true}) {
        const string prefix = string(strict ? "error" : "warning") + "[contract.unproved]: ";
        auto contract = check_strict(spec + "ensures result == s(a[0]); }", s + "func f(a: int[]) -> double { return 3.0; }" + kMain, strict);
        EXPECT_TRUE(contains(contract.out, prefix + in_contract)) << contract.out;
        EXPECT_FALSE(contains(contract.out, "'n > 0' of s will be checked")) << contract.out;
        EXPECT_TRUE(contains(contract.out, prefix + "'result == s(a[0])' in f will be checked")) << contract.out;
        auto code = check_strict(spec + "}", s + "func f(a: int[]) -> double { return s(a[0]); }" + kMain, strict);
        EXPECT_TRUE(contains(code.out, prefix + in_code)) << code.out;
    }
    Project project(spec + "ensures result == s(a[0]); }", s + "func f(a: int[]) -> double { return 3.0; }" + kMain);
    CheckOptions options;
    options.json = true;
    options.build = [](const string &, const string &) { return false; };
    std::ostringstream out, err;
    run_check(project.main(), options, out, err);
    EXPECT_TRUE(contains(out.str(), "\"message\":\"" + in_contract + "\"")) << out.str();
}

// The same if it may not hold because an integer wraps around, by calculation.
TEST(OverflowTest, CallsInContracts) {
    const string spec = "spec func s(n: long) -> double { requires n > 0; } spec func f(n: long) -> long { requires n > 0; ", s = "func s(n: long) -> double { return 3.0; } ";
    const string in_contract = "so 'n > 0' of s may not hold for a call in a contract, which is not checked when the program runs", in_code = "so 'n > 0' of s will be checked when the program runs";
    const string clause = "ensures s(n + 1) != 1.0 || result == 3; }", plain = "func f(n: long) -> long { return 3; }", calls = "func f(n: long) -> long { s(n + 2); return 3; }";
    const string contract = verify(spec + clause, s + plain), code = verify(spec + "}", s + calls), both = verify(spec + clause, s + calls);
    EXPECT_TRUE(contains(contract, in_contract) && !contains(contract, in_code)) << contract;
    EXPECT_TRUE(!contains(code, in_contract) && contains(code, in_code)) << code;
    EXPECT_TRUE(contains(both, "'n + 2' in f does not fit in long when n = 9223372036854775806, " + in_code)) << both;
    EXPECT_TRUE(contains(both, "'n + 1' in f does not fit in long when n = 9223372036854775807, " + in_contract)) << both;
}

// A clause that needs a contract that is not proved is not proved either.
TEST(SummaryTest, CallsInContracts) {
    const string spec = "spec func s(n: int) -> double { ensures result >= 5.0; } spec func f(n: int) -> double { ensures result == s(n); } " + kUserSpec;
    const string wrong = "func s" + kThree + "func f" + kThree + kUser, right = "func s(n: int) -> double { return 6.0; } func f(n: int) -> double { return 6.0; } " + kUser;
    EXPECT_EQ(counts(spec, wrong + kMain), "0 proved, 3 unproved, 0 may overflow, 0 violated (0% proved); 0 of 3 functions without a contract");
    EXPECT_EQ(counts(spec, right + kMain), "2 proved, 1 unproved, 0 may overflow, 0 violated (66% proved); 0 of 3 functions without a contract");
    EXPECT_TRUE(contains(check_strict(spec, wrong + kMain, true).out, "error[contract.unproved]: 'result == 1' in g"));
    EXPECT_FALSE(contains(check_strict(spec, right + kMain, true).out, "'result == 1' in g"));
}

TEST(SummaryTest, WithoutContracts) {
    EXPECT_EQ(counts("", kMain), "none");
    EXPECT_EQ(counts("spec func h() { }", "func h() { }" + kMain), "none; 1 of 1 function without a contract");
    EXPECT_EQ(counts("", "func main( {"), "not verified because of the errors above");
}

TEST(SummaryTest, OneHundredPercentMeansAll) {
    string spec = "spec func f(a: int[]) -> int { ensures result > 0; ";
    for (int i = 0; i < 200; ++i) spec += "ensures 1 == 1; ";
    EXPECT_EQ(counts(spec + "}", kUnknown).substr(0, 63), "200 proved, 1 unproved, 0 may overflow, 0 violated (99% proved)");
}

// However many methods and calls an invariant or `requires` concerns, it is one clause.
TEST(SummaryTest, AClauseCountsOnce) {
    EXPECT_EQ(counts(kAccount, kWithdraw + "func main() { let a: Account = Account(100); a.withdraw(30); a.withdraw(20); return a.balance; }"),
              "5 proved, 0 unproved, 0 may overflow, 0 violated (100% proved); 0 of 2 functions without a contract");
    EXPECT_EQ(counts(kAccount, kWithdraw + "func main() { let a: Account = Account(100); a.withdraw(30); a.withdraw(0); return a.balance; }"),
              "4 proved, 0 unproved, 0 may overflow, 1 violated (80% proved); 0 of 2 functions without a contract");
}

TEST(SummaryTest, TraitsCountTheWorstType) {
    const string spec = "spec trait T { func f() -> int { ensures result == 1; } } ";
    const string trait = "trait T { func f() -> int; } class A { var n: int; } class B { var n: int; } impl T for A { func f() -> int { return 1; } } ";
    EXPECT_EQ(counts(spec, "trait T { func f() -> int; }" + kMain), "none"); // nothing implements it
    EXPECT_EQ(counts(spec + "spec class A { } spec class B { }", trait + kMain).substr(0, 9), "1 proved,");
    EXPECT_EQ(counts(spec + "spec class A { } spec class B { }", trait + "impl T for B { func f() -> int { return 2; } }" + kMain).substr(0, 64),
              "0 proved, 0 unproved, 0 may overflow, 1 violated (0% proved); 0 ");
}

// The settings do not hide what is not proved.
TEST(SummaryTest, RulesThatAreOff) {
    EXPECT_EQ(counts(inc(""), kInc + kMain, {{kSettings, "{\"verify\": {\"rules\": {\"overflow.range\": \"off\"}}}"}}).substr(0, 42),
              "0 proved, 0 unproved, 1 may overflow, 0 vi");
    EXPECT_EQ(counts("spec func main(n: int) { requires n > 0; }", "func main(n: int) { return 0; }").substr(0, 22), "0 proved, 1 unproved, ");
}

TEST(SummaryTest, JsonAndUnits) {
    const string spec = kUnknownSpec + "spec func h() { }", code = kUnknown + "func h() { }";
    auto json = check(spec, code, true);
    EXPECT_EQ(json.err, "");
    size_t last = json.out.rfind("{\"code\":\"contract.summary\",\"severity\":\"info\",\"message\":\"contracts: 0 proved, 1 unproved, ");
    ASSERT_NE(last, string::npos) << json.out;
    EXPECT_EQ(json.out.find('\n', last), json.out.size() - 1);
    EXPECT_TRUE(contains(json.out, "\"contracts\":{\"proved\":0,\"unproved\":1,\"overflow\":0,\"violated\":0,\"percent\":0,\"functions\":2,\"withoutContract\":1,\"units\":["
                                   "{\"name\":\"f\",\"proved\":0,\"unproved\":1,\"overflow\":0,\"violated\":0,\"percent\":0,\"functions\":1,\"withoutContract\":0},"
                                   "{\"name\":\"h\",\"proved\":0,\"unproved\":0,\"overflow\":0,\"violated\":0,\"functions\":1,\"withoutContract\":1}]}}")) << json.out;
    parse_json(json.out.substr(last), "summary.json"); // throws when it is not valid
    EXPECT_FALSE(contains(check("", "func main( {", true).out, "contract.summary"));
}

// ===== Floating-point numbers =====
//
// What needs calculations is in gtest_z3_prover.cpp.

namespace {
string real_f(const string &clauses, const string &result = "double", const string &parameter = "double") {
    return "spec func f(x: " + parameter + ") -> " + result + " { " + clauses + " }";
}
string real_body(const string &body, const string &result = "double", const string &parameter = "double") {
    return "func f(x: " + parameter + ") -> " + result + " { " + body + " }";
}
const string kReal = "because it uses floating-point numbers";
}

TEST(RealTest, ComparesWithoutCalculating) {
    const string spec = "spec func need(x: double) -> int { requires x >= 0.0; } ", need = "func need(x: double) -> int { return 0; } ";
    proved(spec, need + "func g(x: double) -> int { if (x >= 0.0) { return need(x); } return 0; }");
    proved(spec, need + "func g(x: double) -> int { var y: double = x; if (y < 0.5 || y != y) return 0; var z = y; return need(z); }");
    proved(spec, need + "func g() -> int { return need(0.0) + need(-0.0) + need(2) + need(1.0 / 0.0); }");
    left_to_run_time(spec, need + "func g() -> int { return need(-1.5); }", kReal);
    proved(real_f("ensures result >= -1.5 && result <= 1.0;"), real_body("if (x > 1.0) return 1; if (x >= -1.5) return x; return -1.5;"));
    proved(real_f("requires x > 0.0; ensures result == x && result != 0.0;"), real_body("return x;"));
}

TEST(RealTest, NanIsNotOrdered) {
    const string spec = "spec func need(x: double) -> int { requires x >= 0.0; } ", need = "func need(x: double) -> int { return 0; } ";
    left_to_run_time(spec, need + "func g(x: double) -> int { if (!(x < 0.0)) { return need(x); } return 0; }", kReal);
    left_to_run_time(spec, need + "func g(x: double) -> int { if (x < 0.0) { return 0; } return need(x); }", kReal);
    left_to_run_time(real_f("ensures result == x;"), real_body("return x;"), kReal);
    proved(real_f("requires x == x; ensures result == x;"), real_body("return x;"));
    proved(real_f("ensures result != result;"), real_body("return 0.0 / 0.0;"));
    left_to_run_time(real_f("ensures result <= 1.0 || result > 1.0;"), real_body("return x;"), kReal);
    proved(real_f("ensures !(result <= 1.0) || result <= 1.0;"), real_body("return x;"));
}

TEST(RealTest, ZerosAreEqualButNotTheSame) {
    proved(real_f("requires x == 0.0; ensures result == -0.0 && result >= 0.0;"), real_body("return x;"));
    left_to_run_time(real_f("requires x == 0.0; ensures 1.0 / result > 0.0;"), real_body("return x;"), kReal);
}

TEST(RealTest, StoringAsFloatRounds) {
    proved(real_f("requires x == x; ensures result == x;", "float", "float"), real_body("var y: float = x; return y;", "float", "float"));
    left_to_run_time(real_f("requires x == x; ensures result == x;", "float"), real_body("return x;", "float"), kReal);
    left_to_run_time(real_f("ensures result == 0.1;", "float"), real_body("return 0.1;", "float"), kReal);
    left_to_run_time(real_f("ensures x != 0.1;", "int", "float"), real_body("return 0;", "int", "float"), kReal);
    // Rounding keeps the order, but not strictly.
    proved(real_f("requires x >= 0.5; ensures result >= 0.5;", "float"), real_body("return x;", "float"));
    left_to_run_time(real_f("requires x > 0.5; ensures result > 0.5;", "float"), real_body("return x;", "float"), kReal);
    left_to_run_time(real_f("requires x >= 0.7; ensures result >= 0.7;", "float"), real_body("return x;", "float"), kReal);
}

TEST(RealTest, IntegersAreNeverNan) {
    proved("spec func f(n: int) -> double { requires n >= 3; ensures result >= 2.5 && result == result; }", "func f(n: int) -> double { return n; }");
    proved("spec func f(n: int) -> double { requires n > 0; ensures result > 0; }", "func f(n: int) -> double { return n; }");
    // 9007199254740993 becomes 9007199254740992.
    left_to_run_time("spec func f(n: long) -> double { requires n > 9007199254740992; ensures result > 9007199254740992.0; }",
                     "func f(n: long) -> double { return n; }", kReal);
    // The result of a C function may be a floating-point number.
    left_to_run_time("spec func f() -> double { ensures result == result; }",
                     "import \"math.h\"; func f() -> double { var s = sqrt(-1.0); s = s * 2; return s; }", kReal);
}

// Only the comparison is too complex, and not the whole function (#356).
TEST(RealTest, IntegersAtTheLimitOfALong) {
    const string spec = "spec func f(a: long) -> int { ensures result > 0; }";
    for (string limit : {"a + (-9223372036854775807 - 1)", "a + 9223372036854775797"})
        proved(spec, "func f(a: long) -> int { if (a < 0 || a > 10) { return 1; } let low: long = " + limit +
                         "; let real: double = low; if (real < 5.0) { let n: int = a + 1; return n; } return 2; }");
}

TEST(RealTest, WhatIsNotFollowedIsUnknown) {
    left_to_run_time(real_f("ensures result >= 0.0;"), real_body("var y: double = 0.0; var i: int = 0; while (i < 9) { y = x; i = i + 1; } return y;"), kReal);
    left_to_run_time(real_f("ensures result == 1.0;"), real_body("var y: double = 1.0; var p: pointer<double> = &y; *p = 2.0; return y;"), "because it depends on a pointer");
    left_to_run_time(real_f("ensures result == 2.5;"), real_body("var n: int = 0; return n = 2.5;"), kReal);
    left_to_run_time(real_f("ensures result == 0.1;"), real_body("var a: float[] = [1.0]; return a[0] = 0.1;"), kReal);
    left_to_run_time(real_f("ensures result == 2.5;"), real_body("var a: int[] = [1]; return a[0] = 2.5;"), kReal);
}

TEST(RealTest, FieldsKeepTheirValues) {
    const string spec = R"(
class B { var p: float; var q: double; constructor() { } }
spec class B { invariant this.p >= 0.0; func set(v: float) -> int { requires v >= 0.0; } func get() -> float { ensures result >= 0.0; } writes B.p; }
)";
    proved(spec, "impl B { func set(v: float) -> int { this.p = v; return 0; } func get() -> float { return this.p; } }");
    left_to_run_time(spec, "impl B { func set(v: float) -> int { this.p = this.q; return 0; } func get() -> float { return this.p; } }", kReal);
}

// A number that is the same for all numbers of a quantifier is told apart from one
// that is another one for each, such as an element.
TEST(RealTest, Quantifiers) {
    const string parameters = "(x: double, n: int, k: int, a: int[], b: double[])", code = "func f" + parameters + " -> double { return x; }";
    auto spec = [&](const string &clauses) {
        return "spec func f" + parameters + " -> double { requires k >= 0 && k < n && n <= a.length && n <= b.length; " + clauses + " }";
    };
    proved(spec("requires x >= 0.0; ensures forall i in 0..n : x >= 0.0;"), code);
    proved(spec("requires forall i in 0..n : x >= 0.0; ensures result >= 0.0;"), code);
    proved(spec("requires exists i in 0..n : x >= 0.0; ensures result >= 0.0;"), code);
    left_to_run_time(spec("requires forall i in 1..n : x >= 0.0; ensures result >= 0.0;"), code, kReal); // maybe for no number
    left_to_run_time(spec("requires forall i in 0..n : !(x < 0.0); ensures result >= 0.0;"), code, kReal); // NaN
    left_to_run_time(spec("requires forall i in 0..n : b[i] >= 0.0; ensures x >= 0.0;"), code, kReal);
    left_to_run_time(spec("requires b[k] >= 0.0; ensures forall i in 0..n : b[i] >= 0.0;"), code, kReal);
    left_to_run_time(spec("requires exists i in 0..n : b[i] >= 0.0; ensures b[k] >= 0.0;"), code, kReal);
    left_to_run_time(spec("requires exists i in 0..n : i >= x; ensures k >= x;"), code, kReal);
    // Integers that became floating-point numbers.
    proved(spec("requires forall i in 0..n : a[i] >= 1; ensures a[k] >= 0.5;"), code);
    left_to_run_time(spec("requires forall i in 0..n : a[i] >= 1; ensures a[k] >= 1.5;"), code, kReal);
    proved(spec("requires forall i in 0..n : a[i] >= 1; ensures forall i in 0..n : a[i] > 0.5;"), code);
    left_to_run_time(spec("requires forall i in 0..n : a[i] >= 0.5; ensures a[k] >= 1;"), code, "because");
    // The one that exists is not the first one.
    left_to_run_time(spec("requires exists i in k..n : a[i] <= 0; ensures a[k] <= 0;"), code, "because");
    left_to_run_time("spec func f" + parameters + " -> double { requires n >= 0 && n <= a.length && k >= 0 && k < a.length; "
                     "requires (exists i in k..n : a[i] <= 0); requires (n <= a[k]); ensures n == 0; }", code, "because");
}

// The header tells whether the result of a C function is an integer.
TEST(CResultTest, RealNumbersAreNoIntegers) {
    const string spec = "spec func f() -> int { ensures result == 0; }", imports = "import \"stdlib.h\"; import \"math.h\"; ";
    auto f = [&](const string &body) { return imports + "func f() -> int { " + body + " return 0; }"; };
    const string between = "if (s < 1) { if (!(s <= 0)) { return 1; } }";
    left_to_run_time(spec, f("var s = atof(\"0.5\"); " + between), kReal);
    left_to_run_time(spec, f("let s: double = atof(\"0.5\"); " + between), kReal);
    left_to_run_time(spec, f("let s: float = atof(\"0.5\"); " + between), kReal);
    left_to_run_time(spec, f("var s = atof(\"0.25\"); s = s * 2; " + between), kReal);
    left_to_run_time(spec, f("var s = 1 + atof(\"0.25\") - 1; " + between), kReal);
    left_to_run_time(spec, f("var s = atof(\"0.5\"); if (s * 2 == 1) { return 1; }"), kReal);
    left_to_run_time(spec, f("var s = sqrt(-1.0); if (!(s < 0) && !(s >= 0)) { return 1; }"), kReal); // NaN
    left_to_run_time(spec, f("if (atof(\"0.5\")) { return 1; }"), kReal);
    // But what is known about a real number is used, and it is an integer once it is stored as one.
    proved(spec, f("var s = atof(\"0.5\"); if (s > 1) { if (!(s >= 0.5)) { return 1; } }"));
    const string loop = "var n = atof(\"2.5\"); var i = 0; while (i < n) { i = i + 1; } ";
    left_to_run_time(spec, f(loop + "if (i > 0) { if (i != n) { return 1; } }"), kReal);
    proved(spec, f("let s: int = atof(\"0.5\"); " + between));
    proved(spec, f("let s: long = atof(\"0.5\"); " + between));

    const string code = f("var s = atof(\"0.5\"); " + between) + " func main() -> int { if (f() == 1) return 42; return 0; }";
    EXPECT_EQ(run(spec, code, false), 42);
    EXPECT_NE(run(spec, code), 42); // it stops
}

TEST(CResultTest, IntegersAreStillIntegers) {
    const string spec = "spec func f() -> int { ensures result == 0; }";
    for (string call : {"atoi(\"1\")", "atol(\"1\")", "abs(-1)", "strlen(\"a\")"}) {
        const string start = "import \"stdlib.h\"; func f() -> int { var s = " + call + "; ";
        proved(spec, start + "if (s < 1) { if (!(s <= 0)) { return 1; } } return 0; }");
        found(spec, start + "s = s * 2; if (s == 1) { return 1; } return 0; }", "overflow.unproved"); // otherwise it is proved
        left_to_run_time(spec, start + "if (s < 0) { return 1; } return 0; }", "it depends on the C function '" + call.substr(0, call.find('(')));
    }
}

TEST(CResultTest, WithoutADeclarationNothingIsKnown) {
    const string spec = "spec func f(a: int[]) -> int { requires a.length > 0; ensures result == 0; }";
    for (string import_ : {"import some_c_function; ", "import \"no_such_header.h\"; "}) {
        auto f = [&](const string &body) { return import_ + "func f(a: int[]) -> int { " + body + " return 0; }"; };
        const string why = "it depends on the C function 'some_c_function'", between = "if (s < 1) { if (!(s <= 0)) { return 1; } }";
        left_to_run_time(spec, f("var s = some_c_function(1); " + between), why);
        left_to_run_time(spec, f("var s = some_c_function(1); s = s * 2 + 1; " + between), why);
        left_to_run_time(spec, f("var s = some_c_function(1); if (!(s == s)) { return 1; }"), why);
        left_to_run_time(spec, f("var s = some_c_function(1); let x: double = s; if (x != x) { return 1; }"), kReal);
        left_to_run_time(spec, f("var s = some_c_function(1); s = 0; if (s != 0) { return 1; }"), "because the type of the result of a C function is not known");
        proved(spec, f("let s: int = some_c_function(1); " + between)); // it is stored as an integer
        found(spec, f("var s = some_c_function(1); a[s] = 1;"), "array.unproved");
        found(spec, f("var s = some_c_function(1); return 0 / s;"), "division.unproved");
    }
}

// The verifier relies on this: both backends calculate with `double`, and round
// once to `float` what is stored, passed or returned as one.
TEST(RealTest, BothBackendsRoundAlike) {
    const string code = R"(
func same(x: float) -> float { return x; }
func narrow(x: double) -> float { return x; }
func none(x: double) { return x; }
func main() -> int {
    var r: int = 0; var x: float = 0.1; var y = x; y = 0.1;
    if (x != 0.1 && x + 0.0 == x && y == 0.1) r = r + 1;
    if (same(0.1) == x && narrow(0.1) == x && narrow(0.1) != 0.1) r = r + 2;
    var n: long = 9007199791611905; var d: double = n; var twice: float = d; var once: float = n;
    if (once != twice && same(n) == once) r = r + 4;
    var nan: double = 0.0 / 0.0;
    if (nan != nan && !(nan == nan) && !(nan < 1.0) && !(nan >= 1.0)) r = r + 8;
    var none_: double; var z: double = 0.0 * -1.0;
    if (none_ == 0.0 && 1.0 / z < 0.0 && 1.0 / -0.0 > 0.0 && none(2.5) == 2) r = r + 16;
    if (x * 3 != 0.3 && 0.1 + 0.2 != 0.3 && (x = 0.1) != 0.1) r = r + 32;
    return r;
}
)";
    EXPECT_EQ(run("", code), 63);
    EXPECT_EQ(run_bytecode("", code), 63);
}
